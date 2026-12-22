/* Control transfers out of lifted code: indirect calls, thunks (imports and our own functions), calls from the
 * runtime back into game code, and the stop for an address nobody knows.
 *
 * What it does: usf_icall finds a guest address either in the thunk page (runs the HLE function with the stdcall /
 * cdecl stack rules) or in the lifted function table (binary search); guest_call lets HLE code call a game function
 * (window procedures, thread start routines, callbacks) with arguments; usf_unknown prints the state and stops.
 * What it does not do: implement any API (hle_*.c) or unwind exceptions (not yet).
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hle.h"
#include "interp.h"
#include "thread.h"
#include "usf/table.h"

typedef struct {
    char label[64];
    HleFn fn;
    int nargs, conv;
    uint32_t calls;
} Thunk;

static Thunk thunks[THUNK_SIZE / 16];
static uint32_t nthunks;
static pthread_mutex_t thunk_lock = PTHREAD_MUTEX_INITIALIZER;
int usf_log_on;

uint32_t usf_thunk_fn(const char *label, HleFn fn, int nargs, int conv) {
    pthread_mutex_lock(&thunk_lock);
    for (uint32_t i = 0; i < nthunks; i++)
        if (thunks[i].fn == fn && fn && !strcmp(thunks[i].label, label)) {
            pthread_mutex_unlock(&thunk_lock);
            return THUNK_BASE + 16u * i;
        }
    if (nthunks >= THUNK_SIZE / 16) hle_fatal("out of thunks");
    Thunk *t = &thunks[nthunks];
    snprintf(t->label, sizeof t->label, "%s", label);
    t->fn = fn;
    t->nargs = nargs;
    t->conv = conv;
    uint32_t addr = THUNK_BASE + 16u * nthunks++;
    pthread_mutex_unlock(&thunk_lock);
    return addr;
}

uint32_t usf_thunk(const char *dll, const char *name) {
    const HleImport *imp = hle_find(dll, name);
    char label[64];
    snprintf(label, sizeof label, "%s!%s", dll, name);
    if (!imp) {
        usf_log("import with no entry in the tables: %s (treated as stdcall with 0 arguments)\n", label);
        return usf_thunk_fn(label, NULL, 0, CONV_STDCALL);
    }
    return usf_thunk_fn(label, imp->fn, imp->nargs, imp->conv);
}

const char *thunk_label(uint32_t a);
const char *thunk_label(uint32_t a) {
    return a >= THUNK_BASE && a < THUNK_BASE + 16u * nthunks ? thunks[(a - THUNK_BASE) / 16u].label : NULL;
}

int usf_thunk_call(CPU *c, uint32_t target) {
    if (target < THUNK_BASE || target >= THUNK_BASE + 16u * nthunks || (target & 15u)) return 0;
    Thunk *t = &thunks[(target - THUNK_BASE) / 16u];
    uint32_t a = c->esp + 4u;
    t->calls++;
    static int filt = -1;                  /* USF_LOG_CALLS=text: log only the calls whose name contains it */
    static const char *calls;
    if (filt < 0) { calls = getenv("USF_LOG_CALLS"); filt = calls != NULL; }
    if (usf_log_on || (filt && strstr(t->label, calls)))
        fprintf(stderr, "[%08x] %s(%08x, %08x, %08x, %08x)\n", R32(c->esp), t->label, R32(a), R32(a + 4), R32(a + 8),
                R32(a + 12));
    uint32_t r = 0;
    __atomic_store_n(&c->in_hle, c->in_hle + 1u, __ATOMIC_SEQ_CST);
    if (t->fn) {
        r = t->fn(c, a);
    } else if (t->calls == 1) {
        fprintf(stderr, "usf: NOT IMPLEMENTED %s (called from %08x), returning 0\n", t->label, R32(c->esp));
    }
    c->eax = r;
    if (t->conv == CONV_CALLSITE) c->esp += 4u + callsite_args(R32(c->esp));
    else c->esp += 4u + (t->conv == CONV_STDCALL ? 4u * (uint32_t)t->nargs : 0u);
    __atomic_store_n(&c->in_hle, c->in_hle - 1u, __ATOMIC_SEQ_CST);
    Thread *th = c->thread;
    if (__builtin_expect(th && th->stop_req, 0) && !c->in_hle) thread_park(th);   /* suspended meanwhile */
    return 1;
}

/* indirect calls are most of the game's calls (C++ virtuals): a direct-mapped cache in front of the binary search
 * over ~52,000 functions. Shared by all threads, one 64-bit word per slot (guest address above, the function's index
 * below), read and written whole, so no lock; it was per thread (__thread), and in a shared library each access went
 * through the TLS resolver (1% of the game thread on Android). Thunks are not cached (usf_thunk_call is cheap). */
#define ICACHE_BITS 15
static uint64_t icache[1u << ICACHE_BITS];
static void (*const *icache_fn(uint64_t v))(CPU *) {
    uint32_t i = (uint32_t)v;
    if (i & 0x80000000u) return &usf_table_mono[i & 0x7FFFFFFFu].fn;
    return &usf_table[i].fn;
}
static long find_index(const USFEntry *t, unsigned n, uint32_t a) {
    unsigned lo = 0, hi = n;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (t[mid].addr < a) lo = mid + 1; else hi = mid;
    }
    return lo < n && t[lo].addr == a ? (long)lo : -1;
}

