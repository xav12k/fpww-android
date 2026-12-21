/* The achievements' names, descriptions and icon names, read from the user's own Steam schema file.
 *
 * What it does: loads UserGameStatsSchema_45760.bin (binary KeyValues: a stream of `type byte, NUL-terminated key,
 * value`; 0 = subsection ended by byte 8, 1 = string, 2 = int32, 3 = float32, 4 = uint32, 7 = uint64) from, in this
 * order, <data>/achievements/ (the achievement pack: tools/achievements_pack.py, the Android launcher's import), the
 * Steam folder the game was read from (<steam>/appcache/stats/) and ~/.local/share/Steam/appcache/stats/ (or only
 * USF_ACH_SCHEMA=<file> when set). It walks
 * "<appid>/stats/<n>/bits/<m>" and keeps, per achievement, its API name, display name and description in every
 * language present, `hidden`, `icon` (unlocked image) and `icon_gray` (locked). The strings point into the loaded
 * file, which stays in memory (140 KB). Every read is bounds-checked: a truncated or foreign file gives 0 entries.
 * The language (ach_lang): USF_ACH_LANG (a Steam name such as "brazilian" or a locale such as "pt-BR"), else the
 * system locale (LC_ALL / LC_MESSAGES / LANG; Android: persist.sys.locale), else English.
 * Why: SSFIV.exe has only the 67 API names; the texts and icons exist only in Steam's schema (study, 2.1). We ship
 * and write no texts.
 * What it does not do: download anything, or read the user's own Steam unlocks (UserGameStats_<account>_45760.bin).
 */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#include "ach.h"
#include "hle.h"

#define SCHEMA_FILE "UserGameStatsSchema_45760.bin"

const char *const ach_lang_names[ACH_NLANG] = {
    "english", "german", "french", "italian", "koreana", "spanish", "schinese", "russian", "japanese", "polish",
    "dutch", "czech", "brazilian", "portuguese", "tchinese", "latam", "turkish", "swedish", "hungarian", "thai"};
enum { L_EN = 0, L_BR = 12, L_PT = 13 };

static AchDef defs[ACH_MAX];
static int ndefs, loaded;
static uint8_t *buf;
static size_t blen;

