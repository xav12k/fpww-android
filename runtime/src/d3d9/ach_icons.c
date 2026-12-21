/* The toast's line icons: Lucide's trophy, cloud and smartphone (ISC licence), stroked from their SVG paths.
 *
 * What it does: the paths of the Station-Z visual guide (GUIA-VISUAL-CONQUISTAS.md, section 5) are parsed (M L H V C
 * A Z, absolute and relative, numbers written together like "0 .55-.47"), flattened into short lines (cubic curves
 * in 16 steps, arcs converted from SVG's endpoint form to a centre and swept in steps of ~10 degrees) and stroked:
 * each pixel's distance to the nearest line gives its coverage (width 2 in the 24 x 24 box, round caps and joins,
 * antialiased over one pixel). Drawn once per toast into its CPU picture, at the size the card needs.
 * What it does not do: other SVG commands (S Q T), fills.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ach_card.h"
#include "font.h"

#define MAXPTS 512

typedef struct { float x[MAXPTS], y[MAXPTS]; uint8_t brk[MAXPTS]; int n; } Poly;   /* brk: starts a new line */

static void put(Poly *p, float x, float y, int brk) {
    if (p->n >= MAXPTS) return;
    p->x[p->n] = x; p->y[p->n] = y; p->brk[p->n] = (uint8_t)brk;
    p->n++;
}
static int num(const char **s, float *v) {                /* one SVG number; separators are spaces and commas */
    while (**s == ' ' || **s == ',') (*s)++;
    char *e;
    *v = strtof(*s, &e);
    if (e == *s) return 0;
    *s = e;
    return 1;
}
static void arc(Poly *p, float x1, float y1, float rx, float ry, int large, int sweep, float x2, float y2) {
    /* SVG 1.1 F.6.5 (the paths have no rotation) */
    float dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
    rx = fabsf(rx); ry = fabsf(ry);
    float lam = dx * dx / (rx * rx) + dy * dy / (ry * ry);
    if (lam > 1) { rx *= sqrtf(lam); ry *= sqrtf(lam); }
    float num_ = rx * rx * ry * ry - rx * rx * dy * dy - ry * ry * dx * dx, den = rx * rx * dy * dy + ry * ry * dx * dx;
    float k = den > 0 ? sqrtf(fmaxf(0, num_ / den)) : 0;
    if (large == sweep) k = -k;
    float cx = k * rx * dy / ry + (x1 + x2) / 2, cy = -k * ry * dx / rx + (y1 + y2) / 2;
    float t1 = atan2f((y1 - cy) / ry, (x1 - cx) / rx), t2 = atan2f((y2 - cy) / ry, (x2 - cx) / rx), dt = t2 - t1;
    if (sweep && dt < 0) dt += 2 * (float)M_PI;
    if (!sweep && dt > 0) dt -= 2 * (float)M_PI;
    int n = 1 + (int)(fabsf(dt) / 0.17f);
    for (int i = 1; i <= n; i++) {
        float t = t1 + dt * (float)i / (float)n;
        put(p, cx + rx * cosf(t), cy + ry * sinf(t), 0);
    }
}
static void parse(Poly *p, const char *s) {
    float cx = 0, cy = 0, sx = 0, sy = 0, v[7];
    char cmd = 0;
    while (*s) {
        while (*s == ' ' || *s == ',') s++;
        if (!*s) break;
        if (strchr("MmLlHhVvCcAaZz", *s)) cmd = *s++;
        int rel = cmd >= 'a';
        switch (cmd | 0x20) {
        case 'm': case 'l':
            if (!num(&s, &v[0]) || !num(&s, &v[1])) return;
            cx = rel ? cx + v[0] : v[0]; cy = rel ? cy + v[1] : v[1];
            put(p, cx, cy, (cmd | 0x20) == 'm');
            if ((cmd | 0x20) == 'm') { sx = cx; sy = cy; cmd = rel ? 'l' : 'L'; }
            break;
        case 'h': if (!num(&s, &v[0])) return; cx = rel ? cx + v[0] : v[0]; put(p, cx, cy, 0); break;
        case 'v': if (!num(&s, &v[0])) return; cy = rel ? cy + v[0] : v[0]; put(p, cx, cy, 0); break;
        case 'c': {
            for (int i = 0; i < 6; i++) if (!num(&s, &v[i])) return;
            float ox = rel ? cx : 0, oy = rel ? cy : 0;
            float x1 = ox + v[0], y1 = oy + v[1], x2 = ox + v[2], y2 = oy + v[3], x3 = ox + v[4], y3 = oy + v[5];
            for (int i = 1; i <= 16; i++) {
                float t = (float)i / 16, u = 1 - t;
                put(p, u * u * u * cx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
                    u * u * u * cy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3, 0);
            }
            cx = x3; cy = y3;
            break;
        }
        case 'a': {
            for (int i = 0; i < 7; i++) if (!num(&s, &v[i])) return;
            float x2 = rel ? cx + v[5] : v[5], y2 = rel ? cy + v[6] : v[6];
            arc(p, cx, cy, v[0], v[1], v[3] != 0, v[4] != 0, x2, y2);
            cx = x2; cy = y2;
            break;
        }
        case 'z': put(p, sx, sy, 0); cx = sx; cy = sy; cmd = 0; break;
        default: return;
        }
    }
}

