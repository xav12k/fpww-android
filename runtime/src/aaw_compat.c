/*
 * aaw_compat.c - Fallback stubs for Win32 functions imported by Action Arcade Wrestling (UE4) that the shared runtime
 * does not implement. Registered as fallbacks, so a real implementation elsewhere always wins.
 * Fibers, Media Foundation and debug-symbol APIs are only stubbed; implement them if a boot log shows they are hit.
 */
#include "w64.h"
#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>

const char *w64_current_hostfn(void);

static void log_once(void)
{
    static const char *seen[512];
    static int n;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    const char *nm = w64_current_hostfn();
    int dup = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < n; i++) if (seen[i] == nm) { dup = 1; break; }
    if (!dup && n < 512) seen[n++] = nm;
    pthread_mutex_unlock(&mu);
    if (!dup) w64_log("[aaw] %s -> stub", nm);
}
static void aaw_zero(CPU *c) { log_once(); RET(0); }
static void aaw_efail(CPU *c) { log_once(); RET(0x80004005u); }  /* E_FAIL */

/* vcruntime140 internal: __vcrt_InitializeCriticalSectionEx(CRITICAL_SECTION*, spin, flags) -> TRUE */
static void aaw_vcrt_initcs(CPU *c) { if (A(0)) memset(AP(0), 0, 40); RET(1); }


uint64_t w64_spawn_thread(uint64_t start, uint64_t param, uint32_t flags, uint32_t *tid_out);

/* ---- threads ---- */
static void aaw_beginthreadex(CPU *c)
{
    uint32_t tid = 0;
    uint64_t h = w64_spawn_thread(A(2), A(3), AU(4), &tid);
    if (h && A(5)) wr32(A(5), tid);
    RET(h);
}
static void aaw_endthreadex(CPU *c)
{
    w64_fn f = w64_find("KERNEL32.dll", "ExitThread");
    if (f) f(c);
    RETV();
}
/* int _Thrd_start(_Thrd_t *thr, int (*fn)(void*), void *arg); _Thrd_t = { HANDLE, unsigned id } */
static void aaw_thrd_start(CPU *c)
{
    uint32_t tid = 0;
    uint64_t h = w64_spawn_thread(A(1), A(2), 0, &tid);
    if (!h) RET(4 /* _Thrd_error */);
    if (A(0)) { wr64(A(0), h); wr32(A(0) + 8, tid); }
    RET(0);
}
/* ---- std::mutex / condition_variable (heap variants); lock/unlock/wait are in ue5_compat.c and allocate lazily ---- */
static void aaw_mtx_init(CPU *c) { if (A(0)) wr64(A(0), (uint64_t)(uintptr_t)calloc(1, 128)); RET(0); }
static void aaw_mtx_destroy(CPU *c)
{
    w64_fn f = w64_find("MSVCP140.dll", "_Mtx_destroy_in_situ");
    if (f && A(0)) { uint64_t m = A(0); CPU tmp = *c; tmp.rsp = c->rsp; f(&tmp); free((void *)(uintptr_t)m); }
    RETV();
}
static void aaw_cnd_init(CPU *c) { if (A(0)) wr64(A(0), (uint64_t)(uintptr_t)calloc(1, 128)); RET(0); }
static void aaw_cnd_destroy(CPU *c)
{
    w64_fn f = w64_find("MSVCP140.dll", "_Cnd_destroy_in_situ");
    if (f && A(0)) { uint64_t m = A(0); CPU tmp = *c; f(&tmp); free((void *)(uintptr_t)m); }
    RETV();
}
static void aaw_cnd_signal(CPU *c)
{
    w64_fn f = w64_find("MSVCP140.dll", "_Cnd_broadcast");   /* waking all waiters is a valid (spurious) signal */
    if (f) { f(c); return; }
    RET(0);
}
static pthread_mutex_t g_once_mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static void aaw_execute_once(CPU *c)
{
    uint64_t flag = A(0), cb = A(1), ctx = A(2);
    pthread_mutex_lock(&g_once_mu);
    if (flag && rd64(flag) == 0) {
        w64_call(c, cb, 3, 0ull, ctx, 0ull);
        wr64(flag, 1);
    }
    pthread_mutex_unlock(&g_once_mu);
    RET(1);
}
/* std::exception_ptr helpers (16 bytes: two pointers); no real exception transport */
static void aaw_exptr_zero(CPU *c) { if (A(0)) memset(AP(0), 0, 16); RETV(); }
static void aaw_exptr_copy(CPU *c) { if (A(0)) { if (A(1)) memcpy(AP(0), AP(1), 16); else memset(AP(0), 0, 16); } RETV(); }
static void aaw_exptr_tobool(CPU *c) { RET(A(0) && rd64(A(0)) != 0); }
static void aaw_type_info_hash(CPU *c)
{
    const unsigned char *s = (const unsigned char *)(uintptr_t)(A(0) + 8);
    uint64_t h = 14695981039346656037ull;
    while (*s) { h ^= *s++; h *= 1099511628211ull; }
    RET(h);
}
/* ---- libc ---- */
static void aaw_strtoi64(CPU *c) { RET((uint64_t)strtoll(AS(0), (char **)AP(1), AI(2))); }
static void aaw_strtoui64(CPU *c) { RET((uint64_t)strtoull(AS(0), (char **)AP(1), AI(2))); }
static uint64_t g_tok_save;
static void aaw_strtok_core(CPU *c, char *s, const char *delim, uint64_t *save)
{
    char *p = s ? s : (char *)(uintptr_t)*save;
    if (!p) RET(0);
    p += strspn(p, delim);
    if (!*p) { *save = 0; RET(0); }
    char *e = p + strcspn(p, delim);
    if (*e) { *e = 0; *save = (uint64_t)(uintptr_t)(e + 1); } else *save = 0;
    RET((uint64_t)(uintptr_t)p);
}
static void aaw_strtok(CPU *c) { aaw_strtok_core(c, (char *)AP(0), AS(1), &g_tok_save); }
static void aaw_strtok_s(CPU *c)
{
    uint64_t *ctxp = (uint64_t *)AP(2);
    if (!ctxp) RET(0);
    aaw_strtok_core(c, (char *)AP(0), AS(1), ctxp);
}
static void aaw_isupper(CPU *c) { RET(isupper(AI(0) & 0xff) ? 1 : 0); }
static void aaw_islower(CPU *c) { RET(islower(AI(0) & 0xff) ? 2 : 0); }
static void aaw_isgraph(CPU *c) { RET(isgraph(AI(0) & 0xff) ? 0x10 : 0); }
static void aaw_clock(CPU *c) { RET((uint32_t)((uint64_t)clock() * 1000 / CLOCKS_PER_SEC)); }
static void aaw_control87(CPU *c) { RET(0x9001f); }
static void aaw_neg1(CPU *c) { RET((uint64_t)-1); }
static void aaw_wcsdup(CPU *c)
{
    const uint16_t *w = AW(0);
    if (!w) RET(0);
    size_t n = 0; while (w[n]) n++;
    uint16_t *r = malloc((n + 1) * 2);
    if (!r) RET(0);
    memcpy(r, w, (n + 1) * 2);
    RET((uint64_t)(uintptr_t)r);
}
static int g_sys_nerr = 43;
static void aaw_sys_nerr(CPU *c) { RET((uint64_t)(uintptr_t)&g_sys_nerr); }

