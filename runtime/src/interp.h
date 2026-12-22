/* The x86 interpreter's frames, shared by x86interp.c and seh.c. */
#ifndef USF_INTERP_H
#define USF_INTERP_H

#include <setjmp.h>
#include <stdint.h>

#include "usf/cpu.h"

/* One per usf_interp call. Guest code can leave a function without returning (Mono's exceptions, longjmp, SEH): it
 * sets esp and jumps. The frame that owns the new esp is found here and the host stack is unwound to it. */
typedef struct IFrame {
    struct IFrame *prev;
    uint32_t entry_esp;                 /* address of the return address this call came with */
    uint32_t ret;                       /* that return address */
    uint32_t resume;                    /* where to go on after a jump from an inner frame */
    const uint8_t *volatile cur;        /* the instruction being executed (host address), for faults */
    uint32_t native;                    /* lifted code is running under this frame: a fault is not at `cur` */
    uint32_t stay;                      /* the rest of a lifted function: jumps do not go back to lifted code */
    uint32_t fault_code, fault_addr, fault_write;
    jmp_buf jb;
} IFrame;

enum { IJ_RESUME = 1, IJ_FAULT = 2, IJ_RETURN = 3 };

void usf_goto_guest(CPU *c, uint32_t eip) __attribute__((noreturn));  /* go on at eip with c->esp, unwinding */
int usf_is_native(uint32_t target);     /* a Windows function (thunk) or a lifted function */
void usf_native_call(CPU *c, uint32_t target);

/* seh.c: runs the exception through the guest's handlers; returns the address to continue at (registers loaded) */
uint32_t usf_exception(CPU *c, uint32_t code, uint32_t eip, uint32_t flags, uint32_t n, const uint32_t *info);

#endif
