/* kernel32, the rest: strings, global memory, environment, versions, messages, processes, resources, power.
 *
 * What it does: small functions Unity's player, Mono and their C runtimes call, answered like Windows 7 SP1.
 * What it does not do: start other programs, a real console.
 */
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "hle.h"
#include "jit.h"

#define OK_(name) uint32_t k32_##name(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

/* ---- strings ---- */
uint32_t k32_lstrlenA(CPU *c, uint32_t a) { (void)c; return ARG(0) ? (uint32_t)strlen(STR(ARG(0))) : 0; }
uint32_t k32_lstrlenW(CPU *c, uint32_t a) { (void)c; return ARG(0) ? (uint32_t)wlen(ARG(0)) : 0; }
uint32_t k32_lstrcpyA(CPU *c, uint32_t a) { (void)c; strcpy((char *)HOST(ARG(0)), STR(ARG(1))); return ARG(0); }
uint32_t k32_lstrcpynA(CPU *c, uint32_t a) {
    (void)c;
    uint32_t n = ARG(2);
    if (n) { size_t l = strnlen(STR(ARG(1)), n - 1); memmove(HOST(ARG(0)), HOST(ARG(1)), l); W8(ARG(0) + l, 0); }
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

/* ---- heap and global memory (a movable handle is the pointer itself) ---- */
uint32_t grealloc2(uint32_t p, uint32_t size, int in_place);
uint32_t k32_HeapReAlloc(CPU *c, uint32_t a) {
    uint32_t old = gsize(ARG(2)), n = grealloc2(ARG(2), ARG(3), (ARG(1) & 0x10u) != 0);
    if (n && (ARG(1) & 8u) && ARG(3) > old) memset(HOST(n + old), 0, ARG(3) - old);
    if (!n) set_last_error(c, 8);
    return n;
}
OK_(HeapValidate)
uint32_t k32_HeapQueryInformation(CPU *c, uint32_t a) { (void)c; if (ARG(2) && ARG(3) >= 4) W32(ARG(2), 2); if (ARG(4)) W32(ARG(4), 4); return 1; }
uint32_t k32_GlobalAlloc(CPU *c, uint32_t a) { (void)c; return (ARG(0) & 0x40u) ? gcalloc(ARG(1)) : gmalloc(ARG(1)); }
uint32_t k32_GlobalReAlloc(CPU *c, uint32_t a) {
    (void)c;
    uint32_t old = gsize(ARG(0)), n = grealloc2(ARG(0), ARG(1), 0);
    if (n && (ARG(2) & 0x40u) && ARG(1) > old) memset(HOST(n + old), 0, ARG(1) - old);
    return n;
}
uint32_t k32_GlobalFree(CPU *c, uint32_t a) { (void)c; gfree(ARG(0)); return 0; }
uint32_t k32_GlobalLock(CPU *c, uint32_t a) { (void)c; return ARG(0); }
uint32_t k32_GlobalUnlock(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
uint32_t k32_GlobalSize(CPU *c, uint32_t a) { (void)c; return gsize(ARG(0)); }
uint32_t k32_LocalFree(CPU *c, uint32_t a) { (void)c; gfree(ARG(0)); return 0; }
uint32_t k32_IsBadReadPtr(CPU *c, uint32_t a) { (void)c; return ARG(0) < 0x10000u; }
/* What the game may use: Unity sizes its caches with these. 32-bit programs see at most 2 GiB in the old call. */
uint32_t k32_GlobalMemoryStatus(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    W32(p, 32); W32(p + 4, 40); W32(p + 8, 0x7FFFFFFFu); W32(p + 12, 0x60000000u); W32(p + 16, 0x7FFFFFFFu);
    W32(p + 20, 0x60000000u); W32(p + 24, 0xFFFE0000u); W32(p + 28, 0xC0000000u);
    return 0;
}
uint32_t k32_GlobalMemoryStatusEx(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    memset(HOST(p + 4), 0, 60);
    W32(p + 4, 40);
    W64(p + 8, 4ull << 30); W64(p + 16, 2ull << 30);          /* physical: total, free */
    W64(p + 24, 8ull << 30); W64(p + 32, 4ull << 30);         /* page file */
    W64(p + 40, 0xFFFE0000ull); W64(p + 48, 0xC0000000ull);   /* address space */
    return 1;
}
uint32_t k32_FlushInstructionCache(CPU *c, uint32_t a) { (void)c; if (ARG(1)) usf_jit_forget(ARG(1), ARG(2)); return 1; }

/* ---- environment ---- */
static pthread_mutex_t env_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char name[64]; char *val; } envs[256];
static int nenvs;
static void env_init(void) {
    static const char *const d[][2] = {{"ALLUSERSPROFILE", "C:\\ProgramData"}, {"APPDATA", "C:\\Users\\player\\AppData\\Roaming"},
        {"COMPUTERNAME", "ANDROID"}, {"HOMEDRIVE", "C:"}, {"HOMEPATH", "\\Users\\player"}, {"LOCALAPPDATA", "C:\\Users\\player\\AppData\\Local"},
        {"NUMBER_OF_PROCESSORS", "4"}, {"OS", "Windows_NT"}, {"PATH", "C:\\Windows\\system32;C:\\Windows"},
        {"PROCESSOR_ARCHITECTURE", "x86"}, {"PROGRAMDATA", "C:\\ProgramData"}, {"SystemDrive", "C:"}, {"SystemRoot", "C:\\Windows"},
        {"TEMP", "C:\\Temp"}, {"TMP", "C:\\Temp"}, {"USERDOMAIN", "ANDROID"}, {"USERNAME", "player"}, {"USERPROFILE", "C:\\Users\\player"},
        {"windir", "C:\\Windows"}, {NULL, NULL}};
    if (nenvs) return;
    for (int i = 0; d[i][0]; i++) { snprintf(envs[nenvs].name, 64, "%s", d[i][0]); envs[nenvs++].val = strdup(d[i][1]); }
}
static const char *env_get(const char *n) {
    env_init();
    for (int i = 0; i < nenvs; i++) if (envs[i].val && !strcasecmp(envs[i].name, n)) return envs[i].val;
    return NULL;
}
static void env_set(const char *n, const char *v) {
    pthread_mutex_lock(&env_lock);
    env_init();
    int i = 0;
    while (i < nenvs && strcasecmp(envs[i].name, n)) i++;
    if (i < 256) {
        if (i == nenvs) { snprintf(envs[i].name, 64, "%s", n); envs[i].val = NULL; nenvs++; }
        envs[i].val = v ? strdup(v) : NULL;                   /* the old text leaks: another thread may be reading it */
    }
    pthread_mutex_unlock(&env_lock);
}
uint32_t k32_GetEnvironmentStringsW(CPU *c, uint32_t a) {
    (void)c; (void)a;
    env_init();
    uint32_t n = 2;
    for (int i = 0; i < nenvs; i++) if (envs[i].val) n += (uint32_t)(strlen(envs[i].name) + strlen(envs[i].val) + 2);
    uint32_t p = gmalloc(2 * n), o = p;
    for (int i = 0; i < nenvs; i++) {
        if (!envs[i].val) continue;
        char t[2048];
        snprintf(t, sizeof t, "%s=%s", envs[i].name, envs[i].val);
        utf8_to_w(t, o, 2048);
        o += 2u * ((uint32_t)wlen(o) + 1u);
    }
    W16(o, 0);
    return p;
}
uint32_t k32_GetEnvironmentVariableA(CPU *c, uint32_t a) {
    const char *v = env_get(STR(ARG(0)));
    if (!v) { set_last_error(c, 203); return 0; }             /* ERROR_ENVVAR_NOT_FOUND */
    uint32_t n = (uint32_t)strlen(v);
    if (ARG(2) <= n) return n + 1;
    memcpy(HOST(ARG(1)), v, n + 1);
    set_last_error(c, 0);
    return n;
}
uint32_t k32_GetEnvironmentVariableW(CPU *c, uint32_t a) {
    char name[256];
    w2utf8(ARG(0), name, sizeof name);
    const char *v = env_get(name);
    usf_log("GetEnvironmentVariable(%s) -> %s\n", name, v ? v : "(none)");
    if (!v) { set_last_error(c, 203); return 0; }
    uint32_t n = (uint32_t)strlen(v);
    if (ARG(2) <= n) return n + 1;
    utf8_to_w(v, ARG(1), ARG(2));
    set_last_error(c, 0);
    return n;
}
uint32_t k32_SetEnvironmentVariableA(CPU *c, uint32_t a) { (void)c; env_set(STR(ARG(0)), ARG(1) ? STR(ARG(1)) : NULL); return 1; }
uint32_t k32_SetEnvironmentVariableW(CPU *c, uint32_t a) {
    char n[256], v[2048];
    (void)c;
    w2utf8(ARG(0), n, sizeof n);
    if (ARG(1)) w2utf8(ARG(1), v, sizeof v);
    env_set(n, ARG(1) ? v : NULL);
    return 1;
}
static void expand(const char *in, char *out, size_t n) {
    size_t o = 0;
    while (*in && o + 1 < n) {
        const char *e = *in == '%' ? strchr(in + 1, '%') : NULL;
        if (e && e - in < 64) {
            char nm[64];
            snprintf(nm, sizeof nm, "%.*s", (int)(e - in - 1), in + 1);
            const char *v = env_get(nm);
            if (v) { o += (size_t)snprintf(out + o, n - o, "%s", v); if (o >= n) o = n - 1; in = e + 1; continue; }
        }
        out[o++] = *in++;
    }
    out[o] = 0;
}
uint32_t k32_ExpandEnvironmentStringsA(CPU *c, uint32_t a) {
    char out[4096];
    (void)c;
    expand(STR(ARG(0)), out, sizeof out);
    uint32_t n = (uint32_t)strlen(out) + 1;
    if (ARG(2) >= n) memcpy(HOST(ARG(1)), out, n);
    return n;
}
uint32_t k32_ExpandEnvironmentStringsW(CPU *c, uint32_t a) {
    char in[2048], out[4096];
    (void)c;
    w2utf8(ARG(0), in, sizeof in);
    expand(in, out, sizeof out);
    uint32_t n = (uint32_t)strlen(out) + 1;
    if (ARG(2) >= n) utf8_to_w(out, ARG(1), ARG(2));
    return n;
}

/* ---- versions ---- */
uint32_t k32_GetVersion(CPU *c, uint32_t a) { (void)c; (void)a; return 0x1DB10106u; }   /* 6.1, build 7601 */
static void version_common(uint32_t p) { W32(p + 4, 6); W32(p + 8, 1); W32(p + 12, 7601); W32(p + 16, 2); }
uint32_t k32_GetVersionExA(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    version_common(p);
    memset(HOST(p + 20), 0, 128);
    strcpy((char *)HOST(p + 20), "Service Pack 1");
    if (R32(p) >= 156) { W16(p + 148, 1); W16(p + 150, 0); W16(p + 152, 0x100); W8(p + 154, 1); W8(p + 155, 0); }
    return 1;
}
uint32_t k32_GetVersionExW(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    version_common(p);
    memset(HOST(p + 20), 0, 256);
    utf8_to_w("Service Pack 1", p + 20, 128);
    if (R32(p) >= 284) { W16(p + 276, 1); W16(p + 278, 0); W16(p + 280, 0x100); W8(p + 282, 1); W8(p + 283, 0); }
    return 1;
}
uint32_t k32_VerSetConditionMask(CPU *c, uint32_t a) {        /* a 64-bit mask, 3 bits for each kind of field */
    uint64_t m = (uint64_t)ARG(1) << 32 | ARG(0);
    uint32_t type = ARG(2), cond = ARG(3) & 7u;
    for (uint32_t i = 0; i < 8; i++) if (type & (1u << i)) { m |= (uint64_t)cond << (3 * i); break; }
    c->edx = (uint32_t)(m >> 32);
    return (uint32_t)m;
}
/* (info, type mask, condition mask 64): compares with 6.1 SP1, workstation */
static uint32_t verify_version(CPU *c, uint32_t a, int wide) {
    uint32_t p = ARG(0), type = ARG(1), sp = p + (wide ? 276u : 148u);
    uint64_t m = (uint64_t)ARG(3) << 32 | ARG(2);
    const uint32_t have[8] = {1, 6, 7601, 2, 0, 1, 0x100, 1};    /* minor major build platform spminor spmajor suite product */
    const uint32_t want[8] = {R32(p + 8), R32(p + 4), R32(p + 12), R32(p + 16), R16(sp + 2), R16(sp), R16(sp + 4), R8(sp + 6)};
    static const int order[4] = {1, 0, 5, 4};                  /* major, minor, SP major, SP minor compare as one number */
    int ok = 1, decided = 0;
    for (int k = 0; k < 4 && ok && !decided; k++) {
        int i = order[k];
        if (!(type & (1u << i))) continue;
        uint32_t q = (uint32_t)(m >> (3 * i)) & 7u, h = have[i], w = want[i];
        if (h == w) { if (q == 2 || q == 4) { int last = 1; for (int j = k + 1; j < 4; j++) if (type & (1u << order[j])) last = 0; if (last) ok = 0; } continue; }
        ok = q == 1 ? 0 : q == 2 || q == 3 ? h > w : h < w;
        decided = 1;
    }
    for (int i = 0; i < 8 && ok; i++) {
        if (!(type & (1u << i)) || i == 0 || i == 1 || i == 4 || i == 5) continue;
        uint32_t q = (uint32_t)(m >> (3 * i)) & 7u, h = have[i], w = want[i];
        ok = q == 1 ? h == w : q == 2 ? h > w : q == 3 ? h >= w : q == 4 ? h < w : q == 5 ? h <= w : q == 6 ? (h & w) == w : (h & w) != 0;
    }
    if (!ok) set_last_error(c, 1150);                         /* ERROR_OLD_WIN_VERSION */
    return (uint32_t)ok;
}
uint32_t k32_VerifyVersionInfoW(CPU *c, uint32_t a) { return verify_version(c, a, 1); }
uint32_t k32_VerifyVersionInfoA(CPU *c, uint32_t a) { return verify_version(c, a, 0); }
uint32_t k32_GetUserDefaultUILanguage(CPU *c, uint32_t a) { (void)c; (void)a; return 0x0409; }
uint32_t k32_GetSystemDefaultLangID(CPU *c, uint32_t a) { (void)c; (void)a; return 0x0409; }
uint32_t k32_VerLanguageNameW(CPU *c, uint32_t a) { (void)c; utf8_to_w("English (United States)", ARG(1), ARG(2)); return 23; }
uint32_t k32_IsWow64Process(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 1); return 1; }
uint32_t k32_GetNativeSystemInfo(CPU *c, uint32_t a) { uint32_t k32_GetSystemInfo(CPU *, uint32_t); return k32_GetSystemInfo(c, a); }
uint32_t k32_GetTickCount64(CPU *c, uint32_t a) { (void)a; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); uint64_t v = (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; c->edx = (uint32_t)(v >> 32); return (uint32_t)v; }

