/* Guest memory: the process heap (HeapAlloc and friends) and pages (VirtualAlloc, stacks, images).
 *
 * The 4 GiB guest address space (the game is "large address aware", so all of it may be used):
 *   00010000..00400000  small runtime blocks (PEB, environment)      00400000..0164B000  FireProWrestlingW.exe
 *   01700000..10000000  pages                                        10000000..10231000  mono.dll
 *   10300000..20000000  pages (other DLLs)                           20000000..60000000  the heap
 *   60000000..7FF00000  pages                                        7FF00000..7FF10000  thunks
 *   80000000..FFFF0000  pages, used when the rest is full
 * What it does: gmalloc/gfree/grealloc are a boundary-tag allocator with segregated free lists (16-byte aligned
 * payloads, as SSE code and lock-free 8-byte atomics need); the page functions keep the state and protection of every
 * 4 KiB page, because Mono's garbage collector asks for them with VirtualQuery.
 * What it does not do: enforce protections (all guest memory above 64 KiB is readable, writable and "executable").
 */
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>

#include "hle.h"
#include "jit.h"

#define ARENA_LO 0x20000000u
#define ARENA_HI 0x60000000u
#define NBINS 64

/* Block: [size | used] header (4 bytes), payload, footer (4 bytes); size is a multiple of 16 and includes both; blocks
 * start at 12 mod 16, so payloads are 16-byte aligned. Footer: size when free; slack << 4 | 1 when used (the bytes the
 * caller did not ask for, so HeapSize answers the exact size). A free block also holds next/prev links. */
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t bins[NBINS];
static uint32_t top;                    /* first never-used address */

static int bin_of(uint32_t size) {
    uint32_t s = size >> 4;
    if (s < 32) return (int)s;          /* exact bins up to 496 bytes */
    int b = 31 - __builtin_clz(s);      /* then one bin per power of two */
    return 32 + (b - 5) < NBINS ? 32 + (b - 5) : NBINS - 1;
}

#define HDR(b) R32(b)
#define NEXT(b) R32((b) + 4u)
#define PREV(b) R32((b) + 8u)

static void unlink_free(uint32_t b) {
    uint32_t n = NEXT(b), p = PREV(b);
    if (p) W32(p + 4u, n); else bins[bin_of(HDR(b) & ~15u)] = n;
    if (n) W32(n + 8u, p);
}

static void push_free(uint32_t b, uint32_t sz) {
    W32(b, sz);
    W32(b + sz - 4u, sz);
    int k = bin_of(sz);
    W32(b + 4u, bins[k]);
    W32(b + 8u, 0);
    if (bins[k]) W32(bins[k] + 8u, b);
    bins[k] = b;
}

void heap_init(void) {
    top = ARENA_LO + 12u;
    memset(bins, 0, sizeof bins);
}

static uint32_t take(uint32_t b, uint32_t sz, uint32_t size) {
    W32(b, sz | 1u);
    W32(b + sz - 4u, (sz - 8u - size) << 4 | 1u);
    return b + 4u;
}

static uint32_t alloc_locked(uint32_t size) {
    if (size > 0x3FFFFF00u) return 0;
    uint32_t need = (size + 8u + 15u) & ~15u;
    for (int k = bin_of(need); k < NBINS; k++) {
        int tries = 0;
        for (uint32_t b = bins[k]; b; b = NEXT(b)) {
            uint32_t sz = HDR(b) & ~15u;
            if (sz < need) { if (++tries > 64) break; continue; }   /* a long unlucky list: use a larger bin */
            unlink_free(b);
            if (sz - need >= 32u) { push_free(b + need, sz - need); sz = need; }
            return take(b, sz, size);
        }
    }
    if (top + need > ARENA_HI) return 0;
    uint32_t b = top;
    top += need;
    return take(b, need, size);
}

