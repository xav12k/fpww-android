/* Shared by the two sides of the differential test (oracle32: the original x86 code run natively in a 32-bit
 * process; lifted64: the lifted C). Both build the same guest memory from the same seed, run one function, and
 * print one line with the registers, the x87 return value and hashes of the memory it could write.
 *
 * Guest memory layout (identical on both sides; in the 32-bit oracle guest address == host address):
 *   0x00400000  SSFIV.exe image (read from the Steam folder), IAT slots pointing at the trap page
 *   0x20000000  scratch, 1 MiB of seeded random data (dwords are often pointers back into scratch)
 *   0x30000000  stack, 1 MiB, esp starts at 0x30080000 with seeded random arguments above it
 *   0x7FFD0000  fake TEB (fs:0 = 0xFFFFFFFF end of the SEH chain, fs:18 = self, fs:2C TLS -> scratch)
 *   0x7FFE0000  trap page (int3): calling an import ends the sample as "crash" on both sides
 * What it does not do: compare anything (difftest.py compares the two outputs).
 */
#ifndef DIFFTEST_COMMON_H
#define DIFFTEST_COMMON_H

#include <stdint.h>

#define G_IMAGE 0x00400000u
#define G_SCRATCH 0x20000000u
#define G_STACK 0x30000000u
#define G_ESP 0x30080000u
#define G_TEB 0x7FFD0000u
#define G_TRAP 0x7FFE0000u
#define REGION 0x00100000u
#define RET_SLOT (G_ESP - 4u)          /* where the return address goes: zeroed on both sides before hashing */
#define SENTINEL 0x7FFE0F00u           /* inside the trap page; the lifted side pushes it as the return address */

typedef struct {
    uint32_t r[8];                     /* eax ecx edx ebx esp ebp esi edi */
    uint32_t xmm[8][4];
} GuestIn;

typedef struct {
    uint32_t r[8];
    uint32_t xmm[8][4];
    uint32_t top;                      /* x87 TOP after the return (0: nothing left on the stack) */
    uint64_t st0;                      /* st(0) as double bits when top != 0 */
} GuestOut;

/* Guest address -> host pointer (base is 0 in the 32-bit oracle, the reservation in lifted64). */
extern uint8_t *g_base;
static inline uint8_t *G(uint32_t a) { return (uint8_t *)((uintptr_t)g_base + a); }

/* Platform side: make [addr, addr+size) readable/writable (and executable in the oracle). 0 on success. */
int platform_map(uint32_t addr, uint32_t size);
/* Platform side: run function `target` with `in`, fill `out`. Called in a forked child. */
void platform_run(uint32_t target, const GuestIn *in, GuestOut *out);
/* Platform side: one-time setup after the image is loaded (fs/TEB in the oracle, tables in lifted64). */
void platform_init(void);

/* Common: load the image once (before forking), then per sample build scratch/stack/TEB from the seed. */
int load_image(const char *exe_path);
void build_sample(uint64_t seed, GuestIn *in);
void print_result(uint32_t target, uint64_t seed, const char *status, const GuestOut *out);
int difftest_main(int argc, char **argv);

#endif
