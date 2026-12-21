/* The achievement toast's card on the CPU, in the look of the Station-Z visual guide (see ach_card.h).
 *
 * What it does: lays out and draws, at the screen's scale s = height / 720 (every measure of the guide times s,
 * rounded), one picture with three regions: (1) the card with its shadow: glass #0E0A14 at 88% (the guide's no-blur
 * fallback: a real blur of the game's picture would need extra passes through the DXVK bridge every frame), 1 px
 * edge in white at 12% (gold at 55% for the 100% one), radius 14, shadow 10 down, blur 30 (three box blurs), black at
 * 45%, kept outside the card like CSS's box-shadow; the label with its 7 px dot, the title (17/600, one line, "…"),
 * the description (13/400 at 72%, two lines, "…") and the footer (cloud or phone icon + text, 11/400 at 72%);
 * (2) the 64 px icon (the image cropped to cover, radius 10, or Lucide's trophy on #2A1F33), no ring (the user's choice; the guide has a 2 px one)
 * 3 px out (radius 12 at the stroke's middle); (3) the 3 px time bar, cut by the card's rounded corners. The compact
 * card is "+N achievements unlocked" (14/600) beside a 36 px trophy box (radius 8, no ring), padding 8 and 14.
 * Fonts: Poppins Regular and SemiBold (SIL OFL) from runtime/assets/fonts (USF_FONT_DIR, next to the binary, the
 * repository, or the APK's assets/fonts on Android), else the built-in font. Line heights: the guide's 1.25 (title)
 * and 1.35 (description); the label and footer use Poppins' own 1.4, which gives the guide's ~100 and ~118 heights.
 * What it does not do: kerning (font.c has none), right-to-left text.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "ach_card.h"
#include "font.h"

#define PURPLE 0xFFC000C0u             /* the logo's purple: dot, ring, bar only */
#define GOLD 0xFFF2C14Eu               /* the 100% one: dot, ring, bar, and its edge at 55% */
#define GLASS 0xE00E0A14u              /* 88% */
#define ICONBG 0xFF2A1F33u
#define WHITE 0xFFFFFFFFu
#define WHITE72 0xB8FFFFFFu
#define EDGE 0x1FFFFFFFu               /* 12% */
#define GOLDEDGE 0x8CF2C14Eu           /* 55% */
#define ELLIPSIS "\xE2\x80\xA6"

static const char *const k_text[3][4] = {   /* label, label 100%, footer with plan, footer without */
    {"CONQUISTA DESBLOQUEADA", "TODAS AS CONQUISTAS \xC2\xB7 100%", "Salva na nuvem do Station-Z", "S\xC3\xB3 neste celular"},
    {"ACHIEVEMENT UNLOCKED", "ALL ACHIEVEMENTS \xC2\xB7 100%", "Saved to the Station-Z cloud", "Only on this phone"},
    {"LOGRO DESBLOQUEADO", "TODOS LOS LOGROS \xC2\xB7 100%", "Guardado en la nube de Station-Z", "Solo en este tel\xC3\xA9" "fono"},
};