uint32_t gmalloc(uint32_t size) {
    pthread_mutex_lock(&heap_lock);
    uint32_t p = alloc_locked(size);
    pthread_mutex_unlock(&heap_lock);
    if (!p) fprintf(stderr, "usf: heap full (asked for %u bytes)\n", size);
    return p;
}

uint32_t gcalloc(uint32_t size) {
    uint32_t p = gmalloc(size);
    if (p) memset(HOST(p), 0, size);
    return p;
}

uint32_t gsize(uint32_t p) {
    if (!p) return 0;
    uint32_t sz = R32(p - 4u) & ~15u;
    return sz - 8u - (R32(p - 4u + sz - 4u) >> 4);
}

void gfree(uint32_t p) {
    if (!p) return;
    if (p < ARENA_LO || p >= ARENA_HI) { usf_log("gfree(%08x): not from this heap\n", p); return; }
    pthread_mutex_lock(&heap_lock);
    uint32_t b = p - 4u, sz = HDR(b) & ~15u;
    if (!(HDR(b) & 1u)) { pthread_mutex_unlock(&heap_lock); fprintf(stderr, "usf: heap: %08x freed twice\n", p); return; }
    if (b > ARENA_LO + 12u && !(R32(b - 4u) & 1u)) {        /* merge with the free block before */
        uint32_t psz = R32(b - 4u) & ~15u;
        b -= psz;
        unlink_free(b);
        sz += psz;
    }
    if (b + sz < top && !(HDR(b + sz) & 1u)) {              /* merge with the free block after */
        uint32_t nsz = HDR(b + sz) & ~15u;
        unlink_free(b + sz);
        sz += nsz;
    }
    if (b + sz == top) {                                    /* give the tail back, and its memory to the system */
        if (sz > 0x100000u) { uint32_t lo = (b + 4095u) & ~4095u; madvise(HOST(lo), (b + sz) - lo, MADV_DONTNEED); }
        top = b;
    } else {
        push_free(b, sz);
        if (sz > 0x100000u) { uint32_t lo = (b + 16u + 4095u) & ~4095u, hi = (b + sz - 8u) & ~4095u; madvise(HOST(lo), hi - lo, MADV_DONTNEED); }
    }
    pthread_mutex_unlock(&heap_lock);
}

/* in_place: fail rather than move */
uint32_t grealloc2(uint32_t p, uint32_t size, int in_place);
uint32_t grealloc2(uint32_t p, uint32_t size, int in_place) {
    if (!p) return gmalloc(size);
    uint32_t sz = R32(p - 4u) & ~15u, cap = sz - 8u, old = gsize(p);
    if (size <= cap) { W32(p - 4u + sz - 4u, (cap - size) << 4 | 1u); return p; }
    if (in_place) return 0;
    uint32_t n = gmalloc(size);
    if (n) { memcpy(HOST(n), HOST(p), old); gfree(p); }
    return n;
}
uint32_t grealloc(uint32_t p, uint32_t size) {
    if (p && !size) { gfree(p); return 0; }
    return grealloc2(p, size, 0);
}

/* ---- pages ---- */
enum { PG_FREE = 0, PG_RESERVED = 1, PG_COMMIT = 2 };
static uint8_t pg_state[1u << 20], pg_prot[1u << 20];
typedef struct { uint32_t lo, hi, type; uint8_t prot; } Region;       /* hi: exclusive (0 never happens) */
static Region regions[16384];
static int nregions;
static pthread_mutex_t page_lock = PTHREAD_MUTEX_INITIALIZER;

