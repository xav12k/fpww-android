/* Differential test, original side: runs one function of SSFIV.exe natively in a 32-bit Linux process.
 *
 * What it does: maps the guest regions at their own addresses (guest == host in a 32-bit process), points fs at the
 * fake TEB through an LDT entry (glibc uses gs, fs is free), sets the Windows x87 control word (0x27F: 53-bit
 * precision), loads the guest registers and xmm0-7, jumps to the function with a return address into this file, and
 * saves the registers, xmm and x87 state after it returns.
 * What it does not do: call imports (their slots point at int3: the sample ends as a crash) or run threads.
 *
 * build: clang -m32 -O1 -no-pie -fno-pic -o private/difftest/oracle32 tools/difftest/oracle32.c tools/difftest/common.c
 */
#include "common.h"

#include <asm/ldt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

int platform_map(uint32_t addr, uint32_t size) {
    void *p = mmap((void *)addr, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    return p == (void *)addr ? 0 : -1;
}

static uint16_t fs_sel;

void platform_init(void) {
    struct user_desc d;
    memset(&d, 0, sizeof d);
    d.entry_number = 0;
    d.base_addr = G_TEB;
    d.limit = 0xFFF;
    d.seg_32bit = 1;
    d.useable = 1;
    if (syscall(SYS_modify_ldt, 1, &d, sizeof d) != 0) { perror("modify_ldt"); _exit(1); }
    fs_sel = (0 << 3) | 4 | 3;                         /* LDT entry 0, RPL 3 */
    /* The return address is the same SENTINEL on both sides (code that copies its return address must see the same
     * value): at SENTINEL, a relative `jmp guest_back` (no stack write) brings the original code back here. */
    extern char guest_back[];
    uint8_t *p = G(SENTINEL);
    uint32_t rel = (uint32_t)(uintptr_t)guest_back - (SENTINEL + 5u);
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
}

/* Globals the trampoline reads and writes with absolute addresses (non-PIE build). */
uint32_t t_in[8], t_out[8], t_target, t_host_esp, t_sw, t_xin[32], t_xout[32];
uint64_t t_st0;
double t_st0_in;                 /* DIFFTEST_ST0: a value pushed on the x87 stack before the call (st(0) argument) */
uint32_t t_has_st0_in;
uint16_t t_cw = 0x027F, t_fs;

void guest_call(void);
__asm__(
    ".text\n.globl guest_call\n.globl guest_back\nguest_call:\n"
    "  pushal\n"
    "  movl %esp, t_host_esp\n"
    "  movw t_fs, %ax\n  movw %ax, %fs\n"
    "  fninit\n  fldcw t_cw\n"
    "  cmpl $0, t_has_st0_in\n  je 2f\n  fldl t_st0_in\n2:\n"
    "  movups t_xin+0, %xmm0\n  movups t_xin+16, %xmm1\n  movups t_xin+32, %xmm2\n  movups t_xin+48, %xmm3\n"
    "  movups t_xin+64, %xmm4\n  movups t_xin+80, %xmm5\n  movups t_xin+96, %xmm6\n  movups t_xin+112, %xmm7\n"
    "  movl t_in+16, %esp\n"
    "  pushl $0x7FFE0F00\n"
    "  movl t_in+0, %eax\n  movl t_in+4, %ecx\n  movl t_in+8, %edx\n  movl t_in+12, %ebx\n"
    "  movl t_in+20, %ebp\n  movl t_in+24, %esi\n  movl t_in+28, %edi\n"
    "  cld\n"
    "  jmp *t_target\n"
    "guest_back:\n"
    "  movl %eax, t_out+0\n  movl %ecx, t_out+4\n  movl %edx, t_out+8\n  movl %ebx, t_out+12\n"
    "  movl %esp, t_out+16\n  movl %ebp, t_out+20\n  movl %esi, t_out+24\n  movl %edi, t_out+28\n"
    "  movups %xmm0, t_xout+0\n  movups %xmm1, t_xout+16\n  movups %xmm2, t_xout+32\n  movups %xmm3, t_xout+48\n"
    "  movups %xmm4, t_xout+64\n  movups %xmm5, t_xout+80\n  movups %xmm6, t_xout+96\n  movups %xmm7, t_xout+112\n"
    "  fnstsw %ax\n  movzwl %ax, %eax\n  movl %eax, t_sw\n"
    "  shrl $11, %eax\n  andl $7, %eax\n  jz 1f\n  fstpl t_st0\n1:\n"
    "  fninit\n"
    "  xorl %eax, %eax\n  movw %ax, %fs\n"
    "  movl t_host_esp, %esp\n"
    "  popal\n  ret\n");

void platform_run(uint32_t target, const GuestIn *in, GuestOut *out) {
    memcpy(t_in, in->r, sizeof t_in);
    memcpy(t_xin, in->xmm, sizeof t_xin);
    t_target = target;
    t_fs = fs_sel;
    const char *st = getenv("DIFFTEST_ST0");
    if (st) { t_has_st0_in = 1; t_st0_in = atof(st); }
    guest_call();
    memcpy(out->r, t_out, sizeof t_out);
    memcpy(out->xmm, t_xout, sizeof t_xout);
    out->top = (t_sw >> 11) & 7u;
    out->st0 = t_st0;
}

int main(int argc, char **argv) { return difftest_main(argc, argv); }
