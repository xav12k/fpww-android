/* The DXVK bridge at Present (see dxvk_bridge.h): what the own renderer did at the end of a frame, done through DXVK.
 *
 * What it does: counts the frame, prints the runtime's statistics line every 2 s (and on Android the "[perf]" line
 * the app's FPS counter and Statistics read, log tag UsfPerf), gives the frame time to the Android performance hints
 * (android_perf.c), writes captures (USF_SHOT / USF_SHOT_MS / USF_SHOT_DIR: the back buffer as PPM), and draws the
 * DirectShow movie (movie.c, FFmpeg) over the back buffer before it is presented: the game plays its anime movies
 * through DirectShow, which draws into the window on Windows; here the newest picture goes into an off-screen DXVK
 * surface that StretchRect scales onto the back buffer, keeping its 16:9 shape (black bars on a wider screen).
 * On Android it also paces the presents itself, a safety net under the display's vsync and DXVK's limiter: a frame
 * is not let through sooner than 0.9 of 1/USF_FPS s after the previous one (default 60: 15 ms; USF_FPS=0 or
 * USF_NOVSYNC: off), the remainder slept with clock_nanosleep (no busy wait), so the game never runs past ~66 fps
 * (the user saw "past 60" after the old SDL-held pause). Not a strict 16.7 ms: on the 60 Hz mode the app asks for
 * (USF_DISPLAY_HZ, GameActivity) the vsync paces the frames, and a second strict clock beside it made frames miss
 * vblanks (S23: 55 fps, worst 23 ms with DXVK's limiter on top; 60.0 with the vsync alone); the bridge then turns
 * DXVK's limiter off (dxvk_bridge.c). On a panel left at another rate DXVK's limiter keeps the 60.
 * What it does not do: the GPU wait time (DXVK paces the frames itself: USF_FPS, default 60).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <errno.h>
#endif

#include "d3d9.h"
#include "dxvk_bridge.h"
#include "../movie.h"

/* milliseconds since the first call (the lock-rate check and USF_SHOT_MS) */
uint32_t usf_ms(void);
uint32_t usf_ms(void) {
    static struct timespec t0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!t0.tv_sec) t0 = t;
    return (uint32_t)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
}