static int region_at(uint32_t a) {                                    /* sorted by lo: the region holding a, or -1 */
    int lo = 0, hi = nregions - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (a < regions[m].lo) hi = m - 1;
        else if (a >= regions[m].hi) lo = m + 1;
        else return m;
    }
    return -1;
}
static int range_free(uint32_t lo, uint32_t hi) {
    int i = 0;
    while (i < nregions && regions[i].hi <= lo) i++;
    return i == nregions || regions[i].lo >= hi;
}
static uint32_t find_range(uint32_t size) {
    static const uint32_t win[][2] = {{0x60000000u, 0x7FF00000u}, {0x10300000u, 0x20000000u}, {0x01700000u, 0x10000000u},
                                      {0x80000000u, 0xFFFF0000u}};
    for (int w = 0; w < 4; w++) {
        uint32_t cand = win[w][0];
        for (int i = 0; i < nregions && cand + size > cand && cand + size <= win[w][1]; i++) {
            if (regions[i].hi <= cand) continue;
            if (regions[i].lo >= cand + size) break;
            cand = (regions[i].hi + 0xFFFFu) & ~0xFFFFu;
        }
        if (cand + size > cand && cand + size <= win[w][1]) return cand;
    }
    return 0;
}
static void set_pages(uint32_t lo, uint32_t hi, uint8_t st, uint8_t prot) {
    usf_jit_forget(lo, hi - lo);                                      /* translated code there, if any, is gone */
    memset(pg_state + (lo >> 12), st, (hi - lo) >> 12);
    memset(pg_prot + (lo >> 12), prot, (hi - lo) >> 12);
}

/* Reserves [want, want + size), or any place when want is 0. type: 0x20000 private, 0x40000 mapped, 0x1000000 image. */
uint32_t gregion(uint32_t want, uint32_t size, int commit, uint8_t prot, uint32_t type);
uint32_t gregion(uint32_t want, uint32_t size, int commit, uint8_t prot, uint32_t type) {
    uint32_t off = want & 0xFFFFu;
    size = (size + off + 4095u) & ~4095u;
    want &= ~0xFFFFu;
    if (!size) return 0;
    pthread_mutex_lock(&page_lock);
    uint32_t at = 0;
    if (want) { if (want + size > want && range_free(want, want + size) &&
                    (want + size <= ARENA_LO || want >= ARENA_HI) && !(want < 0x7FF10000u && want + size > 0x7FF00000u)) at = want; }
    else at = find_range(size);
    if (at && nregions < (int)(sizeof regions / sizeof regions[0])) {
        int i = nregions++;
        while (i > 0 && regions[i - 1].lo > at) { regions[i] = regions[i - 1]; i--; }
        regions[i] = (Region){at, at + size, type, prot};
        set_pages(at, at + size, commit ? PG_COMMIT : PG_RESERVED, commit ? prot : 0);
    } else at = 0;
    pthread_mutex_unlock(&page_lock);
    return at;
}
uint32_t gpages(uint32_t want, uint32_t size) { return gregion(want, size, 1, 4, 0x20000u); }

void gpages_free(uint32_t addr) {
    pthread_mutex_lock(&page_lock);
    int i = region_at(addr);
    if (i >= 0) {
        madvise(HOST(regions[i].lo), regions[i].hi - regions[i].lo, MADV_DONTNEED);
        set_pages(regions[i].lo, regions[i].hi, PG_FREE, 0);
        nregions--;
        for (; i < nregions; i++) regions[i] = regions[i + 1];
    }
    pthread_mutex_unlock(&page_lock);
}

