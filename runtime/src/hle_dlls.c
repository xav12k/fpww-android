/* Small DLLs: ole32, oleaut32, shell32, shlwapi, gdi32, opengl32, imm32, hid, version, dnsapi, iphlpapi, winhttp.
 *
 * What it does: memory and string helpers for real; COM objects, OpenGL, input methods and HID devices are "not
 * available", so Unity uses Direct3D 9, waveOut and XInput, which the runtime provides.
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>

#include "hle.h"

#define CONST_(name, v) uint32_t x_##name(CPU *c, uint32_t a) { (void)c; (void)a; return v; }
#define FAIL(name, err) uint32_t x_##name(CPU *c, uint32_t a) { (void)a; set_last_error(c, err); return 0; }

/* ---- ole32 ---- */
static void guid_text(uint32_t p, char *o, size_t n) {
    snprintf(o, n, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", R32(p), R16(p + 4), R16(p + 6), R8(p + 8), R8(p + 9), R8(p + 10),
             R8(p + 11), R8(p + 12), R8(p + 13), R8(p + 14), R8(p + 15));
}
uint32_t x_CoCreateInstance(CPU *c, uint32_t a) {
    char g[64];
    (void)c;
    guid_text(ARG(0), g, sizeof g);
    if (R32(ARG(0)) == 0xBCDE0395u) {                         /* MMDeviceEnumerator (hle_wasapi.c) */
        uint32_t usf_mm_enumerator(void);
        W32(ARG(4), usf_mm_enumerator());
        return 0;
    }
    usf_log("CoCreateInstance(%s): class not registered\n", g);
    if (ARG(4)) W32(ARG(4), 0);
    return 0x80040154u;                                       /* REGDB_E_CLASSNOTREG */
}
CONST_(CoSetProxyBlanket, 0x80004002u)
CONST_(CoFreeUnusedLibraries, 0)
CONST_(OleInitialize, 0)
CONST_(OleUninitialize, 0)
uint32_t x_CoTaskMemRealloc(CPU *c, uint32_t a) { (void)c; return grealloc(ARG(0), ARG(1)); }
uint32_t x_CoCreateGuid(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    if (getrandom(HOST(p), 16, 0) != 16) return 0x80004005u;
    W8(p + 7, (R8(p + 7) & 0x0F) | 0x40); W8(p + 8, (R8(p + 8) & 0x3F) | 0x80);
    return 0;
}
uint32_t x_StringFromGUID2(CPU *c, uint32_t a) { char g[64]; (void)c; guid_text(ARG(0), g, sizeof g); if (ARG(2) < 39) return 0; utf8_to_w(g, ARG(1), ARG(2)); return 39; }
uint32_t x_PropVariantClear(CPU *c, uint32_t a) { (void)c; memset(HOST(ARG(0)), 0, 16); return 0; }
uint32_t x_CoCreateFreeThreadedMarshaler(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 0); return 0x80004001u; }

/* ---- oleaut32: a BSTR has its length in bytes before the text ---- */
static uint32_t bstr(uint32_t src, uint32_t nchars) {
    uint32_t p = gmalloc(4 + 2 * nchars + 2);
    W32(p, 2 * nchars);
    if (src) memcpy(HOST(p + 4), HOST(src), 2 * nchars); else memset(HOST(p + 4), 0, 2 * nchars);
    W16(p + 4 + 2 * nchars, 0);
    return p + 4;
}
uint32_t x_SysAllocString(CPU *c, uint32_t a) { (void)c; return ARG(0) ? bstr(ARG(0), (uint32_t)wlen(ARG(0))) : 0; }
uint32_t x_SysAllocStringLen(CPU *c, uint32_t a) { (void)c; return bstr(ARG(0), ARG(1)); }
uint32_t x_SysFreeString(CPU *c, uint32_t a) { (void)c; if (ARG(0)) gfree(ARG(0) - 4); return 0; }
uint32_t x_SysStringLen(CPU *c, uint32_t a) { (void)c; return ARG(0) ? R32(ARG(0) - 4) / 2 : 0; }
uint32_t x_VariantInit(CPU *c, uint32_t a) { (void)c; W16(ARG(0), 0); return 0; }
uint32_t x_VariantClear(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(0); if (R16(p) == 8 && R32(p + 8)) gfree(R32(p + 8) - 4); memset(HOST(p), 0, 16); return 0; }
CONST_(VariantChangeType, 0x80020005u)
CONST_(SafeArrayCreate, 0)
CONST_(SafeArrayDestroy, 0x80070057u)
CONST_(SafeArrayGetDim, 0)
CONST_(SafeArrayGetUBound, 0x80070057u)
CONST_(SafeArrayGetLBound, 0x80070057u)
CONST_(SafeArrayPutElement, 0x80070057u)
CONST_(SafeArrayPtrOfIndex, 0x80070057u)

