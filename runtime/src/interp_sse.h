/* MMX, SSE, SSE2 and SSE3 for the interpreter (included by x86interp.c). */

INL int sat(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The packed-integer operations MMX and SSE2 share: x = x op y over nb bytes (8 or 16). 0: not one of them. */
static int pint_op(uint32_t op, XMM *px, const XMM *py, uint32_t nb) {
    XMM x = *px, y = *py, t = {0};
    uint32_t nw = nb / 2, nd = nb / 4, nq = nb / 8, i;
    int16_t *xs = (int16_t *)x.w, *ys = (int16_t *)y.w;
    int8_t *xc = (int8_t *)x.b, *yc = (int8_t *)y.b;
#define EACH(n, e) for (i = 0; i < (n); i++) { e; } break
    switch (op) {
    case 0x60: EACH(nb / 2, t.b[2 * i] = x.b[i]; t.b[2 * i + 1] = y.b[i]);
    case 0x61: EACH(nw / 2, t.w[2 * i] = x.w[i]; t.w[2 * i + 1] = y.w[i]);
    case 0x62: EACH(nd / 2, t.u[2 * i] = x.u[i]; t.u[2 * i + 1] = y.u[i]);
    case 0x68: EACH(nb / 2, t.b[2 * i] = x.b[nb / 2 + i]; t.b[2 * i + 1] = y.b[nb / 2 + i]);
    case 0x69: EACH(nw / 2, t.w[2 * i] = x.w[nw / 2 + i]; t.w[2 * i + 1] = y.w[nw / 2 + i]);
    case 0x6A: EACH(nd / 2, t.u[2 * i] = x.u[nd / 2 + i]; t.u[2 * i + 1] = y.u[nd / 2 + i]);
    case 0x6C: if (nb != 16) return 0; t.q[0] = x.q[0]; t.q[1] = y.q[0]; break;
    case 0x6D: if (nb != 16) return 0; t.q[0] = x.q[1]; t.q[1] = y.q[1]; break;
    case 0x63: EACH(nw, t.b[i] = (uint8_t)sat(xs[i], -128, 127); t.b[nw + i] = (uint8_t)sat(ys[i], -128, 127));
    case 0x67: EACH(nw, t.b[i] = (uint8_t)sat(xs[i], 0, 255); t.b[nw + i] = (uint8_t)sat(ys[i], 0, 255));
    case 0x6B: EACH(nd, t.w[i] = (uint16_t)sat(x.i[i], -32768, 32767); t.w[nd + i] = (uint16_t)sat(y.i[i], -32768, 32767));
    case 0x64: EACH(nb, t.b[i] = xc[i] > yc[i] ? 0xFF : 0);
    case 0x65: EACH(nw, t.w[i] = xs[i] > ys[i] ? 0xFFFF : 0);
    case 0x66: EACH(nd, t.u[i] = x.i[i] > y.i[i] ? 0xFFFFFFFFu : 0);
    case 0x74: EACH(nb, t.b[i] = x.b[i] == y.b[i] ? 0xFF : 0);
    case 0x75: EACH(nw, t.w[i] = x.w[i] == y.w[i] ? 0xFFFF : 0);
    case 0x76: EACH(nd, t.u[i] = x.u[i] == y.u[i] ? 0xFFFFFFFFu : 0);
    case 0xD1: EACH(nw, t.w[i] = y.q[0] > 15 ? 0 : (uint16_t)(x.w[i] >> y.q[0]));
    case 0xD2: EACH(nd, t.u[i] = y.q[0] > 31 ? 0 : x.u[i] >> y.q[0]);
    case 0xD3: EACH(nq, t.q[i] = y.q[0] > 63 ? 0 : x.q[i] >> y.q[0]);
    case 0xE1: EACH(nw, t.w[i] = (uint16_t)(xs[i] >> (y.q[0] > 15 ? 15 : y.q[0])));
    case 0xE2: EACH(nd, t.i[i] = x.i[i] >> (y.q[0] > 31 ? 31 : y.q[0]));
    case 0xF1: EACH(nw, t.w[i] = y.q[0] > 15 ? 0 : (uint16_t)(x.w[i] << y.q[0]));
    case 0xF2: EACH(nd, t.u[i] = y.q[0] > 31 ? 0 : x.u[i] << y.q[0]);
    case 0xF3: EACH(nq, t.q[i] = y.q[0] > 63 ? 0 : x.q[i] << y.q[0]);
    case 0xD4: EACH(nq, t.q[i] = x.q[i] + y.q[i]);
    case 0xFB: EACH(nq, t.q[i] = x.q[i] - y.q[i]);
    case 0xFC: EACH(nb, t.b[i] = (uint8_t)(x.b[i] + y.b[i]));
    case 0xFD: EACH(nw, t.w[i] = (uint16_t)(x.w[i] + y.w[i]));
    case 0xFE: EACH(nd, t.u[i] = x.u[i] + y.u[i]);
    case 0xF8: EACH(nb, t.b[i] = (uint8_t)(x.b[i] - y.b[i]));
    case 0xF9: EACH(nw, t.w[i] = (uint16_t)(x.w[i] - y.w[i]));
    case 0xFA: EACH(nd, t.u[i] = x.u[i] - y.u[i]);
    case 0xD5: EACH(nw, t.w[i] = (uint16_t)((uint32_t)x.w[i] * y.w[i]));
    case 0xE4: EACH(nw, t.w[i] = (uint16_t)(((uint32_t)x.w[i] * y.w[i]) >> 16));
    case 0xE5: EACH(nw, t.w[i] = (uint16_t)(((int32_t)xs[i] * ys[i]) >> 16));
    case 0xF4: EACH(nq, t.q[i] = (uint64_t)x.u[2 * i] * y.u[2 * i]);
    case 0xF5: EACH(nd, t.u[i] = (uint32_t)((int32_t)xs[2 * i] * ys[2 * i]) + (uint32_t)((int32_t)xs[2 * i + 1] * ys[2 * i + 1]));
    case 0xD8: EACH(nb, t.b[i] = (uint8_t)sat(x.b[i] - y.b[i], 0, 255));
    case 0xD9: EACH(nw, t.w[i] = (uint16_t)sat(x.w[i] - y.w[i], 0, 65535));
    case 0xDC: EACH(nb, t.b[i] = (uint8_t)sat(x.b[i] + y.b[i], 0, 255));
    case 0xDD: EACH(nw, t.w[i] = (uint16_t)sat(x.w[i] + y.w[i], 0, 65535));
    case 0xE8: EACH(nb, t.b[i] = (uint8_t)sat(xc[i] - yc[i], -128, 127));
    case 0xE9: EACH(nw, t.w[i] = (uint16_t)sat(xs[i] - ys[i], -32768, 32767));
    case 0xEC: EACH(nb, t.b[i] = (uint8_t)sat(xc[i] + yc[i], -128, 127));
    case 0xED: EACH(nw, t.w[i] = (uint16_t)sat(xs[i] + ys[i], -32768, 32767));
    case 0xDA: EACH(nb, t.b[i] = x.b[i] < y.b[i] ? x.b[i] : y.b[i]);
    case 0xDE: EACH(nb, t.b[i] = x.b[i] > y.b[i] ? x.b[i] : y.b[i]);
    case 0xEA: EACH(nw, t.w[i] = xs[i] < ys[i] ? x.w[i] : y.w[i]);
    case 0xEE: EACH(nw, t.w[i] = xs[i] > ys[i] ? x.w[i] : y.w[i]);
    case 0xDB: EACH(nq, t.q[i] = x.q[i] & y.q[i]);
    case 0xDF: EACH(nq, t.q[i] = ~x.q[i] & y.q[i]);
    case 0xEB: EACH(nq, t.q[i] = x.q[i] | y.q[i]);
    case 0xEF: EACH(nq, t.q[i] = x.q[i] ^ y.q[i]);
    case 0xE0: EACH(nb, t.b[i] = (uint8_t)((x.b[i] + y.b[i] + 1) >> 1));
    case 0xE3: EACH(nw, t.w[i] = (uint16_t)((x.w[i] + y.w[i] + 1) >> 1));
    case 0xF6:
        for (uint32_t g = 0; g < nq; g++) {
            uint32_t s = 0;
            for (i = 0; i < 8; i++) { int d = x.b[8 * g + i] - y.b[8 * g + i]; s += (uint32_t)(d < 0 ? -d : d); }
            t.q[g] = s;
        }
        break;
    default: return 0;
    }
#undef EACH
    *px = t;
    return 1;
}

INL uint32_t fcmp_ok(uint32_t pred, double a, double b) {
    switch (pred & 7) {
    case 0: return a == b;
    case 1: return a < b;
    case 2: return a <= b;
    case 3: return a != a || b != b;
    case 4: return !(a == b);
    case 5: return !(a < b);
    case 6: return !(a <= b);
    default: return a == a && b == b;
    }
}

INL double farith(uint32_t op, double a, double b) {
    switch (op) {
    case 0x58: return a + b;
    case 0x59: return a * b;
    case 0x5C: return a - b;
    case 0x5D: return a < b ? a : b;
    case 0x5E: return a / b;
    default: return a > b ? a : b;                                           /* 5F max */
    }
}
INL float farithf(uint32_t op, float a, float b) {
    switch (op) {
    case 0x58: return a + b;
    case 0x59: return a * b;
    case 0x5C: return a - b;
    case 0x5D: return a < b ? a : b;
    case 0x5E: return a / b;
    default: return a > b ? a : b;
    }
}

/* Executes 0F `op`; p is after the opcode. Returns the next instruction, or NULL when it is not handled. */
static const uint8_t *sse_op(CPU *c, uint32_t *r, const uint8_t *p, uint32_t op, uint32_t p66, uint32_t rep, uint32_t seg) {
    uint32_t m, reg, rm, ea = 0, i;
    XMM y, t;
    m = *p++;
    reg = (m >> 3) & 7;
    rm = m & 7;
    if (m < 0xC0) { p = ea32(r, p, m, &ea); ea += seg; }
#define X c->xmm[reg]
#define Y128() (m >= 0xC0 ? c->xmm[rm] : xmm_load(ea))
#define YF32() (m >= 0xC0 ? c->xmm[rm].f[0] : RF32(ea))
#define YF64() (m >= 0xC0 ? c->xmm[rm].d[0] : RF64(ea))
#define YQ() (m >= 0xC0 ? c->xmm[rm].q[0] : R64(ea))
#define YU() (m >= 0xC0 ? c->xmm[rm].u[0] : R32(ea))
#define MQ() (m >= 0xC0 ? c->mm[rm] : R64(ea))
#define G32() (m >= 0xC0 ? r[rm] : R32(ea))
    switch (op) {
    case 0x10:                                                               /* movups movss movupd movsd */
        if (rep == 0xF3) { if (m >= 0xC0) X.u[0] = c->xmm[rm].u[0]; else { uint32_t v = R32(ea); X = (XMM){0}; X.u[0] = v; } }
        else if (rep == 0xF2) { if (m >= 0xC0) X.q[0] = c->xmm[rm].q[0]; else { uint64_t v = R64(ea); X.q[0] = v; X.q[1] = 0; } }
        else X = Y128();
        return p;
    case 0x11:
        if (rep == 0xF3) { if (m >= 0xC0) c->xmm[rm].u[0] = X.u[0]; else W32(ea, X.u[0]); }
        else if (rep == 0xF2) { if (m >= 0xC0) c->xmm[rm].q[0] = X.q[0]; else W64(ea, X.q[0]); }
        else if (m >= 0xC0) c->xmm[rm] = X; else xmm_store(ea, X);
        return p;
    case 0x12:
        if (rep == 0xF2) { uint64_t v = YQ(); X.q[0] = X.q[1] = v; }         /* movddup */
        else if (rep == 0xF3) { y = Y128(); X.u[0] = X.u[1] = y.u[0]; X.u[2] = X.u[3] = y.u[2]; }
        else if (m >= 0xC0) X.q[0] = c->xmm[rm].q[1];                        /* movhlps */
        else X.q[0] = R64(ea);                                               /* movlps movlpd */
        return p;
    case 0x13: if (m >= 0xC0) return NULL; W64(ea, X.q[0]); return p;
    case 0x14:
        y = Y128(); t = X;
        if (p66) { X.q[1] = y.q[0]; }
        else { X.u[0] = t.u[0]; X.u[1] = y.u[0]; X.u[2] = t.u[1]; X.u[3] = y.u[1]; }
        return p;
    case 0x15:
        y = Y128(); t = X;
        if (p66) { X.q[0] = t.q[1]; X.q[1] = y.q[1]; }
        else { X.u[0] = t.u[2]; X.u[1] = y.u[2]; X.u[2] = t.u[3]; X.u[3] = y.u[3]; }
        return p;
    case 0x16:
        if (rep == 0xF3) { y = Y128(); X.u[0] = X.u[1] = y.u[1]; X.u[2] = X.u[3] = y.u[3]; }
        else X.q[1] = m >= 0xC0 ? c->xmm[rm].q[0] : R64(ea);                 /* movlhps movhps movhpd */
        return p;
    case 0x17: if (m >= 0xC0) return NULL; W64(ea, X.q[1]); return p;
    case 0x28: case 0x6F: case 0x7F: case 0x29:
        if (op == 0x28 || (op == 0x6F && (p66 || rep == 0xF3))) { X = Y128(); return p; }
        if (op == 0x29 || (op == 0x7F && (p66 || rep == 0xF3))) { if (m >= 0xC0) c->xmm[rm] = X; else xmm_store(ea, X); return p; }
        if (op == 0x6F) c->mm[reg] = MQ();
        else if (m >= 0xC0) c->mm[rm] = c->mm[reg]; else W64(ea, c->mm[reg]);
        return p;
    case 0x2A:
        if (rep == 0xF3) X.f[0] = (float)(int32_t)G32();
        else if (rep == 0xF2) X.d[0] = (double)(int32_t)G32();
        else { uint64_t v = MQ(); int32_t a = (int32_t)v, b = (int32_t)(v >> 32);
               if (p66) { X.d[0] = a; X.d[1] = b; } else { X.f[0] = (float)a; X.f[1] = (float)b; } }
        return p;
    case 0x2B: case 0xE7:
        if (m >= 0xC0) return NULL;
        if (op == 0xE7 && !p66) W64(ea, c->mm[reg]); else xmm_store(ea, X);
        return p;
    case 0x2C: case 0x2D:
        if (rep == 0xF3) r[reg] = op == 0x2C ? sse_cvtt(YF32()) : sse_cvt(YF32());
        else if (rep == 0xF2) r[reg] = op == 0x2C ? sse_cvtt(YF64()) : sse_cvt(YF64());
        else {
            double a, b;
            if (p66) { y = Y128(); a = y.d[0]; b = y.d[1]; }
            else { uint64_t v = YQ(); y.q[0] = v; a = y.f[0]; b = y.f[1]; }
            uint32_t lo = op == 0x2C ? sse_cvtt(a) : sse_cvt(a), hi = op == 0x2C ? sse_cvtt(b) : sse_cvt(b);
            c->mm[reg] = lo | (uint64_t)hi << 32;
        }
        return p;
    case 0x2E: case 0x2F: {
        double a = p66 ? X.d[0] : X.f[0], b = p66 ? YF64() : YF32();
        RAWF(fp_compare_eflags(a, b));
        return p;
    }
    case 0x50:
        if (m < 0xC0) return NULL;
        y = c->xmm[rm];
        if (p66) r[reg] = (uint32_t)(y.q[0] >> 63 | (y.q[1] >> 63) << 1);
        else r[reg] = y.u[0] >> 31 | (y.u[1] >> 31) << 1 | (y.u[2] >> 31) << 2 | (y.u[3] >> 31) << 3;
        return p;
    case 0x51:
        if (rep == 0xF3) X.f[0] = sqrtf(YF32());
        else if (rep == 0xF2) X.d[0] = sqrt(YF64());
        else { y = Y128(); if (p66) { X.d[0] = sqrt(y.d[0]); X.d[1] = sqrt(y.d[1]); } else for (i = 0; i < 4; i++) X.f[i] = sqrtf(y.f[i]); }
        return p;
    case 0x52: case 0x53:                                                    /* rsqrt, rcp: exact, not 12 bits */
        if (rep == 0xF3) { float v = YF32(); X.f[0] = op == 0x52 ? 1.0f / sqrtf(v) : 1.0f / v; }
        else { y = Y128(); for (i = 0; i < 4; i++) X.f[i] = op == 0x52 ? 1.0f / sqrtf(y.f[i]) : 1.0f / y.f[i]; }
        return p;
    case 0x54: y = Y128(); X.q[0] &= y.q[0]; X.q[1] &= y.q[1]; return p;
    case 0x55: y = Y128(); X.q[0] = ~X.q[0] & y.q[0]; X.q[1] = ~X.q[1] & y.q[1]; return p;
    case 0x56: y = Y128(); X.q[0] |= y.q[0]; X.q[1] |= y.q[1]; return p;
    case 0x57: y = Y128(); X.q[0] ^= y.q[0]; X.q[1] ^= y.q[1]; return p;
    case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        if (rep == 0xF3) X.f[0] = farithf(op, X.f[0], YF32());
        else if (rep == 0xF2) X.d[0] = farith(op, X.d[0], YF64());
        else if (p66) { y = Y128(); X.d[0] = farith(op, X.d[0], y.d[0]); X.d[1] = farith(op, X.d[1], y.d[1]); }
        else { y = Y128(); for (i = 0; i < 4; i++) X.f[i] = farithf(op, X.f[i], y.f[i]); }
        return p;
    case 0x5A:
        if (rep == 0xF3) X.d[0] = (double)YF32();
        else if (rep == 0xF2) X.f[0] = (float)YF64();
        else if (p66) { y = Y128(); X.f[0] = (float)y.d[0]; X.f[1] = (float)y.d[1]; X.q[1] = 0; }
        else { uint64_t v = YQ(); y.q[0] = v; X.d[0] = y.f[0]; X.d[1] = y.f[1]; }
        return p;
    case 0x5B:
        y = Y128();
        if (rep == 0xF3) for (i = 0; i < 4; i++) X.u[i] = sse_cvtt(y.f[i]);
        else if (p66) for (i = 0; i < 4; i++) X.u[i] = sse_cvt(y.f[i]);
        else for (i = 0; i < 4; i++) X.f[i] = (float)y.i[i];
        return p;
    case 0xE6:
        if (rep == 0xF3) { uint64_t v = YQ(); X.d[0] = (int32_t)(uint32_t)v; X.d[1] = (int32_t)(v >> 32); return p; }
        y = Y128();
        X.u[0] = rep == 0xF2 ? sse_cvt(y.d[0]) : sse_cvtt(y.d[0]);
        X.u[1] = rep == 0xF2 ? sse_cvt(y.d[1]) : sse_cvtt(y.d[1]);
        X.q[1] = 0;
        return p;
    case 0x6E:
        if (p66) { uint32_t v = G32(); X = (XMM){0}; X.u[0] = v; } else c->mm[reg] = G32();
        return p;
    case 0x7E:
        if (rep == 0xF3) { uint64_t v = YQ(); X.q[0] = v; X.q[1] = 0; return p; }
        { uint32_t v = p66 ? X.u[0] : (uint32_t)c->mm[reg]; if (m >= 0xC0) r[rm] = v; else W32(ea, v); }
        return p;
    case 0xD6:
        if (rep == 0xF3) { if (m < 0xC0) return NULL; X.q[0] = c->mm[rm]; X.q[1] = 0; return p; }   /* movq2dq */
        if (rep == 0xF2) { if (m < 0xC0) return NULL; c->mm[reg] = c->xmm[rm].q[0]; return p; }     /* movdq2q */
        if (m >= 0xC0) { uint64_t v = X.q[0]; c->xmm[rm].q[0] = v; c->xmm[rm].q[1] = 0; } else W64(ea, X.q[0]);
        return p;
    case 0x70: {
        uint32_t k;
        if (p66 || rep) {
            y = Y128(); k = *p++; t = y;
            if (rep == 0xF3) for (i = 0; i < 4; i++) t.w[4 + i] = y.w[4 + ((k >> (2 * i)) & 3)];
            else if (rep == 0xF2) for (i = 0; i < 4; i++) t.w[i] = y.w[(k >> (2 * i)) & 3];
            else for (i = 0; i < 4; i++) t.u[i] = y.u[(k >> (2 * i)) & 3];
            X = t;
        } else {
            y.q[0] = MQ(); k = *p++;
            for (i = 0; i < 4; i++) t.w[i] = y.w[(k >> (2 * i)) & 3];
            c->mm[reg] = t.q[0];
        }
        return p;
    }
    case 0x71: case 0x72: case 0x73: {                                       /* shifts by an immediate */
        static const uint8_t map[3][8] = {{0, 0, 0xD1, 0, 0xE1, 0, 0xF1, 0}, {0, 0, 0xD2, 0, 0xE2, 0, 0xF2, 0},
                                          {0, 0, 0xD3, 0, 0, 0, 0xF3, 0}};
        uint32_t k = *p++;
        if (m < 0xC0) return NULL;
        if (op == 0x73 && p66 && (reg == 3 || reg == 7)) {                   /* psrldq pslldq */
            if (k > 16) k = 16;
            y = c->xmm[rm]; t = (XMM){0};
            if (reg == 3) for (i = 0; i + k < 16; i++) t.b[i] = y.b[i + k];
            else for (i = k; i < 16; i++) t.b[i] = y.b[i - k];
            c->xmm[rm] = t;
            return p;
        }
        uint32_t o = map[op - 0x71][reg];
        if (!o) return NULL;
        y = (XMM){0}; y.q[0] = k;
        if (p66) return pint_op(o, &c->xmm[rm], &y, 16) ? p : NULL;
        t = (XMM){0}; t.q[0] = c->mm[rm];
        if (!pint_op(o, &t, &y, 8)) return NULL;
        c->mm[rm] = t.q[0];
        return p;
    }
    case 0x7C: case 0x7D: case 0xD0:                                         /* haddp hsubp addsubp */
        y = Y128(); t = X;
        if (op == 0xD0) {
            if (p66) { X.d[0] = t.d[0] - y.d[0]; X.d[1] = t.d[1] + y.d[1]; }
            else for (i = 0; i < 4; i++) X.f[i] = (i & 1) ? t.f[i] + y.f[i] : t.f[i] - y.f[i];
        } else if (p66) {
            X.d[0] = op == 0x7C ? t.d[0] + t.d[1] : t.d[0] - t.d[1];
            X.d[1] = op == 0x7C ? y.d[0] + y.d[1] : y.d[0] - y.d[1];
        } else {
            X.f[0] = op == 0x7C ? t.f[0] + t.f[1] : t.f[0] - t.f[1]; X.f[1] = op == 0x7C ? t.f[2] + t.f[3] : t.f[2] - t.f[3];
            X.f[2] = op == 0x7C ? y.f[0] + y.f[1] : y.f[0] - y.f[1]; X.f[3] = op == 0x7C ? y.f[2] + y.f[3] : y.f[2] - y.f[3];
        }
        return p;
    case 0xC2: {
        if (rep == 0xF3) { float b = YF32(); X.u[0] = fcmp_ok(*p++, X.f[0], b) ? 0xFFFFFFFFu : 0; }
        else if (rep == 0xF2) { double b = YF64(); X.q[0] = fcmp_ok(*p++, X.d[0], b) ? ~0ull : 0; }
        else {
            y = Y128();
            uint32_t k = *p++;
            if (p66) for (i = 0; i < 2; i++) X.q[i] = fcmp_ok(k, X.d[i], y.d[i]) ? ~0ull : 0;
            else for (i = 0; i < 4; i++) X.u[i] = fcmp_ok(k, X.f[i], y.f[i]) ? 0xFFFFFFFFu : 0;
        }
        return p;
    }
    case 0xC4: {
        uint32_t v = m >= 0xC0 ? r[rm] : R16(ea), k = *p++;
        if (p66) X.w[k & 7] = (uint16_t)v; else ((uint16_t *)&c->mm[reg])[k & 3] = (uint16_t)v;
        return p;
    }
    case 0xC5: {
        uint32_t k = *p++;
        if (m < 0xC0) return NULL;
        r[reg] = p66 ? c->xmm[rm].w[k & 7] : ((uint16_t *)&c->mm[rm])[k & 3];
        return p;
    }
    case 0xC6: {
        y = Y128(); t = X;
        uint32_t k = *p++;
        if (p66) { X.q[0] = t.q[k & 1]; X.q[1] = y.q[(k >> 1) & 1]; }
        else { X.u[0] = t.u[k & 3]; X.u[1] = t.u[(k >> 2) & 3]; X.u[2] = y.u[(k >> 4) & 3]; X.u[3] = y.u[(k >> 6) & 3]; }
        return p;
    }
    case 0xD7:
        if (m < 0xC0) return NULL;
        { uint32_t v = 0; const uint8_t *b = p66 ? c->xmm[rm].b : (const uint8_t *)&c->mm[rm];
          for (i = 0; i < (p66 ? 16u : 8u); i++) v |= (uint32_t)(b[i] >> 7) << i; r[reg] = v; }
        return p;
    case 0xF0: if (rep != 0xF2 || m >= 0xC0) return NULL; X = xmm_load(ea); return p;                 /* lddqu */
    case 0xF7: {                                                             /* maskmovdqu maskmovq */
        if (m < 0xC0) return NULL;
        const uint8_t *d = p66 ? X.b : (const uint8_t *)&c->mm[reg], *k = p66 ? c->xmm[rm].b : (const uint8_t *)&c->mm[rm];
        for (i = 0; i < (p66 ? 16u : 8u); i++) if (k[i] & 0x80) W8(c->edi + seg + i, d[i]);
        return p;
    }
    default:
        if (op < 0x60) return NULL;
        if (p66) { y = Y128(); return pint_op(op, &X, &y, 16) ? p : NULL; }
        if (rep) return NULL;
        y = (XMM){0}; t = (XMM){0};
        y.q[0] = (op >= 0x60 && op <= 0x62 && m < 0xC0) ? R32(ea) : MQ();
        t.q[0] = c->mm[reg];
        if (!pint_op(op, &t, &y, 8)) return NULL;
        c->mm[reg] = t.q[0];
        return p;
    }
#undef X
#undef Y128
#undef YF32
#undef YF64
#undef YQ
#undef YU
#undef MQ
#undef G32
}
