/* The Steam layer's shared pieces (hle_steam.c: the steam_api.dll functions, the callback queue and the interfaces;
 * steam_stats.c: ISteamUserStats011).
 *
 * What it is for: the interfaces live in separate files, each a table of named slots, and post their results through
 * one callback queue delivered by SteamAPI_RunCallbacks, the way Steam does. A later backend (real Steam, our own
 * network) plugs in at the same places.
 * Call results (SteamAPICall_t) are queued the same way and delivered to the CCallResult registered for the handle.
 * What it does not do: talk to a real Steam.
 */
#ifndef USF_STEAM_H
#define USF_STEAM_H

#include <stdint.h>

#include "hle.h"

#define STEAM_APP_ID 45760u                 /* Ultra Street Fighter IV */
#define STEAM_ID_HI 0x01100001u             /* individual account, public universe */
#define STEAM_LOBBY_HI 0x01840000u          /* chat account, lobby instance flag, public universe */
/* our account id (CSteamID low dword): 1 offline, the network's id when online play is on (net.h) */
uint32_t steam_account(void);
#define STEAM_ID_LO steam_account()

/* queue a callback: `data` is guest memory from gcalloc, freed once delivered */
void steam_post_callback(int id, uint32_t data);
void steam_post(int id, const void *data, uint32_t size);        /* the same from host memory (copied) */
/* call results: a new handle, then its result (host memory, copied) once known; steam_call_result reads it back */
uint64_t steam_call_new(void);
void steam_call_done(uint64_t call, int id, const void *data, uint32_t size);
int steam_call_result(uint64_t call, int *id, void *out, uint32_t cap);
/* the guest CCallback object registered for a callback id (0 when none) */
uint32_t steam_callback_obj(int id);
/* run by SteamAPI_RunCallbacks after the queue was delivered (the game thread) */
void steam_stats_tick(CPU *c);
/* run first by SteamAPI_RunCallbacks: lobby events from the network become callbacks (steam_matchmaking.c) */
void steam_mm_tick(CPU *c);
const char *steam_mm_member_name(uint32_t account);              /* a lobby member's name, NULL if unknown */
int steam_mm_is_member(uint32_t lobby, uint32_t account);        /* is the player in that lobby (we know of) */

/* ISteamUserStats011's leaderboards (steam_leaderboards.c), in steam_stats.c's table */
uint32_t lb_FindOrCreateLeaderboard(CPU *c, uint32_t a);
uint32_t lb_FindLeaderboard(CPU *c, uint32_t a);
uint32_t lb_GetLeaderboardName(CPU *c, uint32_t a);
uint32_t lb_GetLeaderboardEntryCount(CPU *c, uint32_t a);
uint32_t lb_Download(CPU *c, uint32_t a);
uint32_t lb_GetDownloadedLeaderboardEntry(CPU *c, uint32_t a);
uint32_t lb_UploadLeaderboardScore(CPU *c, uint32_t a);
uint32_t lb_AttachLeaderboardUGC(CPU *c, uint32_t a);

/* one named method of an interface: the table a vtable is built from (unknown slots are logged once).
 * nargs: the argument dwords the method pops (thiscall: `this` is in ecx and not counted; a CSteamID or a 64-bit
 * value counts 2, a CSteamID result's hidden pointer 1); ARGS_SITE = what its call site pushed, from the call-site
 * table (tools/funcs/callsites.py), which is wrong where a branch joins just before the call: give the exact count
 * whenever the SDK header is sure. */
#define ARGS_SITE (-1)
typedef struct { int slot; const char *name; HleFn fn; int nargs; } SteamMethod;
uint32_t steam_interface(uint32_t *obj, const char *iface, const SteamMethod *m, int n);

#endif
