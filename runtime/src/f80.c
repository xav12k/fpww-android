/* 80-bit x87 values in guest memory (fld / fstp tbyte): the runtime keeps doubles, memory holds the hardware format. */
#include <string.h>

#include "usf/cpu.h"

double usf_f80_load(uint32_t addr);
void usf_f80_store(uint32_t addr, double v);

double usf_f80_load(uint32_t addr) {
    const uint8_t *p = HOST(addr);
    uint64_t m;
    memcpy(&m, p, 8);
    uint16_t se = (uint16_t)(p[8] | p[9] << 8);
    int e = se & 0x7FFF;
    double sign = (se & 0x8000) ? -1.0 : 1.0;
    if (e == 0 && m == 0) return sign * 0.0;
    if (e == 0x7FFF) return (m << 1) ? __builtin_nan("") : sign * __builtin_inf();
    return sign * __builtin_ldexp((double)m, e - 16383 - 63);
}

void usf_f80_store(uint32_t addr, double v) {
    uint8_t *p = HOST(addr);
    uint64_t m = 0;
    uint16_t se = 0;
    if (v != v) { se = 0x7FFF; m = 0xC000000000000000ull; }
    else {
        if (__builtin_signbit(v)) { se = 0x8000; v = -v; }
        if (v == __builtin_inf()) { se |= 0x7FFF; m = 0x8000000000000000ull; }
        else if (v != 0.0) {
            int e;
            double f = __builtin_frexp(v, &e);              /* v = f * 2^e, 0.5 <= f < 1 */
            m = (uint64_t)__builtin_ldexp(f, 64);
            se |= (uint16_t)(e - 1 + 16383);
        }
    }
    memcpy(p, &m, 8);
    p[8] = (uint8_t)se;
    p[9] = (uint8_t)(se >> 8);
}
