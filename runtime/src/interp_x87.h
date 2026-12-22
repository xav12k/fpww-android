/* x87 instructions for the interpreter (included by x86interp.c). Values are doubles, like in the lifted code. */

INL void fpush(CPU *c, double v) { c->top = (c->top - 1u) & 7u; ST(0) = v; }

INL double x87_arith(CPU *c, uint32_t op, double a, double b) {              /* a op b by the reg field, a = st0 */
    switch (op & 7) {
    case 0: return X87R(a + b);
    case 1: return X87R(a * b);
    case 4: return X87R(a - b);
    case 5: return X87R(b - a);
    case 6: return X87R(a / b);
    default: return X87R(b / a);
    }
}

static void x87_prem(CPU *c, int nearest) {
    double a = ST(0), b = ST(1);
    uint32_t q = 0;
    double v;
    if (nearest) { int qi = 0; v = remquo(a, b, &qi); q = (uint32_t)(qi < 0 ? -qi : qi) & 7u; }
    else {
        v = fmod(a, b);
        double d = fmod(trunc((fabs(a) - fabs(v)) / fabs(b) + 0.5), 8.0);
        q = d == d ? (uint32_t)d & 7u : 0;
    }
    ST(0) = v;
    c->fpu_sw = (uint16_t)((c->fpu_sw & ~0x4700u) | ((q & 4) ? 0x0100u : 0) | ((q & 2) ? 0x4000u : 0) | ((q & 1) ? 0x0200u : 0));
}

static void x87_env_store(CPU *c, uint32_t at) {
    W32(at, 0xFFFF0000u | c->fpu_cw);
    W32(at + 4, 0xFFFF0000u | x87_status(c));
    W32(at + 8, 0xFFFF0000u);                                               /* tags: all valid */
    W32(at + 12, 0); W32(at + 16, 0); W32(at + 20, 0); W32(at + 24, 0xFFFF0000u);
}
static void x87_env_load(CPU *c, uint32_t at) {
    c->fpu_cw = (uint16_t)R16(at);
    uint32_t sw = R16(at + 4);
    c->top = (sw >> 11) & 7u;
    c->fpu_sw = (uint16_t)(sw & ~0x3800u);
}
static void fxsave(CPU *c, uint32_t at) {
    memset(HOST(at), 0, 288);
    W16(at, c->fpu_cw);
    W16(at + 2, x87_status(c));
    W8(at + 4, 0xFF);
    W32(at + 24, c->mxcsr);
    W32(at + 28, 0xFFFFu);
    for (uint32_t i = 0; i < 8; i++) { usf_f80_store(at + 32 + 16 * i, ST(i)); xmm_store(at + 160 + 16 * i, c->xmm[i]); }
}
static void fxrstor(CPU *c, uint32_t at) {
    c->fpu_cw = (uint16_t)R16(at);
    uint32_t sw = R16(at + 2);
    c->top = (sw >> 11) & 7u;
    c->fpu_sw = (uint16_t)(sw & ~0x3800u);
    c->mxcsr = R32(at + 24);
    for (uint32_t i = 0; i < 8; i++) { ST(i) = usf_f80_load(at + 32 + 16 * i); c->xmm[i] = xmm_load(at + 160 + 16 * i); }
}

INL void fild64(CPU *c, uint32_t ea) {
    int64_t v = (int64_t)R64(ea);
    fpush(c, (double)v);
    c->st_int[c->top & 7u] = v;
}
INL void fistp64(CPU *c, uint32_t ea) {
    int64_t v = c->st_int[c->top & 7u];
    if ((double)v != ST(0)) v = x87_to_int(c, ST(0), 64);                   /* not the integer that was loaded */
    W64(ea, (uint64_t)v);
}