/* ---- fonts ---- */
static Font *f400, *f600;
static void load_fonts(void) {
    static int done;
    if (done) return;
    done = 1;
    char dirs[5][1100] = {{0}};
    const char *env = getenv("USF_FONT_DIR"), *base = SDL_GetBasePath();
    if (env) snprintf(dirs[0], sizeof dirs[0], "%s/", env);
    if (base) {
        snprintf(dirs[1], sizeof dirs[1], "%sfonts/", base);                        /* beside the binary */
        snprintf(dirs[2], sizeof dirs[2], "%s../../runtime/assets/fonts/", base);   /* private/build/usfiv */
    }
    snprintf(dirs[3], sizeof dirs[3], "runtime/assets/fonts/");                      /* run from the repository */
    snprintf(dirs[4], sizeof dirs[4], "fonts/");                                     /* Android: the APK's assets */
    for (int i = 0; i < 5 && !f400; i++) {
        if (!dirs[i][0]) continue;
        char p[1200];
        snprintf(p, sizeof p, "%sPoppins-Regular.ttf", dirs[i]);
        f400 = font_load(p);
        snprintf(p, sizeof p, "%sPoppins-SemiBold.ttf", dirs[i]);
        f600 = font_load(p);
        if (f400) fprintf(stderr, "usf: toast: Poppins from %s\n", dirs[i]);
    }
    if (!f600) f600 = f400;
    if (!f400) fprintf(stderr, "usf: toast: no Poppins (runtime/assets/fonts): the built-in font\n");
}
static int baseline(const Font *f, float top, float lh, float size) {   /* CSS: the glyph box centred in the line */
    float a, d;
    font_vmetrics(f, &a, &d);
    return (int)lroundf(top + (lh - (a + d) * size) / 2 + a * size);
}
static int measure(const Font *f, const char *s, float size, float track) {
    return font_draw_ex(f, s, size, track, NULL, 0, 0, 0, 0, 0);
}
static size_t utf8_back(const char *s, size_t n) {        /* the start of the character before byte n */
    while (n > 0 && ((uint8_t)s[--n] & 0xC0) == 0x80) {}
    return n;
}
/* `s` cut to `maxw` with "…" when it does not fit (always ending in "…" when `force`) */
static void fit(const Font *f, float size, const char *s, int maxw, int force, char *out, size_t cap) {
    snprintf(out, cap, "%s", s);
    if (!force && measure(f, out, size, 0) <= maxw) return;
    size_t n = strlen(out);
    for (;;) {
        while (n > 0 && out[n - 1] == ' ') n--;
        char tmp[600];
        snprintf(tmp, sizeof tmp, "%.*s" ELLIPSIS, (int)n, s);
        if (n == 0 || measure(f, tmp, size, 0) <= maxw) { snprintf(out, cap, "%s", tmp); return; }
        n = utf8_back(s, n);
    }
}
/* the description in at most two lines: words while they fit, the rest of line 2 cut with "…" */
static int wrap2(const Font *f, float size, const char *s, int maxw, char l[2][600]) {
    l[0][0] = l[1][0] = 0;
    while (*s == ' ') s++;
    if (!*s) return 0;
    size_t len = strlen(s), cut = 0;
    for (size_t i = 0; i <= len; i++) {                   /* the longest run of whole words that fits */
        if (s[i] != ' ' && s[i]) continue;
        char tmp[600];
        snprintf(tmp, sizeof tmp, "%.*s", (int)i, s);
        if (measure(f, tmp, size, 0) > maxw) break;
        cut = i;
        if (!s[i]) break;
    }
    if (cut == len) { snprintf(l[0], 600, "%s", s); return 1; }
    if (cut == 0) {                                       /* one word wider than the line: by characters */
        cut = len;
        char tmp[600];
        do { cut = utf8_back(s, cut); snprintf(tmp, sizeof tmp, "%.*s", (int)cut, s); } while (cut > 1 && measure(f, tmp, size, 0) > maxw);
    }
    snprintf(l[0], 600, "%.*s", (int)cut, s);
    s += cut;
    while (*s == ' ') s++;
    fit(f, size, s, maxw, 0, l[1], 600);
    return l[1][0] ? 2 : 1;
}