/* ---- shell32, shlwapi ---- */
uint32_t x_DllGetVersion(CPU *c, uint32_t a) {                /* shell32 of Windows 7 */
    (void)c;
    uint32_t p = ARG(0), n = R32(p);
    W32(p + 4, 6); W32(p + 8, 1); W32(p + 12, 7601); W32(p + 16, 2);
    if (n >= 32) { W32(p + 20, 0); W64(p + 24, 0x0006000100001DB1ull); }
    return 0;
}
uint32_t x_CommandLineToArgvW(CPU *c, uint32_t a) {
    (void)c;
    uint32_t s = ARG(0), n = (uint32_t)wlen(s), max = n / 2 + 2, p = gcalloc(4 * (max + 1) + 2 * (n + max + 2)), o = p + 4 * (max + 1), argc = 0;
    for (uint32_t i = 0; i < n;) {
        while (i < n && (R16(s + 2 * i) == ' ' || R16(s + 2 * i) == 9)) i++;
        if (i >= n) break;
        W32(p + 4 * argc++, o);
        int q = 0;
        for (; i < n && (q || (R16(s + 2 * i) != ' ' && R16(s + 2 * i) != 9)); i++) {
            uint32_t ch = R16(s + 2 * i);
            if (ch == '\\' && i + 1 < n && R16(s + 2 * i + 2) == '"') { W16(o, '"'); o += 2; i++; }
            else if (ch == '"') q = !q;
            else { W16(o, ch); o += 2; }
        }
        W16(o, 0); o += 2;
    }
    W32(ARG(1), argc);
    return p;
}
CONST_(ShellExecuteExW, 0)
uint32_t x_ShellExecuteW(CPU *c, uint32_t a) { char t[512] = ""; (void)c; if (ARG(2)) w2utf8(ARG(2), t, sizeof t); fprintf(stderr, "usf: the game wanted to open: %s\n", t); return 42; }
CONST_(SHFileOperationW, 2)
CONST_(SHGetKnownFolderPath, 0x80070002u)
uint32_t x_PathCanonicalizeW(CPU *c, uint32_t a) {
    char in[600], out[600] = "", *save = NULL;
    (void)c;
    w2utf8(ARG(1), in, sizeof in);
    int lead = in[0] == '\\';
    for (char *p = strtok_r(in, "\\", &save); p; p = strtok_r(NULL, "\\", &save)) {
        if (!strcmp(p, ".")) continue;
        if (!strcmp(p, "..")) { char *b = strrchr(out, '\\'); if (b) *b = 0; else out[0] = 0; continue; }
        size_t o = strlen(out);
        snprintf(out + o, sizeof out - o, "%s%s", o || lead ? "\\" : "", p);
    }
    utf8_to_w(out[0] ? out : "\\", ARG(0), 260);
    return 1;
}

/* ---- gdi32, opengl32 ---- */
CONST_(ChoosePixelFormat, 0)
CONST_(SetPixelFormat, 0)
CONST_(SwapBuffers, 0)
uint32_t x_GetStockObject(CPU *c, uint32_t a) { (void)c; return 0x00030000u | ARG(0); }
uint32_t x_GetDeviceCaps(CPU *c, uint32_t a) {
    (void)c;
    void usf_screen(uint32_t *w, uint32_t *h, uint32_t *hz);
    uint32_t w, h, hz;
    usf_screen(&w, &h, &hz);
    switch (ARG(1)) {
    case 8: case 118: return w;                               /* HORZRES, DESKTOPHORZRES */
    case 10: case 117: return h;
    case 12: return 32;                                       /* BITSPIXEL */
    case 14: return 1;
    case 88: case 90: return 96;                              /* LOGPIXELSX, Y */
    case 116: return hz;                                      /* VREFRESH */
    default: return 0;
    }
}
uint32_t x_GetObjectA(CPU *c, uint32_t a) { (void)c; if (ARG(2)) memset(HOST(ARG(2)), 0, ARG(1)); return 0; }
uint32_t x_CreateBitmap(CPU *c, uint32_t a) { (void)c; (void)a; return 0x00040001u; }
uint32_t x_CreateDIBSection(CPU *c, uint32_t a) {
    (void)c;
    uint32_t bi = ARG(1), w = R32(bi + 4), h = R32(bi + 8), bpp = R16(bi + 14);
    if ((int32_t)h < 0) h = 0u - h;
    if (ARG(3)) W32(ARG(3), gcalloc(((w * bpp + 31) / 32) * 4 * h + 16));
    return 0x00040002u;
}
CONST_(DeleteObject, 1)
CONST_(wglCreateContext, 0)
CONST_(wglDeleteContext, 0)
CONST_(wglGetCurrentContext, 0)
CONST_(wglGetCurrentDC, 0)
CONST_(wglGetProcAddress, 0)
CONST_(wglMakeCurrent, 0)

