/* x86 -> ARM64 translator for code that appears while the game runs: what Mono's JIT compiler writes for the C# methods.
 *
 * What it does: a stretch of x86 code (up to a jump that is always taken, a call or a return) becomes ARM64 code. The 8
 * x86 registers live in w19..w26 the whole time, guest memory is reached through x28 (its base), CPU through x27, the 8
 * x87 registers through d8..d15 while a stretch uses them. Comparisons set the ARM flags and the conditional jump after
 * them reads those; only where flags are read far away do they go to CPU in the interpreter's lazy form (flags.h).
 * Stretches jump to each other directly; calls and returns through a table look for the next one in a table (usf_jc).
 * An instruction without a translation here is done by the interpreter (usf_step), with the registers written back.
 * Code pages are write-protected: a write to one (Mono patches calls and reuses its pages) forgets the translations.
 * What it does not do: run on another processor; keep 80-bit x87 precision (nor does the interpreter).
 *
 * Checked by tools/interptest (REPLAY: every instruction form against a real x86 CPU's answers) and lifted.c (whole
 * functions against the interpreter), both on an ARM64 emulator.
 */
#include "jit.h"
#ifdef USF_JIT
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <sys/auxv.h>
#include <unistd.h>

#include "hle.h"
#include "usf/flags.h"
#include "usf/x87.h"
#undef getenv

int usf_jit_on, usf_jit_eager;                                 /* eager (USF_JIT_HOT=0): translate at the first use */
uint64_t *usf_jc;
#define JC_MASK ((1u << JC_BITS) - 1)

/* ---- code memory: the jump table, then the code ---- */
#define JC_BYTES ((size_t)8 << JC_BITS)
#define CODE_BYTES ((size_t)96 << 20)
static uint32_t *cbase, *cend, *o;                            /* start, end, next free instruction */
static uint32_t *exit_code;                                   /* back to usf_jit_go: w0 = eip, w1 = why, x2 = where */

typedef struct Link { uint32_t *site; struct Link *next; } Link;
typedef struct Block {
    uint32_t eip, end;                                        /* guest code it covers */
    uint32_t *code, *cend;
    struct Block *hnext, *pnext[2];                           /* same hash, same guest page (first, second page) */
    Link *in;                                                 /* jumps of other blocks that go here */
    uint16_t *map;                                            /* fours: instruction offset (ARM), offset from eip (x86), registers
                                                               * changed but not in CPU yet (x87 | xmm << 8), x87 top (0xFFFF: not known) */
    uint16_t nmap, cw;
    uint8_t dead, x87, top;
} Block;
#define MAXBLOCKS (1u << 20)
static Block *blocks;                                         /* in the order of their code */
static uint32_t nblocks;
static Link *links;
static uint32_t nlinks;
#define MAXLINKS (1u << 21)
#define HB 18
static Block *htab[1u << HB];
static Block *pages[1u << 20];
static uint8_t prot[1u << 20];                                /* guest page is write-protected because of its blocks */
static uint8_t forgot[1u << 20];                               /* how often a page's blocks were lost to a write */
static uint32_t forget_max = 60;                              /* then its code is interpreted: data beside it changes too often */
static uint32_t pshift = 12;
static uint32_t *step_n;                                      /* by opcode: 0..255, 256 + second byte of 0F; times the reg field */
static uint32_t n_enter, n_none, n_top, n_step, n_forget;     /* counts for usf_jit_report */
static uint8_t hot[1u << 18];
static uint32_t bad[4096];                                    /* addresses that cannot be translated */
static int lock_;
static void lk(void) { while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) USF_PAUSE(); }
static void ul(void) { __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE); }
static uint32_t hh(uint32_t e) { return (e * 2654435761u) >> (32 - HB); }

/* ---- ARM64 instructions ---- */
typedef uint32_t u32;
#define W(i) (19 + (i))                                       /* the x86 register i */
#define ZR 31
enum { C_EQ, C_NE, C_HS, C_LO, C_MI, C_PL, C_VS, C_VC, C_HI, C_LS, C_GE, C_LT, C_GT, C_LE, C_ALWAYS, C_NEVER };
static void E(u32 x) { *o++ = x; }
static void mov_i(int d, u32 v) {
    if (!(v >> 16)) E(0x52800000u | v << 5 | (u32)d);
    else if (!(~v >> 16)) E(0x12800000u | (~v & 0xFFFFu) << 5 | (u32)d);
    else if (!(v & 0xFFFFu)) E(0x52A00000u | (v >> 16) << 5 | (u32)d);
    else { E(0x52800000u | (v & 0xFFFFu) << 5 | (u32)d); E(0x72A00000u | (v >> 16) << 5 | (u32)d); }
}
static void mov_x(int d, uint64_t v) {
    int first = 1;
    for (int k = 0; k < 4; k++) {
        u32 h = (u32)(v >> (16 * k)) & 0xFFFFu;
        if (!h && !(k == 3 && first)) continue;
        E((first ? 0xD2800000u : 0xF2800000u) | (u32)k << 21 | h << 5 | (u32)d);
        first = 0;
    }
}
static void rr(u32 op, int d, int n, int m) { E(op | (u32)m << 16 | (u32)n << 5 | (u32)d); }
#define ADD 0x0B000000u
#define ADDS 0x2B000000u
#define SUB 0x4B000000u
#define SUBS 0x6B000000u
#define AND 0x0A000000u
#define ANDS 0x6A000000u
#define ORR 0x2A000000u
#define EOR 0x4A000000u
static void mov_r(int d, int s) { if (d != s) rr(ORR, d, ZR, s); }
static void bfm(u32 op, int d, int n, u32 immr, u32 imms) { E(op | (immr & 31) << 16 | (imms & 31) << 10 | (u32)n << 5 | (u32)d); }
static void lsr_i(int d, int n, u32 k) { bfm(0x53000000u, d, n, k, 31); }
static void asr_i(int d, int n, u32 k) { bfm(0x13000000u, d, n, k, 31); }
static void lsl_i(int d, int n, u32 k) { bfm(0x53000000u, d, n, 32 - k, 31 - k); }
static void ubfx(int d, int n, u32 l, u32 w) { bfm(0x53000000u, d, n, l, l + w - 1); }
static void sbfx(int d, int n, u32 l, u32 w) { bfm(0x13000000u, d, n, l, l + w - 1); }
static void bfi(int d, int n, u32 l, u32 w) { bfm(0x33000000u, d, n, 32 - l, w - 1); }
/* a 32-bit logical immediate: a run of ones, rotated, repeated; -1 when v is not one */
static int logic_imm(u32 v) {
    if (!v || v == 0xFFFFFFFFu) return -1;
    int size = 32;
    while (size > 2) {
        int h = size / 2;
        u32 m = h == 32 ? ~0u : (1u << h) - 1;
        if ((v & m) != ((v >> h) & m)) break;
        size = h;
    }
    u32 m = size == 32 ? ~0u : (1u << size) - 1, e = v & m;
    for (int r = 0; r < size; r++) {
        u32 x = size == 32 ? (r ? e << r | e >> (32 - r) : e) : (e << r | e >> (size - r)) & m;
        if (x & (x + 1)) continue;                            /* x: ones at the bottom */
        int ones = __builtin_popcount(x);
        return (int)((u32)r << 16 | (u32)((~(size * 2 - 1) & 0x3F) | (ones - 1)) << 10);
    }
    return -1;
}
static void logic_i(u32 rop, int d, int n, u32 v, int tmp) {  /* rop: AND ANDS ORR EOR */
    int e = logic_imm(v);
    if (e >= 0) E((rop == AND ? 0x12000000u : rop == ANDS ? 0x72000000u : rop == ORR ? 0x32000000u : 0x52000000u) | (u32)e | (u32)n << 5 | (u32)d);
    else { mov_i(tmp, v); rr(rop, d, n, tmp); }
}
/* add or subtract an immediate; s: set the flags (exactly as the x86 instruction means: never add for subtract) */
static void add_i(int d, int n, u32 v, int s, int tmp) {
    if (v < 4096) E((s ? 0x31000000u : 0x11000000u) | v << 10 | (u32)n << 5 | (u32)d);
    else if (!s && -v < 4096) E(0x51000000u | -v << 10 | (u32)n << 5 | (u32)d);
    else if (!(v & 0xFFFu) && v < 0x1000000u) E((s ? 0x31400000u : 0x11400000u) | (v >> 12) << 10 | (u32)n << 5 | (u32)d);
    else { mov_i(tmp, v); rr(s ? ADDS : ADD, d, n, tmp); }
}
static void sub_i(int d, int n, u32 v, int s, int tmp) {
    if (v < 4096) E((s ? 0x71000000u : 0x51000000u) | v << 10 | (u32)n << 5 | (u32)d);
    else if (!s && -v < 4096) E(0x11000000u | -v << 10 | (u32)n << 5 | (u32)d);
    else if (!(v & 0xFFFu) && v < 0x1000000u) E((s ? 0x71400000u : 0x51400000u) | (v >> 12) << 10 | (u32)n << 5 | (u32)d);
    else { mov_i(tmp, v); rr(s ? SUBS : SUB, d, n, tmp); }
}
static void cset(int d, int cond) { E(0x1A9F07E0u | (u32)(cond ^ 1) << 12 | (u32)d); }
static void csel(int d, int n, int m, int cond) { E(0x1A800000u | (u32)m << 16 | (u32)cond << 12 | (u32)n << 5 | (u32)d); }
/* CPU fields: x27 + offset */
#define OFF(f) ((u32)offsetof(CPU, f))
static void ldc(int t, u32 off) { E(0xB9400000u | off / 4 << 10 | 27u << 5 | (u32)t); }
static void stc(int t, u32 off) { E(0xB9000000u | off / 4 << 10 | 27u << 5 | (u32)t); }
static void b_to(uint32_t *at, uint32_t *to) { *at = 0x14000000u | ((u32)(to - at) & 0x3FFFFFFu); }
static void bcond_to(uint32_t *at, int cond, uint32_t *to) { *at = 0x54000000u | ((u32)(to - at) & 0x7FFFFu) << 5 | (u32)cond; }
static uint32_t *hole(void) { return o++; }
static void flush(uint32_t *a, uint32_t *b) { __builtin___clear_cache((char *)a, (char *)b); }
static void call_c(void *fn) { mov_x(17, (uint64_t)(uintptr_t)fn); E(0xD63F0000u | 17u << 5); }
static void regs_out(void) { E(0x29005373u); E(0x29015B75u); E(0x29026377u); E(0x29036B79u); }    /* stp w19,w20,[x27] ... */
static void regs_in(void) { E(0x29405373u); E(0x29415B75u); E(0x29426377u); E(0x29436B79u); }     /* ldp */

/* ---- x86 decoding ---- */
enum { P66 = 1, PF2 = 2, PF3 = 4, PLOCK = 8, PFS = 16, P67 = 32 };
enum { K_STEP, K_END, K_NOP, K_ALU, K_ALU8, K_CMP16, K_TEST, K_TEST8, K_INCDEC, K_PUSHR, K_PUSHI, K_PUSHM, K_POPR, K_MOVRR, K_MOVLD, K_MOVST,
       K_MOVI, K_MOVMI, K_LEA, K_MOVX, K_XCHGR, K_CWDE, K_CDQ, K_SHI, K_SHC, K_NEG, K_NOT, K_IMUL2, K_MUL1, K_DIV, K_SETCC, K_CMOV, K_LEAVE,
       K_JCC, K_JMP, K_JMPI, K_CALL, K_CALLN, K_CALLI, K_RET, K_ADCSBB, K_X87, K_FCOMI, K_SSE, K_COMI, K_LAHF, K_ALU16, K_TEST16, K_INCDECN,
       K_MOV16, K_ROT, K_SHD, K_BSX, K_NOT8, K_LOCK, K_CX8, K_XCHGM, K_STR1, K_FENCE, K_X87C, K_FNSTSW };
#define F_CF 1
#define F_PF 2
#define F_ZF 4
#define F_SF 8
#define F_OF 16
#define F_ALL 31
typedef struct {
    u32 at, next, imm, disp;
    uint8_t op, op2, pf, mod, reg, rm, kind, rd, wr, cl, live, mem;
    int8_t base, index;
    uint8_t scale;
} I;
static const uint8_t cc_reads[8] = {F_OF, F_CF, F_ZF, F_CF | F_ZF, F_SF, F_PF, F_SF | F_OF, F_SF | F_OF | F_ZF};