/* ---- binary KeyValues, bounds-checked ---- */
static const char *kv_str(size_t *p) {                   /* a NUL-terminated string at *p, or NULL past the end */
    const uint8_t *e = memchr(buf + *p, 0, blen - *p);
    if (!e) return NULL;
    const char *s = (const char *)buf + *p;
    *p = (size_t)(e - buf) + 1;
    return s;
}
static int kv_skip_value(int type, size_t *p) {           /* 0 = ok; subsections are walked by the caller */
    size_t n = type == 1 ? 0 : type == 7 ? 8 : (type == 2 || type == 3 || type == 4) ? 4 : (size_t)-1;
    if (type == 1) return kv_str(p) ? 0 : -1;
    if (n == (size_t)-1 || *p + n > blen) return -1;
    *p += n;
    return 0;
}
static int kv_skip_section(size_t *p, int depth) {
    while (*p < blen) {
        int t = buf[(*p)++];
        if (t == 8) return 0;
        if (!kv_str(p) || depth > 16) return -1;
        if (t == 0 ? kv_skip_section(p, depth + 1) : kv_skip_value(t, p)) return -1;
    }
    return -1;
}
static int lang_index(const char *steam) {
    for (int i = 0; i < ACH_NLANG; i++) if (!strcmp(ach_lang_names[i], steam)) return i;
    return -1;
}
/* "name" { "english" "..." "brazilian" "..." "token" "..." } -> out[lang] */
static int read_texts(size_t *p, const char **out) {
    while (*p < blen) {
        int t = buf[(*p)++];
        if (t == 8) return 0;
        const char *k = kv_str(p);
        if (!k) return -1;
        if (t == 1) {
            const char *v = kv_str(p);
            int li = v ? lang_index(k) : -1;
            if (!v) return -1;
            if (li >= 0 && v[0]) out[li] = v;
        } else if (t == 0 ? kv_skip_section(p, 1) : kv_skip_value(t, p)) return -1;
    }
    return -1;
}
/* one bit: "name" "ACH_ID_X" "display" { "name" {...} "desc" {...} "hidden" 0 "icon" "..." "icon_gray" "..." } */
static int read_bit(size_t *p, AchDef *d) {
    while (*p < blen) {
        int t = buf[(*p)++];
        if (t == 8) return 0;
        const char *k = kv_str(p);
        if (!k) return -1;
        if (t == 1 && !strcmp(k, "name")) { if (!(d->id = kv_str(p))) return -1; continue; }
        if (t != 0 || strcmp(k, "display")) { if (t == 0 ? kv_skip_section(p, 1) : kv_skip_value(t, p)) return -1; continue; }
        while (*p < blen) {                               /* display { ... } */
            int u = buf[(*p)++];
            if (u == 8) break;
            const char *dk = kv_str(p);
            if (!dk) return -1;
            if (u == 0 && !strcmp(dk, "name")) { if (read_texts(p, d->name)) return -1; }
            else if (u == 0 && !strcmp(dk, "desc")) { if (read_texts(p, d->desc)) return -1; }
            else if (u == 1) {
                const char *v = kv_str(p);
                if (!v) return -1;
                if (!strcmp(dk, "icon")) d->icon = v[0] ? v : NULL;
                else if (!strcmp(dk, "icon_gray")) d->icon_gray = v[0] ? v : NULL;
                else if (!strcmp(dk, "hidden")) d->hidden = atoi(v);
            } else if ((u == 2 || u == 4) && !strcmp(dk, "hidden") && *p + 4 <= blen) {
                d->hidden = (buf[*p] | buf[*p + 1] | buf[*p + 2] | buf[*p + 3]) != 0;
                *p += 4;
            } else if (u == 0 ? kv_skip_section(p, 2) : kv_skip_value(u, p)) return -1;
        }
    }
    return -1;
}
/* stats { "<n>" { "type" "ACHIEVEMENTS" (or int 4) "bits" { "<m>" {bit} ... } } ... } */
static int read_stats(size_t *p) {
    while (*p < blen) {
        int t = buf[(*p)++];
        if (t == 8) return 0;
        if (!kv_str(p)) return -1;
        if (t != 0) { if (kv_skip_value(t, p)) return -1; continue; }
        while (*p < blen) {                               /* one stat */
            int u = buf[(*p)++];
            if (u == 8) break;
            const char *k = kv_str(p);
            if (!k) return -1;
            if (u != 0 || strcmp(k, "bits")) { if (u == 0 ? kv_skip_section(p, 2) : kv_skip_value(u, p)) return -1; continue; }
            while (*p < blen) {                           /* bits { "<m>" {...} } */
                int b = buf[(*p)++];
                if (b == 8) break;
                if (!kv_str(p)) return -1;
                if (b != 0) { if (kv_skip_value(b, p)) return -1; continue; }
                AchDef d = {0};
                if (read_bit(p, &d)) return -1;
                if (d.id && ndefs < ACH_MAX) defs[ndefs++] = d;
            }
        }
    }
    return -1;
}
static int parse(void) {
    size_t p = 0;
    if (blen < 2 || buf[p++] != 0 || !kv_str(&p)) return -1;  /* "45760" { */
    while (p < blen) {
        int t = buf[p++];
        if (t == 8) return 0;
        const char *k = kv_str(&p);
        if (!k) return -1;
        if (t == 0 && !strcmp(k, "stats")) { if (read_stats(&p)) return -1; }
        else if (t == 0 ? kv_skip_section(&p, 1) : kv_skip_value(t, &p)) return -1;
    }
    return -1;
}

static int load_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > (16 << 20)) { fclose(f); return -1; }
    buf = malloc((size_t)n);
    blen = buf && fread(buf, 1, (size_t)n, f) == (size_t)n ? (size_t)n : 0;
    fclose(f);
    ndefs = 0;
    if (blen && parse() == 0 && ndefs) return 0;
    free(buf);                                            /* truncated or not a schema: as if absent */
    buf = NULL; blen = 0; ndefs = 0;
    memset(defs, 0, sizeof defs);
    return -1;
}

