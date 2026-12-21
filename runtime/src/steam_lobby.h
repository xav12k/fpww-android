/* The lobby tables shared by ISteamMatchmaking009's methods (steam_matchmaking.c) and the lobby side of our network
 * (steam_lobbies.c: the wire form of a lobby, the messages, the callbacks).
 *
 * What it is for: one set of tables, one lock (lob_mu), so a lobby looks the same to the game's calls and to the
 * messages from the other players.
 * What it does not do: anything by itself; see the two files.
 */
#ifndef USF_STEAM_LOBBY_H
#define USF_STEAM_LOBBY_H

#include <pthread.h>

#include "net.h"
#include "steam.h"

#define LIST_MS 400
#define JOIN_MS 4000
#define NLOBBY 4
#define NFOUND 32
#define NKV 48
#define NMEM 8

typedef struct { char k[64], v[256]; } KV;
typedef struct { uint32_t acct; NetAddr addr; char name[64]; KV kv[8]; int nkv; } Member;
typedef struct {
    uint32_t id, owner, type, max, joinable;
    KV kv[NKV];
    int nkv;
    Member m[NMEM];
    int nm;
} Lobby;
typedef struct { uint32_t from, id; uint8_t data[512]; int len; } Chat;
typedef struct { char key[64], sval[256]; int num, cmp, is_num; } Filter;

extern pthread_mutex_t lob_mu;
extern Lobby lob_cur[NLOBBY];      /* lobbies we own or joined (id 0 = free) */
extern Lobby lob_found[NFOUND];    /* the answers to the last search */
extern int lob_nfound, lob_nlisted;
extern Lobby *lob_listed[NFOUND];  /* the ones that passed the filters, in GetLobbyByIndex order */
extern Filter lob_filt[16];
extern int lob_nfilt, lob_slots;
extern uint64_t lob_list_call, lob_join_call;
extern int64_t lob_list_end, lob_join_end;
extern uint32_t lob_join_id, lob_next_id;
extern Chat lob_chats[32];
extern uint32_t lob_next_chat;

/* with lob_mu held */
Lobby *lob_in(uint32_t id);                    /* one we are in */
Lobby *lob_find(uint32_t id);                  /* one we are in, or one the last search found */
const char *lob_kv_get(const KV *kv, int n, const char *k);
int lob_kv_set(KV *kv, int *n, int cap, const char *k, const char *v);   /* 1 when it changed */
Member *lob_member(Lobby *l, uint32_t acct);
void lob_broadcast(const Lobby *l);            /* owner: the state to every other member */
void lob_cb_data(const Lobby *l, uint32_t who);
void lob_cb_chat_update(const Lobby *l, uint32_t who, uint32_t state);
void lob_enter_result(uint64_t call, uint32_t id, uint32_t response);   /* call 0: a plain callback */
void lob_post_chat(Lobby *l, uint32_t from, const uint8_t *d, uint32_t n);
/* the network thread: queue a lobby message for steam_mm_tick */
void lob_enqueue(const NetMsg *m);

#endif
