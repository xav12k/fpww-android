/* Differential test of the x86 interpreter (runtime/src/x86interp.c) against this machine's CPU.
 *
 * What it does: for every instruction form in the table, thousands of random states: the instruction runs natively in
 * 32-bit mode (stub.S) and in the interpreter, on the same memory and registers, and everything is compared: the 8
 * registers, the defined flags, x87 stack, xmm and mm registers and the scratch memory. x86-64 Linux only, but the CPU's
 * answers can be written to a file (RECORD=<file>) and compared with the interpreter built for another processor
 * (REPLAY=<file>, same rounds: tools/interptest/arm64.sh).
 * The run-time translator instead of the interpreter: USF_JIT_HOT=0 USF_JIT_FORGET=1000 (without the second it gives this
 * page up after 60 rewrites and the interpreter does the rest: the test then says nothing). VERBOSE=1: the forms' names
 * usage: test [rounds per form] [only names containing this]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "../../runtime/src/hle.h"
#include "../../runtime/src/interp.h"
#include "usf/flags.h"
#undef getenv

uint8_t *usf_mem;                                    /* 0: guest addresses are host addresses here */
int usf_is_native(uint32_t t) { return t == 0x7FF00000u; }
void usf_native_call(CPU *c, uint32_t t) { (void)c; (void)t; abort(); }
uint32_t usf_ms(void) { return 0; }
void (*usf_native_fn(uint32_t t))(CPU *) { (void)t; return NULL; }
void usf_unknown(CPU *c, uint32_t at, const char *why) { (void)c; printf("STOP %08x %s esp %08x entry %08x\n", at, why, c->esp, c->interp ? ((IFrame *)c->interp)->entry_esp : 0); exit(1); }
void usf_cpuid(CPU *c, uint32_t *a, uint32_t *b, uint32_t *d, uint32_t *e) { (void)c; *a = *b = *d = *e = 0; }
void usf_crash_report(CPU *c, int s, void *a) { (void)c; printf("crash %d %p\n", s, a); exit(1); }
char *usf_getenv(const char *n) { return getenv(n); }
int usf_setenv(const char *n, const char *v, int o) { return setenv(n, v, o); }
static uint32_t last_exc;
uint32_t usf_exception(CPU *c, uint32_t code, uint32_t eip, uint32_t fl, uint32_t n, const uint32_t *info) {
    (void)eip; (void)fl; (void)n; (void)info;
    extern CPU *cap;
    last_exc = code;
    *cap = *c;
    c->esp = 0x20002000u;                           /* back to a frame this test can return from */
    W32(c->esp, 0x7FF00000u);
    return 0x10000F00u;                              /* a ret */
}
double usf_f80_load(uint32_t a);
void usf_f80_store(uint32_t a, double v);

#define CODE 0x10000000u
#define STUB 0x10001000u
#define STATE 0x10010000u
#define SCR 0x20000000u
#define SCR_SIZE 0x4000u
#define OPND (SCR + 0x100)
#define STK (SCR + 0x1800)
#if defined(__x86_64__)
extern uint8_t stub_start[], stub_end[], stub_back[];
#else
static uint8_t stub_start[1], stub_end[1], stub_back[1];       /* replay only */
#endif

/* 80-bit x87 numbers without the compiler's long double (it is another format elsewhere) */
static double f80_get(const uint8_t *p) {
    uint64_t m; uint16_t se;
    memcpy(&m, p, 8); memcpy(&se, p + 8, 2);
    double v;
    if ((se & 0x7FFF) == 0x7FFF) v = m << 1 ? NAN : INFINITY;
    else v = ldexp((double)m, (se & 0x7FFF) - 16383 - 63);
    return se & 0x8000 ? -v : v;
}
static void f80_put(uint8_t *p, double v) {
    uint64_t b, m; uint16_t se;
    memcpy(&b, &v, 8);
    se = (uint16_t)(b >> 48 & 0x8000);
    int e = (int)(b >> 52 & 0x7FF);
    m = b << 12 >> 1;
    if (e == 0x7FF) { se |= 0x7FFF; m |= 1ull << 63; }
    else if (e) { se |= (uint16_t)(e - 1023 + 16383); m |= 1ull << 63; }
    else if (m) { e = -1022 + 16383; while (!(m >> 63)) { m <<= 1; e--; } se |= (uint16_t)e; }
    memcpy(p, &m, 8); memcpy(p + 8, &se, 2);
}
static FILE *rec, *play;
/* the CPU's result: 64 bytes of registers and flags, the FXSAVE area, and the words of memory that changed */
static void xfer(uint8_t *S, const uint8_t *init, uint8_t *nat) {
    FILE *f = rec ? rec : play;
    size_t (*io)(void *, size_t, size_t, FILE *) = rec ? (size_t (*)(void *, size_t, size_t, FILE *))fwrite : fread;
    uint32_t n = 0;
    if (io(S + 64, 36, 1, f) != 1 || io(S + 1024, 8, 1, f) != 1 || io(S + 1024 + 32, 256, 1, f) != 1) { printf("record file ends\n"); exit(1); }
    if (rec) {
        for (uint32_t k = 0; k < SCR_SIZE; k += 4) n += memcmp(init + k, nat + k, 4) != 0;
        fwrite(&n, 4, 1, f);
        for (uint32_t k = 0; k < SCR_SIZE; k += 4) if (memcmp(init + k, nat + k, 4)) { fwrite(&k, 4, 1, f); fwrite(nat + k, 4, 1, f); }
    } else {
        memcpy(nat, init, SCR_SIZE);
        if (fread(&n, 4, 1, f) != 1) exit(1);
        for (uint32_t i = 0, k; i < n; i++) if (fread(&k, 4, 1, f) != 1 || fread(nat + (k & (SCR_SIZE - 1)), 4, 1, f) != 1) exit(1);
    }
}

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rint_(void) {
    static const uint32_t s[] = {0, 1, 2, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 0x8000, 0x7FFF, 0xFF, 0x80, 0x7F, 0x100, 0xFFFF0000u};
    uint32_t k = rnd() % 8;
    return k < 2 ? s[rnd() % 13] : k == 2 ? rnd() % 64 : rnd();
}
static float rflt(void) {
    static const float s[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 2.0f, 1e10f, -3e9f, 2147483648.0f, 1e-3f, 255.0f, 1e-40f};
    uint32_t k = rnd() % 16;
    if (k < 3) return s[rnd() % 12];
    if (k == 3) return INFINITY;
    if (k == 4) return -INFINITY;
    if (k == 5) return NAN;
    return (float)((int32_t)rnd()) / (float)(1u << (rnd() % 31));
}
static double rdbl(void) {
    uint32_t k = rnd() % 12;
    if (k < 5) return rflt();
    return (double)(int32_t)rnd() * 1.0000001 / (double)(1u << (rnd() % 31)) + (double)(rnd() % 1000) * 1e-7;
}

enum { F_REG = 1, F_MEM = 2, F_NOMODRM = 4, F_IMM8 = 8, F_IMM16 = 16, F_IMM32 = 32, F_FP = 64, F_X87 = 128, F_DIV = 256,
       F_STR = 512, F_APPROX = 1024, F_CMPX = 2048, F_LEA = 4096, F_STACK = 8192, F_REGONLYXMM = 16384, F_SMALLX = 32768, F_BITS = 65536 };
