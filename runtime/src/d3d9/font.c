/* A small TrueType rasterizer for our overlays (see font.h).
 *
 * What it does: reads the tables a plain TrueType font needs (head, hhea, hmtx, maxp, cmap format 4, loca, glyf),
 * turns a glyph's quadratic outline into short lines, and fills it with exact area coverage (each line adds the area
 * it covers to an accumulation buffer, a running sum gives every pixel's coverage: the method of font-rs), so the
 * edges are antialiased without supersampling. Composite glyphs (Poppins' accented letters and its ellipsis: a base
 * glyph plus a mark, moved) are drawn from their parts. Every table read is bounds-checked. The colour is blended
 * premultiplied into a premultiplied BGRA picture (the toast's card is see-through). Glyphs are rasterized on demand,
 * no cache: the toast draws its text once per notification. The file is read with SDL_LoadFile, so on Android a
 * relative path is a file in the APK's assets.
 * What it does not do: scaled components of composites (offsets only; Poppins has no other), cmap format 12
 * (characters past U+FFFF), hinting, kerning.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "font.h"

struct Font {
    uint8_t *d;
    uint32_t n, glyf, loca, hmtx, cmap4;
    int upem, locfmt, nhm, nglyphs, ascent, descent;
};

static uint32_t u16(const Font *f, uint32_t o) { return o + 2 <= f->n ? (uint32_t)(f->d[o] << 8 | f->d[o + 1]) : 0; }
static int i16(const Font *f, uint32_t o) { return (int16_t)u16(f, o); }
static uint32_t u32(const Font *f, uint32_t o) { return u16(f, o) << 16 | u16(f, o + 2); }

Font *font_load(const char *path) {
    size_t n = 0;
    void *data = SDL_LoadFile(path, &n);
    if (!data) return NULL;
    Font *f = calloc(1, sizeof *f);
    if (n < 12 || n > (64u << 20) || !f || !(f->d = malloc(n))) {
        SDL_free(data);
        free(f);
        return NULL;
    }
    memcpy(f->d, data, n);
    SDL_free(data);
    f->n = (uint32_t)n;
    uint32_t head = 0, hhea = 0, maxp = 0, cmap = 0;
    for (uint32_t i = 0, nt = u16(f, 4); i < nt; i++) {
        uint32_t r = 12 + 16 * i, off = u32(f, r + 8);
        if (r + 16 > f->n) break;
        if (!memcmp(f->d + r, "head", 4)) head = off;
        else if (!memcmp(f->d + r, "hhea", 4)) hhea = off;
        else if (!memcmp(f->d + r, "maxp", 4)) maxp = off;
        else if (!memcmp(f->d + r, "cmap", 4)) cmap = off;
        else if (!memcmp(f->d + r, "hmtx", 4)) f->hmtx = off;
        else if (!memcmp(f->d + r, "loca", 4)) f->loca = off;
        else if (!memcmp(f->d + r, "glyf", 4)) f->glyf = off;
    }
    f->upem = (int)u16(f, head + 18);
    f->locfmt = i16(f, head + 50);
    f->ascent = i16(f, hhea + 4);
    f->descent = -i16(f, hhea + 6);
    f->nhm = (int)u16(f, hhea + 34);
    f->nglyphs = (int)u16(f, maxp + 4);
    for (uint32_t i = 0, nt = u16(f, cmap + 2); i < nt && cmap; i++) {   /* a Unicode subtable of format 4 */
        uint32_t r = cmap + 4 + 8 * i, pl = u16(f, r), en = u16(f, r + 2), st = cmap + u32(f, r + 4);
        if ((pl == 0 || (pl == 3 && (en == 1 || en == 10))) && u16(f, st) == 4) { f->cmap4 = st; break; }
    }
    if (!head || !hhea || !f->hmtx || !f->loca || !f->glyf || !f->cmap4 || f->upem <= 0 || f->nhm <= 0) {
        free(f->d);
        free(f);
        return NULL;
    }
    return f;
}

