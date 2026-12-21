/* Steam, offline: the steam_api.dll functions and the Steam interfaces (SDK of 2013: SteamUser017, SteamFriends014,
 * SteamUtils006, STEAMAPPS006, STEAMUSERSTATS011, STEAMREMOTESTORAGE012, SteamMatchMaking009, SteamNetworking005).
 *
 * Why: there is no Steam client on Android, and the port plays offline. The game is still read from the user's own
 * Steam installation. SteamAPI_Init succeeds, the user is "logged on" with a fixed local id, every DLC counts as
 * owned except costume packs whose folder is not in the game folder (apps_owned), stats are "received" (the game waits for that callback); lobbies and P2P answer
 * "nothing" unless online play over our own network is on (net.h). Remote Storage (the game's progress and replays) is local files
 * in <data>/remote/, each written atomically, and every write tells the export for other apps (ach_export.c).
 * Callbacks are queued (steam_post_callback) and delivered by SteamAPI_RunCallbacks through CCallbackBase's
 * Run(void *), which is vtable slot 1 (MSVC puts the overloads in reverse order: slot 0 is Run(p, bIOFailure,
 * hCall), used for call results). Achievements: steam_stats.c (ISteamUserStats011); user, friends, utils:
 * steam_user.c; online play over our own network (net.h): steam_matchmaking.c and steam_networking.c.
 * Interfaces from a SteamMethod table (steam_interface) pop the exact argument count of each named method; unknown
 * slots, and the interfaces still built here from plain tables, pop what their call site pushed.
 * What it does not do: a real Steam cloud or Steam itself. Unknown methods are logged once ("NOT IMPLEMENTED").
 */
#include <dirent.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ach.h"
#include "net.h"
#include "steam.h"

#define APP_ID STEAM_APP_ID

static uint32_t o_apps, o_storage, o_client;

/* ---- callbacks and call results ----
 * A callback goes to every CCallback registered for its id, through Run(void *) (slot 1). A call result
 * (SteamAPICall_t, from CreateLobby / JoinLobby / RequestLobbyList...) goes to the CCallResult registered for its handle
 * through Run(void *, bool bIOFailure, SteamAPICall_t) (slot 0), and to the CCallbacks of its id too, as Steam does.
 * Results are also kept for ISteamUtils::GetAPICallResult. Posting may happen on any thread (the lock); delivery is on
 * the thread that calls SteamAPI_RunCallbacks. */
typedef struct { uint32_t obj; int id; } Cb;
static Cb cbs[256];
static int ncbs;
typedef struct { uint32_t obj; uint64_t call; } CallReg;
static CallReg regs[64];
static int nregs;
typedef struct { int id; uint32_t data; uint64_t call; uint32_t size; int age; } Pending;
static Pending pend[128];
static int npend;
typedef struct { uint64_t call; int id; uint32_t size; uint8_t data[64]; } Done;
static Done done[32];
static int ndone;
static uint64_t next_call = 0x5500000000000001ull;
static pthread_mutex_t cb_mu = PTHREAD_MUTEX_INITIALIZER;

uint32_t x_SteamAPI_RegisterCallback(CPU *c, uint32_t a) {
    (void)c;
    if (ncbs < 256) cbs[ncbs++] = (Cb){ARG(0), (int)ARG(1)};
    usf_log("Steam RegisterCallback %08x id %d\n", ARG(0), (int)ARG(1));
    return 0;
}
uint32_t x_SteamAPI_UnregisterCallback(CPU *c, uint32_t a) {
    (void)c;
    for (int i = 0; i < ncbs; i++) if (cbs[i].obj == ARG(0)) cbs[i] = cbs[--ncbs];
    return 0;
}
uint32_t x_SteamAPI_RegisterCallResult(CPU *c, uint32_t a) {    /* (CCallbackBase *, SteamAPICall_t) */
    (void)c;
    uint64_t h = ARG(1) | (uint64_t)ARG(2) << 32;
    pthread_mutex_lock(&cb_mu);
    if (nregs < 64) regs[nregs++] = (CallReg){ARG(0), h};
    pthread_mutex_unlock(&cb_mu);
    net_log("RegisterCallResult %08x call %llx\n", ARG(0), (unsigned long long)h);
    return 0;
}
uint32_t x_SteamAPI_UnregisterCallResult(CPU *c, uint32_t a) {
    (void)c;
    uint64_t h = ARG(1) | (uint64_t)ARG(2) << 32;
    pthread_mutex_lock(&cb_mu);
    for (int i = 0; i < nregs; i++) if (regs[i].obj == ARG(0) && regs[i].call == h) regs[i--] = regs[--nregs];
    pthread_mutex_unlock(&cb_mu);
    return 0;
}

