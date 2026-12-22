/* SSE and SSE2 for the translator (included by jit_arm64.c): one x86 instruction becomes one to a dozen NEON ones.
 * xmm0..7 live in v16..v23 while a unit uses them (qval: loaded, qdirty: changed); they go back to CPU before anything
 * that is not translated code. v24..v27 are scratch. MMX registers stay in CPU.
 * sse(x) returns 0 for a form it does not know: the interpreter does those (interp_sse.h has the meaning of all). */
#define V2(op, d, n) E((op) | (u32)(n) << 5 | (u32)(d))
#define V3(op, d, n, m) E((op) | (u32)(m) << 16 | (u32)(n) << 5 | (u32)(d))
#define VAND 0x4E201C00u
#define VBIC 0x4E601C00u
#define VORR 0x4EA01C00u
#define VEOR 0x6E201C00u
#define VBSL 0x6E601C00u
static int qr(int i) { if (!(qval >> i & 1)) { E(0x3CC00000u | (OFF(xmm) + 16u * (u32)i) << 12 | 27u << 5 | (u32)(16 + i)); qval |= (uint8_t)(1 << i); } return 16 + i; }
static int qd(int i) { qval |= (uint8_t)(1 << i); qdirty |= (uint8_t)(1 << i); return 16 + i; }     /* all of it is written */
static int qrw(int i) { qr(i); return qd(i); }                /* a part of it is */
static void qmov(int d, int s) { if (d != s) V3(VORR, d, s, s); }
static void ins_s(int d, u32 i, int n, u32 k) { E(0x6E000400u | (i << 3 | 4u) << 16 | k << 13 | (u32)n << 5 | (u32)d); }
static void ins_d(int d, u32 i, int n, u32 k) { E(0x6E000400u | (i << 4 | 8u) << 16 | k << 14 | (u32)n << 5 | (u32)d); }
static void ins_h(int d, u32 i, int n, u32 k) { E(0x6E000400u | (i << 2 | 2u) << 16 | k << 12 | (u32)n << 5 | (u32)d); }
static int ysrc(const I *x, int size) { if (x->mod == 3) return qr(x->rm); ldf(size, 24, addr(x, 8)); return 24; }
static void mmld(int t, int i) { E(0xFD400000u | (OFF(mm) + 8u * (u32)i) / 8 << 10 | 27u << 5 | (u32)t); }
static void mmst(int t, int i) { E(0xFD000000u | (OFF(mm) + 8u * (u32)i) / 8 << 10 | 27u << 5 | (u32)t); }
/* float -> int32 in all four lanes, x86's way: what does not fit (and "not a number") is 0x80000000. d: 26 */
static int to_int(int y, int nearest) {
    V2(nearest ? 0x4E21A800u : 0x4EA1B800u, 26, y);           /* fcvtns / fcvtzs (both saturate) */
    E(0x4F000400u | 2u << 16 | 6u << 12 | 15u << 5 | 25u);    /* movi v25.4s, #0x4f, lsl 24: 2^31 as a float */
    V3(0x6EA0E400u, 25, 25, y);                               /* fcmgt: 2^31 > y */
    E(0x4F000400u | 4u << 16 | 6u << 12 | 0u << 5 | 27u);     /* movi v27.4s, #0x80, lsl 24 */
    V3(VBSL, 25, 26, 27);
    return 25;
}
/* packed integers: three registers of the same shape. The .16b/.8h/.4s/.2d instruction, 0: something else */
static u32 pint3(u32 b) {
#define S3(u, size, opc) (0x4E200400u | (u32)(u) << 29 | (u32)(size) << 22 | (u32)(opc) << 11)
    switch (b) {
    case 0xFC: return S3(0, 0, 16); case 0xFD: return S3(0, 1, 16); case 0xFE: return S3(0, 2, 16); case 0xD4: return S3(0, 3, 16);
    case 0xF8: return S3(1, 0, 16); case 0xF9: return S3(1, 1, 16); case 0xFA: return S3(1, 2, 16); case 0xFB: return S3(1, 3, 16);
    case 0x64: return S3(0, 0, 6); case 0x65: return S3(0, 1, 6); case 0x66: return S3(0, 2, 6);
    case 0x74: return S3(1, 0, 17); case 0x75: return S3(1, 1, 17); case 0x76: return S3(1, 2, 17);
    case 0xD5: return S3(0, 1, 19);
    case 0xDA: return S3(1, 0, 13); case 0xDE: return S3(1, 0, 12); case 0xEA: return S3(0, 1, 13); case 0xEE: return S3(0, 1, 12);
    case 0xEC: return S3(0, 0, 1); case 0xED: return S3(0, 1, 1); case 0xDC: return S3(1, 0, 1); case 0xDD: return S3(1, 1, 1);
    case 0xE8: return S3(0, 0, 5); case 0xE9: return S3(0, 1, 5); case 0xD8: return S3(1, 0, 5); case 0xD9: return S3(1, 1, 5);
    case 0xE0: return S3(1, 0, 2); case 0xE3: return S3(1, 1, 2);
    case 0xDB: return VAND; case 0xEB: return VORR; case 0xEF: return VEOR;
    case 0x60: return 0x4E003800u; case 0x61: return 0x4E403800u; case 0x62: return 0x4E803800u;     /* zip1 */
    case 0x68: return 0x4E007800u; case 0x69: return 0x4E407800u; case 0x6A: return 0x4E807800u;     /* zip2 */
    case 0x6C: return 0x4EC03800u; case 0x6D: return 0x4EC07800u;
    default: return 0;
    }
#undef S3
}
static int sse(const I *x) {
    u32 b = x->op2, k = x->imm & 0xFFu;
    int p3 = x->pf & (P66 | PF2 | PF3), mem = x->mod != 3, r = x->reg, rm = x->rm;
    if (p3 & (p3 - 1) || x->pf & (PLOCK | P67)) return 0;
    int ps = !p3, pd = p3 == P66, ss = p3 == PF3, sd = p3 == PF2, packed = ps || pd;
    u32 dbl = pd || sd ? 0x400000u : 0;
    switch (b) {
    case 0x28: case 0x6F: case 0x10:
        if (b == 0x28 ? packed : b == 0x6F ? pd || ss : packed) { if (mem) { M m = addr(x, 8); ldf(16, qd(r), m); } else { int y = qr(rm); qmov(qd(r), y); } return 1; }
        if (b == 0x6F && ps) { if (mem) ldf(8, 24, addr(x, 8)); else mmld(24, rm); mmst(24, r); return 1; }
        if (b == 0x10) {
            if (mem) { M m = addr(x, 8); ldf(ss ? 4 : 8, qd(r), m); }
            else { int y = qr(rm), d = qrw(r); if (y != d) { if (ss) ins_s(d, 0, y, 0); else ins_d(d, 0, y, 0); } }
            return 1;
        }
        return 0;
    case 0x29: case 0x7F: case 0x11:
        if (b == 0x29 ? packed : b == 0x7F ? pd || ss : packed) { int s = qr(r); if (mem) stf(16, s, addr(x, 8)); else qmov(qd(rm), s); return 1; }
        if (b == 0x7F && ps) { mmld(24, r); if (mem) stf(8, 24, addr(x, 8)); else mmst(24, rm); return 1; }
        if (b == 0x11) {
            int s = qr(r);
            if (mem) stf(ss ? 4 : 8, s, addr(x, 8));
            else { int d = qrw(rm); if (d != s) { if (ss) ins_s(d, 0, s, 0); else ins_d(d, 0, s, 0); } }
            return 1;
        }
        return 0;
    case 0x12:
        if (sd) { int y = ysrc(x, 8); V2(0x4E080400u, qd(r), y); return 1; }                    /* dup .2d */
        if (ss) return 0;
        if (mem) { ldf(8, 24, addr(x, 8)); ins_d(qrw(r), 0, 24, 0); } else { int y = qr(rm); ins_d(qrw(r), 0, y, 1); }
        return 1;
    case 0x16:
        if (!packed) return 0;
        if (mem) { ldf(8, 24, addr(x, 8)); ins_d(qrw(r), 1, 24, 0); } else { int y = qr(rm); ins_d(qrw(r), 1, y, 0); }
        return 1;
    case 0x13: if (!mem || !packed) return 0; stf(8, qr(r), addr(x, 8)); return 1;
    case 0x17: if (!mem || !packed) return 0; V2(0x5E180400u, 24, qr(r)); stf(8, 24, addr(x, 8)); return 1;
    case 0x14: case 0x15: {
        if (!packed) return 0;
        int y = ysrc(x, 16), d = qrw(r);
        V3((b == 0x14 ? 0x4E803800u : 0x4E807800u) + dbl, d, d, y);
        return 1;
    }
    case 0x2A: {
        if (packed) {                                         /* cvtpi2ps: two int32 from an MMX register or memory */
            if (pd) return 0;
            if (mem) ldf(8, 24, addr(x, 8)); else mmld(24, rm);
            V2(0x0E21D800u, 24, 24);
            ins_d(qrw(r), 0, 24, 0);
            return 1;
        }
        int s = W(rm);
        if (mem) { ld(4, 0, 9, addr(x, 8)); s = 9; }
        V2(ss ? 0x1E220000u : 0x1E620000u, 24, s);
        if (ss) ins_s(qrw(r), 0, 24, 0); else ins_d(qrw(r), 0, 24, 0);
        return 1;
    }
    case 0x2B: if (!mem || !packed) return 0; stf(16, qr(r), addr(x, 8)); return 1;
    case 0xE7: if (!mem || !packed) return 0; if (pd) stf(16, qr(r), addr(x, 8)); else { mmld(24, r); stf(8, 24, addr(x, 8)); } return 1;
    case 0x2C: case 0x2D: {
        if (pd) return 0;
        if (ps) { int y = ysrc(x, 8); mmst(to_int(y, b == 0x2D), r); return 1; }
        int y = ysrc(x, ss ? 4 : 8);
        if (ss) { V2(0x1E22C000u, 24, y); y = 24; }
        V2(b == 0x2C ? 0x9E780000u : 0x9E600000u, 9, y);      /* fcvtzs / fcvtns x9, d */
        E(0xEB20C000u | 9u << 16 | 9u << 5 | ZR);             /* cmp x9, w9, sxtw */
        mov_i(10, 0x80000000u);
        csel(9, 9, 10, C_EQ);
        V3(0x1E602000u, 0, y, y);                             /* fcmp d, d */
        csel(W(r), 9, 10, C_VC);
        nz = N_NONE;
        wrote(r);
        return 1;
    }
    case 0x50: {
        if (mem || !ps) return 0;
        int y = qr(rm);
        V2(0x6F000400u | 33u << 16, 24, y);                   /* ushr .4s, #31 */
        V2(0x6F001400u | 97u << 16, 24, 24);                  /* usra .2d, #31 */
        V2(0x1E260000u, W(r), 24);
        V2(0x0E003C00u | 20u << 16, 9, 24);                   /* umov w9, v24.s[2] */
        E(ORR | 9u << 16 | 2u << 10 | (u32)W(r) << 5 | (u32)W(r));
        E(0x12000000u | 3u << 10 | (u32)W(r) << 5 | (u32)W(r));     /* and #15 */
        wrote(r);
        return 1;
    }
    case 0x51: case 0x52: case 0x53: {
        if (b != 0x51 && (pd || sd)) return 0;
        int y = ysrc(x, packed ? 16 : ss ? 4 : 8), s = y;
        if (b != 0x53) { V2(packed ? 0x6EA1F800u + dbl : 0x1E21C000u + dbl, 25, y); s = 25; }
        if (b != 0x51) { E(packed ? 0x4F03F600u | 26u : 0x1E2E1000u | 26u); V3(packed ? 0x6E20FC00u : 0x1E201800u, 25, 26, s); }
        if (packed) qmov(qd(r), 25); else if (ss) ins_s(qrw(r), 0, 25, 0); else ins_d(qrw(r), 0, 25, 0);
        return 1;
    }
    case 0x54: case 0x55: case 0x56: case 0x57: {
        if (!packed) return 0;
        if (b == 0x57 && !mem && r == rm) { E(0x6F00E400u | (u32)qd(r)); return 1; }
        int y = ysrc(x, 16), d = qrw(r);
        if (b == 0x55) V3(VBIC, d, y, d); else V3(b == 0x54 ? VAND : b == 0x56 ? VORR : VEOR, d, d, y);
        return 1;
    }
    case 0x58: case 0x59: case 0x5C: case 0x5E: {
        static const u32 v[8] = {0x4E20D400u, 0x6E20DC00u, 0, 0, 0x4EA0D400u, 0, 0x6E20FC00u, 0}, s[8] = {0x1E202800u, 0x1E200800u, 0, 0, 0x1E203800u, 0, 0x1E201800u, 0};
        int y = ysrc(x, packed ? 16 : ss ? 4 : 8), d = qrw(r);
        if (packed) { V3(v[b & 7] + dbl, d, d, y); return 1; }
        V3(s[b & 7] + dbl, 25, d, y);
        if (ss) ins_s(d, 0, 25, 0); else ins_d(d, 0, 25, 0);
        return 1;
    }
    case 0x5D: case 0x5F: {
        int y = ysrc(x, packed ? 16 : ss ? 4 : 8), d = qrw(r);
        V3(0x6EA0E400u + dbl, 25, b == 0x5D ? y : d, b == 0x5D ? d : y);
        V3(VBSL, 25, d, y);
        if (packed) qmov(d, 25); else if (ss) ins_s(d, 0, 25, 0); else ins_d(d, 0, 25, 0);
        return 1;
    }
    case 0x5A: {
        int y = ysrc(x, ss ? 4 : pd ? 16 : 8);
        if (ss) { V2(0x1E22C000u, 24, y); ins_d(qrw(r), 0, 24, 0); }
        else if (sd) { V2(0x1E624000u, 24, y); ins_s(qrw(r), 0, 24, 0); }
        else V2(pd ? 0x0E616800u : 0x0E617800u, qd(r), y);
        return 1;
    }
    case 0x5B: {
        if (sd) return 0;
        int y = ysrc(x, 16);
        if (ps) V2(0x4E21D800u, qd(r), y); else { int t = to_int(y, pd); qmov(qd(r), t); }
        return 1;
    }
    case 0xE6: {
        if (!ss) return 0;
        int y = ysrc(x, 8), d = qd(r);
        V2(0x0F20A400u, d, y);
        V2(0x4E61D800u, d, d);
        return 1;
    }
    case 0x6E:
        if (!packed) return 0;
        if (pd) { if (mem) { M m = addr(x, 8); ldf(4, qd(r), m); } else V2(0x1E270000u, qd(r), W(rm)); return 1; }
        if (mem) ldf(4, 24, addr(x, 8)); else V2(0x1E270000u, 24, W(rm));
        mmst(24, r);
        return 1;
    case 0x7E:
        if (sd) return 0;
        if (ss) { if (mem) { M m = addr(x, 8); ldf(8, qd(r), m); } else { int y = qr(rm); V2(0x1E604000u, qd(r), y); } return 1; }
        {   int s = 24;
            if (pd) s = qr(r); else mmld(24, r);
            if (mem) stf(4, s, addr(x, 8)); else { V2(0x1E260000u, W(rm), s); wrote(rm); }
        }
        return 1;
    case 0xD6:
        if (!pd) return 0;
        { int s = qr(r); if (mem) stf(8, s, addr(x, 8)); else V2(0x1E604000u, qd(rm), s); }
        return 1;
    case 0x70: {
        if (ps) return 0;
        int y = ysrc(x, 16);
        if (pd && k == (k & 3) * 0x55u) { V2(0x4E000400u | ((k & 3) << 3 | 4u) << 16, qd(r), y); return 1; }
        if (pd) for (u32 i = 0; i < 4; i++) ins_s(25, i, y, k >> 2 * i & 3);
        else { u32 h = ss ? 4 : 0; qmov(25, y); for (u32 i = 0; i < 4; i++) ins_h(25, h + i, y, h + (k >> 2 * i & 3)); }
        qmov(qd(r), 25);
        return 1;
    }
    case 0x71: case 0x72: case 0x73: {
        if (mem || !packed) return 0;
        u32 e = b == 0x71 ? 16 : b == 0x72 ? 32 : 64;
        if (ps) {                                             /* MMX */
            if (r != 2 && r != 6 && !(r == 4 && b != 0x73)) return 0;
            if (!k) return 1;
            if (k >= e) { if (r != 4) { E(0x6F00E400u | 24u); mmst(24, rm); return 1; } k = e - 1; }
            mmld(24, rm);
            V2((r == 6 ? 0x4F005400u | (e + k) << 16 : (r == 2 ? 0x6F000400u : 0x4F000400u) | (2 * e - k) << 16), 24, 24);        /* (the upper half does not matter) */
            mmst(24, rm);
            return 1;
        }
        if (b == 0x73 && (r == 3 || r == 7)) {
            if (k > 16) k = 16;
            if (!k) return 1;
            E(0x6F00E400u | 24u);
            if (k == 16) { qmov(qd(rm), 24); return 1; }
            int d = qrw(rm);
            if (r == 3) V3(0x6E000000u | k << 11, d, d, 24); else V3(0x6E000000u | (16 - k) << 11, d, 24, d);
            return 1;
        }
        if (r != 2 && r != 6 && !(r == 4 && b != 0x73)) return 0;
        if (!k) return 1;
        if (k >= e) { if (r != 4) { E(0x6F00E400u | (u32)qd(rm)); return 1; } k = e - 1; }
        int d = qrw(rm);
        V2(r == 6 ? 0x4F005400u | (e + k) << 16 : (r == 2 ? 0x6F000400u : 0x4F000400u) | (2 * e - k) << 16, d, d);
        return 1;
    }
    case 0xC2: {
        int y = ysrc(x, packed ? 16 : ss ? 4 : 8), d = qrw(r);
        u32 eq = 0x4E20E400u + dbl, ge = 0x6E20E400u + dbl, gt = 0x6EA0E400u + dbl;
        switch (k & 3) {
        case 0: V3(eq, 25, d, y); break;
        case 1: V3(gt, 25, y, d); break;
        case 2: V3(ge, 25, y, d); break;
        default: V3(eq, 25, d, d); V3(eq, 26, y, y); V3(VAND, 25, 25, 26);          /* both are numbers: 7; 3 is the opposite */
        }
        if ((k & 3) == 3 ? !(k & 4) : (k & 4) != 0) V2(0x6E205800u, 25, 25);
        if (packed) qmov(d, 25); else if (ss) ins_s(d, 0, 25, 0); else ins_d(d, 0, 25, 0);
        return 1;
    }
    case 0xC4: {
        if (!pd) return 0;
        int s = W(rm);
        if (mem) { ld(2, 0, 9, addr(x, 8)); s = 9; }
        V2(0x4E001C00u | ((k & 7) << 2 | 2u) << 16, qrw(r), s);
        return 1;
    }
    case 0xC5: if (!pd || mem) return 0; V2(0x0E003C00u | ((k & 7) << 2 | 2u) << 16, W(r), qr(rm)); wrote(r); return 1;
    case 0xC6: {
        if (!packed) return 0;
        int y = ysrc(x, 16), d = qr(r);
        if (pd) { ins_d(25, 0, d, k & 1); ins_d(25, 1, y, k >> 1 & 1); }
        else if (d == y && k == (k & 3) * 0x55u) { V2(0x4E000400u | ((k & 3) << 3 | 4u) << 16, qd(r), y); return 1; }
        else for (u32 i = 0; i < 4; i++) ins_s(25, i, i < 2 ? d : y, k >> 2 * i & 3);
        qmov(qd(r), 25);
        return 1;
    }
    case 0xD7:
        if (!pd || mem) return 0;
        V2(0x6F000400u | 9u << 16, 24, qr(rm));               /* ushr .16b, #7 */
        V2(0x6F001400u | 25u << 16, 24, 24);                  /* usra .8h, #7 */
        V2(0x6F001400u | 50u << 16, 24, 24);                  /* usra .4s, #14 */
        V2(0x6F001400u | 100u << 16, 24, 24);                 /* usra .2d, #28 */
        V2(0x0E003C00u | 1u << 16, W(r), 24);                 /* umov b[0], b[8] */
        V2(0x0E003C00u | 17u << 16, 9, 24);
        E(ORR | 9u << 16 | 8u << 10 | (u32)W(r) << 5 | (u32)W(r));
        wrote(r);
        return 1;
    default: break;
    }
    if (b < 0x60 || !packed) return 0;
    u32 op = pint3(b);
    int two = b == 0x63 || b == 0x67 || b == 0x6B, mul = b == 0xE4 || b == 0xE5 || b == 0xF4 || b == 0xF5;
    if (!op && b != 0xDF && !two && !mul) return 0;
    if (ps) {                                                 /* MMX */
        if (b == 0xF4 || b == 0x6C || b == 0x6D) return 0;
        if (mem) ldf(b >= 0x60 && b <= 0x62 ? 4 : 8, 24, addr(x, 8)); else mmld(24, rm);
        mmld(25, r);
        if (two) { ins_d(25, 1, 24, 0); V2(b == 0x67 ? 0x2E212800u : b == 0x63 ? 0x0E214800u : 0x0E614800u, 25, 25); }
        else if (b == 0xF5) { V3(0x0E60C000u, 25, 25, 24); V3(0x4EA0BC00u, 25, 25, 25); }                    /* smull; addp */
        else if (mul) { V3(b == 0xE4 ? 0x2E60C000u : 0x0E60C000u, 25, 25, 24); V2(0x0F108400u, 25, 25); }      /* smull; shrn #16 */
        else if (b == 0xDF) V3(VBIC & ~0x40000000u, 25, 24, 25);
        else if (b == 0xD4 || b == 0xFB) V3(b == 0xD4 ? 0x5EE08400u : 0x7EE08400u, 25, 25, 24);          /* one 64-bit lane: its own form */
        else V3(op & ~0x40000000u, 25, 25, 24);
        mmst(25, r);
        return 1;
    }
    if (b == 0xEF && !mem && r == rm) { E(0x6F00E400u | (u32)qd(r)); return 1; }
    int y = ysrc(x, 16), d = qrw(r);
    if (b == 0xDF) V3(VBIC, d, y, d);
    else if (two) {
        u32 n = b == 0x67 ? 0x2E212800u : b == 0x63 ? 0x0E214800u : 0x0E614800u;
        V2(n, 25, d);
        V2(n | 0x40000000u, 25, y);
        qmov(d, 25);
    } else if (b == 0xE4 || b == 0xE5) {                      /* the upper halves of 16 x 16 bits */
        u32 n = b == 0xE4 ? 0x2E60C000u : 0x0E60C000u;
        V3(n, 25, d, y);
        V3(n | 0x40000000u, 26, d, y);
        V3(0x4E405800u, d, 25, 26);                           /* uzp2 .8h */
    } else if (b == 0xF5) {
        V3(0x0E60C000u, 25, d, y);
        V3(0x4E60C000u, 26, d, y);
        V3(0x4EA0BC00u, d, 25, 26);                           /* addp .4s */
    } else if (b == 0xF4) {
        V3(0x4E801800u, 25, d, d);                            /* uzp1 .4s: lanes 0 and 2 */
        V3(0x4E801800u, 26, y, y);
        V3(0x2EA0C000u, d, 25, 26);                           /* umull .2d */
    } else V3(op, d, d, y);
    return 1;
}
/* is this form known? asked for each instruction read: remembered */
static int sse_known(const I *x) {
    static uint8_t seen[4][256][2][8];
    int p = x->pf & (P66 | PF2 | PF3);
    if (p & (p - 1)) return 0;
    uint8_t *s = &seen[p == 4 ? 3 : p][x->op2][x->mod == 3][x->reg];
    if (!*s) {
        uint32_t *o0 = o;
        int h = hp_ok, n = nz;
        uint8_t v = qval, d = qdirty;
        *s = sse(x) ? 2 : 1;
        o = o0; hp_ok = h; nz = n; qval = v; qdirty = d;
    }
    return *s == 2;
}