/* ---- imm32: no input method ---- */
CONST_(ImmGetContext, 0)
CONST_(ImmReleaseContext, 1)
CONST_(ImmAssociateContext, 0)
CONST_(ImmAssociateContextEx, 1)
CONST_(ImmGetCompositionStringW, 0)
CONST_(ImmGetConversionStatus, 0)
CONST_(ImmSetCompositionStringW, 0)
CONST_(ImmSetOpenStatus, 0)

/* ---- hid: no devices (gamepads come through XInput) ---- */
uint32_t x_HidD_GetHidGuid(CPU *c, uint32_t a) {
    static const uint8_t g[16] = {0xB2, 0x55, 0x1E, 0x4D, 0x6F, 0xF1, 0xCF, 0x11, 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30};
    (void)c;
    memcpy(HOST(ARG(0)), g, 16);
    return 0;
}
CONST_(HidD_GetPreparsedData, 0)
CONST_(HidD_FreePreparsedData, 1)
CONST_(HidD_GetProductString, 0)
CONST_(HidD_GetManufacturerString, 0)
CONST_(HidD_GetSerialNumberString, 0)
CONST_(HidD_GetIndexedString, 0)
CONST_(HidP_GetCaps, 0xC0110001u)
CONST_(HidP_GetButtonCaps, 0xC0110001u)
CONST_(HidP_GetValueCaps, 0xC0110001u)
CONST_(HidP_GetData, 0xC0110001u)
CONST_(HidP_MaxDataListLength, 0)

/* ---- version: no version information ---- */
FAIL(GetFileVersionInfoSizeA, 1813)
FAIL(GetFileVersionInfoSizeW, 1813)
FAIL(GetFileVersionInfoA, 1813)
FAIL(GetFileVersionInfoW, 1813)
FAIL(VerQueryValueA, 1813)
FAIL(VerQueryValueW, 1813)

/* ---- name resolution helpers ---- */
CONST_(DnsQuery_A, 9002)
CONST_(DnsFree, 0)
CONST_(GetAdaptersInfo, 232)                                  /* ERROR_NO_DATA */
CONST_(GetAdaptersAddresses, 232)
CONST_(GetNetworkParams, 232)
uint32_t x_GetIpAddrTable(CPU *c, uint32_t a) {
    (void)c;
    uint32_t need = 4 + 24, cap = R32(ARG(1)), p = ARG(0);
    W32(ARG(1), need);
    if (!p || cap < need) return 122;
    memset(HOST(p), 0, need);
    W32(p, 1); W32(p + 4, 0x0100007Fu); W32(p + 8, 1); W32(p + 12, 0x000000FFu); W32(p + 20, 65535);   /* 127.0.0.1 */
    return 0;
}
uint32_t x_WinHttpGetIEProxyConfigForCurrentUser(CPU *c, uint32_t a) { (void)c; memset(HOST(ARG(0)), 0, 16); return 1; }

/* ---- setupapi, bthprops: Rewired (the game's input library) looks for joysticks; there are none this way ---- */
FAIL(SetupDiEnumDeviceInterfaces, 259)                        /* ERROR_NO_MORE_ITEMS */
FAIL(SetupDiEnumDeviceInfo, 259)
CONST_(SetupDiGetClassDevsA, 0xFFFFFFFFu)
CONST_(SetupDiGetClassDevsW, 0xFFFFFFFFu)
CONST_(SetupDiDestroyDeviceInfoList, 1)
FAIL(SetupDiGetDeviceInterfaceDetailA, 259)
FAIL(SetupDiGetDeviceInterfaceDetailW, 259)
FAIL(SetupDiGetDeviceRegistryPropertyA, 259)
FAIL(SetupDiGetDeviceRegistryPropertyW, 259)
FAIL(BluetoothFindFirstRadio, 259)
FAIL(BluetoothFindNextRadio, 259)
CONST_(BluetoothFindRadioClose, 1)
FAIL(BluetoothFindFirstDevice, 259)
FAIL(BluetoothFindNextDevice, 259)
CONST_(BluetoothFindDeviceClose, 1)