int schema_load(void) {
    if (loaded) return ndefs;
    loaded = 1;
    char p[1400];
    const char *over = getenv("USF_ACH_SCHEMA");             /* this file only (tests: a missing one = no schema) */
    if (over) {
        snprintf(p, sizeof p, "%s", over);
        if (!load_file(p)) goto done;
        goto none;
    }
    ach_data_path(p, sizeof p, SCHEMA_FILE);
    if (!load_file(p)) goto done;
    /* <steam>/steamapps/common/<game> -> <steam>/appcache/stats */
    snprintf(p, sizeof p, "%s/../../../appcache/stats/" SCHEMA_FILE, g_game_dir);
    if (!load_file(p)) goto done;
#ifndef __ANDROID__
    snprintf(p, sizeof p, "%s/.local/share/Steam/appcache/stats/" SCHEMA_FILE, getenv("HOME") ? getenv("HOME") : "");
    if (!load_file(p)) goto done;
#endif
none:
    fprintf(stderr, "usf: achievements: no Steam schema (%s), names are the ids\n", SCHEMA_FILE);
    return 0;
done:
    fprintf(stderr, "usf: achievements: %d from %s, texts in %s\n", ndefs, p, ach_lang_names[ach_lang()]);
    return ndefs;
}
int schema_count(void) { return ndefs; }
const AchDef *schema_get(int i) { return i >= 0 && i < ndefs ? &defs[i] : NULL; }
const AchDef *schema_find(const char *id) {
    for (int i = 0; i < ndefs; i++) if (!strcmp(defs[i].id, id)) return &defs[i];
    return NULL;
}

/* ---- the language ---- */
static int from_locale(const char *s) {                 /* "pt-BR", "pt_BR.UTF-8", "de", or a Steam name */
    static const struct { const char *prefix; int lang; } map[] = {
        {"pt_br", L_BR}, {"pt-br", L_BR}, {"pt", L_PT}, {"en", 0}, {"de", 1}, {"fr", 2}, {"it", 3}, {"ko", 4},
        {"es_419", 15}, {"es-419", 15}, {"es", 5}, {"zh_tw", 14}, {"zh-tw", 14}, {"zh-hant", 14}, {"zh", 6},
        {"ru", 7}, {"ja", 8}, {"pl", 9}, {"nl", 10}, {"cs", 11}, {"tr", 16}, {"sv", 17}, {"hu", 18}, {"th", 19}};
    if (!s || !*s) return -1;
    int li = lang_index(s);
    if (li >= 0) return li;
    char low[32];
    int n = 0;
    for (; s[n] && n < 31; n++) low[n] = (char)(s[n] >= 'A' && s[n] <= 'Z' ? s[n] + 32 : s[n]);
    low[n] = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        size_t k = strlen(map[i].prefix);
        if (!strncmp(low, map[i].prefix, k) && (!low[k] || low[k] == '_' || low[k] == '-' || low[k] == '.')) return map[i].lang;
    }
    return -1;
}
int ach_lang(void) {
    static int lang = -2;
    if (lang != -2) return lang;
    lang = from_locale(getenv("USF_ACH_LANG"));
#ifdef __ANDROID__
    char v[PROP_VALUE_MAX] = "";
    if (lang < 0 && __system_property_get("persist.sys.locale", v) > 0) lang = from_locale(v);
    if (lang < 0 && __system_property_get("ro.product.locale", v) > 0) lang = from_locale(v);
#else
    const char *vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (int i = 0; i < 3 && lang < 0; i++) lang = from_locale(getenv(vars[i]));
#endif
    if (lang < 0) lang = L_EN;
    return lang;
}
int ach_lang_is_pt(void) { return ach_lang() == L_BR || ach_lang() == L_PT; }

const char *ach_text(const AchDef *d, int desc) {
    if (!d) return NULL;
    const char *const *t = desc ? d->desc : d->name;
    int l = ach_lang();
    if (t[l]) return t[l];
    if (l == L_PT && t[L_BR]) return t[L_BR];             /* Portugal: Brazilian Portuguese before English */
    if (l == L_BR && t[L_PT]) return t[L_PT];
    return t[L_EN];
}

void ach_readable_id(const char *id, char *out, int n) {
    if (!strncmp(id, "ACH_ID_", 7)) id += 7;
    else if (!strncmp(id, "ACH_", 4)) id += 4;
    int o = 0, start = 1;
    for (; *id && o < n - 1; id++) {
        char ch = *id == '_' ? ' ' : *id;
        out[o++] = start || ch == ' ' ? ch : (char)(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        start = ch == ' ';
    }
    out[o] = 0;
}
