/* Windows structured exceptions for guest code.
 *
 * What it does: a fault in guest code (null pointer, division by zero...) or RaiseException becomes an
 * EXCEPTION_RECORD and a CONTEXT on the guest stack; vectored handlers run first (Mono turns null pointers into
 * NullReferenceException there), then the chain of handlers at fs:[0], then the unhandled-exception filter. A handler
 * may change the CONTEXT and continue, or unwind (RtlUnwind) and jump into its own function: usf_goto_guest unwinds
 * the host stack to match.
 * What it does not do: faults inside lifted code (its registers are in host registers): those end in a crash report.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hle.h"
#include "interp.h"
#include "thread.h"
#include "usf/flags.h"
#include "usf/x87.h"

#define CTX_SIZE 716u
#define REC_SIZE 80u
static uint32_t vectored[16], g_filter;
static int nvectored;

void ctx_store(CPU *c, uint32_t p, uint32_t eip);
void ctx_store(CPU *c, uint32_t p, uint32_t eip) {
    memset(HOST(p), 0, CTX_SIZE);
    W32(p, 0x1003Fu);                                         /* CONTEXT_ALL */
    W32(p + 0x1C, 0xFFFF0000u | c->fpu_cw);
    W32(p + 0x20, 0xFFFF0000u | x87_status(c));
    W32(p + 0x24, 0xFFFF0000u);
    for (uint32_t i = 0; i < 8; i++) usf_f80_store(p + 0x38 + 10 * i, ST(i));
    W32(p + 0x8C, 0x2B); W32(p + 0x90, 0x53); W32(p + 0x94, 0x2B); W32(p + 0x98, 0x2B);
    W32(p + 0x9C, c->edi); W32(p + 0xA0, c->esi); W32(p + 0xA4, c->ebx); W32(p + 0xA8, c->edx);
    W32(p + 0xAC, c->ecx); W32(p + 0xB0, c->eax); W32(p + 0xB4, c->ebp); W32(p + 0xB8, eip);
    W32(p + 0xBC, 0x23);
    W32(p + 0xC0, fl_eflags(c->fk, c->fr, c->fa, c->fb) | (c->df << 10) | 0x202u);
    W32(p + 0xC4, c->esp); W32(p + 0xC8, 0x2B);
    uint32_t x = p + 0xCC;                                    /* ExtendedRegisters: an fxsave image */
    W16(x, c->fpu_cw); W16(x + 2, x87_status(c)); W32(x + 24, c->mxcsr);
    for (uint32_t i = 0; i < 8; i++) xmm_store(x + 160 + 16 * i, c->xmm[i]);
}
static uint32_t ctx_load(CPU *c, uint32_t p) {
    c->edi = R32(p + 0x9C); c->esi = R32(p + 0xA0); c->ebx = R32(p + 0xA4); c->edx = R32(p + 0xA8);
    c->ecx = R32(p + 0xAC); c->eax = R32(p + 0xB0); c->ebp = R32(p + 0xB4); c->esp = R32(p + 0xC4);
    uint32_t f = R32(p + 0xC0);
    c->fr = f & 0x2408D5u; c->fk = FK(FK_RAW, 4); c->df = (f >> 10) & 1u;
    c->fpu_cw = (uint16_t)R16(p + 0x1C);
    uint32_t sw = R16(p + 0x20);
    c->top = (sw >> 11) & 7u; c->fpu_sw = (uint16_t)(sw & ~0x3800u);
    for (uint32_t i = 0; i < 8; i++) { ST(i) = usf_f80_load(p + 0x38 + 10 * i); c->xmm[i] = xmm_load(p + 0xCC + 160 + 16 * i); }
    return R32(p + 0xB8);
}

const char *usf_where(uint32_t a, char *buf, size_t n);        /* modules.c: "mono.dll+1234" */
extern __thread uint32_t usf_trail[64], usf_trail_n;

void usf_dump_state(CPU *c, uint32_t eip);
void usf_dump_state(CPU *c, uint32_t eip) {
    char b[160];
    fprintf(stderr, "  at %s, thread %x\n", usf_where(eip, b, sizeof b), c->fs_base ? R32(c->fs_base + 0x24) : 0);
    fprintf(stderr, "  eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x\n", c->eax, c->ebx, c->ecx, c->edx,
            c->esi, c->edi, c->ebp, c->esp);
    if (c->esp >= 0x10000u) {
        fprintf(stderr, "  stack:");
        for (uint32_t i = 0; i < 12; i++) fprintf(stderr, " %08x", R32(c->esp + 4u * i));
        fprintf(stderr, "\n  calls (ebp chain):");
        uint32_t bp = c->ebp;
        for (int i = 0; i < 24 && bp > c->esp - 0x100u && bp < c->esp + 0x200000u && !(bp & 3); i++) {
            fprintf(stderr, " %s", usf_where(R32(bp + 4), b, sizeof b));
            uint32_t nx = R32(bp);
            if (nx <= bp) break;
            bp = nx;
        }
        fprintf(stderr, "\n");
    }
    fprintf(stderr, "  last jumps:");
    for (uint32_t i = 0; i < 24 && i < usf_trail_n; i++) fprintf(stderr, " %s", usf_where(usf_trail[(usf_trail_n - 1 - i) & 63], b, sizeof b));
    fprintf(stderr, "\n");
}

