/* Lifted code against the interpreter: the same function, the same random state, both results compared.
 *
 * What it does: maps a PE file at its base, then for each function of the module's table and a few seeds runs it once in
 * the interpreter (checked against a real CPU by test.c) and once as lifted C, and compares registers, x87, xmm and all
 * memory a function can reach here (its .data, a scratch area full of random values and pointers, the stack). A sample
 * that calls Windows, faults, raises an exception or runs too long in the interpreter is skipped.
 * With JIT=1 (and USF_JIT_HOT=0) the run-time translator takes the lifted code's place: ARM64 builds only.
 * usage: lifted <file.dll|exe> [seeds per function] [first] [count]        ONLY=<hex address>: one function
 */
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>

#include "../../runtime/src/hle.h"
#include "../../runtime/src/interp.h"
#include "../../runtime/src/jit.h"
#include "usf/flags.h"
#include "usf/table.h"
#undef getenv

#ifndef TABLE
#define TABLE usf_table
#define TABLE_COUNT usf_table_count
#endif
static int lifted_mode;
static sigjmp_buf out;
enum { S_OK, S_WINDOWS, S_FAULT, S_EXC, S_TIME, S_UNKNOWN };
static void stop(int why) { siglongjmp(out, why); }

static void (*fn_at(uint32_t a))(CPU *) {
    unsigned lo = 0, hi = TABLE_COUNT;
    while (lo < hi) { unsigned m = (lo + hi) / 2; if (TABLE[m].addr < a) lo = m + 1; else hi = m; }
    return lo < TABLE_COUNT && TABLE[lo].addr == a ? TABLE[lo].fn : NULL;
}
static uint32_t text_lo, text_hi;
uint32_t usf_ms(void) { return 0; }
void (*usf_native_fn(uint32_t t))(CPU *) { return lifted_mode ? fn_at(t) : NULL; }
int usf_is_native(uint32_t t) {
    if ((t < text_lo || t >= text_hi) && (t < THUNK_BASE || t >= THUNK_BASE + THUNK_SIZE)) stop(S_FAULT);  /* random data as code */
    return (t >= THUNK_BASE && t < THUNK_BASE + THUNK_SIZE) || (lifted_mode && fn_at(t)); }
void usf_native_call(CPU *c, uint32_t t) { if (t >= THUNK_BASE && t < THUNK_BASE + THUNK_SIZE) stop(S_WINDOWS); fn_at(t)(c); }
void usf_icall(CPU *c, uint32_t t) {
    if (t >= THUNK_BASE && t < THUNK_BASE + THUNK_SIZE) stop(S_WINDOWS);
    if (t < text_lo || t >= text_hi) stop(S_FAULT);
    void (*f)(CPU *) = lifted_mode ? fn_at(t) : NULL;
    if (f) f(c); else usf_interp(c, t);
}
void usf_unknown(CPU *c, uint32_t at, const char *why) { (void)c; (void)at; (void)why; stop(S_UNKNOWN); abort(); }
void usf_cpuid(CPU *c, uint32_t *a, uint32_t *b, uint32_t *d, uint32_t *e) { (void)c; *a = 1; *b = *d = *e = 0; }
void usf_crash_report(CPU *c, int s, void *at_) { if (getenv("CRASHLOG")) fprintf(stderr, "crash: signal, address %p, eip block at frame\n", at_); (void)c; (void)s; (void)at_; stop(S_FAULT); }
uint32_t usf_exception(CPU *c, uint32_t code, uint32_t eip, uint32_t fl, uint32_t n, const uint32_t *info) { (void)c; (void)fl; (void)n; (void)info;
    if (lifted_mode && getenv("LIFTED_LOG")) fprintf(stderr, "exception %08x at %08x\n", code, eip);
    stop(S_EXC); return 0; }
char *usf_getenv(const char *n) { return getenv(n); }
int usf_setenv(const char *n, const char *v, int o) { return setenv(n, v, o); }
static void on_alarm(int s) { (void)s; stop(S_TIME); }

static uint64_t rs;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }

#define SCR 0x20000000u
#define SCR_SIZE 0x10000u
#define STK 0x30000000u
#define STK_SIZE 0x10000u
#define TEB 0x31000000u
static uint32_t base, dlo, dhi;
static uint8_t *data0, scr0[SCR_SIZE], stk0[STK_SIZE], *data1, scr1[SCR_SIZE], stk1[STK_SIZE];

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static int nan32(uint32_t v) { return (v & 0x7F800000u) == 0x7F800000u && (v & 0x7FFFFFu); }
/* equal, or both "not a number": its sign and payload are not worth keeping exactly */
static int same32(uint32_t a, uint32_t b) { return a == b || (nan32(a) && nan32(b)); }
static int samex(const XMM *a, const XMM *b) {
    int ok = 1;
    for (int i = 0; i < 4; i++) ok &= same32(a->u[i], b->u[i]);
    if (ok) return 1;
    for (int i = 0; i < 2; i++) if (a->q[i] != b->q[i] && !(a->d[i] != a->d[i] && b->d[i] != b->d[i])) return 0;
    return 1;
}
static uint32_t value(void) {
    switch (rnd() % 8) {
    case 0: case 1: case 2: return SCR + (rnd() % (SCR_SIZE - 0x1000) & ~3u);
    case 3: return rnd() % 16;
    case 4: return rnd() & 0xFFu;
    case 5: { float f = (float)((int)(rnd() % 20000) - 10000) / 37.0f; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 6: return 0;
    default: return rnd();
    }
}

int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb");
    int seeds = argc > 2 ? atoi(argv[2]) : 3;
    unsigned first = argc > 3 ? (unsigned)atoi(argv[3]) : 0, count = argc > 4 ? (unsigned)atoi(argv[4]) : TABLE_COUNT;
    if (!f) return 2;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc((size_t)n);
    if (fread(file, 1, (size_t)n, f) != (size_t)n) return 2;
    if (mmap(usf_mem, (1ull << 32) + 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) return 3;
    uint32_t pe = rd32(file + 0x3C), opt = pe + 24, nsec = file[pe + 6], osz = file[pe + 20] | (uint32_t)file[pe + 21] << 8;
    base = rd32(file + opt + 28);
    /* only what is restored between the two runs can be touched: anything else faults and the sample is skipped */
    mprotect(HOST(base), rd32(file + opt + 56), PROT_READ | PROT_WRITE);
    mprotect(HOST(SCR), SCR_SIZE, PROT_READ | PROT_WRITE);
    mprotect(HOST(STK), STK_SIZE, PROT_READ | PROT_WRITE);
    mprotect(HOST(TEB), 0x1000, PROT_READ | PROT_WRITE);
    memcpy(HOST(base), file, rd32(file + opt + 60));
    for (uint32_t i = 0; i < nsec; i++) {
        uint8_t *s = file + opt + osz + 40 * i;
        uint32_t vs = rd32(s + 8), va = rd32(s + 12), raw = rd32(s + 16), off = rd32(s + 20);
        memcpy(HOST(base + va), file + off, raw < vs ? raw : vs);
        if (!memcmp(s, ".text", 5)) { text_lo = base + va; text_hi = text_lo + vs; }
        if (!memcmp(s, ".data\0", 6)) { dlo = base + va; dhi = (dlo + vs + 4095u) & ~4095u; }
    }
    uint32_t k = 0;
    for (uint32_t d = base + R32(base + opt + 104); R32(d + 12); d += 20)
        for (uint32_t t = base + R32(d + 16); R32(t); t += 4) W32(t, THUNK_BASE + 16u * (k++ % 4096u));
    uint32_t dsz = dhi - dlo;
    mprotect(HOST(base), dlo - base, PROT_READ);
    if (dhi < base + rd32(file + opt + 56)) mprotect(HOST(dhi), base + rd32(file + opt + 56) - dhi, PROT_READ);
    data0 = malloc(dsz); data1 = malloc(dsz);
    memcpy(data0, HOST(dlo), dsz);
    void usf_interp_thread(CPU *);
    static CPU c, r1;
    usf_interp_thread(&c);
    struct sigaction sa = {0};
    sa.sa_handler = on_alarm;
    sa.sa_flags = SA_NODEFER | SA_ONSTACK;
    sigaction(SIGALRM, &sa, NULL);
    long compared = 0, skipped[6] = {0}, bad = 0;
    unsigned badf = 0, donef = 0;
    const int jit = getenv("JIT") != NULL;                    /* the run-time translator instead of the lifted code (ARM64) */
    const uint32_t only = getenv("ONLY") ? (uint32_t)strtoul(getenv("ONLY"), NULL, 16) : 0;      /* one function (address) */
    for (unsigned i = first; i < TABLE_COUNT && i < first + count; i++) {
        uint32_t at = TABLE[i].addr;
        if (only && at != only) continue;
        int fb = 0, any = 0;
        for (int s = 0; s < seeds; s++) {
            rs = (uint64_t)at * 2654435761u + (uint64_t)s * 97531u + 12345u;
            for (int q = 0; q < 8; q++) rnd();
            for (uint32_t p = 0; p < SCR_SIZE; p += 4) { uint32_t v = value(); memcpy(scr0 + p, &v, 4); }
            for (uint32_t p = 0; p < STK_SIZE; p += 4) { uint32_t v = value(); memcpy(stk0 + p, &v, 4); }
            CPU c0;
            memset(&c0, 0, sizeof c0);
            for (int q = 0; q < 8; q++) (&c0.eax)[q] = value();
            c0.esp = STK + STK_SIZE - 0x800;
            uint32_t ra = THUNK_BASE - 16u;
            memcpy(stk0 + STK_SIZE - 0x800, &ra, 4);
            c0.fpu_cw = 0x027F; c0.mxcsr = 0x1F80; c0.fs_base = TEB;
            for (int q = 0; q < 8; q++) { c0.st[q] = (double)(int)value() / 7.0; for (int j = 0; j < 4; j++) c0.xmm[q].u[j] = value(); }
            int why[2] = {0, 0};
            for (int mode = 0; mode < 2; mode++) {
                memcpy(HOST(dlo), data0, dsz); memcpy(HOST(SCR), scr0, SCR_SIZE); memcpy(HOST(STK), stk0, STK_SIZE);
                memset(HOST(TEB), 0, 0x1000); W32(TEB, 0xFFFFFFFFu); W32(TEB + 0x18, TEB);
                c = c0;
                lifted_mode = mode && !jit;
#ifdef USF_JIT
                usf_jit_on = mode && jit;
#endif
                struct itimerval tv = {{0, 0}, {0, mode ? 900000 : 40000}}, off = {{0, 0}, {0, 0}};
                int w = sigsetjmp(out, 1);
                if (!w) {
                    setitimer(ITIMER_REAL, &tv, NULL);
                    if (mode && !jit) TABLE[i].fn(&c); else usf_interp(&c, at);
                }
                setitimer(ITIMER_REAL, &off, NULL);
                why[mode] = w;
                if (!mode) {
                    if (w) break;
                    r1 = c;
                    memcpy(data1, HOST(dlo), dsz); memcpy(scr1, HOST(SCR), SCR_SIZE); memcpy(stk1, HOST(STK), STK_SIZE);
                }
            }
            if (why[0]) { skipped[why[0]]++; continue; }
            any = 1;
            compared++;
            char msg[200] = "";
            if (why[1]) { static const char *const n_[] = {"", "called Windows", "fault", "exception", "too long", "stopped"}; snprintf(msg, sizeof msg, "lifted code: %s", n_[why[1]]); }
            for (int q = 0; q < 8 && !msg[0]; q++) if ((&c.eax)[q] != (&r1.eax)[q]) snprintf(msg, sizeof msg, "reg %d: interpreter %08x lifted %08x", q, (&r1.eax)[q], (&c.eax)[q]);
            if (!msg[0] && c.top != r1.top) snprintf(msg, sizeof msg, "x87 top %u %u", r1.top, c.top);
            if (!msg[0] && memcmp(&c.st[c.top & 7], &r1.st[c.top & 7], 8) && !(c.st[c.top & 7] != c.st[c.top & 7] && r1.st[c.top & 7] != r1.st[c.top & 7])) snprintf(msg, sizeof msg, "st0 %.17g %.17g", r1.st[c.top & 7], c.st[c.top & 7]);
            if (!msg[0] && memcmp(c.xmm, r1.xmm, sizeof c.xmm)) for (int q = 0; q < 8; q++) if (!samex(&c.xmm[q], &r1.xmm[q])) { snprintf(msg, sizeof msg, "xmm%d %016lx_%016lx / %016lx_%016lx", q, r1.xmm[q].q[1], r1.xmm[q].q[0], c.xmm[q].q[1], c.xmm[q].q[0]); break; }
            const struct { const char *n; uint8_t *a; uint32_t g, z; } mem[3] = {{"data", data1, dlo, dsz}, {"scratch", scr1, SCR, SCR_SIZE}, {"stack", stk1 + (c.esp - STK < STK_SIZE ? c.esp - STK : 0), c.esp - STK < STK_SIZE ? c.esp : STK, c.esp - STK < STK_SIZE ? STK_SIZE - (c.esp - STK) : STK_SIZE}};
            for (int q = 0; q < 3 && !msg[0]; q++) if (memcmp(mem[q].a, HOST(mem[q].g), mem[q].z)) for (uint32_t p = 0; p + 4 <= mem[q].z; p += 4) if (!same32(rd32(mem[q].a + p), R32(mem[q].g + p))) { snprintf(msg, sizeof msg, "%s %08x: interpreter %08x lifted %08x", mem[q].n, mem[q].g + p, rd32(mem[q].a + p), R32(mem[q].g + p)); break; }
            if (msg[0]) { bad++; if (!fb++ && badf < 60) printf("DIFF %08x seed %d: %s\n", at, s, msg); }
        }
        if (fb) badf++;
        if (any) donef++;
    }
    printf("%u functions compared (of %u), %ld samples; skipped: %ld called Windows, %ld faults, %ld exceptions, %ld too long; %u functions differ\n",
           donef, count < TABLE_COUNT ? count : TABLE_COUNT, compared, skipped[S_WINDOWS], skipped[S_FAULT], skipped[S_EXC], skipped[S_TIME], badf);
    return badf != 0;
}
