/* The DXVK bridge at Present (see dxvk_bridge.h).
 *
 * What it does: counts the frame, prints a statistics line every 2 s (on Android also the "[perf]" line the app's FPS
 * counter reads, log tag UsfPerf) and writes captures (USF_SHOT / USF_SHOT_MS / USF_SHOT_DIR: the back buffer as PPM).
 * On Android it also paces the presents, a safety net under the display's vsync and DXVK's limiter: a frame is not let
 * through sooner than 0.9 of 1/USF_FPS s after the previous one (default 60; USF_FPS=0 or USF_NOVSYNC: off).
 */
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

/* milliseconds since the first call (the lock-rate check and USF_SHOT_MS) */
uint32_t usf_ms(void);
uint32_t usf_ms(void) {
    static struct timespec t0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!t0.tv_sec) t0 = t;
    return (uint32_t)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
}

/* USF_DRAW_SHOTS=1 (tests on a slow software GPU): the screen is drawn only in the 3 frames before a capture asked for
 * with USF_INPUT_CMD's SHOT, so the game itself runs at full speed. Draws into other render targets (textures the game
 * makes once) are always done. */
extern int usf_shot_request;
static int draw_shots = -1;
static uint32_t rt_w, rt_h, rt_null, screen_w, screen_h;   /* (rt_null: shadow maps, format NULL) */ /* render target 0 now; the back buffer */
int dxb_draws_off(void) { return draw_shots > 0 && !usf_shot_request && (!rt_w || rt_null || (rt_w == screen_w && rt_h == screen_h)); }
void dxb_target_set(void *surface) {                       /* render target 0 is set to it (NULL: a new back buffer) */
    if (draw_shots < 0) draw_shots = getenv("USF_DRAW_SHOTS") != NULL;
    if (!draw_shots) return;
    uint32_t d[8] = {0};
    if (surface) dxb_method(surface, 12)(surface, (uint64_t)(uintptr_t)d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    rt_w = d[6]; rt_h = d[7]; rt_null = d[0] == 0x4C4C554Eu;
}

/* ---- captures: USF_SHOT="300,900" (frames) or USF_SHOT_MS="5000,9000" (ms), into USF_SHOT_DIR ---- */
static int want_shot(void) {
    if (usf_shot_request) return !--usf_shot_request;    /* (USF_INPUT_CMD's SHOT: hle_xinput.c) */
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
    return usf_frame_listed(getenv("USF_SHOT"), g_frames);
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
    fprintf(stderr, "usf: scene %u %016llx\n", g_frames, (unsigned long long)x);
}
static void shot_if_wanted(void *dev, void *chain) {
    if (draw_shots > 0 && !screen_w) {                     /* the back buffer's size */
        void *b = NULL;
        uint32_t d[8] = {0};
        dxb_method(dev, 18)(dev, 0, 0, 0, (uint64_t)(uintptr_t)&b, 0, 0, 0, 0, 0, 0, 0);
        if (b) { dxb_method(b, 12)(b, (uint64_t)(uintptr_t)d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); screen_w = d[6]; screen_h = d[7]; dxb_method(b, 2)(b, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); }
    }
    int hash = usf_frame_listed(getenv("USF_SCENE_HASH"), g_frames);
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
            snprintf(fn, sizeof fn, "%s/frame_%05u.ppm", dir ? dir : ".", g_frames);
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
    g_frames++;
#ifdef __ANDROID__
    if (g_frames == 120) { void gpu_driver_good(void); gpu_driver_good(); }   /* a player's driver draws (gpu_driver.c) */
#endif
    { void usf_perf_frame(void); usf_perf_frame(); }
    double usf_main_cpu(void);
    const char *usf_jit_report(uint32_t frames);
    static double m0;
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
            fprintf(stderr, "usf: slow frame %u: %.1f ms, this thread's cpu %.1f ms, %u draws\n", g_frames, ft,
                    (double)(ct.tv_sec - lastc.tv_sec) * 1e3 + (double)(ct.tv_nsec - lastc.tv_nsec) / 1e6, g_dev.draws);
    }
    last = t;
    lastc = ct;
    if (!t0.tv_sec) { t0 = t; c0 = ct; f0 = g_frames; d0 = g_dev.draws; }
    double el = (double)(t.tv_sec - t0.tv_sec) * 1e3 + (double)(t.tv_nsec - t0.tv_nsec) / 1e6;
    if (el >= 2000.0) {
        uint32_t nf = g_frames - f0 ? g_frames - f0 : 1;
        double cpu = (double)(ct.tv_sec - c0.tv_sec) * 1e3 + (double)(ct.tv_nsec - c0.tv_nsec) / 1e6;
        double fps = nf * 1000.0 / el;
        fprintf(stderr, "usf: %.1f fps, %u draws/frame | cpu main %.1f draw %.1f ms/f, worst frame %.1f ms | dxvk, copies/frame: "
                "buffers %llu KB, textures in %llu KB out %llu KB%s\n", fps, (g_dev.draws - d0) / nf, (usf_main_cpu() - m0) / nf, cpu / nf, worst,
                (unsigned long long)(dxb_copied_buf / nf >> 10), (unsigned long long)(dxb_copied_tex_in / nf >> 10),
                (unsigned long long)(dxb_copied_tex_out / nf >> 10), usf_jit_report(nf));
        m0 = usf_main_cpu();
#ifdef __ANDROID__
        /* the app's FPS counter and statistics (the design system's PerfLog / FpsStats read this tag from logcat) */
        __android_log_print(ANDROID_LOG_INFO, "UsfPerf", "[perf] %.1f fps (avg %.1f ms, worst %.1f ms; game %.1f, swap 0.0, renderer 0.00 ms)",
                            fps, el / nf, worst, cpu / nf);
#endif
        dxb_copied_buf = dxb_copied_tex_in = dxb_copied_tex_out = 0;
        t0 = t; c0 = ct; f0 = g_frames; d0 = g_dev.draws; worst = 0;
    }
    shot_if_wanted(dev, chain);
}