static const w64_export_t aaw_stubs[] = {
    { "VCRUNTIME140.dll", "__vcrt_InitializeCriticalSectionEx", aaw_vcrt_initcs },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_beginthreadex", aaw_beginthreadex },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_endthreadex", aaw_endthreadex },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "__sys_nerr", aaw_sys_nerr },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_control87", aaw_control87 },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_clearfp", aaw_zero },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_controlfp_s", aaw_zero },
    { "MSVCP140.dll", "_Thrd_start", aaw_thrd_start },
    { "MSVCP140.dll", "_Mtx_init", aaw_mtx_init },
    { "MSVCP140.dll", "_Mtx_destroy", aaw_mtx_destroy },
    { "MSVCP140.dll", "_Cnd_init", aaw_cnd_init },
    { "MSVCP140.dll", "_Cnd_destroy", aaw_cnd_destroy },
    { "MSVCP140.dll", "_Cnd_signal", aaw_cnd_signal },
    { "MSVCP140.dll", "_Cnd_register_at_thread_exit", aaw_zero },
    { "MSVCP140.dll", "_Cnd_unregister_at_thread_exit", aaw_zero },
    { "MSVCP140.dll", "?_Execute_once@std@@YAHAEAUonce_flag@1@P6AHPEAX1PEAPEAX@Z1@Z", aaw_execute_once },
    { "MSVCP140.dll", "?__ExceptionPtrCreate@@YAXPEAX@Z", aaw_exptr_zero },
    { "MSVCP140.dll", "?__ExceptionPtrDestroy@@YAXPEAX@Z", aaw_exptr_zero },
    { "MSVCP140.dll", "?__ExceptionPtrCurrentException@@YAXPEAX@Z", aaw_exptr_zero },
    { "MSVCP140.dll", "?__ExceptionPtrCopy@@YAXPEAXPEBX@Z", aaw_exptr_copy },
    { "MSVCP140.dll", "?__ExceptionPtrAssign@@YAXPEAXPEBX@Z", aaw_exptr_copy },
    { "MSVCP140.dll", "?__ExceptionPtrCopyException@@YAXPEAXPEBX1@Z", aaw_exptr_zero },
    { "MSVCP140.dll", "?__ExceptionPtrToBool@@YA_NPEBX@Z", aaw_exptr_tobool },
    { "MSVCP140.dll", "?__ExceptionPtrRethrow@@YAXPEBX@Z", aaw_zero },
    { "MSVCP140.dll", "?_XGetLastError@std@@YAXXZ", aaw_zero },
    { "MSVCP140.dll", "?_Rethrow_future_exception@std@@YAXVexception_ptr@1@@Z", aaw_zero },
    { "MSVCP140.dll", "?_Throw_future_error@std@@YAXAEBVerror_code@1@@Z", aaw_zero },
    { "MSVCP140.dll", "?_Locinfo_ctor@_Locinfo@std@@SAXPEAV12@PEBD@Z", aaw_zero },
    { "MSVCP140.dll", "?_Locinfo_dtor@_Locinfo@std@@SAXPEAV12@@Z", aaw_zero },
    { "MSVCP140.dll", "_Getctype", aaw_zero },
    { "MSVCP140.dll", "_Mbrtowc", aaw_zero },
    { "VCRUNTIME140.dll", "__std_type_info_hash", aaw_type_info_hash },
    { "api-ms-win-crt-convert-l1-1-0.dll", "_strtoi64", aaw_strtoi64 },
    { "api-ms-win-crt-convert-l1-1-0.dll", "_strtoui64", aaw_strtoui64 },
    { "api-ms-win-crt-string-l1-1-0.dll", "strtok", aaw_strtok },
    { "api-ms-win-crt-string-l1-1-0.dll", "strtok_s", aaw_strtok_s },
    { "api-ms-win-crt-string-l1-1-0.dll", "isupper", aaw_isupper },
    { "api-ms-win-crt-string-l1-1-0.dll", "islower", aaw_islower },
    { "api-ms-win-crt-string-l1-1-0.dll", "isgraph", aaw_isgraph },
    { "api-ms-win-crt-string-l1-1-0.dll", "_wcsdup", aaw_wcsdup },
    { "api-ms-win-crt-time-l1-1-0.dll", "clock", aaw_clock },
    { "api-ms-win-crt-time-l1-1-0.dll", "asctime", aaw_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "fgetpos", aaw_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "fsetpos", aaw_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "setbuf", aaw_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "clearerr", aaw_zero },
    { "api-ms-win-crt-filesystem-l1-1-0.dll", "_fstat64i32", aaw_neg1 },
    { "api-ms-win-crt-environment-l1-1-0.dll", "_putenv", aaw_zero },

    { "kernel32.dll", "ReOpenFile", aaw_zero },
    { "kernel32.dll", "GetDateFormatEx", aaw_zero },
    { "kernel32.dll", "GetTimeFormatEx", aaw_zero },
    { "kernel32.dll", "GetCurrencyFormatEx", aaw_zero },
    { "kernel32.dll", "GetNumberFormatEx", aaw_zero },
    { "kernel32.dll", "ConvertThreadToFiber", aaw_zero },
    { "kernel32.dll", "ConvertThreadToFiberEx", aaw_zero },
    { "kernel32.dll", "ConvertFiberToThread", aaw_zero },
    { "kernel32.dll", "CreateFiber", aaw_zero },
    { "kernel32.dll", "DeleteFiber", aaw_zero },
    { "kernel32.dll", "SwitchToFiber", aaw_zero },
    { "kernel32.dll", "IsThreadAFiber", aaw_zero },
    { "dbghelp.dll", "SymRefreshModuleList", aaw_zero },
    { "dbghelp.dll", "SymGetModuleInfoW64", aaw_zero },
    { "dbghelp.dll", "SymInitializeW", aaw_zero },
    { "dbghelp.dll", "SymSetSearchPathW", aaw_zero },
    { "dbghelp.dll", "SymLoadModuleExW", aaw_zero },
    { "dbghelp.dll", "SymUnloadModule64", aaw_zero },
    { "setupapi.dll", "SetupDiOpenDevRegKey", aaw_zero },
    { "setupapi.dll", "SetupGetInfDriverStoreLocationW", aaw_zero },
    { "setupapi.dll", "SetupDiGetDevicePropertyW", aaw_zero },
    { "setupapi.dll", "CM_Get_Device_IDW", aaw_zero },
    { "setupapi.dll", "SetupDiGetClassDevsExW", aaw_zero },
    { "advapi32.dll", "AllocateLocallyUniqueId", aaw_zero },
    { "advapi32.dll", "RegDeleteKeyExW", aaw_zero },
    { "advapi32.dll", "CryptEnumProvidersW", aaw_zero },
    { "advapi32.dll", "CryptGetUserKey", aaw_zero },
    { "advapi32.dll", "EventActivityIdControl", aaw_zero },
    { "advapi32.dll", "EventSetInformation", aaw_zero },
    { "advapi32.dll", "EventWriteEx", aaw_zero },
    { "advapi32.dll", "EnumerateTraceGuidsEx", aaw_zero },
    { "advapi32.dll", "EventWriteString", aaw_zero },
    { "user32.dll", "CloseTouchInputHandle", aaw_zero },
    { "user32.dll", "GetTouchInputInfo", aaw_zero },
    { "user32.dll", "LoadCursorFromFileW", aaw_zero },
    { "imm32.dll", "ImmGetDescriptionW", aaw_zero },
    { "imm32.dll", "ImmGetIMEFileNameW", aaw_zero },
    { "crypt32.dll", "CertDuplicateCertificateContext", aaw_zero },
    { "crypt32.dll", "CertGetCertificateContextProperty", aaw_zero },
    { "normaliz.dll", "IdnToAscii", aaw_zero },
    { "comdlg32.dll", "ChooseFontW", aaw_zero },
    { "gdi32.dll", "CreateRoundRectRgn", aaw_zero },
    { "winhttp.dll", "WinHttpGetDefaultProxyConfiguration", aaw_zero },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_execute_onexit_table", aaw_zero },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_seh_filter_dll", aaw_zero },
    { "api-ms-win-crt-runtime-l1-1-0.dll", "_crt_at_quick_exit", aaw_zero },
    { "api-ms-win-crt-stdio-l1-1-0.dll", "_get_stream_buffer_pointers", aaw_zero },
    { "api-ms-win-crt-math-l1-1-0.dll", "_fdtest", aaw_zero },
    { "api-ms-win-crt-heap-l1-1-0.dll", "_callnewh", aaw_zero },
    { "vcruntime140.dll", "__std_type_info_destroy_list", aaw_zero },
    { "vcruntime140.dll", "__telemetry_main_invoke_trigger", aaw_zero },
    { "vcruntime140.dll", "__telemetry_main_return_trigger", aaw_zero },
    { "mfreadwrite.dll", "MFCreateSinkWriterFromURL", aaw_zero },
    { "shell32.dll", "SHCreateItemFromParsingName", aaw_efail },
    { "mf.dll", "MFCreateSampleGrabberSinkActivate", aaw_efail },
    { "mf.dll", "MFGetService", aaw_efail },
    { "mf.dll", "MFEnumDeviceSources", aaw_efail },
    { "mf.dll", "MFCreateDeviceSource", aaw_efail },
    { "mf.dll", "MFCreateAudioRendererActivate", aaw_efail },
    { "mf.dll", "MFCreateTopology", aaw_efail },
    { "mf.dll", "MFCreateTopologyNode", aaw_efail },
    { "mf.dll", "MFCreateMediaSession", aaw_efail },
    { "mfplat.dll", "MFPutWorkItem", aaw_efail },
    { "mfplat.dll", "MFPutWaitingWorkItem", aaw_efail },
    { "mfplat.dll", "MFCreateAsyncResult", aaw_efail },
    { "mfplat.dll", "MFInvokeCallback", aaw_efail },
    { "mfplat.dll", "MFCreateDXGIDeviceManager", aaw_efail },
    { "mfplat.dll", "MFCreateEventQueue", aaw_efail },
    { "mfplat.dll", "MFShutdown", aaw_efail },
    { "mfplat.dll", "MFCreateMediaType", aaw_efail },
    { "mfplat.dll", "MFCreateSourceResolver", aaw_efail },
    { "mfplat.dll", "MFCreateAlignedMemoryBuffer", aaw_efail },
    { "mfplat.dll", "MFCreateSample", aaw_efail },
    { "mfplat.dll", "MFCreateAttributes", aaw_efail },
    { "mfplat.dll", "MFStartup", aaw_efail },
    { 0 }
};

__attribute__((constructor)) static void aaw_compat_init(void) { w64_register_fallback(aaw_stubs); }
