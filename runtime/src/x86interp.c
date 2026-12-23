/* An interpreter for 32-bit x86 user code.
 *
 * Why: the lifter translates the code that is in the files. Mono compiles the game's C# to x86 while the game runs,
 * and writes small helper routines ("trampolines") into memory; no translation made beforehand can contain them.
 * usf_icall comes here for every address that has no lifted function, so nothing in the guest is out of reach.
 * What it does: integer instructions here, x87 in interp_x87.h, MMX/SSE/SSE2/SSE3 in interp_sse.h; the state is the
 * same CPU the lifted code uses (lazy flags included), so the two call each other freely. A call to a lifted function
 * or a Windows function leaves the interpreter and comes back; guest-to-guest calls stay in one loop.
 * A memory fault, a division by zero or a breakpoint becomes the Windows exception the original would get (seh.c):
 * Mono relies on that for NullReferenceException and DivideByZeroException.
 * What it does not do: 16-bit code, segment registers other than fs, I/O, privileged instructions, SSSE3 and later
 * (usf_cpuid does not announce them).
 */
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hle.h"
#include "interp.h"
#include "jit.h"
#include "unaligned.h"
#include "usf/flags.h"
#include "usf/x87.h"

#define INL static inline __attribute__((always_inline))
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

INL uint32_t rd16p(const uint8_t *p) { return *(const u16a *)p; }
INL uint32_t rd32p(const uint8_t *p) { return *(const u32a *)p; }

uint64_t usf_rdtsc(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec) * 3u;      /* a steady 3 GHz clock */
}

/* ---- effective address of a modrm byte (mod != 3) ---- */
INL const uint8_t *ea32(const uint32_t *r, const uint8_t *p, uint32_t m, uint32_t *ea) {
    uint32_t mod = m >> 6, rm = m & 7, a;
    if (rm == 4) {
        uint32_t s = *p++, b = s & 7, i = (s >> 3) & 7;
        if (b == 5 && mod == 0) { a = rd32p(p); p += 4; } else a = r[b];
        if (i != 4) a += r[i] << (s >> 6);
    } else if (rm == 5 && mod == 0) { a = rd32p(p); p += 4; }
    else a = r[rm];
    if (mod == 1) a += (uint32_t)(int32_t)(int8_t)*p++;
    else if (mod == 2) { a += rd32p(p); p += 4; }
    *ea = a;
    return p;
}
static const uint8_t *ea16(const uint32_t *r, const uint8_t *p, uint32_t m, uint32_t *ea) {
    static const int8_t base[8] = {3, 3, 5, 5, 6, 7, 5, 3}, idx[8] = {6, 7, 6, 7, -1, -1, -1, -1};
    uint32_t mod = m >> 6, rm = m & 7, a;
    if (mod == 0 && rm == 6) { a = rd16p(p); p += 2; }
    else a = r[base[rm]] + (idx[rm] >= 0 ? r[idx[rm]] : 0);
    if (mod == 1) a += (uint32_t)(int32_t)(int8_t)*p++;
    else if (mod == 2) { a += rd16p(p); p += 2; }
    *ea = a & 0xFFFFu;
    return p;
}

/* ---- flags ---- */
#define SETF(k, sz, res, A, B) (c->fk = FK(k, sz), c->fr = (res), c->fa = (A), c->fb = (B))
#define CF_ fl_cf(c->fk, c->fr, c->fa, c->fb)
#define EFL_ fl_eflags(c->fk, c->fr, c->fa, c->fb)
#define RAWF(v) (c->fr = (v), c->fk = FK(FK_RAW, 4))

INL uint32_t cond(const CPU *c, uint32_t n) {
    uint32_t k = c->fk, q = c->fr, a = c->fa, b = c->fb;
    switch (n & 15) {
    case 0: return CC_O(k, q, a, b);
    case 1: return CC_NO(k, q, a, b);
    case 2: return CC_B(k, q, a, b);
    case 3: return CC_AE(k, q, a, b);
    case 4: return CC_E(k, q, a, b);
    case 5: return CC_NE(k, q, a, b);
    case 6: return CC_BE(k, q, a, b);
    case 7: return CC_A(k, q, a, b);
    case 8: return CC_S(k, q, a, b);
    case 9: return CC_NS(k, q, a, b);
    case 10: return CC_P(k, q, a, b);
    case 11: return CC_NP(k, q, a, b);
    case 12: return CC_L(k, q, a, b);
    case 13: return CC_GE(k, q, a, b);
    case 14: return CC_LE(k, q, a, b);
    default: return CC_G(k, q, a, b);
    }
}

/* add or adc sbb and sub xor cmp, by their encoding order; returns the result (cmp: discarded by the caller) */
INL uint32_t alu(CPU *c, uint32_t op, uint32_t a, uint32_t b, uint32_t sz) {
    uint32_t v, cf;
    switch (op & 7) {
    case 0: v = a + b; SETF(FK_ADD, sz, v, a, b); return v;
    case 1: v = a | b; SETF(FK_LOGIC, sz, v, 0, 0); return v;
    case 2: cf = CF_; v = a + b + cf; SETF(FK_ADC, sz, v, a, b); return v;
    case 3: cf = CF_; v = a - b - cf; SETF(FK_SBB, sz, v, a, b); return v;
    case 4: v = a & b; SETF(FK_LOGIC, sz, v, 0, 0); return v;
    case 6: v = a ^ b; SETF(FK_LOGIC, sz, v, 0, 0); return v;
    default: v = a - b; SETF(FK_SUB, sz, v, a, b); return v;               /* sub, cmp */
    }
}

/* rol ror rcl rcr shl shr sal sar; the count is already masked to 0..31 and not 0 */
static uint32_t shift(CPU *c, uint32_t op, uint32_t a, uint32_t n, uint32_t sz) {
    uint32_t bits = sz * 8, m = fl_mask(sz), v, cf, of;
    a &= m;
    switch (op & 7) {
    case 0: case 1: {
        uint32_t k = n % bits;
        if ((op & 7) == 0) { v = k ? ((a << k) | (a >> (bits - k))) & m : a; cf = v & 1; of = (v >> (bits - 1)) ^ cf; }
        else { v = k ? ((a >> k) | (a << (bits - k))) & m : a; cf = v >> (bits - 1) & 1; of = cf ^ ((v >> (bits - 2)) & 1); }
        RAWF((EFL_ & ~(EF_CF | EF_OF)) | cf | (of & 1) * EF_OF);
        return v;
    }
    case 2: case 3: {
        uint32_t k = n % (bits + 1);
        cf = CF_;
        uint64_t w = (uint64_t)a | (uint64_t)cf << bits, wm = ((uint64_t)m << 1) | 1;
        if (k) w = (op & 7) == 2 ? ((w << k) | (w >> (bits + 1 - k))) & wm : ((w >> k) | (w << (bits + 1 - k))) & wm;
        v = (uint32_t)w & m;
        cf = (uint32_t)(w >> bits) & 1;
        of = (op & 7) == 2 ? (v >> (bits - 1)) ^ cf : (v >> (bits - 1)) ^ (v >> (bits - 2));
        RAWF((EFL_ & ~(EF_CF | EF_OF)) | cf | (of & 1) * EF_OF);
        return v;
    }
    case 4: case 6:
        if (n > bits) { SETF(FK_LOGIC, sz, 0, 0, 0); return 0; }
        v = (uint32_t)((uint64_t)a << n) & m;
        if (sz == 4) SETF(FK_SHL, 4, v, a, n);
        else {
            cf = (a >> (bits - n)) & 1;
            SETF(FK_LOGIC, sz, v, 0, 0);
            RAWF(EFL_ | cf | ((v >> (bits - 1)) ^ cf) * EF_OF);
        }
        return v;
    case 5:
        v = a >> n;
        SETF(FK_SHR, sz, v, a, n);
        return v;
    default: {
        int32_t s = sz == 4 ? (int32_t)a : sz == 2 ? (int32_t)(int16_t)a : (int32_t)(int8_t)a;
        v = (uint32_t)(s >> n) & m;
        SETF(FK_SAR, sz, v, (uint32_t)s, n);
        return v;
    }
    }
}

