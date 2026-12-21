/* Our network for online play (see net.h): one UDP socket, a thread that receives and resends, and a small reliable
 * layer.
 *
 * What it does: binds UDP port USF_NET_PORT (default: the first free one of 47610..47625, so several instances can
 * run on one machine), and runs a thread that receives datagrams and hands each message to the handler of its type
 * (net_on). Every datagram starts with a 20-byte header: "U4NT", version, type, flags, the sequence number, the
 * sender's account id and a stream nonce (a restarted peer, or one given up on, starts a new stream). Reliable messages (lobby
 * changes, the game's reliable P2P packets) are numbered per peer address, delivered in order exactly once,
 * acknowledged (NM_ACK carries the next expected number) and resent every 40 ms until acknowledged (given up after
 * 10 s). Unreliable ones are sent once. Lobby searches (net_query_all) go to the USF_NET_PEER addresses, to the
 * other local ports on 127.0.0.1 and, unless USF_NET_LAN=0, as a LAN broadcast to the same ports.
 * Why our own and not ENet / GameNetworkingSockets: the game needs only datagrams with optional order and delivery,
 * a few hundred lines with no dependency for the PC and Android builds.
 * What it does not do: NAT traversal, relays, encryption, congestion control, fragmenting (a message is at most
 * one datagram, 60000 bytes; the game's packets are small).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "hle.h"
#include "net.h"

#define MAGIC 0x544E3455u            /* "U4NT" */
#define VERSION 1
#define HDR 20
#define MAXMSG 60000
#define BASE_PORT 47610
#define NPORTS 16
#define NPEERS 32
#define WINDOW 256                   /* reliable: messages in flight / buffered out of order, per peer */
#define RESEND_MS 40
#define GIVEUP_MS 10000

typedef struct { uint32_t seq, len; int64_t first, last; uint8_t *buf; } Out;
typedef struct {
    NetAddr a;
    uint32_t out_next, out_base;     /* next number to give; oldest not acknowledged */
    uint32_t out_nonce;              /* our stream to this peer (new after a give-up: the peer starts over) */
    Out out[WINDOW];
    uint32_t in_next, in_nonce;      /* next number to deliver, the sender's nonce it belongs to */
    uint8_t *in_buf[WINDOW];         /* out-of-order arrivals (the datagram, header included) */
    uint32_t in_len[WINDOW];
} Peer;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int fd = -1, started, failed;
static uint16_t my_port;
static uint32_t my_account, my_nonce;   /* my_nonce: seeds the per-peer stream nonces */
static char my_name[64];
static Peer peers[NPEERS];
static int npeers;
static NetHandler handlers[NM_COUNT];
static struct { uint32_t account; NetAddr a; } book[64];
static int nbook;
static NetAddr targets[16];
static int ntargets;

int64_t net_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int net_log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("USF_NET_LOG") ? atoi(getenv("USF_NET_LOG")) : 0;
    return on;
}

int net_enabled(void) {
    const char *e = getenv("USF_NET");
    if (e) return atoi(e) != 0;
    return getenv("USF_NET_ID") || getenv("USF_NET_PEER");
}

static uint32_t random32(void) {
    uint32_t v = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { if (fread(&v, 4, 1, f) != 1) v = 0; fclose(f); }
    if (!v) v = (uint32_t)net_ms() * 2654435761u ^ (uint32_t)getpid();
    return v;
}

uint32_t net_account(void) {
    if (my_account) return my_account;
    const char *e = getenv("USF_NET_ID");
    if (e && strtoul(e, NULL, 0)) return my_account = (uint32_t)strtoul(e, NULL, 0);
    char p[1200];
    snprintf(p, sizeof p, "%s/net_id.txt", g_data_dir);
    FILE *f = fopen(p, "r");
    if (f) { if (fscanf(f, "%u", &my_account) != 1) my_account = 0; fclose(f); }
    if (!my_account) {
        my_account = (random32() & 0x7FFFFFFFu) | 0x100u;   /* never 1: the offline id */
        f = fopen(p, "w");
        if (f) { fprintf(f, "%u\n", my_account); fclose(f); }
    }
    return my_account;
}

const char *net_persona(void) {
    if (!my_name[0]) {
        const char *e = getenv("USF_NET_NAME");
        if (e && *e) snprintf(my_name, sizeof my_name, "%s", e);
        else snprintf(my_name, sizeof my_name, "Player %u", net_account());
    }
    return my_name;
}

