/*
 * k32_misc.c - kernel32: modules, GetProcAddress, environment, command line,
 * process/system info, code pages and locale, exceptions and unwinding hooks.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <ctype.h>
#include <pthread.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wctype.h>
#include <sys/uio.h>
#include <sys/mman.h>
#include <sched.h>

int es3_eh_throw(CPU *c, uint64_t ret_pc, uint64_t obj, uint64_t throw_info);
void *w64_local_alloc(size_t n);

/* ------------------------------------------------------------------ modules */
/* Lifted modules (modules.c) are real images at their bases. DLLs the runtime implements itself
 * get real in-memory synthetic PE32+ images with valid Export Directories & trampoline stubs so
 * packers/resolvers (e.g. VMProtect) that walk MZ/PE export tables in memory work seamlessly. */
static const char *g_hostmods[] = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "ntdll.dll", "advapi32.dll", "shell32.dll", "ole32.dll",
    "winmm.dll", "imm32.dll", "version.dll", "kernelbase.dll", "oleaut32.dll", "setupapi.dll", "dwmapi.dll",
    "shcore.dll", "shlwapi.dll", "ws2_32.dll", "wsock32.dll", "iphlpapi.dll", "dbghelp.dll", "winhttp.dll", "bcrypt.dll",
    "crypt32.dll", "hid.dll", "d3d9.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll", "xinput1_3.dll", "xinput1_4.dll", "xinput9_1_0.dll",
    "combase.dll", "api-ms-win-core-winrt-l1-1-0.dll", "api-ms-win-core-winrt-string-l1-1-0.dll",
    "api-ms-win-core-winrt-robuffer-l1-1-0.dll", "api-ms-win-core-winrt-error-l1-1-0.dll",
    "uiautomationcore.dll", "steam_api64.dll", "dinput8.dll",
    "xaudio2_9redist.dll", "xaudio2_9.dll", "xaudio2_7.dll", "x3daudio1_7.dll", "xapofx1_5.dll",
    "libvorbis_64.dll", "libvorbisfile_64.dll", "libogg_64.dll",
    "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll", "tbbmalloc.dll",
    "msvcr100.dll", "msvcp100.dll", "msvcr110.dll", "msvcp110.dll", "msvcr120.dll", "msvcp120.dll",
    "msvcrt.dll", "ucrtbase.dll",
    "uplay_r1_loader64.dll", "d3dcompiler_43.dll", "d3dcompiler_47.dll", "d3dx9_43.dll", "d3dx11_43.dll",
    "wtsapi32.dll", "wintrust.dll", "comctl32.dll", "gdiplus.dll", "rpcrt4.dll", "secur32.dll",
    "netapi32.dll", "wininet.dll", "oleacc.dll", "avrt.dll", "powrprof.dll", "dxva2.dll", "pdh.dll",
    "msacm32.dll", "vfw32.dll", "dnsapi.dll", "mpr.dll", "comdlg32.dll", "cfgmgr32.dll", "devobj.dll",
    "ntmarta.dll", "urlmon.dll", "winspool.drv", "shfolder.dll", "imagehlp.dll", "cryptsp.dll",
    "uxtheme.dll", "psapi.dll", "opengl32.dll", "dsound.dll", NULL
};

#define SYNTH_PE_MAX   128
#define SYNTH_PE_SIZE  0x40000u   /* 256 KB: headers + 60 KB stubs (3840 exports) + 192 KB export dir */
#define SYNTH_STUB_RVA 0x01000u
#define SYNTH_EXP_RVA  0x10000u

typedef struct {
    uint8_t  *base;
    uint32_t  n_exp;
    uint64_t *sentinels;
} synth_pe_t;

static synth_pe_t g_synth_pe[SYNTH_PE_MAX];
static pthread_mutex_t g_synth_mu = PTHREAD_MUTEX_INITIALIZER;

static inline void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static inline void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

typedef struct { const char *name; w64_fn fn; } synth_exp_pair_t;
static int synth_exp_cmp(const void *a, const void *b)
{
    return strcmp(((const synth_exp_pair_t *)a)->name, ((const synth_exp_pair_t *)b)->name);
}

