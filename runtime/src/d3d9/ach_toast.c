/* The achievement toast, as the Station-Z visual guide draws it (GUIA-VISUAL-CONQUISTAS.md): a see-through card at
 * the top centre (the guide's centred option), up to 3 stacked, then one compact "+N achievements unlocked", and the
 * 100% one in gold. On Android the app draws it instead, at the screen's resolution (android_ach.c, AchToastView).
 *
 * What it does: steam_stats.c calls ach_toast_push at the game's StoreStats (one call per new unlock, the one that
 * completes 100% flagged gold). Each toast gets a slot in the stack: it enters 500 ms after the one above it, lives
 * 4640 ms (USF_REDUCED_MOTION=1: 4400) and the ones below move up when it is gone. From the fourth visible one on,
 * the rest go into a single compact card (N counts them); the gold one takes the compact card's place. Its picture
 * (ach_card.c) is drawn on the CPU when it is due, at s = 1.3 x screen height / 720 (the user wanted it bigger than the
 * guide's measure: 819 px wide at 1080 lines), pixel for pixel, into one managed A8R8G8B8 texture.
 * Before each Present, dxb_toast_draw draws every visible toast onto the back buffer as three textured quads (card,
 * icon, time bar) in one DrawPrimitiveUP, premultiplied alpha blending, fixed-function pipeline. The game's states
 * are kept by a state block recorded once with exactly the states we set (Capture before, Apply after) plus the
 * render targets and depth buffer, saved and put back by hand (state blocks do not hold them).
 * The timeline (ms): 0 slides 24 px down into place while fading in (the guide's centred entry), 320 ms, cubic-bezier(0.2, 0.9, 0.3, 1.2);
 * 120 the icon grows from 60% to 100% in 420 ms, cubic-bezier(0.3, 1.6, 0.5, 1.0); 320 the bar shrinks from full
 * to nothing in 4000 ms, linear; 4400 rises 8 px and fades out in 240 ms, ease-in; 4640 gone. Reduced motion: no
 * slide and no pop, 200 ms fades. The clock is the wall clock: a paused game does not hold it.
 * Switches: (no footer: see footer_mode),
 * USF_REDUCED_MOTION=1, USF_ACH_TOAST=runtime (Android: this toast, not the app's); the language follows the achievements' (USF_ACH_LANG / the system's): pt, es, else en.
 * The first toast drawn is the runtime event "toast", so captures can count from it (USF_SHOT="toast+24,toast+150").
 * Cost: one atomic read per frame when no toast is shown; while one is, ~40 state calls and one draw per frame.
 * What it does not do: the guide's blur of the picture behind the card (its no-blur fallback: 88% glass), sound,
 * vibration, the top-right position.
 */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ach_card.h"
#include "dxvk_bridge.h"
#include "../ach.h"

uint32_t usf_ms(void);
int usf_app_toast(const char *title, const char *desc, const char *icon, int gold, int lang);   /* android_ach.c */

#define NSLOT 8
#define STAGGER 500u

typedef struct {
    CardSpec spec;
    uint32_t start, gen;       /* when it enters (usf_ms); bumped when spec changes */
    /* the draw thread's */
    uint32_t tex_gen;
    float tex_s;
    void *tex;
    CardPic pic;
    float y;                   /* where it is drawn (moves up when one above it leaves) */
    int placed;
} Slot;

static Slot slots[NSLOT];
static int nslot;
static atomic_int busy;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

static int reduced(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("USF_REDUCED_MOTION"); v = e && *e && *e != '0'; }
    return v;
}
static uint32_t life(void) { return reduced() ? 4400u : 4640u; }
/* no footer: the user wants only the achievement itself on the card (the Station-Z "saved in the cloud" / "only on
 * this phone" line of the guide is left out; ach_card.c can still draw it) */
static int footer_mode(void) { return FOOT_NONE; }
static int lang(void) {
    int l = ach_lang();
    return ach_lang_is_pt() ? LANG_PT : (l == 5 || l == 15) ? LANG_ES : LANG_EN;   /* spanish, latam */
}

