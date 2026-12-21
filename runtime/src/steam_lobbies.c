/* The lobby side of our network (net.h) for ISteamMatchmaking009: the wire form of a lobby, the messages between
 * the players, and the Steam callbacks they turn into.
 *
 * What it does: a lobby lives in its owner's process, which is the authority. Its whole state (id, owner, type,
 * member limit, joinable, data, members with their names, addresses and member data) travels as NM_STATE (reliable)
 * from the owner to every member after each change, and as NM_INFO to a player searching (NM_QUERY). Each state
 * that arrives is compared with the last one: members who came or went post LobbyChatUpdate_t (506), changed lobby
 * data or member data post LobbyDataUpdate_t (505). A member asks the owner with NM_JOIN (the owner adds it, or
 * answers NM_JOIN_FAIL), NM_LEAVE, NM_MEMBER_DATA; chat messages (NM_CHAT) go through the owner to every member as
 * LobbyChatMsg_t (507). A search ends LIST_MS after it was sent: LobbyMatchList_t (510) with the joinable public or
 * invisible lobbies (types 2 / 3: both are returned by searches, as in Steam) that pass the game's filters; a
 * numerical filter keeps a lobby when "lobby value <comparison> filter value".
 * Threads: the network thread only queues the messages (lob_enqueue); steam_mm_tick, run by SteamAPI_RunCallbacks
 * on the game's thread, handles them under lob_mu.
 * Callback layouts: Steam's Windows structs (8-byte packing), e.g. LobbyEnter_t = lobby id (0), permissions (8),
 * locked (12), response (16).
 * What it does not do: host migration (when the owner leaves, the members see it leave and the lobby has no owner),
 * invites (GameLobbyJoinRequested_t), distance or near-value sorting.
 */
#include <stdlib.h>
#include <string.h>

#include "steam_lobby.h"

pthread_mutex_t lob_mu = PTHREAD_MUTEX_INITIALIZER;
Lobby lob_cur[NLOBBY];          /* lobbies we own or joined (id 0 = free) */
Lobby lob_found[NFOUND];        /* the answers to the last search */
int lob_nfound, lob_nlisted;
Lobby *lob_listed[NFOUND];      /* the ones that passed the filters, in GetLobbyByIndex order */
Filter lob_filt[16];
int lob_nfilt, lob_slots;
uint64_t lob_list_call, lob_join_call;
int64_t lob_list_end, lob_join_end;
uint32_t lob_join_id, lob_next_id;
Chat lob_chats[32];
uint32_t lob_next_chat = 1;

/* messages from the network thread, handled on the game's thread */
typedef struct { NetMsg m; uint8_t *copy; } Queued;
static pthread_mutex_t qmu = PTHREAD_MUTEX_INITIALIZER;
static Queued inq[256];
static int ninq;

/* ---- the lobby tables ---- */
Lobby *lob_in(uint32_t id) {
    for (int i = 0; i < NLOBBY; i++) if (id && lob_cur[i].id == id) return &lob_cur[i];
    return NULL;
}
Lobby *lob_find(uint32_t id) {
    Lobby *l = lob_in(id);
    for (int i = 0; !l && i < lob_nfound; i++) if (lob_found[i].id == id) l = &lob_found[i];
    return l;
}
const char *lob_kv_get(const KV *kv, int n, const char *k) {
    for (int i = 0; i < n; i++) if (!strcmp(kv[i].k, k)) return kv[i].v;
    return NULL;
}
int lob_kv_set(KV *kv, int *n, int cap, const char *k, const char *v) {   /* 1 when it changed */
    for (int i = 0; i < *n; i++)
        if (!strcmp(kv[i].k, k)) {
            if (!strcmp(kv[i].v, v)) return 0;
            snprintf(kv[i].v, sizeof kv[i].v, "%s", v);
            return 1;
        }
    if (*n >= cap) return 0;
    snprintf(kv[*n].k, sizeof kv[*n].k, "%s", k);
    snprintf(kv[*n].v, sizeof kv[*n].v, "%s", v);
    (*n)++;
    return 1;
}
Member *lob_member(Lobby *l, uint32_t acct) {
    for (int i = 0; i < l->nm; i++) if (l->m[i].acct == acct) return &l->m[i];
    return NULL;
}
const char *steam_mm_member_name(uint32_t acct) {
    const char *n = NULL;
    pthread_mutex_lock(&lob_mu);
    for (int i = 0; i < NLOBBY + NFOUND && !n; i++) {
        Lobby *l = i < NLOBBY ? &lob_cur[i] : &lob_found[i - NLOBBY];
        Member *m = l->id ? lob_member(l, acct) : NULL;
        if (m && m->name[0]) n = m->name;
    }
    pthread_mutex_unlock(&lob_mu);
    return n;
}

