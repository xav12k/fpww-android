/* ISteamUser017, ISteamFriends014 and ISteamUtils006: who the player is, the names of the others, and the utilities
 * the game asks for (app id, country, call results).
 *
 * What it does: the player's CSteamID is the fixed offline id (account 1) unless online play is on (net.h), then
 * the network's id (USF_NET_ID or a random one kept in the data folder) and the name USF_NET_NAME. Other players'
 * names come from the lobbies we are in (steam_matchmaking.c). Voice chat answers "no data" (the game's voice code
 * polls it during online matches). ISteamUtils answers polled call results (IsAPICallCompleted / GetAPICallResult)
 * from the same results the CCallResults get (hle_steam.c).
 * Slots: the SDK headers of 2013 in declaration order. In ISteamFriends014, the slots from about 10 on are one later
 * than in the public 1.2x header (GetPlayerNickname comes first): IsUserInSource is 20 (both call sites push a user
 * and a lobby), SetRichPresence 37 (study achievements-steam-online.md, 2.3); the overlay calls are logged with
 * USF_NET_LOG and answered "no".
 * What it does not do: friends lists, avatars, the overlay, rich presence (accepted and dropped), voice.
 */
#include <string.h>
#include <time.h>

#include "net.h"
#include "steam.h"

static uint32_t o_user, o_friends, o_utils;

uint32_t steam_account(void) {
    static uint32_t id;
    if (!id) id = net_enabled() ? net_account() : 1u;
    return id;
}