/* raw decoding of one instruction; returns its length, 0 when it is none we know the length of */
static int decode(u32 eip, I *x) {
    const uint8_t *p = HOST(eip), *q = p;
    memset(x, 0, sizeof *x);
    x->at = eip;
    x->base = x->index = -1;
    for (int k = 0; k < 14; k++, p++) {
        if (*p == 0x66) x->pf |= P66; else if (*p == 0x67) x->pf |= P67; else if (*p == 0xF2) x->pf |= PF2; else if (*p == 0xF3) x->pf |= PF3;
        else if (*p == 0xF0) x->pf |= PLOCK; else if (*p == 0x64) x->pf |= PFS;
        else if (*p != 0x26 && *p != 0x2E && *p != 0x36 && *p != 0x3E && *p != 0x65) break;
    }
    u32 op = *p++;
    int m = 0, ib = 0, iz = 0;
    int z = x->pf & P66 ? 2 : 4;
    x->op = (uint8_t)op;
    if (op == 0x0F) {
        u32 b = *p++;
        x->op2 = (uint8_t)b;
        if (b == 0x38 || b == 0x3A) { p++; m = 1; ib = b == 0x3A; }
        else if (b >= 0x80 && b <= 0x8F) iz = z;
        else if (b == 0x05 || b == 0x06 || b == 0x08 || b == 0x09 || b == 0x0B || b == 0x0E || (b >= 0x30 && b <= 0x37) || b == 0x77 ||
                 (b >= 0xA0 && b <= 0xA2) || (b >= 0xA8 && b <= 0xAA) || (b >= 0xC8 && b <= 0xCF)) { }
        else { m = 1; ib = (b >= 0x70 && b <= 0x73) || b == 0xA4 || b == 0xAC || b == 0xBA || b == 0xC2 || b == 0xC4 || b == 0xC5 || b == 0xC6 || b == 0x0F; }
    } else {
        m = (op < 0x40 && (op & 7) < 4) || op == 0x62 || op == 0x63 || op == 0x69 || op == 0x6B || (op >= 0x80 && op <= 0x8F) || op == 0xC0 || op == 0xC1 ||
            (op >= 0xC4 && op <= 0xC7) || (op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF) || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF;
        if ((op < 0x40 && (op & 7) == 4) || op == 0x6A || op == 0x6B || (op >= 0x70 && op <= 0x80) || op == 0x82 || op == 0x83 || op == 0xA8 || (op >= 0xB0 && op <= 0xB7) ||
            op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0xCD || op == 0xD4 || op == 0xD5 || (op >= 0xE0 && op <= 0xE7) || op == 0xEB) ib = 1;
        else if ((op < 0x40 && (op & 7) == 5) || op == 0x68 || op == 0x69 || op == 0x81 || op == 0xA9 || (op >= 0xB8 && op <= 0xBF) || op == 0xC7 || op == 0xE8 || op == 0xE9) iz = z;
        else if (op >= 0xA0 && op <= 0xA3) iz = x->pf & P67 ? 2 : 4;
        else if (op == 0xC2 || op == 0xCA) iz = 2;
        else if (op == 0xC8) iz = 3;
        else if (op == 0x9A || op == 0xEA) iz = z + 2;
    }
    if (m) {
        u32 b = *p++;
        x->mod = (uint8_t)(b >> 6); x->reg = (b >> 3) & 7; x->rm = b & 7;
        if (x->mod != 3) {
            if (x->pf & P67) {                                /* 16-bit addresses: only the length */
                if ((x->mod == 0 && x->rm == 6) || x->mod == 2) p += 2; else if (x->mod == 1) p++;
            } else {
                int bs = x->rm;
                if (bs == 4) {
                    u32 s = *p++;
                    bs = s & 7;
                    if (((s >> 3) & 7) != 4) { x->index = (int8_t)((s >> 3) & 7); x->scale = (uint8_t)(s >> 6); }
                }
                if (x->mod == 0 && bs == 5) { memcpy(&x->disp, p, 4); p += 4; }
                else {
                    x->base = (int8_t)bs;
                    if (x->mod == 1) x->disp = (u32)(int32_t)(int8_t)*p++;
                    else if (x->mod == 2) { memcpy(&x->disp, p, 4); p += 4; }
                }
            }
        }
        if (op == 0xF6 && x->reg < 2) ib = 1;
        if (op == 0xF7 && x->reg < 2) iz = z;
    }
    if (ib) x->imm = (u32)(int32_t)(int8_t)*p++;
    else if (iz) { u32 v = 0; memcpy(&v, p, iz > 4 ? 4 : (size_t)iz); x->imm = iz == 2 && op != 0xC2 && op != 0xCA ? (u32)(int32_t)(int16_t)v : v; p += iz; }
    x->next = eip + (u32)(p - q);
    return p - q > 15 ? 0 : (int)(p - q);
}

enum { N_NONE, N_SUB, N_ADD, N_LOGIC, N_INC, N_FCMP, N_SHIFT };                /* what set the ARM flags */
static int lse;                                               /* the CPU has ARMv8.1's atomic instructions */
/* ---- translation state ---- */
static int nz;                                                /* what the ARM flags hold now (N_*) */
static int hp_ok, hp_use;                                     /* x16 = host address of ebp - 1024 */
static int xtop, xtop0;                                       /* x87 top now, at the start */
static uint8_t xval, xdirty;                                  /* physical x87 registers that are in d8.. / changed there */
static uint8_t qval, qdirty;                                  /* xmm0..7 that are in v16.. / changed there */
static int xround;                                            /* 24-bit precision: results are rounded to float */
#define MAXI 96
typedef struct { uint32_t *site; u32 to; uint8_t dirty, qd, top, two; } Stub;
static Stub stubs[MAXI * 2];
static int nstubs;

typedef struct { int hp; int reg; u32 imm; } M;

static M addr(const I *x, int t) {                            /* the memory operand's address; t: a register to build it in */
    M m = {0, t, 0};
    if (hp_use && x->base == 5 && x->index < 0 && !(x->pf & PFS) && (int32_t)x->disp >= -1024 && (int32_t)x->disp < 3000) {
        if (!hp_ok) { E(0x8B204000u | (u32)W(5) << 16 | 28u << 5 | 16u); E(0xD1100000u | 16u << 5 | 16u); hp_ok = 1; }   /* add x16,x28,w24,uxtw; sub x16,x16,#1024 */
        m.hp = 1; m.reg = 16; m.imm = x->disp + 1024u;
        return m;
    }
    int r = -1;
    if (x->base >= 0) r = W(x->base);
    if (x->index >= 0) {
        if (r < 0) { if (x->scale) { lsl_i(t, W(x->index), x->scale); r = t; } else r = W(x->index); }
        else { E(ADD | (u32)W(x->index) << 16 | (u32)x->scale << 10 | (u32)r << 5 | (u32)t); r = t; }
    }
    if (r < 0) { mov_i(t, x->disp); r = t; }
    else if (x->disp) { add_i(t, r, x->disp, 0, 17); r = t; }
    if (x->pf & PFS) { ldc(17, OFF(fs_base)); rr(ADD, t, r, 17); r = t; }
    m.reg = r;
    return m;
}
/* loads and stores: size in bytes, 8 and 4 also for d and s registers (fp) */
static void ld(int size, int sx, int t, M m) {
    static const u32 R[3] = {0x38604800u, 0x78604800u, 0xB8604800u}, U[3] = {0x39400000u, 0x79400000u, 0xB9400000u};
    int k = size == 4 ? 2 : size - 1;
    if (m.hp) {
        if (m.imm % (u32)size || m.imm / (u32)size > 4095u) { E(0x8B000000u | 16u << 5 | 17u | 0u); mov_x(17, m.imm); E(0x8B110000u | 16u << 5 | 17u); E((U[k] + (sx ? 0x800000u : 0)) | 17u << 5 | (u32)t); }
        else E((U[k] + (sx ? 0x800000u : 0)) | m.imm / (u32)size << 10 | 16u << 5 | (u32)t);
    } else E((R[k] + (sx ? 0x800000u : 0)) | (u32)m.reg << 16 | 28u << 5 | (u32)t);
}
static void st(int size, int t, M m) {
    static const u32 R[3] = {0x38204800u, 0x78204800u, 0xB8204800u}, U[3] = {0x39000000u, 0x79000000u, 0xB9000000u};
    int k = size == 4 ? 2 : size - 1;
    if (m.hp) {
        if (m.imm % (u32)size || m.imm / (u32)size > 4095u) { mov_x(17, m.imm); E(0x8B110000u | 16u << 5 | 17u); E(U[k] | 17u << 5 | (u32)t); }
        else E(U[k] | m.imm / (u32)size << 10 | 16u << 5 | (u32)t);
    } else E(R[k] | (u32)m.reg << 16 | 28u << 5 | (u32)t);
}
/* s, d and q registers: 4, 8, 16 bytes */
static void fmem(int size, int load, int d, M m) {
    u32 z = size == 16 ? 0u : size == 8 ? 0xC0000000u : 0x80000000u, opc = (size == 16 ? 0x00800000u : 0) | (load ? 0x00400000u : 0);
    if (m.hp) {
        if (m.imm % (u32)size || m.imm / (u32)size > 4095u) { mov_x(17, m.imm); E(0x8B110000u | 16u << 5 | 17u); E(0x3D000000u | z | opc | 17u << 5 | (u32)d); }
        else E(0x3D000000u | z | opc | m.imm / (u32)size << 10 | 16u << 5 | (u32)d);
    } else E(0x3C204800u | z | opc | (u32)m.reg << 16 | 28u << 5 | (u32)d);
}
static void ldf(int size, int d, M m) { fmem(size, 1, d, m); }
static void stf(int size, int d, M m) { fmem(size, 0, d, m); }
static void wrote(int r) { if (r == 5) hp_ok = 0; }           /* an x86 register changed */
static int rm32(const I *x, int t) { if (x->mod == 3) return W(x->rm); ld(4, 0, t, addr(x, t)); return t; }
static int rm_n(const I *x, int size, int t) { if (x->mod == 3) return W(x->rm); ld(size, 0, t, addr(x, t)); return t; }
static int get8(int r, int t) { ubfx(t, W(r & 3), r & 4 ? 8 : 0, 8); return t; }
static void put8(int r, int s) { bfi(W(r & 3), s, r & 4 ? 8 : 0, 8); }
static void push(int r) { sub_i(W(4), W(4), 4, 0, 17); M m = {0, W(4), 0}; st(4, r, m); }

static int mf_size = 4;
static void mem_flags(int fk, int r, int a, int b) {          /* the lazy flags in CPU; b < 0: none */
    mov_i(17, FK(fk, mf_size));
    stc(17, OFF(fk));
    stc(r, OFF(fr));
    if (a >= 0) stc(a, OFF(fa));
    if (b >= 0) stc(b, OFF(fb));
}

/* after a float comparison: the flags as EFLAGS bits, in w11: CF | ZF << 6 | PF << 2 (ARM's flags stay) */
static void fcmp_bits(void) {
    cset(9, C_EQ);
    cset(10, C_VS);
    cset(11, C_LT);                                           /* less, or not comparable */
    rr(ORR, 9, 9, 10);
    E(ORR | 9u << 16 | 6u << 10 | 11u << 5 | 11u);
    E(ORR | 10u << 16 | 2u << 10 | 11u << 5 | 11u);
}
/* ---- x87 ---- */
static int xr(int i) {                                        /* st(i) in a d register */
    int k = (xtop + i) & 7;
    if (!(xval >> k & 1)) { E(0xFD400000u | (OFF(st) + 8u * (u32)k) / 8 << 10 | 27u << 5 | (u32)(8 + k)); xval |= (uint8_t)(1 << k); }
    return 8 + k;
}
static int xw(int i) { int k = (xtop + i) & 7; xval |= (uint8_t)(1 << k); xdirty |= (uint8_t)(1 << k); return 8 + k; }
static void xpop(void) { int k = xtop & 7; xdirty &= (uint8_t)~(1 << k); xtop = (xtop + 1) & 7; }    /* a popped value is never read again */
static void xout(uint8_t dirty, int top) {
    for (int k = 0; k < 8; k++) if (dirty >> k & 1) E(0xFD000000u | (OFF(st) + 8u * (u32)k) / 8 << 10 | 27u << 5 | (u32)(8 + k));
    if (top != xtop0) { mov_i(17, (u32)top); stc(17, OFF(top)); }
}
static void qout(uint8_t d) { for (int i = 0; i < 8; i++) if (d >> i & 1) E(0x3C800000u | (OFF(xmm) + 16u * (u32)i) << 12 | 27u << 5 | (u32)(16 + i)); }
static void xflush(void) { xout(xdirty, xtop); xdirty = 0; qout(qdirty); qdirty = 0; }
static void xprec(int d) { if (xround) { E(0x1E624000u | (u32)d << 5 | (u32)d); E(0x1E22C000u | (u32)d << 5 | (u32)d); } }

static void stepped(CPU *c, uint32_t at);
static void do_step(const I *x) {
    int fp = x->op >= 0xD8 && x->op <= 0xDF;
    xflush();
    regs_out();
    E(0xAA0003E0u | 27u << 16);                               /* mov x0, x27 */
    mov_i(1, x->at);
    call_c((void *)stepped);
    regs_in();
    hp_ok = 0;
    nz = N_NONE;
    if (fp || x->op == 0x9B || x->op == 0x0F) xval = 0;
    qval = 0;                                                 /* (C keeps none of v16..v23) */
}

#include "jit_sse.h"

