/* Steam, offline: the functions CSteamworks.dll and steam_api.dll export (all cdecl), found by name.
 *
 * What it does: answers "Steam is running, one local user, no network", so the game reaches its menus. Everything not
 * listed here returns 0 and is named once in the log.
 * What it does not do: talk to Steam, own anything on the player's behalf: DLC is reported as not installed unless the
 * player lists the app ids of the DLC they bought in <data>/dlc.txt, one per line.
 */
#include <stdlib.h>
#include <string.h>

#include "hle.h"

static int is_owned_dlc(uint32_t app) {
    char p[1100], line[64];
    int ok = 0;
    snprintf(p, sizeof p, "%s/dlc.txt", g_data_dir);
    FILE *f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f)) if ((uint32_t)strtoul(line, NULL, 10) == app && app) ok = 1;
    if (f) fclose(f);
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
