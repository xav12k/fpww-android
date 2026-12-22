/* ws2_32, offline: byte order and address text work; sockets exist but reach nobody, so the game takes its offline
 * path. (Online play of this game goes through Steam's network, which an Android phone does not have.)
 */
#include <string.h>

#include "hle.h"
#include "thread.h"

static __thread uint32_t wsa_error;
#define ERR(name, e, r) uint32_t x_##name(CPU *c, uint32_t a) { (void)c; (void)a; wsa_error = e; return r; }

uint32_t x_htonl(CPU *c, uint32_t a) { (void)c; return __builtin_bswap32(ARG(0)); }
uint32_t x_ntohl(CPU *c, uint32_t a) { (void)c; return __builtin_bswap32(ARG(0)); }
uint32_t x_htons(CPU *c, uint32_t a) { (void)c; return __builtin_bswap16((uint16_t)ARG(0)); }
uint32_t x_ntohs(CPU *c, uint32_t a) { (void)c; return __builtin_bswap16((uint16_t)ARG(0)); }
uint32_t x_inet_addr(CPU *c, uint32_t a) {
    unsigned b[4];
    (void)c;
    if (sscanf(STR(ARG(0)), "%u.%u.%u.%u", &b[0], &b[1], &b[2], &b[3]) != 4) return 0xFFFFFFFFu;
    return b[0] | b[1] << 8 | b[2] << 16 | b[3] << 24;
}
uint32_t x_inet_ntoa(CPU *c, uint32_t a) {
    static uint32_t buf;
    (void)c;
    if (!buf) buf = gmalloc(20);
    uint32_t v = ARG(0);
    snprintf((char *)HOST(buf), 20, "%u.%u.%u.%u", v & 255, (v >> 8) & 255, (v >> 16) & 255, v >> 24);
    return buf;
}
uint32_t x_WSAStartup(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(1);
    if (p) { memset(HOST(p), 0, 400); W16(p, 0x0202); W16(p + 2, 0x0202); }
    return 0;
}
uint32_t x_WSACleanup(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t x_WSAGetLastError(CPU *c, uint32_t a) { (void)c; (void)a; return wsa_error; }
uint32_t x_WSASetLastError(CPU *c, uint32_t a) { (void)c; wsa_error = ARG(0); return 0; }
uint32_t x_gethostname(CPU *c, uint32_t a) { (void)c; snprintf((char *)HOST(ARG(0)), ARG(1), "android"); return 0; }
uint32_t x___WSAFDIsSet(CPU *c, uint32_t a) { (void)c; uint32_t n = R32(ARG(1)); for (uint32_t i = 0; i < n && i < 64; i++) if (R32(ARG(1) + 4 + 4 * i) == ARG(0)) return 1; return 0; }

ERR(socket, 10050, 0xFFFFFFFFu)                               /* WSAENETDOWN */
ERR(WSASocketA, 10050, 0xFFFFFFFFu)
ERR(WSASocketW, 10050, 0xFFFFFFFFu)
ERR(accept, 10038, 0xFFFFFFFFu)                               /* WSAENOTSOCK */
ERR(bind, 10038, 0xFFFFFFFFu)
ERR(closesocket, 10038, 0xFFFFFFFFu)
ERR(connect, 10038, 0xFFFFFFFFu)
ERR(getpeername, 10038, 0xFFFFFFFFu)
ERR(getsockname, 10038, 0xFFFFFFFFu)
ERR(getsockopt, 10038, 0xFFFFFFFFu)
ERR(ioctlsocket, 10038, 0xFFFFFFFFu)
ERR(listen, 10038, 0xFFFFFFFFu)
ERR(recv, 10038, 0xFFFFFFFFu)
ERR(recvfrom, 10038, 0xFFFFFFFFu)
ERR(select, 10038, 0xFFFFFFFFu)
ERR(send, 10038, 0xFFFFFFFFu)
ERR(sendto, 10038, 0xFFFFFFFFu)
ERR(setsockopt, 10038, 0xFFFFFFFFu)
ERR(shutdown, 10038, 0xFFFFFFFFu)
ERR(WSAIoctl, 10038, 0xFFFFFFFFu)
ERR(WSARecv, 10038, 0xFFFFFFFFu)
ERR(WSARecvFrom, 10038, 0xFFFFFFFFu)
ERR(WSASend, 10038, 0xFFFFFFFFu)
ERR(WSAEventSelect, 10038, 0xFFFFFFFFu)
ERR(WSAEnumNetworkEvents, 10038, 0xFFFFFFFFu)
ERR(TransmitFile, 10038, 0)
ERR(gethostbyname, 11001, 0)                                  /* WSAHOST_NOT_FOUND */
ERR(gethostbyaddr, 11001, 0)
ERR(getaddrinfo, 11001, 11001)
ERR(getnameinfo, 11001, 11001)
ERR(freeaddrinfo, 0, 0)
ERR(getservbyname, 11004, 0)
ERR(getservbyport, 11004, 0)
ERR(getprotobyname, 11004, 0)
ERR(getprotobynumber, 11004, 0)
ERR(WSAAsyncGetHostByName, 11001, 0)
ERR(WSACancelAsyncRequest, 10022, 0xFFFFFFFFu)

uint32_t k32_CreateEventA(CPU *c, uint32_t a);
uint32_t k32_CloseHandle(CPU *c, uint32_t a);
uint32_t k32_SetEvent(CPU *c, uint32_t a);
uint32_t k32_ResetEvent(CPU *c, uint32_t a);
uint32_t x_WSACreateEvent(CPU *c, uint32_t a) {
    (void)a;
    uint32_t t = gcalloc(16), h;
    W32(t + 4, 1);                                            /* manual reset */
    h = k32_CreateEventA(c, t);
    gfree(t);
    return h;
}
uint32_t x_WSACloseEvent(CPU *c, uint32_t a) { return k32_CloseHandle(c, a); }
uint32_t x_WSASetEvent(CPU *c, uint32_t a) { return k32_SetEvent(c, a); }
uint32_t x_WSAResetEvent(CPU *c, uint32_t a) { return k32_ResetEvent(c, a); }