int steam_mm_is_member(uint32_t lobby, uint32_t acct) {
    pthread_mutex_lock(&lob_mu);
    Lobby *l = lob_find(lobby);
    int in = l && lob_member(l, acct);
    pthread_mutex_unlock(&lob_mu);
    return in;
}

/* ---- the wire form of a lobby ---- */
static void put_lobby(NetBuf *b, const Lobby *l) {
    nb_u32(b, l->id); nb_u32(b, l->owner); nb_u32(b, l->type); nb_u32(b, l->max); nb_u32(b, l->joinable);
    nb_u32(b, (uint32_t)l->nkv);
    for (int i = 0; i < l->nkv; i++) { nb_str(b, l->kv[i].k); nb_str(b, l->kv[i].v); }
    nb_u32(b, (uint32_t)l->nm);
    for (int i = 0; i < l->nm; i++) {
        const Member *m = &l->m[i];
        nb_u32(b, m->acct); nb_u32(b, m->addr.ip); nb_u32(b, m->addr.port); nb_str(b, m->name);
        nb_u32(b, (uint32_t)m->nkv);
        for (int k = 0; k < m->nkv; k++) { nb_str(b, m->kv[k].k); nb_str(b, m->kv[k].v); }
    }
}
static int get_lobby(NetBuf *b, Lobby *l) {
    memset(l, 0, sizeof *l);
    l->id = nr_u32(b); l->owner = nr_u32(b); l->type = nr_u32(b); l->max = nr_u32(b); l->joinable = nr_u32(b);
    uint32_t n = nr_u32(b);
    for (uint32_t i = 0; i < n && !b->bad; i++) {
        KV kv;
        nr_str(b, kv.k, sizeof kv.k);
        nr_str(b, kv.v, sizeof kv.v);
        lob_kv_set(l->kv, &l->nkv, NKV, kv.k, kv.v);
    }
    n = nr_u32(b);
    for (uint32_t i = 0; i < n && !b->bad; i++) {
        Member m = {0};
        m.acct = nr_u32(b); m.addr.ip = nr_u32(b); m.addr.port = (uint16_t)nr_u32(b);
        nr_str(b, m.name, sizeof m.name);
        uint32_t k = nr_u32(b);
        for (uint32_t j = 0; j < k && !b->bad; j++) {
            KV kv;
            nr_str(b, kv.k, sizeof kv.k);
            nr_str(b, kv.v, sizeof kv.v);
            lob_kv_set(m.kv, &m.nkv, 8, kv.k, kv.v);
        }
        if (l->nm < NMEM) l->m[l->nm++] = m;
    }
    return !b->bad && l->id;
}
static void lob_send(const NetAddr *to, uint32_t acct, int type, const Lobby *l) {
    NetBuf b = {0};
    put_lobby(&b, l);
    if (to) net_send(to, type, type != NM_INFO, b.p, b.n);
    else net_send_account(acct, type, 1, b.p, b.n);
    free(b.p);
}
void lob_broadcast(const Lobby *l) {          /* owner: the state to every other member */
    for (int i = 0; i < l->nm; i++)
        if (l->m[i].acct != steam_account()) lob_send(NULL, l->m[i].acct, NM_STATE, l);
}

