/* Atomic operations at odd addresses (unaligned.c). */
#ifndef USF_UNALIGNED_H
#define USF_UNALIGNED_H
#include <stdint.h>
enum { UA_XCHG, UA_ADD, UA_CAS };
uint32_t usf_unaligned_op(void *p, int op, uint32_t v, uint32_t expected);   /* 32-bit; returns the old value */
int usf_unaligned_fault(void *ucontext);                 /* from the SIGBUS handler: 1 when the instruction is done */
#endif
