/* ISteamUserStats011, offline: the game's achievements kept in our data folder, with the callbacks the game waits for.
 *
 * What it does: the game's AchievementEngine_Steam (study 1.1) asks for the stats (slot 0: we post 1101
 * UserStatsReceived_t), reads the 67 achievements (slot 6 GetAchievement, slot 12 GetAchievementDisplayAttribute
 * "name" / "desc"), and when its own condition fires it calls SetAchievement (slot 7) and, the next frame,
 * StoreStats (slot 10). StoreStats writes the store <data>/achievements/state.json atomically
 * ({"version":1,"unlocked":{"ACH_ID_X":<Unix seconds>}}), posts 1102 UserStatsStored_t and one 1103
 * UserAchievementStored_t per new unlock (the game then logs "Achievement '...' unlocked!"), shows the toast (the
 * last of a store that leaves every achievement unlocked is the gold "100%" one) and
 * refreshes the export for other apps (ach_export.c). Names and descriptions come from the user's Steam schema
 * (steam_schema.c) in the chosen language; without it, the id made readable. Strings handed to the game are guest
 * copies made once (134 calls per boot) and never NULL (the game formats them with "%s").
 * Test switches: USF_ACH_TEST=ACH_ID_X[,ACH_ID_Y] unlocks them USF_ACH_TEST_MS (default 4000) ms after the stats
 * arrived, by calling the game's own unlock (0x409600) on its engine, so the path is the game's: SetAchievement,
 * StoreStats, the callbacks. USF_ACH_RESET=1 starts from an empty store.
 * Leaderboards: steam_leaderboards.c (empty boards, through the same table).
 * What it does not do: numeric stats (the game uses none), progress callbacks (the game has none), or
 * talk to a real Steam.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ach.h"
#include "steam.h"

#define ENGINE_UNLOCK 0x409600u      /* AchievementEngine_Steam::Unlock(int index), thiscall, ret 4 */
#define ENGINE_STATS 0x18u           /* engine + 0x18: its ISteamUserStats pointer */
#define ENGINE_TABLE 0x1cu           /* engine + 0x1c: 67 entries of 0x18c bytes, +4 the API name pointer */
#define ENGINE_ENTRY 0x18cu
#define ENGINE_COUNT 0x43

static uint32_t o_stats;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;   /* the store: the game thread and the export worker */
static AchState st[ACH_MAX];
static uint8_t pending[ACH_MAX];     /* set since the last StoreStats: 1103 + toast to come */
static uint32_t g_name[ACH_MAX], g_desc[ACH_MAX], g_empty;
static int nst, inited, dirty, received;
static int64_t t_received;           /* ms, when 1101 was delivered */
static int n_get, n_get_set, n_attr, n_attr_empty;   /* the boot read, for the log (a test oracle) */

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

const char *ach_data_path(char *out, int n, const char *rel) {
    snprintf(out, (size_t)n, "%s/achievements%s%s", g_data_dir, rel && *rel ? "/" : "", rel ? rel : "");
    return out;
}

