/*
 * gms2_compat.c - Additional Win32 / GameMaker Studio 2 compatibility exports for Dead Estate.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void ret0_(CPU *c) { RET(0); }
static void ret1_(CPU *c) { RET(1); }
static void retv_(CPU *c) { RETV(); }
static void ret_enotimpl_(CPU *c) { RET(0x80004001u); } /* E_NOTIMPL */

/* ---- KERNEL32 ---- */
static void lstrlenA_(CPU *c)
{
    const char *s = AS(0);
    RET(s ? strlen(s) : 0);
}
static void GetVersion_(CPU *c)
{
    /* Windows 10.0 build 19045: major=10, minor=0, build=19045 */
    RET((19045u << 16) | 0x000Au);
}
static void CreateDirectoryA_(CPU *c)
{
    const char *p = AS(0);
    if (!p) { w64_set_last_error(87); RET(0); }
    char host[1024];
    w64_host_path(p, host, sizeof host);
    if (mkdir(host, 0777) == 0) RET(1);
    if (errno == EEXIST) { w64_set_last_error(183); RET(0); }
    w64_set_last_error(3);
    RET(0);
}
static void SetCurrentDirectoryA_(CPU *c)
{
    const char *p = AS(0);
    if (!p) RET(0);
    char host[1024];
    w64_host_path(p, host, sizeof host);
    if (chdir(host) == 0) RET(1);
    w64_set_last_error(3);
    RET(0);
}
static void SetCurrentDirectoryW_(CPU *c)
{
    if (!A(0)) RET(0);
    char *u = w16_to_utf8(AW(0), -1);
    char host[1024];
    w64_host_path(u, host, sizeof host);
    free(u);
    if (chdir(host) == 0) RET(1);
    w64_set_last_error(3);
    RET(0);
}
static void MoveFileA_(CPU *c)
{
    const char *src = AS(0), *dst = AS(1);
    if (!src || !dst) { w64_set_last_error(87); RET(0); }
    char hs[1024], hd[1024];
    w64_host_path(src, hs, sizeof hs);
    w64_host_path(dst, hd, sizeof hd);
    if (rename(hs, hd) == 0) RET(1);
    w64_set_last_error(errno == ENOENT ? 2 : 5);
    RET(0);
}
static void HeapWalk_(CPU *c) { w64_set_last_error(259); RET(0); } /* ERROR_NO_MORE_ITEMS */
static void GetFinalPathNameByHandleW_(CPU *c) { w64_set_last_error(1); RET(0); }
static uint64_t g_tp_wait_id = 0x70500010ull;
static void CreateThreadpoolWait_(CPU *c) { RET(__atomic_fetch_add(&g_tp_wait_id, 16, __ATOMIC_RELAXED)); }

/* ---- ADVAPI32 ---- */
static void CryptAcquireContextA_(CPU *c)
{
    if (A(0)) wr64(A(0), 0xC2490001ull);
    RET(1);
}