/* the kind of translation, and what it does with the flags: rd reads, wr writes, cl the ARM flags are lost */
static void classify(I *x) {
    u32 op = x->op;
    int plain = !(x->pf & ~PFS);                              /* no prefix but fs: */
    x->kind = K_STEP; x->rd = F_ALL; x->wr = 0; x->cl = 1;    /* the interpreter does it: it may read all flags */
#define IS(k, r, w, c) do { x->kind = k; x->rd = (uint8_t)(r); x->wr = (uint8_t)(w); x->cl = c; return; } while (0)
    if (x->pf & P67) return;
    if (x->pf & PLOCK) {                                      /* atomic: with ARMv8.1's instructions (not every phone has them) */
        int q = x->pf == PLOCK && lse && x->mod != 3;
        x->rd = 0;
        if (op == 0x0F && (x->op2 == 0xC1 || x->op2 == 0xB1)) { if (q) IS(K_LOCK, 0, F_ALL, 0); return; }
        if (op == 0x0F && x->op2 == 0xC7 && x->reg == 1) { if (q) IS(K_CX8, 0, F_ZF, 0); return; }
        if (op == 0xFF && x->reg < 2) { if (q) IS(K_LOCK, 0, F_ALL & ~F_CF, 0); x->rd = F_CF; return; }
        if (op == 0x87) { if (q) IS(K_XCHGM, 0, 0, 0); return; }
        int a = op < 0x40 ? op >> 3 : x->reg;
        if ((op < 0x40 && (op & 7) == 1) || op == 0x81 || op == 0x83) { if (q && (a == 0 || a == 5 || a == 1 || a == 4 || a == 6)) IS(K_LOCK, 0, F_ALL, 0); }
        x->rd = op < 0x40 || (op >= 0x80 && op <= 0x83) ? (a == 2 || a == 3 ? F_CF : 0) : F_ALL;
        return;
    }
    if (op < 0x40 && (op & 7) < 6) {
        int a = op >> 3;
        if (a == 2 || a == 3) { if (plain && (op & 1)) IS(K_ADCSBB, F_CF, F_ALL, 0); x->rd = F_CF; x->wr = F_ALL; return; }
        if (plain && (op & 1)) IS(K_ALU, 0, F_ALL, 0);
        if (plain) IS(K_ALU8, 0, F_ALL, 0);
        if (x->pf == P66 && (op & 1)) IS(K_ALU16, 0, F_ALL, 0);
        x->rd = 0;
        return;
    }
    if (op >= 0x40 && op <= 0x4F) { if (plain) IS(K_INCDEC, 0, F_ALL & ~F_CF, 0); if (x->pf == P66) IS(K_INCDECN, 0, F_ALL & ~F_CF, 0); return; }
    if (op >= 0x50 && op <= 0x57) { if (plain) IS(K_PUSHR, 0, 0, 0); return; }
    if (op >= 0x58 && op <= 0x5F) { if (plain) IS(K_POPR, 0, 0, 0); return; }
    if (op >= 0x70 && op <= 0x7F) { x->imm += x->next; IS(K_JCC, cc_reads[(op & 15) >> 1], 0, 0); }
    if (op == 0x0F) {
        u32 b = x->op2;
        if (b >= 0x80 && b <= 0x8F && !(x->pf & P66)) { x->imm += x->next; IS(K_JCC, cc_reads[(b & 15) >> 1], 0, 0); }
        if ((b == 0x2E || b == 0x2F) && !(x->pf & ~(P66 | PFS))) IS(K_COMI, 0, F_ALL, 0);
        if (((b >= 0x10 && b <= 0x17) || (b >= 0x28 && b <= 0x2D) || (b >= 0x50 && b <= 0x7F) || b == 0xC2 || (b >= 0xC4 && b <= 0xC6) || (b >= 0xD0 && b != 0xFF)) && b != 0x77 &&
            sse_known(x)) IS(K_SSE, 0, 0, (b == 0x2C || b == 0x2D) && x->pf & (PF2 | PF3));
        if (b == 0x77 || (b == 0x18 && x->mod != 3)) IS(K_NOP, 0, 0, 0);
        if (b == 0xAE && x->mod == 3 && plain) IS(K_FENCE, 0, 0, 0);
        if (b == 0xAF && x->pf == P66) IS(K_IMUL2, 0, F_ALL, 0);
        if (!plain) { if (b >= 0x10 && b != 0xA2) { if (b != 0x2E && b != 0x2F) x->rd = 0; } return; }
        if (b >= 0x90 && b <= 0x9F) IS(K_SETCC, cc_reads[(b & 15) >> 1], 0, 0);
        if (b >= 0x40 && b <= 0x4F) IS(K_CMOV, cc_reads[(b & 15) >> 1], 0, 0);
        if (b == 0xAF) IS(K_IMUL2, 0, F_ALL, 0);
        if (b == 0xB6 || b == 0xB7 || b == 0xBE || b == 0xBF) IS(K_MOVX, 0, 0, 0);
        if (b == 0x1F || b == 0x18) IS(K_NOP, 0, 0, 0);
        if (b == 0xBC || b == 0xBD) IS(K_BSX, 0, F_ALL, 0);
        if (b == 0xA4 || b == 0xAC) IS(K_SHD, 0, 0, 0);
        if (b == 0xA5 || b == 0xAD) IS(K_SHD, 0, 0, 0);
        /* bt.., xadd, cmpxchg, cmpxchg8b, bswap, pushes of segments: read no flags (what they leave as it was, stays live) */
        if (b == 0xA3 || b == 0xAB || b == 0xB3 || b == 0xBB || b == 0xBA || b == 0xC0 || b == 0xC1 || b == 0xB0 || b == 0xB1 || b == 0xC7 || (b >= 0xC8 && b <= 0xCF) ||
            b == 0x31 || b == 0xA2 || b == 0xAE) x->rd = 0;
        if ((b >= 0x10 && b <= 0x17) || (b >= 0x28 && b <= 0x2D) || (b >= 0x50 && b <= 0x7F) || b == 0xC2 || (b >= 0xC4 && b <= 0xC6) || (b >= 0xD0 && b != 0xFF)) x->rd = 0;   /* MMX, SSE */
        return;
    }
    if (op >= 0xD8 && op <= 0xDF) {
        u32 r = x->reg;
        x->rd = 0;
        if (!plain && x->pf) return;
        if (x->mod == 3) {
            if ((op == 0xDB || op == 0xDF) && (r == 5 || r == 6)) IS(K_FCOMI, 0, F_ALL, 1);
            if ((op == 0xD8 && (r == 2 || r == 3)) || (op == 0xDD && (r == 4 || r == 5)) || (op == 0xDE && r == 3 && x->rm == 1) || (op == 0xDA && r == 5 && x->rm == 1) ||
                (op == 0xD9 && r == 4 && x->rm == 4)) IS(K_X87C, 0, 0, 1);
            if (op == 0xDF && r == 4 && x->rm == 0) IS(K_FNSTSW, 0, 0, 0);
            if (op == 0xDA && r != 5) { x->rd = F_ALL; return; }                          /* fcmov */
            if (op == 0xDB && r < 4) { x->rd = F_ALL; return; }
            if (op == 0xD8 && r != 2 && r != 3) IS(K_X87, 0, 0, 0);
            if ((op == 0xDC || op == 0xDE) && r != 2 && r != 3) IS(K_X87, 0, 0, 0);
            if (op == 0xDD && (r == 2 || r == 3)) IS(K_X87, 0, 0, 0);
            if (op == 0xD9 && (r == 0 || r == 1)) IS(K_X87, 0, 0, 0);
            if (op == 0xD9 && ((r == 4 && x->rm < 2) || (r == 5 && (x->rm == 0 || x->rm == 6)) || (r == 7 && x->rm == 2))) IS(K_X87, 0, 0, 0);
            return;
        }
        if (op == 0xD8 || op == 0xDC) { if (r == 2 || r == 3) IS(K_X87C, 0, 0, 1); IS(K_X87, 0, 0, 0); }
        if ((op == 0xD9 || op == 0xDD) && (r == 0 || r == 2 || r == 3)) IS(K_X87, 0, 0, 0);
        if (op == 0xD9 && (r == 5 || r == 7)) IS(K_X87, 0, 0, 0);                         /* fldcw, fnstcw */
        if (op == 0xDB && r == 0) IS(K_X87, 0, 0, 0);
        if (op == 0xDF && r == 0) IS(K_X87, 0, 0, 0);
        return;
    }
    switch (op) {
    case 0x68: case 0x6A: if (plain) IS(K_PUSHI, 0, 0, 0); return;
    case 0x69: case 0x6B: if (plain) IS(K_IMUL2, 0, F_ALL, 0); return;
    case 0x80: case 0x82: if (plain && x->reg != 2 && x->reg != 3) IS(K_ALU8, 0, F_ALL, 0); x->rd = F_CF; return;
    case 0x81: case 0x83:
        if (plain && (x->reg == 2 || x->reg == 3)) IS(K_ADCSBB, F_CF, F_ALL, 0);
        if (plain) IS(K_ALU, 0, F_ALL, 0);
        if (x->pf == P66 && x->reg != 2 && x->reg != 3) IS(K_ALU16, 0, F_ALL, 0);
        x->rd = F_CF;
        return;
    case 0x84: if (plain) IS(K_TEST8, 0, F_ALL, 0); return;
    case 0x85: if (plain) IS(K_TEST, 0, F_ALL, 0); if (x->pf == P66) IS(K_TEST16, 0, F_ALL, 0); return;
    case 0x87: if (plain && x->mod == 3) IS(K_XCHGR, 0, 0, 0); if (plain && lse) IS(K_XCHGM, 0, 0, 0); x->rd = 0; return;
    case 0x86: x->rd = 0; return;
    case 0x88: if (plain) IS(x->mod == 3 ? K_MOVRR : K_MOVST, 0, 0, 0); return;
    case 0x8A: if (plain) IS(x->mod == 3 ? K_MOVRR : K_MOVLD, 0, 0, 0); return;
    case 0x89: if (plain) IS(x->mod == 3 ? K_MOVRR : K_MOVST, 0, 0, 0); if (x->pf == P66) IS(x->mod != 3 ? K_MOVST : K_MOV16, 0, 0, 0); x->rd = 0; return;
    case 0x8B: if (plain) IS(x->mod == 3 ? K_MOVRR : K_MOVLD, 0, 0, 0); if (x->pf == P66) IS(x->mod != 3 ? K_MOVLD : K_MOV16, 0, 0, 0); x->rd = 0; return;
    case 0x8D: if (plain && x->mod != 3) IS(K_LEA, 0, 0, 0); return;
    case 0x8F: x->rd = 0; return;
    case 0x90: IS(K_NOP, 0, 0, 0);
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: if (plain) { x->reg = 0; x->rm = op & 7; IS(K_XCHGR, 0, 0, 0); } return;
    case 0x98: if (plain) IS(K_CWDE, 0, 0, 0); return;
    case 0x99: if (plain) IS(K_CDQ, 0, 0, 0); return;
    case 0x9B: x->rd = 0; return;
    case 0x9F: IS(K_LAHF, F_CF | F_PF | F_ZF | F_SF, 0, 1);
    case 0xA4: case 0xA5: case 0xAA: case 0xAB: if (plain) IS(K_STR1, 0, 0, 0); x->rd = 0; return;
    case 0xA6: case 0xA7: case 0xAC: case 0xAD: case 0xAE: case 0xAF: x->rd = 0; return;     /* (a count of 0 leaves the flags) */
    case 0xA0: case 0xA1: if (plain) { x->disp = x->imm; x->reg = 0; x->op = op == 0xA0 ? 0x8A : 0x8B; IS(K_MOVLD, 0, 0, 0); } return;
    case 0xA2: case 0xA3: if (plain) { x->disp = x->imm; x->reg = 0; x->op = op == 0xA2 ? 0x88 : 0x89; IS(K_MOVST, 0, 0, 0); } return;
    case 0xA8: if (plain) IS(K_TEST8, 0, F_ALL, 0); return;
    case 0xA9: if (plain) IS(K_TEST, 0, F_ALL, 0); if (x->pf == P66) IS(K_TEST16, 0, F_ALL, 0); return;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1:
        if (plain && (op & 1) && (x->reg == 4 || x->reg == 5 || x->reg == 7)) {
            if (op == 0xD1) x->imm = 1;
            x->imm &= 31;
            if (!x->imm) IS(x->mod == 3 ? K_NOP : K_STEP, 0, 0, x->mod != 3);
            IS(K_SHI, 0, F_ALL, 0);
        }
        if (plain && (op & 1) && x->reg < 2) { if (op == 0xD1) x->imm = 1; x->imm &= 31; IS(K_ROT, 0, 0, 0); }
        x->rd = x->reg == 2 || x->reg == 3 ? F_ALL : 0;       /* (a count of 0 leaves the flags) */
        return;
    case 0xD3: if (plain && (x->reg == 4 || x->reg == 5 || x->reg == 7)) IS(K_SHC, 0, 0, 0); if (plain && x->reg < 2) IS(K_ROT, 0, 0, 0); x->rd = x->reg == 2 || x->reg == 3 ? F_ALL : 0; return;    /* (its flags: see analyse) */
    case 0xD2: x->rd = x->reg == 2 || x->reg == 3 ? F_ALL : 0; return;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: if (plain) IS(K_MOVI, 0, 0, 0); return;
    case 0xC2: case 0xC3: if (!(x->pf & P66)) IS(K_RET, 0, 0, 0); IS(K_END, F_ALL, 0, 0);
    case 0xC6: case 0xC7: if (x->reg) return; if (plain || x->pf == P66) IS(K_MOVMI, 0, 0, 0); return;
    case 0xC9: if (plain) IS(K_LEAVE, 0, 0, 0); return;
    case 0xE8: if (x->pf & P66) IS(K_END, F_ALL, 0, 0); x->imm += x->next; IS(K_CALL, 0, 0, 0);
    case 0xE9: case 0xEB: if (x->pf & P66) IS(K_END, F_ALL, 0, 0); x->imm += x->next; IS(K_JMP, 0, 0, 0);
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xCC: case 0xCD: case 0xCE: case 0xCF: case 0xF4: case 0xF1: case 0xEA: case 0x9A: case 0xCA: case 0xCB: IS(K_END, F_ALL, 0, 0);
    case 0xF6: if (plain && x->reg < 2) IS(K_TEST8, 0, F_ALL, 0); if (plain && x->reg == 2) IS(K_NOT8, 0, 0, 0); x->rd = 0; return;
    case 0xF7:
        if (x->pf == P66 && x->reg < 2) IS(K_TEST16, 0, F_ALL, 0);
        if (!plain) { x->rd = 0; return; }
        if (x->reg < 2) IS(K_TEST, 0, F_ALL, 0);
        if (x->reg == 2) IS(K_NOT, 0, 0, 0);
        if (x->reg == 3) IS(K_NEG, 0, F_ALL, 0);
        if (x->reg == 4 || x->reg == 5) IS(K_MUL1, 0, F_ALL, 0);
        IS(K_DIV, 0, 0, 1);
    case 0xFE: if (plain && x->reg < 2) IS(K_INCDECN, 0, F_ALL & ~F_CF, 0); return;
    case 0xFF:
        if (x->reg == 2 || x->reg == 4) { if (plain) IS(x->reg == 2 ? K_CALLI : K_JMPI, 0, 0, 0); IS(K_END, F_ALL, 0, 0); }
        if (x->reg == 3 || x->reg == 5) IS(K_END, F_ALL, 0, 0);
        if (x->pf == P66 && x->reg < 2) IS(K_INCDECN, 0, F_ALL & ~F_CF, 0);
        if (!plain) return;
        if (x->reg < 2) IS(K_INCDEC, 0, F_ALL & ~F_CF, 0);
        if (x->reg == 6) IS(K_PUSHM, 0, 0, 0);
        return;
    default: return;
    }
}

/* Compiled code passes no flags into a function or out of one. The C library's hand-written helpers do (__fload_withFB's
 * callers test ZF, and call others that test it): always the flags of a cmp or test, which no compiler leaves unread
 * before a return. So: at a call or a return only a cmp's or test's flags are kept, in CPU (weak()); an inc or a shift
 * there needs none. USF_JIT_RETFLAGS=1 (tests: whole functions against the interpreter) keeps all. */
static int ret_flags;
/* may the flags be read from here on before they are written? (a short look at the code there) */
static int flags_live_at(u32 eip, int budget) {
    int live = F_ALL;
    I x;
    while (budget-- > 0) {
        if (!decode(eip, &x)) return live;
        classify(&x);
        if (x.kind == K_CALL || x.kind == K_CALLI || x.kind == K_RET) return ret_flags ? live : 0;
        if (x.rd & live) return live;
        live &= ~x.wr;
        if (!live) return 0;
        if (x.kind == K_JMP) { eip = x.imm; continue; }
        if (x.kind == K_JCC) { if (flags_live_at(x.imm, budget / 2) & live) return live; }
        if (x.kind == K_END || x.kind == K_JMPI) return live;
        eip = x.next;
    }
    return live;
}