/* A crash in the host's own code (the graphics layer, the phone's driver): which library, where in it, who called it. The
 * frame pointer chain is read through the kernel, so a broken stack cannot make the report crash too. */
static int host_read(uint64_t at, void *to, size_t n) {
    struct iovec l = { to, n }, r = { (void *)(uintptr_t)at, n };
    return syscall(SYS_process_vm_readv, getpid(), &l, 1UL, &r, 1UL, 0UL) == (long)n;
}
static void host_where(uint64_t pc) {
    Dl_info d;
    if (dladdr((void *)(uintptr_t)pc, &d) && d.dli_fname) {
        const char *n = strrchr(d.dli_fname, '/');
        fprintf(stderr, "    %s+0x%llx", n ? n + 1 : d.dli_fname, (unsigned long long)(pc - (uint64_t)(uintptr_t)d.dli_fbase));
        if (d.dli_sname) fprintf(stderr, " (%s+0x%llx)", d.dli_sname, (unsigned long long)(pc - (uint64_t)(uintptr_t)d.dli_saddr));
        fputc('\n', stderr);
    } else fprintf(stderr, "    0x%llx\n", (unsigned long long)pc);
}
static void host_report(void *ucv) {
    char name[17] = "";
    prctl(PR_GET_NAME, name, 0, 0, 0);
    fprintf(stderr, "  thread \"%s\", called from:\n", name);
    uint64_t pc = 0, fp = 0, lr = 0;
#if defined(__aarch64__)
    mcontext_t *m = &((ucontext_t *)ucv)->uc_mcontext;
    pc = m->pc; fp = m->regs[29]; lr = m->regs[30];
#elif defined(__x86_64__)
    mcontext_t *m = &((ucontext_t *)ucv)->uc_mcontext;
    pc = (uint64_t)m->gregs[REG_RIP]; fp = (uint64_t)m->gregs[REG_RBP];
#endif
    host_where(pc);
    if (lr) host_where(lr);
    for (int i = 0; i < 24 && fp && !(fp & 7); i++) {
        uint64_t f[2];
        if (!host_read(fp, f, sizeof f) || !f[1]) break;
        host_where(f[1]);
        if (f[0] <= fp) break;
        fp = f[0];
    }
}

void usf_crash_report(CPU *c, int sig, void *at, void *uc);
void usf_crash_report(CPU *c, int sig, void *at, void *uc) {
    uint8_t *p = at;
    fprintf(stderr, "\nusf: CRASH signal %d", sig);
    if (p >= usf_mem && p < usf_mem + (1ull << 32) + 64) fprintf(stderr, ", guest address %08x", (uint32_t)(p - usf_mem));
    else fprintf(stderr, ", host address %p", at);
    if (c) {
        fprintf(stderr, "%s\n", c->in_hle ? " (inside a Windows call)" : "");
        IFrame *f = c->interp;
        usf_dump_state(c, f ? (uint32_t)(f->cur - usf_mem) : R32(c->esp));
    } else fprintf(stderr, " (not a game thread)\n");
    if (uc && (!c || c->in_hle)) host_report(uc);
    fflush(stderr);
}

