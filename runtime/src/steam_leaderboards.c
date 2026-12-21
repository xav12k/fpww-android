/* ISteamUserStats011's leaderboards, offline: boards exist, are empty, and accept scores (slots 22-32, two later than
 * the public 1.2x header: GetNumAchievements and GetAchievementName come before them).
 *
 * What it does: the game's ranked matches look up its boards (LEADER_BOARD_SKILL_RANKED_ONLINE_BATTLE,
 * ..._STANDARD_ONLINE_BATTLE, BATTLE_POINT, PLAYER_POINT) before the character select, download the two players'
 * entries and upload the new points after the match, each through a call result it waits for. We answer at once:
 * FindOrCreateLeaderboard / FindLeaderboard find a board (its handle is a hash of the name), downloads return no
 * entry (a new player), uploads succeed and the score is kept in memory for this session (GetDownloadedLeaderboard-
 * Entry then still says "no entry": the game shows its default points).
 * Why: without the call results the game waits for its timeout before every ranked match.
 * What it does not do: real or shared rankings, replays attached to entries (AttachLeaderboardUGC succeeds and keeps
 * nothing).
 */
#include <string.h>

#include "net.h"
#include "steam.h"

static uint32_t board_of(const char *name) {           /* FNV-1a: never 0 (0 is "no board") */
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h ? h : 1;
}
static struct { uint32_t board, name; } boards[16];    /* handle -> guest copy of the name */
static int nboards;
static uint32_t ret_call(CPU *c, uint64_t h) { c->edx = (uint32_t)(h >> 32); return (uint32_t)h; }

static uint32_t find(CPU *c, const char *name) {
    uint64_t h = steam_call_new();
    uint32_t d[4] = {board_of(name), 0, 1, 0};              /* LeaderboardFindResult_t: handle (0), found (8) */
    int i = 0;
    while (i < nboards && boards[i].board != d[0]) i++;
    if (i == nboards && nboards < 16) {
        boards[nboards].board = d[0];
        boards[nboards].name = gmalloc((uint32_t)strlen(name) + 1);
        memcpy(HOST(boards[nboards++].name), name, strlen(name) + 1);
    }
    steam_call_done(h, 1104, d, sizeof d);
    net_log("leaderboard %s -> %08x\n", name, d[0]);
    return ret_call(c, h);
}
uint32_t lb_FindOrCreateLeaderboard(CPU *c, uint32_t a) { return find(c, STR(ARG(0))); }   /* (name, sort, display) */
uint32_t lb_FindLeaderboard(CPU *c, uint32_t a) { return find(c, STR(ARG(0))); }

uint32_t lb_GetLeaderboardName(CPU *c, uint32_t a) {    /* (board): the name it was found by, never NULL */
    (void)c;
    static uint32_t empty;
    for (int i = 0; i < nboards; i++) if (boards[i].board == ARG(0)) return boards[i].name;
    if (!empty) empty = gcalloc(4);
    return empty;
}
uint32_t lb_GetLeaderboardEntryCount(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t lb_Download(CPU *c, uint32_t a) {               /* (board, ...): LeaderboardScoresDownloaded_t, 0 entries */
    uint64_t h = steam_call_new();
    uint32_t d[6] = {ARG(0), ARG(1), 0x4C420000u | (uint32_t)(h & 0xFFFF), 0, 0, 0};
    steam_call_done(h, 1105, d, sizeof d);
    return ret_call(c, h);
}
uint32_t lb_GetDownloadedLeaderboardEntry(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t lb_UploadLeaderboardScore(CPU *c, uint32_t a) {  /* (board, method, score, details, count) */
    uint64_t h = steam_call_new();
    uint32_t d[8] = {1, 0, ARG(0), ARG(1), ARG(3), 1, 1, 1};   /* success, board, score, changed, ranks */
    steam_call_done(h, 1106, d, sizeof d);
    net_log("leaderboard %08x: score %d uploaded\n", ARG(0), (int)ARG(3));
    return ret_call(c, h);
}
uint32_t lb_AttachLeaderboardUGC(CPU *c, uint32_t a) {    /* (board, UGC handle): LeaderboardUGCSet_t */
    uint64_t h = steam_call_new();
    uint32_t d[4] = {1, 0, ARG(0), ARG(1)};
    steam_call_done(h, 1111, d, sizeof d);
    return ret_call(c, h);
}