static uint64_t ensure_synth_pe(int idx)
{
    if (idx < 0 || idx >= SYNTH_PE_MAX || !g_hostmods[idx]) return 0;
    uint8_t *b = __atomic_load_n(&g_synth_pe[idx].base, __ATOMIC_ACQUIRE);
    if (b) return (uint64_t)(uintptr_t)b;

    pthread_mutex_lock(&g_synth_mu);
    if (g_synth_pe[idx].base) {
        uint64_t r = (uint64_t)(uintptr_t)g_synth_pe[idx].base;
        pthread_mutex_unlock(&g_synth_mu);
        return r;
    }
    const char *dll = g_hostmods[idx];
    uint8_t *mem = mmap(NULL, SYNTH_PE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        pthread_mutex_unlock(&g_synth_mu);
        return 0;
    }
    const char *names[2048];
    w64_fn fns[2048];
    int n = w64_list_exports(dll, names, fns, 2048);
    if (n > 1) {
        synth_exp_pair_t pairs[2048];
        for (int i = 0; i < n; i++) { pairs[i].name = names[i]; pairs[i].fn = fns[i]; }
        qsort(pairs, (size_t)n, sizeof(pairs[0]), synth_exp_cmp);
        for (int i = 0; i < n; i++) { names[i] = pairs[i].name; fns[i] = pairs[i].fn; }
    }
    uint64_t *sents = calloc((size_t)(n > 0 ? n : 1), sizeof(uint64_t));
    int is_ntdll = !strcasecmp(dll, "ntdll.dll");

    /* DOS header */
    put16(mem + 0x00, 0x5A4Du);            /* "MZ" */
    put32(mem + 0x3C, 0x80u);              /* e_lfanew */

    /* NT headers (PE32+) at 0x80 */
    uint8_t *nt = mem + 0x80;
    put32(nt + 0x00, 0x00004550u);         /* "PE\0\0" */
    put16(nt + 0x04, 0x8664u);             /* Machine = AMD64 */
    put16(nt + 0x06, 2);                   /* NumberOfSections */
    put16(nt + 0x14, 0xF0);                /* SizeOfOptionalHeader */
    put16(nt + 0x16, 0x2022u);             /* DLL | EXECUTABLE | LARGE_ADDRESS_AWARE */

    uint8_t *opt = nt + 0x18;
    put16(opt + 0x00, 0x020Bu);            /* Magic = PE32+ */
    put32(opt + 0x10, SYNTH_STUB_RVA);     /* AddressOfEntryPoint */
    put64(opt + 0x18, (uint64_t)(uintptr_t)mem); /* ImageBase */
    put32(opt + 0x20, 0x1000u);            /* SectionAlignment */
    put32(opt + 0x24, 0x0200u);            /* FileAlignment */
    put16(opt + 0x28, 6); put16(opt + 0x2A, 1); /* OS version 6.1 */
    put16(opt + 0x30, 6); put16(opt + 0x32, 1); /* Subsystem version 6.1 */
    put32(opt + 0x38, SYNTH_PE_SIZE);      /* SizeOfImage */
    put32(opt + 0x3C, 0x400u);             /* SizeOfHeaders */
    put16(opt + 0x44, 3);                  /* Subsystem = CUI */
    put32(opt + 0x6C, 16);                 /* NumberOfRvaAndSizes */

    /* Section headers at nt + 0x108 */
    uint8_t *sec = nt + 0x108;
    memcpy(sec + 0, ".text", 5);
    put32(sec + 8, 0xF000u); put32(sec + 12, SYNTH_STUB_RVA);
    put32(sec + 16, 0xF000u); put32(sec + 20, SYNTH_STUB_RVA);
    put32(sec + 36, 0x60000020u);
    sec += 40;
    memcpy(sec + 0, ".rdata", 6);
    put32(sec + 8, 0x30000u); put32(sec + 12, SYNTH_EXP_RVA);
    put32(sec + 16, 0x30000u); put32(sec + 20, SYNTH_EXP_RVA);
    put32(sec + 36, 0x40000040u);

    /* Separate explicit ordinal exports ("#N") from named exports so PE ordinal lookups
     * (e.g. WS2_32.dll #112 = WSASetLastError) land at AddressOfFunctions[N - 1]. */
    int max_ord = 0, n_named = 0;
    for (int i = 0; i < n; i++) {
        if (names[i][0] == '#') {
            int ord = atoi(names[i] + 1);
            if (ord > max_ord && ord < 2048) max_ord = ord;
        } else {
            n_named++;
        }
    }
    int n_funcs = max_ord + n_named;
    if (n_funcs > 3800) n_funcs = 3800;

    /* Export directory at SYNTH_EXP_RVA */
    uint32_t exp_rva = SYNTH_EXP_RVA;
    uint32_t eat_rva = exp_rva + 40;
    uint32_t ent_rva = eat_rva + (uint32_t)n_funcs * 4u;
    uint32_t eot_rva = ent_rva + (uint32_t)n_named * 4u;
    uint32_t str_rva = (eot_rva + (uint32_t)n_named * 2u + 15u) & ~15u;

    uint32_t dll_name_rva = str_rva;
    size_t dll_len = strlen(dll) + 1;
    if (str_rva + dll_len < SYNTH_PE_SIZE) {
        memcpy(mem + str_rva, dll, dll_len);
        str_rva += (uint32_t)dll_len;
    }

    int stub_idx = 0;
    int named_written = 0;
    int is_msvcp = !strncasecmp(dll, "msvcp", 5);
    uint32_t data_rva = 0x34000u; /* 48 KB reserved in .rdata for real data exports (vtables/vbtables/streams) */
    free(sents);
    sents = calloc((size_t)(n > 0 ? n : 1), sizeof(uint64_t));

    /* 1. Place explicit "#N" ordinal exports at EAT[N - 1] */
    for (int i = 0; i < n; i++) {
        if (names[i][0] != '#') continue;
        int ord = atoi(names[i] + 1);
        if (ord <= 0 || ord > n_funcs) continue;
        uint64_t sent = w64_hostfn_named(dll, names[i]);
        if (!sent) sent = w64_hostfn(names[i], fns[i]);
        uint32_t stub_rva = SYNTH_STUB_RVA + (uint32_t)stub_idx * 32u;
        uint8_t *st = mem + stub_rva;
        /* 32-byte clean Win64 function body (27 bytes of relocatable instructions before ret;
         * intercepted by w64_synth_trampoline_sentinel; satisfies x64 inline hook engines). */
        static const uint8_t clean_pro[32] = {
            0x48, 0x89, 0x5C, 0x24, 0x08,       /* mov [rsp+8], rbx */
            0x48, 0x89, 0x6C, 0x24, 0x10,       /* mov [rsp+16], rbp */
            0x48, 0x89, 0x74, 0x24, 0x18,       /* mov [rsp+24], rsi */
            0x57,                               /* push rdi */
            0x48, 0x83, 0xEC, 0x20,             /* sub rsp, 0x20 */
            0x33, 0xC0,                         /* xor eax, eax */
            0x48, 0x83, 0xC4, 0x20,             /* add rsp, 0x20 */
            0x5F,                               /* pop rdi */
            0xC3,                               /* ret */
            0x90, 0x90, 0x90, 0x90
        };
        memcpy(st, clean_pro, 32);
        sents[stub_idx++] = sent;
        put32(mem + eat_rva + (uint32_t)(ord - 1) * 4u, stub_rva);
    }

    /* 2. Place named exports at EAT[max_ord + named_written] */
    for (int i = 0; i < n; i++) {
        if (names[i][0] == '#') continue;
        int eat_slot = max_ord + named_written;
        if (eat_slot >= n_funcs) break;
        size_t nlen = strlen(names[i]) + 1;
        if (str_rva + nlen >= SYNTH_PE_SIZE) break;
        uint64_t sent = w64_hostfn_named(dll, names[i]);
        if (!sent) sent = w64_hostfn(names[i], fns[i]);
        uint32_t exp_target_rva = 0;
        if (!strcmp(names[i], "_HUGE")) {
            data_rva = (data_rva + 15u) & ~15u;
            if (data_rva + 16u <= SYNTH_PE_SIZE) {
                exp_target_rva = data_rva;
                put64(mem + data_rva, 0x7FF0000000000000ull); /* +INFINITY double */
                data_rva += 16;
            }
        } else if (is_msvcp && (!strncmp(names[i], "??_7", 4) || !strncmp(names[i], "??_8", 4) ||
                         !strcmp(names[i], "?_BADOFF@std@@3_JB") || !strcmp(names[i], "?_Fpz@std@@3_JA") ||
                         strstr(names[i], "npos@") || !strncmp(names[i], "?id@", 4) ||
                         !strncmp(names[i], "?cout@", 6) || !strncmp(names[i], "?cerr@", 6) ||
                         !strncmp(names[i], "?clog@", 6) || !strncmp(names[i], "?cin@", 5) ||
                         !strncmp(names[i], "?wcout@", 7) || !strncmp(names[i], "?wcerr@", 7) ||
                         !strncmp(names[i], "?wcin@", 6))) {
            data_rva = (data_rva + 15u) & ~15u;
            if (data_rva + 256u <= SYNTH_PE_SIZE) {
                exp_target_rva = data_rva;
                uint8_t *dp = mem + data_rva;
                if (!strncmp(names[i], "??_8", 4)) {
                    int32_t off = strstr(names[i], "istream") ? 16 : 8;
                    put32(dp + 0, 0); put32(dp + 4, (uint32_t)off);
                    data_rva += 16;
                } else if (!strncmp(names[i], "??_7", 4)) {
                    for (int v = 0; v < 16; v++) put64(dp + v * 8, sent);
                    data_rva += 128;
                } else if (!strcmp(names[i], "?_BADOFF@std@@3_JB") || strstr(names[i], "npos@")) {
                    put64(dp, ~0ull);
                    data_rva += 16;
                } else if (!strncmp(names[i], "?id@", 4)) {
                    static uint64_t next_id = 10;
                    put64(dp, next_id++);
                    data_rva += 16;
                } else if (!strcmp(names[i], "?_Fpz@std@@3_JA")) {
                    put64(dp, 0);
                    data_rva += 16;
                } else {
                    /* Stream object (cout/cerr/cin/...): +0 vbptr -> {0, 16}, +16 vtable */
                    uint64_t vb_va = (uint64_t)(uintptr_t)(dp + 224);
                    uint64_t vt_va = (uint64_t)(uintptr_t)(dp + 128);
                    put32(dp + 224, 0); put32(dp + 228, 16);
                    for (int v = 0; v < 12; v++) put64(dp + 128 + v * 8, sent);
                    put64(dp + 0, vb_va);
                    put64(dp + 16, vt_va);
                    data_rva += 256;
                }
            }
        }
        if (!exp_target_rva) {
            sents[stub_idx] = sent;
            uint32_t stub_rva = SYNTH_STUB_RVA + (uint32_t)stub_idx * 32u;
            uint8_t *st = mem + stub_rva;
            if (is_ntdll && (!strncmp(names[i], "Nt", 2) || !strncmp(names[i], "Zw", 2))) {
                /* Exact Windows x64 ntdll syscall stub bytes (never JIT-executed; intercepted by
                 * w64_synth_trampoline_sentinel): mov r10, rcx; mov eax, ssn; syscall; ret */
                st[0] = 0x4C; st[1] = 0x8B; st[2] = 0xD1;
                st[3] = 0xB8;
                put32(st + 4, (uint32_t)(0x10 + stub_idx));
                st[8] = 0x0F; st[9] = 0x05; st[10] = 0xC3;
                memset(st + 11, 0x90, 21);
            } else {
                static const uint8_t clean_pro[32] = {
                    0x48, 0x89, 0x5C, 0x24, 0x08,
                    0x48, 0x89, 0x6C, 0x24, 0x10,
                    0x48, 0x89, 0x74, 0x24, 0x18,
                    0x57,
                    0x48, 0x83, 0xEC, 0x20,
                    0x33, 0xC0,
                    0x48, 0x83, 0xC4, 0x20,
                    0x5F,
                    0xC3,
                    0x90, 0x90, 0x90, 0x90
                };
                memcpy(st, clean_pro, 32);
            }
            stub_idx++;
            exp_target_rva = stub_rva;
        }

        put32(mem + eat_rva + (uint32_t)eat_slot * 4u, exp_target_rva);
        put32(mem + ent_rva + (uint32_t)named_written * 4u, str_rva);
        put16(mem + eot_rva + (uint32_t)named_written * 2u, (uint16_t)eat_slot);
        memcpy(mem + str_rva, names[i], nlen);
        str_rva += (uint32_t)nlen;
        named_written++;
    }

    uint8_t *ed = mem + exp_rva;
    put32(ed + 12, dll_name_rva);          /* Name */
    put32(ed + 16, 1);                     /* Base = 1 */
    put32(ed + 20, (uint32_t)n_funcs);     /* NumberOfFunctions */
    put32(ed + 24, (uint32_t)named_written); /* NumberOfNames */
    put32(ed + 28, eat_rva);               /* AddressOfFunctions */
    put32(ed + 32, ent_rva);               /* AddressOfNames */
    put32(ed + 36, eot_rva);               /* AddressOfNameOrdinals */

    /* DataDirectory[0] = Export Directory */
    put32(opt + 0x70, exp_rva);
    put32(opt + 0x74, str_rva - exp_rva);

    g_synth_pe[idx].n_exp = (uint32_t)stub_idx;
    g_synth_pe[idx].sentinels = sents;
    __atomic_store_n(&g_synth_pe[idx].base, mem, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_synth_mu);
    return (uint64_t)(uintptr_t)mem;
}

uint64_t w64_synth_trampoline_sentinel(uint64_t pc)
{
    for (int i = 0; i < SYNTH_PE_MAX && g_hostmods[i]; i++) {
        uint8_t *b = __atomic_load_n(&g_synth_pe[i].base, __ATOMIC_ACQUIRE);
        if (!b) continue;
        uint64_t lo = (uint64_t)(uintptr_t)b + SYNTH_STUB_RVA;
        uint64_t hi = lo + (uint64_t)g_synth_pe[i].n_exp * 32u;
        if (pc >= lo && pc < hi && ((pc - lo) & 31u) == 0) {
            return g_synth_pe[i].sentinels[(pc - lo) >> 5];
        }
    }
    return 0;
}