/* ---- callbacks ---- */
void lob_cb_data(const Lobby *l, uint32_t who) {    /* LobbyDataUpdate_t: lobby, member (= lobby: its data) */
    uint32_t d[6] = {l->id, STEAM_LOBBY_HI, who, who == l->id ? STEAM_LOBBY_HI : STEAM_ID_HI, 1, 0};
    steam_post(505, d, sizeof d);
}
void lob_cb_chat_update(const Lobby *l, uint32_t who, uint32_t state) {   /* 1 entered, 2 left */
    uint32_t d[8] = {l->id, STEAM_LOBBY_HI, who, STEAM_ID_HI, who, STEAM_ID_HI, state, 0};
    steam_post(506, d, sizeof d);
    net_log("LobbyChatUpdate lobby %08x user %u state %u\n", l->id, who, state);
}
void lob_enter_result(uint64_t call, uint32_t id, uint32_t response) {
    uint32_t d[6] = {id, STEAM_LOBBY_HI, 0, 0, response, 0};
    if (call) steam_call_done(call, 504, d, sizeof d);
    else steam_post(504, d, sizeof d);
    fprintf(stderr, "usf: net: lobby %08x entered, response %u\n", id, response);
}

/* a new state from the owner: replace ours and post what changed */
static void apply_state(Lobby *old, const Lobby *nw) {
    for (int i = 0; i < nw->nm; i++)
        if (!lob_member(old, nw->m[i].acct)) lob_cb_chat_update(nw, nw->m[i].acct, 1);
    for (int i = 0; i < old->nm; i++)
        if (!lob_member((Lobby *)nw, old->m[i].acct)) lob_cb_chat_update(nw, old->m[i].acct, 2);
    int changed = old->nkv != nw->nkv;
    for (int i = 0; i < nw->nkv && !changed; i++) {
        const char *v = lob_kv_get(old->kv, old->nkv, nw->kv[i].k);
        changed = !v || strcmp(v, nw->kv[i].v);
    }
    changed |= old->max != nw->max || old->type != nw->type || old->joinable != nw->joinable;
    for (int i = 0; i < nw->nm; i++) {
        Member *o = lob_member(old, nw->m[i].acct);
        int mc = o && o->nkv != nw->m[i].nkv;
        for (int k = 0; o && !mc && k < nw->m[i].nkv; k++) {
            const char *v = lob_kv_get(o->kv, o->nkv, nw->m[i].kv[k].k);
            mc = !v || strcmp(v, nw->m[i].kv[k].v);
        }
        if (mc) lob_cb_data(nw, nw->m[i].acct);
    }
    *old = *nw;
    for (int i = 0; i < nw->nm; i++)
        if (nw->m[i].addr.port && nw->m[i].acct != steam_account()) net_learn(nw->m[i].acct, &nw->m[i].addr);
    if (changed) lob_cb_data(nw, nw->id);
}

