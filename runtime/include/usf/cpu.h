/* The x86-32 machine state the recompiled code runs on, and how it reaches guest memory.
 *
 * What it is for: every lifted function is `void f_<addr>(CPU *c)`. It loads the registers it uses from `c` into
 * locals at entry, keeps them in locals (so clang allocates host registers), and stores them back before a call,
 * an indirect jump and its return. Guest memory is one 4 GiB reservation: guest address `a` is host `usf_mem + a`,
 * so every 32-bit pointer the game stores stays valid and the image sits at its own base (0x00400000).
 * What it does not do: decide where the stack or heap live (the runtime does) or model segments other than fs
 * (the TEB, used by SEH and TLS).
 */
#ifndef USF_CPU_H
#define USF_CPU_H

#include <stdint.h>
#include <string.h>

typedef union {
    float f[4];
    double d[2];
    uint8_t b[16];
    uint16_t w[8];
    uint32_t u[4];
    int32_t i[4];
    uint64_t q[2];
} XMM;

typedef struct CPU {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t df;            /* direction flag (rep movs/stos direction) */
    uint32_t fk, fr, fa, fb; /* lazy flags (flags.h) across calls and returns: the CRT's hand-written assembly
                               (math helpers) tests flags its callee set */
    uint32_t fs_base;       /* guest address of the current thread's TEB */
    XMM xmm[8];
    uint64_t mm[8];          /* MMX registers (kept apart from the x87 stack; only Crypto++ uses MMX) */
    uint32_t mxcsr;
    /* x87: values are kept as doubles (see x87.h for what that changes) */
    double st[8];
    uint32_t top;           /* index of st(0) in st[] */
    uint16_t fpu_cw;        /* control word (rounding mode for fist/fistp, precision) */
    uint16_t fpu_sw;        /* status word condition bits C0..C3 from the last compare */
    /* fields below are used by the runtime and the interpreter only (offsets above never change) */
    int64_t st_int[8];      /* exact integer behind st[i] when `fild m64` loaded it: 64-bit copies through the x87
                               stack (MSVC's and Mono's way to move a long atomically) keep all 64 bits */
    void *interp;           /* innermost interpreter frame of this thread (x86interp.c) */
    void *thread;           /* the Windows thread it belongs to (process.c) */
    uint32_t in_hle;        /* > 0: inside a Windows call, the registers here are exact */
} CPU;

/* Base of the 4 GiB guest memory reservation: a fixed address (64 GiB, free in every Android and Linux process: the
 * kernel puts libraries, stacks and heaps far above, ART's heap below 4 GiB). As a constant the compiler keeps it in a
 * register; as a variable it was read again after every store, since any store might have changed it. */
#ifdef USF_VAR_BASE                                           /* (the interpreter's test: guest = host addresses) */
extern uint8_t *usf_mem;
#else
#define usf_mem ((uint8_t *)0x1000000000ull)
#endif

typedef uint32_t u32a __attribute__((aligned(1), may_alias));
typedef uint16_t u16a __attribute__((aligned(1), may_alias));
typedef uint64_t u64a __attribute__((aligned(1), may_alias));
typedef float f32a __attribute__((aligned(1), may_alias));
typedef double f64a __attribute__((aligned(1), may_alias));

#define HOST(a) (usf_mem + (uint32_t)(a))
#include "usf/mem.h"

static inline XMM xmm_load(uint32_t a) { XMM x; memcpy(&x, HOST(a), 16); return x; }
static inline void xmm_store(uint32_t a, XMM x) { memcpy(HOST(a), &x, 16); }

/* pause (a waiting loop's body): on ARM an isb, a short stall that lets the other core get on ("yield" does nothing) */
#if defined(__aarch64__)
#define USF_PAUSE() __asm__ volatile("isb" ::: "memory")
#else
#define USF_PAUSE() __builtin_ia32_pause()
#endif

/* Calls that leave lifted code: indirect calls/jumps through the dispatch table, import thunks, and the trap for
 * an address the lifter never saw (reported with the address so it can be added to the function list). */
void usf_icall(CPU *c, uint32_t target);
void usf_unknown(CPU *c, uint32_t at, const char *why) __attribute__((noreturn));
/* Interprets guest code at `target` as a call (return address already on the guest stack): code the lifter never saw,
 * such as what Mono's JIT compiler writes while the game runs. */
void usf_interp(CPU *c, uint32_t target);
/* Lifted code leaving its own function body for an address in the middle of code (an instruction the lifter could not
 * translate, a jump it could not follow): the rest of the function runs interpreted and returns for it. esp0 is esp at
 * the function's entry, where its return address is. */
void usf_jump(CPU *c, uint32_t target, uint32_t esp0);
/* One instruction the lifter has no C for (rare MMX/SSE forms), by the interpreter. */
void usf_step(CPU *c, uint32_t at);
/* Runs a lifted function that has exception handlers: if one is taken, the function goes on in the interpreter. */
void usf_guarded(CPU *c, void (*body)(CPU *));
/* fild / fistp of 64-bit integers, exact beyond 53 bits when the value is only copied */
void usf_fild64(CPU *c, uint32_t addr);
void usf_fistp64(CPU *c, uint32_t addr);
/* the x87 functions (sin, 2^x - 1, remainders...) by the second byte of D9 xx; environment and state in memory */
void usf_x87_d9(CPU *c, uint32_t op);
void usf_x87_mem(CPU *c, int what, uint32_t addr);
uint64_t usf_rdtsc(void);
/* cpuid: the runtime answers with a fixed, conservative x86 feature set (SSE2, no later extensions). */
void usf_cpuid(CPU *c, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx);

#endif