void net_on(int type, NetHandler h) { if (type > 0 && type < NM_COUNT) handlers[type] = h; }

/* ---- the address book: account -> where its messages come from ---- */
void net_learn(uint32_t account, const NetAddr *a) {
    if (!account || account == net_account() || !a->port) return;
    pthread_mutex_lock(&mu);
    int i = 0;
    while (i < nbook && book[i].account != account) i++;
    if (i == nbook && nbook < 64) nbook++;
    if (i < 64) { book[i].account = account; book[i].a = *a; }
    pthread_mutex_unlock(&mu);
}
int net_addr_of(uint32_t account, NetAddr *out) {
    int ok = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nbook; i++) if (book[i].account == account) { *out = book[i].a; ok = 1; }
    pthread_mutex_unlock(&mu);
    return ok;
}

/* ---- sending ---- */
static Peer *peer_of(const NetAddr *a) {               /* with mu held */
    for (int i = 0; i < npeers; i++) if (peers[i].a.ip == a->ip && peers[i].a.port == a->port) return &peers[i];
    if (npeers == NPEERS) return NULL;
    Peer *p = &peers[npeers++];
    memset(p, 0, sizeof *p);
    p->a = *a;
    p->out_next = p->out_base = 1;
    p->out_nonce = my_nonce += 0x9E3779B9u;
    p->in_next = 1;
    return p;
}
static void put_hdr(uint8_t *h, int type, int rel, uint32_t seq, uint32_t nonce) {
    uint32_t w[5] = {MAGIC, (uint32_t)VERSION | (uint32_t)type << 8 | (uint32_t)(rel ? 1 : 0) << 16, seq, net_account(),
                     nonce};
    memcpy(h, w, HDR);
}
static void raw_send(const NetAddr *to, const uint8_t *d, uint32_t n) {
    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = to->port, .sin_addr.s_addr = to->ip};
    sendto(fd, d, n, 0, (struct sockaddr *)&sa, sizeof sa);
}

void net_send(const NetAddr *to, int type, int reliable, const void *body, uint32_t len) {
    if (net_start() || len > MAXMSG) return;
    uint8_t *d = malloc(HDR + len);
    memcpy(d + HDR, body, len);
    if (!reliable) {
        put_hdr(d, type, 0, 0, 0);
        raw_send(to, d, HDR + len);
        free(d);
        return;
    }
    pthread_mutex_lock(&mu);
    Peer *p = peer_of(to);
    if (!p || p->out_next - p->out_base >= WINDOW) {
        pthread_mutex_unlock(&mu);
        fprintf(stderr, "usf: net: reliable queue to %s:%u full, message dropped\n",
                inet_ntoa((struct in_addr){to->ip}), ntohs(to->port));
        free(d);
        return;
    }
    uint32_t seq = p->out_next++;
    put_hdr(d, type, 1, seq, p->out_nonce);
    int64_t now = net_ms();
    p->out[seq % WINDOW] = (Out){seq, HDR + len, now, now, d};
    raw_send(to, d, HDR + len);
    pthread_mutex_unlock(&mu);
}

int net_send_account(uint32_t account, int type, int reliable, const void *body, uint32_t len) {
    NetAddr a;
    if (!net_addr_of(account, &a)) return 0;
    net_send(&a, type, reliable, body, len);
    return 1;
}

void net_query_all(int type, const void *body, uint32_t len) {
    if (net_start()) return;
    for (int i = 0; i < ntargets; i++) net_send(&targets[i], type, 0, body, len);
    for (int k = 0; k < NPORTS; k++) {
        if (BASE_PORT + k == my_port) continue;
        NetAddr a = {htonl(INADDR_LOOPBACK), htons((uint16_t)(BASE_PORT + k))};
        net_send(&a, type, 0, body, len);
        const char *lan = getenv("USF_NET_LAN");
        if (!lan || atoi(lan)) { a.ip = htonl(INADDR_BROADCAST); net_send(&a, type, 0, body, len); }
    }
}