#define RM (F_REG | F_MEM)
#define AF_ 0x10u
#define ALLF (EF_CF | EF_PF | EF_ZF | EF_SF | EF_OF)
typedef struct { const char *name; uint8_t b[4]; int nb; int reg; uint32_t fl; uint32_t undef; } Form;   /* reg: /digit or -1 */
#define UM (EF_PF | EF_ZF | EF_SF)                                /* mul leaves these undefined */
static const Form forms[] = {
#define A(n, base, d) {n " rm8,r8", {base}, 1, -1, RM, 0}, {n " rm32,r32", {base + 1}, 1, -1, RM, 0}, {n " rm16,r16", {0x66, base + 1}, 2, -1, RM, 0}, \
    {n " r8,rm8", {base + 2}, 1, -1, RM, 0}, {n " r32,rm32", {base + 3}, 1, -1, RM, 0}, {n " r16,rm16", {0x66, base + 3}, 2, -1, RM, 0}, \
    {n " al,i8", {base + 4}, 1, 0, F_NOMODRM | F_IMM8, 0}, {n " eax,i32", {base + 5}, 1, 0, F_NOMODRM | F_IMM32, 0}, {n " ax,i16", {0x66, base + 5}, 2, 0, F_NOMODRM | F_IMM16, 0}, \
    {n " rm8,i8", {0x80}, 1, d, RM | F_IMM8, 0}, {n " rm32,i32", {0x81}, 1, d, RM | F_IMM32, 0}, {n " rm32,i8", {0x83}, 1, d, RM | F_IMM8, 0}, \
    {n " rm16,i16", {0x66, 0x81}, 2, d, RM | F_IMM16, 0}, {n " rm16,i8", {0x66, 0x83}, 2, d, RM | F_IMM8, 0}
    A("add", 0x00, 0), A("or", 0x08, 1), A("adc", 0x10, 2), A("sbb", 0x18, 3), A("and", 0x20, 4), A("sub", 0x28, 5), A("xor", 0x30, 6), A("cmp", 0x38, 7),
    {"lock add", {0xF0, 0x01}, 2, -1, F_MEM, 0}, {"lock adc8", {0xF0, 0x10}, 2, -1, F_MEM, 0}, {"lock sub i8", {0xF0, 0x83}, 2, 5, F_MEM | F_IMM8, 0}, {"lock or16", {0xF0, 0x66, 0x09}, 3, -1, F_MEM, 0},
    {"inc r", {0x43}, 1, 0, F_NOMODRM, 0}, {"dec r", {0x4E}, 1, 0, F_NOMODRM, 0}, {"inc r16", {0x66, 0x41}, 2, 0, F_NOMODRM, 0}, {"dec r16", {0x66, 0x4F}, 2, 0, F_NOMODRM, 0},
    {"push eax", {0x50}, 1, 0, F_NOMODRM, 0}, {"push esp", {0x54}, 1, 0, F_NOMODRM, 0}, {"pop ebx", {0x5B}, 1, 0, F_NOMODRM, 0}, {"pop esp", {0x5C}, 1, 0, F_NOMODRM, 0}, {"push16", {0x66, 0x51}, 2, 0, F_NOMODRM, 0}, {"pop16", {0x66, 0x5A}, 2, 0, F_NOMODRM, 0},
    {"pushad", {0x60}, 1, 0, F_NOMODRM, 0}, {"popad", {0x61}, 1, 0, F_NOMODRM, 0}, {"push i32", {0x68}, 1, 0, F_NOMODRM | F_IMM32, 0}, {"push i8", {0x6A}, 1, 0, F_NOMODRM | F_IMM8, 0}, {"pop rm", {0x8F}, 1, 0, RM, 0}, {"push rm", {0xFF}, 1, 6, RM, 0},
    {"imul i32", {0x69}, 1, -1, RM | F_IMM32, UM}, {"imul i8", {0x6B}, 1, -1, RM | F_IMM8, UM}, {"imul16 i16", {0x66, 0x69}, 2, -1, RM | F_IMM16, UM}, {"imul16 i8", {0x66, 0x6B}, 2, -1, RM | F_IMM8, UM}, {"imul r,rm", {0x0F, 0xAF}, 2, -1, RM, UM}, {"imul16 r,rm", {0x66, 0x0F, 0xAF}, 3, -1, RM, UM},
    {"test8", {0x84}, 1, -1, RM, 0}, {"test32", {0x85}, 1, -1, RM, 0}, {"test16", {0x66, 0x85}, 2, -1, RM, 0}, {"test al", {0xA8}, 1, 0, F_NOMODRM | F_IMM8, 0}, {"test eax", {0xA9}, 1, 0, F_NOMODRM | F_IMM32, 0},
    {"xchg8", {0x86}, 1, -1, RM, 0}, {"xchg32", {0x87}, 1, -1, RM, 0}, {"xchg16", {0x66, 0x87}, 2, -1, RM, 0}, {"xchg eax", {0x95}, 1, 0, F_NOMODRM, 0},
    {"mov8 st", {0x88}, 1, -1, RM, 0}, {"mov32 st", {0x89}, 1, -1, RM, 0}, {"mov16 st", {0x66, 0x89}, 2, -1, RM, 0}, {"mov8 ld", {0x8A}, 1, -1, RM, 0}, {"mov32 ld", {0x8B}, 1, -1, RM, 0}, {"mov16 ld", {0x66, 0x8B}, 2, -1, RM, 0},
    {"lea", {0x8D}, 1, -1, F_LEA, 0}, {"lea16", {0x66, 0x8D}, 2, -1, F_LEA, 0}, {"lea a16", {0x67, 0x8D}, 2, -1, F_LEA, 0},
    {"cwde", {0x98}, 1, 0, F_NOMODRM, 0}, {"cbw", {0x66, 0x98}, 2, 0, F_NOMODRM, 0}, {"cdq", {0x99}, 1, 0, F_NOMODRM, 0}, {"cwd", {0x66, 0x99}, 2, 0, F_NOMODRM, 0},
    {"pushfd", {0x9C}, 1, 0, F_NOMODRM | F_STACK, 0}, {"sahf", {0x9E}, 1, 0, F_NOMODRM, 0}, {"lahf", {0x9F}, 1, 0, F_NOMODRM, 0},
    {"mov8 i", {0xC6}, 1, 0, RM | F_IMM8, 0}, {"mov32 i", {0xC7}, 1, 0, RM | F_IMM32, 0}, {"mov16 i", {0x66, 0xC7}, 2, 0, RM | F_IMM16, 0}, {"mov r8,i", {0xB7}, 1, 0, F_NOMODRM | F_IMM8, 0}, {"mov r32,i", {0xBE}, 1, 0, F_NOMODRM | F_IMM32, 0}, {"mov r16,i", {0x66, 0xB9}, 2, 0, F_NOMODRM | F_IMM16, 0},
    {"movsb", {0xA4}, 1, 0, F_NOMODRM | F_STR, 0}, {"rep movsb", {0xF3, 0xA4}, 2, 0, F_NOMODRM | F_STR, 0}, {"rep movsd", {0xF3, 0xA5}, 2, 0, F_NOMODRM | F_STR, 0}, {"rep movsw", {0xF3, 0x66, 0xA5}, 3, 0, F_NOMODRM | F_STR, 0},
    {"rep stosb", {0xF3, 0xAA}, 2, 0, F_NOMODRM | F_STR, 0}, {"rep stosd", {0xF3, 0xAB}, 2, 0, F_NOMODRM | F_STR, 0}, {"stosw", {0x66, 0xAB}, 2, 0, F_NOMODRM | F_STR, 0}, {"lodsb", {0xAC}, 1, 0, F_NOMODRM | F_STR, 0}, {"lodsd", {0xAD}, 1, 0, F_NOMODRM | F_STR, 0},
    {"repe cmpsb", {0xF3, 0xA6}, 2, 0, F_NOMODRM | F_STR, 0}, {"repne cmpsd", {0xF2, 0xA7}, 2, 0, F_NOMODRM | F_STR, 0}, {"repne scasb", {0xF2, 0xAE}, 2, 0, F_NOMODRM | F_STR, 0}, {"repe scasd", {0xF3, 0xAF}, 2, 0, F_NOMODRM | F_STR, 0}, {"cmpsw", {0x66, 0xA7}, 2, 0, F_NOMODRM | F_STR, 0},
#define SH(n, d, u1, uc) {n "8 1", {0xD0}, 1, d, RM, 0}, {n "32 1", {0xD1}, 1, d, RM, 0}, {n "16 1", {0x66, 0xD1}, 2, d, RM, 0}, \
    {n "8 cl", {0xD2}, 1, d, RM, uc}, {n "32 cl", {0xD3}, 1, d, RM, uc}, {n "16 cl", {0x66, 0xD3}, 2, d, RM, uc}, {n "8 i", {0xC0}, 1, d, RM | F_IMM8, uc}, {n "32 i", {0xC1}, 1, d, RM | F_IMM8, uc}, {n "16 i", {0x66, 0xC1}, 2, d, RM | F_IMM8, uc}
    SH("rol", 0, 0, EF_OF), SH("ror", 1, 0, EF_OF), SH("rcl", 2, 0, EF_OF), SH("rcr", 3, 0, EF_OF), SH("shl", 4, 0, EF_OF | 0x10000), SH("shr", 5, 0, EF_OF | 0x10000), SH("sar", 7, 0, EF_OF | 0x10000),
    {"test8 i", {0xF6}, 1, 0, RM | F_IMM8, 0}, {"not8", {0xF6}, 1, 2, RM, 0}, {"neg8", {0xF6}, 1, 3, RM, 0}, {"mul8", {0xF6}, 1, 4, RM, UM}, {"imul8", {0xF6}, 1, 5, RM, UM}, {"div8", {0xF6}, 1, 6, RM | F_DIV, ALLF}, {"idiv8", {0xF6}, 1, 7, RM | F_DIV, ALLF},
    {"test32 i", {0xF7}, 1, 0, RM | F_IMM32, 0}, {"not32", {0xF7}, 1, 2, RM, 0}, {"neg32", {0xF7}, 1, 3, RM, 0}, {"mul32", {0xF7}, 1, 4, RM, UM}, {"imul32", {0xF7}, 1, 5, RM, UM}, {"div32", {0xF7}, 1, 6, RM | F_DIV, ALLF}, {"idiv32", {0xF7}, 1, 7, RM | F_DIV, ALLF},
    {"neg16", {0x66, 0xF7}, 2, 3, RM, 0}, {"mul16", {0x66, 0xF7}, 2, 4, RM, UM}, {"imul16", {0x66, 0xF7}, 2, 5, RM, UM}, {"div16", {0x66, 0xF7}, 2, 6, RM | F_DIV, ALLF}, {"idiv16", {0x66, 0xF7}, 2, 7, RM | F_DIV, ALLF},
    {"inc8", {0xFE}, 1, 0, RM, 0}, {"dec8", {0xFE}, 1, 1, RM, 0}, {"inc32", {0xFF}, 1, 0, RM, 0}, {"dec32", {0xFF}, 1, 1, RM, 0}, {"dec16", {0x66, 0xFF}, 2, 1, RM, 0}, {"lock inc", {0xF0, 0xFF}, 2, 0, F_MEM, 0}, {"lock dec8", {0xF0, 0xFE}, 2, 1, F_MEM, 0},
    {"enter", {0xC8, 0x20, 0x00, 0x00}, 4, 0, F_NOMODRM, 0}, {"leave", {0xC9}, 1, 0, F_NOMODRM | F_STACK, 0}, {"cmc", {0xF5}, 1, 0, F_NOMODRM, 0}, {"clc", {0xF8}, 1, 0, F_NOMODRM, 0}, {"stc", {0xF9}, 1, 0, F_NOMODRM, 0},
    {"aam", {0xD4, 0x0A}, 2, 0, F_NOMODRM, EF_CF | EF_OF}, {"aad", {0xD5, 0x0A}, 2, 0, F_NOMODRM, EF_CF | EF_OF},
#define CC1(k) {"set" #k, {0x0F, 0x90 + k}, 2, 0, RM, 0}, {"cmov" #k, {0x0F, 0x40 + k}, 2, -1, RM, 0}
    CC1(0), CC1(1), CC1(2), CC1(3), CC1(4), CC1(5), CC1(6), CC1(7), CC1(8), CC1(9), CC1(10), CC1(11), CC1(12), CC1(13), CC1(14), CC1(15), {"cmov16", {0x66, 0x0F, 0x44}, 3, -1, RM, 0},
    {"movzx8", {0x0F, 0xB6}, 2, -1, RM, 0}, {"movzx16", {0x0F, 0xB7}, 2, -1, RM, 0}, {"movsx8", {0x0F, 0xBE}, 2, -1, RM, 0}, {"movsx16", {0x0F, 0xBF}, 2, -1, RM, 0}, {"movzx8to16", {0x66, 0x0F, 0xB6}, 3, -1, RM, 0}, {"movsx8to16", {0x66, 0x0F, 0xBE}, 3, -1, RM, 0},
    {"bt r", {0x0F, 0xA3}, 2, -1, F_REG, ALLF & ~EF_CF & ~EF_ZF}, {"bts r", {0x0F, 0xAB}, 2, -1, F_REG, ALLF & ~EF_CF & ~EF_ZF}, {"btr m", {0x0F, 0xB3}, 2, -1, F_MEM | F_BITS, ALLF & ~EF_CF & ~EF_ZF}, {"btc m", {0x0F, 0xBB}, 2, -1, F_MEM | F_BITS, ALLF & ~EF_CF & ~EF_ZF}, {"lock bts m", {0xF0, 0x0F, 0xAB}, 3, -1, F_MEM | F_BITS, ALLF & ~EF_CF & ~EF_ZF},
    {"bt i", {0x0F, 0xBA}, 2, 4, RM | F_IMM8, ALLF & ~EF_CF & ~EF_ZF}, {"bts i", {0x0F, 0xBA}, 2, 5, RM | F_IMM8, ALLF & ~EF_CF & ~EF_ZF}, {"btr i", {0x0F, 0xBA}, 2, 6, RM | F_IMM8, ALLF & ~EF_CF & ~EF_ZF}, {"btc16 i", {0x66, 0x0F, 0xBA}, 3, 7, RM | F_IMM8, ALLF & ~EF_CF & ~EF_ZF},
    {"bsf", {0x0F, 0xBC}, 2, -1, RM, ALLF & ~EF_ZF}, {"bsr", {0x0F, 0xBD}, 2, -1, RM, ALLF & ~EF_ZF},
    {"shld i", {0x0F, 0xA4}, 2, -1, RM | F_IMM8, EF_OF | 0x10000}, {"shld cl", {0x0F, 0xA5}, 2, -1, RM, EF_OF | 0x10000}, {"shrd i", {0x0F, 0xAC}, 2, -1, RM | F_IMM8, EF_OF | 0x10000}, {"shrd cl", {0x0F, 0xAD}, 2, -1, RM, EF_OF | 0x10000},
    {"cmpxchg8", {0x0F, 0xB0}, 2, -1, RM | F_CMPX, 0}, {"cmpxchg", {0x0F, 0xB1}, 2, -1, RM | F_CMPX, 0}, {"lock cmpxchg", {0xF0, 0x0F, 0xB1}, 3, -1, F_MEM | F_CMPX, 0}, {"xadd8", {0x0F, 0xC0}, 2, -1, RM, 0}, {"xadd", {0x0F, 0xC1}, 2, -1, RM, 0}, {"lock xadd", {0xF0, 0x0F, 0xC1}, 3, -1, F_MEM, 0}, {"cmpxchg8b", {0x0F, 0xC7}, 2, 1, F_MEM | F_CMPX, 0}, {"bswap", {0x0F, 0xCB}, 2, 0, F_NOMODRM, 0},
#define X87M(n, o, d) {"x87 " n, {o}, 1, d, F_MEM | F_X87, 0}
    X87M("fadd m32", 0xD8, 0), X87M("fmul m32", 0xD8, 1), X87M("fcom m32", 0xD8, 2), X87M("fcomp m32", 0xD8, 3), X87M("fsub m32", 0xD8, 4), X87M("fsubr m32", 0xD8, 5), X87M("fdiv m32", 0xD8, 6), X87M("fdivr m32", 0xD8, 7),
    X87M("fld m32", 0xD9, 0), X87M("fst m32", 0xD9, 2), X87M("fstp m32", 0xD9, 3), X87M("fnstcw", 0xD9, 7), X87M("fiadd m32", 0xDA, 0), X87M("fisubr m32", 0xDA, 5), X87M("fild m32", 0xDB, 0), X87M("fisttp m32", 0xDB, 1), X87M("fist m32", 0xDB, 2), X87M("fistp m32", 0xDB, 3), X87M("fld m80", 0xDB, 5), X87M("fstp m80", 0xDB, 7),
    X87M("fadd m64", 0xDC, 0), X87M("fcomp m64", 0xDC, 3), X87M("fsub m64", 0xDC, 4), X87M("fdivr m64", 0xDC, 7), X87M("fld m64", 0xDD, 0), X87M("fisttp m64", 0xDD, 1), X87M("fst m64", 0xDD, 2), X87M("fstp m64", 0xDD, 3), X87M("fnstsw m", 0xDD, 7), X87M("fimul m16", 0xDE, 1), X87M("fild m16", 0xDF, 0), X87M("fist m16", 0xDF, 2), X87M("fistp m16", 0xDF, 3), X87M("fild m64", 0xDF, 5), X87M("fistp m64", 0xDF, 7),
#define X87R_(n, o, d) {"x87 " n, {o}, 1, d, F_REG | F_X87, 0}
    X87R_("fadd st,st", 0xD8, 0), X87R_("fmul", 0xD8, 1), X87R_("fcom", 0xD8, 2), X87R_("fcomp", 0xD8, 3), X87R_("fsub", 0xD8, 4), X87R_("fsubr", 0xD8, 5), X87R_("fdiv", 0xD8, 6), X87R_("fdivr", 0xD8, 7), X87R_("fld st", 0xD9, 0), X87R_("fxch", 0xD9, 1),
    X87R_("fadd sti", 0xDC, 0), X87R_("fmul sti", 0xDC, 1), X87R_("fsubr sti", 0xDC, 4), X87R_("fsub sti", 0xDC, 5), X87R_("fdivr sti", 0xDC, 6), X87R_("fdiv sti", 0xDC, 7), X87R_("faddp", 0xDE, 0), X87R_("fmulp", 0xDE, 1), X87R_("fsubrp", 0xDE, 4), X87R_("fsubp", 0xDE, 5), X87R_("fdivrp", 0xDE, 6), X87R_("fdivp", 0xDE, 7),
    X87R_("fst sti", 0xDD, 2), X87R_("fstp sti", 0xDD, 3), X87R_("fucom", 0xDD, 4), X87R_("fucomp", 0xDD, 5), X87R_("fucomi", 0xDB, 5), X87R_("fcomi", 0xDB, 6), X87R_("fucomip", 0xDF, 5), X87R_("fcomip", 0xDF, 6), X87R_("fcmovb", 0xDA, 0), X87R_("fcmove", 0xDA, 1), X87R_("fcmovbe", 0xDA, 2), X87R_("fcmovu", 0xDA, 3), X87R_("fcmovnb", 0xDB, 0), X87R_("fcmovnu", 0xDB, 3),
#define X87C(n, o, q) {"x87 " n, {o, q}, 2, 0, F_NOMODRM | F_X87, 0}
#define X87T(n, o, q) {"x87 " n, {o, q}, 2, 0, F_NOMODRM | F_X87 | F_APPROX | F_SMALLX, 0}
    X87C("fchs", 0xD9, 0xE0), X87C("fabs", 0xD9, 0xE1), X87C("ftst", 0xD9, 0xE4), X87C("fxam", 0xD9, 0xE5), X87C("fld1", 0xD9, 0xE8), X87C("fldpi", 0xD9, 0xEB), X87C("fldz", 0xD9, 0xEE), X87C("fsqrt", 0xD9, 0xFA), X87C("frndint", 0xD9, 0xFC), X87C("fcompp", 0xDE, 0xD9), X87C("fucompp", 0xDA, 0xE9), X87C("fnstsw ax", 0xDF, 0xE0), X87C("fincstp", 0xD9, 0xF7), X87C("fdecstp", 0xD9, 0xF6),
    X87T("f2xm1", 0xD9, 0xF0), X87T("fyl2x", 0xD9, 0xF1), X87T("fptan", 0xD9, 0xF2), X87T("fpatan", 0xD9, 0xF3), X87T("fxtract", 0xD9, 0xF4), X87T("fprem", 0xD9, 0xF8), X87T("fprem1", 0xD9, 0xF5), X87T("fyl2xp1", 0xD9, 0xF9), X87T("fsincos", 0xD9, 0xFB), X87T("fscale", 0xD9, 0xFD), X87T("fsin", 0xD9, 0xFE), X87T("fcos", 0xD9, 0xFF),
#define S4(n, o) {n "ps", {0x0F, o}, 2, -1, RM | F_FP, 0}, {n "pd", {0x66, 0x0F, o}, 3, -1, RM | F_FP, 0}, {n "ss", {0xF3, 0x0F, o}, 3, -1, RM | F_FP, 0}, {n "sd", {0xF2, 0x0F, o}, 3, -1, RM | F_FP, 0}
    S4("add", 0x58), S4("mul", 0x59), S4("sub", 0x5C), S4("min", 0x5D), S4("div", 0x5E), S4("max", 0x5F), S4("sqrt", 0x51), S4("mov ld ", 0x10), S4("mov st ", 0x11), S4("cvtxx ", 0x5A), S4("cvtsi2", 0x2A), S4("cvtt2si ", 0x2C), S4("cvt2si ", 0x2D),
    {"rcpps", {0x0F, 0x53}, 2, -1, RM | F_FP | F_APPROX, 0}, {"rcpss", {0xF3, 0x0F, 0x53}, 3, -1, RM | F_FP | F_APPROX, 0}, {"rsqrtps", {0x0F, 0x52}, 2, -1, RM | F_FP | F_APPROX, 0}, {"rsqrtss", {0xF3, 0x0F, 0x52}, 3, -1, RM | F_FP | F_APPROX, 0},
    {"movddup", {0xF2, 0x0F, 0x12}, 3, -1, RM | F_FP, 0}, {"movsldup", {0xF3, 0x0F, 0x12}, 3, -1, RM | F_FP, 0}, {"movshdup", {0xF3, 0x0F, 0x16}, 3, -1, RM | F_FP, 0}, {"movlps/hlps", {0x0F, 0x12}, 2, -1, RM | F_FP, 0}, {"movhps/lhps", {0x0F, 0x16}, 2, -1, RM | F_FP, 0}, {"movlps st", {0x0F, 0x13}, 2, -1, F_MEM | F_FP, 0}, {"movhps st", {0x0F, 0x17}, 2, -1, F_MEM | F_FP, 0}, {"movlpd", {0x66, 0x0F, 0x12}, 3, -1, F_MEM | F_FP, 0}, {"movhpd", {0x66, 0x0F, 0x16}, 3, -1, F_MEM | F_FP, 0},
    {"unpcklps", {0x0F, 0x14}, 2, -1, RM | F_FP, 0}, {"unpckhps", {0x0F, 0x15}, 2, -1, RM | F_FP, 0}, {"unpcklpd", {0x66, 0x0F, 0x14}, 3, -1, RM | F_FP, 0}, {"unpckhpd", {0x66, 0x0F, 0x15}, 3, -1, RM | F_FP, 0},
    {"movaps ld", {0x0F, 0x28}, 2, -1, RM | F_FP, 0}, {"movaps st", {0x0F, 0x29}, 2, -1, RM | F_FP, 0}, {"movdqa ld", {0x66, 0x0F, 0x6F}, 3, -1, RM, 0}, {"movdqu ld", {0xF3, 0x0F, 0x6F}, 3, -1, RM, 0}, {"movdqa st", {0x66, 0x0F, 0x7F}, 3, -1, RM, 0}, {"movdqu st", {0xF3, 0x0F, 0x7F}, 3, -1, RM, 0}, {"movq mm ld", {0x0F, 0x6F}, 2, -1, RM, 0}, {"movq mm st", {0x0F, 0x7F}, 2, -1, RM, 0}, {"movntps", {0x0F, 0x2B}, 2, -1, F_MEM, 0}, {"movntdq", {0x66, 0x0F, 0xE7}, 3, -1, F_MEM, 0}, {"movntq", {0x0F, 0xE7}, 2, -1, F_MEM, 0},
    {"ucomiss", {0x0F, 0x2E}, 2, -1, RM | F_FP, 0}, {"comiss", {0x0F, 0x2F}, 2, -1, RM | F_FP, 0}, {"ucomisd", {0x66, 0x0F, 0x2E}, 3, -1, RM | F_FP, 0}, {"comisd", {0x66, 0x0F, 0x2F}, 3, -1, RM | F_FP, 0},
    {"movmskps", {0x0F, 0x50}, 2, -1, F_REG | F_FP, 0}, {"movmskpd", {0x66, 0x0F, 0x50}, 3, -1, F_REG | F_FP, 0}, {"andps", {0x0F, 0x54}, 2, -1, RM, 0}, {"andnps", {0x0F, 0x55}, 2, -1, RM, 0}, {"orps", {0x0F, 0x56}, 2, -1, RM, 0}, {"xorpd", {0x66, 0x0F, 0x57}, 3, -1, RM, 0},
    {"cvtdq2ps", {0x0F, 0x5B}, 2, -1, RM, 0}, {"cvtps2dq", {0x66, 0x0F, 0x5B}, 3, -1, RM | F_FP, 0}, {"cvttps2dq", {0xF3, 0x0F, 0x5B}, 3, -1, RM | F_FP, 0}, {"cvtdq2pd", {0xF3, 0x0F, 0xE6}, 3, -1, RM, 0}, {"cvttpd2dq", {0x66, 0x0F, 0xE6}, 3, -1, RM | F_FP, 0}, {"cvtpd2dq", {0xF2, 0x0F, 0xE6}, 3, -1, RM | F_FP, 0},
    {"movd xmm,rm", {0x66, 0x0F, 0x6E}, 3, -1, RM, 0}, {"movd mm,rm", {0x0F, 0x6E}, 2, -1, RM, 0}, {"movd rm,xmm", {0x66, 0x0F, 0x7E}, 3, -1, RM, 0}, {"movd rm,mm", {0x0F, 0x7E}, 2, -1, RM, 0}, {"movq xmm,rm", {0xF3, 0x0F, 0x7E}, 3, -1, RM, 0}, {"movq rm,xmm", {0x66, 0x0F, 0xD6}, 3, -1, RM, 0}, {"movq2dq", {0xF3, 0x0F, 0xD6}, 3, -1, F_REG, 0}, {"movdq2q", {0xF2, 0x0F, 0xD6}, 3, -1, F_REG, 0},
    {"pshufd", {0x66, 0x0F, 0x70}, 3, -1, RM | F_IMM8, 0}, {"pshuflw", {0xF2, 0x0F, 0x70}, 3, -1, RM | F_IMM8, 0}, {"pshufhw", {0xF3, 0x0F, 0x70}, 3, -1, RM | F_IMM8, 0}, {"pshufw", {0x0F, 0x70}, 2, -1, RM | F_IMM8, 0}, {"shufps", {0x0F, 0xC6}, 2, -1, RM | F_IMM8 | F_FP, 0}, {"shufpd", {0x66, 0x0F, 0xC6}, 3, -1, RM | F_IMM8 | F_FP, 0},
#define SI(n, o, d) {n " xmm", {0x66, 0x0F, o}, 3, d, F_REG | F_IMM8, 0}, {n " mm", {0x0F, o}, 2, d, F_REG | F_IMM8, 0}
    SI("psrlw i", 0x71, 2), SI("psraw i", 0x71, 4), SI("psllw i", 0x71, 6), SI("psrld i", 0x72, 2), SI("psrad i", 0x72, 4), SI("pslld i", 0x72, 6), SI("psrlq i", 0x73, 2), SI("psllq i", 0x73, 6), {"psrldq", {0x66, 0x0F, 0x73}, 3, 3, F_REG | F_IMM8, 0}, {"pslldq", {0x66, 0x0F, 0x73}, 3, 7, F_REG | F_IMM8, 0},
    {"haddps", {0xF2, 0x0F, 0x7C}, 3, -1, RM | F_FP, 0}, {"haddpd", {0x66, 0x0F, 0x7C}, 3, -1, RM | F_FP, 0}, {"hsubps", {0xF2, 0x0F, 0x7D}, 3, -1, RM | F_FP, 0}, {"addsubps", {0xF2, 0x0F, 0xD0}, 3, -1, RM | F_FP, 0}, {"addsubpd", {0x66, 0x0F, 0xD0}, 3, -1, RM | F_FP, 0},
    {"cmpps", {0x0F, 0xC2}, 2, -1, RM | F_FP | F_IMM8, 0x20000}, {"cmppd", {0x66, 0x0F, 0xC2}, 3, -1, RM | F_FP | F_IMM8, 0x20000}, {"cmpss", {0xF3, 0x0F, 0xC2}, 3, -1, RM | F_FP | F_IMM8, 0x20000}, {"cmpsd", {0xF2, 0x0F, 0xC2}, 3, -1, RM | F_FP | F_IMM8, 0x20000},
    {"pinsrw xmm", {0x66, 0x0F, 0xC4}, 3, -1, RM | F_IMM8, 0}, {"pinsrw mm", {0x0F, 0xC4}, 2, -1, RM | F_IMM8, 0}, {"pextrw xmm", {0x66, 0x0F, 0xC5}, 3, -1, F_REG | F_IMM8, 0}, {"pextrw mm", {0x0F, 0xC5}, 2, -1, F_REG | F_IMM8, 0}, {"pmovmskb xmm", {0x66, 0x0F, 0xD7}, 3, -1, F_REG, 0}, {"pmovmskb mm", {0x0F, 0xD7}, 2, -1, F_REG, 0}, {"lddqu", {0xF2, 0x0F, 0xF0}, 3, -1, F_MEM, 0},
#define PI(o) {"pint " #o " xmm", {0x66, 0x0F, o}, 3, -1, RM, 0}, {"pint " #o " mm", {0x0F, o}, 2, -1, RM, 0}
    PI(0x60), PI(0x61), PI(0x62), PI(0x63), PI(0x64), PI(0x65), PI(0x66), PI(0x67), PI(0x68), PI(0x69), PI(0x6A), PI(0x6B), {"punpcklqdq", {0x66, 0x0F, 0x6C}, 3, -1, RM, 0}, {"punpckhqdq", {0x66, 0x0F, 0x6D}, 3, -1, RM, 0}, PI(0x74), PI(0x75), PI(0x76), PI(0xD1), PI(0xD2), PI(0xD3), PI(0xD4), PI(0xD5), PI(0xD8), PI(0xD9), PI(0xDA), PI(0xDB), PI(0xDC), PI(0xDD), PI(0xDE), PI(0xDF), PI(0xE0), PI(0xE1), PI(0xE2), PI(0xE3), PI(0xE4), PI(0xE5), PI(0xE8), PI(0xE9), PI(0xEA), PI(0xEB), PI(0xEC), PI(0xED), PI(0xEE), PI(0xEF), PI(0xF1), PI(0xF2), PI(0xF3), PI(0xF4), PI(0xF5), PI(0xF6), PI(0xF8), PI(0xF9), PI(0xFA), PI(0xFB), PI(0xFC), PI(0xFD), PI(0xFE),
};