/* ---- the store ---- */
static int find(const char *id) {
    for (int i = 0; i < nst; i++) if (!strcmp(st[i].id, id)) return i;
    return -1;
}
static int add(const char *id, const AchDef *def) {      /* an id without a schema entry is copied */
    int i = find(id);
    if (i >= 0 || nst >= ACH_MAX) return i;
    st[nst] = (AchState){def ? def->id : strdup(id), def, 0};
    return nst++;
}
static void load_state(void) {
    char p[1200];
    FILE *f = fopen(ach_data_path(p, sizeof p, "state.json"), "rb");
    if (!f) return;
    char *s = calloc(1, 65536);
    size_t n = s ? fread(s, 1, 65535, f) : 0;
    fclose(f);
    char *q = n ? strstr(s, "\"unlocked\"") : NULL;
    if (q) q = strchr(q, '{');
    while (q && *q && *q != '}') {                        /* "ACH_ID_X": 1764446400, ... */
        char *k = strchr(q, '"'), *close = strchr(q, '}');
        if (!k || (close && close < k)) break;
        char *ke = strchr(k + 1, '"');
        if (!ke) break;
        *ke = 0;
        char *v = strchr(ke + 1, ':');
        if (!v) break;
        long long t = strtoll(v + 1, &q, 10);
        int i = add(k + 1, schema_find(k + 1));
        if (i >= 0 && t > 0) st[i].unlocked = t;
    }
    free(s);
}
/* atomic: state.json.tmp, fsync, rename (a crash leaves the old file or the new one, never half of one) */
static int save_state(void) {
    char p[1200], tmp[1300];
    ach_data_path(p, sizeof p, "");
    mkdir(p, 0755);
    ach_data_path(p, sizeof p, "state.json");
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    fprintf(f, "{\n  \"version\": 1,\n  \"unlocked\": {");
    int k = 0;
    for (int i = 0; i < nst; i++)
        if (st[i].unlocked) fprintf(f, "%s\n    \"%s\": %lld", k++ ? "," : "", st[i].id, (long long)st[i].unlocked);
    fprintf(f, "%s}\n}\n", k ? "\n  " : "");
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, p)) { unlink(tmp); return -1; }
    return 0;
}
static void init(void) {
    if (inited) return;
    inited = 1;
    schema_load();
    for (int i = 0; i < schema_count(); i++) add(schema_get(i)->id, schema_get(i));
    if (getenv("USF_ACH_RESET")) {
        char p[1200];
        unlink(ach_data_path(p, sizeof p, "state.json"));
    } else load_state();
    int u = 0;
    for (int i = 0; i < nst; i++) u += st[i].unlocked != 0;
    fprintf(stderr, "usf: achievements: %d known, %d unlocked\n", nst, u);
}
/* the export worker's view: a copy under the lock (ids and schema entries live as long as the process) */
int ach_list(AchState *out, int max) {
    pthread_mutex_lock(&mu);
    int n = nst < max ? nst : max;
    memcpy(out, st, sizeof(AchState) * (size_t)n);
    pthread_mutex_unlock(&mu);
    return n;
}
/* an id the game asks about: known from the schema, or (without one) any ACH_* name the game uses */
static int lookup(uint32_t name) {
    if (!name) return -1;
    const char *id = STR(name);
    int i = find(id);
    if (i < 0 && !schema_count() && !strncmp(id, "ACH_", 4) && strlen(id) < 128) {
        pthread_mutex_lock(&mu);
        i = add(id, NULL);
        pthread_mutex_unlock(&mu);
    }
    return i;
}