static int x87_op(CPU *c, uint32_t op, uint32_t m, uint32_t ea) {
    uint32_t reg = (m >> 3) & 7, i = m & 7;
    double v;
    if (m < 0xC0) {
        switch (op) {
        case 0xD8: case 0xDC: case 0xDA: case 0xDE:
            v = op == 0xD8 ? (double)RF32(ea) : op == 0xDC ? RF64(ea) : op == 0xDA ? (double)(int32_t)R32(ea) : (double)(int16_t)R16(ea);
            if (reg == 2) x87_compare(c, ST(0), v);
            else if (reg == 3) { x87_compare(c, ST(0), v); FPOP(); }
            else ST(0) = x87_arith(c, reg, ST(0), v);
            return 1;
        case 0xD9:
            switch (reg) {
            case 0: v = (double)RF32(ea); fpush(c, v); return 1;
            case 2: WF32(ea, ST(0)); return 1;
            case 3: WF32(ea, ST(0)); FPOP(); return 1;
            case 4: x87_env_load(c, ea); return 1;
            case 5: c->fpu_cw = (uint16_t)R16(ea); return 1;
            case 6: x87_env_store(c, ea); return 1;
            case 7: W16(ea, c->fpu_cw); return 1;
            }
            return 0;
        case 0xDB:
            switch (reg) {
            case 0: v = (double)(int32_t)R32(ea); fpush(c, v); return 1;
            case 1: W32(ea, sse_cvtt(ST(0))); FPOP(); return 1;
            case 2: W32(ea, x87_to_int(c, ST(0), 32)); return 1;
            case 3: W32(ea, x87_to_int(c, ST(0), 32)); FPOP(); return 1;
            case 5: v = usf_f80_load(ea); fpush(c, v); return 1;
            case 7: usf_f80_store(ea, ST(0)); FPOP(); return 1;
            }
            return 0;
        case 0xDD:
            switch (reg) {
            case 0: v = RF64(ea); fpush(c, v); return 1;
            case 1: v = trunc(ST(0)); W64(ea, (uint64_t)(v >= -9223372036854775808.0 && v < 9223372036854775808.0 ? (int64_t)v : INT64_MIN)); FPOP(); return 1;
            case 2: WF64(ea, ST(0)); return 1;
            case 3: WF64(ea, ST(0)); FPOP(); return 1;
            case 4: x87_env_load(c, ea); for (uint32_t k = 0; k < 8; k++) ST(k) = usf_f80_load(ea + 28 + 10 * k); return 1;
            case 6:
                x87_env_store(c, ea);
                for (uint32_t k = 0; k < 8; k++) usf_f80_store(ea + 28 + 10 * k, ST(k));
                c->fpu_cw = 0x037F; c->fpu_sw = 0; c->top = 0;
                return 1;
            case 7: W16(ea, x87_status(c)); return 1;
            }
            return 0;
        case 0xDF:
            switch (reg) {
            case 0: v = (double)(int16_t)R16(ea); fpush(c, v); return 1;
            case 1: v = trunc(ST(0)); W16(ea, v >= -32768.0 && v < 32768.0 ? (int16_t)v : INT16_MIN); FPOP(); return 1;
            case 2: W16(ea, x87_to_int(c, ST(0), 16)); return 1;
            case 3: W16(ea, x87_to_int(c, ST(0), 16)); FPOP(); return 1;
            case 5: fild64(c, ea); return 1;
            case 7: fistp64(c, ea); FPOP(); return 1;
            }
            return 0;
        }
        return 0;
    }
    switch (op) {
    case 0xD8:
        if (reg == 2) x87_compare(c, ST(0), ST(i));
        else if (reg == 3) { x87_compare(c, ST(0), ST(i)); FPOP(); }
        else ST(0) = x87_arith(c, reg, ST(0), ST(i));
        return 1;
    case 0xDC: case 0xDE:
        if (reg == 2 || reg == 3) {                                         /* aliases; DE D9 = fcompp */
            x87_compare(c, ST(0), ST(i));
            if (reg == 3 || op == 0xDE) FPOP();
            if (op == 0xDE && reg == 3) FPOP();
            return 1;
        } else {
            double s = ST(i), t0 = ST(0);
            switch (reg) {
            case 0: v = s + t0; break;
            case 1: v = s * t0; break;
            case 4: v = t0 - s; break;
            case 5: v = s - t0; break;
            case 6: v = t0 / s; break;
            default: v = s / t0; break;
            }
            ST(i) = X87R(v);
            if (op == 0xDE) FPOP();
            return 1;
        }
    case 0xD9:
        if (m < 0xC8) { int64_t k = c->st_int[(c->top + i) & 7u]; v = ST(i); fpush(c, v); c->st_int[c->top & 7u] = k; return 1; }
        if (m < 0xD0) {
            uint32_t x = c->top & 7u, y = (c->top + i) & 7u;
            double d = c->st[x]; c->st[x] = c->st[y]; c->st[y] = d;
            int64_t k = c->st_int[x]; c->st_int[x] = c->st_int[y]; c->st_int[y] = k;
            return 1;
        }
        switch (m) {
        case 0xD0: return 1;
        case 0xE0: ST(0) = -ST(0); return 1;
        case 0xE1: ST(0) = fabs(ST(0)); return 1;
        case 0xE4: x87_compare(c, ST(0), 0.0); return 1;
        case 0xE5: c->fpu_sw = (uint16_t)((c->fpu_sw & ~0x4700u) | x87_examine(ST(0))); return 1;
        case 0xE8: fpush(c, 1.0); return 1;
        case 0xE9: fpush(c, 3.32192809488736234787); return 1;
        case 0xEA: fpush(c, 1.44269504088896340736); return 1;
        case 0xEB: fpush(c, 3.14159265358979323846); return 1;
        case 0xEC: fpush(c, 0.301029995663981195214); return 1;
        case 0xED: fpush(c, 0.693147180559945309417); return 1;
        case 0xEE: fpush(c, 0.0); return 1;
        case 0xF0: ST(0) = X87R(expm1(ST(0) * 0.693147180559945309417)); return 1;
        case 0xF1: v = X87R(ST(1) * log2(ST(0))); FPOP(); ST(0) = v; return 1;
        case 0xF2: ST(0) = X87R(tan(ST(0))); fpush(c, 1.0); c->fpu_sw &= (uint16_t)~0x0400u; return 1;
        case 0xF3: v = X87R(atan2(ST(1), ST(0))); FPOP(); ST(0) = v; return 1;
        case 0xF4: {
            double a = ST(0), e;
            if (a == 0) { ST(0) = -INFINITY; fpush(c, a); return 1; }
            e = logb(a);
            ST(0) = e;
            fpush(c, scalbn(a, -(int)e));
            return 1;
        }
        case 0xF5: x87_prem(c, 1); return 1;
        case 0xF6: c->top = (c->top - 1u) & 7u; return 1;
        case 0xF7: FPOP(); return 1;
        case 0xF8: x87_prem(c, 0); return 1;
        case 0xF9: v = X87R(ST(1) * (log1p(ST(0)) * 1.44269504088896340736)); FPOP(); ST(0) = v; return 1;
        case 0xFA: ST(0) = X87R(sqrt(ST(0))); return 1;
        case 0xFB: { double a = ST(0); ST(0) = X87R(sin(a)); fpush(c, X87R(cos(a))); c->fpu_sw &= (uint16_t)~0x0400u; return 1; }
        case 0xFC: ST(0) = x87_frndint(c, ST(0)); return 1;
        case 0xFD: {
            double k = trunc(ST(1));
            ST(0) = X87R(k != k ? k : k > 100000.0 ? ldexp(ST(0), 100000) : k < -100000.0 ? ldexp(ST(0), -100000) : ldexp(ST(0), (int)k));
            return 1;
        }
        case 0xFE: ST(0) = X87R(sin(ST(0))); c->fpu_sw &= (uint16_t)~0x0400u; return 1;
        case 0xFF: ST(0) = X87R(cos(ST(0))); c->fpu_sw &= (uint16_t)~0x0400u; return 1;
        }
        return 0;
    case 0xDA: case 0xDB: {
        if (op == 0xDA && m == 0xE9) { x87_compare(c, ST(0), ST(1)); FPOP(); FPOP(); return 1; }
        if (op == 0xDB) {
            if (m == 0xE2) return 1;                                         /* fnclex */
            if (m == 0xE3) { c->fpu_cw = 0x037F; c->fpu_sw = 0; c->top = 0; return 1; }
            if (m == 0xE0 || m == 0xE1 || m == 0xE4) return 1;               /* 8087 leftovers */
            if (reg == 5 || reg == 6) { RAWF(fp_compare_eflags(ST(0), ST(i))); return 1; }
        }
        if (reg > 3) return 0;
        static const uint8_t cc4[4] = {2, 4, 6, 10};                         /* b e be u */
        uint32_t yes = cond(c, cc4[reg]);
        if (yes ^ (op == 0xDB)) ST(0) = ST(i);
        return 1;
    }
    case 0xDD:
        if (reg == 0) return 1;                                              /* ffree */
        if (reg == 2 || reg == 3) {
            c->st_int[(c->top + i) & 7u] = c->st_int[c->top & 7u];
            ST(i) = ST(0);
            if (reg == 3) FPOP();
            return 1;
        }
        if (reg == 4) { x87_compare(c, ST(0), ST(i)); return 1; }
        if (reg == 5) { x87_compare(c, ST(0), ST(i)); FPOP(); return 1; }
        return 0;
    case 0xDF:
        if (m == 0xE0) { *(uint16_t *)&c->eax = (uint16_t)x87_status(c); return 1; }
        if (reg == 5 || reg == 6) { RAWF(fp_compare_eflags(ST(0), ST(i))); FPOP(); return 1; }
        if (reg == 0) { FPOP(); return 1; }                                  /* ffreep */
        return 0;
    }
    return 0;
}