/* the lifted function at `target`, or NULL */
static void (*lifted_at(uint32_t target))(CPU *) {
    if (!usf_table || !usf_table_count) return NULL;          /* built without lifted code: everything is interpreted */
    uint32_t h = (target * 2654435761u) >> (32 - ICACHE_BITS);
    uint64_t v = __atomic_load_n(&icache[h], __ATOMIC_RELAXED);
    if (v && (uint32_t)(v >> 32) == target) return (uint32_t)v == 0x7FFFFFFFu ? NULL : *icache_fn(v);
    long i = find_index(usf_table, usf_table_count, target);
    uint32_t tag = 0;
    if (i < 0 && usf_table_mono) { i = find_index(usf_table_mono, usf_table_mono_count, target); tag = 0x80000000u; }
    v = (uint64_t)target << 32 | (i < 0 ? 0x7FFFFFFFu : ((uint32_t)i | tag));      /* remembers "not lifted" too */
    __atomic_store_n(&icache[h], v, __ATOMIC_RELAXED);
    return i < 0 ? NULL : *icache_fn(v);
}

int usf_is_native(uint32_t target) {
    if (target >= THUNK_BASE && target < THUNK_BASE + THUNK_SIZE) return 1;
    return lifted_at(target) != NULL;
}
/* the lifted function at `target`, for the translator's direct calls; NULL for Windows' functions */
void (*usf_native_fn(uint32_t target))(CPU *);
void (*usf_native_fn(uint32_t target))(CPU *) { return target >= THUNK_BASE && target < THUNK_BASE + THUNK_SIZE ? NULL : lifted_at(target); }
void usf_native_call(CPU *c, uint32_t target) {
    if (usf_thunk_call(c, target)) return;
    void (*fn)(CPU *) = lifted_at(target);
    if (!fn) usf_unknown(c, target, "call to an address inside the thunk page that is no thunk");
    fn(c);
}

void usf_icall(CPU *c, uint32_t target) {
    if (target >= THUNK_BASE && target < THUNK_BASE + THUNK_SIZE && usf_thunk_call(c, target)) return;
    void (*fn)(CPU *) = lifted_at(target);
    if (fn) fn(c);
    else usf_interp(c, target);
}

/* Calls game code at `addr` with `n` dword arguments, as the game would (pushes the arguments right to left and a
 * return address). conv says who pops the arguments. Returns eax. */
/* a thread's first call: with an interpreter frame below it, so that an exception that leaves everything has a frame to
 * go on in (usf_goto_guest) */
static __thread uint32_t first_target;
static void first_body(CPU *c) { usf_icall(c, first_target); }

uint32_t guest_call(CPU *c, uint32_t addr, int conv, int n, ...) {
    uint32_t args[16];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    uint32_t esp0 = c->esp;
    for (int i = n - 1; i >= 0; i--) { c->esp -= 4u; W32(c->esp, args[i]); }
    c->esp -= 4u;
    W32(c->esp, THUNK_BASE - 16u);         /* a return address that is never jumped to: the C call returns */
    uint32_t hle0 = c->in_hle;
    __atomic_store_n(&c->in_hle, 0, __ATOMIC_SEQ_CST);
    Thread *th = c->thread;
    if (__builtin_expect(th && th->stop_req, 0)) thread_park(th);
    if (__builtin_expect(!c->interp, 0)) { first_target = addr; usf_guarded(c, first_body); }
    else usf_icall(c, addr);
    __atomic_store_n(&c->in_hle, hle0, __ATOMIC_SEQ_CST);
    if (conv == CONV_CDECL) c->esp += 4u * (uint32_t)n;
    if (c->esp != esp0)
        usf_log("guest_call %08x: stack moved by %d bytes (wrong convention?)\n", addr, (int)(c->esp - esp0));
    c->esp = esp0;
    return c->eax;
}

uint32_t guest_thiscall(CPU *c, uint32_t obj, uint32_t addr, int n, ...) {
    uint32_t args[16];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    uint32_t esp0 = c->esp, ecx0 = c->ecx;
    for (int i = n - 1; i >= 0; i--) { c->esp -= 4u; W32(c->esp, args[i]); }
    c->esp -= 4u;
    W32(c->esp, THUNK_BASE - 16u);
    c->ecx = obj;
    uint32_t hle0 = c->in_hle;
    __atomic_store_n(&c->in_hle, 0, __ATOMIC_SEQ_CST);
    usf_icall(c, addr);
    __atomic_store_n(&c->in_hle, hle0, __ATOMIC_SEQ_CST);
    c->esp = esp0;
    c->ecx = ecx0;
    return c->eax;
}

void usf_dump_state(CPU *c, uint32_t eip);
void usf_unknown(CPU *c, uint32_t at, const char *why) {
    fprintf(stderr, "\nusf: STOP at %08x: %s\n", at, why);
    usf_dump_state(c, at);
    fflush(stderr);
    _exit(70);
}

void usf_cpuid(CPU *c, uint32_t *a, uint32_t *b, uint32_t *cc, uint32_t *d) {
    (void)c;
    uint32_t leaf = *a;
    *a = *b = *cc = *d = 0;
    if (leaf == 0) { *a = 1; *b = 0x756E6547; *d = 0x49656E69; *cc = 0x6C65746E; }      /* GenuineIntel */
    else if (leaf == 1) { *a = 0x000306A9; *b = 0x00040800; *d = 0x078BFBFF; *cc = 0x00000001; }  /* SSE, SSE2, SSE3 */
    else if (leaf == 0x80000000u) { *a = 0x80000000u; }
}
