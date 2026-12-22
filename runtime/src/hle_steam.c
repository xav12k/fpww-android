/* Steam, offline: the functions CSteamworks.dll and steam_api.dll export (all cdecl), found by name.
 *
 * What it does: answers "Steam is running, one local user, no network", so the game reaches its menus. Everything not
 * listed here returns 0 and is named once in the log.
 * DLC is reported as installed when Steam's own list of the player's downloads says so (below).
 * What it does not do: talk to Steam, or own anything on the player's behalf.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "hle.h"

/* ---- the player's DLC ----
 * Steam writes steamapps/appmanifest_564230.acf on the player's PC: which downloads of the game are installed, and for
 * each DLC's download the DLC's app id ("dlcappid"). The player copies that file along with the game: into the game's
 * folder, next to it, with the launcher's "Add DLC", or as it is on the PC (steamapps/common/<game>, the file in steamapps). Its text is
 * "key" "value" and "key" { ... }. */
#define APP 564230u
static uint32_t owned[64];
static int nowned;

static int token(const char **p, char *out, size_t n) {       /* '"' (text in out), '{', '}' or 0 at the end */
    const char *q = *p;
    while (*q && *q != '"' && *q != '{' && *q != '}') q++;
    if (!*q) { *p = q; return 0; }
    int k = *q++;
    if (k == '"') {
        size_t l = 0;
        for (; *q && *q != '"'; q++) { if (*q == '\\' && q[1]) q++; if (l + 1 < n) out[l++] = *q; }
        out[l] = 0;
        if (*q) q++;
    }
    *p = q;
    return k;
}
int steam_manifest_dlc(const char *text, uint32_t *ids, int max);
int steam_manifest_dlc(const char *text, uint32_t *ids, int max) {        /* how many; -1: not this game's file */
    char key[256] = "", v[1024], path[8][64], off[1024] = "";
    int depth = 0, n = 0, have = 0, right = 0, k;
    const char *p = text;
    while ((k = token(&p, v, sizeof v))) {
        if (k == '{') { if (depth < 8) snprintf(path[depth], sizeof path[0], "%s", key); depth++; have = 0; continue; }
        if (k == '}') { if (depth) depth--; have = 0; continue; }
        if (!have) { snprintf(key, sizeof key, "%s", v); have = 1; continue; }
        have = 0;
        if (depth == 1 && !strcasecmp(key, "appid")) right = strtoul(v, NULL, 10) == APP;
        if (depth == 3 && !strcasecmp(path[1], "InstalledDepots") && !strcasecmp(key, "dlcappid") && n < max) ids[n++] = (uint32_t)strtoul(v, NULL, 10);
        if (!strcasecmp(key, "DisabledDLC")) snprintf(off, sizeof off, ",%s,", v);                 /* switched off in Steam */
    }
    if (!right) return -1;
    int m = 0;
    for (int i = 0; i < n; i++) {
        char t[16];
        snprintf(t, sizeof t, ",%u,", ids[i]);
        if (ids[i] && !strstr(off, t)) ids[m++] = ids[i];
    }
    return m;
}
static void find_dlc(void) {
    static const char *const at[] = {"", "", "/..", "/../.."};   /* our data first: the launcher's "Add DLC" puts it there */
    char p[1200];
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof p, "%s%s/appmanifest_%u.acf", i ? g_game_dir : g_data_dir, at[i], APP);
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        char *b = calloc(1, 1 << 18);
        if (b && fread(b, 1, (1 << 18) - 1, f)) { int n = steam_manifest_dlc(b, owned, 64); if (n >= 0) { nowned = n; fclose(f); free(b); fprintf(stderr, "usf: Steam: %d DLC packs in %s\n", n, p); return; } }
        free(b);
        fclose(f);
    }
    fprintf(stderr, "usf: Steam: no appmanifest_%u.acf with the game: no DLC\n", APP);
}
static int is_owned_dlc(uint32_t app) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, find_dlc);
    int ok = 0;
    for (int i = 0; i < nowned; i++) ok |= owned[i] == app;
    static uint32_t said[64];
    for (int i = 0; i < 64 && said[i] != app; i++) if (!said[i]) { said[i] = app; fprintf(stderr, "usf: Steam: DLC %u: %s\n", app, ok ? "installed" : "not installed"); break; }
    return ok;
}