void steam_post_callback(int id, uint32_t data) {
    pthread_mutex_lock(&cb_mu);
    if (npend < 128) pend[npend++] = (Pending){id, data, 0, gsize(data), 0};
    else gfree(data);
    pthread_mutex_unlock(&cb_mu);
}
void steam_post(int id, const void *data, uint32_t size) {
    uint32_t p = gcalloc(size < 4 ? 4 : size);
    memcpy(HOST(p), data, size);
    steam_post_callback(id, p);
}
uint64_t steam_call_new(void) {
    pthread_mutex_lock(&cb_mu);
    uint64_t h = next_call++;
    pthread_mutex_unlock(&cb_mu);
    return h;
}
void steam_call_done(uint64_t call, int id, const void *data, uint32_t size) {
    uint32_t p = gcalloc(size < 4 ? 4 : size);
    memcpy(HOST(p), data, size);
    pthread_mutex_lock(&cb_mu);
    if (npend < 128) pend[npend++] = (Pending){id, p, call, size, 0};
    else gfree(p);
    Done *d = &done[ndone < 32 ? ndone++ : (int)(call % 32)];
    d->call = call;
    d->id = id;
    d->size = size < 64 ? size : 64;
    memcpy(d->data, data, d->size);
    pthread_mutex_unlock(&cb_mu);
    net_log("call %llx done: callback %d, %u bytes\n", (unsigned long long)call, id, size);
}
int steam_call_result(uint64_t call, int *id, void *out, uint32_t cap) {
    int ok = 0;
    pthread_mutex_lock(&cb_mu);
    for (int i = 0; i < ndone; i++)
        if (done[i].call == call) {
            ok = 1;
            if (id) *id = done[i].id;
            if (out) memcpy(out, done[i].data, cap < done[i].size ? cap : done[i].size);
        }
    pthread_mutex_unlock(&cb_mu);
    return ok;
}
uint32_t steam_callback_obj(int id) {
    for (int i = 0; i < ncbs; i++) if (cbs[i].id == id) return cbs[i].obj;
    return 0;
}

uint32_t x_SteamAPI_RunCallbacks(CPU *c, uint32_t a) {
    (void)a;
    steam_mm_tick(c);                                          /* network events become callbacks first */
    pthread_mutex_lock(&cb_mu);
    int n = npend;
    Pending local[128];
    memcpy(local, pend, sizeof(Pending) * (size_t)n);
    npend = 0;
    pthread_mutex_unlock(&cb_mu);
    for (int k = 0; k < n; k++) {
        Pending *p = &local[k];
        if (p->call) {                                         /* the CCallResult waiting for this handle */
            uint32_t obj = 0;
            pthread_mutex_lock(&cb_mu);
            for (int i = 0; i < nregs; i++)
                if (regs[i].call == p->call) { obj = regs[i].obj; regs[i] = regs[--nregs]; break; }
            pthread_mutex_unlock(&cb_mu);
            if (!obj && ++p->age < 300) {                      /* not registered yet: keep it a few seconds */
                pthread_mutex_lock(&cb_mu);
                if (npend < 128) { pend[npend++] = *p; p->data = 0; }
                pthread_mutex_unlock(&cb_mu);
                continue;
            }
            if (obj) {
                net_log("call result %d (call %llx) -> %08x\n", p->id, (unsigned long long)p->call, obj);
                guest_thiscall(c, obj, R32(R32(obj)), 4, p->data, 0u, (uint32_t)p->call, (uint32_t)(p->call >> 32));
            }
        }
        for (int i = 0; i < ncbs; i++)
                if (cbs[i].id == p->id) {
                    uint32_t vt = R32(cbs[i].obj);
                    usf_log("Steam callback %d -> %08x\n", p->id, cbs[i].obj);
                    guest_thiscall(c, cbs[i].obj, R32(vt + 4), 1, p->data);   /* CCallbackBase::Run(void *) */
                }
        if (p->data) gfree(p->data);
    }
    steam_stats_tick(c);
    return 0;
}