/* ---- the ARM condition for an x86 condition after a flag-setting instruction of a kind ---- */
#define NOWAY (-1)
#define FC_E (-2)                                             /* equal or unordered: two conditions */
#define FC_NE (-3)
static int armcc(int kind, int cc) {
    static const int8_t s[16] = {C_VS, C_VC, C_LO, C_HS, C_EQ, C_NE, C_LS, C_HI, C_MI, C_PL, NOWAY, NOWAY, C_LT, C_GE, C_LE, C_GT};
    static const int8_t a[16] = {C_VS, C_VC, C_HS, C_LO, C_EQ, C_NE, NOWAY, NOWAY, C_MI, C_PL, NOWAY, NOWAY, C_LT, C_GE, C_LE, C_GT};
    static const int8_t l[16] = {C_NEVER, C_ALWAYS, C_NEVER, C_ALWAYS, C_EQ, C_NE, C_EQ, C_NE, C_MI, C_PL, NOWAY, NOWAY, C_MI, C_PL, C_LE, C_GT};
    static const int8_t i[16] = {C_VS, C_VC, NOWAY, NOWAY, C_EQ, C_NE, NOWAY, NOWAY, C_MI, C_PL, NOWAY, NOWAY, C_LT, C_GE, C_LE, C_GT};
    static const int8_t f[16] = {C_NEVER, C_ALWAYS, C_LT, C_GE, FC_E, FC_NE, C_LE, C_GT, C_NEVER, C_ALWAYS, C_VS, C_VC, C_NEVER, C_ALWAYS, FC_E, FC_NE};
    switch (kind) {
    case N_SUB: return s[cc];
    case N_ADD: return a[cc];
    case N_LOGIC: return l[cc];
    case N_INC: return i[cc];
    case N_FCMP: return f[cc];
    case N_SHIFT: return cc == 4 ? C_EQ : cc == 5 ? C_NE : cc == 8 ? C_MI : cc == 9 ? C_PL : NOWAY;
    default: return NOWAY;
    }
}
static int alu_of(const I *x) { return x->op < 0x40 ? x->op >> 3 : x->reg; }
static int producer_kind(const I *x) {
    switch (x->kind) {
    case K_ALU: case K_ALU8: { int a = alu_of(x); return a == 0 ? N_ADD : a == 5 || a == 7 ? N_SUB : N_LOGIC; }
    case K_ALU16: { int a = alu_of(x); return a == 0 ? N_ADD : a == 5 || a == 7 ? N_SUB : N_LOGIC; }
    case K_NEG: return N_SUB;
    case K_TEST: case K_TEST8: case K_TEST16: case K_BSX: return N_LOGIC;
    case K_SHI: return N_SHIFT;
    case K_INCDEC: case K_INCDECN: return N_INC;
    case K_LOCK: return x->op == 0x0F ? (x->op2 == 0xC1 ? N_ADD : N_SUB) : x->op == 0xFF ? N_INC : alu_of(x) == 0 ? N_ADD : alu_of(x) == 5 ? N_SUB : N_LOGIC;
    case K_CX8: return N_SUB;
    case K_COMI: return N_FCMP;
    case K_ADCSBB: return alu_of(x) == 2 ? N_ADD : N_SUB;
    case K_FCOMI: return N_FCMP;
    default: return N_NONE;
    }
}
static int cc_of(const I *x) { return (x->op == 0x0F ? x->op2 : x->op) & 15; }

/* ---- one unit ---- */
static I in[MAXI];
static int nin;

static void to_step(I *x) { x->kind = K_STEP; x->rd = F_ALL; x->wr = 0; x->cl = 1; }

/* do the first instructions of a function read flags of its caller? */
static int entry_reads(u32 eip) {
    I x;
    if (usf_is_native(eip)) return 0;
    for (int k = 0; k < 8 && decode(eip, &x); k++, eip = x.next) {
        classify(&x);
        if (x.rd & F_ALL) return 1;
        if (x.wr || x.kind == K_CALL || x.kind == K_CALLI || x.kind == K_RET || x.kind == K_JMP || x.kind == K_JMPI || x.kind == K_END) return 0;
    }
    return 0;
}
/* does the code at eip return (or call such a function) before it sets flags? */
static int returns(u32 eip) {
    I x;
    for (int k = 0; k < 12; k++) {
        if (usf_is_native(eip) || !decode(eip, &x)) return 0;
        classify(&x);
        if (x.kind == K_RET) return 1;
        if (x.kind == K_CALL) return entry_reads(x.imm);
        if (x.rd || x.wr || x.kind == K_CALLI || x.kind == K_JMPI || x.kind == K_END) return 0;
        eip = x.kind == K_JMP ? x.imm : x.next;
    }
    return 0;
}
static int weak(int i) {                                      /* a cmp or test whose flags may leave with a return */
    const I *x = &in[i];
    if (x->kind == K_ALU || x->kind == K_ALU8 || x->kind == K_ALU16) { if (alu_of(x) != 7) return 0; }
    else if (x->kind != K_TEST && x->kind != K_TEST8 && x->kind != K_TEST16) return 0;
    for (int j = i + 1; j < nin; j++) {
        const I *y = &in[j];
        if (y->kind == K_JCC && returns(y->imm)) return 1;
        if (y->kind == K_RET) return 1;
        if (y->kind == K_CALL) return entry_reads(y->imm);
        if (y->kind == K_JMP) return returns(y->imm);
        if (y->wr || y->kind == K_CALLN || y->kind == K_CALLI || y->kind == K_JMPI) return 0;
    }
    return returns(in[nin - 1].next);
}

/* reads the unit's instructions, decides what happens to the flags. Returns 0 when there is nothing to translate. */
static int analyse(u32 eip) {
    int after_call = 0, end_live = 0;
    u32 e = eip;
    nin = 0;
    while (nin < MAXI) {
        I *x = &in[nin];
        if (e - eip > 3000u || !decode(e, x)) break;
        classify(x);
        int fp = x->op >= 0xD8 && x->op <= 0xDF && x->kind != K_END;
        if (x->kind == K_END || (after_call && fp)) break;    /* (after a native call the x87 stack's top is not known) */
        if (x->kind == K_CALL && usf_is_native(x->imm)) { x->kind = K_CALLN; x->cl = 1; after_call = 1; }
        nin++;
        e = x->next;
        if (x->kind == K_JMP || x->kind == K_JMPI || x->kind == K_CALL || x->kind == K_CALLI || x->kind == K_RET) break;
    }
    if (!nin) return 0;
    I *z = &in[nin - 1];
    if (z->kind == K_JMP) end_live = usf_is_native(z->imm) ? 0 : flags_live_at(z->imm, 24);
    else if (z->kind == K_CALL || z->kind == K_CALLI || z->kind == K_RET) end_live = ret_flags ? F_ALL : 0;
    else if (z->kind == K_JMPI) end_live = in[0].at < 0x02000000u || in[0].at >> 24 == 0x10 ? F_ALL : 0;    /* a switch: its cases are not looked at */
    else end_live = flags_live_at(z->next, 24);
    int live = end_live;
    for (int i = nin - 1; i >= 0; i--) {
        I *x = &in[i];
        x->live = (uint8_t)live;
        int need = live & x->wr;
        if ((x->kind == K_INCDEC || x->kind == K_INCDECN) && (live & F_CF)) x->rd = F_CF;      /* taken along */
        else if (x->kind == K_LOCK && x->op == 0xFF && (live & F_CF)) to_step(x);
        else if ((x->kind == K_SHC || x->kind == K_SHD) && live) to_step(x);
        else if (x->kind == K_ROT && (live & (F_CF | F_OF))) to_step(x);
        else if (x->kind == K_CX8 && (live & ~F_ZF)) to_step(x);
        else if ((x->kind == K_IMUL2 || x->kind == K_MUL1) && need) to_step(x);
        if (x->kind == K_JCC) live |= x->rd | (x->imm - eip < 3000u && x->imm >= eip && x->imm < e ? F_ALL & flags_live_at(x->imm, 16) : flags_live_at(x->imm, 16));
        else live = (live & ~x->wr) | x->rd;
    }
    /* whose flags must also go to CPU: read where the ARM flags are gone, or cannot express the condition */
    for (int i = 0; i < nin; i++) {
        I *x = &in[i];
        int l = x->live & x->wr, pk = producer_kind(x), nz = 1;
        x->mem = 0;
        if (!l || x->kind == K_STEP) continue;
        if ((x->kind == K_INCDEC || x->kind == K_INCDECN) && (x->live & F_CF)) x->mem = 1;
        for (int j = i + 1; j < nin && l && !x->mem; j++) {
            I *y = &in[j];
            if (y->rd & l) {
                if (y->kind == K_STEP || !nz) x->mem = 1;
                else if (y->kind == K_LAHF) x->mem = pk != N_FCMP;
                else if (armcc(pk, y->kind == K_ADCSBB || y->kind == K_INCDEC || y->kind == K_INCDECN ? 2 : cc_of(y)) == NOWAY) x->mem = 1;
            }
            if (y->kind == K_JCC && (flags_live_at(y->imm, 16) & l)) x->mem = 1;
            if (y->cl || y->wr) nz = 0;
            l &= ~y->wr;
        }
        if (l & end_live) x->mem = 1;
        if (x->mem && x->kind == K_CX8) to_step(x);
    }
    if (!ret_flags) for (int i = 0; i < nin; i++) if (weak(i)) { in[i].live = F_ALL; in[i].mem = 1; }
    return 1;
}

static void exit_to(uint32_t *site, u32 to, int kind) {       /* the code that leaves for `to`; site: where to put a direct jump */
    mov_i(0, to);
    mov_i(1, (u32)kind);
    if (site) { int64_t d = (char *)site - (char *)o; E(0x10000000u | ((u32)d & 3) << 29 | ((u32)(d >> 2) & 0x7FFFFu) << 5 | 2u); }     /* adr x2, site */
    uint32_t *b = hole();
    b_to(b, exit_code);
}
static void leave_to(u32 to) {                                /* ends the unit: to block `to`, linked later */
    xflush();
    uint32_t *site = hole();
    *site = 0x14000001u;                                      /* b .+4 until the target is translated */
    exit_to(site, to, JX_LINK);
}
static void side_exit(int cond, u32 to) {                     /* b.cond to a stub at the end */
    stubs[nstubs].site = hole();
    stubs[nstubs].to = to;
    stubs[nstubs].dirty = xdirty;
    stubs[nstubs].qd = qdirty;
    stubs[nstubs].top = (uint8_t)xtop;
    stubs[nstubs].two = (uint8_t)cond;
    nstubs++;
}
static void lookup(int kind) {                                /* w0 = where to go; through the table */
    E(0x12000000u | (JC_BITS - 1) << 10 | 0u << 5 | 9u);      /* and w9, w0, #mask */
    E(0xF8607800u | 9u << 16 | 29u << 5 | 10u);               /* ldr x10, [x29, x9, lsl #3] */
    rr(SUBS, ZR, 10, 0);
    uint32_t *miss = hole();
    E(0x8B400000u | 10u << 16 | 32u << 10 | 29u << 5 | 10u);  /* add x10, x29, x10, lsr #32 */
    E(0xD61F0000u | 10u << 5);
    bcond_to(miss, C_NE, o);
    mov_i(1, (u32)kind);
    uint32_t *b = hole();
    b_to(b, exit_code);
}

static uint32_t cc_helper(CPU *c, uint32_t cc) {
    uint32_t k = c->fk, r = c->fr, a = c->fa, b = c->fb, v;
    switch (cc >> 1) {
    case 0: v = CC_O(k, r, a, b); break;
    case 1: v = CC_B(k, r, a, b); break;
    case 2: v = CC_E(k, r, a, b); break;
    case 3: v = CC_BE(k, r, a, b); break;
    case 4: v = CC_S(k, r, a, b); break;
    case 5: v = CC_P(k, r, a, b); break;
    case 6: v = CC_L(k, r, a, b); break;
    default: v = CC_LE(k, r, a, b); break;
    }
    return (v != 0) ^ (cc & 1);
}
/* the condition as an ARM one; when the flags are in CPU, asks for it: w0 (then "not zero" means true) */
static int condition(int cc) {
    int k = nz ? armcc(nz, cc) : NOWAY;
    if (k != NOWAY) return k;
    qout(qdirty);
    qval = qdirty = 0;
    E(0xAA0003E0u | 27u << 16);
    mov_i(1, (u32)cc);
    call_c((void *)cc_helper);                                /* the x86 and x87 registers are in registers C keeps */
    hp_ok = 0;
    nz = N_NONE;
    sub_i(ZR, 0, 0, 1, 17);                                   /* cmp w0, #0 */
    return C_NE;
}
static void cond_to_reg(int cc, int d) {                      /* d = 0 or 1 */
    int k = condition(cc);
    if (k == C_ALWAYS || k == C_NEVER) mov_i(d, k == C_ALWAYS);
    else if (k == FC_E) { cset(d, C_EQ); E(0x1A9F0400u | (u32)C_VC << 12 | (u32)d << 5 | (u32)d); }            /* csinc d, d, wzr, vc */
    else if (k == FC_NE) { cset(d, C_NE); csel(d, d, ZR, C_VC); }
    else cset(d, k);
}

