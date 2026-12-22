/* kernel32: the small functions Fire Pro Wrestling World (Unity 5.6, 32-bit) imports and USF4 did not.
 *
 * What it does: batch 1 of the FPWW runtime: strings (lstr*), global memory, command line, versions, temp paths,
 * simple stubs that Unity's player and the CRT call at start-up. Answers as a Windows 7 SP1 machine, like the rest.
 * What it does not do: file functions (batch 2), mapped files, SList and waitable timers (batch 3).
 */
#include <sched.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "hle.h"

extern uint32_t k32_GetCommandLineW_addr(void);
uint32_t k32_GetCommandLineW(CPU *c, uint32_t a) { (void)c; (void)a; return k32_GetCommandLineW_addr(); }

/* ---- strings ---- */
uint32_t k32_lstrlenA(CPU *c, uint32_t a) { (void)c; return ARG(0) ? (uint32_t)strlen(STR(ARG(0))) : 0; }
uint32_t k32_lstrcpyA(CPU *c, uint32_t a) {
    (void)c;
    strcpy((char *)HOST(ARG(0)), STR(ARG(1)));
    return ARG(0);
}
uint32_t k32_lstrcpynA(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = ARG(2);
    if (n) { strncpy((char *)HOST(ARG(0)), STR(ARG(1)), n - 1); HOST(ARG(0))[n - 1] = 0; }
    return ARG(0);
}
uint32_t k32_lstrcpynW(CPU *c, uint32_t a) {
    (void)c;
    uint32_t d = ARG(0), s = ARG(1), n = ARG(2), i = 0;
    if (!n) return d;
    for (; i + 1 < n && R16(s + 2 * i); i++) W16(d + 2 * i, R16(s + 2 * i));
    W16(d + 2 * i, 0);
    return d;
}

/* ---- global / local memory (fixed memory only: GMEM_FIXED handles are pointers; movable ones are the same) ---- */
uint32_t k32_GlobalAlloc(CPU *c, uint32_t a) { (void)c; return (ARG(0) & 0x40u) ? gcalloc(ARG(1)) : gmalloc(ARG(1)); }
uint32_t k32_GlobalLock(CPU *c, uint32_t a) { (void)c; return ARG(0); }
uint32_t k32_GlobalUnlock(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t k32_LocalFree(CPU *c, uint32_t a) { (void)c; if (ARG(0)) gfree(ARG(0)); return 0; }
uint32_t k32_GlobalMemoryStatus(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    W32(p, 32);
    W32(p + 4, 30);
    W32(p + 8, 0x7FFF0000u);                                   /* the largest the 32-bit process can see */
    W32(p + 12, 0x60000000u);
    W32(p + 16, 0x7FFF0000u);
    W32(p + 20, 0x60000000u);
    W32(p + 24, 0x7FFE0000u);
    W32(p + 28, 0x50000000u);
    return 0;
}
uint32_t k32_VirtualProtect(CPU *c, uint32_t a) { (void)c; if (ARG(3)) W32(ARG(3), 4); return 1; }  /* old = PAGE_READWRITE */
uint32_t k32_FlushInstructionCache(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

/* ---- version ---- */
uint32_t k32_GetVersion(CPU *c, uint32_t a) { (void)c; (void)a; return 0x1DB10106u; }   /* 6.1, build 7601 */
uint32_t k32_GetVersionExA(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    W32(p + 4, 6); W32(p + 8, 1); W32(p + 12, 7601); W32(p + 16, 2);
    strcpy((char *)HOST(p + 20), "Service Pack 1");
    return 1;
}
uint32_t k32_VerifyVersionInfoW(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_VerifyVersionInfoA(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_GetUserDefaultUILanguage(CPU *c, uint32_t a) { (void)c; (void)a; return 0x0409; }

/* ---- paths, machine ---- */
uint32_t k32_GetWindowsDirectoryW(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(1) > 10) utf8_to_w("C:\\Windows", ARG(0), ARG(1));
    return 10;
}
uint32_t k32_GetTempPathW(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) > 8) utf8_to_w("C:\\Temp\\", ARG(1), ARG(0));
    return 8;
}
uint32_t k32_GetComputerNameW(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = R32(ARG(1));
    if (n < 7) { W32(ARG(1), 7); set_last_error(c, 111); return 0; }
    utf8_to_w("ANDROID", ARG(0), n);
    W32(ARG(1), 7);
    return 1;
}
uint32_t k32_GetCurrentDirectoryA(CPU *c, uint32_t a) {
    (void)c;
    static const char d[] = "C:\\Game";
    if (ARG(0) > sizeof d) memcpy(HOST(ARG(1)), d, sizeof d);
    return (uint32_t)sizeof d - 1;
}
uint32_t k32_SetDllDirectoryW(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_GetEnvironmentVariableA(CPU *c, uint32_t a) {
    (void)c; (void)a;
    set_last_error(c, 203);                                    /* ERROR_ENVVAR_NOT_FOUND */
    return 0;
}
uint32_t k32_ExpandEnvironmentStringsW(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = (uint32_t)wlen(ARG(0)) + 1;
    if (ARG(2) >= n) memcpy(HOST(ARG(1)), HOST(ARG(0)), 2 * n);
    return n;
}
uint32_t k32_ExpandEnvironmentStringsA(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = (uint32_t)strlen(STR(ARG(0))) + 1;
    if (ARG(2) >= n) memcpy(HOST(ARG(1)), HOST(ARG(0)), n);
    return n;
}

/* ---- time ---- */
uint32_t k32_GetLocalTime(CPU *c, uint32_t a) {
    (void)c;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm;
    time_t t = tv.tv_sec;
    localtime_r(&t, &tm);
    uint32_t p = ARG(0);
    W16(p, tm.tm_year + 1900); W16(p + 2, tm.tm_mon + 1); W16(p + 4, tm.tm_wday); W16(p + 6, tm.tm_mday);
    W16(p + 8, tm.tm_hour); W16(p + 10, tm.tm_min); W16(p + 12, tm.tm_sec); W16(p + 14, tv.tv_usec / 1000);
    return 0;
}

/* ---- threads, debugging, console: nothing to do on Android ---- */
uint32_t k32_SwitchToThread(CPU *c, uint32_t a) { (void)c; (void)a; sched_yield(); return 1; }
uint32_t k32_DebugBreak(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t k32_SetConsoleCtrlHandler(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_SetConsoleMode(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_FlushConsoleInputBuffer(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_GetProcessAffinityMask(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(1)) W32(ARG(1), 0xFF);
    if (ARG(2)) W32(ARG(2), 0xFF);
    return 1;
}
uint32_t k32_GetSystemPowerStatus(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    memset(HOST(p), 0, 12);
    W8(p + 1, 1); W8(p + 2, 0xFF);                              /* AC online, no battery flag */
    return 1;
}