static const char *const k_paths[] = {
    /* ICON_TROPHY */
    "M6 9H4.5a2.5 2.5 0 0 1 0-5H6 M18 9h1.5a2.5 2.5 0 0 0 0-5H18 M4 22h16 "
    "M10 14.66V17c0 .55-.47.98-.97 1.21C7.85 18.75 7 20.24 7 22 "
    "M14 14.66V17c0 .55.47.98.97 1.21C16.15 18.75 17 20.24 17 22 M18 2H6v7a6 6 0 0 0 12 0V2Z",
    /* ICON_CLOUD */
    "M17.5 19H9a7 7 0 1 1 6.71-9h1.79a4.5 4.5 0 1 1 0 9Z",
    /* ICON_PHONE: the rectangle 14 x 20 at (5, 2), radius 2, and the dot */
    "M7 2h10a2 2 0 0 1 2 2v16a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2Z M12 18h.01",
};

static float seg_dist2(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay, l = vx * vx + vy * vy;
    float t = l > 0 ? (wx * vx + wy * vy) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float dx = wx - t * vx, dy = wy - t * vy;
    return dx * dx + dy * dy;
}

void ach_icon_draw(int which, uint8_t *img, int w, int h, float x, float y, float size, uint32_t argb) {
    static Poly poly[3];
    static int parsed[3];
    if (which < 0 || which > 2) return;
    if (!parsed[which]) { parse(&poly[which], k_paths[which]); parsed[which] = 1; }
    const Poly *p = &poly[which];
    float k = size / 24.0f, half = 1.0f * k;              /* stroke 2 in the 24 box */
    int x0 = (int)floorf(x) - 1, y0 = (int)floorf(y) - 1, x1 = (int)ceilf(x + size) + 1, y1 = (int)ceilf(y + size) + 1;
    for (int py = y0 < 0 ? 0 : y0; py < y1 && py < h; py++)
        for (int px = x0 < 0 ? 0 : x0; px < x1 && px < w; px++) {
            float ux = ((float)px + 0.5f - x) / k, uy = ((float)py + 0.5f - y) / k, best = 1e9f;
            for (int i = 1; i < p->n; i++)
                if (!p->brk[i]) {
                    float d = seg_dist2(ux, uy, p->x[i - 1], p->y[i - 1], p->x[i], p->y[i]);
                    if (d < best) best = d;
                }
            float cov = half + 0.5f - sqrtf(best) * k;
            if (cov > 0) font_blend(img + ((size_t)py * (size_t)w + (size_t)px) * 4, cov, argb);
        }
}
