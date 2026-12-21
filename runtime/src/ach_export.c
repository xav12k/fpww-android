/* The export for the user's other apps (Stationz): achievements and saves in a fixed, documented folder.
 *
 * What it does: picks the folder (USF_EXPORT_DIR; else Android: /storage/emulated/0/Documents/Stationz/<jogo>, PC:
 * $XDG_DOCUMENTS_DIR (or the one in ~/.config/user-dirs.dirs, or ~/Documents) + /Stationz/<jogo>; when that cannot
 * be written, <data>/export) and, from one low-priority worker thread so the game never waits on storage:
 *  - conquistas.json: {"jogo", "versao", "atualizado_em", "conquistas": [{"id", "titulo", "texto", "imagem",
 *    "desbloqueada_em"}]} for every achievement, the schema's order. "imagem" is the local copy
 *    icones/<id>.jpg (unlocked) / icones/<id>_bloqueada.jpg (locked) when the achievement pack's icons are in
 *    <data>/achievements/icons/, else Steam's public CDN URL of the icon named in the user's schema, else null.
 *    Written at boot (once the game read its table) and after each unlock.
 *  - saves/: a mirror of the save set (<data>/remote/, the settings folder drive_c/Users/player/Documents/CAPCOM/
 *    SUPERSTREETFIGHTERIV/ without raw_video/, achievements/state.json), same relative paths, copied when size or
 *    time differ (the copy keeps the source's time), files gone from the source removed; then saves.json
 *    {"jogo", "versao", "atualizado_em", "restaurar", "saves": [{"arquivo", "papel", "modificado_em", "tamanho"}]}.
 *    At start, 2 s after the last save write (a first save writes 628 files), and every 60 s (settings files).
 *  - jogo.lock {"pid", "iniciado_em", "pulso"} while the game runs (pulso every 60 s), removed at exit.
 * Every file is written as <name>.tmp and renamed (the JSON files also fsync'ed): a reader sees the old file or the
 * new one. USF_EXPORT=0 turns it all off.
 * What it does not do: apply a restore from restaurar/ (the launcher does, with the game closed: study 4.5),
 * SHA-256 of the saves (optional in the format), or LEIA-ME.txt.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ach.h"
#include "hle.h"

#define CDN "https://cdn.akamai.steamstatic.com/steamcommunity/public/images/apps/45760/"
#define SETTINGS_REL "drive_c/Users/player/Documents/CAPCOM/SUPERSTREETFIGHTERIV"

static char dir[1100];                       /* the export folder, absolute; empty = off */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int want_ach, started;
static int64_t saves_at;                     /* ms (monotonic) when the mirror is due; 0 = not */
static time_t t_start;

static int64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void iso(time_t t, char *out, size_t n) {
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, n, "%Y-%m-%dT%H:%M:%SZ", &tm);
}
static int mkdirs(const char *path) {
    char p[1200];
    snprintf(p, sizeof p, "%s", path);
    for (char *q = p + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(p, 0755); *q = '/'; }
    return mkdir(p, 0755) == 0 || errno == EEXIST ? 0 : -1;
}
static void json_str(FILE *f, const char *s) {          /* a JSON string; the schema's UTF-8 is copied as is */
    if (!s) { fputs("null", f); return; }
    fputc('"', f);
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') fprintf(f, "\\%c", ch);
        else if (ch == '\n') fputs("\\n", f);
        else if (ch == '\t') fputs("\\t", f);
        else if (ch < 0x20) fprintf(f, "\\u%04x", ch);
        else fputc(ch, f);
    }
    fputc('"', f);
}
/* open <path>.tmp for writing; commit() flushes, fsyncs and renames it over <path> */
static FILE *begin(const char *path, char *tmp, size_t n) {
    snprintf(tmp, n, "%s.tmp", path);
    return fopen(tmp, "wb");
}
static int commit(FILE *f, const char *tmp, const char *path) {
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    if (ok && !rename(tmp, path)) return 0;
    unlink(tmp);
    return -1;
}
/* copy src to dst (via dst.tmp) unless dst already has its size and time; 1 = copied */
static int copy_if_changed(const char *src, const char *dst) {
    struct stat a, b;
    if (stat(src, &a)) return 0;
    if (!stat(dst, &b) && b.st_size == a.st_size && b.st_mtime == a.st_mtime) return 0;
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s.tmp", dst);
    int in = open(src, O_RDONLY), out = in < 0 ? -1 : open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = out >= 0;
    char buf[65536];
    ssize_t r;
    while (ok && (r = read(in, buf, sizeof buf)) > 0) ok = write(out, buf, (size_t)r) == r;
    if (out >= 0) {
        struct timespec ts[2] = {a.st_atim, a.st_mtim};
        futimens(out, ts);
        ok &= close(out) == 0;
    }
    if (in >= 0) close(in);
    if (!ok || rename(tmp, dst)) { unlink(tmp); return 0; }
    return 1;
}

