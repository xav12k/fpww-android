/* Functions of the game's own C library (statically linked MSVC CRT) done natively; tools/lift/lift.py (NATIVE) makes
 * the lifted f_<addr> call these instead of its translation.
 *
 * Why: the lifted memcpy/memmove (0x8C5290) copies through the guest-address macros 4 bytes per loop turn (rep movsd
 * as a C loop, with the direction flag read at each step); it was 7.5% of the game's main thread in a fight on a
 * Galaxy A32 (Helio G80). The guest memory is one flat block (HOST), so one host memmove does the same.
 * What it does: memmove(dst, src, n) with cdecl arguments on the guest stack, eax = dst, the return address popped
 * (the caller pushed it). Registers the CRT version saves (ebx, esi, edi, ebp) are left as they were.
 * What it does not do: the CRT's other functions (memset, strlen: not hot in the profiles).
 */
#include <string.h>

#include "usf/cpu.h"

void usf_crt_memmove(CPU *c) {
    uint32_t sp = c->esp, d = R32(sp + 4), s = R32(sp + 8), n = R32(sp + 12);
    if (n) memmove(HOST(d), HOST(s), n);
    c->eax = d;
    c->esp = sp + 4;
}
