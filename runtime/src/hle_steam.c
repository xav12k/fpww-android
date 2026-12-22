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

HleFn steam_proc(const char *name);
HleFn steam_proc(const char *name) {
    static const struct { const char *n; HleFn f; } t[] = {
        {"InitSafe", yes}, {"Init", yes}, {"SteamAPI_Init", yes}, {"SteamAPI_InitSafe", yes}, {"IsSteamRunning", yes}, {"SteamAPI_IsSteamRunning", yes},
        {"RestartAppIfNecessary", no}, {"SteamAPI_RestartAppIfNecessary", no},
        {"ISteamUser_GetSteamID", steam_id}, {"ISteamUser_BLoggedOn", no}, {"ISteamFriends_GetPersonaName", persona},
        {"ISteamUtils_GetAppID", app_id}, {"ISteamUtils_GetIPCountry", country}, {"ISteamApps_GetCurrentGameLanguage", language},
        {"ISteamApps_BIsDlcInstalled", dlc}, {"ISteamApps_BIsSubscribedApp", dlc}, {"ISteamApps_BIsSubscribed", yes},
        {NULL, NULL}};
    for (int i = 0; t[i].n; i++) if (!strcmp(t[i].n, name)) return t[i].f;
    return no;
}