/* ---- receiving (the network thread) ---- */
static void deliver(const NetAddr *from, const uint8_t *d, uint32_t n) {
    uint32_t w[5];
    memcpy(w, d, HDR);
    int type = (int)(w[1] >> 8 & 255);
    NetAddr a = *from;
    net_learn(w[3], &a);
    if (type > 0 && type < NM_COUNT && handlers[type]) {
        NetMsg m = {a, w[3], type, d + HDR, n - HDR};
        handlers[type](&m);
    }
}

static void on_datagram(const NetAddr *from, uint8_t *d, uint32_t n) {
    uint32_t w[5];
    if (n < HDR) return;
    memcpy(w, d, HDR);
    if (w[0] != MAGIC || (w[1] & 255) != VERSION || w[3] == net_account()) return;   /* our own broadcast too */
    int type = (int)(w[1] >> 8 & 255), rel = (int)(w[1] >> 16 & 1);
    if (type == NM_ACK) {
        if (n < HDR + 4) return;
        uint32_t nonce;
        memcpy(&nonce, d + HDR, 4);
        pthread_mutex_lock(&mu);
        Peer *p = peer_of(from);
        while (p && nonce == p->out_nonce && p->out_base < w[2] && p->out_base < p->out_next) {
            Out *o = &p->out[p->out_base % WINDOW];
            free(o->buf);
            o->buf = NULL;
            p->out_base++;
        }
        pthread_mutex_unlock(&mu);
        return;
    }
    if (!rel) { deliver(from, d, n); return; }
    /* reliable: in order, once; out-of-order ones wait in the window */
    uint8_t *ready[WINDOW];
    uint32_t rlen[WINDOW];
    int nready = 0;
    pthread_mutex_lock(&mu);
    Peer *p = peer_of(from);
    if (!p) { pthread_mutex_unlock(&mu); return; }
    if (p->in_nonce != w[4]) {                             /* a new stream (the peer restarted) */
        for (int i = 0; i < WINDOW; i++) { free(p->in_buf[i]); p->in_buf[i] = NULL; }
        p->in_nonce = w[4];
        p->in_next = 1;
    }
    uint32_t seq = w[2];
    if (seq >= p->in_next && seq - p->in_next < WINDOW && !p->in_buf[seq % WINDOW]) {
        p->in_buf[seq % WINDOW] = malloc(n);
        memcpy(p->in_buf[seq % WINDOW], d, n);
        p->in_len[seq % WINDOW] = n;
    }
    while (p->in_buf[p->in_next % WINDOW]) {
        uint32_t k = p->in_next % WINDOW;
        ready[nready] = p->in_buf[k];
        rlen[nready++] = p->in_len[k];
        p->in_buf[k] = NULL;
        p->in_next++;
    }
    uint8_t ack[HDR + 4];
    put_hdr(ack, NM_ACK, 0, p->in_next, 0);
    memcpy(ack + HDR, &w[4], 4);
    pthread_mutex_unlock(&mu);
    raw_send(from, ack, sizeof ack);
    for (int i = 0; i < nready; i++) { deliver(from, ready[i], rlen[i]); free(ready[i]); }
}

static void resend(void) {
    int64_t now = net_ms();
    pthread_mutex_lock(&mu);
    for (int i = 0; i < npeers; i++) {
        Peer *p = &peers[i];
        for (uint32_t s = p->out_base; s != p->out_next; s++) {
            Out *o = &p->out[s % WINDOW];
            if (!o->buf || now - o->last < RESEND_MS) continue;
            if (now - o->first > GIVEUP_MS) {                /* the peer is gone: drop its whole queue */
                fprintf(stderr, "usf: net: %s:%u does not answer, %u messages dropped\n",
                        inet_ntoa((struct in_addr){p->a.ip}), ntohs(p->a.port), p->out_next - p->out_base);
                for (uint32_t t = p->out_base; t != p->out_next; t++) {
                    free(p->out[t % WINDOW].buf);
                    p->out[t % WINDOW].buf = NULL;
                }
                p->out_base = p->out_next = 1;
                p->out_nonce = my_nonce += 0x9E3779B9u;
                break;
            }
            o->last = now;
            raw_send(&p->a, o->buf, o->len);
        }
    }
    pthread_mutex_unlock(&mu);
}