uint32_t x_SteamAPI_Init(CPU *c, uint32_t a) {
    (void)c; (void)a;
    fprintf(stderr, "usf: Steam offline layer up\n");
    ach_export_start();                                        /* the folder other apps read (ach_export.c) */
    return 1;
}
uint32_t x_SteamAPI_RestartAppIfNecessary(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t x_SteamAPI_Shutdown(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }

/* ---- methods (thiscall: `a` points at the stack arguments, `this` is in ecx) ---- */
static uint32_t ret0(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
static uint32_t ret1(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }


static uint32_t str_english;
static uint32_t guest_str(uint32_t *slot, const char *s) {
    if (!*slot) { *slot = gmalloc((uint32_t)strlen(s) + 1); memcpy(HOST(*slot), s, strlen(s) + 1); }
    return *slot;
}
static uint32_t apps_GetCurrentGameLanguage(CPU *c, uint32_t a) { (void)c; (void)a; return guest_str(&str_english, "english"); }
/* BIsSubscribedApp / BIsDlcInstalled: an app id is owned unless it is a costume pack whose files are not in the
 * game folder. The game asks for 39 ids at start (the table at 0xA4FE40); each costume pack unlocks one costume
 * number for a list of characters (0x4165B0: 45790 -> ZGF, ...): 45790-45798 the 4th costume, in dlc/02_costume;
 * 308261-308269, 331350-331358, 344170-344178 the 5th, 6th and 7th, in dlc/04_costume (costumes 1-3 are in
 * resource/). The phone package leaves both folders out (5 GB): answering "owned" made the game load an online
 * opponent's costume it does not have and hang on the loading screen (reported with Akuma). Told the truth, the game
 * shows such an opponent in a costume it has, as the PC game does without the packs. 301660 / 306610 (Ultra) and the
 * rest stay owned. */
static uint32_t apps_owned(CPU *c, uint32_t a) {
    (void)c;
    uint32_t id = ARG(0);
    const char *dir = id >= 45790 && id <= 45798 ? "dlc/02_costume"
                    : (id >= 308261 && id <= 308269) || (id >= 331350 && id <= 331358) || (id >= 344170 && id <= 344178)
                    ? "dlc/04_costume" : NULL;
    if (!dir || getenv("USF_DLC_ALL")) return 1;            /* USF_DLC_ALL=1 (tests): every pack owned */
    static int have[2] = {-1, -1};
    int k = dir[5] == '2' ? 0 : 1;
    if (have[k] < 0) {
        char p[1200];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", g_game_dir, dir);
        have[k] = !stat(p, &st) && S_ISDIR(st.st_mode);
        fprintf(stderr, "usf: steam: costume packs in %s: %s\n", dir, have[k] ? "owned" : "not in the game folder");
    }
    return (uint32_t)have[k];
}

#define NSLOTS 96
/* ---- ISteamRemoteStorage012 as local files (~/.local/share/usfiv-pc/remote/<name>) ---- */
static void rs_path(uint32_t name, char *out, size_t n) {
    char nm[256];
    snprintf(nm, sizeof nm, "%s", STR(name));
    for (char *q = nm; *q; q++) if (*q == '/' || *q == '\\') *q = '_';
    snprintf(out, n, "%s/remote", g_data_dir);
    mkdir(out, 0755);
    size_t l = strlen(out);
    snprintf(out + l, n - l, "/%s", nm);
}
static int rs_skip(const char *nm) {                           /* not a cloud file: dot files, a crash's .tmp */
    size_t n = strlen(nm);
    return nm[0] == '.' || (n > 4 && !strcmp(nm + n - 4, ".tmp"));
}
static uint32_t rs_write(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    rs_path(ARG(0), p, sizeof p);
    char tmp[600];                                             /* atomic: a crash never leaves half a save */
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    size_t w = fwrite(HOST(ARG(1)), 1, ARG(2), f);
    int ok = (fclose(f) == 0) & (w == ARG(2));
    if (!ok || rename(tmp, p)) { unlink(tmp); return 0; }
    usf_log("Steam cloud write %s (%u bytes)\n", p, ARG(2));
    ach_export_saves_changed();
    return 1;
}
static uint32_t rs_read(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    rs_path(ARG(0), p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    size_t r = fread(HOST(ARG(1)), 1, ARG(2), f);
    fclose(f);
    return (uint32_t)r;
}
static uint32_t rs_size(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    struct stat st;
    rs_path(ARG(0), p, sizeof p);
    return stat(p, &st) ? 0u : (uint32_t)st.st_size;
}
static uint32_t rs_exists(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    struct stat st;
    rs_path(ARG(0), p, sizeof p);
    return stat(p, &st) == 0;
}
static uint32_t rs_delete(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    rs_path(ARG(0), p, sizeof p);
    int ok = unlink(p) == 0;
    if (ok) ach_export_saves_changed();
    return ok;
}
static uint32_t rs_timestamp(CPU *c, uint32_t a) {
    (void)c;
    char p[512];
    struct stat st;
    rs_path(ARG(0), p, sizeof p);
    if (stat(p, &st)) { c->edx = 0; return 0; }
    c->edx = 0;                                                /* int64: edx:eax */
    return (uint32_t)st.st_mtime;
}
static uint32_t rs_quota(CPU *c, uint32_t a) { (void)c; W32(ARG(0), 100u << 20); W32(ARG(1), 90u << 20); return 1; }
static uint32_t rs_count(CPU *c, uint32_t a) {
    (void)c; (void)a;
    char d[512];
    snprintf(d, sizeof d, "%s/remote", g_data_dir);
    DIR *dir = opendir(d);
    uint32_t n = 0;
    if (dir) { struct dirent *e; while ((e = readdir(dir))) if (!rs_skip(e->d_name)) n++; closedir(dir); }
    return n;
}
static uint32_t rs_name_and_size(CPU *c, uint32_t a) {
    (void)c;
    static uint32_t buf;
    if (!buf) buf = gmalloc(260);
    char d[512];
    snprintf(d, sizeof d, "%s/remote", g_data_dir);
    DIR *dir = opendir(d);
    uint32_t i = 0;
    W8(buf, 0);
    if (ARG(1)) W32(ARG(1), 0);
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (rs_skip(e->d_name)) continue;
            if (i++ == ARG(0)) {
                snprintf((char *)HOST(buf), 260, "%s", e->d_name);
                char p[800];
                struct stat st;
                snprintf(p, sizeof p, "%s/%s", d, e->d_name);
                if (ARG(1) && !stat(p, &st)) W32(ARG(1), (uint32_t)st.st_size);
                break;
            }
        }
        closedir(dir);
    }
    return buf;
}
static HleFn t_storage[NSLOTS] = {[0] = rs_write, [1] = rs_read, [2] = ret1, [3] = rs_delete, [10] = rs_exists,
                                  [11] = ret1, [12] = rs_size, [13] = rs_timestamp, [15] = rs_count,
                                  [16] = rs_name_and_size, [17] = rs_quota, [18] = ret1, [19] = ret1};
static HleFn t_apps[NSLOTS] = {[0] = ret1, [1] = ret0, [2] = ret0, [3] = ret0, [4] = apps_GetCurrentGameLanguage,
                               [6] = apps_owned, [7] = apps_owned, [19] = ret1};   /* subscribed, DLC installed */
static HleFn t_none[NSLOTS];

static uint32_t get(uint32_t *slot, const char *name, HleFn *t) {
    if (!*slot) *slot = obj_new(name, NSLOTS, t, 16);
    return *slot;
}
uint32_t steam_interface(uint32_t *obj, const char *iface, const SteamMethod *m, int n) {
    if (*obj) return *obj;
    uint32_t vt = gcalloc(4u * NSLOTS);
    for (int slot = 0; slot < NSLOTS; slot++) {
        const SteamMethod *k = NULL;
        for (int i = 0; i < n; i++) if (m[i].slot == slot) k = &m[i];
        char label[64];
        if (k) snprintf(label, sizeof label, "%s::%s", iface, k->name);
        else snprintf(label, sizeof label, "%s::%d", iface, slot);
        int exact = k && k->nargs >= 0;
        W32(vt + 4u * (uint32_t)slot, usf_thunk_fn(label, k ? k->fn : NULL, exact ? k->nargs : 0,
                                                   exact ? CONV_STDCALL : CONV_CALLSITE));
        if (k) usf_log("Steam %s::%d = %s%s\n", iface, slot, k->name, k->fn ? "" : " (returns 0)");
    }
    *obj = gcalloc(16);
    W32(*obj, vt);
    return *obj;
}
uint32_t x_SteamApps(CPU *c, uint32_t a) { (void)c; (void)a; return get(&o_apps, "ISteamApps006", t_apps); }
uint32_t x_SteamRemoteStorage(CPU *c, uint32_t a) { (void)c; (void)a; return get(&o_storage, "ISteamRemoteStorage012", t_storage); }
uint32_t x_SteamClient(CPU *c, uint32_t a) { (void)c; (void)a; return get(&o_client, "ISteamClient012", t_none); }