/* ---- faults and jumps out of a frame ---- */
static __thread CPU *g_cpu;                     /* the guest CPU this host thread runs */

void usf_goto_guest(CPU *c, uint32_t eip) {
    IFrame *g = c->interp;
    while (g && g->entry_esp < c->esp) {
        /* Mono "returns" to its caller this way when an exception leaves a method: to the return address this frame was
         * called with, its arguments popped. The frame ends and its caller, lifted code, goes on normally. */
        if (eip == g->ret && c->esp - g->entry_esp <= 64u) {
            c->interp = g;
            c->in_hle = 0;
            _longjmp(g->jb, IJ_RETURN);
        }
        g = g->prev;
    }
    if (!g) usf_unknown(c, eip, "jump to a stack frame no interpreter call owns");
    c->interp = g;
    c->in_hle = 0;
    g->resume = eip;
    _longjmp(g->jb, IJ_RESUME);
}

static __attribute__((noreturn)) void trap(IFrame *f, uint32_t code) {
    f->fault_code = code;
    f->fault_addr = 0;
    f->fault_write = 0;
    _longjmp(f->jb, IJ_FAULT);
}

static struct sigaction old_segv, old_bus;
static void on_segv(int sig, siginfo_t *si, void *uc) {
    CPU *c = g_cpu;
    uint8_t *at = si->si_addr;
    if (sig == SIGBUS && si->si_code == BUS_ADRALN && usf_unaligned_fault(uc)) return;   /* an atomic at an odd address */
#ifdef USF_JIT
    if (usf_jit_write_fault(at)) return;                     /* the page holds translated code: forgotten now, write again */
#endif
    if (c && c->interp && !c->in_hle && !((IFrame *)c->interp)->native && at >= usf_mem && at < usf_mem + (1ull << 32) + 64) {
        IFrame *f = c->interp;
#ifdef USF_JIT
        uint32_t e;
        if (usf_jit_fault(c, uc, &e)) f->cur = usf_mem + e;
#endif
        f->fault_code = 0xC0000005u;                         /* STATUS_ACCESS_VIOLATION */
        f->fault_addr = (uint32_t)(at - usf_mem);
        f->fault_write = 0;
#if defined(__x86_64__) && defined(__linux__)
        f->fault_write = (((ucontext_t *)uc)->uc_mcontext.gregs[REG_ERR] >> 1) & 1;
#else
        (void)uc;
#endif
        _longjmp(f->jb, IJ_FAULT);
    }
    void usf_crash_report(CPU *, int, void *, void *);
    usf_crash_report(c, sig, at, uc);
    sigaction(sig, sig == SIGSEGV ? &old_segv : &old_bus, NULL);   /* let the system's handler report it too */
}

void usf_interp_thread(CPU *c);
void usf_interp_thread(CPU *c) {                /* every host thread that runs guest code calls this once */
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    extern void usf_interp_install(void);
    g_cpu = c;
    pthread_once(&once, usf_interp_install);
    stack_t ss = {0};
    ss.ss_size = 64 * 1024;
    ss.ss_sp = malloc(ss.ss_size);
    sigaltstack(&ss, NULL);
}
void usf_interp_install(void);
void usf_interp_install(void) {
    struct sigaction sa = {0};
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, &old_segv);
    sigaction(SIGBUS, &sa, &old_bus);
    usf_jit_init();
}
CPU *usf_current_cpu(void);
CPU *usf_current_cpu(void) { return g_cpu; }

/* the last guest addresses jumped to or called, per thread, for crash reports */
__thread uint32_t usf_trail[64];
__thread uint32_t usf_trail_n;
#define TRAIL(a) (usf_trail[usf_trail_n++ & 63] = (a))

#include "interp_sse.h"
#include "interp_x87.h"

/* ---- the loop ---- */
enum { P_66 = 1, P_67 = 2, P_LOCK = 4 };

#define R8L(i) (((uint8_t *)&r[(i) & 3])[(i) >> 2])                 /* al cl dl bl ah ch dh bh (little-endian host) */
#define R16L(i) (*(uint16_t *)&r[i])
#define IMM8S() (p++, (uint32_t)(int32_t)(int8_t)p[-1])
#define IMM16() (p += 2, rd16p(p - 2))
#define IMM32() (p += 4, rd32p(p - 4))
#define MODRM() do { m = *p++; reg = (m >> 3) & 7; rm = m & 7; \
        if (m < 0xC0) { p = UNLIKELY(pf & P_67) ? ea16(r, p, m, &ea) : ea32(r, p, m, &ea); ea += seg; } } while (0)
#define RM8() (m >= 0xC0 ? (uint32_t)R8L(rm) : (uint32_t)R8(ea))
#define RM16() (m >= 0xC0 ? (uint32_t)R16L(rm) : (uint32_t)R16(ea))
#define RM32() (m >= 0xC0 ? r[rm] : R32(ea))
#define WRM8(v) do { uint8_t v_ = (uint8_t)(v); if (m >= 0xC0) R8L(rm) = v_; else W8(ea, v_); } while (0)
#define WRM16(v) do { uint16_t v_ = (uint16_t)(v); if (m >= 0xC0) R16L(rm) = v_; else W16(ea, v_); } while (0)
#define WRM32(v) do { uint32_t v_ = (v); if (m >= 0xC0) r[rm] = v_; else W32(ea, v_); } while (0)
#define PUSH32(v) do { uint32_t v_ = (v); W32(c->esp - 4u, v_); c->esp -= 4u; } while (0)
#define GIP() ((uint32_t)(p - M))
#define AT8(a) ((uint8_t *)HOST(a))
#define AT16(a) ((uint16_t *)HOST(a))
#define AT32(a) ((uint32_t *)HOST(a))
#define SEQ __ATOMIC_SEQ_CST

/* lock add/or/adc/sbb/and/sub/xor with memory: a compare-and-swap loop (the result must match the flags) */
#define LOCKED_ALU(T, ptr, opn, b, sz) do { \
        T o_ = __atomic_load_n(ptr, __ATOMIC_RELAXED); \
        uint32_t k0 = c->fk, r0 = c->fr, a0 = c->fa, b0 = c->fb; \
        for (;;) { \
            c->fk = k0; c->fr = r0; c->fa = a0; c->fb = b0; \
            T n_ = (T)alu(c, opn, o_, b, sz); \
            if (__atomic_compare_exchange_n(ptr, &o_, n_, 0, SEQ, SEQ)) break; \
        } } while (0)

/* mode: RUN_ALL until the frame ends; RUN_ONE a single instruction (usf_step); RUN_COLD until the frame ends (returns 0)
 * or until code is reached that the translator has or should have (returns its address: jit.h). entry: how eip was
 * reached (JX_*), when translated code left there. */