static uint32_t ret0(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
static uint32_t ret1(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

/* a guest copy of a host string, one per key (the game keeps the pointer only briefly, Steam's are stable too) */
static uint32_t guest_text(int key, const char *s) {
    static struct { int key; uint32_t p; char s[64]; } t[64];
    static int n;
    for (int i = 0; i < n; i++)
        if (t[i].key == key && !strcmp(t[i].s, s)) return t[i].p;
    int i = 0;
    while (i < n && t[i].key != key) i++;
    if (i == n) { if (n == 64) i = 63; else n++; }
    else gfree(t[i].p);
    t[i].key = key;
    snprintf(t[i].s, sizeof t[i].s, "%s", s);
    t[i].p = gmalloc((uint32_t)strlen(t[i].s) + 1);
    memcpy(HOST(t[i].p), t[i].s, strlen(t[i].s) + 1);
    return t[i].p;
}

/* ---- ISteamUser017 ---- */
static uint32_t u_GetSteamID(CPU *c, uint32_t a) {          /* CSteamID returned through a hidden pointer */
    (void)c;
    W32(ARG(0), steam_account());
    W32(ARG(0) + 4, STEAM_ID_HI);
    return ARG(0);
}
static uint32_t u_GetAvailableVoice(CPU *c, uint32_t a) {   /* (uint32 *compressed, uint32 *uncompressed, rate) */
    (void)c;
    if (ARG(0)) W32(ARG(0), 0);
    if (ARG(1)) W32(ARG(1), 0);
    return 2;                                                /* k_EVoiceResultNotRecording */
}
static uint32_t u_GetVoice(CPU *c, uint32_t a) {
    (void)c; (void)a;
    return 2;
}
static uint32_t u_DecompressVoice(CPU *c, uint32_t a) {     /* (src, n, dest, cap, uint32 *written, rate) */
    (void)c;
    if (ARG(4)) W32(ARG(4), 0);
    return 3;                                                /* k_EVoiceResultNoData */
}
static const SteamMethod k_user[] = {
    {0, "GetHSteamUser", ret1, 0},
    {1, "BLoggedOn", ret1, 0},
    {2, "GetSteamID", u_GetSteamID, 1},
    {6, "GetUserDataFolder", ret0, 2},
    {7, "StartVoiceRecording", ret0, 0},
    {8, "StopVoiceRecording", ret0, 0},
    {9, "GetAvailableVoice", u_GetAvailableVoice, ARGS_SITE},
    {10, "GetVoice", u_GetVoice, ARGS_SITE},
    {11, "DecompressVoice", u_DecompressVoice, 6},
    {12, "GetVoiceOptimalSampleRate", NULL, 0},
    {18, "BIsBehindNAT", ret0, 0},
};
uint32_t x_SteamUser(CPU *c, uint32_t a) {
    (void)c; (void)a;
    return steam_interface(&o_user, "ISteamUser017", k_user, (int)(sizeof k_user / sizeof k_user[0]));
}

/* ---- ISteamFriends014 ---- */
static const char *name_of(uint32_t account) {
    static char buf[32];
    if (account == steam_account()) return net_enabled() ? net_persona() : "Player";
    const char *n = steam_mm_member_name(account);
    if (n) return n;
    snprintf(buf, sizeof buf, "Player %u", account);
    return buf;
}
static uint32_t f_GetPersonaName(CPU *c, uint32_t a) { (void)c; (void)a; return guest_text(0, name_of(steam_account())); }
static uint32_t f_GetFriendPersonaName(CPU *c, uint32_t a) {   /* (CSteamID) */
    (void)c;
    net_log("GetFriendPersonaName(%u) = %s\n", ARG(0), name_of(ARG(0)));
    return guest_text((int)(ARG(0) & 0x7FFFFFFF) + 1, name_of(ARG(0)));
}
static uint32_t f_IsUserInSource(CPU *c, uint32_t a) {     /* (user, source): is the user in that lobby */
    (void)c;
    int in = steam_mm_is_member(ARG(2), ARG(0));
    net_log("IsUserInSource(%u, %08x) = %d\n", ARG(0), ARG(2), in);
    return (uint32_t)in;
}
static uint32_t f_logged1(CPU *c, uint32_t a) {               /* unsure slots: logged, "yes" */
    (void)c;
    net_log("ISteamFriends014 call from %08x (%08x %08x %08x %08x) -> 1\n", R32(c->esp), ARG(0), ARG(1), ARG(2),
            ARG(3));
    return 1;
}
static uint32_t f_logged0(CPU *c, uint32_t a) {
    (void)c;
    net_log("ISteamFriends014 call from %08x (%08x %08x %08x %08x) -> 0\n", R32(c->esp), ARG(0), ARG(1), ARG(2),
            ARG(3));
    return 0;
}
static const SteamMethod k_friends[] = {
    {0, "GetPersonaName", f_GetPersonaName, 0},
    {2, "GetPersonaState", ret1, 0},                              /* k_EPersonaStateOnline */
    {3, "GetFriendCount", ret0, 1},
    {6, "GetFriendPersonaState", ret1, 2},
    {7, "GetFriendPersonaName", f_GetFriendPersonaName, 2},
    {20, "IsUserInSource", f_IsUserInSource, 4},
    {25, "ActivateGameOverlayToStore", f_logged0, ARGS_SITE},
    {26, "SetPlayedWith", f_logged0, 2},
    {27, "ActivateGameOverlayInviteDialog", f_logged0, 2},
    {31, "RequestUserInformation", f_logged0, 3},                         /* false: the name is known already */
    {37, "SetRichPresence", f_logged1, 2},
};
uint32_t x_SteamFriends(CPU *c, uint32_t a) {
    (void)c; (void)a;
    return steam_interface(&o_friends, "ISteamFriends014", k_friends, (int)(sizeof k_friends / sizeof k_friends[0]));
}

/* ---- ISteamUtils006 ---- */
static uint32_t t_GetServerRealTime(CPU *c, uint32_t a) { (void)c; (void)a; return (uint32_t)time(NULL); }
static uint32_t t_GetIPCountry(CPU *c, uint32_t a) { (void)c; (void)a; return guest_text(-1, "US"); }
static uint32_t t_GetAppID(CPU *c, uint32_t a) { (void)c; (void)a; return STEAM_APP_ID; }
static uint32_t t_IsAPICallCompleted(CPU *c, uint32_t a) {    /* (SteamAPICall_t, bool *failed) */
    (void)c;
    int ok = steam_call_result(ARG(0) | (uint64_t)ARG(1) << 32, NULL, NULL, 0);
    if (ARG(2)) W8(ARG(2), 0);
    return (uint32_t)ok;
}
static uint32_t t_GetAPICallFailureReason(CPU *c, uint32_t a) { (void)c; (void)a; return 0xFFFFFFFFu; }   /* none */
static uint32_t t_GetAPICallResult(CPU *c, uint32_t a) {      /* (call, void *out, int cap, int expected id, bool *failed) */
    (void)c;
    int id = 0;
    int ok = steam_call_result(ARG(0) | (uint64_t)ARG(1) << 32, &id, HOST(ARG(2)), ARG(3));
    ok = ok && id == (int)ARG(4);
    if (ARG(5)) W8(ARG(5), ok ? 0 : 1);
    return (uint32_t)ok;
}
static const SteamMethod k_utils[] = {
    {0, "GetSecondsSinceAppActive", ret0, 0},
    {1, "GetSecondsSinceComputerActive", ret0, 0},
    {2, "GetConnectedUniverse", ret1, 0},
    {3, "GetServerRealTime", t_GetServerRealTime, 0},
    {4, "GetIPCountry", t_GetIPCountry, 0},
    {9, "GetAppID", t_GetAppID, 0},
    {10, "SetOverlayNotificationPosition", ret0, 1},
    {11, "IsAPICallCompleted", t_IsAPICallCompleted, 3},
    {12, "GetAPICallFailureReason", t_GetAPICallFailureReason, 2},
    {13, "GetAPICallResult", t_GetAPICallResult, 6},
    {17, "IsOverlayEnabled", ret0, 0},
    {18, "BOverlayNeedsPresent", ret0, 0},
};
uint32_t x_SteamUtils(CPU *c, uint32_t a) {
    (void)c; (void)a;
    return steam_interface(&o_utils, "ISteamUtils006", k_utils, (int)(sizeof k_utils / sizeof k_utils[0]));
}
