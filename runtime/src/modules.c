/* Programs and DLLs in guest memory: the game's exe, mono.dll and any other 32-bit DLL it ships.
 *
 * What it does: maps a PE file at its preferred base (relocates it when that is taken), binds its imports to other
 * loaded DLLs or to our own Windows functions (thunks), runs its entry point, answers LoadLibrary, GetProcAddress,
 * GetModuleHandle and GetModuleFileName. Windows' own DLLs are "loaded" when we implement something of them
 * (hle_tables.c); any other name fails like on a PC that does not have that DLL, and the game takes its other path.
 * What it does not do: unload (FreeLibrary only counts), or bind lazily.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "hle.h"
#include "thread.h"

uint32_t gregion(uint32_t want, uint32_t size, int commit, uint8_t prot, uint32_t type);
uint32_t g_image_base, g_image_size, g_entry;

typedef struct { char name[64], win[260]; uint32_t base, size, entry, exports, exp_size; int attached; } Module;
static Module mods[32];
static int nmods;
static char sys_names[96][48];                               /* our own DLLs: handle = 0x70000000 + 0x10000 * i */
static int nsys;
#define SYS_BASE 0x00200000u                                  /* never dereferenced; below the image */

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

static const struct { const char *dll; unsigned ord; const char *name; } ordinals[] = {
    {"ws2_32.dll", 1, "accept"}, {"ws2_32.dll", 2, "bind"}, {"ws2_32.dll", 3, "closesocket"}, {"ws2_32.dll", 4, "connect"},
    {"ws2_32.dll", 5, "getpeername"}, {"ws2_32.dll", 6, "getsockname"}, {"ws2_32.dll", 7, "getsockopt"}, {"ws2_32.dll", 8, "htonl"},
    {"ws2_32.dll", 9, "htons"}, {"ws2_32.dll", 10, "ioctlsocket"}, {"ws2_32.dll", 11, "inet_addr"}, {"ws2_32.dll", 12, "inet_ntoa"},
    {"ws2_32.dll", 13, "listen"}, {"ws2_32.dll", 14, "ntohl"}, {"ws2_32.dll", 15, "ntohs"}, {"ws2_32.dll", 16, "recv"},
    {"ws2_32.dll", 17, "recvfrom"}, {"ws2_32.dll", 18, "select"}, {"ws2_32.dll", 19, "send"}, {"ws2_32.dll", 20, "sendto"},
    {"ws2_32.dll", 21, "setsockopt"}, {"ws2_32.dll", 22, "shutdown"}, {"ws2_32.dll", 23, "socket"}, {"ws2_32.dll", 51, "gethostbyaddr"},
    {"ws2_32.dll", 52, "gethostbyname"}, {"ws2_32.dll", 53, "getprotobyname"}, {"ws2_32.dll", 54, "getprotobynumber"},
    {"ws2_32.dll", 55, "getservbyname"}, {"ws2_32.dll", 56, "getservbyport"}, {"ws2_32.dll", 57, "gethostname"},
    {"ws2_32.dll", 103, "WSAAsyncGetHostByName"}, {"ws2_32.dll", 108, "WSACancelAsyncRequest"}, {"ws2_32.dll", 111, "WSAGetLastError"},
    {"ws2_32.dll", 112, "WSASetLastError"}, {"ws2_32.dll", 115, "WSAStartup"}, {"ws2_32.dll", 116, "WSACleanup"},
    {"ws2_32.dll", 151, "__WSAFDIsSet"},
    {"oleaut32.dll", 2, "SysAllocString"}, {"oleaut32.dll", 4, "SysAllocStringLen"}, {"oleaut32.dll", 6, "SysFreeString"},
    {"oleaut32.dll", 7, "SysStringLen"}, {"oleaut32.dll", 8, "VariantInit"}, {"oleaut32.dll", 9, "VariantClear"},
    {"oleaut32.dll", 12, "VariantChangeType"}, {"oleaut32.dll", 15, "SafeArrayCreate"}, {"oleaut32.dll", 16, "SafeArrayDestroy"},
    {"oleaut32.dll", 17, "SafeArrayGetDim"}, {"oleaut32.dll", 19, "SafeArrayGetUBound"}, {"oleaut32.dll", 20, "SafeArrayGetLBound"},
    {"oleaut32.dll", 26, "SafeArrayPutElement"}, {"oleaut32.dll", 148, "SafeArrayPtrOfIndex"},
    {"dsound.dll", 1, "DirectSoundCreate"}, {"dsound.dll", 2, "DirectSoundEnumerateA"}, {"dsound.dll", 11, "DirectSoundCreate8"},
    {NULL, 0, NULL},
};
static const char *ordinal_name(const char *dll, unsigned ord) {
    for (int i = 0; ordinals[i].dll; i++)
        if (ordinals[i].ord == ord && !strcmp(ordinals[i].dll, dll)) return ordinals[i].name;
    return NULL;
}