static int same_d(double a, double b, int approx) {
    if (a != a && b != b) return 1;
    if (!memcmp(&a, &b, 8)) return 1;
    if (approx) return fabs(a - b) <= 1e-12 + 1e-11 * fabs(a);
    return a == b && a != 0;
}
static int same_f(float a, float b, double tol) {
    if (tol > 0 && (a != a || b != b || isinf(a) || isinf(b))) return 1;       /* rcp / rsqrt of a denormal */
    if (a != a && b != b) return 1;
    if (!memcmp(&a, &b, 4)) return 1;
    return tol > 0 && (fabs((double)a - b) <= tol * fabs((double)a) || (fabsf(a) > 1e30f && fabsf(b) > 1e30f) || (fabsf(a) < 1e-30f && fabsf(b) < 1e-30f));
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 2000;
    const char *only = argc > 2 ? argv[2] : NULL;
    mmap((void *)(uintptr_t)CODE, 0x20000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mmap((void *)(uintptr_t)SCR, SCR_SIZE, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy((void *)(uintptr_t)STUB, stub_start, (size_t)(stub_end - stub_start));
    uint32_t back = STUB + (uint32_t)(stub_back - stub_start);
    void (*native)(void) = (void (*)(void))(uintptr_t)STUB;
    if (getenv("RECORD")) rec = fopen(getenv("RECORD"), "wb");
    if (getenv("REPLAY") && !(play = fopen(getenv("REPLAY"), "rb"))) { printf("cannot open the record file\n"); return 2; }
#if !defined(__x86_64__)
    if (!play) { printf("this processor cannot run x86 code: REPLAY=<file> is needed\n"); return 2; }
#endif
    void usf_interp_thread(CPU *);
    static CPU cpu;
    usf_interp_thread(&cpu);
    uint8_t *S = (uint8_t *)(uintptr_t)STATE, *scr = (uint8_t *)(uintptr_t)SCR;
    static uint8_t init[SCR_SIZE], nat[SCR_SIZE];
    int nforms = (int)(sizeof forms / sizeof forms[0]), badforms = 0;
    long total = 0;
    W8(0x10000F00u, 0xC3);
    for (int fi = 0; fi < nforms; fi++) {
        const Form *F = &forms[fi];
        if (only && !strstr(F->name, only)) continue;
        if (getenv("VERBOSE")) fprintf(stderr, "%s\n", F->name);
        int bad = 0, done = 0;
        for (int it = 0; it < rounds && (bad < 3 || rec || play); it++) {        /* (a record file: always all of them) */
            uint8_t *code = (uint8_t *)(uintptr_t)CODE;
            int n = 0;
            for (int k = 0; k < F->nb; k++) code[n++] = F->b[k];
            int mem = 0;
            uint32_t rmreg = 0;
            if (F->fl & F_LEA) {
                uint8_t mr = (uint8_t)((rnd() % 3) << 6 | (rnd() & 0x3F));
                code[n++] = mr;
                int a16 = F->b[0] == 0x67;
                if (!a16 && (mr & 7) == 4) { uint8_t sib = (uint8_t)rnd(); code[n++] = sib; if ((sib & 7) == 5 && (mr >> 6) == 0) { uint32_t d = rnd(); memcpy(code + n, &d, 4); n += 4; } }
                if (a16) { if ((mr >> 6) == 0 && (mr & 7) == 6) { code[n++] = (uint8_t)rnd(); code[n++] = (uint8_t)rnd(); } if ((mr >> 6) == 2) { code[n++] = (uint8_t)rnd(); code[n++] = (uint8_t)rnd(); } }
                else if (((mr >> 6) == 0 && (mr & 7) == 5) || (mr >> 6) == 2) { uint32_t d = rnd(); memcpy(code + n, &d, 4); n += 4; }
                if ((mr >> 6) == 1) code[n++] = (uint8_t)rnd();
            } else if (!(F->fl & F_NOMODRM)) {
                mem = (F->fl & F_MEM) && (!(F->fl & F_REG) || (rnd() & 1));
                uint32_t rg = F->reg >= 0 ? (uint32_t)F->reg : rnd() & 7;
                if (mem) { code[n++] = (uint8_t)(rg << 3 | 5); uint32_t d = OPND; memcpy(code + n, &d, 4); n += 4; }
                else { rmreg = (F->fl & F_X87) ? rnd() % 6 : rnd() & 7; code[n++] = (uint8_t)(0xC0 | rg << 3 | rmreg); }
            }
            uint32_t imm = rint_();
            if (F->undef & 0x20000) imm &= 7;
            if (F->fl & F_IMM8) code[n++] = (uint8_t)imm;
            if (F->fl & F_IMM16) { memcpy(code + n, &imm, 2); n += 2; }
            if (F->fl & F_IMM32) { memcpy(code + n, &imm, 4); n += 4; }
            int ilen = n;
            code[n++] = 0xEA; memcpy(code + n, &back, 4); n += 4; code[n++] = 0x33; code[n++] = 0;

            /* a random state */
            uint32_t reg[8], fl = 0x202 | (rnd() & (ALLF));
            for (int k = 0; k < 8; k++) reg[k] = rint_();
            reg[4] = STK - (rnd() % 16) * 4;
            if (F->fl & F_STACK) reg[5] = STK - (rnd() % 16) * 4;
            for (uint32_t k = 0; k < SCR_SIZE; k += 4) { uint32_t v = (F->fl & F_FP) ? 0 : rint_(); if (F->fl & (F_FP)) { float q = rflt(); memcpy(&v, &q, 4); } memcpy(init + k, &v, 4); }
            if ((F->fl & F_FP) && (rnd() & 1)) for (uint32_t k = 0; k < 64; k += 8) { double d = rdbl(); memcpy(init + 0x100 + k, &d, 8); }
            if (F->fl & F_X87) { uint32_t k = rnd() % 4; if (k < 2) { float q = rflt(); memcpy(init + 0x100, &q, 4); } if (k == 2 || F->b[0] == 0xDC || (F->b[0] == 0xDD && F->reg == 0)) { double d = rdbl(); memcpy(init + 0x100, &d, 8); }
                                 if (F->b[0] == 0xDB && F->reg == 5) f80_put(init + 0x100, rdbl()); }
            if (F->fl & F_STR) {
                reg[1] = rnd() % 24; reg[6] = SCR + 0x800 + rnd() % 64; reg[7] = SCR + 0x900 + rnd() % 64;
                if (rnd() & 1) memcpy(init + (reg[7] - SCR) - 100, init + (reg[6] - SCR) - 100, 200 - rnd() % 60);
                if (rnd() % 4 == 0) memset(init + (reg[7] - SCR) - 100, (int)(reg[0] & 0xFF), 90 + rnd() % 60);
                if (rnd() & 1) fl |= 0x400;
            }
            if (F->fl & F_CMPX) {
                if (rnd() & 1) { if (mem) memcpy(&reg[0], init + 0x100, 4); else reg[rmreg] = reg[0]; if (mem) memcpy(&reg[2], init + 0x104, 4); }
            }
            if (F->fl & F_BITS) { uint8_t mr = code[F->nb]; reg[(mr >> 3) & 7] = (uint32_t)((int32_t)(rnd() % 1024) - 512); if (((mr >> 3) & 7) == 4) continue; }
            double st[8];
            XMM x[8];
            uint64_t mm[8];
            for (int k = 0; k < 8; k++) {
                st[k] = (F->fl & F_SMALLX) ? ((double)(rnd() % 20000) - 10000.0) / 10001.0 * ((F->b[1] == 0xF0 || F->b[1] == 0xF9) ? 0.25 : (F->b[1] == 0xFD && k == 1) ? 60 : 3.0) : rdbl();
                if ((F->fl & F_SMALLX) && F->b[1] == 0xF1 && k == 0) st[k] = fabs(st[k]) + 1e-3;
                for (int j = 0; j < 4; j++) { if (F->fl & F_FP) x[k].f[j] = rflt(); else x[k].u[j] = rint_(); }
                if ((F->fl & F_FP) && (rnd() & 1)) { x[k].d[0] = rdbl(); x[k].d[1] = rdbl(); }
                if (!(F->fl & F_FP) && rnd() % 3 == 0) { x[k].q[0] = rnd() % 70; }
                mm[k] = rnd() % 3 == 0 ? rnd() % 70 : (uint64_t)rint_() << 32 | rint_();
            }
            /* divisions: keep only states the CPU accepts */
            if (F->fl & F_DIV) {
                int sgn = F->reg == 7, w = F->b[0] == 0xF6 ? 1 : F->b[0] == 0x66 ? 2 : 4;
                if (rnd() % 4) reg[2] = sgn ? ((int32_t)reg[0] < 0 ? 0xFFFFFFFFu : 0) : rnd() % 100;
                uint32_t d = mem ? *(uint32_t *)(init + 0x100) : w == 1 ? ((uint8_t *)&reg[rmreg & 3])[rmreg >> 2] : reg[rmreg];
                if (w == 1) {
                    if (sgn) { int32_t q = (int8_t)d; if (!q || (int16_t)reg[0] / q > 127 || (int16_t)reg[0] / q < -128) continue; }
                    else if (!(d & 255) || (reg[0] & 0xFFFF) / (d & 255) > 255) continue;
                } else if (w == 2) {
                    uint32_t nn = (reg[2] & 0xFFFF) << 16 | (reg[0] & 0xFFFF);
                    if (sgn) { int32_t q = (int16_t)d; if (!q || (int64_t)(int32_t)nn / q > 32767 || (int64_t)(int32_t)nn / q < -32768) continue; }
                    else if (!(d & 0xFFFF) || nn / (d & 0xFFFF) > 0xFFFF) continue;
                } else {
                    uint64_t nn = (uint64_t)reg[2] << 32 | reg[0];
                    if (sgn) { int64_t q = (int32_t)d; if (!q || (q == -1 && nn == (1ull << 63))) continue; int64_t z = (int64_t)nn / q; if (z != (int32_t)z) continue; }
                    else if (!d || (nn / d) >> 32) continue;
                }
            }
            uint32_t top = rnd() & 7;
            int usesmm = !(F->fl & F_X87);

            /* native */
            memcpy(scr, init, SCR_SIZE);
            memcpy(S, reg, 32);
            memcpy(S + 32, &fl, 4);
            uint8_t *fx = S + 512;
            memset(fx, 0, 512);
            if (usesmm) top = 0;
            uint16_t cw = 0x027F, sw = (uint16_t)(top << 11);
            memcpy(fx, &cw, 2); memcpy(fx + 2, &sw, 2); fx[4] = 0xFF;
            uint32_t mx = 0x1F80, mxm = 0xFFFF; memcpy(fx + 24, &mx, 4); memcpy(fx + 28, &mxm, 4);
            for (int k = 0; k < 8; k++) {
                if (usesmm) { memcpy(fx + 32 + 16 * k, &mm[k], 8); fx[32 + 16 * k + 8] = 0xFF; fx[32 + 16 * k + 9] = 0xFF; }
                else f80_put(fx + 32 + 16 * k, st[k]);
                memcpy(fx + 160 + 16 * k, &x[k], 16);
            }
            /* a stack that is not full: loads must not overflow it */
            if (!usesmm) fx[4] = (uint8_t)~(1u << ((top + 7) & 7) | 1u << ((top + 6) & 7));
            uint32_t entry = CODE; uint16_t cs32 = 0x23;
            memcpy(S + 136, &entry, 4); memcpy(S + 140, &cs32, 2);
            if (!play) { native(); memcpy(nat, scr, SCR_SIZE); }
            if (rec || play) xfer(S, init, nat);
            uint32_t nreg[8], nfl;
            memcpy(nreg, S + 64, 32); memcpy(&nfl, S + 96, 4);
            uint8_t *fo = S + 1024;

            /* interpreter: the same instruction followed by a jump that ends the frame */
            memcpy(scr, init, SCR_SIZE);
            code[ilen] = 0xCC;
            memset(&cpu, 0, sizeof cpu);
            memcpy(&cpu.eax, reg, 32);
            cpu.fr = fl & ALLF; cpu.fk = FK(FK_RAW, 4); cpu.df = (fl >> 10) & 1;
            cpu.fpu_cw = cw; cpu.top = top; cpu.mxcsr = mx;
            for (uint32_t k = 0; k < 8; k++) { cpu.st[(top + k) & 7] = st[k]; cpu.xmm[k] = x[k]; cpu.mm[k] = mm[k]; }
            static CPU res;
            last_exc = 0;
            {   /* run it as a call whose frame starts far up, stopped by int3 */
                extern CPU *cap; cap = &res;
                uint32_t keep = cpu.esp;
                cpu.esp = STK + 0x800;
                W32(cpu.esp, 0x7FF00000u);
                uint8_t *pre = (uint8_t *)(uintptr_t)(CODE + 0x800);
                pre[0] = 0xBC; memcpy(pre + 1, &keep, 4);              /* mov esp, keep; the instruction; int3 */
                memcpy(pre + 5, code, (size_t)ilen);
                pre[5 + ilen] = 0xCC;
                uint32_t k80 = *(uint32_t *)(init + (STK + 0x800 - SCR));
                (void)k80;
                usf_interp(&cpu, CODE + 0x800);
                memcpy(scr + (STK + 0x800 - SCR), init + (STK + 0x800 - SCR), 4);
                memcpy(scr + 0x1800, nat + 0x1800, 4);               /* the slot usf_exception wrote (compared below if it matters) */
            }
            total++;
            done++;
            char why[256] = "";
            if (last_exc != 0x80000003u) snprintf(why, sizeof why, "exception %08x", last_exc);
            for (int k = 0; k < 8 && !why[0]; k++) if (nreg[k] != (&res.eax)[k]) snprintf(why, sizeof why, "reg %d: cpu %08x interp %08x (was %08x)", k, nreg[k], (&res.eax)[k], reg[k]);
            uint32_t ifl = fl_eflags(res.fk, res.fr, res.fa, res.fb), und = F->undef & ALLF;
            if (F->undef & 0x10000) {                                   /* shifts: count 0 defines all; 1 defines OF */
                uint32_t cnt = (F->fl & F_IMM8) ? imm & 31 : reg[1] & 31;
                if (cnt == 0) und = 0; else if (cnt == 1) und = 0; else und = EF_OF;
                uint32_t bits = F->b[0] == 0x66 ? 16 : (F->b[0] == 0xD2 || F->b[0] == 0xC0) ? 8 : 32;
                if (cnt >= bits) und |= EF_CF;
            } else if (F->undef == EF_OF) { uint32_t cnt = (F->fl & F_IMM8) ? imm & 31 : reg[1] & 31; if (cnt <= 1) und = 0; }
            if (!why[0] && ((nfl ^ ifl) & ALLF & ~und)) snprintf(why, sizeof why, "flags: cpu %03x interp %03x (undefined %03x, was %03x)", nfl & ALLF, ifl & ALLF, und, fl & ALLF);
            if (!why[0] && ((nfl >> 10) & 1) != res.df) snprintf(why, sizeof why, "direction flag");
            if (!why[0]) {
                uint32_t nsw = *(uint16_t *)(fo + 2), ntop = (nsw >> 11) & 7;
                if (!usesmm) {
                    if (ntop != res.top) snprintf(why, sizeof why, "x87 top: cpu %u interp %u", ntop, res.top);
                    uint32_t cmask = 0x4500;
                    if (strstr(F->name, "fxam") || strstr(F->name, "fprem")) cmask = 0x4700;
                    if (strstr(F->name, "fsin") || strstr(F->name, "fcos") || strstr(F->name, "fptan")) cmask = 0x0400;
                    else if ((F->fl & F_APPROX) && !strstr(F->name, "fprem")) cmask = 0;
                    if (!strstr(F->name, "com") && !strstr(F->name, "ftst") && !strstr(F->name, "fxam") && !strstr(F->name, "fprem") && !strstr(F->name, "fsin") && !strstr(F->name, "fcos") && !strstr(F->name, "fptan")) cmask = 0;
                    if (strstr(F->name, "comi")) cmask = 0;
                    if (!why[0] && ((nsw ^ res.fpu_sw) & cmask)) snprintf(why, sizeof why, "x87 status: cpu %04x interp %04x", nsw & 0x4700, res.fpu_sw & 0x4700);
                    uint8_t tag = fo[4];
                    for (uint32_t k = 0; k < 8 && !why[0]; k++) {
                        if (!(tag >> ((ntop + k) & 7) & 1)) continue;
                        double q = f80_get(fo + 32 + 16 * k);
                        if (!same_d(q, res.st[(res.top + k) & 7], F->fl & F_APPROX)) snprintf(why, sizeof why, "st(%u): cpu %.17g interp %.17g", k, q, res.st[(res.top + k) & 7]);
                    }
                } else for (int k = 0; k < 8 && !why[0]; k++) {
                    uint64_t v; memcpy(&v, fo + 32 + 16 * k, 8);
                    if (v != res.mm[k]) snprintf(why, sizeof why, "mm%d: cpu %016lx interp %016lx", k, v, res.mm[k]);
                }
                for (int k = 0; k < 8 && !why[0]; k++) {
                    XMM v; memcpy(&v, fo + 160 + 16 * k, 16);
                    if (memcmp(&v, &res.xmm[k], 16)) {
                        int ok = 0;
                        if (F->fl & F_FP) {
                            ok = 1; for (int j = 0; j < 4; j++) ok &= same_f(v.f[j], res.xmm[k].f[j], F->fl & F_APPROX ? 4e-4 : 0);
                            if (!ok) ok = same_d(v.d[0], res.xmm[k].d[0], 0) && same_d(v.d[1], res.xmm[k].d[1], 0);
                        }
                        if (!ok) snprintf(why, sizeof why, "xmm%d: cpu %016lx_%016lx interp %016lx_%016lx", k, v.q[1], v.q[0], res.xmm[k].q[1], res.xmm[k].q[0]);
                    }
                }
                if (!why[0] && memcmp(nat, scr, SCR_SIZE)) {
                    for (uint32_t k = 0; k < SCR_SIZE; k++) if (nat[k] != scr[k]) {
                        if (k >= 0x1800 && k < 0x1804) continue;
                        uint32_t a, b; memcpy(&a, nat + (k & ~3u), 4); memcpy(&b, scr + (k & ~3u), 4);
                        if ((F->fl & F_FP) && ((a & 0x7FFFFFFF) > 0x7F800000 || (*(uint32_t *)(nat + (k & ~7u) + 4) & 0x7FFFFFFF) >= 0x7FF80000)) { k |= 7; continue; }
                        if (!strcmp(F->name, "pushfd") && ((a ^ b) & ~0x10u) == 0) { k |= 3; continue; }
                        if (!strcmp(F->name, "x87 fnstsw m") && ((a ^ b) & 0x3800u) == 0) { k |= 3; continue; }
                        if (strstr(F->name, "fst m32") || strstr(F->name, "fstp m32")) { float q, z; memcpy(&q, &a, 4); memcpy(&z, &b, 4); if (same_f(q, z, 0)) { k |= 3; continue; } }
                        if (strstr(F->name, "fstp m80") && (nat[0x109] & 0x7F) == 0x7F) { k |= 15; continue; }
                        if (strstr(F->name, "fst m64") || strstr(F->name, "fstp m64")) { double q, z; memcpy(&q, nat + 0x100, 8); memcpy(&z, scr + 0x100, 8); if (same_d(q, z, 0)) { k |= 7; continue; } }
                        snprintf(why, sizeof why, "memory +%x: cpu %08x interp %08x", k & ~3u, a, b);
                        break;
                    }
                }
            }
            if (why[0]) {
                if (bad < 3) printf("BAD %-16s ", F->name);
                for (int k = 0; k < ilen && bad < 3; k++) printf("%02x", code[k]);
                if (bad < 3) printf("  %s\n", why);
                bad++;
            }
        }
        if (bad) badforms++;
        if (!done) printf("never ran: %s\n", F->name);
    }
    if (rec) fclose(rec);
    printf("%d forms, %ld instructions compared, %d forms with a difference\n", nforms, total, badforms);
    return badforms != 0;
}
CPU *cap;
/* int3 reaches usf_exception: the state there is the result */