static int mod_index(const char *name)
{
    const char *b = name;
    for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    char n[128];
    snprintf(n, sizeof n, "%s", b);
    for (char *p = n; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (!strchr(n, '.')) strncat(n, ".dll", sizeof n - strlen(n) - 1);
    for (int i = 0; g_hostmods[i]; i++) if (!strcmp(g_hostmods[i], n)) return i;
    return -1;
}
static const char *host_dll(uint64_t h)
{
    for (int i = 0; i < SYNTH_PE_MAX && g_hostmods[i]; i++) {
        uint8_t *b = __atomic_load_n(&g_synth_pe[i].base, __ATOMIC_ACQUIRE);
        if (b && (uint64_t)(uintptr_t)b == h) return g_hostmods[i];
    }
    return NULL;
}
static uint64_t load_library(const char *name)
{
    w64_module_t *m = w64_module_find(name);
    if (m) {
        if (w64_module_attach(m)) { w64_set_last_error(1114 /* ERROR_DLL_INIT_FAILED */); return 0; }
        w64_log("[mod] LoadLibrary %s -> %#llx", name, (unsigned long long)m->base);
        return m->base;
    }
    int i = mod_index(name);
    /* API sets (api-ms-win-core-synch-l1-2-0, ...) are kernel32 for the functions we have */
    const char *bn = name; for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/') bn = p + 1;
    if (i < 0 && (!strncasecmp(bn, "api-ms-win-", 11) || !strncasecmp(bn, "ext-ms-win-", 11))) i = mod_index("kernel32.dll");
    if (w64_trace || i < 0) w64_log("[mod] LoadLibrary %s -> %s", name, i < 0 ? "not available" : "host");
    if (i < 0) { w64_set_last_error(126 /* ERROR_MOD_NOT_FOUND */); return 0; }
    return ensure_synth_pe(i);
}
uint64_t w64_load_library(const char *name) { return load_library(name); }
static void LoadLibraryA_(CPU *c) { RET(load_library(AS(0))); }
static void LoadLibraryW_(CPU *c) { char *u = w16_to_utf8(AW(0), -1); uint64_t h = load_library(u); free(u); RET(h); }
static void LoadLibraryExW_(CPU *c) { char *u = w16_to_utf8(AW(0), -1); uint64_t h = load_library(u); free(u); RET(h); }
static void LoadLibraryExA_(CPU *c) { RET(load_library(AS(0))); }
static void FreeLibrary_(CPU *c) { RET(1); }
static void DisableThreadLibraryCalls_(CPU *c) { w64_module_t *m = w64_module_by_base(A(0)); if (m) m->no_thread_calls = 1; RET(1); }

static uint64_t module_handle(const char *u)
{
    w64_module_t *m = w64_module_find(u);
    if (m) return m->attached || m == &g_mods[0] ? m->base : 0;
    int i = mod_index(u);
    return i >= 0 ? ensure_synth_pe(i) : 0;
}
static void GetModuleHandleW_(CPU *c)
{
    if (!A(0)) RET(w64_image_base);
    char *u = w16_to_utf8(AW(0), -1);
    uint64_t h = module_handle(u);
    if (!h) w64_set_last_error(126);
    free(u);
    RET(h);
}
static void GetModuleHandleA_(CPU *c)
{
    if (!A(0)) RET(w64_image_base);
    uint64_t h = module_handle(AS(0));
    if (w64_trace) w64_log("[mod] GetModuleHandleA(%s) -> %#llx", AS(0), (unsigned long long)h);
    if (!h) w64_set_last_error(126);
    RET(h);
}
static void GetModuleHandleExW_(CPU *c)
{
    uint32_t fl = AU(0);
    uint64_t h = w64_image_base;
    if (fl & 4) {                                   /* GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS */
        w64_module_t *m = w64_module_by_va(A(1));
        h = m ? m->base : 0;
    } else if (A(1)) {
        char *u = w16_to_utf8(AW(1), -1);
        h = module_handle(u);
        free(u);
    }
    if (A(2)) wr64(A(2), h);
    if (!h) w64_set_last_error(126);
    RET(h != 0);
}
static void GetModuleHandleExA_(CPU *c)
{
    uint32_t fl = AU(0);
    uint64_t h = w64_image_base;
    if (fl & 4) { w64_module_t *m = w64_module_by_va(A(1)); h = m ? m->base : 0; }
    else if (A(1)) h = module_handle(AS(1));
    if (A(2)) wr64(A(2), h);
    RET(h != 0);
}
/* C:\Game\<file> for a lifted module (the game directory maps to C:\Game), System32 for the rest */
static void module_path(uint64_t h, char *out, size_t cap)
{
    w64_module_t *m = h ? w64_module_by_base(h) : &g_mods[0];
    if (m) {
        snprintf(out, cap, "C:\\Game\\%s", m->spec->file);
        for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
        return;
    }
    const char *d = host_dll(h);
    snprintf(out, cap, "C:\\Windows\\System32\\%s", d ? d : "unknown.dll");
}
static void GetModuleFileNameW_(CPU *c)
{
    uint32_t cap = AU(2);
    char path[600];
    module_path(A(0), path, sizeof path);
    if (w64_trace) w64_log("[mod] GetModuleFileNameW(h=%#llx cap=%u) -> %s", (unsigned long long)A(0), cap, path);
    int need = utf8_to_w16(path, NULL, 0);
    if (!cap) RET(0);
    utf8_to_w16(path, (uint16_t *)AP(1), (int)cap);
    if ((uint32_t)need > cap) { ((uint16_t *)AP(1))[cap - 1] = 0; w64_set_last_error(122); RET(cap); }
    RET(need - 1);
}
static void GetModuleFileNameA_(CPU *c)
{
    uint32_t cap = AU(2);
    char path[600];
    module_path(A(0), path, sizeof path);
    size_t n = strlen(path);
    if (!cap) RET(0);
    snprintf((char *)AP(1), cap, "%s", path);
    RET(n + 1 > cap ? cap : n);
}

static void GetProcAddress_(CPU *c)
{
    uint64_t h = A(0), nm = A(1);
    w64_module_t *m = w64_module_by_base(h);
    if (m) {
        uint64_t r = w64_module_export(m, (const char *)(uintptr_t)nm);
        if (w64_trace || !r) w64_log("[mod] GetProcAddress(%s, %s) -> %#llx", m->spec->name,
                                     nm < 0x10000 ? "#ord" : (const char *)(uintptr_t)nm, (unsigned long long)r);
        if (!r) w64_set_last_error(127);
        RET(r);
    }
    char ordbuf[16];
    const char *name;
    if (nm < 0x10000) { snprintf(ordbuf, sizeof ordbuf, "#%llu", (unsigned long long)nm); name = ordbuf; }
    else name = (const char *)(uintptr_t)nm;
    const char *dll = host_dll(h);
    uint64_t r = w64_hostfn_named(dll, name);
    if (!r && dll && (!strcmp(dll, "kernelbase.dll") || !strcmp(dll, "ntdll.dll"))) r = w64_hostfn_named("KERNEL32.dll", name);
    if (w64_trace || !r) w64_log("[mod] GetProcAddress(%s, %s) -> %s", dll ? dll : "?", name, r ? "ok" : "NULL");
    if (!r) w64_set_last_error(127);
    RET(r);
}

/* ------------------------------------------------------------------ environment / command line */
static pthread_mutex_t g_env_mu = PTHREAD_MUTEX_INITIALIZER;
static char *g_env[256];
static int g_nenv;
static void env_init(void)
{
    if (g_nenv) return;
    const char *defs[] = {
        "USERPROFILE=C:\\Users\\Player", "APPDATA=C:\\Users\\Player\\AppData\\Roaming",
        "LOCALAPPDATA=C:\\Users\\Player\\AppData\\Local", "TEMP=C:\\Temp", "TMP=C:\\Temp", "USERNAME=Player",
        "COMPUTERNAME=PLUM", "OS=Windows_NT", "SystemRoot=C:\\Windows", "windir=C:\\Windows",
        "PROCESSOR_ARCHITECTURE=AMD64", "NUMBER_OF_PROCESSORS=8", "HOMEDRIVE=C:", "HOMEPATH=\\Users\\Player", NULL
    };
    for (int i = 0; defs[i]; i++) g_env[g_nenv++] = strdup(defs[i]);
    const char *extra = getenv("W64_ENV");        /* "A=1;B=2" */
    if (extra) {
        char *d = strdup(extra), *save = NULL;
        for (char *t = strtok_r(d, ";", &save); t && g_nenv < 255; t = strtok_r(NULL, ";", &save)) g_env[g_nenv++] = strdup(t);
        free(d);
    }
}
static int env_find(const char *name)
{
    size_t n = strlen(name);
    for (int i = 0; i < g_nenv; i++) if (!strncasecmp(g_env[i], name, n) && g_env[i][n] == '=') return i;
    return -1;
}
const char *w64_getenv(const char *name)
{
    pthread_mutex_lock(&g_env_mu);
    env_init();
    int i = env_find(name);
    const char *r = i >= 0 ? strchr(g_env[i], '=') + 1 : NULL;
    pthread_mutex_unlock(&g_env_mu);
    return r;
}
static void env_set(const char *name, const char *val)
{
    pthread_mutex_lock(&g_env_mu);
    env_init();
    int i = env_find(name);
    if (i >= 0) { free(g_env[i]); g_env[i] = g_env[--g_nenv]; }
    if (val && g_nenv < 255) {
        size_t n = strlen(name) + strlen(val) + 2;
        char *e = malloc(n);
        snprintf(e, n, "%s=%s", name, val);
        g_env[g_nenv++] = e;
    }
    pthread_mutex_unlock(&g_env_mu);
}
static void GetEnvironmentVariableA_(CPU *c)
{
    const char *v = w64_getenv(AS(0));
    if (w64_trace) w64_log("[env] %s -> %s", AS(0), v ? v : "(unset)");
    if (!v) { w64_set_last_error(203 /* ERROR_ENVVAR_NOT_FOUND */); RET(0); }
    size_t n = strlen(v);
    if (n + 1 > AU(2)) RET(n + 1);
    memcpy(AP(1), v, n + 1);
    RET(n);
}
static void SetEnvironmentVariableA_(CPU *c) { env_set(AS(0), A(1) ? AS(1) : NULL); RET(1); }
static void SetEnvironmentVariableW_(CPU *c)
{
    char *n = w16_to_utf8(AW(0), -1), *v = A(1) ? w16_to_utf8(AW(1), -1) : NULL;
    env_set(n, v);
    free(n); free(v);
    RET(1);
}
static void GetEnvironmentStringsW_(CPU *c)
{
    pthread_mutex_lock(&g_env_mu);
    env_init();
    size_t tot = 1;
    for (int i = 0; i < g_nenv; i++) tot += (size_t)utf8_to_w16(g_env[i], NULL, 0);
    uint16_t *b = malloc(tot * 2), *p = b;
    for (int i = 0; i < g_nenv; i++) { int n = utf8_to_w16(g_env[i], p, 1 << 20); p += n; }
    *p = 0;
    pthread_mutex_unlock(&g_env_mu);
    RET((uintptr_t)b);
}
static void FreeEnvironmentStringsW_(CPU *c) { free(AP(0)); RET(1); }

static const char *exe_win = "C:\\Game\\AAWX\\Binaries\\Win64\\AAWX-Win64-Shipping.exe";
static char *g_cmdline_a;
static uint16_t *g_cmdline_w;
static void cmdline_init(void)
{
    if (g_cmdline_a) return;
    const char *args = getenv("W64_ARGS");
    if (!args || !*args) args = "-dx11 -nosplash -nomoviestartup";
    size_t n = strlen(exe_win) + (args ? strlen(args) : 0) + 8;
    g_cmdline_a = malloc(n);
    snprintf(g_cmdline_a, n, "\"%s\"%s%s", exe_win, args && *args ? " " : "", args ? args : "");
    g_cmdline_w = utf8_to_w16_dup(g_cmdline_a);
}
static void GetCommandLineA_(CPU *c) { cmdline_init(); RET((uintptr_t)g_cmdline_a); }
static void GetCommandLineW_(CPU *c) { cmdline_init(); RET((uintptr_t)g_cmdline_w); }
static void GetStartupInfoW_(CPU *c) { memset(AP(0), 0, 104); wr32(A(0), 104); RETV(); }

/* ------------------------------------------------------------------ process */
void w64_shutdown(int code);
static void ExitProcess_(CPU *c) { w64_log("[proc] ExitProcess(%d)", AI(0)); w64_backtrace(c); w64_shutdown(AI(0)); }
static void TerminateProcess_(CPU *c) { w64_log("[proc] TerminateProcess(%d)", AI(1)); w64_backtrace(c); w64_shutdown(AI(1)); }
static void GetExitCodeProcess_(CPU *c) { if (A(1)) wr32(A(1), 0); RET(1); }
static void CreateProcessW_(CPU *c) { char *u = A(1) ? w16_to_utf8(AW(1), -1) : strdup(""); w64_log("[proc] CreateProcessW %s (refused)", u); free(u); w64_set_last_error(2); RET(0); }
static void IsDebuggerPresent_(CPU *c) { static int d = -1; if (d < 0) { const char *e = getenv("W64_UE_LOG"); d = !(e && e[0] == '0'); } RET(d ? 1 : 0); }
static void OutputDebugStringA_(CPU *c) { w64_log("[dbg] %s", AS(0)); RETV(); }
static void OutputDebugStringW_(CPU *c) { char *u = w16_to_utf8(AW(0), -1); w64_log("[dbg] %s", u); free(u); RETV(); }
static void SetErrorMode_(CPU *c) { RET(0); }
static void SetUnhandledExceptionFilter_(CPU *c) { RET(0); }
static void UnhandledExceptionFilter_(CPU *c) { RET(1); }
static void AddVectoredExceptionHandler_(CPU *c) { RET(0x1000); }
static void RemoveVectoredExceptionHandler_(CPU *c) { RET(1); }
static void GetLastError_(CPU *c) { RET(w64_get_last_error()); }
static void SetLastError_(CPU *c) { w64_set_last_error(AU(0)); RETV(); }
static void EncodePointer_(CPU *c) { RET(A(0)); }
static void DecodePointer_(CPU *c) { RET(A(0)); }
static void IsWow64Process_(CPU *c) { if (A(1)) wr32(A(1), 0); RET(1); }
static void SetThreadExecutionState_(CPU *c) { RET(0x80000000u); }
static void GetSystemPowerStatus_(CPU *c) { uint8_t *b = AP(0); memset(b, 0, 12); b[0] = 1; b[1] = 8; b[2] = 100; wr32(A(0) + 4, 0xFFFFFFFFu); wr32(A(0) + 8, 0xFFFFFFFFu); RET(1); }
static void SetHandleInformation_(CPU *c) { RET(1); }
static void SetHandleCount_(CPU *c) { RET((uint32_t)A(0)); }
static void CreatePipe_(CPU *c) { w64_set_last_error(5); RET(0); }
static void SetNamedPipeHandleState_(CPU *c) { RET(0); }
static void EnumResourceNamesW_(CPU *c) { RET(0); }

int w64_reported_cpus(void)
{
    static int cached = 0;
    if (cached > 0) return cached;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (online < 1) online = 4;
    if (online > 32) online = 32;
    const char *env = getenv("W64_MAX_CPUS");
    if (env && *env) {
        int v = atoi(env);
        if (v >= 1 && v <= (int)online) {
            cached = v;
            w64_log("[cpu] reporting %d/%ld logical CPUs (W64_MAX_CPUS)", cached, online);
            return cached;
        }
    }
#ifdef __ANDROID__
    /* On heterogeneous big.LITTLE SoCs (e.g. 4x A510 LITTLE + 3x Gold + 1x Prime),
     * reporting all 8 cores causes RE Engine's synchronous per-frame job graph to schedule
     * worker barriers across slow efficiency cores (capacity ~25% of prime), causing millions
     * of context switches and thermal throttling. Count performance cores (>= 50% of max
     * cpu_capacity, fallback >= 70% of max freq); all-big SoCs (e.g. 8 Elite) keep all 8. */
    uint64_t vals[32] = { 0 }, max_v = 0;
    int have = 0;
    for (int i = 0; i < (int)online; i++) {
        char p[128];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpu_capacity", i);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        unsigned long long v = 0;
        if (fscanf(f, "%llu", &v) == 1 && v > 0) { vals[i] = (uint64_t)v; if (v > max_v) max_v = (uint64_t)v; have++; }
        fclose(f);
    }
    int thresh_pct = 50;
    if (have != (int)online || max_v == 0) {
        have = 0; max_v = 0; thresh_pct = 70;
        for (int i = 0; i < (int)online; i++) {
            char p[128];
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            FILE *f = fopen(p, "r");
            if (!f) continue;
            unsigned long long v = 0;
            if (fscanf(f, "%llu", &v) == 1 && v > 0) { vals[i] = (uint64_t)v; if (v > max_v) max_v = (uint64_t)v; have++; }
            fclose(f);
        }
    }
    if (have == (int)online && max_v > 0) {
        int perf = 0;
        for (int i = 0; i < (int)online; i++) {
            if (vals[i] * 100ull >= max_v * (uint64_t)thresh_pct) perf++;
        }
        if (perf >= 4 && perf < (int)online) {
            const char *fe = getenv("W64_FPS_CAP");
            int fcap = (fe && *fe) ? atoi(fe) : 0;
            if (fcap > 0 && fcap <= 30 && perf > 4) perf = 4;
            cached = perf;
            w64_log("[cpu] reporting %d/%ld logical CPUs (big.LITTLE perf cores >=%d%% of %llu, fps=%d)",
                    cached, online, thresh_pct, (unsigned long long)max_v, fcap);
            return cached;
        }
    }
    /* On all-big Oryon/flagship SoCs (e.g. Snapdragon 8 Elite / Gen 5 where all 8 cores exceed 50%
     * capacity), cap reported CPUs to prevent RE Engine from spinning 8 full-clock worker threads
     * and driving sustained thermal throttling: 4 CPUs at 30 FPS, max 6 CPUs at 60 FPS. */
    {
        const char *fe = getenv("W64_FPS_CAP");
        int fcap = (fe && *fe) ? atoi(fe) : 0;
        int cap = (fcap > 0 && fcap <= 30) ? 4 : 6;
        if ((int)online > cap) {
            cached = cap;
            w64_log("[cpu] reporting %d/%ld logical CPUs (mobile thermal cap, fps=%d)", cached, online, fcap);
            return cached;
        }
    }
#endif
    cached = (int)online;
    return cached;
}
static void sysinfo(uint8_t *b)
{
    memset(b, 0, 48);
    uint16_t arch = 9; memcpy(b, &arch, 2);
    uint32_t page = 4096; memcpy(b + 4, &page, 4);
    uint64_t lo = 0x10000, hi = 0x00007FFFFFFEFFFFull; memcpy(b + 8, &lo, 8); memcpy(b + 16, &hi, 8);
    long n = w64_reported_cpus();
    uint64_t mask = (n >= 64) ? ~0ull : ((1ull << n) - 1); memcpy(b + 24, &mask, 8);
    uint32_t np = (uint32_t)n; memcpy(b + 32, &np, 4);
    uint32_t pt = 8664; memcpy(b + 36, &pt, 4);
    uint32_t gran = 65536; memcpy(b + 40, &gran, 4);
    uint16_t lvl = 6; memcpy(b + 44, &lvl, 2);
}
static void GetSystemInfo_(CPU *c) { sysinfo(AP(0)); RETV(); }
static void GetNativeSystemInfo_(CPU *c) { sysinfo(AP(0)); RETV(); }
static void GlobalMemoryStatusEx_(CPU *c)
{
    uint8_t *b = AP(0);
    long pages = sysconf(_SC_PHYS_PAGES), avail = sysconf(_SC_AVPHYS_PAGES), ps = sysconf(_SC_PAGESIZE);
    uint64_t tot = (uint64_t)pages * (uint64_t)ps, av = (uint64_t)avail * (uint64_t)ps;
    uint32_t load = tot ? (uint32_t)(100 - av * 100 / tot) : 50;
    memcpy(b + 4, &load, 4);
    memcpy(b + 8, &tot, 8); memcpy(b + 16, &av, 8);
    memcpy(b + 24, &tot, 8); memcpy(b + 32, &av, 8);
    uint64_t tv = 0x7FFFFFFE0000ull; memcpy(b + 40, &tv, 8); memcpy(b + 48, &tv, 8);
    memset(b + 56, 0, 8);
    RET(1);
}
static void IsProcessorFeaturePresent_(CPU *c)
{
    uint32_t f = AU(0);
    /* SSE, SSE2, CMPXCHG16B(14)? no; NX(12); RDTSC(8); fastfail(23) no: int 29h is not lifted */
    RET(f == 6 || f == 10 || f == 8 || f == 12 || f == 3);
}
static void VerSetConditionMask_(CPU *c)
{
    uint64_t m = A(0);
    uint32_t type = AU(1);
    uint8_t cond = (uint8_t)A(2);
    for (int i = 0; i < 8; i++) if (type & (1u << i)) m |= (uint64_t)(cond & 7) << (i * 3);
    RET(m);
}
static void VerifyVersionInfoW_(CPU *c) { RET(1); }
static void MulDiv_(CPU *c)
{
    int32_t a = AI(0), b = AI(1), d = AI(2);
    if (!d) RET((uint32_t)-1);
    int64_t p = (int64_t)a * b;
    int64_t r = (p >= 0) == (d > 0) ? (p + d / 2) / d : (p - d / 2) / d;
    RET((uint32_t)(int32_t)r);
}

/* ------------------------------------------------------------------ code pages */
static uint32_t acp(void) { return 1252; }
static void GetACP_(CPU *c) { RET(acp()); }
static void GetOEMCP_(CPU *c) { RET(437); }
static void IsValidCodePage_(CPU *c) { uint32_t cp = AU(0); RET(cp == 65001 || cp == 1252 || cp == 437 || cp == 20127 || cp == 28591 || cp == 1200); }
static void GetCPInfo_(CPU *c)
{
    uint32_t cp = AU(0);
    uint8_t *b = AP(1);
    memset(b, 0, 20);
    uint32_t mx = cp == 65001 ? 4 : 1;
    memcpy(b, &mx, 4);
    b[4] = '?';
    RET(1);
}

/* MultiByteToWideChar(cp, flags, src, srclen, dst, dstlen) */
static void MultiByteToWideChar_(CPU *c)
{
    uint32_t cp = AU(0);
    const uint8_t *s = AP(2);
    int32_t n = AI(3), cap = AI(5);
    uint16_t *d = AP(4);
    if (n < 0) n = (int32_t)strlen((const char *)s) + 1;
    if (cp == 0 || cp == 1 || cp == 3) cp = acp();
    int out = 0;
    if (cp == 65001) {
        for (int i = 0; i < n; ) {
            uint32_t u = s[i++];
            if (u >= 0xF0 && i + 2 < n + 0) { u = ((u & 7) << 18) | ((s[i] & 63) << 12) | ((s[i + 1] & 63) << 6) | (s[i + 2] & 63); i += 3; }
            else if (u >= 0xE0 && i + 1 < n + 0) { u = ((u & 15) << 12) | ((s[i] & 63) << 6) | (s[i + 1] & 63); i += 2; }
            else if (u >= 0xC0 && i < n) { u = ((u & 31) << 6) | (s[i] & 63); i += 1; }
            else if (u >= 0x80) u = 0xFFFD;
            if (u >= 0x10000) {
                u -= 0x10000;
                if (cap) { if (out + 2 > cap) { w64_set_last_error(122); RET(0); } d[out] = (uint16_t)(0xD800 + (u >> 10)); d[out + 1] = (uint16_t)(0xDC00 + (u & 0x3FF)); }
                out += 2;
            } else {
                if (cap) { if (out + 1 > cap) { w64_set_last_error(122); RET(0); } d[out] = (uint16_t)u; }
                out++;
            }
        }
    } else {
        for (int i = 0; i < n; i++) {
            if (cap) { if (out + 1 > cap) { w64_set_last_error(122); RET(0); } d[out] = s[i]; }
            out++;
        }
    }
    RET(out);
}

/* WideCharToMultiByte(cp, flags, src, srclen, dst, dstlen, defchar, useddef) */
static void WideCharToMultiByte_(CPU *c)
{
    uint32_t cp = AU(0);
    const uint16_t *s = AP(2);
    int32_t n = AI(3), cap = AI(5);
    uint8_t *d = AP(4);
    if (n < 0) n = (int32_t)w16len(s) + 1;
    if (cp == 0 || cp == 1 || cp == 3) cp = acp();
    if (A(7)) wr32(A(7), 0);
    int out = 0;
    for (int i = 0; i < n; i++) {
        uint32_t u = s[i];
        uint8_t tmp[4]; int k;
        if (cp == 65001) {
            if (u >= 0xD800 && u < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (s[i + 1] - 0xDC00); i++; }
            if (u < 0x80) { tmp[0] = (uint8_t)u; k = 1; }
            else if (u < 0x800) { tmp[0] = (uint8_t)(0xC0 | (u >> 6)); tmp[1] = (uint8_t)(0x80 | (u & 63)); k = 2; }
            else if (u < 0x10000) { tmp[0] = (uint8_t)(0xE0 | (u >> 12)); tmp[1] = (uint8_t)(0x80 | ((u >> 6) & 63)); tmp[2] = (uint8_t)(0x80 | (u & 63)); k = 3; }
            else { tmp[0] = (uint8_t)(0xF0 | (u >> 18)); tmp[1] = (uint8_t)(0x80 | ((u >> 12) & 63)); tmp[2] = (uint8_t)(0x80 | ((u >> 6) & 63)); tmp[3] = (uint8_t)(0x80 | (u & 63)); k = 4; }
        } else {
            if (u > 0xFF) { tmp[0] = '?'; if (A(7)) wr32(A(7), 1); } else tmp[0] = (uint8_t)u;
            k = 1;
        }
        if (cap) { if (out + k > cap) { w64_set_last_error(122); RET(0); } memcpy(d + out, tmp, (size_t)k); }
        out += k;
    }
    RET(out);
}

/* ------------------------------------------------------------------ locale */
static const char *locale_str(uint32_t type)
{
    const char *lang = getenv("W64_LANG");      /* "en", "de", ... */
    if (!lang) lang = "en";
    switch (type & 0xFFFF) {
    case 0x0001: return "0409";                 /* LOCALE_ILANGUAGE */
    case 0x0002: return "English (United States)";
    case 0x0003: return "ENU";
    case 0x0007: return "United States";
    case 0x000B: return "437";                  /* IDEFAULTCODEPAGE */
    case 0x000C: return ",";                    /* SLIST */
    case 0x000E: return ".";                    /* SDECIMAL */
    case 0x000F: return ",";                    /* STHOUSAND */
    case 0x0010: return "3;0";                  /* SGROUPING */
    case 0x0014: return "$";
    case 0x0016: return ".";
    case 0x0017: return ",";
    case 0x0018: return "3;0";
    case 0x0019: return "2";
    case 0x001D: return "/";
    case 0x001E: return ":";
    case 0x001F: return "M/d/yyyy";
    case 0x0020: return "dddd, MMMM d, yyyy";
    case 0x0028: return "AM";
    case 0x0029: return "PM";
    case 0x0059: return lang;                   /* SISO639LANGNAME */
    case 0x005A: return "US";                   /* SISO3166CTRYNAME */
    case 0x005C: return "en-US";                /* SNAME */
    case 0x1001: return "English";
    case 0x1002: return "United States";
    case 0x1004: return "1252";                 /* IDEFAULTANSICODEPAGE */
    case 0x1009: return "1";
    case 0x1014: return ".";
    }
    return "";
}
static int locale_out(uint32_t type, uint64_t buf, int32_t cap, int wide)
{
    if (type & 0x20000000) {                    /* LOCALE_RETURN_NUMBER */
        const char *s = locale_str(type & ~0x20000000u);
        uint32_t v = (uint32_t)strtoul(s, NULL, (type & 0xFFFF) == 1 ? 16 : 10);
        if (cap >= (wide ? 2 : 4)) wr32(buf, v);
        return wide ? 2 : 4;
    }
    const char *s = locale_str(type);
    int need = wide ? utf8_to_w16(s, NULL, 0) : (int)strlen(s) + 1;
    if (!cap) return need;
    if (need > cap) { w64_set_last_error(122); return 0; }
    if (wide) utf8_to_w16(s, (uint16_t *)(uintptr_t)buf, cap); else memcpy((void *)(uintptr_t)buf, s, (size_t)need);
    return need;
}
static void GetLocaleInfoW_(CPU *c) { RET(locale_out(AU(1), A(2), AI(3), 1)); }
static void GetLocaleInfoA_(CPU *c) { RET(locale_out(AU(1), A(2), AI(3), 0)); }
static void GetLocaleInfoEx_(CPU *c) { RET(locale_out(AU(1), A(2), AI(3), 1)); }
static void GetUserDefaultLCID_(CPU *c) { RET(0x409); }
static void IsValidLocale_(CPU *c) { RET(1); }
static void EnumSystemLocalesW_(CPU *c) { RET(1); }

static int cls_w(uint16_t ch)
{
    int t = 0x200;
    if (ch < 128) {
        if (isupper(ch)) t |= 0x101;
        if (islower(ch)) t |= 0x102;
        if (isdigit(ch)) t |= 0x4;
        if (isspace(ch)) t |= 0x8;
        if (ispunct(ch)) t |= 0x10;
        if (iscntrl(ch)) t |= 0x20;
        if (ch == ' ' || ch == '\t') t |= 0x40;
        if (isxdigit(ch)) t |= 0x80;
    } else if (ch >= 0xC0 && ch != 0xD7 && ch != 0xF7 && ch <= 0x24F) {
        t |= 0x100 | (ch < 0xDF ? 1 : 2);
    } else if (ch == 0xA0) t |= 0x48;
    else if (ch < 0xC0 && ch >= 0x80) t |= ch < 0xA0 ? 0x20 : 0x10;
    else t |= 0x100;
    return t;
}
static void GetStringTypeW_(CPU *c)
{
    const uint16_t *s = AP(1);
    int32_t n = AI(2);
    uint16_t *o = AP(3);
    if (n < 0) n = (int32_t)w16len(s) + 1;
    for (int i = 0; i < n; i++) o[i] = AU(0) == 1 ? (uint16_t)cls_w(s[i]) : 0;
    RET(1);
}
static uint16_t wlower(uint16_t ch) { if (ch < 128) return (uint16_t)tolower(ch); if (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) return ch + 32; return (uint16_t)towlower(ch); }
static uint16_t wupper(uint16_t ch) { if (ch < 128) return (uint16_t)toupper(ch); if (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7) return ch - 32; return (uint16_t)towupper(ch); }
static int lcmap(uint32_t fl, const uint16_t *s, int32_t n, uint64_t dst, int32_t cap)
{
    if (n < 0) n = (int32_t)w16len(s) + 1;
    if (fl & 0x400) {                           /* LCMAP_SORTKEY: bytes */
        int need = n * 2 + 1;
        if (!cap) return need;
        uint8_t *d = (uint8_t *)(uintptr_t)dst;
        int k = 0;
        for (int i = 0; i < n && k + 2 < cap; i++) { uint16_t ch = (fl & 1) ? wlower(s[i]) : s[i]; d[k++] = (uint8_t)(ch >> 8); d[k++] = (uint8_t)ch; }
        d[k++] = 0;
        return k;
    }
    if (!cap) return n;
    if (cap < n) { w64_set_last_error(122); return 0; }
    uint16_t *d = (uint16_t *)(uintptr_t)dst;
    for (int i = 0; i < n; i++) d[i] = (fl & 0x100) ? wlower(s[i]) : (fl & 0x200) ? wupper(s[i]) : s[i];
    return n;
}
static void LCMapStringEx_(CPU *c) { RET(lcmap(AU(1), AP(2), AI(3), A(4), AI(5))); }
static void LCMapStringW_(CPU *c) { RET(lcmap(AU(1), AP(2), AI(3), A(4), AI(5))); }
static int cmpw(uint32_t fl, const uint16_t *a, int32_t na, const uint16_t *b, int32_t nb)
{
    if (na < 0) na = (int32_t)w16len(a);
    if (nb < 0) nb = (int32_t)w16len(b);
    for (int i = 0; i < na && i < nb; i++) {
        uint16_t x = a[i], y = b[i];
        if (fl & 1) { x = wlower(x); y = wlower(y); }
        if (x != y) return x < y ? 1 : 3;
    }
    return na == nb ? 2 : na < nb ? 1 : 3;
}
static void CompareStringEx_(CPU *c) { RET(cmpw(AU(1), AP(2), AI(3), AP(4), AI(5))); }
static void CompareStringW_(CPU *c) { RET(cmpw(AU(1), AP(2), AI(3), AP(4), AI(5))); }
static void CompareStringA_(CPU *c)
{
    const char *a = AS(2), *b = AS(4);
    int32_t na = AI(3), nb = AI(5);
    if (na < 0) na = (int32_t)strlen(a);
    if (nb < 0) nb = (int32_t)strlen(b);
    int r = (AU(1) & 1) ? strncasecmp(a, b, (size_t)(na < nb ? na : nb)) : strncmp(a, b, (size_t)(na < nb ? na : nb));
    if (!r) r = na - nb;
    RET(r < 0 ? 1 : r > 0 ? 3 : 2);
}
static void GetDateFormatW_(CPU *c)
{
    char b[64];
    uint16_t *st = AP(2);
    if (st) snprintf(b, sizeof b, "%u/%u/%u", st[1], st[3], st[0]);
    else { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); snprintf(b, sizeof b, "%d/%d/%d", tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900); }
    int need = utf8_to_w16(b, NULL, 0);
    if (!AI(5)) RET(need);
    utf8_to_w16(b, (uint16_t *)AP(4), AI(5));
    RET(need);
}
static void GetTimeFormatW_(CPU *c)
{
    char b[64];
    uint16_t *st = AP(2);
    if (st) snprintf(b, sizeof b, "%02u:%02u:%02u", st[4], st[5], st[6]);
    else { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); snprintf(b, sizeof b, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec); }
    int need = utf8_to_w16(b, NULL, 0);
    if (!AI(5)) RET(need);
    utf8_to_w16(b, (uint16_t *)AP(4), AI(5));
    RET(need);
}