/* "C:\x\Foo" -> "foo.dll" */
static void base_name(const char *path, char *out, size_t n) {
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    snprintf(out, n, "%s", b);
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
    size_t l = strlen(out);
    if (!strchr(out, '.') && l + 5 < n) strcpy(out + l, ".dll");
    else if (l && out[l - 1] == '.') out[l - 1] = 0;
}

static Module *mod_named(const char *name) {
    char b[64];
    base_name(name, b, sizeof b);
    for (int i = 0; i < nmods; i++) if (!strcmp(mods[i].name, b)) return &mods[i];
    return NULL;
}
static Module *mod_at(uint32_t h) {
    for (int i = 0; i < nmods; i++) if (h >= mods[i].base && h < mods[i].base + mods[i].size) return &mods[i];
    return NULL;
}
const char *usf_where(uint32_t a, char *buf, size_t n);
const char *usf_where(uint32_t a, char *buf, size_t n) {
    const char *thunk_label(uint32_t);
    Module *m = mod_at(a);
    if (thunk_label(a)) snprintf(buf, n, "%s", thunk_label(a));
    else if (m) snprintf(buf, n, "%.12s:%08x", m->name, a);
    else snprintf(buf, n, "%08x", a);
    return buf;
}

int hle_knows_dll(const char *dll);
static uint32_t sys_module(const char *path, int add) {      /* a handle for one of our own DLLs, or 0 */
    char b[64];
    base_name(path, b, sizeof b);
    if (!hle_knows_dll(b)) return 0;
    for (int i = 0; i < nsys; i++) if (!strcmp(sys_names[i], b)) return SYS_BASE + 0x1000u * (uint32_t)i;
    if (!add || nsys >= 96) return 0;
    snprintf(sys_names[nsys], sizeof sys_names[0], "%s", b);
    return SYS_BASE + 0x1000u * (uint32_t)nsys++;
}
static const char *sys_name_of(uint32_t h) {
    uint32_t i = (h - SYS_BASE) / 0x1000u;
    return h >= SYS_BASE && i < (uint32_t)nsys && !((h - SYS_BASE) & 0xFFFu) ? sys_names[i] : NULL;
}

static uint32_t find_export(const Module *m, const char *name, uint32_t ord) {
    uint32_t ed = m->exports;
    if (!ed) return 0;
    uint32_t n = R32(ed + 24), names = m->base + R32(ed + 32), ords = m->base + R32(ed + 36), funcs = m->base + R32(ed + 28), rva = 0;
    if (!name) {
        uint32_t i = ord - R32(ed + 16);
        rva = i < R32(ed + 20) ? R32(funcs + 4 * i) : 0;
    } else {
        uint32_t lo = 0, hi = n;                              /* the name table is sorted */
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            int q = strcmp(STR(m->base + R32(names + 4 * mid)), name);
            if (!q) { rva = R32(funcs + 4 * R16(ords + 2 * mid)); break; }
            if (q < 0) lo = mid + 1; else hi = mid;
        }
    }
    if (!rva) return 0;
    uint32_t at = m->base + rva;
    if (at >= ed && at < ed + m->exp_size) {                  /* forwarded: "OTHER.Name" */
        char f[128];
        snprintf(f, sizeof f, "%s", STR(at));
        char *dot = strchr(f, '.');
        if (!dot) return 0;
        *dot = 0;
        Module *o = mod_named(f);
        char d[80];
        snprintf(d, sizeof d, "%s.dll", f);
        for (char *p = d; *p; p++) *p = (char)tolower((unsigned char)*p);
        return o ? find_export(o, dot + 1, 0) : usf_thunk(d, dot + 1);
    }
    return at;
}

static uint32_t load_library(CPU *c, const char *path);