/* ---- the methods (thiscall: `a` points at the stack arguments) ---- */
static uint32_t gstr(uint32_t *slot, const char *s) {
    if (!*slot) {
        size_t n = strlen(s) + 1;
        *slot = gmalloc((uint32_t)n);
        memcpy(HOST(*slot), s, n);
    }
    return *slot;
}
static uint32_t m_RequestCurrentStats(CPU *c, uint32_t a) {
    (void)c; (void)a;
    init();
    uint32_t p = gcalloc(24);                            /* UserStatsReceived_t, pack(8) */
    W32(p, STEAM_APP_ID); W32(p + 4, 0);                 /* m_nGameID */
    W32(p + 8, 1);                                       /* m_eResult = k_EResultOK */
    W32(p + 16, STEAM_ID_LO); W32(p + 20, STEAM_ID_HI);  /* m_steamIDUser (8-aligned) */
    steam_post_callback(1101, p);
    received = 1;
    return 1;
}
static uint32_t m_GetStat(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W32(ARG(1), 0); return 0; }   /* no stats */
static uint32_t m_GetAchievement(CPU *c, uint32_t a) {   /* (name, bool *achieved) */
    (void)c;
    init();
    int i = lookup(ARG(0));
    if (ARG(1)) W8(ARG(1), i >= 0 && st[i].unlocked ? 1 : 0);
    n_get++;
    n_get_set += i >= 0 && st[i].unlocked;
    return i >= 0;
}
static uint32_t m_GetAchievementAndUnlockTime(CPU *c, uint32_t a) {   /* (name, bool *achieved, uint32 *time) */
    uint32_t r = m_GetAchievement(c, a);
    int i = lookup(ARG(0));
    if (ARG(2)) W32(ARG(2), i >= 0 ? (uint32_t)st[i].unlocked : 0);
    return r;
}
static uint32_t m_SetAchievement(CPU *c, uint32_t a) {   /* (name) */
    (void)c;
    init();
    int i = lookup(ARG(0));
    if (i < 0) { fprintf(stderr, "usf: achievements: unknown %s\n", ARG(0) ? STR(ARG(0)) : "(null)"); return 0; }
    if (!st[i].unlocked) {
        pthread_mutex_lock(&mu);
        st[i].unlocked = (int64_t)time(NULL);
        pending[i] = 1;
        dirty = 1;
        pthread_mutex_unlock(&mu);
        fprintf(stderr, "usf: achievements: SetAchievement %s\n", st[i].id);
    }
    return 1;
}
static uint32_t m_ClearAchievement(CPU *c, uint32_t a) {
    (void)c;
    init();
    int i = lookup(ARG(0));
    if (i < 0) return 0;
    pthread_mutex_lock(&mu);
    if (st[i].unlocked) dirty = 1;
    st[i].unlocked = 0;
    pending[i] = 0;
    pthread_mutex_unlock(&mu);
    return 1;
}
static void announce(int i, int gold) {                 /* the toast for one new unlock */
    char title[160], icon[1400] = "";
    const char *t = ach_text(st[i].def, 0), *d = ach_text(st[i].def, 1);
    if (t) snprintf(title, sizeof title, "%s", t);
    else ach_readable_id(st[i].id, title, sizeof title);
    if (st[i].def && st[i].def->icon) {                  /* the pack's decoded copy: icons/<sha1>.ppm */
        char rel[200];
        snprintf(rel, sizeof rel, "icons/%s", st[i].def->icon);
        char *dot = strrchr(rel, '.');
        if (dot) strcpy(dot, ".ppm");
        ach_data_path(icon, sizeof icon, rel);
    }
    ach_toast_push(title, d, icon[0] ? icon : NULL, gold);
}
static uint32_t m_StoreStats(CPU *c, uint32_t a) {
    (void)c; (void)a;
    init();
    if (dirty) {
        pthread_mutex_lock(&mu);
        int bad = save_state();
        pthread_mutex_unlock(&mu);
        if (bad) { fprintf(stderr, "usf: achievements: cannot write state.json (%s)\n", strerror(errno)); return 0; }
        dirty = 0;
    }
    uint32_t p = gcalloc(16);                            /* UserStatsStored_t */
    W32(p, STEAM_APP_ID); W32(p + 8, 1);
    steam_post_callback(1102, p);
    int any = 0, all = nst > 0, last = -1;
    for (int i = 0; i < nst; i++) {
        all &= st[i].unlocked != 0;
        if (pending[i]) last = i;                        /* with all unlocked: the one that completed 100% */
    }
    for (int i = 0; i < nst; i++) {
        if (!pending[i]) continue;
        pending[i] = 0;
        any = 1;
        uint32_t q = gcalloc(0x98);                      /* UserAchievementStored_t */
        W32(q, STEAM_APP_ID);
        W8(q + 8, 0);                                    /* m_bGroupAchievement */
        snprintf((char *)HOST(q + 9), 128, "%s", st[i].id);   /* m_rgchAchievementName[128] */
        W32(q + 0x8c, 0); W32(q + 0x90, 0);              /* m_nCurProgress, m_nMaxProgress: 0 = unlocked */
        steam_post_callback(1103, q);
        announce(i, all && i == last);
    }
    if (any) ach_export_achievements();
    return 1;
}
static uint32_t m_GetAchievementDisplayAttribute(CPU *c, uint32_t a) {   /* (name, key) -> const char * */
    (void)c;
    init();
    int i = lookup(ARG(0));
    const char *key = ARG(1) ? STR(ARG(1)) : "";
    n_attr++;
    if (i < 0) { n_attr_empty++; return gstr(&g_empty, ""); }
    if (!strcmp(key, "hidden")) {
        static uint32_t s0, s1;
        return st[i].def && st[i].def->hidden ? gstr(&s1, "1") : gstr(&s0, "0");
    }
    int desc = !strcmp(key, "desc");
    if (!desc && strcmp(key, "name")) return gstr(&g_empty, "");
    const char *t = ach_text(st[i].def, desc);
    char readable[160];
    if (!t) {
        if (desc) t = "";
        else { ach_readable_id(st[i].id, readable, sizeof readable); t = readable; }
    }
    return gstr(desc ? &g_desc[i] : &g_name[i], t);
}