uint32_t k32_VirtualAlloc(CPU *c, uint32_t a) {
    uint32_t addr = ARG(0), size = ARG(1), type = ARG(2), prot = ARG(3) & 0xFFu, r = 0;
    if (type & 0x80000u) return addr;                                 /* MEM_RESET */
    if (size && ((type & 0x2000u) || !addr)) r = gregion(addr, size, (type & 0x1000u) != 0, (uint8_t)prot, 0x20000u);
    else if (size) {                                                  /* MEM_COMMIT inside a reservation */
        uint32_t lo = addr & ~4095u, hi = (addr + size + 4095u) & ~4095u;
        pthread_mutex_lock(&page_lock);
        int i = region_at(lo);
        if (i >= 0 && hi <= regions[i].hi) { set_pages(lo, hi, PG_COMMIT, (uint8_t)prot); r = lo; }
        pthread_mutex_unlock(&page_lock);
    }
    if (!r) set_last_error(c, addr ? 487u : 8u);                      /* ERROR_INVALID_ADDRESS, NOT_ENOUGH_MEMORY */
    usf_log("VirtualAlloc(%08x, %x, %x, %x) -> %08x\n", addr, size, type, prot, r);
    return r;
}
uint32_t k32_VirtualFree(CPU *c, uint32_t a) {
    uint32_t addr = ARG(0), size = ARG(1);
    if (ARG(2) & 0x8000u) {
        pthread_mutex_lock(&page_lock);
        int i = region_at(addr), ok = i >= 0 && regions[i].lo == addr;
        pthread_mutex_unlock(&page_lock);
        if (!ok) { set_last_error(c, 487); return 0; }
        gpages_free(addr);
        return 1;
    }
    pthread_mutex_lock(&page_lock);                                   /* MEM_DECOMMIT */
    int i = region_at(addr);
    if (i >= 0) {
        uint32_t lo = size ? addr & ~4095u : regions[i].lo, hi = size ? (addr + size + 4095u) & ~4095u : regions[i].hi;
        if (hi > regions[i].hi) hi = regions[i].hi;
        madvise(HOST(lo), hi - lo, MADV_DONTNEED);
        set_pages(lo, hi, PG_RESERVED, 0);
    }
    pthread_mutex_unlock(&page_lock);
    return i >= 0;
}
uint32_t k32_VirtualProtect(CPU *c, uint32_t a) {
    uint32_t lo = ARG(0) & ~4095u, hi = (ARG(0) + ARG(1) + 4095u) & ~4095u, old = 4;
    (void)c;
    if (lo < ARENA_LO || lo >= ARENA_HI) {
        old = pg_prot[lo >> 12] ? pg_prot[lo >> 12] : 4u;
        memset(pg_prot + (lo >> 12), (int)(ARG(2) & 0xFFu), (hi - lo) >> 12);
    }
    if (ARG(3)) W32(ARG(3), old);
    return 1;
}
uint32_t k32_VirtualQuery(CPU *c, uint32_t a) {
    uint32_t p = ARG(0) & ~4095u, out = ARG(1), base = p, abase = 0, aprot = 0, end, st = 0x10000u, prot = 1, type = 0;
    (void)c;
    if (ARG(2) < 28) return 0;
    pthread_mutex_lock(&page_lock);
    if (p >= ARENA_LO && p < ARENA_HI) {                              /* the heap: one region up to its top */
        uint32_t t = (top + 4095u) & ~4095u;
        abase = ARENA_LO; aprot = 4; type = 0x20000u;
        if (p < t) { end = t; st = 0x1000u; prot = 4; } else { end = ARENA_HI; st = 0x2000u; prot = 0; }
    } else {
        int i = region_at(p);
        if (i >= 0) {
            uint32_t k = p >> 12, e = regions[i].hi >> 12, s0 = pg_state[k], p0 = pg_prot[k];
            while (k < e && pg_state[k] == s0 && pg_prot[k] == p0) k++;
            end = k << 12;
            abase = regions[i].lo; aprot = regions[i].prot; type = regions[i].type;
            st = s0 == PG_COMMIT ? 0x1000u : 0x2000u;
            prot = s0 == PG_COMMIT ? p0 : 0;
        } else {
            int n = 0;
            while (n < nregions && regions[n].lo <= p) n++;
            end = n < nregions ? regions[n].lo : 0xFFFF0000u;
            if (p < ARENA_LO && end > ARENA_LO) end = ARENA_LO;
        }
    }
    pthread_mutex_unlock(&page_lock);
    W32(out, base); W32(out + 4, abase); W32(out + 8, aprot); W32(out + 12, end - base); W32(out + 16, st);
    W32(out + 20, prot); W32(out + 24, type);
    return 28;
}
