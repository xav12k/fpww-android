/* Atomic operations on addresses that are not a multiple of their size.
 *
 * x86 does them anywhere; ARM64 faults (SIGBUS, BUS_ADRALN) when they are not aligned, on newer cores only when they
 * also cross a 16-byte line. Mono patches the 4-byte displacement of a CALL with InterlockedExchange, at any address.
 * What it does: the operation again under one lock, with plain accesses: for the Interlocked functions (called with an
 * address), and for an ARM instruction that just faulted, wherever it is (interpreter, converted code).
 * On processors without ARMv8.1's atomic instructions (before 2018) it finishes the load / store-exclusive loop.
 * What it does not do: make it atomic against a plain or an aligned access to a part of the same bytes.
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
        SET(rt, old);
        /* the loop's other instructions, up to its store: a store at an odd address may fail without a fault (then the
         * loop never ends), so it is done here. Only what compilers put there is known: add, sub, logic, cmp, branches. */
        uint64_t *pc = (uint64_t *)&uc->uc_mcontext.pc;
        int zf = 0;
        for (int k = 0; k < 16; k++) {
            *pc += 4;
            uint32_t q = *(uint32_t *)(uintptr_t)*pc;
            unsigned d = q & 31, a = q >> 5 & 31, b = q >> 16 & 31, sh = q >> 10 & 63;
            uint64_t w = q >> 31 ? ~0ull : 0xFFFFFFFFull, u = X(a) & w, v = (X(b) & w) << sh & w, res;
            if ((q & 0x3FE07C00u) == 0x08007C00u) {
                size_t zz = (size_t)1 << (q >> 30);
                n = X(d);
                lk();
                uint64_t now = 0;
                memcpy(&now, p, zz);
                int ok = now == old && zz == z;
                if (ok) memcpy(p, &n, zz);
                ul();
                SET(b, !ok);
                *pc += 4;
                return 1;
            }
            if ((q & 0x1F200000u) == 0x0B200000u && (q >> 21 & 7) == 1) {      /* add, sub with an extended register (uxtb, uxth) */
                unsigned ext = q >> 13 & 7;
                uint64_t e = X(b);
                e = ext == 0 ? (uint8_t)e : ext == 1 ? (uint16_t)e : ext == 2 ? (uint32_t)e : e;
                res = (q >> 30 & 1 ? u - e : u + e) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1FE00000u) == 0x0B000000u) {
                res = (q >> 30 & 1 ? u - v : u + v) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1FC00000u) == 0x0A000000u) {
                if (q >> 21 & 1) v = ~v & w;
                unsigned o = q >> 29 & 3;
                res = o == 0 || o == 3 ? u & v : o == 1 ? u | v : u ^ v;
                if (o == 3) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1F800000u) == 0x11000000u) {     /* add, sub with a number */
                v = (uint64_t)(q >> 10 & 0xFFFu) << (q >> 22 & 1 ? 12 : 0);
                if (a == 31) return 0;
                res = (q >> 30 & 1 ? u - v : u + v) & w;
                if (q >> 29 & 1) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0x1F800000u) == 0x12000000u) {     /* and, orr, eor, ands with a pattern */
                unsigned len = 31u - (unsigned)__builtin_clz((q >> 22 & 1) << 6 | (~sh & 63u)), size = 1u << len, ones = (sh & (size - 1)) + 1, rot = b & 63u & (size - 1), o = q >> 29 & 3;
                uint64_t e = ones == 64 ? ~0ull : (1ull << ones) - 1, em = size == 64 ? ~0ull : (1ull << size) - 1;
                if (q >> 22 & 1) rot = q >> 16 & 63;
                if (rot) e = (e >> rot | e << (size - rot)) & em;
                for (unsigned g = size; g < 64; g *= 2) e |= e << g;
                v = e & w;
                res = o == 0 || o == 3 ? u & v : o == 1 ? u | v : u ^ v;
                if (o == 3) zf = !res;
                if (d != 31) x[d] = res;
            } else if ((q & 0xFF00001Eu) == 0x54000000u) {     /* b.eq, b.ne: a compare that failed leaves the loop */
                if (zf != (int)(q & 1)) { *pc += (uint64_t)((int64_t)((int32_t)(q << 8) >> 13) * 4); return 1; }
            } else return 0;
        }
        return 0;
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