enum { RUN_ALL, RUN_ONE, RUN_COLD };
static inline __attribute__((always_inline)) uint32_t run_(CPU *c, IFrame *f, uint32_t eip, const int mode, const uint32_t entry) {
    uint32_t *const r = &c->eax;
    uint8_t *const M = usf_mem;
    const uint8_t *p = M + eip;
    uint32_t seg, pf, rep, op, m, reg, rm, ea = 0, t, v;

    if (mode == RUN_COLD && entry) {
        t = eip;
        if (entry == JX_JUMP) goto jump;
        if (entry == JX_RET) goto returned;
        v = R32(c->esp);                                                     /* JX_CALL: the return address is pushed */
        goto called;
    }
    for (int done = 0;; done = 1) {
        if (mode == RUN_ONE && done) return 0;
        f->cur = p;
        seg = 0;
        pf = 0;
        rep = 0;
    again:
        op = *p++;
        switch (op) {
        /* ---- prefixes ---- */
        case 0x26: case 0x2E: case 0x36: case 0x3E: goto again;             /* es cs ss ds: flat */
        case 0x64: seg = c->fs_base; goto again;
        case 0x65: goto again;
        case 0x66: pf |= P_66; goto again;
        case 0x67: pf |= P_67; goto again;
        case 0xF0: pf |= P_LOCK; goto again;
        case 0xF2: case 0xF3: rep = op; goto again;

        /* ---- add or adc sbb and sub xor cmp ---- */
#define ALU_CASES(base, opn, WR) \
        case base + 0: MODRM(); \
            if (UNLIKELY(pf & P_LOCK) && m < 0xC0) { LOCKED_ALU(uint8_t, AT8(ea), opn, R8L(reg), 1); break; } \
            v = alu(c, opn, RM8(), R8L(reg), 1); if (WR) WRM8(v); break; \
        case base + 1: MODRM(); \
            if (UNLIKELY(pf & P_LOCK) && m < 0xC0) { \
                if (pf & P_66) LOCKED_ALU(uint16_t, AT16(ea), opn, R16L(reg), 2); \
                else LOCKED_ALU(uint32_t, AT32(ea), opn, r[reg], 4); \
                break; } \
            if (UNLIKELY(pf & P_66)) { v = alu(c, opn, RM16(), R16L(reg), 2); if (WR) WRM16(v); } \
            else { v = alu(c, opn, RM32(), r[reg], 4); if (WR) WRM32(v); } break; \
        case base + 2: MODRM(); t = RM8(); v = alu(c, opn, R8L(reg), t, 1); if (WR) R8L(reg) = (uint8_t)v; break; \
        case base + 3: MODRM(); \
            if (UNLIKELY(pf & P_66)) { t = RM16(); v = alu(c, opn, R16L(reg), t, 2); if (WR) R16L(reg) = (uint16_t)v; } \
            else { t = RM32(); v = alu(c, opn, r[reg], t, 4); if (WR) r[reg] = v; } break; \
        case base + 4: t = *p++; v = alu(c, opn, R8L(0), t, 1); if (WR) R8L(0) = (uint8_t)v; break; \
        case base + 5: \
            if (UNLIKELY(pf & P_66)) { t = IMM16(); v = alu(c, opn, R16L(0), t, 2); if (WR) R16L(0) = (uint16_t)v; } \
            else { t = IMM32(); v = alu(c, opn, r[0], t, 4); if (WR) r[0] = v; } break;
        ALU_CASES(0x00, 0, 1)
        ALU_CASES(0x08, 1, 1)
        ALU_CASES(0x10, 2, 1)
        ALU_CASES(0x18, 3, 1)
        ALU_CASES(0x20, 4, 1)
        ALU_CASES(0x28, 5, 1)
        ALU_CASES(0x30, 6, 1)
        ALU_CASES(0x38, 7, 0)

        case 0x80: case 0x82:
            MODRM(); t = *p++;
            if (UNLIKELY(pf & P_LOCK) && m < 0xC0 && reg != 7) { LOCKED_ALU(uint8_t, AT8(ea), reg, t, 1); break; }
            v = alu(c, reg, RM8(), t, 1);
            if (reg != 7) WRM8(v);
            break;
        case 0x81: case 0x83:
            MODRM();
            if (UNLIKELY(pf & P_66)) {
                t = op == 0x81 ? IMM16() : IMM8S() & 0xFFFFu;
                if ((pf & P_LOCK) && m < 0xC0 && reg != 7) { LOCKED_ALU(uint16_t, AT16(ea), reg, t, 2); break; }
                v = alu(c, reg, RM16(), t, 2);
                if (reg != 7) WRM16(v);
            } else {
                t = op == 0x81 ? IMM32() : IMM8S();
                if (UNLIKELY(pf & P_LOCK) && m < 0xC0 && reg != 7) { LOCKED_ALU(uint32_t, AT32(ea), reg, t, 4); break; }
                v = alu(c, reg, RM32(), t, 4);
                if (reg != 7) WRM32(v);
            }
            break;

        /* ---- inc dec push pop ---- */
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            t = CF_;
            if (UNLIKELY(pf & P_66)) { v = R16L(op & 7) + 1u; R16L(op & 7) = (uint16_t)v; SETF(FK_INC, 2, v, 0, t); }
            else { v = ++r[op & 7]; SETF(FK_INC, 4, v, 0, t); }
            break;
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            t = CF_;
            if (UNLIKELY(pf & P_66)) { v = R16L(op & 7) - 1u; R16L(op & 7) = (uint16_t)v; SETF(FK_DEC, 2, v, 0, t); }
            else { v = --r[op & 7]; SETF(FK_DEC, 4, v, 0, t); }
            break;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            if (UNLIKELY(pf & P_66)) { t = R16L(op & 7); W16(c->esp - 2u, t); c->esp -= 2u; }
            else PUSH32(r[op & 7]);
            break;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            if (UNLIKELY(pf & P_66)) { t = R16(c->esp); c->esp += 2u; R16L(op & 7) = (uint16_t)t; }
            else { t = R32(c->esp); c->esp += 4u; r[op & 7] = t; }
            break;
        case 0x60: {
            if (pf & P_66) goto bad;
            uint32_t s = c->esp;
            W32(s - 4, c->eax); W32(s - 8, c->ecx); W32(s - 12, c->edx); W32(s - 16, c->ebx);
            W32(s - 20, s); W32(s - 24, c->ebp); W32(s - 28, c->esi); W32(s - 32, c->edi);
            c->esp = s - 32;
            break;
        }
        case 0x61: {
            if (pf & P_66) goto bad;
            uint32_t s = c->esp;
            c->edi = R32(s); c->esi = R32(s + 4); c->ebp = R32(s + 8); c->ebx = R32(s + 16);
            c->edx = R32(s + 20); c->ecx = R32(s + 24); c->eax = R32(s + 28);
            c->esp = s + 32;
            break;
        }
        case 0x06: case 0x0E: case 0x16: case 0x1E:
            t = op == 0x0E ? 0x23 : 0x2B;
            if (pf & P_66) { W16(c->esp - 2u, t); c->esp -= 2u; } else PUSH32(t);
            break;
        case 0x07: case 0x17: case 0x1F: c->esp += (pf & P_66) ? 2u : 4u; break;
        case 0x68:
            if (UNLIKELY(pf & P_66)) { t = IMM16(); W16(c->esp - 2u, t); c->esp -= 2u; }
            else { t = IMM32(); PUSH32(t); }
            break;
        case 0x6A:
            t = IMM8S();
            if (UNLIKELY(pf & P_66)) { W16(c->esp - 2u, t); c->esp -= 2u; } else PUSH32(t);
            break;
        case 0x8F: {
            uint32_t s = c->esp;
            if (pf & P_66) { t = R16(s); c->esp = s + 2; MODRM(); WRM16(t); }
            else { t = R32(s); c->esp = s + 4; MODRM(); WRM32(t); }
            break;
        }
        case 0x62: {                                                         /* bound */
            MODRM();
            int32_t i = (int32_t)r[reg];
            if (m >= 0xC0) goto bad;
            if (i < (int32_t)R32(ea) || i > (int32_t)R32(ea + 4)) trap(f, 0xC000008Cu);
            break;
        }
        case 0x69: case 0x6B: {
            MODRM();
            if (UNLIKELY(pf & P_66)) {
                int32_t x = (int16_t)RM16(), y = op == 0x69 ? (int32_t)(int16_t)IMM16() : (int32_t)IMM8S(), q = x * y;
                R16L(reg) = (uint16_t)q;
                SETF(FK_MUL, 2, (uint32_t)q, q != (int32_t)(int16_t)q, 0);
            } else {
                int64_t x = (int32_t)RM32(), y = op == 0x69 ? (int32_t)IMM32() : (int32_t)IMM8S(), q = x * y;
                r[reg] = (uint32_t)q;
                SETF(FK_MUL, 4, (uint32_t)q, q != (int64_t)(int32_t)q, 0);
            }
            break;
        }

        /* ---- jumps ---- */
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
            t = IMM8S();
            if (cond(c, op)) {
                p = M + (uint32_t)(GIP() + t);
                if (mode == RUN_COLD && (int32_t)t < 0 && jit_want(GIP())) return GIP();
            }
            break;
        case 0xEB:
            t = IMM8S();
            p = M + (uint32_t)(GIP() + t);
            if (mode == RUN_COLD && (int32_t)t < 0 && jit_want(GIP())) return GIP();
            break;
        case 0xE9: t = IMM32(); t += GIP(); goto jump;
        case 0xE8: t = IMM32(); t += GIP(); goto call;
        case 0xE0: case 0xE1: case 0xE2:
            t = IMM8S();
            v = --c->ecx;
            if (v && (op == 0xE2 || fl_zf(c->fk, c->fr) == (op == 0xE1))) p = M + (uint32_t)(GIP() + t);
            break;
        case 0xE3: t = IMM8S(); if (!c->ecx) p = M + (uint32_t)(GIP() + t); break;
        case 0xC3: t = R32(c->esp); c->esp += 4u; goto returned;
        case 0xC2: v = IMM16(); t = R32(c->esp); c->esp += 4u + v; goto returned;

        /* ---- test xchg mov lea ---- */
        case 0x84: MODRM(); v = RM8() & R8L(reg); SETF(FK_LOGIC, 1, v, 0, 0); break;
        case 0x85:
            MODRM();
            if (UNLIKELY(pf & P_66)) { v = RM16() & R16L(reg); SETF(FK_LOGIC, 2, v, 0, 0); }
            else { v = RM32() & r[reg]; SETF(FK_LOGIC, 4, v, 0, 0); }
            break;
        case 0x86:
            MODRM();
            if (m >= 0xC0) { t = R8L(rm); R8L(rm) = R8L(reg); R8L(reg) = (uint8_t)t; }
            else R8L(reg) = __atomic_exchange_n(AT8(ea), R8L(reg), SEQ);
            break;
        case 0x87:
            MODRM();
            if (pf & P_66) {
                if (m >= 0xC0) { t = R16L(rm); R16L(rm) = R16L(reg); R16L(reg) = (uint16_t)t; }
                else R16L(reg) = __atomic_exchange_n(AT16(ea), R16L(reg), SEQ);
            } else {
                if (m >= 0xC0) { t = r[rm]; r[rm] = r[reg]; r[reg] = t; }
                else r[reg] = __atomic_exchange_n(AT32(ea), r[reg], SEQ);
            }
            break;
        case 0x88: MODRM(); WRM8(R8L(reg)); break;
        case 0x89: MODRM(); if (UNLIKELY(pf & P_66)) WRM16(R16L(reg)); else WRM32(r[reg]); break;
        case 0x8A: MODRM(); R8L(reg) = (uint8_t)RM8(); break;
        case 0x8B: MODRM(); if (UNLIKELY(pf & P_66)) R16L(reg) = (uint16_t)RM16(); else r[reg] = RM32(); break;
        case 0x8C: {
            static const uint16_t sel[8] = {0x2B, 0x23, 0x2B, 0x2B, 0x53, 0x2B, 0, 0};
            MODRM();
            if (m >= 0xC0 && !(pf & P_66)) r[rm] = sel[reg]; else WRM16(sel[reg]);
            break;
        }
        case 0x8E: MODRM(); (void)RM16(); break;
        case 0x8D: {
            m = *p++; reg = (m >> 3) & 7;
            if (m >= 0xC0) goto bad;
            p = UNLIKELY(pf & P_67) ? ea16(r, p, m, &ea) : ea32(r, p, m, &ea);
            if (UNLIKELY(pf & P_66)) R16L(reg) = (uint16_t)ea; else r[reg] = ea;
            break;
        }
        case 0x90: break;                                                    /* nop, pause */
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
            if (pf & P_66) { t = R16L(0); R16L(0) = R16L(op & 7); R16L(op & 7) = (uint16_t)t; }
            else { t = r[0]; r[0] = r[op & 7]; r[op & 7] = t; }
            break;
        case 0x98:
            if (pf & P_66) R16L(0) = (uint16_t)(int16_t)(int8_t)R8L(0);
            else c->eax = (uint32_t)(int32_t)(int16_t)c->eax;
            break;
        case 0x99:
            if (pf & P_66) R16L(2) = (int16_t)c->eax < 0 ? 0xFFFFu : 0u;
            else c->edx = (uint32_t)((int32_t)c->eax >> 31);
            break;
        case 0x9B: break;                                                    /* fwait */
        case 0x9C:
            v = EFL_ | (c->df << 10) | 0x202u;
            if (pf & P_66) { W16(c->esp - 2u, v); c->esp -= 2u; } else PUSH32(v);
            break;
        case 0x9D:                                                           /* ID and AC stay: the CPUID test */
            if (pf & P_66) { v = R16(c->esp); c->esp += 2u; } else { v = R32(c->esp); c->esp += 4u; }
            RAWF(v & 0x2408D5u);
            c->df = (v >> 10) & 1u;
            break;
        case 0x9E:
            t = fl_of(c->fk, c->fr, c->fa, c->fb);
            RAWF((R8L(4) & 0xD5u) | t * EF_OF);
            break;
        case 0x9F: R8L(4) = (uint8_t)((EFL_ & 0xD5u) | 2u); break;
        case 0xA0: t = IMM32(); R8L(0) = R8(t + seg); break;
        case 0xA1: t = IMM32(); if (pf & P_66) R16L(0) = R16(t + seg); else r[0] = R32(t + seg); break;
        case 0xA2: t = IMM32(); W8(t + seg, R8L(0)); break;
        case 0xA3: t = IMM32(); if (pf & P_66) W16(t + seg, R16L(0)); else W32(t + seg, r[0]); break;
        case 0xA8: t = *p++; v = R8L(0) & t; SETF(FK_LOGIC, 1, v, 0, 0); break;
        case 0xA9:
            if (pf & P_66) { t = IMM16(); v = R16L(0) & t; SETF(FK_LOGIC, 2, v, 0, 0); }
            else { t = IMM32(); v = r[0] & t; SETF(FK_LOGIC, 4, v, 0, 0); }
            break;
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            R8L(op & 7) = *p++;
            break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            if (UNLIKELY(pf & P_66)) { t = IMM16(); R16L(op & 7) = (uint16_t)t; } else r[op & 7] = IMM32();
            break;
        case 0xC6: MODRM(); t = *p++; WRM8(t); break;
        case 0xC7: MODRM(); if (UNLIKELY(pf & P_66)) { t = IMM16(); WRM16(t); } else { t = IMM32(); WRM32(t); } break;

        /* ---- string instructions ---- */
        case 0xA4: case 0xA5: case 0xAA: case 0xAB: case 0xAC: case 0xAD: {  /* movs stos lods */
            uint32_t sz = (op & 1) ? ((pf & P_66) ? 2u : 4u) : 1u, step = c->df ? 0u - sz : sz, n = rep ? c->ecx : 1u;
            if (rep && !c->df && n > 8 && op <= 0xA5 && c->edi - (c->esi + seg) >= n * sz && !seg &&
                (uint64_t)c->esi + (uint64_t)n * sz < (1ull << 32) && (uint64_t)c->edi + (uint64_t)n * sz < (1ull << 32)) {
                memcpy(HOST(c->edi), HOST(c->esi), n * sz);                  /* no overlap that rep would propagate */
                c->esi += n * sz; c->edi += n * sz; c->ecx = 0;
                break;
            }
            if (rep && !c->df && n > 8 && (op == 0xAA || (op == 0xAB && c->eax == (c->eax & 0xFF) * 0x01010101u)) &&
                (uint64_t)c->edi + (uint64_t)n * sz < (1ull << 32)) {
                memset(HOST(c->edi), (int)(c->eax & 0xFF), n * sz);
                c->edi += n * sz; c->ecx = 0;
                break;
            }
            while (n) {
                if (op <= 0xA5) {
                    uint32_t s = c->esi + seg;
                    if (sz == 4) W32(c->edi, R32(s)); else if (sz == 2) W16(c->edi, R16(s)); else W8(c->edi, R8(s));
                    c->esi += step; c->edi += step;
                } else if (op <= 0xAB) {
                    if (sz == 4) W32(c->edi, c->eax); else if (sz == 2) W16(c->edi, c->eax); else W8(c->edi, c->eax);
                    c->edi += step;
                } else {
                    uint32_t s = c->esi + seg;
                    if (sz == 4) c->eax = R32(s); else if (sz == 2) R16L(0) = R16(s); else R8L(0) = R8(s);
                    c->esi += step;
                }
                n--;
                if (rep) c->ecx = n;
            }
            break;
        }
        case 0xA6: case 0xA7: case 0xAE: case 0xAF: {                        /* cmps scas */
            uint32_t sz = (op & 1) ? ((pf & P_66) ? 2u : 4u) : 1u, step = c->df ? 0u - sz : sz, n = rep ? c->ecx : 1u;
            while (n) {
                uint32_t a, b;
                if (op <= 0xA7) {
                    uint32_t s = c->esi + seg;
                    a = sz == 4 ? R32(s) : sz == 2 ? R16(s) : R8(s);
                } else a = sz == 4 ? c->eax : sz == 2 ? R16L(0) : R8L(0);
                b = sz == 4 ? R32(c->edi) : sz == 2 ? R16(c->edi) : R8(c->edi);
                v = a - b;
                SETF(FK_SUB, sz, v, a, b);
                if (op <= 0xA7) c->esi += step;
                c->edi += step;
                n--;
                if (rep) { c->ecx = n; if (fl_zf(c->fk, v) != (rep == 0xF3)) break; }
            }
            break;
        }

        /* ---- shifts ---- */
        case 0xC0: case 0xD0: case 0xD2:
            MODRM();
            t = (op == 0xC0 ? *p++ : op == 0xD0 ? 1u : R8L(1)) & 31u;
            v = RM8();
            if (t) { v = shift(c, reg, v, t, 1); WRM8(v); }
            break;
        case 0xC1: case 0xD1: case 0xD3:
            MODRM();
            t = (op == 0xC1 ? *p++ : op == 0xD1 ? 1u : R8L(1)) & 31u;
            if (UNLIKELY(pf & P_66)) { v = RM16(); if (t) { v = shift(c, reg, v, t, 2); WRM16(v); } break; }
            v = RM32();
            if (!t) break;
            if (reg == 4) { uint32_t a = v; v = a << t; SETF(FK_SHL, 4, v, a, t); }
            else if (reg == 5) { uint32_t a = v; v = a >> t; SETF(FK_SHR, 4, v, a, t); }
            else if (reg == 7) { uint32_t a = v; v = (uint32_t)((int32_t)a >> t); SETF(FK_SAR, 4, v, a, t); }
            else v = shift(c, reg, v, t, 4);
            WRM32(v);
            break;

        /* ---- group 3: test not neg mul imul div idiv ---- */
        case 0xF6: {
            MODRM();
            v = RM8();
            switch (reg) {
            case 0: case 1: t = *p++; v &= t; SETF(FK_LOGIC, 1, v, 0, 0); break;
            case 2: WRM8(~v); break;
            case 3: t = 0u - v; WRM8(t); SETF(FK_NEG, 1, t, v, 0); break;
            case 4: t = R8L(0) * v; R16L(0) = (uint16_t)t; SETF(FK_MUL, 1, t, (t >> 8) != 0, 0); break;
            case 5: { int32_t q = (int8_t)R8L(0) * (int8_t)v; R16L(0) = (uint16_t)q; SETF(FK_MUL, 1, (uint32_t)q, q != (int8_t)q, 0); break; }
            case 6: {
                uint32_t n = R16L(0);
                if (!v) trap(f, 0xC0000094u);
                if (n / v > 255u) trap(f, 0xC0000095u);
                R16L(0) = (uint16_t)((n % v) << 8 | n / v);
                break;
            }
            default: {
                int32_t n = (int16_t)R16L(0), d = (int8_t)v;
                if (!d) trap(f, 0xC0000094u);
                int32_t q = n / d;
                if (q > 127 || q < -128) trap(f, 0xC0000095u);
                R16L(0) = (uint16_t)(((uint32_t)(n % d) & 0xFFu) << 8 | ((uint32_t)q & 0xFFu));
            }
            }
            break;
        }
        case 0xF7: {
            MODRM();
            if (UNLIKELY(pf & P_66)) {
                v = RM16();
                switch (reg) {
                case 0: case 1: t = IMM16(); v &= t; SETF(FK_LOGIC, 2, v, 0, 0); break;
                case 2: WRM16(~v); break;
                case 3: t = 0u - v; WRM16(t); SETF(FK_NEG, 2, t, v, 0); break;
                case 4: t = (uint32_t)R16L(0) * v; R16L(0) = (uint16_t)t; R16L(2) = (uint16_t)(t >> 16); SETF(FK_MUL, 2, t, (t >> 16) != 0, 0); break;
                case 5: { int32_t q = (int32_t)(int16_t)R16L(0) * (int16_t)v; R16L(0) = (uint16_t)q; R16L(2) = (uint16_t)((uint32_t)q >> 16); SETF(FK_MUL, 2, (uint32_t)q, q != (int16_t)q, 0); break; }
                case 6: {
                    uint32_t n = (uint32_t)R16L(2) << 16 | R16L(0);
                    if (!v) trap(f, 0xC0000094u);
                    if (n / v > 0xFFFFu) trap(f, 0xC0000095u);
                    R16L(0) = (uint16_t)(n / v); R16L(2) = (uint16_t)(n % v);
                    break;
                }
                default: {
                    int32_t n = (int32_t)((uint32_t)R16L(2) << 16 | R16L(0)), d = (int16_t)v;
                    if (!d) trap(f, 0xC0000094u);
                    int64_t q = (int64_t)n / d;
                    if (q > 32767 || q < -32768) trap(f, 0xC0000095u);
                    R16L(0) = (uint16_t)q; R16L(2) = (uint16_t)((int64_t)n % d);
                }
                }
                break;
            }
            v = RM32();
            switch (reg) {
            case 0: case 1: t = IMM32(); v &= t; SETF(FK_LOGIC, 4, v, 0, 0); break;
            case 2: WRM32(~v); break;
            case 3: t = 0u - v; WRM32(t); SETF(FK_NEG, 4, t, v, 0); break;
            case 4: { uint64_t q = (uint64_t)c->eax * v; c->eax = (uint32_t)q; c->edx = (uint32_t)(q >> 32); SETF(FK_MUL, 4, c->eax, c->edx != 0, 0); break; }
            case 5: { int64_t q = (int64_t)(int32_t)c->eax * (int32_t)v; c->eax = (uint32_t)q; c->edx = (uint32_t)((uint64_t)q >> 32); SETF(FK_MUL, 4, c->eax, q != (int32_t)q, 0); break; }
            case 6: {
                uint64_t n = (uint64_t)c->edx << 32 | c->eax;
                if (!v) trap(f, 0xC0000094u);                                /* STATUS_INTEGER_DIVIDE_BY_ZERO */
                uint64_t q = n / v;
                if (q >> 32) trap(f, 0xC0000095u);                           /* STATUS_INTEGER_OVERFLOW */
                c->edx = (uint32_t)(n % v); c->eax = (uint32_t)q;
                break;
            }
            default: {
                int64_t n = (int64_t)((uint64_t)c->edx << 32 | c->eax), d = (int32_t)v;
                if (!d) trap(f, 0xC0000094u);
                if (d == -1 && n == INT64_MIN) trap(f, 0xC0000095u);
                int64_t q = n / d;
                if (q != (int32_t)q) trap(f, 0xC0000095u);
                c->edx = (uint32_t)(n % d); c->eax = (uint32_t)q;
            }
            }
            break;
        }

        case 0xFE: case 0xFF:
            MODRM();
            if (reg < 2) {
                uint32_t sz = op == 0xFE ? 1u : (pf & P_66) ? 2u : 4u, cf = CF_, d = reg ? 0xFFFFFFFFu : 1u;
                if (UNLIKELY(pf & P_LOCK) && m < 0xC0)
                    v = (sz == 4 ? __atomic_fetch_add(AT32(ea), d, SEQ) : sz == 2 ? __atomic_fetch_add(AT16(ea), (uint16_t)d, SEQ)
                         : __atomic_fetch_add(AT8(ea), (uint8_t)d, SEQ)) + d;
                else if (sz == 4) { v = RM32() + d; WRM32(v); }
                else if (sz == 2) { v = RM16() + d; WRM16(v); }
                else { v = RM8() + d; WRM8(v); }
                SETF(reg ? FK_DEC : FK_INC, sz, v, 0, cf);
                break;
            }
            if (op == 0xFE) goto bad;
            if (reg == 2) { t = RM32(); goto call; }
            if (reg == 4) { t = RM32(); goto jump; }
            if (reg == 6) {
                if (pf & P_66) { t = RM16(); W16(c->esp - 2u, t); c->esp -= 2u; } else { t = RM32(); PUSH32(t); }
                break;
            }
            goto bad;

        /* ---- the rest ---- */
        case 0xC8: {                                                         /* enter */
            uint32_t n = IMM16(), lvl = *p++ & 31u;
            if (lvl || (pf & P_66)) goto bad;
            PUSH32(c->ebp);
            c->ebp = c->esp;
            c->esp -= n;
            break;
        }
        case 0xC9: t = R32(c->ebp); c->esp = c->ebp + 4u; c->ebp = t; break; /* leave */
        case 0xCC: trap(f, 0x80000003u);                                     /* STATUS_BREAKPOINT */
        case 0xCD: t = *p++; if (t == 0x29) { fprintf(stderr, "usf: __fastfail(%u) at %08x\n", c->ecx, GIP() - 2u); } trap(f, t == 3 ? 0x80000003u : 0xC0000005u);
        case 0xF4: trap(f, 0xC0000096u);
        case 0xD4: t = *p++; if (!t) trap(f, 0xC0000094u); v = R8L(0); R8L(4) = (uint8_t)(v / t); R8L(0) = (uint8_t)(v % t); SETF(FK_LOGIC, 1, R8L(0), 0, 0); break;
        case 0xD5: t = *p++; v = (R8L(0) + R8L(4) * t) & 0xFFu; R16L(0) = (uint16_t)v; SETF(FK_LOGIC, 1, v, 0, 0); break;
        case 0xD7: R8L(0) = R8(c->ebx + R8L(0) + seg); break;
        case 0xF5: RAWF(EFL_ ^ EF_CF); break;
        case 0xF8: RAWF(EFL_ & ~EF_CF); break;
        case 0xF9: RAWF(EFL_ | EF_CF); break;
        case 0xFC: c->df = 0; break;
        case 0xFD: c->df = 1; break;
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            MODRM();
            if (UNLIKELY(!x87_op(c, op, m, ea))) goto bad;
            break;

        /* ---- two-byte opcodes ---- */
        case 0x0F:
            op = *p++;
            switch (op) {
            case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
            case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
                t = IMM32();
                if (cond(c, op)) {
                    p = M + (uint32_t)(GIP() + t);
                    if (mode == RUN_COLD && (int32_t)t < 0 && jit_want(GIP())) return GIP();
                }
                break;
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
            case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
                MODRM(); v = cond(c, op); WRM8(v); break;
            case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
                MODRM();
                if (pf & P_66) { t = RM16(); if (cond(c, op)) R16L(reg) = (uint16_t)t; }
                else { t = RM32(); if (cond(c, op)) r[reg] = t; }
                break;
            case 0xB6: MODRM(); t = RM8(); if (pf & P_66) R16L(reg) = (uint16_t)t; else r[reg] = t; break;
            case 0xB7: MODRM(); t = RM16(); if (pf & P_66) R16L(reg) = (uint16_t)t; else r[reg] = t; break;
            case 0xBE: MODRM(); t = (uint32_t)(int32_t)(int8_t)RM8(); if (pf & P_66) R16L(reg) = (uint16_t)t; else r[reg] = t; break;
            case 0xBF: MODRM(); t = (uint32_t)(int32_t)(int16_t)RM16(); if (pf & P_66) R16L(reg) = (uint16_t)t; else r[reg] = t; break;
            case 0xAF:
                MODRM();
                if (pf & P_66) {
                    int32_t q = (int32_t)(int16_t)R16L(reg) * (int16_t)RM16();
                    R16L(reg) = (uint16_t)q;
                    SETF(FK_MUL, 2, (uint32_t)q, q != (int16_t)q, 0);
                } else {
                    int64_t q = (int64_t)(int32_t)r[reg] * (int32_t)RM32();
                    r[reg] = (uint32_t)q;
                    SETF(FK_MUL, 4, (uint32_t)q, q != (int32_t)q, 0);
                }
                break;
            case 0xA3: case 0xAB: case 0xB3: case 0xBB: case 0xBA: {         /* bt bts btr btc */
                MODRM();
                uint32_t kind, n, w = (pf & P_66) ? 16u : 32u;
                if (op == 0xBA) { n = *p++ & (w - 1); kind = reg; if (kind < 4) goto bad; }
                else { n = w == 16 ? (uint32_t)(int32_t)(int16_t)R16L(reg) : r[reg]; kind = op == 0xA3 ? 4 : op == 0xAB ? 5 : op == 0xB3 ? 6 : 7; }
                if (m >= 0xC0) {
                    n &= w - 1;
                    v = r[rm];
                    t = (v >> n) & 1u;
                    v = kind == 5 ? v | 1u << n : kind == 6 ? v & ~(1u << n) : v ^ 1u << n;
                    if (kind != 4) { if (w == 16) R16L(rm) = (uint16_t)v; else r[rm] = v; }
                } else {
                    uint32_t at = ea + (uint32_t)((int32_t)n >> 3);
                    uint8_t bit = (uint8_t)(1u << (n & 7));
                    if (kind == 4) t = (R8(at) & bit) != 0;
                    else if (pf & P_LOCK) {
                        uint8_t o = kind == 5 ? __atomic_fetch_or(AT8(at), bit, SEQ) : kind == 6 ? __atomic_fetch_and(AT8(at), (uint8_t)~bit, SEQ) : __atomic_fetch_xor(AT8(at), bit, SEQ);
                        t = (o & bit) != 0;
                    } else {
                        uint8_t o = R8(at);
                        t = (o & bit) != 0;
                        W8(at, kind == 5 ? o | bit : kind == 6 ? o & ~bit : o ^ bit);
                    }
                }
                RAWF((EFL_ & ~EF_CF) | t);
                break;
            }
            case 0xBC: case 0xBD:
                MODRM();
                v = (pf & P_66) ? RM16() : RM32();
                if (v) { t = op == 0xBC ? (uint32_t)__builtin_ctz(v) : 31u - (uint32_t)__builtin_clz(v); if (pf & P_66) R16L(reg) = (uint16_t)t; else r[reg] = t; }
                SETF(FK_LOGIC, 4, v, 0, 0);
                break;
            case 0xA4: case 0xA5: case 0xAC: case 0xAD: {                    /* shld shrd */
                MODRM();
                t = ((op & 1) ? R8L(1) : *p++) & 31u;
                uint32_t left = op < 0xA8;
                if (pf & P_66) {
                    uint32_t a = RM16(), b = R16L(reg);
                    if (!t) break;
                    if (t > 16) break;                                       /* undefined on the hardware */
                    v = left ? ((a << 16 | b) << t) >> 16 : (b << 16 | a) >> t;
                    WRM16(v);
                    uint32_t cf = left ? (a >> (16 - t)) & 1 : (a >> (t - 1)) & 1;
                    SETF(FK_LOGIC, 2, v, 0, 0);
                    RAWF(EFL_ | cf | (((v ^ a) >> 15) & 1) * EF_OF);
                } else {
                    uint32_t a = RM32(), b = r[reg];
                    if (!t) break;
                    v = left ? (a << t) | (b >> (32 - t)) : (a >> t) | (b << (32 - t));
                    WRM32(v);
                    if (left) SETF(FK_SHL, 4, v, a, t);
                    else {
                        uint32_t cf = (a >> (t - 1)) & 1;
                        SETF(FK_LOGIC, 4, v, 0, 0);
                        RAWF(EFL_ | cf | (((v ^ a) >> 31) & 1) * EF_OF);
                    }
                }
                break;
            }
            case 0xB0: {                                                     /* cmpxchg r/m8 */
                MODRM();
                uint8_t exp = R8L(0), old;
                if (m >= 0xC0) { old = R8L(rm); if (old == exp) R8L(rm) = R8L(reg); else R8L(0) = old; }
                else { old = exp; if (!__atomic_compare_exchange_n(AT8(ea), &old, R8L(reg), 0, SEQ, SEQ)) R8L(0) = old; }
                v = (uint32_t)exp - old;
                SETF(FK_SUB, 1, v, exp, old);
                break;
            }
            case 0xB1: {
                MODRM();
                if (pf & P_66) {
                    uint16_t exp = R16L(0), old;
                    if (m >= 0xC0) { old = R16L(rm); if (old == exp) R16L(rm) = R16L(reg); else R16L(0) = old; }
                    else { old = exp; if (!__atomic_compare_exchange_n(AT16(ea), &old, R16L(reg), 0, SEQ, SEQ)) R16L(0) = old; }
                    v = (uint32_t)exp - old;
                    SETF(FK_SUB, 2, v, exp, old);
                } else {
                    uint32_t exp = c->eax, old;
                    if (m >= 0xC0) { old = r[rm]; if (old == exp) r[rm] = r[reg]; else c->eax = old; }
                    else { old = exp; if (!__atomic_compare_exchange_n(AT32(ea), &old, r[reg], 0, SEQ, SEQ)) c->eax = old; }
                    v = exp - old;
                    SETF(FK_SUB, 4, v, exp, old);
                }
                break;
            }
            case 0xC0: {                                                     /* xadd r/m8 */
                MODRM();
                uint32_t b = R8L(reg), a;
                if (m >= 0xC0) { a = R8L(rm); R8L(reg) = (uint8_t)a; R8L(rm) = (uint8_t)(a + b); }
                else { a = __atomic_fetch_add(AT8(ea), (uint8_t)b, SEQ); R8L(reg) = (uint8_t)a; }
                v = a + b;
                SETF(FK_ADD, 1, v, a, b);
                break;
            }
            case 0xC1: {
                MODRM();
                if (pf & P_66) {
                    uint32_t b = R16L(reg), a;
                    if (m >= 0xC0) { a = R16L(rm); R16L(reg) = (uint16_t)a; R16L(rm) = (uint16_t)(a + b); }
                    else { a = __atomic_fetch_add(AT16(ea), (uint16_t)b, SEQ); R16L(reg) = (uint16_t)a; }
                    v = a + b;
                    SETF(FK_ADD, 2, v, a, b);
                } else {
                    uint32_t b = r[reg], a;
                    if (m >= 0xC0) { a = r[rm]; r[reg] = a; r[rm] = a + b; }
                    else { a = __atomic_fetch_add(AT32(ea), b, SEQ); r[reg] = a; }
                    v = a + b;
                    SETF(FK_ADD, 4, v, a, b);
                }
                break;
            }
            case 0xC7: {                                                     /* cmpxchg8b */
                MODRM();
                if (m >= 0xC0 || reg != 1) goto bad;
                uint64_t exp = (uint64_t)c->edx << 32 | c->eax, des = (uint64_t)c->ecx << 32 | c->ebx;
                int ok = __atomic_compare_exchange_n((uint64_t *)HOST(ea), &exp, des, 0, SEQ, SEQ);
                if (!ok) { c->eax = (uint32_t)exp; c->edx = (uint32_t)(exp >> 32); }
                RAWF((EFL_ & ~EF_ZF) | (ok ? EF_ZF : 0u));
                break;
            }
            case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
                r[op & 7] = __builtin_bswap32(r[op & 7]);
                break;
            case 0xC3: MODRM(); if (m >= 0xC0) goto bad; W32(ea, r[reg]); break;      /* movnti */
            case 0x1F: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x0D:
                MODRM(); break;                                              /* nop, prefetch */
            case 0x31: { uint64_t tsc = usf_rdtsc(); c->eax = (uint32_t)tsc; c->edx = (uint32_t)(tsc >> 32); break; }
            case 0xA2: usf_cpuid(c, &c->eax, &c->ebx, &c->ecx, &c->edx); break;
            case 0xA0: PUSH32(0x53u); break;
            case 0xA8: PUSH32(0x2Bu); break;
            case 0xA1: case 0xA9: c->esp += 4u; break;
            case 0x0B: trap(f, 0xC000001Du);                                 /* ud2: STATUS_ILLEGAL_INSTRUCTION */
            case 0x77: break;                                                /* emms */
            case 0xAE:
                MODRM();
                if (m >= 0xC0) { __atomic_thread_fence(SEQ); break; }        /* lfence mfence sfence */
                switch (reg) {
                case 0: fxsave(c, ea); break;
                case 1: fxrstor(c, ea); break;
                case 2: c->mxcsr = R32(ea); break;
                case 3: W32(ea, c->mxcsr); break;
                case 7: break;                                               /* clflush */
                default: goto bad;
                }
                break;
            default: {
                const uint8_t *q = sse_op(c, r, p, op, pf & P_66, rep, seg);
                if (UNLIKELY(!q)) goto bad;
                p = q;
            }
            }
            break;

        default:
        bad: {
            uint32_t at = (uint32_t)(f->cur - M);
            fprintf(stderr, "usf: interpreter: instruction not handled at %08x:", at);
            for (int i = 0; i < 12; i++) fprintf(stderr, " %02x", f->cur[i]);
            fprintf(stderr, "\n");
            usf_unknown(c, at, "interpreter: instruction not handled");
        }
        }
        continue;

    call:
        v = GIP();
        PUSH32(v);
    called:
        if (UNLIKELY(usf_is_native(t))) {
            TRAIL(t);
            f->native = 1;
            usf_native_call(c, t);
            f->native = 0;
            p = M + v;
            continue;
        }
        TRAIL(t);
        if (mode == RUN_COLD && jit_want(t)) return t;
        p = M + t;
        continue;

    jump:
        if (UNLIKELY(c->esp > f->entry_esp + 64u)) usf_goto_guest(c, t);
        TRAIL(t);
        /* a tail call out of the interpreter; not from the rest of a lifted function (usf_jump): a loop back to that
         * function's start would nest one more call each turn */
        if (UNLIKELY(usf_is_native(t)) && (!f->stay || t >= THUNK_BASE)) {
            v = R32(c->esp);
            f->native = 1;
            usf_native_call(c, t);
            f->native = 0;
            t = v;
            goto returned;
        }
        if (mode == RUN_COLD && jit_want(t)) return t;
        p = M + t;
        continue;

    returned:
        if (t == f->ret && c->esp > f->entry_esp) return 0;
        if (UNLIKELY(c->esp > f->entry_esp + 64u)) usf_goto_guest(c, t);
        if (UNLIKELY(usf_is_native(t))) {                                    /* push address; ret */
            v = R32(c->esp);
            f->native = 1;
            usf_native_call(c, t);
            f->native = 0;
            t = v;
            goto returned;
        }
        if (mode == RUN_COLD && jit_want(t)) return t;
        p = M + t;
        continue;
    }
}

