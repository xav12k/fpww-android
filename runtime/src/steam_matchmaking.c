/* ISteamMatchmaking009 over our own network (net.h): the game's Steam lobbies between instances of the port.
 *
 * What it does: the methods, on the lobby tables of steam_lobby.h. CreateLobby makes a lobby we own (a lobby
 * CSteamID: account type chat, lobby instance flag) and completes LobbyCreated_t (513) at once, plus LobbyEnter_t;
 * the owner's SetLobbyData / SetLobbyMemberLimit / SetLobbyType / SetLobbyJoinable / DeleteLobbyData change it and
 * send it to the members. RequestLobbyList sends NM_QUERY to every address we know of and completes
 * LobbyMatchList_t later (steam_lobbies.c), JoinLobby sends NM_JOIN to the owner and completes LobbyEnter_t (504)
 * when the owner's state lists us (or fails on NM_JOIN_FAIL / after JOIN_MS). Getters read our copy of a lobby we
 * are in or the last search's answers. Online play off (net.h): only LeaveLobby answers, nothing is ever found.
 * Argument counts are exact (steam.h, ARGS_SITE): the game copies CSteamIDs to the stack with `sub esp, 8`, which the
 * call-site table does not see.
 * What it does not do: favorites, game servers, invites, linked lobbies (logged as not implemented when reached).
 */
#include <stdlib.h>
#include <string.h>

#include "steam_lobby.h"

static uint32_t o_mm;

/* ---- the methods (thiscall; a CSteamID argument is two dwords, a CSteamID result goes through a hidden pointer;
 *      SteamAPICall_t results are 64-bit, edx:eax) ---- */
static uint32_t ret_call(CPU *c, uint64_t h) { c->edx = (uint32_t)(h >> 32); return (uint32_t)h; }
static uint32_t put_id(uint32_t out, uint32_t lo, uint32_t hi) { W32(out, lo); W32(out + 4, lo ? hi : 0); return out; }
static uint32_t guest_string(const char *s) {            /* a ring of guest buffers: valid until 64 more calls */
    static uint32_t ring;
    static int k;
    if (!ring) ring = gcalloc(64 * 256);
    uint32_t p = ring + 256u * (uint32_t)(k++ & 63);
    snprintf((char *)HOST(p), 256, "%s", s ? s : "");
    return p;
}

