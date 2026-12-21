/* Our own network for online play between builds of this port (net_udp.c), used by the Steam layer's
 * ISteamMatchmaking009 (steam_matchmaking.c) and ISteamNetworking005 (steam_networking.c).
 *
 * What it is for: the game plays online through Steam lobbies and Steam P2P packets (study
 * achievements-steam-online.md, part 3). We answer those interfaces ourselves over plain UDP between instances of the
 * port on the same machine or LAN, or at an address the player gives (USF_NET_PEER). Each player has a made-up
 * CSteamID (USF_NET_ID, else a random id kept in the data folder) and a name (USF_NET_NAME).
 * What it does not do: talk to Steam or to Valve's servers, meet Windows players, cross NATs (no rendezvous or relay
 * server), encrypt anything.
 */
#ifndef USF_NET_H
#define USF_NET_H

#include <stdint.h>
#include <stdio.h>

/* message types on the wire (one UDP datagram each) */
enum {
    NM_ACK = 1,          /* reliable layer: "everything before seq arrived" */
    NM_QUERY,            /* lobby search: "which lobbies do you own?" (unreliable, sent to every known address) */
    NM_INFO,             /* answer: one lobby's state (unreliable) */
    NM_JOIN,             /* member -> owner: join this lobby */
    NM_JOIN_FAIL,        /* owner -> member: full, gone or closed */
    NM_STATE,            /* owner -> members: the lobby's whole state after a change */
    NM_LEAVE,            /* member -> owner, or owner -> members (the lobby is closed) */
    NM_MEMBER_DATA,      /* member -> owner: SetLobbyMemberData */
    NM_CHAT,             /* member -> owner -> every member: SendLobbyChatMsg */
    NM_P2P,              /* ISteamNetworking packet: channel, send type, bytes */
    NM_COUNT
};

typedef struct { uint32_t ip; uint16_t port; } NetAddr;   /* network byte order */

/* a received message, handed to the handler of its type on the network thread */
typedef struct {
    NetAddr from;
    uint32_t account;    /* the sender's account id (low dword of its CSteamID) */
    int type;
    const uint8_t *data;
    uint32_t len;
} NetMsg;
typedef void (*NetHandler)(const NetMsg *m);

int net_enabled(void);                 /* USF_NET=1, or USF_NET_ID / USF_NET_PEER set */
int net_start(void);                   /* opens the socket and the thread once; 0 = up */
uint32_t net_account(void);            /* our account id: USF_NET_ID, else a random one kept in <data>/net_id.txt */
const char *net_persona(void);         /* USF_NET_NAME, else "Player <id>" */
void net_on(int type, NetHandler h);   /* handler for a type, called on the network thread */
/* send to one address; reliable = in order, acknowledged and resent until it arrives */
void net_send(const NetAddr *to, int type, int reliable, const void *body, uint32_t len);
int net_send_account(uint32_t account, int type, int reliable, const void *body, uint32_t len);   /* 0 = unknown */
void net_query_all(int type, const void *body, uint32_t len);   /* USF_NET_PEER, local ports, LAN broadcast */
int net_addr_of(uint32_t account, NetAddr *out);                 /* learned from its messages */
void net_learn(uint32_t account, const NetAddr *a);              /* e.g. from a lobby's member list */
int64_t net_ms(void);                  /* monotonic milliseconds */
int net_log_on(void);                  /* USF_NET_LOG=1: every lobby and session call is logged; 2: and packets */
uint32_t usf_frame(void);
#define net_log(...) do { if (net_log_on()) { fprintf(stderr, "usf: net [%u]: ", usf_frame()); fprintf(stderr, __VA_ARGS__); } } while (0)

/* little-endian message building and reading */
typedef struct { uint8_t *p; uint32_t n, cap; int bad; } NetBuf;
void nb_u8(NetBuf *b, uint32_t v);
void nb_u32(NetBuf *b, uint32_t v);
void nb_str(NetBuf *b, const char *s);
void nb_bytes(NetBuf *b, const void *p, uint32_t n);
uint32_t nr_u8(NetBuf *b);
uint32_t nr_u32(NetBuf *b);
void nr_str(NetBuf *b, char *out, uint32_t cap);
const uint8_t *nr_bytes(NetBuf *b, uint32_t n);

#endif