/* ---- network messages (steam_mm_tick, game thread, mu held) ---- */
static void on_query(const NetMsg *m) {
    for (int i = 0; i < NLOBBY; i++)
        if (lob_cur[i].id && lob_cur[i].owner == steam_account() && lob_cur[i].type >= 2 && lob_cur[i].joinable)
            lob_send(&m->from, 0, NM_INFO, &lob_cur[i]);
}
static void on_info(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    Lobby l;
    if (!get_lobby(&b, &l) || l.owner != m->account) return;
    int i = 0;
    while (i < lob_nfound && lob_found[i].id != l.id) i++;
    if (i == lob_nfound && lob_nfound == NFOUND) return;
    if (i == lob_nfound) lob_nfound++;
    lob_found[i] = l;
    net_log("lobby %08x from %u: %d members, %d keys\n", l.id, l.owner, l.nm, l.nkv);
}
static void on_join(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    uint32_t id = nr_u32(&b);
    char name[64];
    nr_str(&b, name, sizeof name);
    Lobby *l = lob_in(id);
    if (!l || l->owner != steam_account() || (!lob_member(l, m->account) && (!l->joinable || (uint32_t)l->nm >= l->max ||
                                                                          l->nm >= NMEM))) {
        uint32_t why[2] = {id, l ? 4u : 2u};                  /* k_EChatRoomEnterResponseFull / DoesntExist */
        net_send(&m->from, NM_JOIN_FAIL, 1, why, sizeof why);
        return;
    }
    if (!lob_member(l, m->account)) {
        Member *nm = &l->m[l->nm++];
        memset(nm, 0, sizeof *nm);
        nm->acct = m->account;
        nm->addr = m->from;
        snprintf(nm->name, sizeof nm->name, "%s", name);
        lob_cb_chat_update(l, m->account, 1);
        fprintf(stderr, "usf: net: %s (%u) joined lobby %08x\n", name, m->account, id);
        usf_input_event("joined");
    }
    lob_broadcast(l);
}
static void on_join_fail(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    uint32_t id = nr_u32(&b), why = nr_u32(&b);
    if (lob_join_call && id == lob_join_id) { lob_enter_result(lob_join_call, id, why); lob_join_call = 0; }
}
static void on_state(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    Lobby l;
    if (!get_lobby(&b, &l) || l.owner != m->account || !lob_member(&l, steam_account())) return;
    Lobby *c = lob_in(l.id);
    if (!c) {                                                /* our join was accepted */
        if (!lob_join_call || lob_join_id != l.id) return;
        for (int i = 0; i < NLOBBY && !c; i++) if (!lob_cur[i].id) c = &lob_cur[i];
        if (!c) return;
        *c = l;
        for (int i = 0; i < l.nm; i++)
            if (l.m[i].addr.port && l.m[i].acct != steam_account()) net_learn(l.m[i].acct, &l.m[i].addr);
        lob_enter_result(lob_join_call, l.id, 1);
        lob_join_call = 0;
        usf_input_event("entered");
        return;
    }
    apply_state(c, &l);
}
static void on_leave(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    Lobby *l = lob_in(nr_u32(&b));
    if (!l) return;
    for (int i = 0; i < l->nm; i++)
        if (l->m[i].acct == m->account) {
            l->m[i] = l->m[--l->nm];
            lob_cb_chat_update(l, m->account, 2);
            fprintf(stderr, "usf: net: %u left lobby %08x\n", m->account, l->id);
            if (m->account == l->owner) l->owner = 0;          /* the owner closed it */
            else if (l->owner == steam_account()) lob_broadcast(l);
            break;
        }
}
static void on_member_data(const NetMsg *m) {
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    Lobby *l = lob_in(nr_u32(&b));
    char k[64], v[256];
    nr_str(&b, k, sizeof k);
    nr_str(&b, v, sizeof v);
    Member *me = l && l->owner == steam_account() ? lob_member(l, m->account) : NULL;
    if (me && lob_kv_set(me->kv, &me->nkv, 8, k, v)) { lob_cb_data(l, m->account); lob_broadcast(l); }
}
void lob_post_chat(Lobby *l, uint32_t from, const uint8_t *d, uint32_t n) {
    Chat *c = &lob_chats[lob_next_chat % 32];
    c->from = from;
    c->id = lob_next_chat++;
    c->len = (int)(n < sizeof c->data ? n : sizeof c->data);
    memcpy(c->data, d, (size_t)c->len);
    uint32_t cb[6] = {l->id, STEAM_LOBBY_HI, from, STEAM_ID_HI, 1, c->id};   /* k_EChatEntryTypeChatMsg */
    steam_post(507, cb, sizeof cb);
}
static void on_chat(const NetMsg *m) {                   /* lobby, original sender, bytes */
    NetBuf b = {(uint8_t *)m->data, 0, m->len, 0};
    Lobby *l = lob_in(nr_u32(&b));
    uint32_t from = nr_u32(&b), n = nr_u32(&b);
    const uint8_t *d = nr_bytes(&b, n);
    if (!l || !d) return;
    if (l->owner == steam_account())                       /* relay to the others */
        for (int i = 0; i < l->nm; i++)
            if (l->m[i].acct != steam_account() && l->m[i].acct != from)
                net_send_account(l->m[i].acct, NM_CHAT, 1, m->data, m->len);
    lob_post_chat(l, from, d, n);
}