/* ---- shapes ---- */
static float rbox(float px, float py, float x, float y, float w, float h, float r) {   /* signed distance, rounded box */
    float qx = fabsf(px - (x + w / 2)) - (w / 2 - r), qy = fabsf(py - (y + h / 2)) - (h / 2 - r);
    float ox = fmaxf(qx, 0), oy = fmaxf(qy, 0);
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - r;
}
static float cov(float d) { d = 0.5f - d; return d < 0 ? 0 : d > 1 ? 1 : d; }
/* a filled rounded box (t = 0) or its inner stroke of thickness t, colour at coverage */
static void draw_rbox(uint8_t *img, int w, int h, float x, float y, float bw, float bh, float r, float t, uint32_t argb) {
    for (int py = (int)floorf(y) - 1; py <= (int)ceilf(y + bh); py++)
        for (int px = (int)floorf(x) - 1; px <= (int)ceilf(x + bw); px++) {
            if (px < 0 || py < 0 || px >= w || py >= h) continue;
            float d = rbox((float)px + 0.5f, (float)py + 0.5f, x, y, bw, bh, r), c = cov(d);
            if (t > 0) c -= cov(d + t);
            if (c > 0) font_blend(img + ((size_t)py * (size_t)w + (size_t)px) * 4, c, argb);
        }
}
static void box_blur(float *a, int w, int h, int r, int horiz) {   /* one pass, zero outside */
    int n = horiz ? w : h, lines = horiz ? h : w;
    float *tmp = malloc(sizeof(float) * (size_t)n);
    if (!tmp) return;
    for (int l = 0; l < lines; l++) {
        float *p = horiz ? a + (size_t)l * (size_t)w : a + l;
        size_t st = horiz ? 1 : (size_t)w;
        float sum = 0;
        for (int i = 0; i <= r && i < n; i++) sum += p[(size_t)i * st];
        for (int i = 0; i < n; i++) {
            tmp[i] = sum / (float)(2 * r + 1);
            if (i + r + 1 < n) sum += p[(size_t)(i + r + 1) * st];
            if (i - r >= 0) sum -= p[(size_t)(i - r) * st];
        }
        for (int i = 0; i < n; i++) p[(size_t)i * st] = tmp[i];
    }
    free(tmp);
}

/* ---- the icon ---- */
static uint8_t *read_ppm(const char *path, int *w, int *h) {   /* binary P6, 8 bits -> RGB */
    FILE *f = path[0] ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    int mx = 0;
    uint8_t *rgb = NULL;
    if (fscanf(f, "P6 %d %d %d", w, h, &mx) == 3 && mx == 255 && *w > 0 && *h > 0 && *w <= 512 && *h <= 512 && fgetc(f) != EOF) {
        size_t n = (size_t)*w * (size_t)*h * 3;
        rgb = malloc(n);
        if (rgb && fread(rgb, 1, n, f) != n) { free(rgb); rgb = NULL; }
    }
    fclose(f);
    return rgb;
}
/* the image cropped to cover the box (x, y, b x b), bilinear, cut by radius r */
static void draw_image(uint8_t *img, int w, int h, const uint8_t *rgb, int iw, int ih, float x, float y, float b, float r) {
    float sc = fmaxf(b / (float)iw, b / (float)ih);
    for (int py = (int)floorf(y); py < (int)ceilf(y + b); py++)
        for (int px = (int)floorf(x); px < (int)ceilf(x + b); px++) {
            if (px < 0 || py < 0 || px >= w || py >= h) continue;
            float c = cov(rbox((float)px + 0.5f, (float)py + 0.5f, x, y, b, b, r));
            if (c <= 0) continue;
            float sx = ((float)px + 0.5f - x - b / 2) / sc + (float)iw / 2 - 0.5f;
            float sy = ((float)py + 0.5f - y - b / 2) / sc + (float)ih / 2 - 0.5f;
            int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
            float fx = sx - (float)x0, fy = sy - (float)y0, acc[3] = {0, 0, 0};
            for (int k = 0; k < 4; k++) {
                int xx = x0 + (k & 1), yy = y0 + (k >> 1);
                xx = xx < 0 ? 0 : xx >= iw ? iw - 1 : xx;
                yy = yy < 0 ? 0 : yy >= ih ? ih - 1 : yy;
                float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                for (int ch = 0; ch < 3; ch++) acc[ch] += (float)rgb[((size_t)yy * (size_t)iw + (size_t)xx) * 3 + (size_t)ch] * wgt;
            }
            uint32_t argb = 0xFF000000u | (uint32_t)(acc[0] + 0.5f) << 16 | (uint32_t)(acc[1] + 0.5f) << 8 | (uint32_t)(acc[2] + 0.5f);
            font_blend(img + ((size_t)py * (size_t)w + (size_t)px) * 4, c, argb);
        }
}