static uint32_t yes(CPU *c, uint32_t a) { (void)a; c->edx = 0; return 1; }
static uint32_t no(CPU *c, uint32_t a) { (void)a; c->edx = 0; return 0; }
static uint32_t dlc(CPU *c, uint32_t a) { c->edx = 0; return (uint32_t)is_owned_dlc(ARG(0)); }
static uint32_t dlc_flat(CPU *c, uint32_t a) { c->edx = 0; return (uint32_t)is_owned_dlc(ARG(1)); }   /* (the interface comes first) */
static uint32_t steam_id(CPU *c, uint32_t a) { (void)a; c->edx = 0x01100001u; return 1; }        /* individual account 1 */
static uint32_t app_id(CPU *c, uint32_t a) { (void)a; c->edx = 0; return 564230u; }              /* Fire Pro Wrestling World */
static uint32_t text(const char *s) {
    static struct { const char *s; uint32_t p; } t[16];
    for (int i = 0; i < 16; i++) {
        if (t[i].s == s) return t[i].p;
        if (!t[i].s) { uint32_t p = gmalloc((uint32_t)strlen(s) + 1); memcpy(HOST(p), s, strlen(s) + 1); t[i].p = p; t[i].s = s; return p; }
    }
    return 0;
}
static uint32_t persona(CPU *c, uint32_t a) { (void)c; (void)a; return text("Player"); }
static uint32_t language(CPU *c, uint32_t a) { (void)c; (void)a; return text("english"); }
static uint32_t country(CPU *c, uint32_t a) { (void)c; (void)a; return text("US"); }
static uint32_t iface(CPU *c, uint32_t a) {                                                      /* an interface: only a handle, never looked into */
    static uint32_t p;
    (void)c; (void)a;
    if (!p) p = gcalloc(256);
    return p;
}

HleFn steam_proc(const char *name);
HleFn steam_proc(const char *name) {
    /* CSteamworks.dll: Init, ISteamApps_...; steam_api.dll: SteamAPI_Init, SteamAPI_ISteamApps_... with the interface as
     * first argument */
    static const struct { const char *n; HleFn f; } t[] = {
        {"InitSafe", yes}, {"Init", yes}, {"IsSteamRunning", yes}, {"IsRunning", yes}, {"GetHSteamUser", yes}, {"GetHSteamPipe", yes},
        {"ISteamUser_GetSteamID", steam_id}, {"ISteamUser_BLoggedOn", no}, {"ISteamUser_GetHSteamUser", yes},
        {"ISteamFriends_GetPersonaName", persona}, {"ISteamUtils_GetAppID", app_id}, {"ISteamUtils_GetIPCountry", country},
        {"ISteamUtils_GetSteamUILanguage", language}, {"ISteamApps_GetCurrentGameLanguage", language},
        {"ISteamApps_GetAvailableGameLanguages", language}, {"ISteamApps_GetAppOwner", steam_id}, {"ISteamApps_BIsSubscribed", yes},
        {"SteamInternal_CreateInterface", iface}, {"SteamInternal_FindOrCreateUserInterface", iface}, {"SteamClient_", iface},
        /* nothing to do, nothing to say */
        {"RestartAppIfNecessary", no}, {"RunCallbacks", no}, {"Shutdown", no}, {"RegisterCallback", no}, {"UnregisterCallback", no},
        {"RegisterCallResult", no}, {"UnregisterCallResult", no}, {"ISteamClient_SetWarningMessageHook", no},
        {NULL, NULL}};
    int flat = !strncmp(name, "SteamAPI_", 9);
    const char *s = flat ? name + 9 : name;
    for (int i = 0; t[i].n; i++) if (!strcmp(t[i].n, s)) return t[i].f;
    if (!strcmp(s, "ISteamApps_BIsDlcInstalled") || !strcmp(s, "ISteamApps_BIsSubscribedApp")) return flat ? dlc_flat : dlc;
    if (!strncmp(s, "ISteamClient_GetISteam", 22)) return iface;
    fprintf(stderr, "usf: Steam: %s: answered with 0\n", name);
    return no;
}