static int glyph_index(const Font *f, uint32_t cp) {
    if (cp > 0xFFFF) return 0;
    uint32_t t = f->cmap4, seg2 = u16(f, t + 6);
    uint32_t ends = t + 14, starts = ends + seg2 + 2, deltas = starts + seg2, ranges = deltas + seg2;
    for (uint32_t i = 0; i < seg2; i += 2) {
        uint32_t end = u16(f, ends + i);
        if (cp > end) continue;
        uint32_t start = u16(f, starts + i);
        if (cp < start) return 0;
        uint32_t delta = u16(f, deltas + i), ro = u16(f, ranges + i);
        if (!ro) return (int)((cp + delta) & 0xFFFF);
        uint32_t g = u16(f, ranges + i + ro + 2 * (cp - start));
        return g ? (int)((g + delta) & 0xFFFF) : 0;
    }
    return 0;
}
static int advance(const Font *f, int g) {
    return (int)u16(f, f->hmtx + 4u * (uint32_t)(g < f->nhm ? g : f->nhm - 1));
}

/* ---- coverage accumulation (font-rs) ---- */
typedef struct { float *a; int w, h; } Acc;
static void acc_line(Acc *r, float x0, float y0, float x1, float y1) {
    if (fabsf(y0 - y1) < 1e-6f) return;
    float dir = 1.0f;
    if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1.0f; }
    float dxdy = (x1 - x0) / (y1 - y0), x = x0;
    if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
    int ylim = (int)ceilf(y1) < r->h ? (int)ceilf(y1) : r->h;
    for (int y = (int)y0; y < ylim; y++) {
        float dy = fminf((float)(y + 1), y1) - fmaxf((float)y, y0), xn = x + dxdy * dy, d = dy * dir;
        float xa = fminf(x, xn), xb = fmaxf(x, xn);
        if (xa < 0) xa = 0;
        if (xb > (float)(r->w - 2)) xb = (float)(r->w - 2);
        if (xa > xb) xa = xb;
        float *row = r->a + (size_t)y * (size_t)r->w;
        int ia = (int)floorf(xa), ib = (int)ceilf(xb);
        if (ib <= ia + 1) {                               /* within one pixel */
            float xm = 0.5f * (xa + xb) - (float)ia;
            row[ia] += d - d * xm;
            row[ia + 1] += d * xm;
        } else {                                          /* across several: a trapezoid spread */
            float s = 1.0f / (xb - xa), xaf = xa - (float)ia, a0 = 0.5f * s * (1 - xaf) * (1 - xaf);
            float xbf = xb - (float)ib + 1.0f, am = 0.5f * s * xbf * xbf;
            row[ia] += d * a0;
            if (ib == ia + 2) row[ia + 1] += d * (1.0f - a0 - am);
            else {
                float a1 = s * (1.5f - xaf);
                row[ia + 1] += d * (a1 - a0);
                for (int xi = ia + 2; xi < ib - 1; xi++) row[xi] += d * s;
                float a2 = a1 + (float)(ib - ia - 3) * s;
                row[ib - 1] += d * (1.0f - a2 - am);
            }
            if (ib < r->w) row[ib] += d * am;
        }
        x = xn;
    }
}
static void acc_quad(Acc *r, float x0, float y0, float cx, float cy, float x1, float y1) {
    float len = hypotf(cx - x0, cy - y0) + hypotf(x1 - cx, y1 - cy);
    int n = 1 + (int)(len / 3.0f);
    if (n > 16) n = 16;
    float px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float qx = u * u * x0 + 2 * u * t * cx + t * t * x1, qy = u * u * y0 + 2 * u * t * cy + t * t * y1;
        acc_line(r, px, py, qx, qy);
        px = qx; py = qy;
    }
}