static void do_alu(const I *x) {
    int a = alu_of(x), f = (x->live & F_ALL) != 0, s, d, isimm = x->op >= 0x80 || (x->op & 7) == 5;
    M m = {0, 0, 0};
    int memdst = 0;
    if (isimm) {
        if (x->op < 0x40) d = W(0);
        else if (x->mod == 3) d = W(x->rm);
        else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; memdst = a != 7; }
        s = -1;
    } else if (x->op & 2) { s = rm32(x, 9); d = W(x->reg); }
    else {
        s = W(x->reg);
        if (x->mod == 3) d = W(x->rm);
        else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; memdst = a != 7; }
    }
    int res = a == 7 ? (x->mem ? 10 : ZR) : d, keep_a = d, keep_b = s;
    if (f && x->mem && a != 1 && a != 4 && a != 6) {          /* the operands as they were */
        if (res == d) { mov_r(11, d); keep_a = 11; }
        if (s >= 0 && s == d) keep_b = keep_a;
        else if (s >= 0 && s == res) { mov_r(12, s); keep_b = 12; }
        else if (s < 0) { mov_i(12, x->imm); keep_b = 12; }
    }
    switch (a) {
    case 0: if (s >= 0) rr(f ? ADDS : ADD, d, d, s); else add_i(d, d, x->imm, f, 13); break;
    case 5: if (s >= 0) rr(f ? SUBS : SUB, d, d, s); else sub_i(d, d, x->imm, f, 13); break;
    case 7: if (!f) break; if (s >= 0) rr(SUBS, res, d, s); else sub_i(res, d, x->imm, 1, 13); break;
    case 4:
        if (s >= 0) rr(f ? ANDS : AND, d, d, s);
        else if (x->imm == 0xFFFFFFFFu) { if (f) rr(ANDS, ZR, d, d); }
        else if (!x->imm) { mov_i(d, 0); if (f) rr(ANDS, ZR, d, d); }
        else logic_i(f ? ANDS : AND, d, d, x->imm, 13);
        break;
    default:                                                  /* or, xor */
        if (s >= 0) { if (a == 6 && s == d) mov_i(d, 0); else rr(a == 1 ? ORR : EOR, d, d, s); }
        else if (x->imm == 0xFFFFFFFFu) { if (a == 1) mov_i(d, x->imm); else rr(0x2A200000u, d, ZR, d); }
        else if (x->imm) logic_i(a == 1 ? ORR : EOR, d, d, x->imm, 13);
        if (f) rr(ANDS, ZR, d, d);
    }
    if (memdst) st(4, d, m);
    else if (a != 7) wrote(d - 19);
    if (f) {
        nz = a == 0 ? N_ADD : a == 5 || a == 7 ? N_SUB : N_LOGIC;
        if (x->mem) mem_flags(a == 0 ? FK_ADD : a == 5 || a == 7 ? FK_SUB : FK_LOGIC, res, a == 1 || a == 4 || a == 6 ? -1 : keep_a, a == 1 || a == 4 || a == 6 ? -1 : keep_b);
    }
}
/* the ARM carry flag = x86's CF (adc) or its opposite (sbb: ARM subtracts "not C") */
static void carry(int sbb) {
    if (nz == (sbb ? N_SUB : N_ADD)) return;
    if (nz == N_SUB || nz == N_ADD) {                         /* the other way round */
        E(0xD53B4200u | 17u);                                 /* mrs x17, nzcv */
        logic_i(EOR, 17, 17, 0x20000000u, 13);
        E(0xD51B4200u | 17u);
        return;
    }
    if (nz == N_LOGIC) { rr(sbb ? SUBS : ADDS, ZR, ZR, ZR); return; }                     /* CF = 0 */
    cond_to_reg(2, 8);
    if (sbb) rr(SUBS, ZR, ZR, 8); else sub_i(ZR, 8, 1, 1, 13);
}
static void do_adcsbb(const I *x) {
    int sbb = alu_of(x) == 3, f = (x->live & F_ALL) != 0, s, d, isimm = x->op >= 0x80 || (x->op & 7) == 5, memdst = 0;
    M m = {0, 0, 0};
    carry(sbb);
    if (isimm) {
        if (x->op < 0x40) d = W(0);
        else if (x->mod == 3) d = W(x->rm);
        else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; memdst = 1; }
        if (x->imm) { mov_i(12, x->imm); s = 12; } else s = ZR;
    } else if (x->op & 2) { s = rm32(x, 9); d = W(x->reg); }
    else {
        s = W(x->reg);
        if (x->mod == 3) d = W(x->rm);
        else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; memdst = 1; }
    }
    int ka = d, kb = s;
    if (x->mem) { mov_r(11, d); ka = 11; if (s == d) kb = 11; else if (s == ZR) { mov_i(12, 0); kb = 12; } }
    rr((sbb ? 0x5A000000u : 0x1A000000u) | (f ? 0x20000000u : 0), d, d, s);
    if (memdst) st(4, d, m); else wrote(d - 19);
    if (f) { nz = sbb ? N_SUB : N_ADD; if (x->mem) mem_flags(sbb ? FK_SBB : FK_ADC, d, ka, kb); }
}
/* 8 and 16 bits: the operation on the upper end of the registers sets ARM's flags as x86's */
static int getn(int bits, int r, int t) { if (bits == 8) return get8(r, t); ubfx(t, W(r), 0, 16); return t; }
static void putn(int bits, int r, int s) { if (bits == 8) put8(r, s); else { bfi(W(r), s, 0, 16); wrote(r); } }
static void do_alun(const I *x, int bits) {
    int a = alu_of(x), isimm = x->op >= 0x80 || (x->op & 6) == 4, f = (x->live & F_ALL) != 0, dr = -1, size = bits / 8;
    u32 k = 32u - (u32)bits, mask = bits == 8 ? 0xFFu : 0xFFFFu, imm = x->imm & mask;
    M m = {0, 0, 0};
    if (a == 7 && !f) return;
    if (!isimm && x->op & 2) {
        dr = x->reg;
        if (x->mod == 3) getn(bits, x->rm, 11); else ld(size, 0, 11, addr(x, 11));
    } else {
        if (!isimm) getn(bits, x->reg, 11);
        if (isimm && x->op < 0x40) dr = 0; else if (x->mod == 3) dr = x->rm; else { m = addr(x, 8); ld(size, 0, 9, m); }
    }
    if (dr >= 0) getn(bits, dr, 9);
    if (isimm) { if (imm) mov_i(11, imm); else mov_r(11, ZR); }
    if (f && x->mem) mov_r(14, 9);
    if (a == 0 || a == 5 || a == 7) {
        if (f) {
            lsl_i(10, 9, k);
            E((a == 0 ? ADDS : SUBS) | 11u << 16 | k << 10 | 10u << 5 | 12u);
            if (a != 7 || x->mem) lsr_i(9, 12, k);
        } else rr(a == 0 ? ADD : SUB, 9, 9, 11);
    } else {
        rr(a == 1 ? ORR : a == 4 ? AND : EOR, 9, 9, 11);
        if (f) { lsl_i(12, 9, k); rr(ANDS, ZR, 12, 12); }
    }
    if (a != 7) { if (dr >= 0) putn(bits, dr, 9); else st(size, 9, m); }
    if (f) {
        nz = a == 0 ? N_ADD : a == 5 || a == 7 ? N_SUB : N_LOGIC;
        if (x->mem) {
            mf_size = size;
            if (a == 0 || a == 5 || a == 7) mem_flags(a == 0 ? FK_ADD : FK_SUB, 9, 14, 11); else mem_flags(FK_LOGIC, 9, -1, -1);
            mf_size = 4;
        }
    }
}
static void do_incdec(const I *x, int bits) {
    int dec = x->op == 0xFF || x->op == 0xFE ? x->reg == 1 : x->op >= 0x48, f = (x->live & (F_ALL & ~F_CF)) != 0, mm = 0, d = 9, r = -1, size = bits / 8;
    M m = {0, 0, 0};
    if (f && x->mem) { if (x->live & F_CF) cond_to_reg(2, 12); else mov_i(12, 0); }        /* CF stays: it goes along in CPU */
    if (x->op < 0x50) r = x->op & 7; else if (x->mod == 3) r = x->rm; else { m = addr(x, 8); ld(size, 0, 9, m); mm = 1; }
    if (bits == 32) {
        if (r >= 0) d = W(r);
        if (dec) sub_i(d, d, 1, f, 13); else add_i(d, d, 1, f, 13);
    } else {
        u32 k = 32u - (u32)bits;
        if (r >= 0) getn(bits, r, 9);
        if (f) { lsl_i(9, 9, k); mov_i(13, 1u << k); rr(dec ? SUBS : ADDS, 9, 9, 13); lsr_i(9, 9, k); }
        else if (dec) sub_i(9, 9, 1, 0, 13); else add_i(9, 9, 1, 0, 13);
    }
    if (mm) st(size, d, m); else if (bits == 32) wrote(r); else putn(bits, r, 9);
    if (f) { nz = N_INC; if (x->mem) { mf_size = size; mem_flags(dec ? FK_DEC : FK_INC, d, 12, 12); mf_size = 4; } }
}
/* lock ..., xadd, cmpxchg on memory: ARMv8.1's atomics (at odd addresses the fault handler does them: unaligned.c) */
static void host_addr(const I *x) {                           /* x8 = the operand's host address */
    int keep = hp_use;
    hp_use = 0;
    M m = addr(x, 8);
    hp_use = keep;
    E(0x8B204000u | (u32)m.reg << 16 | 28u << 5 | 8u);        /* add x8, x28, w, uxtw */
}
static void do_lock(const I *x) {
    int f = (x->live & x->wr) != 0;
    if (x->op == 0x0F && x->op2 == 0xB1) {                    /* cmpxchg: if [m] == eax then [m] = r else eax = [m] */
        int src = W(x->reg);
        host_addr(x);
        mov_r(11, W(0));
        mov_r(10, W(0));
        E(0x88E0FC00u | 10u << 16 | 8u << 5 | (u32)src);      /* casal w10, src, [x8] */
        if (f) { rr(SUBS, x->mem ? 12 : ZR, 11, 10); nz = N_SUB; }
        mov_r(W(0), 10);
        if (f && x->mem) mem_flags(FK_SUB, 12, 11, 10);
        return;
    }
    int a = x->op == 0x0F ? 0 : x->op == 0xFF ? (x->reg ? 5 : 0) : alu_of(x), inc = x->op == 0xFF;
    host_addr(x);
    if (x->op == 0x0F || x->op < 0x40) mov_r(11, W(x->reg)); else mov_i(11, inc ? 1u : x->imm);
    if (a == 5) { rr(SUB, 9, ZR, 11); E(0xB8E00000u | 9u << 16 | 8u << 5 | 10u); }                /* ldaddal w9, w10, [x8] */
    else if (a == 0) E(0xB8E00000u | 11u << 16 | 8u << 5 | 10u);
    else if (a == 1) E(0xB8E03000u | 11u << 16 | 8u << 5 | 10u);                                   /* ldsetal */
    else if (a == 6) E(0xB8E02000u | 11u << 16 | 8u << 5 | 10u);                                   /* ldeoral */
    else { rr(0x2A200000u, 9, ZR, 11); E(0xB8E01000u | 9u << 16 | 8u << 5 | 10u); }                /* ldclral with ~r */
    if (f) {
        if (a == 0 || a == 5) rr(a == 0 ? ADDS : SUBS, 12, 10, 11);
        else { rr(a == 1 ? ORR : a == 6 ? EOR : AND, 12, 10, 11); rr(ANDS, ZR, 12, 12); }
        nz = inc ? N_INC : a == 0 ? N_ADD : a == 5 ? N_SUB : N_LOGIC;
    }
    if (x->op == 0x0F) { mov_r(W(x->reg), 10); wrote(x->reg); }
    if (f && x->mem) {
        if (inc) { mov_i(13, 0); mem_flags(a ? FK_DEC : FK_INC, 12, 13, 13); }
        else mem_flags(a == 0 ? FK_ADD : a == 5 ? FK_SUB : FK_LOGIC, 12, a == 0 || a == 5 ? 10 : -1, a == 0 || a == 5 ? 11 : -1);
    }
}

static void do_x87(const I *x) {
    u32 op = x->op, r = x->reg;
    static const u32 A[8] = {0x1E602800u, 0x1E600800u, 0, 0, 0x1E603800u, 0x1E603800u, 0x1E601800u, 0x1E601800u};       /* add mul - - sub subr div divr */
    if (x->mod == 3) {
        if (op == 0xD8 || op == 0xDC || op == 0xDE) {
            int i = x->rm, s0 = xr(0), si = xr(i);
            int dst = op == 0xD8 ? 0 : i, a = s0, b = si, rev = r & 1 && r > 3;
            if (op != 0xD8) { a = si; b = s0; if (r > 3) rev = !rev; }                    /* DC / DE: the two forms are swapped */
            if (rev) { int t = a; a = b; b = t; }
            int d = xw(dst);
            rr(A[r], d, a, b);
            xprec(d);
            if (op == 0xDE) xpop();
            return;
        }
        if (op == 0xDD) { int s = xr(0); if (x->rm) { int d = xw(x->rm); E(0x1E604000u | (u32)s << 5 | (u32)d); } if (r == 3) xpop(); return; }
        /* D9 */
        if (r == 0) { int s = xr(x->rm); xtop = (xtop + 7) & 7; int d = xw(0); if (d != s) E(0x1E604000u | (u32)s << 5 | (u32)d); return; }
        if (r == 1) { int a = xr(0), b = xr(x->rm); if (a != b) { E(0x1E604000u | (u32)a << 5 | 0u); E(0x1E604000u | (u32)b << 5 | (u32)a); E(0x1E604000u | 0u << 5 | (u32)b); xw(0); xw(x->rm); } return; }
        if (r == 4) { int s = xr(0); xw(0); E((x->rm ? 0x1E60C000u : 0x1E614000u) | (u32)s << 5 | (u32)s); return; }
        if (r == 7) { int s = xr(0); xw(0); E(0x1E61C000u | (u32)s << 5 | (u32)s); xprec(s); return; }
        xtop = (xtop + 7) & 7;
        E((x->rm ? 0x2F00E400u : 0x1E6E1000u) | (u32)xw(0));  /* fldz, fld1 */
        return;
    }
    if (op == 0xD9 && r == 5) { ld(2, 0, 8, addr(x, 8)); E(0x79000000u | OFF(fpu_cw) / 2 << 10 | 27u << 5 | 8u); return; }
    if (op == 0xD9 && r == 7) { M m = addr(x, 8); E(0x79400000u | OFF(fpu_cw) / 2 << 10 | 27u << 5 | 9u); st(2, 9, m); return; }
    if (op == 0xD8 || op == 0xDC) {
        int s0 = xr(0), a = s0, b = 0;
        ldf(op == 0xD8 ? 4 : 8, 0, addr(x, 8));
        if (op == 0xD8) E(0x1E22C000u);                       /* fcvt d0, s0 */
        if (r & 1 && r > 3) { a = 0; b = s0; }
        xw(0);
        rr(A[r], s0, a, b);
        xprec(s0);
        return;
    }
    if (r == 0) {                                             /* loads: float, double, int32, int16 */
        M m = addr(x, 8);
        if (op == 0xD9 || op == 0xDD) {
            ldf(op == 0xD9 ? 4 : 8, 0, m);
            xtop = (xtop + 7) & 7;
            int d = xw(0);
            E((op == 0xD9 ? 0x1E22C000u : 0x1E604000u) | (u32)d);
        } else {
            if (op == 0xDB) ld(4, 0, 9, m); else ld(2, 1, 9, m);
            xtop = (xtop + 7) & 7;
            E(0x1E620000u | 9u << 5 | (u32)xw(0));            /* scvtf d, w9 */
        }
        return;
    }
    int s = xr(0);                                            /* fst, fstp */
    M m = addr(x, 8);
    if (op == 0xD9) { E(0x1E624000u | (u32)s << 5); stf(4, 0, m); } else stf(8, s, m);
    if (r == 3) xpop();
}

/* a call of a Windows function or of lifted code */
extern void (*usf_native_fn(uint32_t target))(CPU *);
static void do_native_call(const I *x) {
    xflush();
    mov_i(8, x->next);
    push(8);
    regs_out();
    E(0xF9400000u | OFF(interp) / 8 << 10 | 27u << 5 | 9u);   /* ldr x9, [x27, #interp] */
    mov_i(10, 1);
    E(0xB9000000u | (u32)offsetof(IFrame, native) / 4 << 10 | 9u << 5 | 10u);
    E(0xAA0003E0u | 27u << 16);
    void (*fn)(CPU *) = usf_native_fn(x->imm);
    if (fn) call_c((void *)fn);
    else { mov_i(1, x->imm); call_c((void *)usf_native_call); }
    E(0xF9400000u | OFF(interp) / 8 << 10 | 27u << 5 | 9u);
    E(0xB9000000u | (u32)offsetof(IFrame, native) / 4 << 10 | 9u << 5 | ZR);
    regs_in();
    hp_ok = 0;
    nz = N_NONE;
    xval = qval = 0;
}