/* ---- RPCRT4 ---- */
static void UuidCreate_(CPU *c)
{
    uint8_t *out = (uint8_t *)AP(0);
    if (!out) RET(87);
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) { if (read(fd, out, 16) != 16) memset(out, 0x42, 16); close(fd); }
    else memset(out, 0x42, 16);
    out[6] = (out[6] & 0x0F) | 0x40; /* version 4 */
    out[8] = (out[8] & 0x3F) | 0x80; /* variant 1 */
    RET(0); /* RPC_S_OK */
}
static void UuidToStringW_(CPU *c)
{
    const uint8_t *u = (const uint8_t *)AP(0);
    uint64_t outp = A(1);
    if (!u || !outp) RET(87);
    char s[64];
    uint32_t d1; uint16_t d2, d3;
    memcpy(&d1, u, 4); memcpy(&d2, u + 4, 2); memcpy(&d3, u + 6, 2);
    snprintf(s, sizeof s, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             d1, d2, d3, u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    uint16_t *w = utf8_to_w16_dup(s);
    wr64(outp, (uintptr_t)w);
    RET(0);
}
static void RpcStringFreeW_(CPU *c)
{
    uint64_t p = A(0);
    if (p && rd64(p)) { free((void *)(uintptr_t)rd64(p)); wr64(p, 0); }
    RET(0);
}

/* ---- WINMM ---- */
static void timeGetDevCaps_(CPU *c)
{
    if (A(0) && AU(1) >= 8) { wr32(A(0), 1); wr32(A(0) + 4, 1000000); }
    RET(0); /* MMSYSERR_NOERROR */
}
static void joyGetPos_(CPU *c) { RET(167); }   /* JOYERR_UNPLUGGED (use XInput instead) */
static void joyGetPosEx_(CPU *c) { RET(167); } /* JOYERR_UNPLUGGED */
static void mciSendStringA_(CPU *c) { RET(0); }

/* ---- WS2_32 ---- */
static void inet_pton_(CPU *c)
{
    int af = AI(0);
    const char *src = AS(1);
    void *dst = AP(2);
    if (!src || !dst) RET(-1);
    int paf = (af == 2) ? AF_INET : (af == 23) ? AF_INET6 : af;
    RET(inet_pton(paf, src, dst));
}
static void inet_ntop_(CPU *c)
{
    int af = AI(0);
    const void *src = AP(1);
    char *dst = (char *)AP(2);
    size_t sz = (size_t)A(3);
    if (!src || !dst || !sz) RET(0);
    int paf = (af == 2) ? AF_INET : (af == 23) ? AF_INET6 : af;
    const char *r = inet_ntop(paf, src, dst, (socklen_t)sz);
    RET((uintptr_t)r);
}
static void getnameinfo_(CPU *c)
{
    const struct sockaddr *sa = (const struct sockaddr *)AP(0);
    socklen_t salen = (socklen_t)AI(1);
    char *host = (char *)AP(2);
    socklen_t hostlen = (socklen_t)AU(3);
    char *serv = (char *)AP(4);
    socklen_t servlen = (socklen_t)AU(5);
    int flags = AI(6);
    if (!sa) RET(-1);
    RET(getnameinfo(sa, salen, host, hostlen, serv, servlen, flags));
}
static void WSAAddressToStringA_(CPU *c)
{
    const uint8_t *sa = (const uint8_t *)AP(0);
    char *out = (char *)AP(3);
    uint64_t plen = A(4);
    if (!sa || !out || !plen) RET(-1);
    uint16_t fam; memcpy(&fam, sa, 2);
    char buf[128] = "0.0.0.0";
    if (fam == 2) inet_ntop(AF_INET, sa + 4, buf, sizeof buf);
    else if (fam == 23) inet_ntop(AF_INET6, sa + 8, buf, sizeof buf);
    uint32_t cap = rd32(plen);
    uint32_t need = (uint32_t)strlen(buf) + 1;
    wr32(plen, need);
    if (cap < need) RET(-1);
    memcpy(out, buf, need);
    RET(0);
}

/* ---- GDI32 (simple RECT regions + stock objects) ---- */
typedef struct { int32_t l, t, r, b; } rgn_t;
static void CreateRectRgnIndirect_(CPU *c)
{
    rgn_t *g = calloc(1, sizeof *g);
    if (A(0)) { g->l = (int32_t)rd32(A(0)); g->t = (int32_t)rd32(A(0) + 4); g->r = (int32_t)rd32(A(0) + 8); g->b = (int32_t)rd32(A(0) + 12); }
    RET((uintptr_t)g);
}
static void GetRgnBox_(CPU *c)
{
    rgn_t *g = (rgn_t *)AP(0);
    uint64_t rc = A(1);
    if (!g || !rc) RET(0);
    wr32(rc, (uint32_t)g->l); wr32(rc + 4, (uint32_t)g->t);
    wr32(rc + 8, (uint32_t)g->r); wr32(rc + 12, (uint32_t)g->b);
    RET((g->l < g->r && g->t < g->b) ? 2 : 1); /* SIMPLEREGION / NULLREGION */
}
static void CombineRgn_(CPU *c)
{
    rgn_t *dst = (rgn_t *)AP(0), *a = (rgn_t *)AP(1), *b = (rgn_t *)AP(2);
    int mode = AI(3);
    if (!dst || !a) RET(0);
    if (mode == 5 || !b) *dst = *a; /* RGN_COPY */
    else if (mode == 1) { /* RGN_AND */
        dst->l = a->l > b->l ? a->l : b->l; dst->t = a->t > b->t ? a->t : b->t;
        dst->r = a->r < b->r ? a->r : b->r; dst->b = a->b < b->b ? a->b : b->b;
    } else { /* RGN_OR etc */
        dst->l = a->l < b->l ? a->l : b->l; dst->t = a->t < b->t ? a->t : b->t;
        dst->r = a->r > b->r ? a->r : b->r; dst->b = a->b > b->b ? a->b : b->b;
    }
    RET((dst->l < dst->r && dst->t < dst->b) ? 2 : 1);
}
static void DeleteObject_(CPU *c) { RET(1); }
static void SelectObject_(CPU *c) { RET(A(1)); }
static void GetStockObject_(CPU *c) { RET(0x6D000001ull + (AU(0) & 0xFF)); }

/* ---- GDI+ ---- */
static void GdiplusStartup_(CPU *c)
{
    if (A(0)) wr64(A(0), 0x6D100001ull);
    RET(0); /* Ok */
}
static void GdiplusShutdown_(CPU *c) { RETV(); }

/* ---- DWMAPI ---- */
static void DwmGetCompositionTimingInfo_(CPU *c)
{
    uint64_t p = A(1);
    if (!p) RET(0x80070057u);
    uint32_t cb = rd32(p);
    if (cb >= 292) {
        memset((void *)(uintptr_t)(p + 4), 0, cb - 4);
        /* rateRefresh (offset 4): 60/1, qpcRefreshPeriod (offset 12): 166667 */
        wr32(p + 4, 60); wr32(p + 8, 1);
        wr64(p + 12, 166667ull);
        wr32(p + 20, 60); wr32(p + 24, 1);
    }
    RET(0); /* S_OK */
}

/* ---- Media Foundation (cleanly unavailable on Android; GMS2 skips MP4 cutscenes gracefully) ---- */
static void MFStartup_(CPU *c)
{
    w64_log("[mf] MFStartup(ver=%#x, flags=%#x) -> E_NOTIMPL", AU(0), AU(1));
    RET(0x80004001u);
}
static void MFShutdown_(CPU *c) { RET(0); }

/* ---- DirectInput8 stub (returns empty device list so GMS2 uses XInput cleanly on WM_DEVICECHANGE) ---- */
static uint64_t g_di8_vtbl[16];
static uint64_t g_di8_obj;
static void di8_addref_(CPU *c) { RET(2); }
static void di8_release_(CPU *c) { RET(1); }
static void di8_ok_(CPU *c) { RET(0); }
static void di8_qi_(CPU *c) { if (A(2)) wr64(A(2), A(0)); RET(0); }
static void DirectInput8Create_(CPU *c)
{
    if (!g_di8_obj) {
        g_di8_vtbl[0] = w64_hostfn("IDirectInput8::QueryInterface", di8_qi_);
        g_di8_vtbl[1] = w64_hostfn("IDirectInput8::AddRef", di8_addref_);
        g_di8_vtbl[2] = w64_hostfn("IDirectInput8::Release", di8_release_);
        g_di8_vtbl[3] = w64_hostfn("IDirectInput8::CreateDevice", ret_enotimpl_);
        g_di8_vtbl[4] = w64_hostfn("IDirectInput8::EnumDevices", di8_ok_);
        for (int i = 5; i < 16; i++) g_di8_vtbl[i] = w64_hostfn("IDirectInput8::Stub", di8_ok_);
        g_di8_obj = (uint64_t)(uintptr_t)g_di8_vtbl;
    }
    if (A(3)) wr64(A(3), (uint64_t)(uintptr_t)&g_di8_obj);
    w64_log("[dinput8] DirectInput8Create -> stub IDirectInput8 (XInput active)");
    RET(0); /* DI_OK */
}

/* ---- PROPSYS ---- */
static void PropVariantToUInt32_(CPU *c)
{
    uint64_t pv = A(0), out = A(1);
    if (!pv || !out) RET(0x80070057u);
    wr32(out, rd32(pv + 8));
    RET(0);
}
static void PropVariantToInt64_(CPU *c)
{
    uint64_t pv = A(0), out = A(1);
    if (!pv || !out) RET(0x80070057u);
    wr64(out, rd64(pv + 8));
    RET(0);
}

static const w64_export_t gms2_exports[] = {
    /* KERNEL32 */
    { "KERNEL32.dll", "lstrlenA", lstrlenA_ },
    { "KERNEL32.dll", "GetVersion", GetVersion_ },
    { "KERNEL32.dll", "CreateDirectoryA", CreateDirectoryA_ },
    { "KERNEL32.dll", "SetCurrentDirectoryA", SetCurrentDirectoryA_ },
    { "KERNEL32.dll", "SetCurrentDirectoryW", SetCurrentDirectoryW_ },
    { "KERNEL32.dll", "MoveFileA", MoveFileA_ },
    { "KERNEL32.dll", "GetConsoleWindow", ret0_ },
    { "KERNEL32.dll", "HeapWalk", HeapWalk_ },
    { "KERNEL32.dll", "GetFinalPathNameByHandleW", GetFinalPathNameByHandleW_ },
    { "KERNEL32.dll", "CreateThreadpoolWait", CreateThreadpoolWait_ },
    { "KERNEL32.dll", "SetThreadpoolWait", retv_ },
    { "KERNEL32.dll", "CloseThreadpoolWait", retv_ },
    /* ADVAPI32 */
    { "ADVAPI32.dll", "CryptAcquireContextA", CryptAcquireContextA_ },
    /* RPCRT4 */
    { "RPCRT4.dll", "UuidCreate", UuidCreate_ },
    { "RPCRT4.dll", "UuidToStringW", UuidToStringW_ },
    { "RPCRT4.dll", "RpcStringFreeW", RpcStringFreeW_ },
    /* WINMM */
    { "WINMM.dll", "timeGetDevCaps", timeGetDevCaps_ },
    { "WINMM.dll", "joyGetPos", joyGetPos_ },
    { "WINMM.dll", "joyGetPosEx", joyGetPosEx_ },
    { "WINMM.dll", "mciSendStringA", mciSendStringA_ },
    /* WS2_32 */
    { "WS2_32.dll", "inet_pton", inet_pton_ },
    { "WS2_32.dll", "inet_ntop", inet_ntop_ },
    { "WS2_32.dll", "getnameinfo", getnameinfo_ },
    { "WS2_32.dll", "WSAAddressToStringA", WSAAddressToStringA_ },
    /* GDI32 */
    { "GDI32.dll", "CreateRectRgnIndirect", CreateRectRgnIndirect_ },
    { "GDI32.dll", "GetRgnBox", GetRgnBox_ },
    { "GDI32.dll", "CombineRgn", CombineRgn_ },
    { "GDI32.dll", "DeleteObject", DeleteObject_ },
    { "GDI32.dll", "SelectObject", SelectObject_ },
    { "GDI32.dll", "GetStockObject", GetStockObject_ },
    /* gdiplus */
    { "gdiplus.dll", "GdiplusStartup", GdiplusStartup_ },
    { "gdiplus.dll", "GdiplusShutdown", GdiplusShutdown_ },
    /* dwmapi */
    { "dwmapi.dll", "DwmGetCompositionTimingInfo", DwmGetCompositionTimingInfo_ },
    { "dwmapi.dll", "DwmEnableMMCSS", ret0_ },
    { "dwmapi.dll", "DwmFlush", ret0_ },
    { "dwmapi.dll", "DwmIsCompositionEnabled", ret0_ },
    /* COMCTL32 / COMDLG32 / IMM32 / dbghelp / VERSION */
    { "COMCTL32.dll", "InitCommonControlsEx", ret1_ },
    { "COMDLG32.dll", "GetOpenFileNameW", ret0_ },
    { "COMDLG32.dll", "GetSaveFileNameW", ret0_ },
    { "IMM32.dll", "ImmSetCompositionWindow", ret1_ },
    { "IMM32.dll", "ImmSetCandidateWindow", ret1_ },
    { "dbghelp.dll", "MiniDumpWriteDump", ret0_ },
    { "VERSION.dll", "GetFileVersionInfoSizeW", ret0_ },
    { "VERSION.dll", "GetFileVersionInfoW", ret0_ },
    { "VERSION.dll", "VerQueryValueW", ret0_ },
    /* IPHLPAPI */
    { "IPHLPAPI.DLL", "NotifyIpInterfaceChange", ret0_ },
    { "IPHLPAPI.DLL", "CancelMibChangeNotify2", ret0_ },
    /* WININET (offline) */
    { "WININET.dll", "InternetOpenA", ret0_ },
    { "WININET.dll", "InternetConnectA", ret0_ },
    { "WININET.dll", "InternetCloseHandle", ret1_ },
    { "WININET.dll", "InternetSetOptionA", ret1_ },
    { "WININET.dll", "InternetCrackUrlA", ret0_ },
    { "WININET.dll", "InternetCanonicalizeUrlA", ret0_ },
    { "WININET.dll", "InternetReadFile", ret0_ },
    { "WININET.dll", "InternetWriteFile", ret0_ },
    { "WININET.dll", "InternetGetConnectedState", ret0_ },
    { "WININET.dll", "HttpOpenRequestA", ret0_ },
    { "WININET.dll", "HttpSendRequestA", ret0_ },
    { "WININET.dll", "HttpEndRequestW", ret0_ },
    { "WININET.dll", "HttpQueryInfoA", ret0_ },
    /* Media Foundation (core MFPlat COM shims live in re2_compat.c) */
    { "MFPlat.DLL", "MFCreateSourceResolver", ret_enotimpl_ },
    { "MFPlat.DLL", "MFCreateWaveFormatExFromMFMediaType", ret_enotimpl_ },
    { "MFPlat.DLL", "MFGetStrideForBitmapInfoHeader", ret_enotimpl_ },
    { "MFReadWrite.dll", "MFCreateSourceReaderFromMediaSource", ret_enotimpl_ },
    /* PROPSYS */
    { "PROPSYS.dll", "PropVariantToUInt32", PropVariantToUInt32_ },
    { "PROPSYS.dll", "PropVariantToInt64", PropVariantToInt64_ },
    /* DirectInput8 */
    { "dinput8.dll", "DirectInput8Create", DirectInput8Create_ },
    { 0 }
};

__attribute__((constructor(102))) static void gms2_compat_init(void) { w64_register(gms2_exports); }