/* ---- folders, machine ---- */
static uint32_t put_w(CPU *c, const char *s, uint32_t dst, uint32_t cap) {
    uint32_t n = (uint32_t)strlen(s);
    (void)c;
    if (cap <= n) return n + 1;
    utf8_to_w(s, dst, cap);
    return n;
}
uint32_t k32_GetWindowsDirectoryW(CPU *c, uint32_t a) { return put_w(c, "C:\\Windows", ARG(0), ARG(1)); }
uint32_t k32_GetSystemDirectoryW(CPU *c, uint32_t a) { return put_w(c, "C:\\Windows\\system32", ARG(0), ARG(1)); }
uint32_t k32_GetTempPathW(CPU *c, uint32_t a) { return put_w(c, "C:\\Temp\\", ARG(1), ARG(0)); }
uint32_t k32_GetComputerNameW(CPU *c, uint32_t a) {
    if (R32(ARG(1)) < 8) { W32(ARG(1), 8); set_last_error(c, 111); return 0; }
    utf8_to_w("ANDROID", ARG(0), 8);
    W32(ARG(1), 7);
    return 1;
}
OK_(SetDllDirectoryW)

/* ---- messages: FormatMessage(flags, source, id, lang, buffer, size, args) ---- */
static const char *error_text(uint32_t e) {
    switch (e) {
    case 0: return "The operation completed successfully.\r\n";
    case 2: return "The system cannot find the file specified.\r\n";
    case 3: return "The system cannot find the path specified.\r\n";
    case 5: return "Access is denied.\r\n";
    case 6: return "The handle is invalid.\r\n";
    case 8: return "Not enough memory resources are available to process this command.\r\n";
    case 126: return "The specified module could not be found.\r\n";
    case 127: return "The specified procedure could not be found.\r\n";
    case 183: return "Cannot create a file when that file already exists.\r\n";
    default: return NULL;
    }
}
static uint32_t format_message(CPU *c, uint32_t a, int wide) {
    uint32_t fl = ARG(0);
    char text[1024];
    if (fl & 0x400u) {                                        /* FROM_STRING: inserts are not expanded */
        if (wide) w2utf8(ARG(1), text, sizeof text); else snprintf(text, sizeof text, "%s", STR(ARG(1)));
    } else {
        const char *m = error_text(ARG(2));
        if (m) snprintf(text, sizeof text, "%s", m); else snprintf(text, sizeof text, "Unknown error (0x%x).\r\n", ARG(2));
    }
    uint32_t n = (uint32_t)strlen(text), dst = ARG(4);
    if (fl & 0x100u) { uint32_t p = gmalloc((n + 1) * (wide ? 2u : 1u)); W32(dst, p); dst = p; }
    else if (ARG(5) <= n) { set_last_error(c, 122); return 0; }
    if (wide) utf8_to_w(text, dst, n + 1); else memcpy(HOST(dst), text, n + 1);
    return n;
}
uint32_t k32_FormatMessageA(CPU *c, uint32_t a) { return format_message(c, a, 0); }
uint32_t k32_FormatMessageW(CPU *c, uint32_t a) { return format_message(c, a, 1); }
uint32_t k32_OutputDebugStringW(CPU *c, uint32_t a) {
    char t[2048];
    (void)c;
    w2utf8(ARG(0), t, sizeof t);
    fprintf(stderr, "[debug] %s", t);
    return 0;
}