uint32_t usf_exception(CPU *c, uint32_t code, uint32_t eip, uint32_t flags, uint32_t n, const uint32_t *info) {
    uint32_t esp0 = c->esp;
    static __thread int depth;
    if (getenv("USF_LOG_EXC") || usf_log_on) {
        char b[160];
        fprintf(stderr, "usf: exception %08x at %s", code, usf_where(eip, b, sizeof b));
        for (uint32_t i = 0; i < n && i < 4; i++) fprintf(stderr, " %08x", info[i]);
        fprintf(stderr, "\n");
    }
    if (++depth > 8) { fprintf(stderr, "usf: exceptions inside exception handlers, giving up\n"); goto dead; }
    uint32_t base = (c->esp - 64u - CTX_SIZE - REC_SIZE - 32u) & ~15u;
    uint32_t ctx = base + 32u, rec = ctx + CTX_SIZE, ptrs = base + 16u;
    ctx_store(c, ctx, eip);
    W32(rec, code); W32(rec + 4, flags); W32(rec + 8, 0); W32(rec + 12, eip);
    W32(rec + 16, n);
    for (uint32_t i = 0; i < n && i < 15; i++) W32(rec + 20 + 4 * i, info[i]);
    W32(ptrs, rec); W32(ptrs + 4, ctx);
    c->esp = base;
    for (int i = 0; i < nvectored; i++) {
        uint32_t h = vectored[i];
        if (h && guest_call(c, h, CONV_STDCALL, 1, ptrs) == 0xFFFFFFFFu) { depth--; return ctx_load(c, ctx); }
    }
    for (uint32_t fr = R32(c->fs_base), k = 0; fr != 0xFFFFFFFFu && fr && k < 1000; k++) {
        uint32_t next = R32(fr), disp = base;
        W32(disp, 0);
        uint32_t r = guest_call(c, R32(fr + 4), CONV_CDECL, 4, rec, fr, ctx, disp);
        if (r == 0) {
            if (flags & 1u) { fprintf(stderr, "usf: a handler continued a non-continuable exception %08x\n", code); break; }
            depth--;
            return ctx_load(c, ctx);
        }
        fr = next;
    }
    if (g_filter) {
        uint32_t r = guest_call(c, g_filter, CONV_STDCALL, 1, ptrs);
        if (r == 0xFFFFFFFFu) { depth--; return ctx_load(c, ctx); }
    }
dead:
    c->esp = esp0;
    fprintf(stderr, "\nusf: UNHANDLED EXCEPTION %08x", code);
    if (code == 0xC0000005u && n > 1) fprintf(stderr, " (%s %08x)", info[0] ? "writing" : "reading", info[1]);
    fprintf(stderr, "\n");
    usf_dump_state(c, eip);
    fflush(stderr);
    _exit(72);
}

uint32_t k32_RaiseException(CPU *c, uint32_t a) {
    uint32_t code = ARG(0), n = ARG(2), info[15], ret = R32(a - 4u);
    if (code == 0x406D1388u) return 0;                        /* "name this thread", for debuggers */
    if (n > 15) n = 15;
    for (uint32_t i = 0; i < n; i++) info[i] = ARG(3) ? R32(ARG(3) + 4 * i) : 0;
    CPU keep = *c;
    c->esp = a + 16u;                                         /* the state after RaiseException returns */
    uint32_t to = usf_exception(c, code, ret, ARG(1) & 1u, n, info);
    if (to == ret && c->esp == keep.esp + 20u) { c->esp = keep.esp; return c->eax; }
    usf_goto_guest(c, to);
}

/* RtlUnwind(frame, ip, record, value): runs the handlers up to `frame` with the "unwinding" flag and removes them */
uint32_t k32_RtlUnwind(CPU *c, uint32_t a) {
    uint32_t target = ARG(0), rec = ARG(2), val = ARG(3), esp0 = c->esp;
    uint32_t base = (c->esp - 64u - CTX_SIZE - REC_SIZE - 32u) & ~15u, ctx = base + 32u, own = ctx + CTX_SIZE;
    ctx_store(c, ctx, R32(a - 4u));
    if (!rec) { rec = own; memset(HOST(rec), 0, REC_SIZE); W32(rec, 0xC0000027u); W32(rec + 12, R32(a - 4u)); }   /* STATUS_UNWIND */
    W32(rec + 4, R32(rec + 4) | 2u | (target ? 0u : 4u));     /* EXCEPTION_UNWINDING, EXIT_UNWIND */
    c->esp = base;
    for (uint32_t k = 0; k < 1000; k++) {
        uint32_t fr = R32(c->fs_base);
        if (fr == 0xFFFFFFFFu || !fr || fr == target) break;
        W32(base, 0);
        guest_call(c, R32(fr + 4), CONV_CDECL, 4, rec, fr, ctx, base);
        W32(c->fs_base, R32(fr));
    }
    c->esp = esp0;
    return val;
}

uint32_t k32_AddVectoredExceptionHandler(CPU *c, uint32_t a) {
    (void)c;
    if (nvectored >= 16) return 0;
    if (ARG(0)) { memmove(vectored + 1, vectored, sizeof vectored - 4); vectored[0] = ARG(1); }
    else vectored[nvectored] = ARG(1);
    nvectored++;
    return ARG(1);
}
uint32_t k32_RemoveVectoredExceptionHandler(CPU *c, uint32_t a) {
    (void)c;
    for (int i = 0; i < nvectored; i++) if (vectored[i] == ARG(0)) {
        for (nvectored--; i < nvectored; i++) vectored[i] = vectored[i + 1];
        return 1;
    }
    return 0;
}
uint32_t k32_SetUnhandledExceptionFilter(CPU *c, uint32_t a) { (void)c; uint32_t o = g_filter; g_filter = ARG(0); return o; }
uint32_t k32_UnhandledExceptionFilter(CPU *c, uint32_t a) {
    uint32_t p = ARG(0), rec = R32(p);
    fprintf(stderr, "usf: UnhandledExceptionFilter: exception %08x at %08x\n", R32(rec), R32(rec + 12));
    if (g_filter) return guest_call(c, g_filter, CONV_STDCALL, 1, p);
    return 1;                                                 /* EXCEPTION_EXECUTE_HANDLER */
}