/* FormatMessage: a generic text; FORMAT_MESSAGE_ALLOCATE_BUFFER allocates with the heap */
static void format_message(CPU *c, int wide)
{
    uint32_t fl = AU(0), id = AU(2);
    char msg[64];
    snprintf(msg, sizeof msg, "Error %u\r\n", id);
    uint64_t buf = A(4);
    uint32_t cap = AU(5);
    if (fl & 0x100) {
        size_t n = wide ? (size_t)utf8_to_w16(msg, NULL, 0) * 2 : strlen(msg) + 1;
        void *p = w64_local_alloc(n);
        if (wide) utf8_to_w16(msg, p, (int)n / 2); else memcpy(p, msg, n);
        wr64(buf, (uint64_t)(uintptr_t)p);
        RET(wide ? (uint64_t)(n / 2 - 1) : (uint64_t)(n - 1));
    }
    if (wide) { int need = utf8_to_w16(msg, NULL, 0); if ((uint32_t)need > cap) RET(0); utf8_to_w16(msg, (uint16_t *)(uintptr_t)buf, (int)cap); RET(need - 1); }
    if (strlen(msg) + 1 > cap) RET(0);
    memcpy((void *)(uintptr_t)buf, msg, strlen(msg) + 1);
    RET(strlen(msg));
}
static void FormatMessageW_(CPU *c) { format_message(c, 1); }
static void FormatMessageA_(CPU *c) { format_message(c, 0); }