/* ---- processes ---- */
uint32_t k32_OpenProcess(CPU *c, uint32_t a) { if (ARG(2) == 0x1000u) return 0xFFFFFFFFu; set_last_error(c, 87); return 0; }
uint32_t k32_CreateProcessA(CPU *c, uint32_t a) { usf_log("CreateProcess(%s): refused\n", ARG(1) ? STR(ARG(1)) : ""); set_last_error(c, 2); return 0; }
uint32_t k32_CreateProcessW(CPU *c, uint32_t a) {
    char t[512] = "";
    if (ARG(1)) w2utf8(ARG(1), t, sizeof t);
    fprintf(stderr, "usf: the game wanted to start: %s\n", t);
    set_last_error(c, 2);
    return 0;
}
uint32_t k32_GetExitCodeProcess(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 259); return 1; }
uint32_t k32_GetProcessTimes(CPU *c, uint32_t a) {
    struct timespec t, now;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    clock_gettime(CLOCK_REALTIME, &now);
    (void)c;
    uint64_t cpu = (uint64_t)t.tv_sec * 10000000ull + (uint64_t)t.tv_nsec / 100;
    W64(ARG(1), (uint64_t)now.tv_sec * 10000000ull + 116444736000000000ull - cpu);
    W64(ARG(2), 0); W64(ARG(3), cpu / 10); W64(ARG(4), cpu);
    return 1;
}
uint32_t k32_GetProcessWorkingSetSize(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 0x32000u); W32(ARG(2), 0x159000u); return 1; }
OK_(SetProcessWorkingSetSize)
uint32_t k32_GetPriorityClass(CPU *c, uint32_t a) { (void)c; (void)a; return 0x20u; }
OK_(SetPriorityClass)
uint32_t k32_GetProcessAffinityMask(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 0xF); W32(ARG(2), 0xF); return 1; }
uint32_t x_EnumProcesses(CPU *c, uint32_t a) { (void)c; if (ARG(1) >= 4) W32(ARG(0), 0x1000u); W32(ARG(2), 4); return 1; }
uint32_t x_GetProcessMemoryInfo(CPU *c, uint32_t a) { (void)c; uint32_t p = ARG(1), n = ARG(2); memset(HOST(p), 0, n); W32(p, n); if (n >= 40) { W32(p + 8, 0x20000000u); W32(p + 12, 0x20000000u); } return 1; }

