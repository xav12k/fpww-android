/* ISteamNetworking005 over our own network (net.h): the game's P2P packets between instances of the port.
 *
 * What it does: SendP2PPacket sends one NM_P2P message to the player's address (learned from its lobby messages):
 * send types 0 / 1 (unreliable, unreliable-no-delay) as single datagrams, 2 / 3 (reliable, reliable-with-
 * buffering) through the reliable layer, so they arrive once and in order. Received packets wait in one queue, read
 * per channel in arrival order by IsP2PPacketAvailable / ReadP2PPacket (the game polls channels 1001, 1002, 1003 and
 * 1010 from its Comsys code, study 3.1). The first packet from a player we never sent to and did not accept posts
 * P2PSessionRequest_t (1202), as Steam does; its packets are readable at once (in a lobby the game accepts them
 * anyway). Every second with traffic, one log line gives the packets per second per channel, both ways.
 * Why: the game's own netcode (delay-based, its own QoS ping on channel 1003) runs unchanged on top.
 * What it does not do: relays, NAT traversal, the listen-socket half of the interface (slots 8 and up: the game does
 * not use them), packet size limits (Steam cuts unreliable packets at 1200 bytes; the game stays below).
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"
#include "steam.h"

#define QMAX 4096

typedef struct { uint32_t from, channel, len; uint8_t *data; } Packet;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static Packet q[QMAX];
static int nq;
static uint32_t known[64];          /* players we sent to or accepted */
static int nknown;
static uint32_t asked[64];          /* players a P2PSessionRequest_t was posted for */
static int nasked;
static uint32_t o_net;

/* per channel: packets sent / received since the last log line */
typedef struct { uint32_t ch, tx, rx, txb, rxb; } ChanStat;
static ChanStat stats[16];
static int64_t stat_t0;
static int battle;                  /* scripted-input event "battle": 40 game packets within a second */

static ChanStat *stat_of(uint32_t ch) {             /* with mu held */
    for (int i = 0; i < 16; i++) if (stats[i].ch == ch || !stats[i].ch) { stats[i].ch = ch; return &stats[i]; }
    return &stats[15];
}
static void stat_log(void) {                        /* with mu held */
    int64_t now = net_ms();
    if (!stat_t0) stat_t0 = now;
    if (now - stat_t0 < 1000) return;
    char line[512];
    int n = 0, any = 0;
    for (int i = 0; i < 16 && stats[i].ch; i++) {
        ChanStat *s = &stats[i];
        if (s->tx | s->rx) any = 1;
        n += snprintf(line + n, sizeof line - (size_t)n, " ch%u tx %u rx %u (%u/%u B)", s->ch, s->tx, s->rx, s->txb,
                      s->rxb);
        s->tx = s->rx = s->txb = s->rxb = 0;
        if (n > 400) break;
    }
    if (any) fprintf(stderr, "usf: p2p %.1fs:%s\n", (double)(now - stat_t0) / 1000.0, line);
    stat_t0 = now;
}

static int in_list(const uint32_t *l, int n, uint32_t v) {
    for (int i = 0; i < n; i++) if (l[i] == v) return 1;
    return 0;
}
static void add_list(uint32_t *l, int *n, uint32_t v) { if (!in_list(l, *n, v) && *n < 64) l[(*n)++] = v; }

/* USF_NET_LOG=2: every packet in hex (the first 48 bytes) */
static void dump(const char *what, uint32_t who, uint32_t ch, uint32_t type, const uint8_t *d, uint32_t n) {
    char hex[160];
    int k = 0;
    for (uint32_t i = 0; i < n && i < 48; i++) k += snprintf(hex + k, sizeof hex - (size_t)k, "%02x", d[i]);
    fprintf(stderr, "usf: p2p [%u] %s %u ch%u t%u %ub %s\n", usf_frame(), what, who, ch, type, n, hex);
}

/* the network thread: a packet arrived */
static void on_p2p(const NetMsg *m) {
    if (m->len < 5) return;
    uint32_t ch;
    memcpy(&ch, m->data, 4);
    uint32_t len = m->len - 5;
    pthread_mutex_lock(&mu);
    ChanStat *s = stat_of(ch);
    s->rx++;
    s->rxb += len;
    if (nq < QMAX) {
        uint8_t *d = malloc(len ? len : 1);
        memcpy(d, m->data + 5, len);
        q[nq++] = (Packet){m->account, ch, len, d};
    }
    int ask = !in_list(known, nknown, m->account) && !in_list(asked, nasked, m->account);
    if (ask) add_list(asked, &nasked, m->account);
    pthread_mutex_unlock(&mu);
    if (ask) {
        uint32_t req[2] = {m->account, STEAM_ID_HI};           /* P2PSessionRequest_t: CSteamID m_steamIDRemote */
        net_log("P2PSessionRequest from %u\n", m->account);
        steam_post(1202, req, sizeof req);
    }
}