/* ---- conquistas.json ---- */
static int icon_copy(const char *icon, const char *id, const char *suffix, char *out, size_t n) {
    if (!icon) return 0;
    char rel[200], src[1400];
    snprintf(rel, sizeof rel, "icons/%s", icon);
    ach_data_path(src, sizeof src, rel);
    struct stat s;
    if (stat(src, &s)) return 0;
    snprintf(out, n, "%s/icones/%s%s.jpg", dir, id, suffix);
    copy_if_changed(src, out);
    return 1;
}
static void write_achievements(void) {
    static AchState a[ACH_MAX];
    int n = ach_list(a, ACH_MAX);
    if (!n) return;
    char d[1200], path[1200], tmp[1300], t[32];
    snprintf(d, sizeof d, "%s/icones", dir);
    mkdir(d, 0755);
    snprintf(path, sizeof path, "%s/conquistas.json", dir);
    FILE *f = begin(path, tmp, sizeof tmp);
    if (!f) return;
    iso(time(NULL), t, sizeof t);
    fprintf(f, "{\n  \"jogo\": \"%s\",\n  \"versao\": 1,\n  \"atualizado_em\": \"%s\",\n  \"conquistas\": [", ACH_GAME, t);
    int un = 0;
    for (int i = 0; i < n; i++) {
        const AchDef *def = a[i].def;
        char readable[160], img[1400] = "", *imgp = NULL;
        const char *title = ach_text(def, 0), *text = ach_text(def, 1);
        if (!title) { ach_readable_id(a[i].id, readable, sizeof readable); title = readable; }
        if (def) {                                       /* both copies made: the image follows the state */
            char on[1400], off[1400];
            int h1 = icon_copy(def->icon, a[i].id, "", on, sizeof on);
            int h2 = icon_copy(def->icon_gray, a[i].id, "_bloqueada", off, sizeof off);
            if (a[i].unlocked && h1) snprintf(img, sizeof img, "%s", on);
            else if (!a[i].unlocked && h2) snprintf(img, sizeof img, "%s", off);
            else if (a[i].unlocked ? def->icon : def->icon_gray)
                snprintf(img, sizeof img, CDN "%s", a[i].unlocked ? def->icon : def->icon_gray);
            if (img[0]) imgp = img;
        }
        fprintf(f, "%s\n    {\n      \"id\": ", i ? "," : "");
        json_str(f, a[i].id);
        fputs(",\n      \"titulo\": ", f);
        json_str(f, title);
        fputs(",\n      \"texto\": ", f);
        json_str(f, text ? text : "");
        fputs(",\n      \"imagem\": ", f);
        json_str(f, imgp);
        fputs(",\n      \"desbloqueada_em\": ", f);
        if (a[i].unlocked) { iso((time_t)a[i].unlocked, t, sizeof t); json_str(f, t); un++; }
        else fputs("null", f);
        fputs("\n    }", f);
    }
    fputs("\n  ]\n}\n", f);
    if (commit(f, tmp, path)) fprintf(stderr, "usf: export: cannot write %s\n", path);
    else fprintf(stderr, "usf: export: %s (%d achievements, %d unlocked)\n", path, n, un);
}

/* ---- the save mirror and saves.json ---- */
typedef struct { char *rel; const char *role; time_t mtime; long long size; } SaveFile;
static SaveFile *files;
static int nfiles, capfiles, changed;