/* ---- the movie over the back buffer ---- */
#define MOVIE_W 1920
#define MOVIE_H 1088
void dxb_movie_draw(void *dev, void *chain) {
    static void *surf;
    static uint8_t *pic;
    static int sw, sh, mw, mh;
    static unsigned seq;
    if (!dev) return;
    if (!movie_active()) { seq = 0; mw = 0; return; }
    if (!pic) pic = malloc((size_t)MOVIE_W * MOVIE_H * 4);
    int w, h;
    if (pic && movie_frame(pic, MOVIE_W, MOVIE_H, &w, &h, &seq) && w > 0 && h > 0) {
        if (surf && (w != sw || h != sh)) { dxb_method(surf, 2)(surf, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); surf = NULL; }
        if (!surf) {                                     /* CreateOffscreenPlainSurface(w, h, A8R8G8B8, DEFAULT, &s, NULL) */
            if ((int32_t)dxb_method(dev, 36)(dev, (uint64_t)w, (uint64_t)h, 21, 0, (uint64_t)(uintptr_t)&surf, 0, 0, 0, 0, 0, 0) < 0)
                surf = NULL;
            sw = w; sh = h;
        }
        struct { int32_t pitch; int32_t pad; uint8_t *bits; } lr = {0};
        if (surf && (int32_t)dxb_method(surf, 13)(surf, (uint64_t)(uintptr_t)&lr, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) >= 0) {
            for (int y = 0; y < h; y++) memcpy(lr.bits + (size_t)y * (uint32_t)lr.pitch, pic + (size_t)y * w * 4, (size_t)w * 4);
            dxb_method(surf, 14)(surf, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            mw = w; mh = h;
        }
    }
    if (!mw || !surf) return;
    void *bb = NULL;                                     /* the back buffer of what is presented */
    if (chain ? (int32_t)dxb_method(chain, 5)(chain, 0, 0, (uint64_t)(uintptr_t)&bb, 0, 0, 0, 0, 0, 0, 0, 0) < 0
              : (int32_t)dxb_method(dev, 18)(dev, 0, 0, 0, (uint64_t)(uintptr_t)&bb, 0, 0, 0, 0, 0, 0, 0) < 0)
        return;
    if (!bb) return;
    uint32_t desc[8];
    dxb_method(bb, 12)(bb, (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    int bw = (int)desc[6], bh = (int)desc[7], dw = bw, dh = (int)((int64_t)bw * mh / mw);
    if (dh > bh) { dh = bh; dw = (int)((int64_t)bh * mw / mh); }
    int32_t rect[4] = {(bw - dw) / 2, (bh - dh) / 2, (bw - dw) / 2 + dw, (bh - dh) / 2 + dh};
    dxb_method(dev, 35)(dev, (uint64_t)(uintptr_t)bb, 0, 0xFF000000u, 0, 0, 0, 0, 0, 0, 0, 0);          /* ColorFill black */
    dxb_method(dev, 34)(dev, (uint64_t)(uintptr_t)surf, 0, (uint64_t)(uintptr_t)bb, (uint64_t)(uintptr_t)rect,
                        2 /* D3DTEXF_LINEAR */, 0, 0, 0, 0, 0, 0);                                        /* StretchRect */
    dxb_method(bb, 2)(bb, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ---- captures: USF_SHOT="300,900" (frames) or USF_SHOT_MS="5000,9000" (ms), into USF_SHOT_DIR ---- */
static int want_shot(void) {
    extern int usf_shot_request;                         /* (USF_INPUT_CMD's SHOT: hle_xinput.c) */
    if (usf_shot_request) { usf_shot_request = 0; return 1; }
    const char *lm = getenv("USF_SHOT_MS");
    if (lm) {
        static uint32_t done;
        uint32_t now = usf_ms(), k = 0;
        for (const char *p = lm; *p; k++) {
            if (k == done && now >= (uint32_t)strtoul(p, NULL, 10)) { done++; return 1; }
            p = strchr(p, ',');
            if (!p) break;
            p++;
        }
        return 0;
    }
    return usf_frame_listed(getenv("USF_SHOT"), g_dev.frames);
}
/* USF_SCENE_HASH=frames (e.g. "battle+0-1500"): a hash of the screen's middle band (rows 35%..80%: fighters and
 * stage; not the HUD, whose "YOU" marker and names differ between the two players of an online match) is logged for
 * each listed frame, "usf: scene <frame> <hash>". Two instances in sync draw the same simulation frame to the same
 * pixels (same build, same GPU), so the same hashes keep appearing in both logs (tools/net_sync_check.py). */
static void scene_hash(const uint8_t *bits, int32_t pitch, uint32_t w, uint32_t h) {
    uint64_t x = 1469598103934665603ull;
    for (uint32_t y = h * 35 / 100; y < h * 80 / 100; y++) {
        const uint8_t *s = bits + (size_t)y * (uint32_t)pitch;
        for (uint32_t i = 0; i < 4 * w; i += 4) x = (x ^ (s[i] | s[i + 1] << 8 | (uint32_t)s[i + 2] << 16)) * 1099511628211ull;
    }
    fprintf(stderr, "usf: scene %u %016llx\n", g_dev.frames, (unsigned long long)x);
}
static void shot_if_wanted(void *dev, void *chain) {
    int hash = usf_frame_listed(getenv("USF_SCENE_HASH"), g_dev.frames);
    int file = want_shot();
    if (!hash && !file) return;
    void *bb = NULL, *sys = NULL;
    if (chain ? (int32_t)dxb_method(chain, 5)(chain, 0, 0, (uint64_t)(uintptr_t)&bb, 0, 0, 0, 0, 0, 0, 0, 0) < 0
              : (int32_t)dxb_method(dev, 18)(dev, 0, 0, 0, (uint64_t)(uintptr_t)&bb, 0, 0, 0, 0, 0, 0, 0) < 0 || !bb)
        return;
    if (!bb) return;
    uint32_t desc[8];
    dxb_method(bb, 12)(bb, (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    uint32_t w = desc[6], h = desc[7];
    if ((int32_t)dxb_method(dev, 36)(dev, w, h, desc[0], 2, (uint64_t)(uintptr_t)&sys, 0, 0, 0, 0, 0, 0) >= 0 && sys &&
        (int32_t)dxb_method(dev, 32)(dev, (uint64_t)(uintptr_t)bb, (uint64_t)(uintptr_t)sys, 0, 0, 0, 0, 0, 0, 0, 0, 0) >= 0) {
        struct { int32_t pitch; int32_t pad; uint8_t *bits; } lr;
        if ((int32_t)dxb_method(sys, 13)(sys, (uint64_t)(uintptr_t)&lr, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0) >= 0) {
            if (hash) scene_hash(lr.bits, lr.pitch, w, h);
            char fn[1200];
            const char *dir = getenv("USF_SHOT_DIR");
            snprintf(fn, sizeof fn, "%s/frame_%05u.ppm", dir ? dir : ".", g_dev.frames);
            FILE *f = file ? fopen(fn, "wb") : NULL;
            if (f) {
                fprintf(f, "P6\n%u %u\n255\n", w, h);
                uint8_t *row = malloc(3u * w);
                for (uint32_t y = 0; y < h; y++) {
                    const uint8_t *s = lr.bits + (size_t)y * (uint32_t)lr.pitch;
                    for (uint32_t x = 0; x < w; x++) { row[3 * x] = s[4 * x + 2]; row[3 * x + 1] = s[4 * x + 1]; row[3 * x + 2] = s[4 * x]; }
                    fwrite(row, 3, w, f);
                }
                free(row);
                fclose(f);
            }
            dxb_method(sys, 14)(sys, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        }
    }
    if (sys) dxb_method(sys, 2)(sys, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    dxb_method(bb, 2)(bb, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ---- the Android pacing (see the top) ---- */
#ifdef __ANDROID__
static void pace(void) {
    static long long gap = -1, last;
    if (gap < 0) {
        int fps = getenv("USF_FPS") ? atoi(getenv("USF_FPS")) : 60;
        gap = fps > 0 && !getenv("USF_NOVSYNC") ? 900000000LL / fps : 0;
    }
    if (!gap) return;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    long long now = (long long)t.tv_sec * 1000000000LL + t.tv_nsec, at = last + gap;
    if (last && at > now) {
        struct timespec d = {(time_t)(at / 1000000000LL), (long)(at % 1000000000LL)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &d, NULL) == EINTR) {}
        now = at;
    }
    last = now;
}
#endif

/* ---- after each Present: frame count, statistics, captures, performance hints ---- */
void dxb_after_present(void *dev, void *chain) {
#ifdef __ANDROID__
    pace();
#endif
    g_dev.frames++;
    dxb_aspect_frame_end();
#ifdef __ANDROID__
    if (g_dev.frames == 120) { void gpu_driver_good(void); gpu_driver_good(); }   /* a player's driver draws (gpu_driver.c) */
#endif
    static struct timespec t0, c0, last;
    static uint32_t f0, d0;
    static double worst;
    struct timespec t, ct;
    clock_gettime(CLOCK_MONOTONIC, &t);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ct);
    static struct timespec lastc;
    static int framelog = -1;                            /* USF_FRAMELOG=1 (analysis): each frame over 50 ms */
    if (framelog < 0) framelog = getenv("USF_FRAMELOG") != NULL;
    if (last.tv_sec) {
        double ft = (double)(t.tv_sec - last.tv_sec) * 1e3 + (double)(t.tv_nsec - last.tv_nsec) / 1e6;
        if (ft > worst) worst = ft;
        if (framelog && ft > 50.0)
            fprintf(stderr, "usf: slow frame %u: %.1f ms, this thread's cpu %.1f ms, %u draws\n", g_dev.frames, ft,
                    (double)(ct.tv_sec - lastc.tv_sec) * 1e3 + (double)(ct.tv_nsec - lastc.tv_nsec) / 1e6, g_dev.draws);
    }
    last = t;
    lastc = ct;
    if (!t0.tv_sec) { t0 = t; c0 = ct; f0 = g_dev.frames; d0 = g_dev.draws; }
    double el = (double)(t.tv_sec - t0.tv_sec) * 1e3 + (double)(t.tv_nsec - t0.tv_nsec) / 1e6;
    if (el >= 2000.0) {
        uint32_t nf = g_dev.frames - f0 ? g_dev.frames - f0 : 1;
        double cpu = (double)(ct.tv_sec - c0.tv_sec) * 1e3 + (double)(ct.tv_nsec - c0.tv_nsec) / 1e6;
        double fps = nf * 1000.0 / el;
        fprintf(stderr, "usf: %.1f fps, %u draws/frame | cpu %.1f ms/f, worst frame %.1f ms | dxvk, copies/frame: "
                "buffers %llu KB, textures in %llu KB out %llu KB\n", fps, (g_dev.draws - d0) / nf, cpu / nf, worst,
                (unsigned long long)(dxb_copied_buf / nf >> 10), (unsigned long long)(dxb_copied_tex_in / nf >> 10),
                (unsigned long long)(dxb_copied_tex_out / nf >> 10));
#ifdef __ANDROID__
        /* the app's FPS counter and statistics (the design system's PerfLog / FpsStats read this tag from logcat) */
        __android_log_print(ANDROID_LOG_INFO, "UsfPerf", "[perf] %.1f fps (avg %.1f ms, worst %.1f ms; game %.1f, swap 0.0, renderer 0.00 ms)",
                            fps, el / nf, worst, cpu / nf);
#endif
        dxb_copied_buf = dxb_copied_tex_in = dxb_copied_tex_out = 0;
        t0 = t; c0 = ct; f0 = g_dev.frames; d0 = g_dev.draws; worst = 0;
    }
    shot_if_wanted(dev, chain);
    void usf_perf_frame(void);
    usf_perf_frame();
}