static void do_div(const I *x) {                              /* edx:eax / r/m32; the odd cases are the interpreter's */
    qout(qdirty);
    qdirty = qval = 0;
    int s = rm32(x, 9);
    uint32_t *slow[3];
    int ns = 0;
    E(0xAA008000u | (u32)W(2) << 16 | (u32)W(0) << 5 | 10u);  /* orr x10, xeax, xedx, lsl #32 */
    if (x->reg == 6) {
        slow[ns++] = hole();                                  /* cbz s */
        slow[0][0] = 0x34000000u | (u32)s;
        E(0x9AC00800u | (u32)s << 16 | 10u << 5 | 11u);       /* udiv x11, x10, xs */
        E(0xD360FC00u | 11u << 5 | 12u);                      /* lsr x12, x11, #32 */
        slow[ns++] = hole();
        slow[1][0] = 0x35000000u | 12u;                       /* cbnz w12 */
        E(0x9B008000u | (u32)s << 16 | 10u << 10 | 11u << 5 | 12u);                       /* msub x12, x11, xs, x10 */
    } else {
        slow[ns++] = hole();
        slow[0][0] = 0x34000000u | (u32)s;
        E(0x93407C00u | (u32)s << 5 | 13u);                   /* sxtw x13, ws */
        E(0x9AC00C00u | 13u << 16 | 10u << 5 | 11u);          /* sdiv x11, x10, x13 */
        E(0x93407C00u | 11u << 5 | 12u);
        E(0xEB000000u | 12u << 16 | 11u << 5 | ZR);           /* cmp x11, x12 */
        slow[ns++] = hole();
        slow[1][0] = 0x54000000u | C_NE;
        E(0x9B008000u | 13u << 16 | 10u << 10 | 11u << 5 | 12u);
    }
    mov_r(W(0), 11);
    mov_r(W(2), 12);
    uint32_t *done = hole();
    for (int i = 0; i < ns; i++) *slow[i] |= ((u32)(o - slow[i]) & 0x7FFFFu) << 5;
    regs_out();
    E(0xAA0003E0u | 27u << 16);
    mov_i(1, x->at);
    call_c((void *)stepped);
    regs_in();
    b_to(done, o);
    hp_ok = 0;
    nz = N_NONE;
}

static int one(const I *x) {                                  /* 1: the unit ended with it */
    switch (x->kind) {
    case K_NOP: return 0;
    case K_ALU: do_alu(x); return 0;
    case K_ALU8: do_alun(x, 8); return 0;
    case K_ALU16: do_alun(x, 16); return 0;
    case K_ADCSBB: do_adcsbb(x); return 0;
    case K_TEST: {
        if (!(x->live & F_ALL)) return 0;
        int t = x->mem ? 10 : ZR;
        if (x->op == 0x85) rr(ANDS, t, rm32(x, 9), W(x->reg));
        else {
            int a = x->op == 0xA9 ? W(0) : rm32(x, 9);
            if (x->imm == 0xFFFFFFFFu || !x->imm) { mov_i(13, x->imm); rr(ANDS, t, a, 13); } else logic_i(ANDS, t, a, x->imm, 13);
        }
        nz = N_LOGIC;
        if (x->mem) mem_flags(FK_LOGIC, 10, -1, -1);
        return 0;
    }
    case K_TEST8: {
        if (!(x->live & F_ALL)) return 0;
        if (x->op == 0x84) {
            int b = get8(x->reg, 11), a;
            if (x->mod == 3) a = get8(x->rm, 9); else { ld(1, 0, 9, addr(x, 9)); a = 9; }
            rr(AND, 9, a, b);
        } else {
            int a;
            if (x->op == 0xA8) a = get8(0, 9); else if (x->mod == 3) a = get8(x->rm, 9); else { ld(1, 0, 9, addr(x, 9)); a = 9; }
            if (x->imm & 0xFFu) logic_i(AND, 9, a, x->imm & 0xFFu, 13); else mov_i(9, 0);
        }
        if (x->mem) { mf_size = 1; mem_flags(FK_LOGIC, 9, -1, -1); mf_size = 4; }
        lsl_i(9, 9, 24);
        rr(ANDS, ZR, 9, 9);
        nz = N_LOGIC;
        return 0;
    }
    case K_TEST16: {
        if (!(x->live & F_ALL)) return 0;
        if (x->op == 0x85) { rr(AND, 9, rm_n(x, 2, 9), W(x->reg)); }
        else { int a = x->op == 0xA9 ? W(0) : rm_n(x, 2, 9); mov_i(13, x->imm); rr(AND, 9, a, 13); }
        if (x->mem) { ubfx(9, 9, 0, 16); mf_size = 2; mem_flags(FK_LOGIC, 9, -1, -1); mf_size = 4; }
        lsl_i(9, 9, 16);
        rr(ANDS, ZR, 9, 9);
        nz = N_LOGIC;
        return 0;
    }
    case K_INCDEC: do_incdec(x, 32); return 0;
    case K_INCDECN: do_incdec(x, x->op == 0xFE ? 8 : 16); return 0;
    case K_SSE: if (!sse(x)) do_step(x); return 0;
    case K_COMI: {
        int d = x->pf & P66, y = ysrc(x, d ? 8 : 4), a = qr(x->reg);
        if (!(x->live & F_ALL)) return 0;
        V3(d ? 0x1E602000u : 0x1E202000u, 0, a, y);
        nz = N_FCMP;
        if (x->mem) { fcmp_bits(); mem_flags(FK_RAW, 11, -1, -1); }
        return 0;
    }
    case K_LAHF:
        if (nz != N_FCMP) { do_step(x); return 0; }
        fcmp_bits();
        logic_i(ORR, 11, 11, 2, 13);
        put8(4, 11);
        return 0;
    case K_MOV16: { int d = x->op & 2 ? x->reg : x->rm, t = x->op & 2 ? x->rm : x->reg; bfi(W(d), W(t), 0, 16); wrote(d); return 0; }
    case K_ROT: {
        int cl = x->op == 0xD3, d, mm = 0;
        M m = {0, 0, 0};
        if (!cl && !x->imm && x->mod == 3) return 0;
        if (x->mod == 3) d = W(x->rm); else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; mm = 1; }
        if (cl) { int by = W(1); if (!x->reg) { rr(SUB, 13, ZR, W(1)); by = 13; } rr(0x1AC02C00u, d, d, by); }        /* rol = ror by the negative */
        else E(0x13800000u | (u32)d << 16 | (x->reg ? x->imm : (32u - x->imm) & 31u) << 10 | (u32)d << 5 | (u32)d);
        if (mm) st(4, d, m); else wrote(d - 19);
        return 0;
    }
    case K_SHD: {                                             /* shld, shrd: 64 bits shifted, 32 kept */
        int right = x->op2 >= 0xAC, cl = x->op2 & 1, d, mm = 0;
        u32 k = x->imm & 31u;
        M m = {0, 0, 0};
        if (x->mod == 3) d = W(x->rm); else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; mm = 1; }
        if (!cl) { if (k) { if (right) E(0x13800000u | (u32)d << 16 | k << 10 | (u32)W(x->reg) << 5 | (u32)d); else E(0x13800000u | (u32)W(x->reg) << 16 | (32u - k) << 10 | (u32)d << 5 | (u32)d); } }
        else {
            mov_r(10, right ? d : W(x->reg));
            E(0xB3607C00u | (u32)(right ? W(x->reg) : d) << 5 | 10u);                              /* bfi x10, x, #32, #32 */
            logic_i(AND, 11, W(1), 31, 13);
            E((right ? 0x9AC02400u : 0x9AC02000u) | 11u << 16 | 10u << 5 | 10u);
            if (!right) E(0xD360FC00u | 10u << 5 | 10u);
            mov_r(d, 10);
        }
        if (mm) st(4, d, m); else wrote(d - 19);
        return 0;
    }
    case K_BSX: {                                             /* bsf, bsr: a source of 0 leaves the destination */
        int t = rm32(x, 9), d = W(x->reg);
        if (t != 9) mov_r(9, t);
        rr(ANDS, ZR, 9, 9);
        if (x->op2 == 0xBC) { E(0x5AC00000u | 9u << 5 | 10u); E(0x5AC01000u | 10u << 5 | 10u); }
        else { E(0x5AC01000u | 9u << 5 | 10u); logic_i(EOR, 10, 10, 31, 13); }
        csel(d, 10, d, C_NE);
        wrote(x->reg);
        nz = N_LOGIC;
        if (x->mem) mem_flags(FK_LOGIC, 9, -1, -1);
        return 0;
    }
    case K_NOT8:
        if (x->mod == 3) { get8(x->rm, 9); rr(0x2A200000u, 9, ZR, 9); put8(x->rm, 9); }
        else { M m = addr(x, 8); ld(1, 0, 9, m); rr(0x2A200000u, 9, ZR, 9); st(1, 9, m); }
        return 0;
    case K_LOCK: do_lock(x); return 0;
    case K_CX8:                                               /* if [m64] == edx:eax then [m64] = ecx:ebx else edx:eax = [m64] */
        host_addr(x);
        E(0xAA008000u | (u32)W(2) << 16 | (u32)W(0) << 5 | 10u);
        E(0xAA008000u | (u32)W(1) << 16 | (u32)W(3) << 5 | 11u);
        E(0xAA0003E0u | 10u << 16 | 12u);
        E(0xC8E0FC00u | 10u << 16 | 8u << 5 | 11u);           /* casal x10, x11, [x8] */
        E(0xEB000000u | 12u << 16 | 10u << 5 | ZR);
        nz = N_SUB;
        E(0xD360FC00u | 10u << 5 | (u32)W(2));
        mov_r(W(0), 10);
        return 0;
    case K_XCHGM: host_addr(x); E(0xB8E08000u | (u32)W(x->reg) << 16 | 8u << 5 | (u32)W(x->reg)); wrote(x->reg); return 0;       /* swpal */
    case K_STR1: {                                            /* movs, stos without rep */
        int size = x->op & 1 ? 4 : 1, movs = x->op < 0xA8;
        M di = {0, W(7), 0}, si = {0, W(6), 0};
        if (movs) ld(size, 0, 10, si);
        st(size, movs ? 10 : W(0), di);
        ldc(17, OFF(df));
        mov_i(9, (u32)size);
        E(SUB | 17u << 16 | (size == 4 ? 3u : 1u) << 10 | 9u << 5 | 9u);                           /* size - 2 * size * df */
        rr(ADD, W(7), W(7), 9);
        if (movs) rr(ADD, W(6), W(6), 9);
        return 0;
    }
    case K_FENCE: E(0xD5033BBFu); return 0;                   /* dmb ish */
    case K_PUSHR: { int r = W(x->op & 7); if (r == W(4)) { mov_r(8, r); r = 8; } push(r); return 0; }
    case K_PUSHI: if (x->imm) { mov_i(8, x->imm); push(8); } else push(ZR); return 0;
    case K_PUSHM: { int r = rm32(x, 9); if (r == W(4)) { mov_r(8, r); r = 8; } push(r); return 0; }
    case K_POPR: {
        int r = x->op & 7;
        M m = {0, W(4), 0};
        if (r == 4) { ld(4, 0, W(4), m); return 0; }
        ld(4, 0, W(r), m);
        add_i(W(4), W(4), 4, 0, 17);
        wrote(r);
        return 0;
    }
    case K_MOVRR: {
        int d = x->op & 2 ? x->reg : x->rm, s = x->op & 2 ? x->rm : x->reg;
        if (x->op & 1) { mov_r(W(d), W(s)); if (d != s) wrote(d); }
        else put8(d, get8(s, 9));
        return 0;
    }
    case K_MOVLD: {
        if (x->pf & P66) { ld(2, 0, 9, addr(x, 9)); bfi(W(x->reg), 9, 0, 16); wrote(x->reg); }
        else if (x->op & 1) { ld(4, 0, W(x->reg), addr(x, 8)); wrote(x->reg); }
        else { ld(1, 0, 9, addr(x, 9)); put8(x->reg, 9); }
        return 0;
    }
    case K_MOVST: {
        M m = addr(x, 8);
        if (x->pf & P66) st(2, W(x->reg), m);
        else if (x->op & 1) st(4, W(x->reg), m);
        else st(1, x->reg & 4 ? get8(x->reg, 9) : W(x->reg), m);
        return 0;
    }
    case K_MOVI: {
        int r = x->op & 7;
        if (x->op >= 0xB8) { mov_i(W(r), x->imm); wrote(r); }
        else { mov_i(9, x->imm & 0xFFu); put8(r, 9); }
        return 0;
    }
    case K_MOVMI: {
        int size = x->op == 0xC6 ? 1 : x->pf & P66 ? 2 : 4;
        u32 v = size == 1 ? x->imm & 0xFFu : size == 2 ? x->imm & 0xFFFFu : x->imm;
        if (x->mod == 3) {
            if (size == 4) { mov_i(W(x->rm), v); wrote(x->rm); }
            else { mov_i(9, v); if (size == 1) put8(x->rm, 9); else { bfi(W(x->rm), 9, 0, 16); wrote(x->rm); } }
            return 0;
        }
        M m = addr(x, 8);
        if (v) mov_i(9, v);
        st(size, v ? 9 : ZR, m);
        return 0;
    }
    case K_LEA: {
        int keep = hp_use;
        hp_use = 0;                                           /* the address itself is wanted */
        I y = *x;
        y.pf = 0;
        M m = addr(&y, W(x->reg) == W(4) ? 8 : W(x->reg));    /* built in place where that is safe */
        hp_use = keep;
        mov_r(W(x->reg), m.reg);
        wrote(x->reg);
        return 0;
    }
    case K_MOVX: {
        int sx = x->op2 >= 0xBE, w = x->op2 & 1, d = W(x->reg);
        if (x->mod == 3) {
            int l = !w && x->rm & 4 ? 8 : 0, s = w ? x->rm : x->rm & 3;
            if (sx) sbfx(d, W(s), (u32)l, w ? 16 : 8); else ubfx(d, W(s), (u32)l, w ? 16 : 8);
        } else ld(w ? 2 : 1, sx, d, addr(x, 8));
        wrote(x->reg);
        return 0;
    }
    case K_XCHGR: {
        int a = W(x->reg), b = W(x->rm);
        if (a != b) { mov_r(8, a); mov_r(a, b); mov_r(b, 8); wrote(x->reg); wrote(x->rm); }
        return 0;
    }
    case K_CWDE: sbfx(W(0), W(0), 0, 16); return 0;
    case K_CDQ: asr_i(W(2), W(0), 31); return 0;
    case K_SHI: case K_SHC: {
        int d, mm = 0;
        M m = {0, 0, 0};
        if (x->mod == 3) d = W(x->rm); else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; mm = 1; }
        if (x->kind == K_SHI && x->mem && (x->live & F_ALL)) mov_r(11, d);
        if (x->kind == K_SHC) rr(x->reg == 4 ? 0x1AC02000u : x->reg == 5 ? 0x1AC02400u : 0x1AC02800u, d, d, W(1));
        else if (x->reg == 4) lsl_i(d, d, x->imm);
        else if (x->reg == 5) lsr_i(d, d, x->imm);
        else asr_i(d, d, x->imm);
        if (mm) st(4, d, m); else wrote(d - 19);
        if (x->kind == K_SHI && (x->live & F_ALL)) {
            rr(ANDS, ZR, d, d);
            nz = N_SHIFT;
            if (x->mem) { mov_i(13, x->imm); mem_flags(x->reg == 4 ? FK_SHL : x->reg == 5 ? FK_SHR : FK_SAR, d, 11, 13); }
        }
        return 0;
    }
    case K_NEG: case K_NOT: {
        int d, mm = 0, f = x->kind == K_NEG && (x->live & F_ALL);
        M m = {0, 0, 0};
        if (x->mod == 3) d = W(x->rm); else { m = addr(x, 8); ld(4, 0, 9, m); d = 9; mm = 1; }
        if (f && x->mem) mov_r(11, d);
        rr(x->kind == K_NOT ? 0x2A200000u : f ? SUBS : SUB, d, ZR, d);
        if (mm) st(4, d, m); else wrote(d - 19);
        if (f) { nz = N_SUB; if (x->mem) mem_flags(FK_NEG, d, 11, -1); }
        return 0;
    }
    case K_IMUL2: {
        if (x->pf & P66) { rr(0x1B007C00u, 9, rm_n(x, 2, 9), W(x->reg)); bfi(W(x->reg), 9, 0, 16); wrote(x->reg); return 0; }
        int d = W(x->reg), s = rm32(x, 9);
        if (x->op == 0x0F) rr(0x1B007C00u, d, d, s);
        else { mov_i(13, x->imm); rr(0x1B007C00u, d, s, 13); }
        wrote(x->reg);
        return 0;
    }
    case K_MUL1: {
        int s = rm32(x, 9);
        rr(x->reg == 4 ? 0x9BA07C00u : 0x9B207C00u, 10, W(0), s);
        E(0xD360FC00u | 10u << 5 | (u32)W(2));                /* lsr xedx, x10, #32 */
        mov_r(W(0), 10);
        return 0;
    }
    case K_DIV: do_div(x); return 0;
    case K_SETCC: {
        cond_to_reg(cc_of(x), 9);
        if (x->mod == 3) put8(x->rm, 9); else st(1, 9, addr(x, 8));
        return 0;
    }
    case K_CMOV: {
        int d = W(x->reg), k = condition(cc_of(x)), s;
        /* the memory is read either way, as x86 does; loads leave the ARM flags alone */
        s = rm32(x, 9);
        if (k == C_ALWAYS) mov_r(d, s);
        else if (k == FC_E) { csel(10, s, d, C_EQ); csel(d, s, 10, C_VS); }
        else if (k == FC_NE) { csel(10, d, s, C_EQ); csel(d, d, 10, C_VS); }
        else if (k != C_NEVER) csel(d, s, d, k);
        wrote(x->reg);
        return 0;
    }
    case K_LEAVE: {
        M m = {0, W(5), 0};
        add_i(W(4), W(5), 4, 0, 17);
        ld(4, 0, W(5), m);
        wrote(5);
        return 0;
    }
    case K_FCOMI: {
        int a = xr(0), b = xr(x->rm);
        E(0x1E602000u | (u32)b << 16 | (u32)a << 5);
        if (x->op == 0xDF) xpop();
        nz = N_FCMP;
        if (x->mem) { fcmp_bits(); mem_flags(FK_RAW, 11, -1, -1); }
        return 0;
    }
    case K_X87: do_x87(x); return 0;
    case K_X87C: {                                            /* fcom and its kin: C0 less, C3 equal, all of C0 C2 C3 not comparable */
        int a = xr(0), y = 0, pops = 0;
        if (x->mod != 3) { ldf(x->op == 0xD8 ? 4 : 8, 0, addr(x, 8)); if (x->op == 0xD8) E(0x1E22C000u); pops = x->reg == 3; }
        else if (x->op != 0xD9) { y = xr(x->rm); pops = x->op == 0xDE || x->op == 0xDA ? 2 : x->op == 0xD8 ? x->reg == 3 : x->reg == 5; }
        E(x->op == 0xD9 && x->mod == 3 ? 0x1E602008u | (u32)a << 5 : 0x1E602000u | (u32)y << 16 | (u32)a << 5);
        cset(9, C_LT);
        cset(10, C_VS);
        cset(11, C_EQ);
        rr(ORR, 11, 11, 10);
        E(0x79400000u | OFF(fpu_sw) / 2 << 10 | 27u << 5 | 12u);
        bfi(12, 9, 8, 1);
        bfi(12, 10, 10, 1);
        bfi(12, 11, 14, 1);
        E(0x79000000u | OFF(fpu_sw) / 2 << 10 | 27u << 5 | 12u);
        while (pops--) xpop();
        nz = N_NONE;
        return 0;
    }
    case K_FNSTSW:
        E(0x79400000u | OFF(fpu_sw) / 2 << 10 | 27u << 5 | 9u);
        mov_i(10, (u32)xtop);
        bfi(9, 10, 11, 3);
        bfi(W(0), 9, 0, 16);
        return 0;
    case K_JCC: {
        int k = condition(cc_of(x));
        if (k == C_NEVER) return 0;
        if (k == C_ALWAYS) { leave_to(x->imm); return 1; }
        if (k == FC_E) { side_exit(C_EQ, x->imm); side_exit(C_VS, x->imm); }
        else if (k == FC_NE) {
            uint32_t *a = hole(), *b = hole();
            side_exit(C_ALWAYS, x->imm);
            bcond_to(a, C_EQ, o);
            bcond_to(b, C_VS, o);
        } else side_exit(k, x->imm);
        return 0;
    }
    case K_JMP:
        if (usf_is_native(x->imm)) { xflush(); mov_i(0, x->imm); mov_i(1, JX_JUMP); uint32_t *b = hole(); b_to(b, exit_code); }
        else leave_to(x->imm);
        return 1;
    case K_JMPI: {
        int s = rm32(x, 0);
        xflush();
        if (step_n) mov_i(2, x->at);
        mov_r(0, s);
        /* `mov esp, ...; jmp reg` (Mono's way out of an exception) leaves this frame: the dispatcher looks at it. Any other
         * jump through a register stays: C#'s `switch`, thousands a frame. */
        int away = 0;
        for (const I *y = in; y < x; y++)
            if (!(y->op & 1) && (y->kind == K_MOVLD || y->kind == K_MOVRR)) continue;      /* (bytes: 4 is ah) */
            else if ((y->kind == K_MOVLD || y->kind == K_LEA || (y->kind == K_MOVRR && y->op & 2)) ? y->reg == 4 : y->kind == K_MOVRR ? y->rm == 4 : y->kind == K_XCHGR ? y->reg == 4 || y->rm == 4 : y->kind == K_POPR ? (y->op & 7) == 4 : 0) away = 1;
        if (x->mod == 3 && away) { mov_i(1, JX_JUMP); uint32_t *b = hole(); b_to(b, exit_code); }
        else lookup(JX_JUMP);
        return 1;
    }
    case K_CALL:
        mov_i(8, x->next);
        push(8);
        leave_to(x->imm);
        return 1;
    case K_CALLN: do_native_call(x); return 0;
    case K_CALLI: {
        int s = rm32(x, 0);
        if (s == W(4)) { mov_r(0, s); s = 0; }
        mov_i(8, x->next);
        push(8);
        xflush();
        mov_r(0, s);
        lookup(JX_CALL);
        return 1;
    }
    case K_RET: {
        M m = {0, W(4), 0};
        ld(4, 0, 0, m);
        add_i(W(4), W(4), 4u + (x->op == 0xC2 ? x->imm & 0xFFFFu : 0), 0, 17);
        xflush();
        lookup(JX_RET);
        return 1;
    }
    default: do_step(x); return 0;
    }
}