static const char *role_of(const char *rel) {
    const char *b = strrchr(rel, '/');
    b = b ? b + 1 : rel;
    size_t n = strlen(b);
    if (!strncmp(rel, "achievements/", 13)) return "conquistas";
    if (!strncmp(rel, "remote/", 7)) {
        if (n > 2 && !strcmp(b + n - 2, ".0")) return "checksum";
        if (strstr(b, "_LIST") || strstr(b, "replays")) return "indice-replays";
        const char *u = strrchr(b, '_');
        if (u && u[1] && strspn(u + 1, "0123456789") == strlen(u + 1)) return "replay";
        return "progresso";
    }
    if (n > 8 && !strcmp(b + n - 8, ".ctrlsav")) return "controles";
    return "configuracao";
}
static void add_file(const char *rel, const struct stat *s) {
    if (nfiles == capfiles) {
        capfiles = capfiles ? capfiles * 2 : 1024;
        files = realloc(files, sizeof(SaveFile) * (size_t)capfiles);
    }
    files[nfiles++] = (SaveFile){strdup(rel), role_of(rel), s->st_mtime, (long long)s->st_size};
}
/* mirror one tree: <data>/<rel> -> <dir>/saves/<rel> */
static void mirror_tree(const char *rel) {
    char src[1400], dst[1400];
    snprintf(src, sizeof src, "%s/%s", g_data_dir, rel);
    snprintf(dst, sizeof dst, "%s/saves/%s", dir, rel);
    DIR *d = opendir(src);
    if (!d) return;
    mkdirs(dst);
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *nm = e->d_name;
        size_t n = strlen(nm);
        if (nm[0] == '.' || (n > 4 && !strcmp(nm + n - 4, ".tmp")) || !strcmp(nm, "raw_video")) continue;
        char r2[1000], s2[1400];
        snprintf(r2, sizeof r2, "%s/%s", rel, nm);
        snprintf(s2, sizeof s2, "%s/%s", g_data_dir, r2);
        struct stat s;
        if (stat(s2, &s)) continue;
        if (S_ISDIR(s.st_mode)) { mirror_tree(r2); continue; }
        if (!S_ISREG(s.st_mode)) continue;
        char d2[1400];
        snprintf(d2, sizeof d2, "%s/saves/%s", dir, r2);
        changed |= copy_if_changed(s2, d2);
        add_file(r2, &s);
    }
    closedir(d);
    d = opendir(dst);                                    /* files no longer in the source */
    while (d && (e = readdir(d))) {
        char s2[1400], d2[1400];
        snprintf(s2, sizeof s2, "%s/%s", src, e->d_name);
        snprintf(d2, sizeof d2, "%s/%s", dst, e->d_name);
        struct stat s;
        if (e->d_name[0] != '.' && e->d_type != DT_DIR && stat(s2, &s) && !unlink(d2)) changed = 1;
    }
    if (d) closedir(d);
}
static int by_rel(const void *a, const void *b) { return strcmp(((const SaveFile *)a)->rel, ((const SaveFile *)b)->rel); }
static void write_saves(void) {
    for (int i = 0; i < nfiles; i++) free(files[i].rel);
    nfiles = 0;
    mirror_tree("remote");
    mirror_tree(SETTINGS_REL);
    char p[1400], d[1400];
    struct stat s;
    ach_data_path(p, sizeof p, "state.json");
    snprintf(d, sizeof d, "%s/saves/achievements", dir);
    if (!stat(p, &s)) {
        mkdirs(d);
        snprintf(d, sizeof d, "%s/saves/achievements/state.json", dir);
        changed |= copy_if_changed(p, d);
        add_file("achievements/state.json", &s);
    }
    char path[1200], tmp[1300], t[32];
    snprintf(path, sizeof path, "%s/saves.json", dir);
    if (nfiles > 1) qsort(files, (size_t)nfiles, sizeof(SaveFile), by_rel);
    if (!changed && !stat(path, &s)) return;             /* nothing new: the old list stands */
    changed = 0;
    FILE *f = begin(path, tmp, sizeof tmp);
    if (!f) return;
    iso(time(NULL), t, sizeof t);
    fprintf(f, "{\n  \"jogo\": \"%s\",\n  \"versao\": 1,\n  \"atualizado_em\": \"%s\",\n  \"restaurar\": ", ACH_GAME, t);
    snprintf(p, sizeof p, "%s/restaurar", dir);
    json_str(f, p);
    fputs(",\n  \"saves\": [", f);
    for (int i = 0; i < nfiles; i++) {
        snprintf(p, sizeof p, "%s/saves/%s", dir, files[i].rel);
        iso(files[i].mtime, t, sizeof t);
        fprintf(f, "%s\n    { \"arquivo\": ", i ? "," : "");
        json_str(f, p);
        fprintf(f, ", \"papel\": \"%s\", \"modificado_em\": \"%s\", \"tamanho\": %lld }", files[i].role, t, files[i].size);
    }
    fputs("\n  ]\n}\n", f);
    if (commit(f, tmp, path)) fprintf(stderr, "usf: export: cannot write %s\n", path);
    else fprintf(stderr, "usf: export: %s (%d files)\n", path, nfiles);
}