/* one glyph's outline, in pixels: X = ox + x * s, Y = oy - y * s (a composite's parts: depth levels down) */
static void outline(const Font *f, int g, Acc *r, float s, float ox, float oy, int depth) {
    uint32_t lo = f->locfmt ? u32(f, f->loca + 4u * (uint32_t)g) : 2 * u16(f, f->loca + 2u * (uint32_t)g);
    uint32_t hi = f->locfmt ? u32(f, f->loca + 4u * (uint32_t)g + 4) : 2 * u16(f, f->loca + 2u * (uint32_t)g + 2);
    if (hi <= lo) return;                                 /* empty (a space) */
    uint32_t p = f->glyf + lo;
    int nc = i16(f, p);
    if (nc < 0 && depth < 4) {                            /* composite: each part, moved by its x/y offset */
        uint32_t q = p + 10, fl;
        do {
            fl = u16(f, q);
            int part = (int)u16(f, q + 2), dx = 0, dy = 0;
            q += 4;
            if (fl & 1) { dx = i16(f, q); dy = i16(f, q + 2); q += 4; }           /* ARG_1_AND_2_ARE_WORDS */
            else { dx = (int8_t)(q < f->n ? f->d[q] : 0); dy = (int8_t)(q + 1 < f->n ? f->d[q + 1] : 0); q += 2; }
            if (!(fl & 2)) dx = dy = 0;                   /* matched points instead of offsets: not used by our fonts */
            q += (fl & 8) ? 2 : (fl & 0x40) ? 4 : (fl & 0x80) ? 8 : 0;   /* a scale: skipped (none in Poppins) */
            if (part > 0 && part < f->nglyphs) outline(f, part, r, s, ox + (float)dx * s, oy - (float)dy * s, depth + 1);
        } while ((fl & 0x20) && q < f->n);                /* MORE_COMPONENTS */
        return;
    }
    if (nc <= 0 || nc > 512) return;
    int np = (int)u16(f, p + 10 + 2u * (uint32_t)(nc - 1)) + 1;
    if (np <= 0 || np > 8192) return;
    uint32_t q = p + 10 + 2u * (uint32_t)nc;
    q += 2 + u16(f, q);                                   /* instructions skipped */
    uint8_t *fl = malloc((size_t)np);
    float *xs = malloc(sizeof(float) * (size_t)np), *ys = malloc(sizeof(float) * (size_t)np);
    if (!fl || !xs || !ys) goto out;
    for (int i = 0; i < np;) {
        uint8_t v = q < f->n ? f->d[q++] : 0;
        int rep = (v & 8) && q < f->n ? f->d[q++] : 0;
        for (int k = 0; k <= rep && i < np; k++) fl[i++] = v;
    }
    int c = 0;
    for (int i = 0; i < np; i++) {
        if (fl[i] & 2) { int dv = q < f->n ? f->d[q++] : 0; c += (fl[i] & 16) ? dv : -dv; }
        else if (!(fl[i] & 16)) { c += i16(f, q); q += 2; }
        xs[i] = ox + (float)c * s;
    }
    c = 0;
    for (int i = 0; i < np; i++) {
        if (fl[i] & 4) { int dv = q < f->n ? f->d[q++] : 0; c += (fl[i] & 32) ? dv : -dv; }
        else if (!(fl[i] & 32)) { c += i16(f, q); q += 2; }
        ys[i] = oy - (float)c * s;
    }
    for (int k = 0, first = 0; k < nc; k++) {
        int last = (int)u16(f, p + 10 + 2u * (uint32_t)k);
        if (last >= np || last < first) break;
        int cnt = last - first + 1, st = -1;
        for (int i = 0; i < cnt; i++) if (fl[first + i] & 1) { st = i; break; }
        float sx, sy;                                     /* the start: an on-curve point, or the first midpoint */
        if (st >= 0) { sx = xs[first + st]; sy = ys[first + st]; }
        else { st = 0; sx = 0.5f * (xs[first] + xs[last]); sy = 0.5f * (ys[first] + ys[last]); }
        float cx = sx, cy = sy, ctlx = 0, ctly = 0;
        int have_ctl = 0;
        for (int j = 1; j <= cnt; j++) {
            int i = first + (st + j) % cnt;
            float x = xs[i], y = ys[i];
            if (fl[i] & 1) {
                if (have_ctl) acc_quad(r, cx, cy, ctlx, ctly, x, y);
                else acc_line(r, cx, cy, x, y);
                cx = x; cy = y; have_ctl = 0;
            } else {
                if (have_ctl) {                           /* two controls in a row: an implied point between */
                    float mx = 0.5f * (ctlx + x), my = 0.5f * (ctly + y);
                    acc_quad(r, cx, cy, ctlx, ctly, mx, my);
                    cx = mx; cy = my;
                }
                ctlx = x; ctly = y; have_ctl = 1;
            }
        }
        if (have_ctl) acc_quad(r, cx, cy, ctlx, ctly, sx, sy);
        else if (cx != sx || cy != sy) acc_line(r, cx, cy, sx, sy);
        first = last + 1;
    }
out:
    free(fl); free(xs); free(ys);
}