static int map_pe(CPU *c, const char *host, Module *m) {
    FILE *f = fopen(host, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc((size_t)n + 1);
    if (!file || fread(file, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(file); return -2; }
    fclose(f);
    uint32_t pe = n > 0x40 ? rd32(file + 0x3C) : 0;
    if (!pe || pe + 248 > (uint32_t)n || rd32(file + pe) != 0x4550u || rd16(file + pe + 4) != 0x14Cu) { free(file); return -3; }
    uint32_t nsec = rd16(file + pe + 6), opt = pe + 24, optsize = rd16(file + pe + 20);
    uint32_t want = rd32(file + opt + 28), size = rd32(file + opt + 56), hdr = rd32(file + opt + 60);
    uint32_t base = gregion(want, size, 1, 0x80, 0x1000000u);
    int moved = !base;
    if (!base) base = gregion(0, size, 1, 0x80, 0x1000000u);
    if (!base) { free(file); return -4; }
    memcpy(HOST(base), file, hdr);
    for (uint32_t i = 0; i < nsec; i++) {
        const uint8_t *s = file + opt + optsize + 40 * i;
        uint32_t vsize = rd32(s + 8), va = rd32(s + 12), raw = rd32(s + 16), off = rd32(s + 20), k = raw < vsize || !vsize ? raw : vsize;
        if (off + k > (uint32_t)n) k = off < (uint32_t)n ? (uint32_t)n - off : 0;
        memcpy(HOST(base + va), file + off, k);
    }
    free(file);
    opt += base;
    if (moved) {
        uint32_t r = R32(opt + 96 + 8 * 5), rs = R32(opt + 96 + 8 * 5 + 4), delta = base - want;
        if (!r) return -5;
        for (uint32_t p = base + r, e = p + rs; p < e && R32(p + 4);) {
            uint32_t page = base + R32(p), k = (R32(p + 4) - 8) / 2;
            for (uint32_t i = 0; i < k; i++) {
                uint32_t v = R16(p + 8 + 2 * i);
                if (v >> 12 == 3) W32(page + (v & 0xFFF), R32(page + (v & 0xFFF)) + delta);
            }
            p += R32(p + 4);
        }
        W32(opt + 28, base);
    }
    m->base = base;
    m->size = size;
    m->entry = R32(opt + 16) ? base + R32(opt + 16) : 0;
    m->exports = R32(opt + 96) ? base + R32(opt + 96) : 0;
    m->exp_size = R32(opt + 100);
    nmods++;                                                  /* visible before its imports load others */

    int bound = 0, unknown = 0;
    for (uint32_t d = base + R32(opt + 104); R32(opt + 104) && R32(d + 12); d += 20) {
        char dll[64];
        base_name(STR(base + R32(d + 12)), dll, sizeof dll);
        Module *o = mod_named(dll);
        if (!o && !hle_knows_dll(dll)) { load_library(c, dll); o = mod_named(dll); }
        uint32_t names = R32(d) ? R32(d) : R32(d + 16);
        for (uint32_t k = 0;; k++) {
            uint32_t ent = R32(base + names + 4 * k), target;
            if (!ent) break;
            char name[512];
            uint32_t ord = 0;
            if (ent & 0x80000000u) {
                ord = ent & 0xFFFFu;
                const char *nm = ordinal_name(dll, ord);
                if (nm) snprintf(name, sizeof name, "%s", nm); else snprintf(name, sizeof name, "#%u", ord);
            } else snprintf(name, sizeof name, "%s", STR(base + ent + 2));
            target = o ? find_export(o, ord ? NULL : name, ord) : 0;
            if (!target) { target = usf_thunk(dll, name); if (!hle_find(dll, name)) unknown++; }
            W32(base + R32(d + 16) + 4 * k, target);
            bound++;
        }
    }
    fprintf(stderr, "usf: %s at %08x..%08x%s, %d imports%s\n", m->name, base, base + size, moved ? " (moved)" : "", bound,
            unknown ? ", some unknown (USF_LOG=1 names them)" : "");
    return 0;
}

static uint32_t load_library(CPU *c, const char *path) {
    char b[64];
    base_name(path, b, sizeof b);
    Module *m = mod_named(b);
    if (m) return m->base;
    int hle_replaces_dll(const char *dll);
    uint32_t h;
    if (hle_replaces_dll(b) && (h = sys_module(b, 1))) return h;       /* Steam: never the real DLL */
    char win[600], host[1024];
    struct stat st;
    static const char *const dirs[] = {"", "C:\\FPWW\\", "C:\\FPWW\\FireProWrestlingW_Data\\Plugins\\", "C:\\FPWW\\FireProWrestlingW_Data\\Mono\\"};
    int abs_ = path[0] && path[1] == ':';
    for (int i = abs_ ? 0 : 1; i < (abs_ ? 1 : 4); i++) {
        snprintf(win, sizeof win, "%s%s", dirs[i], path);
        host_path(win, host, sizeof host);
        if (stat(host, &st) || !S_ISREG(st.st_mode)) {
            strncat(win, ".dll", sizeof win - strlen(win) - 1);
            host_path(win, host, sizeof host);
            if (stat(host, &st) || !S_ISREG(st.st_mode)) continue;
        }
        if (nmods >= 32) return 0;
        m = &mods[nmods];
        memset(m, 0, sizeof *m);
        snprintf(m->name, sizeof m->name, "%s", b);
        snprintf(m->win, sizeof m->win, "%s", win);
        int r = map_pe(c, host, m);
        if (r) { fprintf(stderr, "usf: cannot load %s (%d)\n", host, r); return 0; }
        m->attached = 1;
        if (m->entry && !guest_call(c, m->entry, CONV_STDCALL, 3, m->base, 1u, 0u)) fprintf(stderr, "usf: %s: DllMain failed\n", b);
        return m->base;
    }
    h = sys_module(b, 1);
    if (!h) { usf_log("LoadLibrary(%s): not found\n", path); set_last_error(c, 126); }
    return h;
}

void thread_attach_modules(CPU *c, uint32_t reason) {
    for (int i = 0; i < nmods; i++)
        if (mods[i].attached && mods[i].entry) guest_call(c, mods[i].entry, CONV_STDCALL, 3, mods[i].base, reason, 0u);
}

int load_image(CPU *c, const char *host, const char *win);
int load_image(CPU *c, const char *host, const char *win) {
    Module *m = &mods[nmods];
    base_name(win, m->name, sizeof m->name);
    snprintf(m->win, sizeof m->win, "%s", win);
    int r = map_pe(c, host, m);
    g_image_base = m->base; g_image_size = m->size; g_entry = m->entry;
    return r;
}

/* ---- the kernel32 functions ---- */
static uint32_t get_handle(CPU *c, const char *name) {
    Module *m = mod_named(name);
    if (m) return m->base;
    uint32_t h = sys_module(name, 1);                         /* kernel32, user32... are always there */
    if (!h) { usf_log("GetModuleHandle(%s): not loaded\n", name); set_last_error(c, 126); }
    return h;
}
uint32_t k32_GetModuleHandleA(CPU *c, uint32_t a) { return ARG(0) ? get_handle(c, STR(ARG(0))) : g_image_base; }
uint32_t k32_GetModuleHandleW(CPU *c, uint32_t a) {
    char n[512];
    if (!ARG(0)) return g_image_base;
    w2utf8(ARG(0), n, sizeof n);
    return get_handle(c, n);
}
uint32_t k32_GetModuleHandleExW(CPU *c, uint32_t a) {
    uint32_t h;
    if (ARG(0) & 4u) { Module *m = mod_at(ARG(1)); h = m ? m->base : 0; }     /* FROM_ADDRESS */
    else h = k32_GetModuleHandleW(c, a + 4);
    W32(ARG(2), h);
    return h != 0;
}
uint32_t k32_LoadLibraryA(CPU *c, uint32_t a) { return load_library(c, STR(ARG(0))); }
uint32_t k32_LoadLibraryW(CPU *c, uint32_t a) {
    char n[512];
    w2utf8(ARG(0), n, sizeof n);
    return load_library(c, n);
}
uint32_t k32_LoadLibraryExW(CPU *c, uint32_t a) { return k32_LoadLibraryW(c, a); }
uint32_t k32_LoadLibraryExA(CPU *c, uint32_t a) { return k32_LoadLibraryA(c, a); }
uint32_t k32_FreeLibrary(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

uint32_t k32_GetProcAddress(CPU *c, uint32_t a) {
    uint32_t h = ARG(0), p = ARG(1), r = 0;
    char name[256];
    Module *m = NULL;
    for (int i = 0; i < nmods; i++) if (mods[i].base == h) m = &mods[i];
    if (m) r = p < 0x10000u ? find_export(m, NULL, p) : find_export(m, STR(p), 0);
    else {
        const char *dll = sys_name_of(h);
        if (dll) {
            if (p < 0x10000u) { const char *nm = ordinal_name(dll, p); if (nm) snprintf(name, sizeof name, "%s", nm); else snprintf(name, sizeof name, "#%u", p); }
            else snprintf(name, sizeof name, "%s", STR(p));
            uint32_t hle_proc(const char *dll, const char *name);
            r = hle_proc(dll, name);
            if (!r) {                                         /* said once per name */
                static uint32_t said[512];
                uint32_t h2 = 5381;
                for (const char *s = name; *s; s++) h2 = h2 * 33 + (uint8_t)*s;
                if (!h2) h2 = 1;
                uint32_t k = h2 % 512;
                if (said[k] != h2 && name[0] != '_' && strncmp(name, "Unity", 5)) { said[k] = h2; fprintf(stderr, "usf: GetProcAddress(%s, %s): not available\n", dll, name); }
            }
        }
    }
    if (!r) set_last_error(c, 127);                           /* ERROR_PROC_NOT_FOUND */
    return r;
}

static void module_file(uint32_t h, char *out, size_t n) {
    Module *m = h ? mod_at(h) : &mods[0];
    const char *s = sys_name_of(h);
    if (m) snprintf(out, n, "%s", m->win);
    else if (s) snprintf(out, n, "C:\\Windows\\System32\\%s", s);
    else out[0] = 0;
}
uint32_t k32_GetModuleFileNameA(CPU *c, uint32_t a) {
    char buf[600];
    module_file(ARG(0), buf, sizeof buf);
    uint32_t len = (uint32_t)strlen(buf), cap = ARG(2);
    if (!len) { set_last_error(c, 126); return 0; }
    if (!cap) return 0;
    set_last_error(c, len >= cap ? 122u : 0u);
    if (len >= cap) len = cap;
    memcpy(HOST(ARG(1)), buf, len < cap ? len + 1 : len);
    if (len == cap) W8(ARG(1) + cap - 1, 0);
    return len;
}
uint32_t k32_GetModuleFileNameW(CPU *c, uint32_t a) {
    char buf[600];
    module_file(ARG(0), buf, sizeof buf);
    uint32_t len = (uint32_t)strlen(buf), cap = ARG(2);
    if (!len) { set_last_error(c, 126); return 0; }
    if (!cap) return 0;
    set_last_error(c, len >= cap ? 122u : 0u);
    utf8_to_w(buf, ARG(1), cap);
    return len >= cap ? cap : len;
}
/* psapi: the list of loaded modules (Mono's Process class, crash reports) */
uint32_t x_EnumProcessModules(CPU *c, uint32_t a) {
    (void)c;
    uint32_t room = ARG(2) / 4;
    /* the game's own modules, then Windows' DLLs: Mono looks through all of them for "__Internal" functions (the input
     * library finds XInput that way, loaded by the engine before it) */
    sys_module("xinput1_3.dll", 1);
    uint32_t n = (uint32_t)(nmods + nsys);
    for (uint32_t i = 0; i < room && i < n; i++) W32(ARG(1) + 4 * i, i < (uint32_t)nmods ? mods[i].base : SYS_BASE + 0x1000u * (i - (uint32_t)nmods));
    if (ARG(3)) W32(ARG(3), 4u * n);
    return 1;
}
uint32_t x_GetModuleInformation(CPU *c, uint32_t a) {
    (void)c;
    Module *m = mod_at(ARG(1));
    if (!m) return 0;
    W32(ARG(2), m->base); W32(ARG(2) + 4, m->size); W32(ARG(2) + 8, m->entry);
    return 1;
}
uint32_t x_GetModuleFileNameExW(CPU *c, uint32_t a) { return k32_GetModuleFileNameW(c, a + 4); }
uint32_t x_GetModuleBaseNameW(CPU *c, uint32_t a) {
    (void)c;
    Module *m = ARG(1) ? mod_at(ARG(1)) : &mods[0];
    if (!m) return 0;
    utf8_to_w(m->name, ARG(2), ARG(3));
    return (uint32_t)strlen(m->name);
}

/* FindResource & co. over a module's .rsrc (dialogs, icons, version info) */
uint32_t usf_resource(uint32_t h, uint32_t type, uint32_t name, uint32_t *size);
uint32_t usf_resource(uint32_t h, uint32_t type, uint32_t name, uint32_t *size) {
    Module *m = h ? mod_at(h) : &mods[0];
    if (!m) return 0;
    uint32_t opt = m->base + R32(m->base + 0x3C) + 24, rs = R32(opt + 96 + 16), d = m->base + rs, at = d;
    if (!rs) return 0;
    uint32_t want[3] = {type, name, 0xFFFFFFFFu};
    for (int lv = 0; lv < 3; lv++) {
        uint32_t nn = R16(at + 12), ni = R16(at + 14), hit = 0;
        for (uint32_t i = 0; i < nn + ni; i++) {
            uint32_t e = at + 16 + 8 * i;
            if (want[lv] == 0xFFFFFFFFu || R32(e) == want[lv]) { hit = R32(e + 4); break; }
        }
        if (!hit) return 0;
        at = d + (hit & 0x7FFFFFFFu);
        if (!(hit & 0x80000000u)) break;
    }
    if (size) *size = R32(at + 4);
    return m->base + R32(at);
}