/* ---- jogo.lock ---- */
static void write_lock(void) {
    char path[1200], tmp[1300], a[32], b[32];
    snprintf(path, sizeof path, "%s/jogo.lock", dir);
    FILE *f = begin(path, tmp, sizeof tmp);
    if (!f) return;
    iso(t_start, a, sizeof a);
    iso(time(NULL), b, sizeof b);
    fprintf(f, "{\"pid\":%d,\"iniciado_em\":\"%s\",\"pulso\":\"%s\"}\n", (int)getpid(), a, b);
    commit(f, tmp, path);
}

/* ---- the worker ---- */
static void *worker(void *arg) {
    (void)arg;
#ifdef __linux__
    setpriority(PRIO_PROCESS, (id_t)gettid(), 10);       /* below the game's threads */
#endif
    int64_t pulse = mono_ms() + 60000;
    pthread_mutex_lock(&mu);
    for (;;) {
        int64_t now = mono_ms(), due = pulse;
        if (saves_at && saves_at < due) due = saves_at;
        if (!want_ach && now < due) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            int64_t wait = due - now;
            ts.tv_sec += wait / 1000;
            ts.tv_nsec += (long)(wait % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&cv, &mu, &ts);
            continue;
        }
        int a = want_ach, s = saves_at && now >= saves_at, p = now >= pulse;
        want_ach = 0;
        if (s) saves_at = 0;
        if (p) pulse = now + 60000;
        pthread_mutex_unlock(&mu);
        if (a) write_achievements();
        if (s || p) write_saves();
        if (p) write_lock();
        pthread_mutex_lock(&mu);
    }
    return NULL;
}

static void pick_dir(void) {
    const char *e = getenv("USF_EXPORT");
    if (e && !strcmp(e, "0")) return;
    const char *over = getenv("USF_EXPORT_DIR");
    char want[1100] = "";
    if (over && *over) snprintf(want, sizeof want, "%s", over);
    else {
#ifdef __ANDROID__
        snprintf(want, sizeof want, "/storage/emulated/0/Documents/Stationz/" ACH_GAME);
#else
        const char *home = getenv("HOME") ? getenv("HOME") : "";
        char docs[900] = "";
        const char *x = getenv("XDG_DOCUMENTS_DIR");
        if (x && *x) snprintf(docs, sizeof docs, "%s", x);
        else {                                           /* XDG_DOCUMENTS_DIR="$HOME/Documentos" */
            char ud[1000], line[1024];
            snprintf(ud, sizeof ud, "%s/.config/user-dirs.dirs", home);
            FILE *f = fopen(ud, "r");
            while (f && fgets(line, sizeof line, f)) {
                char *q = strstr(line, "XDG_DOCUMENTS_DIR=\"");
                if (line[0] == '#' || !q) continue;
                q += 19;
                q[strcspn(q, "\"")] = 0;
                if (!strncmp(q, "$HOME", 5)) snprintf(docs, sizeof docs, "%s%s", home, q + 5);
                else snprintf(docs, sizeof docs, "%s", q);
            }
            if (f) fclose(f);
        }
        if (!docs[0]) snprintf(docs, sizeof docs, "%s/Documents", home);
        snprintf(want, sizeof want, "%s/Stationz/" ACH_GAME, docs);
#endif
    }
    if (mkdirs(want) || access(want, W_OK)) {
        fprintf(stderr, "usf: export: %s not writable, using <data>/export\n", want);
        snprintf(want, sizeof want, "%s/export", g_data_dir);
        if (mkdirs(want)) return;
    }
    if (!realpath(want, dir)) snprintf(dir, sizeof dir, "%s", want);
}

void ach_export_start(void) {
    if (started) return;
    started = 1;
    t_start = time(NULL);
    pick_dir();
    if (!dir[0]) return;
    fprintf(stderr, "usf: export folder %s\n", dir);
    write_lock();
    saves_at = mono_ms();                                /* the first mirror right away (in the worker) */
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, worker, NULL)) dir[0] = 0;
    pthread_attr_destroy(&at);
}
void ach_export_achievements(void) {
    if (!dir[0]) return;
    pthread_mutex_lock(&mu);
    want_ach = 1;
    saves_at = saves_at ? saves_at : mono_ms() + 2000;   /* state.json changed too */
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}
void ach_export_saves_changed(void) {
    if (!dir[0]) return;
    pthread_mutex_lock(&mu);
    saves_at = mono_ms() + 2000;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}
void ach_export_exit(void) {
    if (!dir[0]) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/jogo.lock", dir);
    unlink(path);
}