/* ---- time, threads, console ---- */
uint32_t k32_GetLocalTime(CPU *c, uint32_t a) {
    struct timeval tv;
    struct tm tm;
    (void)c;
    gettimeofday(&tv, NULL);
    time_t t = tv.tv_sec;
    localtime_r(&t, &tm);
    uint32_t p = ARG(0);
    W16(p, tm.tm_year + 1900); W16(p + 2, tm.tm_mon + 1); W16(p + 4, tm.tm_wday); W16(p + 6, tm.tm_mday);
    W16(p + 8, tm.tm_hour); W16(p + 10, tm.tm_min); W16(p + 12, tm.tm_sec); W16(p + 14, tv.tv_usec / 1000);
    return 0;
}
static int64_t utc_offset(void) { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); return tm.tm_gmtoff; }
uint32_t k32_FileTimeToLocalFileTime(CPU *c, uint32_t a) { (void)c; W64(ARG(1), R64(ARG(0)) + (uint64_t)(utc_offset() * 10000000)); return 1; }
uint32_t k32_LocalFileTimeToFileTime(CPU *c, uint32_t a) { (void)c; W64(ARG(1), R64(ARG(0)) - (uint64_t)(utc_offset() * 10000000)); return 1; }
uint32_t k32_GetTimeZoneInformation(CPU *c, uint32_t a) {     /* a fixed offset, no daylight saving rules */
    (void)c;
    uint32_t p = ARG(0);
    memset(HOST(p), 0, 172);
    W32(p, (uint32_t)(int32_t)(-utc_offset() / 60));
    utf8_to_w("Local Time", p + 4, 32);
    utf8_to_w("Local Time", p + 88, 32);
    return 0;                                                 /* TIME_ZONE_ID_UNKNOWN: no daylight saving */
}
uint32_t k32_FileTimeToDosDateTime(CPU *c, uint32_t a) {
    (void)c;
    time_t t = (time_t)((R64(ARG(0)) - 116444736000000000ull) / 10000000ull);
    struct tm tm;
    gmtime_r(&t, &tm);
    W16(ARG(1), (uint32_t)((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday));
    W16(ARG(2), (uint32_t)(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2));
    return 1;
}
uint32_t k32_SwitchToThread(CPU *c, uint32_t a) { (void)c; (void)a; sched_yield(); return 1; }
uint32_t k32_DebugBreak(CPU *c, uint32_t a) { (void)a; void usf_dump_state(CPU *, uint32_t); fprintf(stderr, "usf: DebugBreak\n"); usf_dump_state(c, R32(c->esp)); return 0; }
OK_(SetConsoleCtrlHandler)
OK_(SetConsoleMode)
OK_(FlushConsoleInputBuffer)
OK_(FreeConsole)
uint32_t k32_ReadConsoleInputA(CPU *c, uint32_t a) { (void)c; if (ARG(3)) W32(ARG(3), 0); return 0; }
uint32_t k32_GetSystemPowerStatus(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(0);
    W8(p, 1); W8(p + 1, 0x80); W8(p + 2, 0xFF); W8(p + 3, 0); W32(p + 4, 0xFFFFFFFFu); W32(p + 8, 0xFFFFFFFFu);   /* mains, no battery */
    return 1;
}
uint32_t k32_CreateIoCompletionPort(CPU *c, uint32_t a) { (void)a; set_last_error(c, 50); return 0; }
uint32_t k32_GetQueuedCompletionStatus(CPU *c, uint32_t a) { (void)a; set_last_error(c, 6); return 0; }
uint32_t k32_GetStartupInfoA(CPU *c, uint32_t a) { (void)c; memset(HOST(ARG(0)), 0, 68); W32(ARG(0), 68); return 0; }
uint32_t k32_lstrcmpiW(CPU *c, uint32_t a) {
    (void)c;
    for (uint32_t i = 0;; i += 2) {
        uint32_t x = R16(ARG(0) + i), y = R16(ARG(1) + i);
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return x < y ? 0xFFFFFFFFu : 1u;
        if (!x) return 0;
    }
}

/* ---- resources ---- */
uint32_t usf_resource(uint32_t h, uint32_t type, uint32_t name, uint32_t *size);
typedef struct { uint32_t at, size; } Res;
static uint32_t find_resource(CPU *c, uint32_t h, uint32_t name, uint32_t type) {
    uint32_t size = 0, at = name < 0x10000u && type < 0x10000u ? usf_resource(h, type, name, &size) : 0;
    if (!at) { set_last_error(c, 1814); return 0; }           /* ERROR_RESOURCE_NAME_NOT_FOUND */
    uint32_t r = gmalloc(8);
    W32(r, at); W32(r + 4, size);
    return r;
}
uint32_t k32_FindResourceA(CPU *c, uint32_t a) { return find_resource(c, ARG(0), ARG(1), ARG(2)); }
uint32_t k32_FindResourceW(CPU *c, uint32_t a) { return find_resource(c, ARG(0), ARG(1), ARG(2)); }
uint32_t k32_LoadResource(CPU *c, uint32_t a) { (void)c; return ARG(1) ? R32(ARG(1)) : 0; }
uint32_t k32_LockResource(CPU *c, uint32_t a) { (void)c; return ARG(0); }
uint32_t k32_SizeofResource(CPU *c, uint32_t a) { (void)c; return ARG(1) ? R32(ARG(1) + 4) : 0; }

/* four cores, no caches told: SYSTEM_LOGICAL_PROCESSOR_INFORMATION (24 bytes each) */
uint32_t k32_GetLogicalProcessorInformation(CPU *c, uint32_t a) {
    uint32_t n = 4 * 24;
    if (!ARG(0) || R32(ARG(1)) < n) { W32(ARG(1), n); set_last_error(c, 122); return 0; }
    memset(HOST(ARG(0)), 0, n);
    for (uint32_t i = 0; i < 4; i++) W32(ARG(0) + 24 * i, 1u << i);                    /* RelationProcessorCore */
    W32(ARG(1), n);
    return 1;
}