void lob_enqueue(const NetMsg *m) {                   /* the network thread */
    pthread_mutex_lock(&qmu);
    if (ninq < 256) {
        Queued *q = &inq[ninq++];
        q->m = *m;
        q->copy = malloc(m->len ? m->len : 1);
        memcpy(q->copy, m->data, m->len);
        q->m.data = q->copy;
    }
    pthread_mutex_unlock(&qmu);
}

/* ---- searching ---- */
static int cmp_ok(long a, long b, int cmp) {
    switch (cmp) {
    case -2: return a <= b;
    case -1: return a < b;
    case 0: return a == b;
    case 1: return a > b;
    case 2: return a >= b;
    case 3: return a != b;
    }
    return 1;
}
static int passes(const Lobby *l) {
    if (l->type < 2 || !l->joinable || (uint32_t)l->nm >= l->max) return 0;
    if (lob_slots && (int)l->max - l->nm < lob_slots) return 0;
    for (int i = 0; i < lob_nfilt; i++) {
        const char *v = lob_kv_get(l->kv, l->nkv, lob_filt[i].key);
        if (lob_filt[i].is_num) {
            if (!v || !cmp_ok(strtol(v, NULL, 10), lob_filt[i].num, lob_filt[i].cmp)) return 0;
        } else {
            int c = strcmp(v ? v : "", lob_filt[i].sval);
            if (!cmp_ok(c, 0, lob_filt[i].cmp)) return 0;
        }
    }
    return 1;
}
static void lob_finish_list(void) {
    lob_nlisted = 0;
    for (int i = 0; i < lob_nfound; i++) {
        int ok = passes(&lob_found[i]);
        fprintf(stderr, "usf: net: lobby %08x of %u (%d/%u members) %s the search\n", lob_found[i].id, lob_found[i].owner,
                lob_found[i].nm, lob_found[i].max, ok ? "passes" : "fails");
        if (ok) lob_listed[lob_nlisted++] = &lob_found[i];
    }
    uint32_t n = (uint32_t)lob_nlisted;
    steam_call_done(lob_list_call, 510, &n, 4);
    lob_list_call = 0;
    lob_nfilt = lob_slots = 0;                                /* Steam clears the filters after each request */
}

void steam_mm_tick(CPU *c) {
    (void)c;
    pthread_mutex_lock(&qmu);
    int n = ninq;
    Queued local[256];
    memcpy(local, inq, sizeof(Queued) * (size_t)n);
    ninq = 0;
    pthread_mutex_unlock(&qmu);
    pthread_mutex_lock(&lob_mu);
    for (int i = 0; i < n; i++) {
        const NetMsg *m = &local[i].m;
        switch (m->type) {
        case NM_QUERY: on_query(m); break;
        case NM_INFO: on_info(m); break;
        case NM_JOIN: on_join(m); break;
        case NM_JOIN_FAIL: on_join_fail(m); break;
        case NM_STATE: on_state(m); break;
        case NM_LEAVE: on_leave(m); break;
        case NM_MEMBER_DATA: on_member_data(m); break;
        case NM_CHAT: on_chat(m); break;
        }
        free(local[i].copy);
    }
    if (lob_list_call && net_ms() >= lob_list_end) lob_finish_list();
    if (lob_join_call && net_ms() >= lob_join_end) { lob_enter_result(lob_join_call, lob_join_id, 5); lob_join_call = 0; }   /* Error */
    pthread_mutex_unlock(&lob_mu);
}