/* ---- the stack (any thread) ---- */
void ach_toast_push(const char *title, const char *desc, const char *icon_ppm, int gold) {
    if (usf_app_toast(title, desc, icon_ppm, gold, lang())) { usf_input_event("toast"); return; }   /* Android: the app's */
    pthread_mutex_lock(&mu);
    uint32_t now = usf_ms(), last = 0;
    int normal = 0, compact = -1, live = 0;
    for (int i = 0; i < nslot; i++) {                     /* the visible (or waiting) ones */
        Slot *t = &slots[i];
        if ((int32_t)(now - t->start) >= (int32_t)life()) continue;
        live++;
        if (t->spec.compact) compact = i;
        else if (!t->spec.gold) normal++;
        if (!last || (int32_t)(t->start - last) > 0) last = t->start;
    }
    uint32_t start = live && (int32_t)(last + STAGGER - now) > 0 ? last + STAGGER : now;
    Slot *t = NULL;
    const char *how = "card";
    if (gold && compact >= 0) { t = &slots[compact]; start = t->start; how = "gold card in the compact one's place"; }
    else if (!gold && (normal >= 3 || compact >= 0)) {    /* the fourth on: the compact card */
        how = "into the compact card";
        if (compact >= 0) { slots[compact].spec.n++; slots[compact].gen++; start = slots[compact].start; }
        else if (nslot < NSLOT) {
            t = &slots[nslot++];
            memset(t, 0, sizeof *t);
            t->spec.compact = 1;
            t->spec.n = 1;
            t->spec.lang = lang();
            t->start = start;
            t->gen = 1;
            t = NULL;
        }
    } else if (nslot < NSLOT) {
        t = &slots[nslot++];
        memset(t, 0, sizeof *t);
        t->start = start;
    }
    if (t) {
        CardSpec *c = &t->spec;
        c->compact = 0;
        c->gold = gold;
        c->footer = footer_mode();
        c->lang = lang();
        snprintf(c->title, sizeof c->title, "%s", title ? title : "");
        snprintf(c->desc, sizeof c->desc, "%s", desc ? desc : "");
        snprintf(c->icon, sizeof c->icon, "%s", icon_ppm ? icon_ppm : "");
        t->gen++;
    }
    atomic_store(&busy, 1);
    pthread_mutex_unlock(&mu);
    fprintf(stderr, "usf: toast at %u ms, %s%s entering at %u: %s\n", now, gold ? "gold " : "", how, start, title ? title : "");
}

/* ---- the timeline ---- */
static float bezier(float x1, float y1, float x2, float y2, float x) {   /* CSS cubic-bezier: y at time x */
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    float lo = 0, hi = 1, t = x;
    for (int i = 0; i < 24; i++) {
        t = (lo + hi) / 2;
        float u = 1 - t, bx = 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t;
        if (bx < x) lo = t; else hi = t;
    }
    float u = 1 - t;
    return 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t;
}
typedef struct { float alpha, dy, icon, bar; } Pose;
static Pose pose(uint32_t ms) {
    float t = (float)ms;
    Pose p = {1, 0, 1, 1};
    if (reduced()) {
        p.alpha = t < 200 ? t / 200 : t > 4200 ? 1 - (t - 4200) / 200 : 1;
        p.bar = t < 200 ? 1 : 1 - (t - 200) / 4000;
    } else {
        if (t < 320) {
            float e = bezier(0.2f, 0.9f, 0.3f, 1.2f, t / 320);
            p.dy = -24 * (1 - e);
            p.alpha = e;
        }
        p.icon = t < 120 ? 0.6f : 0.6f + 0.4f * bezier(0.3f, 1.6f, 0.5f, 1.0f, (t - 120) / 420);
        p.bar = t < 320 ? 1 : 1 - (t - 320) / 4000;
        if (t >= 4400) {
            float e = bezier(0.42f, 0, 1, 1, (t - 4400) / 240);   /* ease-in */
            p.dy = -8 * e;
            p.alpha = 1 - e;
        }
    }
    p.alpha = p.alpha < 0 ? 0 : p.alpha > 1 ? 1 : p.alpha;
    p.bar = p.bar < 0 ? 0 : p.bar > 1 ? 1 : p.bar;
    return p;
}

/* ---- drawing (before Present) ---- */
#define CALL(o, slot, ...) dxb_method(o, slot)(o, __VA_ARGS__)
#define U(p) ((uint64_t)(uintptr_t)(p))
typedef struct { float x, y, z, rhw; uint32_t col; float u, v; } Vtx;