static __attribute__((noinline)) void run_all(CPU *c, IFrame *f, uint32_t eip) { run_(c, f, eip, RUN_ALL, 0); }
static __attribute__((noinline)) void run_one(CPU *c, IFrame *f, uint32_t eip) { run_(c, f, eip, RUN_ONE, 0); }
#ifdef USF_JIT
static __attribute__((noinline)) uint32_t run_cold(CPU *c, IFrame *f, uint32_t eip, uint32_t entry) { return run_(c, f, eip, RUN_COLD, entry); }
#endif
static void run(CPU *c, IFrame *f, uint32_t eip) {
#ifdef USF_JIT
    if (usf_jit_on) {
        uint32_t entry = JX_NEXT;
        if (usf_jit_eager) eip = usf_jit_go(c, f, eip, &entry);                    /* tests: translate at once */
        for (;;) {
            eip = run_cold(c, f, eip, entry);
            if (!eip) return;
            eip = usf_jit_go(c, f, eip, &entry);
        }
    }
#endif
    run_all(c, f, eip);
}

static void interp_frame(CPU *c, uint32_t target, uint32_t entry, void (*body)(CPU *), int stay) {
    IFrame f;
    f.stay = (uint32_t)stay;
    f.prev = c->interp;
    f.entry_esp = entry;
    f.ret = R32(entry);
    f.resume = target;
    f.cur = usf_mem + target;
    f.native = body != NULL;
    int why = _setjmp(f.jb);
    c->interp = &f;                             /* also after a jump from an inner frame */
    if (!why && body) {
        body(c);
        c->interp = f.prev;
        return;
    }
    if (why == IJ_RETURN) { c->interp = f.prev; return; }
    f.native = 0;
    if (why == IJ_FAULT) {
        uint32_t info[2] = {f.fault_write, f.fault_addr};
        uint32_t at = (uint32_t)(f.cur - usf_mem);
        f.resume = usf_exception(c, f.fault_code, at, 0, f.fault_code == 0xC0000005u ? 2 : 0, info);
        if (c->esp > f.entry_esp + 64u) usf_goto_guest(c, f.resume);
    }
    run(c, &f, f.resume);
    c->interp = f.prev;
}

