/* Atomic operations on addresses that are not a multiple of their size.
 *
 * x86 does them anywhere; ARM64 faults (SIGBUS, BUS_ADRALN) when they are not aligned, on newer cores only when they
 * also cross a 16-byte line. Mono patches the 4-byte displacement of a CALL with InterlockedExchange, at any address.
 * What it does: the operation again under one lock, with plain accesses: for the Interlocked functions (called with an
 * address), and for an ARM instruction that just faulted, wherever it is (interpreter, converted code).
 * What it does not do: finish a load-exclusive / store-exclusive loop on processors where the store at an odd address
 * fails without a fault (none with ARMv8.1's atomic instructions, which phones since 2018 have); make it atomic against a plain or an aligned access to a part of the same bytes.
 */
#include "unaligned.h"

#include <signal.h>
#include <string.h>

#include "hle.h"

static int busy;
static void lk(void) { while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) USF_PAUSE(); }
static void ul(void) { __atomic_store_n(&busy, 0, __ATOMIC_RELEASE); }

uint32_t usf_unaligned_op(void *p, int op, uint32_t v, uint32_t expected) {
    uint32_t old, n;
    lk();
    memcpy(&old, p, 4);
    n = op == UA_ADD ? old + v : v;
    if (op != UA_CAS || old == expected) memcpy(p, &n, 4);
    ul();
    return old;
}

#ifdef __aarch64__
#include <ucontext.h>
static __thread uint64_t held_at, held_v;                     /* the value a load-exclusive of this thread read */

int usf_unaligned_fault(void *ucontext) {
    ucontext_t *uc = ucontext;
    uint32_t i = *(uint32_t *)(uintptr_t)uc->uc_mcontext.pc;
    uint64_t *x = (uint64_t *)uc->uc_mcontext.regs;
    unsigned rt = i & 31, rn = i >> 5 & 31, rs = i >> 16 & 31;
    size_t z = (size_t)1 << (i >> 30);
    uint64_t at = rn == 31 ? uc->uc_mcontext.sp : x[rn], m = z == 8 ? ~0ull : (1ull << (8 * z)) - 1, old = 0, n;
    uint8_t *p = (uint8_t *)(uintptr_t)at;
#define X(r) ((r) == 31 ? 0 : x[r])
#define SET(r, v) do { if ((r) != 31) x[r] = (v); } while (0)
    if ((i & 0x3F200C00u) == 0x38200000u) {                   /* swp, ldadd, ldclr, ldeor, ldset, ldsmax ... ldumin */
        unsigned op = i >> 12 & 15;
        uint64_t v = X(rs) & m;
        if (op > 8) return 0;
        int sh = 64 - 8 * (int)z;
        lk();
        memcpy(&old, p, z);
        int64_t so = (int64_t)(old << sh), sv = (int64_t)(v << sh);
        n = op == 8 ? v : op == 0 ? old + v : op == 1 ? old & ~v : op == 2 ? old ^ v : op == 3 ? old | v : op == 4 ? (so > sv ? old : v)
          : op == 5 ? (so < sv ? old : v) : op == 6 ? (old > v ? old : v) : (old < v ? old : v);
        memcpy(p, &n, z);
        ul();
        SET(rt, old);
    } else if ((i & 0x3FA07C00u) == 0x08A07C00u) {            /* cas */
        n = X(rt);
        lk();
        memcpy(&old, p, z);
        if (old == (X(rs) & m)) memcpy(p, &n, z);
        ul();
        SET(rs, old);
    } else if ((i & 0x3FFF7C00u) == 0x085F7C00u) {            /* ldxr, ldaxr */
        lk();
        memcpy(&old, p, z);
        ul();
        held_at = at; held_v = old;
        SET(rt, old);
    } else if ((i & 0x3FE07C00u) == 0x08007C00u) {            /* stxr, stlxr: done if the value is still the one read */
        n = X(rt);
        lk();
        memcpy(&old, p, z);
        int ok = held_at == at && old == held_v;
        if (ok) memcpy(p, &n, z);
        ul();
        held_at = 0;
        SET(rs, !ok);
    } else if ((i & 0x3FFFFC00u) == 0x08DFFC00u) {            /* ldar */
        memcpy(&old, p, z);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        SET(rt, old);
    } else if ((i & 0x3FFFFC00u) == 0x089FFC00u) {            /* stlr */
        n = X(rt);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy(p, &n, z);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    } else return 0;
    uc->uc_mcontext.pc += 4;
    return 1;
}
#else
int usf_unaligned_fault(void *ucontext) { (void)ucontext; return 0; }
#endif
