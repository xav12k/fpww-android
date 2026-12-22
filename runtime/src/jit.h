/* The x86 -> ARM64 translator (jit_arm64.c), for code that appears while the game runs: what Mono's JIT compiler writes.
 * x86interp.c runs everything first; code that runs often is translated and from then on runs as ARM64 code. */
#ifndef USF_JIT_H
#define USF_JIT_H

#include "interp.h"

/* why translated code came back to the dispatcher (usf_jit_go), and where the interpreter goes on */
enum { JX_NEXT = 0,   /* go on at eip */
       JX_JUMP,       /* a jump to eip */
       JX_CALL,       /* a call of eip, the return address is pushed */
       JX_RET,        /* a return to eip, the return address is popped */
       JX_LINK,       /* (internal) a jump to a block not translated yet */
       JX_TOP };      /* (internal) the block was made for another x87 state */

#if defined(__aarch64__) && !defined(USF_NO_JIT)
#define USF_JIT 1
#define JC_BITS 18
extern int usf_jit_on, usf_jit_eager;
extern uint64_t *usf_jc;                                      /* eip (low 32 bits) -> offset of its code (high 32) */
int usf_jit_want(uint32_t eip);
/* is it worth leaving the interpreter at this jump target? (translated already, or it has run often enough) */
static inline int jit_want(uint32_t eip) {
    if (!usf_jit_on) return 0;
    if ((uint32_t)__atomic_load_n(&usf_jc[eip & ((1u << JC_BITS) - 1)], __ATOMIC_RELAXED) == eip) return 1;
    return usf_jit_want(eip);
}
void usf_jit_init(void);
uint32_t usf_jit_go(CPU *c, IFrame *f, uint32_t eip, uint32_t *kind);   /* runs translated code; returns where it left */
int usf_jit_write_fault(void *host);                          /* a write to translated code's page: forgets it; 1: retry */
int usf_jit_fault(CPU *c, void *ucontext, uint32_t *eip);     /* a fault in translated code: loads the registers */
void usf_jit_forget(uint32_t addr, uint32_t size);            /* the code there changes or goes away */
#else
static inline int jit_want(uint32_t eip) { (void)eip; return 0; }
static inline void usf_jit_init(void) { }
static inline void usf_jit_forget(uint32_t addr, uint32_t size) { (void)addr; (void)size; }
#endif

#endif