/* ---- blocks ---- */
static Block *find(u32 eip) {
    for (Block *b = htab[hh(eip)]; b; b = b->hnext) if (b->eip == eip && !b->dead) return b;
    return NULL;
}
/* the block that fits the x87 state now (there is one for each: the stack's top differs from call to call) */
static Block *find_for(const CPU *c, u32 eip) {
    for (Block *b = htab[hh(eip)]; b; b = b->hnext)
        if (b->eip == eip && !b->dead && (!b->x87 || (b->top == (c->top & 7u) && b->cw == c->fpu_cw))) return b;
    return NULL;
}
static void jc_put(Block *b) {
    __atomic_store_n(&usf_jc[b->eip & JC_MASK], (uint64_t)((char *)b->code - (char *)usf_jc) << 32 | b->eip, __ATOMIC_RELEASE);
}
static void kill_block(Block *b) {                            /* (lock held) */
    b->dead = 1;
    uint64_t *e = &usf_jc[b->eip & JC_MASK];
    if ((uint32_t)*e == b->eip) __atomic_store_n(e, 0, __ATOMIC_RELEASE);
    for (Block **p = &htab[hh(b->eip)]; *p; p = &(*p)->hnext) if (*p == b) { *p = b->hnext; break; }
    for (Link *l = b->in; l; l = l->next) { __atomic_store_n(l->site, 0x14000001u, __ATOMIC_RELEASE); flush(l->site, l->site + 1); }
    b->in = NULL;
    for (int k = 0; k < 2; k++) {
        u32 pg = (k ? b->end - 1 : b->eip) >> pshift;
        if (k && pg == b->eip >> pshift) break;
        for (Block **p = &pages[pg]; *p; p = &(*p)->pnext[(*p)->eip >> pshift != pg]) if (*p == b) { *p = b->pnext[k]; break; }
    }
}
static void forget_page(u32 pg, int unprotect) {              /* (lock held) */
    while (pages[pg]) kill_block(pages[pg]);
    if (prot[pg]) {
        prot[pg] = 0;
        if (unprotect) mprotect(usf_mem + ((size_t)pg << pshift), (size_t)1 << pshift, PROT_READ | PROT_WRITE);
    }
}
int usf_jit_write_fault(void *host) {
    uint8_t *h = host;
    if (!usf_jit_on || h < usf_mem || h >= usf_mem + (1ull << 32)) return 0;
    u32 pg = (u32)(h - usf_mem) >> pshift;
    lk();
    int hit = prot[pg];
    if (hit) { n_forget++; forget_page(pg, 1); if (forgot[pg] < 255) forgot[pg]++; }
    ul();
    /* Two threads wrote to the page at once: the other one's fault has just opened it. This write is tried again too (it
     * can lose more than once); only when the same address faults 64 times in a row is it a real fault. (It was taken for one: a crash in Mono's compiler.) */
    static __thread void *again;
    static __thread int tries;
    if (hit || !forgot[pg]) { again = NULL; return hit; }
    if (again != host) { again = host; tries = 0; }
    if (++tries < 64) return 1;
    again = NULL;
    return hit;
}
void usf_jit_forget(uint32_t addr, uint32_t size) {
    if (!usf_jit_on || !size) return;
    lk();
    for (u32 pg = addr >> pshift, e = (addr + size - 1) >> pshift; pg <= e; pg++) { if (prot[pg]) forget_page(pg, 1); if (pg == 0xFFFFFFFFu >> pshift) break; }
    ul();
}

/* translates the code at eip (lock held); c tells the x87 state it is about to run in */
static Block *translate(CPU *c, u32 eip) {
    if (o + 16384 > cend || nblocks == MAXBLOCKS || nlinks + 256 > MAXLINKS) {
        if (usf_jit_on == 1) { usf_jit_on = 2; fprintf(stderr, "usf: translator: code memory is full (%u blocks); new code is interpreted\n", nblocks); }
        return NULL;
    }
    if (forgot[eip >> pshift] >= forget_max) return NULL;
    if (bad[eip & 4095] == eip || !analyse(eip)) { bad[eip & 4095] = eip; return NULL; }
    Block *b = &blocks[nblocks];
    memset(b, 0, sizeof *b);
    uint32_t *start = o;
    static uint16_t map[4 * MAXI + 4];
    int nebp = 0;
    hp_ok = 0;
    nz = N_NONE;
    nstubs = 0;
    xval = xdirty = qval = qdirty = 0;
    xtop = xtop0 = (int)(c->top & 7u);
    xround = ((c->fpu_cw >> 8) & 3u) == 0;
    b->eip = eip;
    b->top = (uint8_t)xtop;
    b->cw = c->fpu_cw;
    for (int i = 0; i < nin; i++) {
        if (in[i].mod != 3 && in[i].base == 5 && in[i].index < 0) nebp++;
        if (in[i].kind == K_X87 || in[i].kind == K_FCOMI || in[i].kind == K_X87C || in[i].kind == K_FNSTSW || (in[i].kind == K_STEP && in[i].op >= 0xD8 && in[i].op <= 0xDF)) b->x87 = 1;
    }
    hp_use = nebp >= 3;
    if (b->x87) {                                             /* made for this top and control word */
        E(0xF9400000u | OFF(top) / 8 << 10 | 27u << 5 | 8u);  /* ldr x8, [x27, #top]: top, control word, status word */
        E(0xD340BC00u | 8u << 5 | 8u);                        /* ubfx x8, x8, #0, #48 */
        mov_x(9, (uint64_t)c->fpu_cw << 32 | c->top);
        E(0xEB090000u | 8u << 5 | ZR);                        /* cmp x8, x9 */
        uint32_t *ok = hole();
        mov_i(0, eip);
        mov_i(1, JX_TOP);
        uint32_t *x = hole();
        b_to(x, exit_code);
        bcond_to(ok, C_EQ, o);
    }
    int ended = 0, i;
    for (i = 0; i < nin && !ended; i++) {
        map[4 * i] = (uint16_t)(o - start);
        map[4 * i + 1] = (uint16_t)(in[i].at - eip);
        map[4 * i + 2] = (uint16_t)(xdirty | qdirty << 8);
        map[4 * i + 3] = (uint16_t)(b->x87 && xtop >= 0 ? xtop : 0xFFFF);
        int was = xtop;
        ended = one(&in[i]);
        (void)was;
        /* a step may change the x87 stack's top: the rest needs a new block (its own check) */
        if (in[i].kind == K_STEP && in[i].op >= 0xD8 && in[i].op <= 0xDF && !ended) { xtop = xtop0 = -1; xdirty = 0; i++; break; }
        if (xtop0 >= 0 && !ended && in[i].kind == K_STEP) xtop0 = xtop;                    /* flushed: CPU has it */
        if (in[i].kind == K_CALLN) xtop = xtop0 = -1;
    }
    int n = i;
    u32 stop = in[n - 1].next;
    if (!ended) {
        if (xtop0 < 0) { xtop0 = xtop = 0; xdirty = 0; }
        leave_to(stop);
    }
    for (int k = 0; k < nstubs; k++) {                        /* the taken conditional jumps */
        Stub *s = &stubs[k];
        if (s->two == C_ALWAYS) b_to(s->site, o); else bcond_to(s->site, s->two, o);
        int t0 = xtop0;
        if (s->top != 0xFF) { xtop0 = b->top; xout(s->dirty, s->top); }
        xtop0 = t0;
        qout(s->qd);
        uint32_t *site = hole();
        *site = 0x14000001u;
        exit_to(site, s->to, JX_LINK);
    }
    /* the map of instructions, for faults: after the code */
    b->map = (uint16_t *)o;
    b->nmap = (uint16_t)n;
    memcpy(o, map, 8u * (size_t)n);
    b->code = start;
    b->cend = o;
    o += 2 * n;
    b->end = stop;
    flush(start, o);
    __atomic_store_n(&nblocks, nblocks + 1, __ATOMIC_RELEASE);
    b->hnext = htab[hh(eip)];
    htab[hh(eip)] = b;
    for (int k = 0; k < 2; k++) {
        u32 pg = (k ? stop - 1 : eip) >> pshift;
        if (k && pg == eip >> pshift) break;
        b->pnext[k] = pages[pg];
        pages[pg] = b;
        if (!prot[pg]) { prot[pg] = 1; mprotect(usf_mem + ((size_t)pg << pshift), (size_t)1 << pshift, PROT_READ); }
    }
    return b;
}