/* premultiplied "over": colour 0xAARRGGBB at coverage a */
void font_blend(uint8_t *px, float a, uint32_t argb) {
    if (a <= 0.0f) return;
    if (a > 1.0f) a = 1.0f;
    float ca = a * (float)(argb >> 24) / 255.0f, k = 1.0f - ca;
    px[0] = (uint8_t)((float)px[0] * k + (float)(argb & 0xFF) * ca + 0.5f);
    px[1] = (uint8_t)((float)px[1] * k + (float)(argb >> 8 & 0xFF) * ca + 0.5f);
    px[2] = (uint8_t)((float)px[2] * k + (float)(argb >> 16 & 0xFF) * ca + 0.5f);
    px[3] = (uint8_t)((float)px[3] * k + 255.0f * ca + 0.5f);
}

/* the built-in font (font_builtin.c) */
int font_builtin_draw(const char *s, float px, uint8_t *img, int w, int h, float x, int y, uint32_t argb);
uint32_t font_ascii_fallback(uint32_t cp);

uint32_t utf8_next(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    if (!*p) return 0;
    uint32_t cp;
    int n;
    if (p[0] < 0x80) { cp = p[0]; n = 1; }
    else if ((p[0] & 0xE0) == 0xC0) { cp = p[0] & 0x1Fu; n = 2; }
    else if ((p[0] & 0xF0) == 0xE0) { cp = p[0] & 0x0Fu; n = 3; }
    else if ((p[0] & 0xF8) == 0xF0) { cp = p[0] & 0x07u; n = 4; }
    else { *s += 1; return 0xFFFD; }
    for (int i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *s += i; return 0xFFFD; }
        cp = cp << 6 | (p[i] & 0x3Fu);
    }
    *s += n;
    return cp;
}

void font_vmetrics(const Font *f, float *ascent, float *descent) {
    *ascent = f ? (float)f->ascent / (float)f->upem : 0.8f;
    *descent = f ? (float)f->descent / (float)f->upem : 0.2f;
}

int font_draw(const Font *f, const char *s, float px, uint8_t *img, int w, int h, float x, int y, uint32_t argb) {
    return font_draw_ex(f, s, px, 0, img, w, h, x, y, argb);
}
int font_draw_ex(const Font *f, const char *s, float px, float track, uint8_t *img, int w, int h, float x, int y,
                 uint32_t argb) {
    if (!f) return font_builtin_draw(s, px, img, w, h, x, y, argb);
    float sc = px / (float)f->upem, pen = x;
    uint32_t cp;
    while ((cp = utf8_next(&s))) {
        int g = glyph_index(f, cp);
        if (!g) g = glyph_index(f, font_ascii_fallback(cp));
        if (!g) g = glyph_index(f, '?');
        if (g <= 0 || g >= f->nglyphs) continue;
        if (img) {                                        /* the glyph's own small buffer, then blended in */
            int bx = (int)floorf(pen) - 1, by = y - (int)ceilf((float)f->ascent * sc) - 2;
            int gw = (int)ceilf((float)advance(f, g) * sc * 1.6f + px * 0.3f) + 4, gh = (int)ceilf(px * 1.5f) + 4;
            Acc r = {calloc((size_t)gw * (size_t)gh + 1, sizeof(float)), gw, gh};
            if (r.a) {
                outline(f, g, &r, sc, pen - (float)bx, (float)(y - by), 0);
                float sum = 0;
                for (int yy = 0; yy < gh; yy++)
                    for (int xx = 0; xx < gw; xx++) {
                        sum += r.a[(size_t)yy * (size_t)gw + (size_t)xx];
                        int dx = bx + xx, dy = by + yy;
                        if (dx >= 0 && dy >= 0 && dx < w && dy < h) font_blend(img + ((size_t)dy * (size_t)w + (size_t)dx) * 4, fabsf(sum), argb);
                    }
                free(r.a);
            }
        }
        pen += (float)advance(f, g) * sc + track;
    }
    return (int)ceilf(pen - x);
}