static void *net_thread(void *arg) {
    (void)arg;
    static uint8_t buf[65536];
    for (;;) {
        struct pollfd pf = {fd, POLLIN, 0};
        if (poll(&pf, 1, 5) > 0)
            for (;;) {
                struct sockaddr_in sa;
                socklen_t sl = sizeof sa;
                ssize_t n = recvfrom(fd, buf, sizeof buf, MSG_DONTWAIT, (struct sockaddr *)&sa, &sl);
                if (n < 0) break;
                NetAddr a = {sa.sin_addr.s_addr, sa.sin_port};
                on_datagram(&a, buf, (uint32_t)n);
            }
        resend();
    }
    return NULL;
}

static void add_target(const char *spec) {             /* "host:port" or "host" (the base port) */
    char host[256];
    snprintf(host, sizeof host, "%s", spec);
    char *colon = strrchr(host, ':');
    int port = BASE_PORT;
    if (colon) { *colon = 0; port = atoi(colon + 1); }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) || !res) { fprintf(stderr, "usf: net: cannot resolve %s\n", host); return; }
    if (ntargets < 16)
        targets[ntargets++] = (NetAddr){((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr, htons((uint16_t)port)};
    freeaddrinfo(res);
}

int net_start(void) {
    pthread_mutex_lock(&mu);
    if (started || failed) { pthread_mutex_unlock(&mu); return failed; }
    my_nonce = random32() | 1u;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    const char *e = getenv("USF_NET_PORT");
    int first = e ? atoi(e) : BASE_PORT, last = e ? first : BASE_PORT + NPORTS - 1;
    for (int port = first; fd >= 0 && port <= last && !my_port; port++) {
        struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = INADDR_ANY};
        if (bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0) my_port = (uint16_t)port;
    }
    if (!my_port) {
        fprintf(stderr, "usf: net: no UDP port free in %d..%d (%s): online play is off\n", first, last, strerror(errno));
        failed = 1;
        pthread_mutex_unlock(&mu);
        return 1;
    }
    const char *peer = getenv("USF_NET_PEER");
    for (const char *q = peer; q && *q;) {
        char one_peer[256];
        size_t n = strcspn(q, ",");
        snprintf(one_peer, sizeof one_peer, "%.*s", (int)n, q);
        if (one_peer[0]) add_target(one_peer);
        q += n;
        if (*q) q++;
    }
    started = 1;
    pthread_mutex_unlock(&mu);
    pthread_t t;
    pthread_create(&t, NULL, net_thread, NULL);
    fprintf(stderr, "usf: net: UDP port %u, id %u (\"%s\"), %d peer address(es)%s\n", my_port, net_account(),
            net_persona(), ntargets, getenv("USF_NET_LAN") && !atoi(getenv("USF_NET_LAN")) ? "" : ", LAN broadcast");
    return 0;
}

/* ---- message building and reading ---- */
static void nb_grow(NetBuf *b, uint32_t n) {
    if (b->n + n <= b->cap) return;
    b->cap = (b->n + n) * 2 + 64;
    b->p = realloc(b->p, b->cap);
}
void nb_bytes(NetBuf *b, const void *p, uint32_t n) { nb_grow(b, n); memcpy(b->p + b->n, p, n); b->n += n; }
void nb_u8(NetBuf *b, uint32_t v) { uint8_t x = (uint8_t)v; nb_bytes(b, &x, 1); }
void nb_u32(NetBuf *b, uint32_t v) { nb_bytes(b, &v, 4); }
void nb_str(NetBuf *b, const char *s) { uint32_t n = (uint32_t)strlen(s); nb_u32(b, n); nb_bytes(b, s, n); }
const uint8_t *nr_bytes(NetBuf *b, uint32_t n) {
    if (b->bad || b->n + n > b->cap) { b->bad = 1; return NULL; }
    const uint8_t *p = b->p + b->n;
    b->n += n;
    return p;
}
uint32_t nr_u8(NetBuf *b) { const uint8_t *p = nr_bytes(b, 1); return p ? *p : 0; }
uint32_t nr_u32(NetBuf *b) { uint32_t v = 0; const uint8_t *p = nr_bytes(b, 4); if (p) memcpy(&v, p, 4); return v; }
void nr_str(NetBuf *b, char *out, uint32_t cap) {
    uint32_t n = nr_u32(b);
    const uint8_t *p = nr_bytes(b, n);
    if (!p || !cap) { if (cap) out[0] = 0; return; }
    uint32_t k = n < cap - 1 ? n : cap - 1;
    memcpy(out, p, k);
    out[k] = 0;
}