static const SteamMethod k_stats[] = {
    {0, "RequestCurrentStats", m_RequestCurrentStats, 0},
    {1, "GetStat(float)", m_GetStat, 2}, {2, "GetStat(int)", m_GetStat, 2},
    {3, "SetStat(float)", NULL, 2}, {4, "SetStat(int)", NULL, 2},
    {6, "GetAchievement", m_GetAchievement, 2},
    {7, "SetAchievement", m_SetAchievement, 1},
    {8, "ClearAchievement", m_ClearAchievement, 1},
    {9, "GetAchievementAndUnlockTime", m_GetAchievementAndUnlockTime, 3},
    {10, "StoreStats", m_StoreStats, 0},
    {11, "GetAchievementIcon", NULL, 1},                    /* 0: no image handle (the game never asks) */
    {12, "GetAchievementDisplayAttribute", m_GetAchievementDisplayAttribute, 2},
    {22, "FindOrCreateLeaderboard", lb_FindOrCreateLeaderboard, 3},       /* steam_leaderboards.c */
    {23, "FindLeaderboard", lb_FindLeaderboard, 1},
    {24, "GetLeaderboardName", lb_GetLeaderboardName, 2},
    {25, "GetLeaderboardEntryCount", lb_GetLeaderboardEntryCount, 2},
    {28, "DownloadLeaderboardEntries", lb_Download, 5},
    {29, "DownloadLeaderboardEntriesForUsers", lb_Download, 4},
    {30, "GetDownloadedLeaderboardEntry", lb_GetDownloadedLeaderboardEntry, 6},
    {31, "UploadLeaderboardScore", lb_UploadLeaderboardScore, 6},
    {32, "AttachLeaderboardUGC", lb_AttachLeaderboardUGC, 4},
};
uint32_t x_SteamUserStats(CPU *c, uint32_t a) {
    (void)c; (void)a;
    return steam_interface(&o_stats, "ISteamUserStats011", k_stats, (int)(sizeof k_stats / sizeof k_stats[0]));
}

/* ---- after each SteamAPI_RunCallbacks ---- */
static void test_unlock(CPU *c, const char *id) {
    uint32_t cb = steam_callback_obj(1101);              /* CCallback<Engine, UserStatsReceived_t>: +12 m_pObj */
    uint32_t eng = cb ? R32(cb + 12) : 0;
    if (eng && R32(eng + ENGINE_STATS) == o_stats)
        for (int k = 0; k < ENGINE_COUNT; k++) {
            uint32_t nm = R32(eng + ENGINE_TABLE + ENGINE_ENTRY * (uint32_t)k + 4);
            if (nm && !strcmp(STR(nm), id)) {
                fprintf(stderr, "usf: USF_ACH_TEST: the game's unlock of %s (index %d)\n", id, k);
                guest_thiscall(c, eng, ENGINE_UNLOCK, 1, (uint32_t)k);
                return;
            }
        }
    fprintf(stderr, "usf: USF_ACH_TEST: %s is not in the game's table\n", id);
}
void steam_stats_tick(CPU *c) {
    static int exported, tested;
    if (!received) return;
    if (!t_received) { t_received = now_ms(); return; }   /* 1101 delivered in this pump */
    if (!exported) {                                     /* the game read its table: the boot export */
        exported = 1;
        fprintf(stderr, "usf: achievements: the game read %d (%d unlocked), %d display attributes (%d unknown)\n",
                n_get, n_get_set, n_attr, n_attr_empty);
        ach_export_achievements();
    }
    if (tested) return;
    const char *list = getenv("USF_ACH_TEST");
    if (!list) { tested = 1; return; }
    const char *ms = getenv("USF_ACH_TEST_MS");
    if (now_ms() - t_received < (ms ? atoll(ms) : 4000)) return;
    tested = 1;
    char id[128];
    for (const char *p = list; *p;) {
        size_t n = strcspn(p, ",");
        snprintf(id, sizeof id, "%.*s", (int)n, p);
        if (id[0]) test_unlock(c, id);
        p += n;
        if (*p) p++;
    }
}