static uint32_t threshold = 24;
int usf_jit_want(uint32_t eip) {
    uint8_t *h = &hot[(eip ^ eip >> 18) & ((1u << 18) - 1)];
    if (*h < threshold) { ++*h; return 0; }
    if (bad[eip & 4095] == eip) return 0;
    if (usf_jit_on == 2) { lk(); Block *b = find(eip); ul(); return b != NULL; }
    return 1;
}

typedef struct { uint64_t a, b; } JitExit;
JitExit usf_jit_enter(CPU *c, uint32_t *code, uint8_t *mem, uint64_t *jc);
extern uint32_t usf_jit_exit_tmpl[], usf_jit_exit_tmpl_end[];
__asm__(
    ".text\n.balign 16\n.globl usf_jit_enter\n.hidden usf_jit_enter\n.type usf_jit_enter,%function\nusf_jit_enter:\n"
    "stp x29,x30,[sp,#-176]!\nstp x19,x20,[sp,#16]\nstp x21,x22,[sp,#32]\nstp x23,x24,[sp,#48]\nstp x25,x26,[sp,#64]\nstp x27,x28,[sp,#80]\n"
    "stp d8,d9,[sp,#96]\nstp d10,d11,[sp,#112]\nstp d12,d13,[sp,#128]\nstp d14,d15,[sp,#144]\n"
    "mov x27,x0\nmov x28,x2\nmov x29,x3\nldp w19,w20,[x27]\nldp w21,w22,[x27,#8]\nldp w23,w24,[x27,#16]\nldp w25,w26,[x27,#24]\nbr x1\n"
    ".globl usf_jit_exit_tmpl\n.hidden usf_jit_exit_tmpl\nusf_jit_exit_tmpl:\n"
    "stp w19,w20,[x27]\nstp w21,w22,[x27,#8]\nstp w23,w24,[x27,#16]\nstp w25,w26,[x27,#24]\n"
    "ldp x19,x20,[sp,#16]\nldp x21,x22,[sp,#32]\nldp x23,x24,[sp,#48]\nldp x25,x26,[sp,#64]\nldp x27,x28,[sp,#80]\n"
    "ldp d8,d9,[sp,#96]\nldp d10,d11,[sp,#112]\nldp d12,d13,[sp,#128]\nldp d14,d15,[sp,#144]\n"
    "orr x0,x0,x1,lsl #32\nmov x1,x2\nldp x29,x30,[sp],#176\nret\n"
    ".globl usf_jit_exit_tmpl_end\n.hidden usf_jit_exit_tmpl_end\nusf_jit_exit_tmpl_end:\n");

/* how often translated code leaves for C, since the last report (rough: not locked). USF_JIT_STATS=1: which
 * instructions the interpreter does for it, every 20 reports */
const char *usf_jit_report(uint32_t frames);
static void stepped(CPU *c, uint32_t at) {
    n_step++;
    if (step_n) {
        I x;
        if (decode(at, &x)) step_n[((x.op == 0x0F ? 256u + x.op2 : x.op) * 9 + (x.mod == 3 ? x.reg : 8)) * 4 + (x.pf & 7 ? (x.pf & P66 ? 1 : x.pf & PF2 ? 2 : 3) : 0)]++;
    }
    usf_step(c, at);
}
const char *usf_jit_report(uint32_t frames) {
    static char b[200];
    static uint32_t e0, n0, t0, s0, f0, calls;
    if (!usf_jit_on) return "";
    if (!frames) frames = 1;
    snprintf(b, sizeof b, " | C# code: %u blocks (%u MB), per frame %u entries, %u untranslated, %u x87, %u steps, %u pages lost", nblocks, (uint32_t)((char *)o - (char *)cbase) >> 20,
             (n_enter - e0) / frames, (n_none - n0) / frames, (n_top - t0) / frames, (n_step - s0) / frames, (n_forget - f0) / frames);
    e0 = n_enter; n0 = n_none; t0 = n_top; s0 = n_step; f0 = n_forget;
    if (step_n && (frames == 1 || ++calls % 20 == 0))
        for (int k = 0; k < 120; k++) {
            uint32_t m = 0;
            for (uint32_t i = 1; i < 512 * 9 * 4; i++) if (step_n[i] > step_n[m]) m = i;
            if (step_n[m]) fprintf(stderr, "usf: steps: %s%02x /%u%s prefix %u: %u\n", m / 36 > 255 ? "0f " : "", m / 36 & 255, m / 4 % 9, m / 4 % 9 == 8 ? " (memory)" : "", m % 4, step_n[m]);
            step_n[m] = 0;
        }
    return b;
}
uint32_t usf_jit_go(CPU *c, IFrame *f, uint32_t eip, uint32_t *kind) {
    uint32_t *site = NULL;
    for (;;) {
        lk();
        Block *b = find_for(c, eip);
        if (!b && usf_jit_on == 1) b = translate(c, eip);
        if (b && site && nlinks < MAXLINKS) {                 /* the jump that came here goes straight there from now on */
            Link *l = &links[nlinks++];
            l->site = site;
            l->next = b->in;
            b->in = l;
            uint32_t ins;
            b_to(&ins, b->code + (&ins - site));
            __atomic_store_n(site, 0x14000000u | ((u32)(b->code - site) & 0x3FFFFFFu), __ATOMIC_RELEASE);
            flush(site, site + 1);
        }
        if (b) jc_put(b);
        ul();
        if (!b) { n_none++; *kind = JX_NEXT; return eip; }
        n_enter++;
        if (step_n && !(n_enter & 0xFFFF)) {                  /* (without graphics nobody asks for the report) */
            static uint32_t said;
            uint32_t usf_ms(void), now = usf_ms();
            if (now - said > 30000) { said = now; fprintf(stderr, "usf: %u ms%s\n", now, usf_jit_report(1)); }
        }
        JitExit x = usf_jit_enter(c, b->code, usf_mem, usf_jc);
        eip = (uint32_t)x.a;
        uint32_t k = (uint32_t)(x.a >> 32);
        site = NULL;
        if (step_n) {
            static uint32_t kn[16][2], total;
            static struct { uint32_t eip, n; } hotx[4096];
            kn[k & 15][usf_is_native(eip)]++;
            uint32_t h = (eip * 2654435761u) >> 20;
            if (hotx[h].eip == eip) hotx[h].n++; else if (hotx[h].n) hotx[h].n--; else { hotx[h].eip = eip; hotx[h].n = 1; }
            if (k == JX_JUMP) {                                 /* the instruction that jumped */
                static uint32_t shown;
                if (total % 100003 == 0 && shown++ < 30) {
                    char t[80] = ""; int n = 0;
                    for (uint32_t q = (uint32_t)x.b - 12; q < (uint32_t)x.b + 8; q++) n += snprintf(t + n, sizeof t - (size_t)n, q == (uint32_t)x.b ? " [%02x" : " %02x", *(uint8_t *)HOST(q));
                    fprintf(stderr, "usf: jump exit at %08x: %s -> %08x, table has %08x\n", (uint32_t)x.b, t, eip, (uint32_t)usf_jc[eip & JC_MASK]);
                }
            }
            if (++total % 3000000 == 0) {
                for (int i = 0; i < 16; i++) if (kn[i][0] | kn[i][1]) fprintf(stderr, "usf: exits: kind %d: %u to C#, %u to native\n", i, kn[i][0], kn[i][1]);
                memset(kn, 0, sizeof kn);
                for (int q = 0; q < 14; q++) { int m = 0; for (int i = 1; i < 4096; i++) if (hotx[i].n > hotx[m].n) m = i; fprintf(stderr, "usf: exits: %u to %08x (kind now %d)\n", hotx[m].n, hotx[m].eip, k); hotx[m].n = 0; }
            }
        }
        if (k == JX_LINK) { site = (uint32_t *)(uintptr_t)x.b; continue; }
        if (k == JX_TOP) { n_top++; continue; }           /* made for another x87 state: the one for this state */
        if (k == JX_RET ? eip != f->ret : !usf_is_native(eip)) {                            /* translated, but not at its place in the table */
            lk();
            b = find(eip);
            ul();
            if (b) continue;
        }
        *kind = k;
        return eip;
    }
}

int usf_jit_fault(CPU *c, void *ucontext, uint32_t *eip) {
    ucontext_t *uc = ucontext;
    uint32_t *pc = (uint32_t *)(uintptr_t)uc->uc_mcontext.pc;
    if (getenv("USF_JIT_FAULTS") && (pc < cbase || pc >= cend)) fprintf(stderr, "usf: translator: fault outside its code: pc %p lr %llx, code %p..%p, on %d\n", (void *)pc, (unsigned long long)uc->uc_mcontext.regs[30], (void *)cbase, (void *)cend, usf_jit_on);
    if (!usf_jit_on || pc < cbase || pc >= cend) return 0;
    uint32_t lo = 0, hi = __atomic_load_n(&nblocks, __ATOMIC_ACQUIRE);
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (blocks[m].code <= pc) lo = m + 1; else hi = m; }
    if (!lo) return 0;
    Block *b = &blocks[lo - 1];
    if (pc >= b->cend) return 0;
    uint32_t at = (uint32_t)(pc - b->code), e = b->eip;
    uint32_t dirty = 0, top = 0xFFFF;
    for (int i = 0; i < b->nmap && b->map[4 * i] <= at; i++) { e = b->eip + b->map[4 * i + 1]; dirty = b->map[4 * i + 2]; top = b->map[4 * i + 3]; }
    for (int i = 0; i < 8; i++) (&c->eax)[i] = (uint32_t)uc->uc_mcontext.regs[19 + i];
    if (dirty) {                                              /* x87 and xmm registers that were only in d8.. and v16.. */
        uint32_t *h = (uint32_t *)(void *)uc->uc_mcontext.__reserved;
        while (h[0] && h[0] != 0x46508001u) h += h[1] / 4;    /* FPSIMD_MAGIC: fpsr, fpcr, then 32 registers of 16 bytes */
        if (h[0]) for (int i = 0; i < 8; i++) {
            if (dirty >> i & 1) memcpy(&c->st[i], (char *)(h + 4) + 16 * (8 + i), 8);
            if (dirty >> (8 + i) & 1) memcpy(&c->xmm[i], (char *)(h + 4) + 16 * (16 + i), 16);
        }
    }
    if (top != 0xFFFF) c->top = top;
    *eip = e;
    static int log_ = -1;
    if (log_ < 0) log_ = getenv("USF_JIT_FAULTS") != NULL;
    if (log_) {                                               /* (analysis) */
        fprintf(stderr, "usf: translator: fault at %08x (block %08x, code %08x at +%x), x16 %llx\n", e, b->eip, *pc, at, (unsigned long long)uc->uc_mcontext.regs[16]);
        for (int i = 0; i < 31; i++) fprintf(stderr, " x%d=%llx", i, (unsigned long long)uc->uc_mcontext.regs[i]);
        fprintf(stderr, "\n");
        for (uint32_t *q = b->code; q < b->cend; q++) fprintf(stderr, "%08x%s", *q, (q - b->code) % 12 == 11 ? "\n" : " ");
        fprintf(stderr, "\n");
    }
    return 1;
}

void usf_jit_init(void) {
    const char *e = getenv("USF_JIT");
    if (e && !strcmp(e, "0")) return;
    if (getenv("USF_JIT_HOT")) threshold = (uint32_t)atoi(getenv("USF_JIT_HOT"));
    usf_jit_eager = !threshold;
    ret_flags = getenv("USF_JIT_RETFLAGS") != NULL;
    if (getenv("USF_JIT_FORGET")) forget_max = (uint32_t)atoi(getenv("USF_JIT_FORGET"));      /* (tests that rewrite one page all the time: 1000) */
    lse = (getauxval(AT_HWCAP) & 1ul << 8) != 0 && !getenv("USF_JIT_NOLSE");
    if (getenv("USF_JIT_STATS")) step_n = calloc(512 * 9 * 4, sizeof *step_n);
    long ps = sysconf(_SC_PAGESIZE);
    while ((1l << pshift) < ps) pshift++;
    uint8_t *m = mmap(NULL, JC_BYTES + CODE_BYTES, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    blocks = mmap(NULL, sizeof(Block) * MAXBLOCKS, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    links = mmap(NULL, sizeof(Link) * MAXLINKS, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED || blocks == MAP_FAILED || links == MAP_FAILED) { fprintf(stderr, "usf: translator: no memory for code; everything is interpreted\n"); return; }
    usf_jc = (uint64_t *)m;
    exit_code = (uint32_t *)(m + JC_BYTES);
    size_t n = (size_t)(usf_jit_exit_tmpl_end - usf_jit_exit_tmpl);
    memcpy(exit_code, usf_jit_exit_tmpl, 4 * n);
    flush(exit_code, exit_code + n);
    cbase = o = exit_code + n;
    cend = (uint32_t *)(m + JC_BYTES + CODE_BYTES);
    usf_jit_on = 1;
}
#else
#include <stdint.h>
const char *usf_jit_report(uint32_t frames);
const char *usf_jit_report(uint32_t frames) { (void)frames; return ""; }
#endif
typedef int usf_jit_arm64_unused;