static uint32_t m_RequestLobbyList(CPU *c, uint32_t a) {
    (void)a;
    pthread_mutex_lock(&lob_mu);
    lob_list_call = steam_call_new();
    lob_list_end = net_ms() + LIST_MS;
    lob_nfound = lob_nlisted = 0;
    uint64_t h = lob_list_call;
    pthread_mutex_unlock(&lob_mu);
    net_query_all(NM_QUERY, "", 0);
    net_log("RequestLobbyList -> %llx\n", (unsigned long long)h);
    return ret_call(c, h);
}
static void add_filter(const char *key, const char *sval, int num, int cmp, int is_num) {
    pthread_mutex_lock(&lob_mu);
    if (lob_nfilt < 16) {
        Filter *f = &lob_filt[lob_nfilt++];
        snprintf(f->key, sizeof f->key, "%s", key);
        snprintf(f->sval, sizeof f->sval, "%s", sval ? sval : "");
        f->num = num; f->cmp = cmp; f->is_num = is_num;
    }
    pthread_mutex_unlock(&lob_mu);
    fprintf(stderr, "usf: net: search filter %s %s %d (%s)\n", key, is_num ? "num" : sval, num, (const char *[]){
        "<=", "<", "==", ">", ">=", "!="}[(unsigned)(cmp + 2) < 6 ? cmp + 2 : 2]);
}
static uint32_t m_AddStringFilter(CPU *c, uint32_t a) { (void)c; add_filter(STR(ARG(0)), STR(ARG(1)), 0, (int)ARG(2), 0); return 0; }
static uint32_t m_AddNumericalFilter(CPU *c, uint32_t a) { (void)c; add_filter(STR(ARG(0)), NULL, (int)ARG(1), (int)ARG(2), 1); return 0; }
static uint32_t m_FilterSlotsAvailable(CPU *c, uint32_t a) { (void)c; lob_slots = (int)ARG(0); return 0; }
static uint32_t m_ignored(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
static uint32_t m_GetLobbyByIndex(CPU *c, uint32_t a) {   /* (ret, int) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    int i = (int)ARG(1);
    uint32_t id = i >= 0 && i < lob_nlisted ? lob_listed[i]->id : 0;
    pthread_mutex_unlock(&lob_mu);
    return put_id(ARG(0), id, STEAM_LOBBY_HI);
}
static uint32_t m_CreateLobby(CPU *c, uint32_t a) {       /* (ELobbyType, max members) */
    pthread_mutex_lock(&lob_mu);
    Lobby *l = NULL;
    for (int i = 0; i < NLOBBY && !l; i++) if (!lob_cur[i].id) l = &lob_cur[i];
    uint64_t h = steam_call_new();
    uint32_t d[4] = {16, 0, 0, 0};                            /* k_EResultLimitExceeded */
    if (l) {
        memset(l, 0, sizeof *l);
        l->id = (steam_account() << 12) ^ (uint32_t)(net_ms() & 0xFFF) ^ (++lob_next_id << 24);
        if (!l->id) l->id = 1;
        l->owner = steam_account();
        l->type = ARG(0);
        l->max = ARG(1) ? ARG(1) : 2;
        l->joinable = 1;
        l->nm = 1;
        l->m[0].acct = steam_account();
        snprintf(l->m[0].name, sizeof l->m[0].name, "%s", net_persona());
        d[0] = 1;                                               /* k_EResultOK */
        d[2] = l->id;
        d[3] = STEAM_LOBBY_HI;
        fprintf(stderr, "usf: net: lobby %08x created (type %u, %u members)\n", l->id, l->type, l->max);
    }
    steam_call_done(h, 513, d, sizeof d);
    if (l) { lob_enter_result(0, l->id, 1); usf_input_event("lobby"); }
    pthread_mutex_unlock(&lob_mu);
    return ret_call(c, h);
}
static uint32_t m_JoinLobby(CPU *c, uint32_t a) {         /* (CSteamID lobby) */
    pthread_mutex_lock(&lob_mu);
    uint64_t h = steam_call_new();
    Lobby *l = lob_find(ARG(0));
    if (l && lob_in(l->id)) lob_enter_result(h, l->id, 1);       /* already in it */
    else if (!l || !l->owner) lob_enter_result(h, ARG(0), 2);    /* DoesntExist */
    else {
        lob_join_call = h;
        lob_join_id = l->id;
        lob_join_end = net_ms() + JOIN_MS;
        NetBuf b = {0};
        nb_u32(&b, l->id);
        nb_str(&b, net_persona());
        net_send_account(l->owner, NM_JOIN, 1, b.p, b.n);
        free(b.p);
        fprintf(stderr, "usf: net: joining lobby %08x of %u\n", l->id, l->owner);
    }
    pthread_mutex_unlock(&lob_mu);
    return ret_call(c, h);
}
static uint32_t m_LeaveLobby(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    if (l) {
        uint32_t id = l->id;
        if (l->owner == steam_account()) {
            for (int i = 0; i < l->nm; i++)
                if (l->m[i].acct != steam_account()) net_send_account(l->m[i].acct, NM_LEAVE, 1, &id, 4);
        } else if (l->owner) net_send_account(l->owner, NM_LEAVE, 1, &id, 4);
        l->id = 0;
        fprintf(stderr, "usf: net: left lobby %08x\n", id);
    }
    pthread_mutex_unlock(&lob_mu);
    return 0;
}
static uint32_t m_GetNumLobbyMembers(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    uint32_t n = l ? (uint32_t)l->nm : 0;
    pthread_mutex_unlock(&lob_mu);
    return n;
}
static uint32_t m_GetLobbyMemberByIndex(CPU *c, uint32_t a) {   /* (ret, lobby, int) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(1));
    int i = (int)ARG(3);
    uint32_t id = l && i >= 0 && i < l->nm ? l->m[i].acct : 0;
    pthread_mutex_unlock(&lob_mu);
    return put_id(ARG(0), id, STEAM_ID_HI);
}
static uint32_t m_GetLobbyData(CPU *c, uint32_t a) {      /* (lobby, key) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    const char *v = l ? lob_kv_get(l->kv, l->nkv, STR(ARG(2))) : NULL;
    uint32_t r = guest_string(v);
    pthread_mutex_unlock(&lob_mu);
    net_log("GetLobbyData(%08x, %s) = \"%s\"\n", ARG(0), STR(ARG(2)), STR(r));
    return r;
}
static uint32_t m_SetLobbyData(CPU *c, uint32_t a) {      /* (lobby, key, value) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    int ok = l && l->owner == steam_account();
    if (ok && lob_kv_set(l->kv, &l->nkv, NKV, STR(ARG(2)), STR(ARG(3)))) { lob_cb_data(l, l->id); lob_broadcast(l); }
    pthread_mutex_unlock(&lob_mu);
    net_log("SetLobbyData(%08x, %s, %s) -> %d\n", ARG(0), STR(ARG(2)), STR(ARG(3)), ok);
    return (uint32_t)ok;
}
static uint32_t m_GetLobbyDataCount(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    uint32_t n = l ? (uint32_t)l->nkv : 0;
    pthread_mutex_unlock(&lob_mu);
    return n;
}
static uint32_t m_GetLobbyDataByIndex(CPU *c, uint32_t a) {   /* (lobby, i, key, kcap, value, vcap) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    int i = (int)ARG(2), ok = l && i >= 0 && i < l->nkv;
    if (ok) {
        if (ARG(4)) snprintf((char *)HOST(ARG(3)), ARG(4), "%s", l->kv[i].k);
        if (ARG(6)) snprintf((char *)HOST(ARG(5)), ARG(6), "%s", l->kv[i].v);
    }
    pthread_mutex_unlock(&lob_mu);
    return (uint32_t)ok;
}
static uint32_t m_DeleteLobbyData(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    int ok = 0;
    for (int i = 0; l && l->owner == steam_account() && i < l->nkv; i++)
        if (!strcmp(l->kv[i].k, STR(ARG(2)))) { l->kv[i] = l->kv[--l->nkv]; ok = 1; }
    if (ok) { lob_cb_data(l, l->id); lob_broadcast(l); }
    pthread_mutex_unlock(&lob_mu);
    return (uint32_t)ok;
}
static uint32_t m_GetLobbyMemberData(CPU *c, uint32_t a) {    /* (lobby, user, key) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    Member *m = l ? lob_member(l, ARG(2)) : NULL;
    uint32_t r = guest_string(m ? lob_kv_get(m->kv, m->nkv, STR(ARG(4))) : NULL);
    pthread_mutex_unlock(&lob_mu);
    return r;
}
static uint32_t m_SetLobbyMemberData(CPU *c, uint32_t a) {    /* (lobby, key, value) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    Member *m = l ? lob_member(l, steam_account()) : NULL;
    if (m && lob_kv_set(m->kv, &m->nkv, 8, STR(ARG(2)), STR(ARG(3)))) {
        lob_cb_data(l, steam_account());
        if (l->owner == steam_account()) lob_broadcast(l);
        else {
            NetBuf b = {0};
            nb_u32(&b, l->id); nb_str(&b, STR(ARG(2))); nb_str(&b, STR(ARG(3)));
            net_send_account(l->owner, NM_MEMBER_DATA, 1, b.p, b.n);
            free(b.p);
        }
    }
    pthread_mutex_unlock(&lob_mu);
    return 0;
}
static uint32_t m_SendLobbyChatMsg(CPU *c, uint32_t a) {      /* (lobby, data, size) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    if (l) {
        NetBuf b = {0};
        nb_u32(&b, l->id); nb_u32(&b, steam_account()); nb_u32(&b, ARG(3)); nb_bytes(&b, HOST(ARG(2)), ARG(3));
        for (int i = 0; i < l->nm; i++)
            if (l->m[i].acct != steam_account() && (l->owner == steam_account() || l->m[i].acct == l->owner))
                net_send_account(l->m[i].acct, NM_CHAT, 1, b.p, b.n);
        free(b.p);
        lob_post_chat(l, steam_account(), HOST(ARG(2)), ARG(3));
    }
    pthread_mutex_unlock(&lob_mu);
    return l != NULL;
}
static uint32_t m_GetLobbyChatEntry(CPU *c, uint32_t a) {     /* (lobby, id, CSteamID *user, data, cap, type *) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Chat *ch = &lob_chats[ARG(2) % 32];
    int ok = ch->id == ARG(2);
    uint32_t n = ok ? (uint32_t)ch->len < ARG(5) ? (uint32_t)ch->len : ARG(5) : 0;
    if (ok) {
        if (ARG(3)) put_id(ARG(3), ch->from, STEAM_ID_HI);
        memcpy(HOST(ARG(4)), ch->data, n);
        if (ARG(6)) W32(ARG(6), 1);
    }
    pthread_mutex_unlock(&lob_mu);
    return n;
}
static uint32_t m_RequestLobbyData(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    if (l) lob_cb_data(l, l->id);
    pthread_mutex_unlock(&lob_mu);
    return l != NULL;
}
static uint32_t m_SetLobbyMemberLimit(CPU *c, uint32_t a) {   /* (lobby, max) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    int ok = l && l->owner == steam_account();
    if (ok && l->max != ARG(2)) { l->max = ARG(2); lob_cb_data(l, l->id); lob_broadcast(l); }
    pthread_mutex_unlock(&lob_mu);
    return (uint32_t)ok;
}
static uint32_t m_GetLobbyMemberLimit(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(0));
    uint32_t n = l ? l->max : 0;
    pthread_mutex_unlock(&lob_mu);
    return n;
}
static uint32_t set_field(uint32_t a, int which) {            /* SetLobbyType / SetLobbyJoinable */
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_in(ARG(0));
    int ok = l && l->owner == steam_account();
    uint32_t *f = ok ? (which ? &l->joinable : &l->type) : NULL;
    uint32_t v = which ? (ARG(2) & 255) != 0 : ARG(2);
    if (f && *f != v) { *f = v; lob_cb_data(l, l->id); lob_broadcast(l); }
    pthread_mutex_unlock(&lob_mu);
    net_log("SetLobby%s(%08x, %u) -> %d\n", which ? "Joinable" : "Type", ARG(0), v, ok);
    return (uint32_t)ok;
}
static uint32_t m_SetLobbyType(CPU *c, uint32_t a) { (void)c; return set_field(a, 0); }
static uint32_t m_SetLobbyJoinable(CPU *c, uint32_t a) { (void)c; return set_field(a, 1); }
static uint32_t m_GetLobbyOwner(CPU *c, uint32_t a) {          /* (ret, lobby) */
    (void)c;
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(ARG(1));
    uint32_t id = l ? l->owner : 0;
    pthread_mutex_unlock(&lob_mu);
    return put_id(ARG(0), id, STEAM_ID_HI);
}

static const SteamMethod k_mm[] = {
    {0, "GetFavoriteGameCount", m_ignored, 0},
    {4, "RequestLobbyList", m_RequestLobbyList, 0},
    {5, "AddRequestLobbyListStringFilter", m_AddStringFilter, 3},
    {6, "AddRequestLobbyListNumericalFilter", m_AddNumericalFilter, 3},
    {7, "AddRequestLobbyListNearValueFilter", m_ignored, 2},
    {8, "AddRequestLobbyListFilterSlotsAvailable", m_FilterSlotsAvailable, 1},
    {9, "AddRequestLobbyListDistanceFilter", m_ignored, 1},
    {10, "AddRequestLobbyListResultCountFilter", m_ignored, 1},
    {11, "AddRequestLobbyListCompatibleMembersFilter", m_ignored, 2},
    {12, "GetLobbyByIndex", m_GetLobbyByIndex, 2},
    {13, "CreateLobby", m_CreateLobby, 2},
    {14, "JoinLobby", m_JoinLobby, 2},
    {15, "LeaveLobby", m_LeaveLobby, 2},
    {16, "InviteUserToLobby", m_ignored, 4},
    {17, "GetNumLobbyMembers", m_GetNumLobbyMembers, 2},
    {18, "GetLobbyMemberByIndex", m_GetLobbyMemberByIndex, 4},
    {19, "GetLobbyData", m_GetLobbyData, 3},
    {20, "SetLobbyData", m_SetLobbyData, 4},
    {21, "GetLobbyDataCount", m_GetLobbyDataCount, 2},
    {22, "GetLobbyDataByIndex", m_GetLobbyDataByIndex, 7},
    {23, "DeleteLobbyData", m_DeleteLobbyData, 3},
    {24, "GetLobbyMemberData", m_GetLobbyMemberData, 5},
    {25, "SetLobbyMemberData", m_SetLobbyMemberData, 4},
    {26, "SendLobbyChatMsg", m_SendLobbyChatMsg, 4},
    {27, "GetLobbyChatEntry", m_GetLobbyChatEntry, 7},
    {28, "RequestLobbyData", m_RequestLobbyData, 2},
    {31, "SetLobbyMemberLimit", m_SetLobbyMemberLimit, 3},
    {32, "GetLobbyMemberLimit", m_GetLobbyMemberLimit, 2},
    {33, "SetLobbyType", m_SetLobbyType, 3},
    {34, "SetLobbyJoinable", m_SetLobbyJoinable, 3},
    {35, "GetLobbyOwner", m_GetLobbyOwner, 3},
};
static const SteamMethod k_mm_off[] = {{15, "LeaveLobby", m_ignored, 2}};   /* online play off: nothing to find */

uint32_t x_SteamMatchmaking(CPU *c, uint32_t a) {
    (void)c; (void)a;
    if (!net_enabled() || net_start()) return steam_interface(&o_mm, "ISteamMatchmaking009", k_mm_off, 1);
    for (int t = NM_QUERY; t <= NM_CHAT; t++) net_on(t, lob_enqueue);
    return steam_interface(&o_mm, "ISteamMatchmaking009", k_mm, (int)(sizeof k_mm / sizeof k_mm[0]));
}