static void set_states(void *dev, void *tex, int bw, int bh) {
    static const uint32_t rs[][2] = {
        {7, 0}, {8, 3}, {9, 2}, {14, 0}, {15, 0}, {19, 2}, {20, 6}, {22, 1}, {27, 1}, {28, 0}, {29, 0}, {52, 0},
        {137, 0}, {152, 0}, {156, 0}, {168, 0xF}, {171, 1}, {174, 0}, {194, 0}, {206, 0},
    };   /* Z off, solid, Gouraud, no Z write, no alpha test, ONE / INVSRCALPHA, no cull, blend on, no fog / specular /
            stencil / lighting / clip planes / point sprites, RGBA writes, ADD, no scissor / sRGB write / separate alpha */
    static const uint32_t ts[][3] = {
        {0, 1, 4}, {0, 2, 2}, {0, 3, 0}, {0, 4, 4}, {0, 5, 2}, {0, 6, 0}, {0, 11, 0}, {0, 24, 0}, {1, 1, 1}, {1, 4, 1},
    };   /* stage 0: texture x diffuse (colour and alpha), coordinates 0, no transform; stage 1 off */
    static const uint32_t ss[][2] = {{1, 3}, {2, 3}, {5, 2}, {6, 2}, {7, 0}, {11, 0}};   /* clamp, linear, no mips */
    for (size_t i = 0; i < sizeof rs / sizeof rs[0]; i++) CALL(dev, 57, rs[i][0], rs[i][1], 0, 0, 0, 0, 0, 0, 0, 0, 0);
    for (size_t i = 0; i < sizeof ts / sizeof ts[0]; i++) CALL(dev, 67, ts[i][0], ts[i][1], ts[i][2], 0, 0, 0, 0, 0, 0, 0, 0);
    for (size_t i = 0; i < sizeof ss / sizeof ss[0]; i++) CALL(dev, 69, 0, ss[i][0], ss[i][1], 0, 0, 0, 0, 0, 0, 0, 0);
    struct { uint32_t x, y, w, h; float zn, zf; } vp = {0, 0, (uint32_t)bw, (uint32_t)bh, 0, 1};
    int32_t sc[4] = {0, 0, bw, bh};
    CALL(dev, 47, U(&vp), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                 /* SetViewport */
    CALL(dev, 75, U(sc), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                  /* SetScissorRect */
    CALL(dev, 92, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                      /* SetVertexShader(NULL) */
    CALL(dev, 107, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                     /* SetPixelShader(NULL) */
    CALL(dev, 89, 0x144, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                  /* SetFVF(XYZRHW | DIFFUSE | TEX1) */
    CALL(dev, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);                     /* SetStreamSource(0, NULL): UP draws clear it */
    CALL(dev, 102, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0);                     /* SetStreamSourceFreq(0, 1) */
    CALL(dev, 65, 0, U(tex), 0, 0, 0, 0, 0, 0, 0, 0, 0);                 /* SetTexture(0) */
}
static void quad(Vtx *v, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t col) {
    x -= 0.5f; y -= 0.5f;                                 /* D3D9: pixel centres at whole coordinates */
    Vtx a = {x, y, 0, 1, col, u0, v0}, b = {x + w, y, 0, 1, col, u1, v0}, c = {x, y + h, 0, 1, col, u0, v1},
        d = {x + w, y + h, 0, 1, col, u1, v1};
    v[0] = a; v[1] = b; v[2] = c; v[3] = c; v[4] = b; v[5] = d;
}
static void release(void *o) { if (o) dxb_method(o, 2)(o, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); }

/* the card's picture into its texture (when due, or after its text changed or the screen's height did) */
static int make_texture(void *dev, Slot *t, float s) {
    if (t->tex && t->tex_gen == t->gen && t->tex_s == s) return 1;
    release(t->tex);
    t->tex = NULL;
    ach_card_free(&t->pic);
    t->tex_gen = t->gen;
    t->tex_s = s;
    if (!ach_card_render(&t->spec, s, &t->pic)) return 0;
    /* CreateTexture(w, h, 1 level, no usage, A8R8G8B8, MANAGED: survives a device Reset) */
    if ((int32_t)CALL(dev, 23, (uint64_t)t->pic.w, (uint64_t)t->pic.h, 1, 0, 21, 1, U(&t->tex), 0, 0, 0, 0) < 0) {
        t->tex = NULL;
        return 0;
    }
    struct { int32_t pitch; int32_t pad; uint8_t *bits; } lr = {0};
    if ((int32_t)CALL(t->tex, 19, 0, U(&lr), 0, 0, 0, 0, 0, 0, 0, 0, 0) >= 0) {   /* LockRect(level 0) */
        for (int y = 0; y < t->pic.h; y++)
            memcpy(lr.bits + (size_t)y * (uint32_t)lr.pitch, t->pic.px + (size_t)y * (size_t)t->pic.w * 4, (size_t)t->pic.w * 4);
        CALL(t->tex, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    }
    return 1;
}

void dxb_toast_draw(void *dev, void *chain) {
    static void *sb;                                      /* the state block of what we touch */
    if (!dev || !atomic_load_explicit(&busy, memory_order_relaxed)) return;
    pthread_mutex_lock(&mu);
    uint32_t now = usf_ms();
    for (int i = 0; i < nslot;) {                         /* the finished ones go */
        Slot *t = &slots[i];
        if ((int32_t)(now - t->start) >= (int32_t)life()) {
            release(t->tex);
            ach_card_free(&t->pic);
            memmove(t, t + 1, sizeof(Slot) * (size_t)(nslot - i - 1));
            nslot--;
        } else i++;
    }
    if (!nslot) {
        release(sb);
        sb = NULL;
        atomic_store(&busy, 0);
        pthread_mutex_unlock(&mu);
        return;
    }
    void *bb = NULL;
    if (chain ? (int32_t)CALL(chain, 5, 0, 0, U(&bb), 0, 0, 0, 0, 0, 0, 0, 0) < 0
              : (int32_t)CALL(dev, 18, 0, 0, 0, U(&bb), 0, 0, 0, 0, 0, 0, 0) < 0)
        bb = NULL;
    if (!bb) { pthread_mutex_unlock(&mu); return; }
    uint32_t desc[8];
    CALL(bb, 12, U(desc), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    int bw = (int)desc[6], bh = (int)desc[7];
    float s = 1.3f * (float)bh / 720.0f;
    Vtx v[NSLOT * 18];
    int nv[NSLOT] = {0};
    float top = roundf((float)bh * 0.035f), y = top;
    for (int i = 0; i < nslot; i++) {                     /* the stack, top down */
        Slot *t = &slots[i];
        int32_t el = (int32_t)(now - t->start);
        if (el < 0 || !make_texture(dev, t, s)) continue;
        usf_input_event("toast");                         /* tests: USF_SHOT="toast+24" (the first one, frames) */
        const CardPic *c = &t->pic;
        if (!t->placed || reduced()) t->y = y;            /* moves up smoothly when one above it has gone */
        else t->y += (y - t->y) * 0.25f;
        t->placed = 1;
        Pose p = pose((uint32_t)el);
        uint32_t a8 = (uint32_t)lroundf(p.alpha * 255), col = a8 << 24 | a8 << 16 | a8 << 8 | a8;   /* premultiplied fade */
        float cx = roundf(((float)bw - (float)c->cw) / 2), cy = roundf(t->y + p.dy * s), W = (float)c->w, H = (float)c->h;
        Vtx *q = v + i * 18;
        quad(q, cx - (float)c->mx, cy - (float)c->my, (float)c->rw, (float)c->rh, 0, 0, (float)c->rw / W, (float)c->rh / H, col);
        float isz = (float)c->isz * p.icon;
        quad(q + 6, cx + c->icx - isz / 2, cy + c->icy - isz / 2, isz, isz, 0, (float)c->iy / H, (float)c->isz / W,
             (float)(c->iy + c->isz) / H, col);
        float bwid = (float)c->cw * p.bar;
        quad(q + 12, cx, cy + (float)(c->ch - c->bh), bwid, (float)c->bh, 0, (float)c->by / H, bwid / W,
             (float)(c->by + c->bh) / H, col);
        nv[i] = p.bar > 0 ? 18 : 12;
        y += (float)c->ch + roundf(10 * s);
    }
    if (!sb) {                                            /* record the states we set, once */
        CALL(dev, 60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        set_states(dev, NULL, bw, bh);
        if ((int32_t)CALL(dev, 61, U(&sb), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) < 0) sb = NULL;
    }
    if (sb) {
        CALL(sb, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);     /* Capture: the game's values of them */
        void *rt[4] = {0}, *ds = NULL;
        for (int k = 0; k < 4; k++) CALL(dev, 38, (uint64_t)k, U(&rt[k]), 0, 0, 0, 0, 0, 0, 0, 0, 0);
        CALL(dev, 40, U(&ds), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        CALL(dev, 37, 0, U(bb), 0, 0, 0, 0, 0, 0, 0, 0, 0);
        for (int k = 1; k < 4; k++) if (rt[k]) CALL(dev, 37, (uint64_t)k, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        CALL(dev, 39, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        int scene = (int32_t)CALL(dev, 41, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) >= 0;   /* BeginScene (unless inside one) */
        set_states(dev, NULL, bw, bh);
        for (int i = 0; i < nslot; i++) {
            if (!nv[i]) continue;
            CALL(dev, 65, 0, U(slots[i].tex), 0, 0, 0, 0, 0, 0, 0, 0, 0);
            CALL(dev, 83, 4, (uint64_t)(nv[i] / 3), U(v + i * 18), sizeof(Vtx), 0, 0, 0, 0, 0, 0, 0);   /* DrawPrimitiveUP */
        }
        if (scene) CALL(dev, 42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        for (int k = 0; k < 4; k++)
            if (rt[k]) CALL(dev, 37, (uint64_t)k, U(rt[k]), 0, 0, 0, 0, 0, 0, 0, 0, 0);
        CALL(dev, 39, U(ds), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        for (int k = 0; k < 4; k++) release(rt[k]);
        release(ds);
        CALL(sb, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);     /* Apply: the game's values back */
    }
    release(bb);
    pthread_mutex_unlock(&mu);
}
