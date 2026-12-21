/* Differential test, lifted side: runs the C version of one function (private/lifted, linked in) on x86-64.
 *
 * What it does: reserves 4 GiB of address space with no access and opens only the regions the oracle maps, so a
 * stray access faults on both sides; builds a CPU with the same registers, xmm, x87 control word (0x27F) and the
 * same return address slot, calls the lifted function through the address table, and reports the state after it.
 * It also provides the runtime calls the lifted code needs (usf_icall, usf_unknown, usf_cpuid, 80-bit floats).
 * What it does not do: answer imports (an import call ends the sample as a crash, like the oracle's int3).
 *
 * build: see tools/difftest/build.sh
 */
#include "common.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "usf/cpu.h"
#include "usf/table.h"

uint8_t *usf_mem;

int platform_map(uint32_t addr, uint32_t size) {
    return mprotect(G(addr), size, PROT_READ | PROT_WRITE);
}

static void (*lookup(uint32_t a))(CPU *) {
    unsigned lo = 0, hi = usf_table_count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (usf_table[mid].addr < a) lo = mid + 1; else hi = mid;
    }
    return lo < usf_table_count && usf_table[lo].addr == a ? usf_table[lo].fn : NULL;
}

void usf_icall(CPU *c, uint32_t target) {
    void (*fn)(CPU *) = lookup(target);
    if (!fn) usf_unknown(c, target, "indirect call to an address with no lifted function");
    fn(c);
}

void usf_unknown(CPU *c, uint32_t at, const char *why) {
    (void)c;
    if (getenv("DIFFTEST_VERBOSE")) fprintf(stderr, "usf_unknown %08x: %s\n", at, why);
    _exit(3);
}

void usf_cpuid(CPU *c, uint32_t *a, uint32_t *b, uint32_t *cc, uint32_t *d) {
    (void)c;
    uint32_t leaf = *a;
    *a = *b = *cc = *d = 0;
    if (leaf == 0) { *a = 1; *b = 0x756E6547; *d = 0x49656E69; *cc = 0x6C65746E; }   /* "GenuineIntel" */
    else if (leaf == 1) { *a = 0x000306A9; *d = 0x078BFBFF; *cc = 0x00000001; }      /* SSE, SSE2, SSE3 */
}

double usf_f80_load(uint32_t addr) {
#if defined(__x86_64__)
    long double v;
    memcpy(&v, HOST(addr), 10);
    return (double)v;
#else
#error "80-bit floats: software conversion needed on this host"
#endif
}

void usf_f80_store(uint32_t addr, double v) {
    long double x = v;
    memcpy(HOST(addr), &x, 10);
}

void platform_init(void) {}

void platform_run(uint32_t target, const GuestIn *in, GuestOut *out) {
    CPU c;
    memset(&c, 0, sizeof c);
    c.eax = in->r[0]; c.ecx = in->r[1]; c.edx = in->r[2]; c.ebx = in->r[3];
    c.ebp = in->r[5]; c.esi = in->r[6]; c.edi = in->r[7];
    memcpy(c.xmm, in->xmm, sizeof in->xmm);
    c.esp = in->r[4] - 4u;
    W32(c.esp, SENTINEL);
    c.fs_base = G_TEB;
    c.fpu_cw = 0x027F;
    c.mxcsr = 0x1F80;
    const char *st = getenv("DIFFTEST_ST0");
    if (st) { c.top = 7; c.st[7] = atof(st); }
    void (*fn)(CPU *) = lookup(target);
    if (!fn) _exit(4);
    fn(&c);
    uint32_t r[8] = {c.eax, c.ecx, c.edx, c.ebx, c.esp, c.ebp, c.esi, c.edi};
    memcpy(out->r, r, sizeof r);
    memcpy(out->xmm, c.xmm, sizeof out->xmm);
    out->top = c.top;
    if (c.top) { double v = c.st[c.top & 7u]; memcpy(&out->st0, &v, 8); }
}

/* A fault outside the guest regions: the original read memory that only exists in the oracle's own process (its
 * libc, its heap). Not comparable, so it is reported apart from a crash. */
static void on_segv(int sig, siginfo_t *si, void *ctx) {
    (void)sig; (void)ctx;
    uintptr_t a = (uintptr_t)si->si_addr - (uintptr_t)usf_mem;
    int inside = a < (1ull << 32) && ((a >= G_IMAGE && a < G_IMAGE + 0x9BA000u) || (a >= G_SCRATCH && a < G_SCRATCH + REGION) ||
                                      (a >= G_STACK && a < G_STACK + REGION) || (a >= G_TEB && a < G_TRAP + 0x1000u));
    _exit(inside ? 5 : 6);
}

int main(int argc, char **argv) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    usf_mem = mmap(NULL, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (usf_mem == MAP_FAILED) { perror("reserve 4 GiB"); return 1; }
    g_base = usf_mem;
    return difftest_main(argc, argv);
}