/* ---- the card ---- */
int ach_card_render(const CardSpec *c, float s, CardPic *o) {
    load_fonts();
    memset(o, 0, sizeof *o);
    int lang = c->lang >= 0 && c->lang <= 2 ? c->lang : LANG_EN;
    uint32_t accent = c->gold ? GOLD : PURPLE;
    char title[600] = "", desc[2][600], foot[80] = "", label[80], num[96];
    int ndesc = 0, cw, ch, tx = 0, tw = 0;
    float isz_f, icx;
    /* sizes */
    float lh_lab = 11 * 1.4f * s, lh_tit = 17 * 1.25f * s, lh_desc = 13 * 1.35f * s, lh_foot = 11 * 1.4f * s, content = 0;
    if (c->compact) {
        if (lang == LANG_PT) snprintf(num, sizeof num, c->n == 1 ? "+1 conquista desbloqueada" : "+%d conquistas desbloqueadas", c->n);
        else if (lang == LANG_ES) snprintf(num, sizeof num, c->n == 1 ? "+1 logro desbloqueado" : "+%d logros desbloqueados", c->n);
        else snprintf(num, sizeof num, c->n == 1 ? "+1 achievement unlocked" : "+%d achievements unlocked", c->n);
        isz_f = 36 * s;
        cw = (int)lroundf(14 * s + isz_f + 12 * s + (float)measure(f600, num, 14 * s, 0) + 14 * s);
        ch = (int)lroundf(52 * s);
        icx = 14 * s + isz_f / 2;
    } else {
        isz_f = 64 * s;
        cw = (int)lroundf(420 * s);
        tx = (int)lroundf(12 * s + isz_f + 14 * s);
        tw = cw - tx - (int)lroundf(16 * s);
        snprintf(label, sizeof label, "%s", k_text[lang][c->gold ? 1 : 0]);
        fit(f600, 17 * s, c->title, tw, 0, title, sizeof title);
        ndesc = wrap2(f400, 13 * s, c->desc, tw, desc);
        if (c->footer == FOOT_CLOUD || c->footer == FOOT_LOCAL) snprintf(foot, sizeof foot, "%s", k_text[lang][c->footer == FOOT_CLOUD ? 2 : 3]);
        content = lh_lab + 2 * s + lh_tit + (ndesc ? 2 * s + (float)ndesc * lh_desc : 0) + (foot[0] ? 4 * s + lh_foot : 0);
        ch = (int)lroundf(fmaxf(88 * s, 24 * s + content));
        icx = 12 * s + isz_f / 2;
    }
    /* the picture's regions */
    int mx = (int)lroundf(34 * s), my = (int)lroundf(24 * s), mb = (int)lroundf(44 * s);
    int rw = cw + 2 * mx, rh = my + ch + mb;
    int ring = 0, isz = (int)ceilf(isz_f + (ring ? 6 * s : 0)) + 2, bh = (int)lroundf(3 * s);
    if (bh < 1) bh = 1;
    int iy = rh + 2, by = iy + isz + 2, W = rw > isz ? rw : isz, H = by + bh + 1;
    uint8_t *img = calloc((size_t)W * (size_t)H, 4);
    float *sh = calloc((size_t)rw * (size_t)rh, sizeof(float));
    if (!img || !sh) { free(img); free(sh); return 0; }
    float R = 14 * s, off = 10 * s;
    /* shadow: the card's shape 10 down, blurred, outside the card only */
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++)
            sh[(size_t)y * (size_t)rw + (size_t)x] = cov(rbox((float)x + 0.5f, (float)y + 0.5f - off, (float)mx, (float)my, (float)cw, (float)ch, R));
    int br = (int)lroundf(15 * s);
    for (int k = 0; k < 3; k++) { box_blur(sh, rw, rh, br, 1); box_blur(sh, rw, rh, br, 0); }
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++) {
            float in = cov(rbox((float)x + 0.5f, (float)y + 0.5f, (float)mx, (float)my, (float)cw, (float)ch, R));
            float a = 0.45f * sh[(size_t)y * (size_t)rw + (size_t)x] * (1 - in);
            img[((size_t)y * (size_t)W + (size_t)x) * 4 + 3] = (uint8_t)(a * 255.0f + 0.5f);
        }
    free(sh);
    /* glass, edge */
    float ew = fmaxf(1.0f, roundf(s));
    draw_rbox(img, W, rh, (float)mx, (float)my, (float)cw, (float)ch, R, 0, GLASS);
    draw_rbox(img, W, rh, (float)mx, (float)my, (float)cw, (float)ch, R, ew, c->gold ? GOLDEDGE : EDGE);
    /* texts */
    float X = (float)mx, Y = (float)my;
    if (c->compact) {
        int bl = baseline(f600, Y + ((float)ch - 14 * 1.4f * s) / 2, 14 * 1.4f * s, 14 * s);
        font_draw(f600, num, 14 * s, img, W, rh, X + 14 * s + isz_f + 12 * s, bl, WHITE);
    } else {
        float top = Y + ((float)ch - content) / 2;
        float dot = 7 * s, ly = top + lh_lab / 2;
        draw_rbox(img, W, rh, X + (float)tx, ly - dot / 2, dot, dot, dot / 2, 0, accent);
        font_draw_ex(f600, label, 11 * s, 1.1f * s, img, W, rh, X + (float)tx + dot + 6 * s, baseline(f600, top, lh_lab, 11 * s), WHITE);
        top += lh_lab + 2 * s;
        font_draw(f600, title, 17 * s, img, W, rh, X + (float)tx, baseline(f600, top, lh_tit, 17 * s), WHITE);
        top += lh_tit;
        for (int i = 0; i < ndesc; i++) {
            top += i ? 0 : 2 * s;
            font_draw(f400, desc[i], 13 * s, img, W, rh, X + (float)tx, baseline(f400, top, lh_desc, 13 * s), WHITE72);
            top += lh_desc;
        }
        if (foot[0]) {
            top += 4 * s;
            float isq = 13 * s;
            ach_icon_draw(c->footer == FOOT_CLOUD ? ICON_CLOUD : ICON_PHONE, img, W, rh, X + (float)tx, top + (lh_foot - isq) / 2, isq, WHITE72);
            font_draw(f400, foot, 11 * s, img, W, rh, X + (float)tx + isq + 6 * s, baseline(f400, top, lh_foot, 11 * s), WHITE72);
        }
    }
    /* region 2: the icon */
    uint8_t *ir = img + (size_t)iy * (size_t)W * 4;
    float b = isz_f, ix = ((float)isz - b) / 2, iyf = ix, rad = (c->compact ? 8 : 10) * s;
    int iw = 0, ih = 0;
    uint8_t *rgb = c->compact ? NULL : read_ppm(c->icon, &iw, &ih);
    if (rgb) draw_image(ir, W, isz, rgb, iw, ih, ix, iyf, b, rad);
    else {
        float tr = (c->compact ? 18 : 30) * s;
        draw_rbox(ir, W, isz, ix, iyf, b, b, rad, 0, ICONBG);
        ach_icon_draw(ICON_TROPHY, ir, W, isz, ix + (b - tr) / 2, iyf + (b - tr) / 2, tr, WHITE);
    }
    free(rgb);
    if (ring) draw_rbox(ir, W, isz, ix - 3 * s, iyf - 3 * s, b + 6 * s, b + 6 * s, 13 * s, 2 * s, accent);
    /* region 3: the bar, cut by the card's corners */
    for (int j = 0; j < bh; j++)
        for (int x = 0; x < cw; x++) {
            float cv = cov(rbox((float)x + 0.5f, (float)(ch - bh + j) + 0.5f, 0, 0, (float)cw, (float)ch, R));
            if (cv > 0) font_blend(img + ((size_t)(by + j) * (size_t)W + (size_t)x) * 4, cv, accent);
        }
    *o = (CardPic){img, W, H, cw, ch, rw, rh, mx, my, iy, isz, icx, (float)ch / 2, by, bh};
    return 1;
}
void ach_card_free(CardPic *p) { free(p->px); p->px = NULL; }