/* ------------------------------------------------------------------ exceptions */
/* What the game throws (IL2CPP raises every C# exception as a C++ throw of an
 * Il2CppExceptionWrapper whose first field is the managed exception): the first 25 throws and
 * then every 500th go to the log with class name and message. Reads are checked
 * (process_vm_readv), a C++ exception of another kind just shows no name. */
static int safe_rd(uint64_t a, void *out, size_t n)
{
    if (a < 0x10000) return 0;
    struct iovec l = { out, n }, r = { (void *)(uintptr_t)a, n };
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static void exc_log(uint64_t obj, uint64_t ret)
{
    static unsigned long n;
    unsigned long k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if (k > 25 && k % 500) return;
    uint64_t ex = 0, klass = 0, np = 0, nsp = 0, msg = 0;
    char name[96] = "?", ns[96] = "", m[160] = "";
    if (safe_rd(obj, &ex, 8) && safe_rd(ex, &klass, 8) && safe_rd(klass + 0x10, &np, 8) && safe_rd(klass + 0x18, &nsp, 8)) {
        if (!safe_rd(np, name, sizeof name - 1)) snprintf(name, sizeof name, "?");
        if (!safe_rd(nsp, ns, sizeof ns - 1)) ns[0] = 0;
        name[sizeof name - 1] = 0; ns[sizeof ns - 1] = 0;
        int32_t len = 0;
        if (safe_rd(ex + 0x18, &msg, 8) && msg && safe_rd(msg + 0x10, &len, 4) && len > 0) {
            uint16_t w[150]; int l = len < 150 ? len : 150;
            if (safe_rd(msg + 0x14, w, (size_t)l * 2)) { for (int i = 0; i < l; i++) m[i] = w[i] < 128 ? (char)w[i] : '?'; m[l < 159 ? l : 159] = 0; }
        }
    }
    w64_log("[exc] throw #%lu %s%s%s from %#llx: %s", k, ns, ns[0] ? "." : "", name, (unsigned long long)ret, m);
}
static void RaiseException_(CPU *c)
{
    uint32_t code = AU(0), nargs = AU(2);
    uint64_t args = A(3);
    uint64_t ret = rd64(c->rsp);
    if (code == 0xE06D7363u && nargs >= 3) {
        uint64_t obj = rd64(args + 8), ti = rd64(args + 16);
        exc_log(obj, ret);
        c->rsp += 8;                              /* consume the return address like a ret */
        if (es3_eh_throw(c, ret, obj, ti)) return; /* never returns when caught */
        c->rsp -= 8;
        w64_fatal(c, "uncaught C++ exception (throw info %#llx)", (unsigned long long)ti);
    }
    if (code == 0x406D1388u) RETV();             /* MS_VC_EXCEPTION: SetThreadName */
    w64_log("[exc] RaiseException %#x flags %#x from %#llx", code, AU(1), (unsigned long long)ret);
    if (AU(1) & 1) w64_fatal(c, "non-continuable exception %#x", code);
    RETV();
}
static void RtlCaptureContext_(CPU *c)
{
    uint8_t *ctx = AP(0);
    memset(ctx, 0, 0x4D0);
    uint64_t *g = (uint64_t *)(ctx + 0x78);       /* Rax.. in CONTEXT order: rax rcx rdx rbx rsp rbp rsi rdi r8-r15 */
    uint64_t regs[16] = { c->rax, c->rcx, c->rdx, c->rbx, c->rsp + 8, c->rbp, c->rsi, c->rdi,
                          c->r8, c->r9, c->r10, c->r11, c->r12, c->r13, c->r14, c->r15 };
    memcpy(g, regs, sizeof regs);
    uint64_t rip = rd64(c->rsp);
    memcpy(ctx + 0xF8, &rip, 8);
    uint32_t flags = 0x10000B; memcpy(ctx + 0x30, &flags, 4);
    RETV();
}
static void RtlLookupFunctionEntry_(CPU *c)
{
    uint64_t pc = A(0);
    if (A(1)) wr64(A(1), 0);
    w64_module_t *mod = w64_module_by_va(pc);
    if (!mod || !mod->pdata_rva) RET(0);
    uint64_t tab = mod->base + mod->pdata_rva;
    uint32_t n = mod->pdata_size / 12, rva = (uint32_t)(pc - mod->base);
    int lo = 0, hi = (int)n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        uint64_t e = tab + 12 * (uint64_t)m;
        if (rva < rd32(e)) hi = m - 1;
        else if (rva >= rd32(e + 4)) lo = m + 1;
        else { if (A(1)) wr64(A(1), mod->base); RET(e); }
    }
    RET(0);
}
static void RtlVirtualUnwind_(CPU *c) { w64_log("[exc] RtlVirtualUnwind (stack walk) - not supported"); RET(0); }
static void RtlUnwind_(CPU *c) { w64_fatal(c, "RtlUnwind"); }
static void RtlUnwindEx_(CPU *c) { w64_fatal(c, "RtlUnwindEx"); }
static void RtlPcToFileHeader_(CPU *c)
{
    uint64_t pc = A(0);
    w64_module_t *mod = w64_module_by_va(pc);
    uint64_t b = mod ? mod->base : 0;
    if (A(1)) wr64(A(1), b);
    RET(b);
}
static void RtlCaptureStackBackTrace_(CPU *c) { RET(0); }