static uint32_t n_SendP2PPacket(CPU *c, uint32_t a) {        /* (CSteamID to, data, size, EP2PSend, channel) */
    (void)c;
    uint32_t to = ARG(0), size = ARG(3), type = ARG(4), ch = ARG(5);
    NetBuf b = {0};
    nb_u32(&b, ch);
    nb_u8(&b, type);
    nb_bytes(&b, HOST(ARG(2)), size);
    int ok = net_send_account(to, NM_P2P, type >= 2, b.p, b.n);
    if (net_log_on() > 1) dump("send", to, ch, type, HOST(ARG(2)), size);
    free(b.p);
    pthread_mutex_lock(&mu);
    add_list(known, &nknown, to);
    ChanStat *s = stat_of(ch);
    s->tx++;
    s->txb += size;
    if (ch == 1001 && s->tx == 40 && net_ms() - stat_t0 < 1000) battle = 1;   /* the match's input stream began */
    stat_log();
    pthread_mutex_unlock(&mu);
    if (battle == 1) { battle = 2; usf_input_event("battle"); }
    if (!ok) net_log("SendP2PPacket to %u: no address known, dropped\n", to);
    return (uint32_t)ok;
}
static int first_of(uint32_t ch) {                            /* with mu held */
    for (int i = 0; i < nq; i++) if (q[i].channel == ch) return i;
    return -1;
}
static uint32_t n_IsP2PPacketAvailable(CPU *c, uint32_t a) { /* (uint32 *size, channel) */
    (void)c;
    pthread_mutex_lock(&mu);
    int i = first_of(ARG(1));
    if (i >= 0 && ARG(0)) W32(ARG(0), q[i].len);
    stat_log();
    pthread_mutex_unlock(&mu);
    return i >= 0;
}
static uint32_t n_ReadP2PPacket(CPU *c, uint32_t a) {        /* (dest, cap, uint32 *size, CSteamID *from, channel) */
    (void)c;
    pthread_mutex_lock(&mu);
    int i = first_of(ARG(4));
    if (i < 0) { pthread_mutex_unlock(&mu); return 0; }
    Packet p = q[i];
    memmove(&q[i], &q[i + 1], sizeof(Packet) * (size_t)(nq - i - 1));
    nq--;
    pthread_mutex_unlock(&mu);
    memcpy(HOST(ARG(0)), p.data, p.len < ARG(1) ? p.len : ARG(1));
    if (net_log_on() > 1) dump("read", p.from, p.channel, ARG(1), p.data, p.len);
    if (ARG(2)) W32(ARG(2), p.len);
    if (ARG(3)) { W32(ARG(3), p.from); W32(ARG(3) + 4, STEAM_ID_HI); }
    free(p.data);
    return 1;
}
static void drop(uint32_t from, int all, uint32_t ch) {       /* with mu held */
    int k = 0;
    for (int i = 0; i < nq; i++) {
        if (q[i].from == from && (all || q[i].channel == ch)) { free(q[i].data); continue; }
        q[k++] = q[i];
    }
    nq = k;
}
static uint32_t n_AcceptP2PSessionWithUser(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&mu);
    add_list(known, &nknown, ARG(0));
    pthread_mutex_unlock(&mu);
    net_log("AcceptP2PSessionWithUser(%u)\n", ARG(0));
    return 1;
}
static uint32_t n_CloseP2PSessionWithUser(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&mu);
    drop(ARG(0), 1, 0);
    for (int i = 0; i < nknown; i++) if (known[i] == ARG(0)) known[i--] = known[--nknown];
    for (int i = 0; i < nasked; i++) if (asked[i] == ARG(0)) asked[i--] = asked[--nasked];
    pthread_mutex_unlock(&mu);
    net_log("CloseP2PSessionWithUser(%u)\n", ARG(0));
    return 1;
}
static uint32_t n_CloseP2PChannelWithUser(CPU *c, uint32_t a) {   /* (CSteamID, channel) */
    (void)c;
    pthread_mutex_lock(&mu);
    drop(ARG(0), 0, ARG(2));
    pthread_mutex_unlock(&mu);
    net_log("CloseP2PChannelWithUser(%u, %u)\n", ARG(0), ARG(2));
    return 1;
}
static uint32_t n_GetP2PSessionState(CPU *c, uint32_t a) {    /* (CSteamID, P2PSessionState_t *) */
    (void)c;
    NetAddr ad;
    int ok = net_addr_of(ARG(0), &ad);
    uint32_t p = ARG(2);
    memset(HOST(p), 0, 20);
    if (ok) {
        W8(p, 1);                                              /* m_bConnectionActive */
        W32(p + 12, __builtin_bswap32(ad.ip));                 /* m_nRemoteIP (host order) */
        W16(p + 16, __builtin_bswap16(ad.port));
    }
    return (uint32_t)ok;
}
static uint32_t ret1(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
static const SteamMethod k_net[] = {
    {0, "SendP2PPacket", n_SendP2PPacket, 6},
    {1, "IsP2PPacketAvailable", n_IsP2PPacketAvailable, 2},
    {2, "ReadP2PPacket", n_ReadP2PPacket, 5},
    {3, "AcceptP2PSessionWithUser", n_AcceptP2PSessionWithUser, 2},
    {4, "CloseP2PSessionWithUser", n_CloseP2PSessionWithUser, 2},
    {5, "CloseP2PChannelWithUser", n_CloseP2PChannelWithUser, 3},
    {6, "GetP2PSessionState", n_GetP2PSessionState, 3},
    {7, "AllowP2PPacketRelay", ret1, 1},
};
static const SteamMethod k_net_off[] = {                       /* online play off: nothing ever arrives */
    {0, "SendP2PPacket", NULL, 6}, {1, "IsP2PPacketAvailable", NULL, 2}, {2, "ReadP2PPacket", NULL, 5},
};

uint32_t x_SteamNetworking(CPU *c, uint32_t a) {
    (void)c; (void)a;
    if (!net_enabled() || net_start())
        return steam_interface(&o_net, "ISteamNetworking005", k_net_off, 3);
    net_on(NM_P2P, on_p2p);
    return steam_interface(&o_net, "ISteamNetworking005", k_net, (int)(sizeof k_net / sizeof k_net[0]));
}