void usf_interp(CPU *c, uint32_t target) { interp_frame(c, target, c->esp, NULL, 0); }
void usf_guarded(CPU *c, void (*body)(CPU *)) { interp_frame(c, 0, c->esp, body, 0); }
void usf_step(CPU *c, uint32_t at) {
    IFrame *f = c->interp, none;
    if (!f) { memset(&none, 0, sizeof none); f = &none; }
    uint32_t n = f->native;
    f->native = 0;
    run_one(c, f, at);
    f->native = n;
}
void usf_jump(CPU *c, uint32_t target, uint32_t esp0) {
    if (c->esp > esp0 && target == R32(esp0)) return;          /* pop ecx; ...; jmp ecx: a return */
    if (c->esp > esp0 + 64u) usf_goto_guest(c, target);        /* leaves this function's frame */
    if (usf_is_native(target)) usf_native_call(c, target);     /* a tail call */
    else interp_frame(c, target, esp0, NULL, 1);
}
void usf_fild64(CPU *c, uint32_t addr) { fild64(c, addr); }
void usf_fistp64(CPU *c, uint32_t addr) { fistp64(c, addr); FPOP(); }
void usf_x87_d9(CPU *c, uint32_t op) { x87_op(c, 0xD9, op, 0); }
void usf_x87_mem(CPU *c, int what, uint32_t addr) {
    switch (what) {
    case 0: x87_op(c, 0xDD, 6 << 3, addr); break;              /* fnsave */
    case 1: x87_op(c, 0xDD, 4 << 3, addr); break;              /* frstor */
    case 2: x87_env_store(c, addr); break;
    case 3: x87_env_load(c, addr); break;
    case 4: fxsave(c, addr); break;
    default: fxrstor(c, addr);
    }
}