/* ---- ntdll.dll core NT / VMProtect APIs ---- */
static void NtProtectVirtualMemory_(CPU *c)
{
    /* NTSTATUS (HANDLE Process, PVOID *BaseAddress, PSIZE_T NumberOfBytes, ULONG NewProtect, PULONG OldProtect) */
    uint64_t old_prot_ptr = A(4);
    if (old_prot_ptr) wr32(old_prot_ptr, 0x40 /* PAGE_EXECUTE_READWRITE */);
    RET(0); /* STATUS_SUCCESS */
}
static void NtAllocateVirtualMemory_(CPU *c)
{
    uint64_t base_ptr = A(1), size_ptr = A(3);
    uint64_t req_addr = base_ptr ? rd64(base_ptr) : 0;
    uint64_t req_size = size_ptr ? rd64(size_ptr) : 0;
    uint64_t size = (req_size + 0xFFFull) & ~0xFFFull;
    if (!size) size = 0x1000;
    void *p = NULL;
    if (req_addr) {
        p = (void *)(uintptr_t)(req_addr & ~0xFFFull);
    } else {
        const uint64_t G = 0x10000;
        uint8_t *q = mmap(NULL, (size_t)(size + G), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (q == MAP_FAILED) RET(0xC0000017u /* STATUS_NO_MEMORY */);
        uint8_t *a = (uint8_t *)(((uintptr_t)q + G - 1) & ~(uintptr_t)(G - 1));
        if (a > q) munmap(q, (size_t)(a - q));
        if (a + size < q + size + G) munmap(a + size, (size_t)(q + size + G - (a + size)));
        p = a;
    }
    if (base_ptr) wr64(base_ptr, (uint64_t)(uintptr_t)p);
    if (size_ptr) wr64(size_ptr, size);
    RET(0);
}
static void NtFreeVirtualMemory_(CPU *c) { RET(0); }
static void NtQueryVirtualMemory_(CPU *c)
{
    uint64_t addr = A(1) & ~0xFFFull;
    uint32_t cls = AU(2);
    uint8_t *buf = AP(3);
    uint64_t len = A(4), ret_len = A(5);
    if (cls == 0 && buf && len >= 48) {
        memset(buf, 0, 48);
        w64_module_t *m = w64_module_by_va(addr);
        uint64_t base = m ? m->base : addr;
        uint64_t sz = m ? (m->base + m->size - addr) : 0x10000u;
        uint32_t type = m ? 0x1000000u : 0x20000u;
        memcpy(buf + 0, &addr, 8);
        memcpy(buf + 8, &base, 8);
        uint32_t aprot = 0x40, state = 0x1000, prot = 0x40;
        memcpy(buf + 16, &aprot, 4);
        memcpy(buf + 24, &sz, 8);
        memcpy(buf + 32, &state, 4);
        memcpy(buf + 36, &prot, 4);
        memcpy(buf + 40, &type, 4);
        if (ret_len) wr64(ret_len, 48);
        RET(0);
    }
    if (ret_len) wr64(ret_len, 0);
    RET(0);
}
static void NtQueryInformationProcess_(CPU *c)
{
    uint32_t cls = AU(1);
    uint8_t *buf = AP(2);
    uint32_t len = AU(3);
    uint64_t ret_len = A(4);
    if (w64_trace) w64_log("[nt] NtQueryInformationProcess(h=%#llx cls=%u len=%u)", (unsigned long long)A(0), cls, len);
    if (cls == 30 /* ProcessDebugObjectHandle */) {
        if (w64_trace) w64_log("[nt]   cls=30 buf=%p old=%#llx ret_len=%#llx", (void *)buf, buf ? (unsigned long long)rd64(A(2)) : 0ull, (unsigned long long)ret_len);
        if (buf && len >= 8) wr64(A(2), 0);
        if (ret_len) wr32(ret_len, 8);
        RET(0xC0000353u /* STATUS_PORT_NOT_SET */);
    }
    if (buf && len) memset(buf, 0, len);
    if (cls == 0 /* ProcessBasicInformation */ && buf && len >= 48) {
        uint64_t peb = w64_teb ? rd64((uint64_t)(uintptr_t)w64_teb + 0x60) : 0;
        uint64_t pid = 1000;
        memcpy(buf + 8, &peb, 8);
        memcpy(buf + 32, &pid, 8);
        if (ret_len) wr32(ret_len, 48);
    } else if (cls == 7 /* ProcessDebugPort */) {
        if (ret_len) wr32(ret_len, 8);
    } else if (cls == 31 /* ProcessDebugFlags */ && buf && len >= 4) {
        uint32_t no_dbg = 1;
        memcpy(buf, &no_dbg, 4);
        if (ret_len) wr32(ret_len, 4);
    } else if (cls == 26 /* ProcessWow64Information */) {
        if (ret_len) wr32(ret_len, 8);
    } else if (ret_len) {
        wr32(ret_len, len);
    }
    RET(0);
}
static void NtSetInformationThread_(CPU *c)
{
    if (w64_trace) w64_log("[nt] NtSetInformationThread(h=%#llx cls=%u len=%u)", (unsigned long long)A(0), AU(1), AU(3));
    RET(0);
}
static void NtQuerySystemInformation_(CPU *c)
{
    uint32_t cls = AU(0);
    uint8_t *buf = AP(1);
    uint32_t len = AU(2);
    uint64_t ret_len = A(3);
    if (w64_trace) w64_log("[nt] NtQuerySystemInformation(cls=%u buf=%p len=%u)", cls, (void *)buf, len);
    if (cls == 11 /* SystemModuleInformation */) {
        const uint32_t need = 8 + 296;
        if (ret_len) wr32(ret_len, need);
        if (!buf || len < need) RET(0xC0000004u /* STATUS_INFO_LENGTH_MISMATCH */);
        memset(buf, 0, need);
        uint32_t nmod = 1;
        memcpy(buf + 0, &nmod, 4);
        uint8_t *m0 = buf + 8;
        uint64_t kbase = 0xFFFFF80002600000ull;
        uint32_t ksz = 0x5E0000u, kfl = 0x88004000u;
        uint16_t lc = 1, foff = 21;
        memcpy(m0 + 0x08, &kbase, 8);
        memcpy(m0 + 0x10, &kbase, 8);
        memcpy(m0 + 0x18, &ksz, 4);
        memcpy(m0 + 0x1C, &kfl, 4);
        memcpy(m0 + 0x24, &lc, 2);
        memcpy(m0 + 0x26, &foff, 2);
        strcpy((char *)(m0 + 0x28), "\\SystemRoot\\system32\\ntoskrnl.exe");
        RET(0);
    }
    if (buf && len) memset(buf, 0, len);
    if (cls == 35 /* SystemKernelDebuggerInformation */ && buf && len >= 2) {
        buf[0] = 0; /* KernelDebuggerEnabled = FALSE */
        buf[1] = 1; /* KernelDebuggerNotPresent = TRUE */
        if (ret_len) wr32(ret_len, 2);
        RET(0);
    }
    if (cls == 103 /* SystemCodeIntegrityInformation */ && buf && len >= 8) {
        uint32_t sz = 8, opt = 1;
        memcpy(buf, &sz, 4); memcpy(buf + 4, &opt, 4);
        if (ret_len) wr32(ret_len, 8);
        RET(0);
    }
    if (ret_len) wr32(ret_len, 0);
    RET(0);
}
static void NtDelayExecution_(CPU *c) { RET(0); }
static void NtFlushInstructionCache_(CPU *c) { RET(0); }
static void NtYieldExecution_(CPU *c) { sched_yield(); RET(0); }
static void NtQueryPerformanceCounter_(CPU *c)
{
    uint64_t now = w64_now_ns() / 100ull; /* 10 MHz ticks */
    if (A(0)) wr64(A(0), now);
    if (A(1)) wr64(A(1), 10000000ull);
    RET(0);
}
static void RtlAddFunctionTable_(CPU *c) { RET(1); }
static void RtlDeleteFunctionTable_(CPU *c) { RET(1); }
static void RtlInitUnicodeString_(CPU *c)
{
    uint64_t us = A(0), src = A(1);
    if (us) {
        uint16_t len = src ? (uint16_t)(w16len((const uint16_t *)(uintptr_t)src) * 2) : 0;
        wr16(us + 0, len);
        wr16(us + 2, src ? (uint16_t)(len + 2) : 0);
        wr64(us + 8, src);
    }
    RET(0);
}
static void LdrLoadDll_(CPU *c)
{
    /* NTSTATUS (PWSTR PathToFile, ULONG Flags, PUNICODE_STRING ModuleFileName, PHANDLE ModuleHandle) */
    uint64_t us = A(2), out_h = A(3);
    if (!us) RET(0xC0000135u);
    uint16_t byte_len = rd16(us + 0);
    uint64_t buf = rd64(us + 8);
    char *u = buf ? w16_to_utf8((const uint16_t *)(uintptr_t)buf, byte_len / 2) : NULL;
    uint64_t h = u ? load_library(u) : 0;
    free(u);
    if (out_h) wr64(out_h, h);
    RET(h ? 0 : 0xC0000135u);
}
static void LdrGetProcedureAddress_(CPU *c)
{
    /* NTSTATUS (PVOID DllHandle, PANSI_STRING ProcedureName, ULONG ProcedureNumber, PVOID *ProcedureAddress) */
    uint64_t h = A(0), as = A(1), out_fn = A(3);
    uint32_t ord = AU(2);
    uint64_t r = 0;
    char nm[256];
    if (as) {
        uint16_t blen = rd16(as + 0);
        uint64_t buf = rd64(as + 8);
        if (blen >= sizeof nm) blen = sizeof nm - 1;
        if (buf) memcpy(nm, (const void *)(uintptr_t)buf, blen);
        nm[blen] = 0;
    } else {
        snprintf(nm, sizeof nm, "#%u", ord);
    }
    w64_module_t *m = w64_module_by_base(h);
    if (m) {
        r = w64_module_export(m, as ? nm : (const char *)(uintptr_t)ord);
    } else {
        const char *dll = host_dll(h);
        r = w64_hostfn_named(dll, nm);
        if (!r && dll && (!strcmp(dll, "kernelbase.dll") || !strcmp(dll, "ntdll.dll")))
            r = w64_hostfn_named("KERNEL32.dll", nm);
    }
    if (out_fn) wr64(out_fn, r);
    RET(r ? 0 : 0xC0000139u);
}

static void LdrFindResource_U_(CPU *c) { RET(0xC000008Au /* STATUS_RESOURCE_NAME_NOT_FOUND */); }
static void LdrAccessResource_(CPU *c) { RET(0xC000008Au); }
static void LdrUnloadDll_(CPU *c) { RET(0); }
static void LdrGetDllHandle_(CPU *c)
{
    uint64_t us = A(2), out_h = A(3);
    uint64_t h = 0;
    if (us) {
        uint16_t byte_len = rd16(us + 0);
        uint64_t buf = rd64(us + 8);
        char *u = buf ? w16_to_utf8((const uint16_t *)(uintptr_t)buf, byte_len / 2) : NULL;
        if (u) { h = module_handle(u); free(u); }
    }
    if (out_h) wr64(out_h, h);
    RET(h ? 0 : 0xC0000135u);
}

static const w64_export_t k32_misc_exports[] = {
    { "ntdll.dll", "NtProtectVirtualMemory", NtProtectVirtualMemory_ },
    { "ntdll.dll", "ZwProtectVirtualMemory", NtProtectVirtualMemory_ },
    { "ntdll.dll", "NtAllocateVirtualMemory", NtAllocateVirtualMemory_ },
    { "ntdll.dll", "ZwAllocateVirtualMemory", NtAllocateVirtualMemory_ },
    { "ntdll.dll", "NtFreeVirtualMemory", NtFreeVirtualMemory_ },
    { "ntdll.dll", "ZwFreeVirtualMemory", NtFreeVirtualMemory_ },
    { "ntdll.dll", "NtQueryVirtualMemory", NtQueryVirtualMemory_ },
    { "ntdll.dll", "ZwQueryVirtualMemory", NtQueryVirtualMemory_ },
    { "ntdll.dll", "NtQueryInformationProcess", NtQueryInformationProcess_ },
    { "ntdll.dll", "ZwQueryInformationProcess", NtQueryInformationProcess_ },
    { "ntdll.dll", "NtSetInformationThread", NtSetInformationThread_ },
    { "ntdll.dll", "ZwSetInformationThread", NtSetInformationThread_ },
    { "ntdll.dll", "NtQuerySystemInformation", NtQuerySystemInformation_ },
    { "ntdll.dll", "ZwQuerySystemInformation", NtQuerySystemInformation_ },
    { "ntdll.dll", "NtDelayExecution", NtDelayExecution_ },
    { "ntdll.dll", "ZwDelayExecution", NtDelayExecution_ },
    { "ntdll.dll", "NtFlushInstructionCache", NtFlushInstructionCache_ },
    { "ntdll.dll", "ZwFlushInstructionCache", NtFlushInstructionCache_ },
    { "ntdll.dll", "NtYieldExecution", NtYieldExecution_ },
    { "ntdll.dll", "ZwYieldExecution", NtYieldExecution_ },
    { "ntdll.dll", "NtQueryPerformanceCounter", NtQueryPerformanceCounter_ },
    { "ntdll.dll", "ZwQueryPerformanceCounter", NtQueryPerformanceCounter_ },
    { "ntdll.dll", "RtlAddFunctionTable", RtlAddFunctionTable_ },
    { "ntdll.dll", "RtlDeleteFunctionTable", RtlDeleteFunctionTable_ },
    { "ntdll.dll", "RtlAddVectoredExceptionHandler", AddVectoredExceptionHandler_ },
    { "ntdll.dll", "RtlRemoveVectoredExceptionHandler", RemoveVectoredExceptionHandler_ },
    { "ntdll.dll", "RtlCaptureContext", RtlCaptureContext_ },
    { "ntdll.dll", "RtlLookupFunctionEntry", RtlLookupFunctionEntry_ },
    { "ntdll.dll", "RtlVirtualUnwind", RtlVirtualUnwind_ },
    { "ntdll.dll", "RtlUnwind", RtlUnwind_ },
    { "ntdll.dll", "RtlUnwindEx", RtlUnwindEx_ },
    { "ntdll.dll", "RtlPcToFileHeader", RtlPcToFileHeader_ },
    { "ntdll.dll", "RtlCaptureStackBackTrace", RtlCaptureStackBackTrace_ },
    { "ntdll.dll", "RtlInitUnicodeString", RtlInitUnicodeString_ },
    { "ntdll.dll", "LdrLoadDll", LdrLoadDll_ },
    { "ntdll.dll", "LdrUnloadDll", LdrUnloadDll_ },
    { "ntdll.dll", "LdrGetDllHandle", LdrGetDllHandle_ },
    { "ntdll.dll", "LdrGetProcedureAddress", LdrGetProcedureAddress_ },
    { "ntdll.dll", "LdrFindResource_U", LdrFindResource_U_ },
    { "ntdll.dll", "LdrFindResourceDirectory_U", LdrFindResource_U_ },
    { "ntdll.dll", "LdrAccessResource", LdrAccessResource_ },
    { "KERNEL32.dll", "RtlAddFunctionTable", RtlAddFunctionTable_ },
    { "KERNEL32.dll", "RtlDeleteFunctionTable", RtlDeleteFunctionTable_ },
    { "KERNEL32.dll", "LoadLibraryA", LoadLibraryA_ },
    { "KERNEL32.dll", "LoadLibraryW", LoadLibraryW_ },
    { "KERNEL32.dll", "LoadLibraryExW", LoadLibraryExW_ },
    { "KERNEL32.dll", "FreeLibrary", FreeLibrary_ },
    { "KERNEL32.dll", "GetModuleHandleW", GetModuleHandleW_ },
    { "KERNEL32.dll", "GetModuleHandleExW", GetModuleHandleExW_ },
    { "KERNEL32.dll", "GetModuleHandleA", GetModuleHandleA_ },
    { "KERNEL32.dll", "GetModuleHandleExA", GetModuleHandleExA_ },
    { "KERNEL32.dll", "LoadLibraryExA", LoadLibraryExA_ },
    { "KERNEL32.dll", "DisableThreadLibraryCalls", DisableThreadLibraryCalls_ },
    { "KERNEL32.dll", "GetModuleFileNameW", GetModuleFileNameW_ },
    { "KERNEL32.dll", "GetModuleFileNameA", GetModuleFileNameA_ },
    { "KERNEL32.dll", "GetProcAddress", GetProcAddress_ },
    { "KERNEL32.dll", "GetEnvironmentVariableA", GetEnvironmentVariableA_ },
    { "KERNEL32.dll", "SetEnvironmentVariableA", SetEnvironmentVariableA_ },
    { "KERNEL32.dll", "SetEnvironmentVariableW", SetEnvironmentVariableW_ },
    { "KERNEL32.dll", "GetEnvironmentStringsW", GetEnvironmentStringsW_ },
    { "KERNEL32.dll", "FreeEnvironmentStringsW", FreeEnvironmentStringsW_ },
    { "KERNEL32.dll", "GetCommandLineA", GetCommandLineA_ },
    { "KERNEL32.dll", "GetCommandLineW", GetCommandLineW_ },
    { "KERNEL32.dll", "GetStartupInfoW", GetStartupInfoW_ },
    { "KERNEL32.dll", "ExitProcess", ExitProcess_ },
    { "KERNEL32.dll", "TerminateProcess", TerminateProcess_ },
    { "KERNEL32.dll", "GetExitCodeProcess", GetExitCodeProcess_ },
    { "KERNEL32.dll", "CreateProcessW", CreateProcessW_ },
    { "KERNEL32.dll", "IsDebuggerPresent", IsDebuggerPresent_ },
    { "KERNEL32.dll", "OutputDebugStringA", OutputDebugStringA_ },
    { "KERNEL32.dll", "OutputDebugStringW", OutputDebugStringW_ },
    { "KERNEL32.dll", "SetErrorMode", SetErrorMode_ },
    { "KERNEL32.dll", "SetUnhandledExceptionFilter", SetUnhandledExceptionFilter_ },
    { "KERNEL32.dll", "UnhandledExceptionFilter", UnhandledExceptionFilter_ },
    { "KERNEL32.dll", "AddVectoredExceptionHandler", AddVectoredExceptionHandler_ },
    { "KERNEL32.dll", "RemoveVectoredExceptionHandler", RemoveVectoredExceptionHandler_ },
    { "KERNEL32.dll", "GetLastError", GetLastError_ },
    { "KERNEL32.dll", "SetLastError", SetLastError_ },
    { "KERNEL32.dll", "EncodePointer", EncodePointer_ },
    { "KERNEL32.dll", "DecodePointer", DecodePointer_ },
    { "KERNEL32.dll", "IsWow64Process", IsWow64Process_ },
    { "KERNEL32.dll", "SetThreadExecutionState", SetThreadExecutionState_ },
    { "KERNEL32.dll", "GetSystemPowerStatus", GetSystemPowerStatus_ },
    { "KERNEL32.dll", "SetHandleInformation", SetHandleInformation_ },
    { "KERNEL32.dll", "SetHandleCount", SetHandleCount_ },
    { "KERNEL32.dll", "CreatePipe", CreatePipe_ },
    { "KERNEL32.dll", "SetNamedPipeHandleState", SetNamedPipeHandleState_ },
    { "KERNEL32.dll", "EnumResourceNamesW", EnumResourceNamesW_ },
    { "KERNEL32.dll", "GetSystemInfo", GetSystemInfo_ },
    { "KERNEL32.dll", "GetNativeSystemInfo", GetNativeSystemInfo_ },
    { "KERNEL32.dll", "GlobalMemoryStatusEx", GlobalMemoryStatusEx_ },
    { "KERNEL32.dll", "IsProcessorFeaturePresent", IsProcessorFeaturePresent_ },
    { "KERNEL32.dll", "VerSetConditionMask", VerSetConditionMask_ },
    { "KERNEL32.dll", "VerifyVersionInfoW", VerifyVersionInfoW_ },
    { "KERNEL32.dll", "MulDiv", MulDiv_ },
    { "KERNEL32.dll", "GetACP", GetACP_ },
    { "KERNEL32.dll", "GetOEMCP", GetOEMCP_ },
    { "KERNEL32.dll", "IsValidCodePage", IsValidCodePage_ },
    { "KERNEL32.dll", "GetCPInfo", GetCPInfo_ },
    { "KERNEL32.dll", "MultiByteToWideChar", MultiByteToWideChar_ },
    { "KERNEL32.dll", "WideCharToMultiByte", WideCharToMultiByte_ },
    { "KERNEL32.dll", "GetLocaleInfoW", GetLocaleInfoW_ },
    { "KERNEL32.dll", "GetLocaleInfoA", GetLocaleInfoA_ },
    { "KERNEL32.dll", "GetLocaleInfoEx", GetLocaleInfoEx_ },
    { "KERNEL32.dll", "GetUserDefaultLCID", GetUserDefaultLCID_ },
    { "KERNEL32.dll", "IsValidLocale", IsValidLocale_ },
    { "KERNEL32.dll", "EnumSystemLocalesW", EnumSystemLocalesW_ },
    { "KERNEL32.dll", "GetStringTypeW", GetStringTypeW_ },
    { "KERNEL32.dll", "LCMapStringEx", LCMapStringEx_ },
    { "KERNEL32.dll", "LCMapStringW", LCMapStringW_ },
    { "KERNEL32.dll", "CompareStringEx", CompareStringEx_ },
    { "KERNEL32.dll", "CompareStringW", CompareStringW_ },
    { "KERNEL32.dll", "CompareStringA", CompareStringA_ },
    { "KERNEL32.dll", "GetDateFormatW", GetDateFormatW_ },
    { "KERNEL32.dll", "GetTimeFormatW", GetTimeFormatW_ },
    { "KERNEL32.dll", "FormatMessageW", FormatMessageW_ },
    { "KERNEL32.dll", "FormatMessageA", FormatMessageA_ },
    { "KERNEL32.dll", "RaiseException", RaiseException_ },
    { "KERNEL32.dll", "RtlCaptureContext", RtlCaptureContext_ },
    { "KERNEL32.dll", "RtlLookupFunctionEntry", RtlLookupFunctionEntry_ },
    { "KERNEL32.dll", "RtlVirtualUnwind", RtlVirtualUnwind_ },
    { "KERNEL32.dll", "RtlUnwind", RtlUnwind_ },
    { "KERNEL32.dll", "RtlUnwindEx", RtlUnwindEx_ },
    { "KERNEL32.dll", "RtlPcToFileHeader", RtlPcToFileHeader_ },
    { "KERNEL32.dll", "RtlCaptureStackBackTrace", RtlCaptureStackBackTrace_ },
    { 0 }
};

__attribute__((constructor)) static void k32_misc_init(void) { w64_register(k32_misc_exports); }
