/* The DXVK bridge (see dxvk_bridge.h): loading, the wrappers, the generic call through a method's signature, and
 * the methods that need more than a signature. From the Sonic & All-Stars Racing Transformed PC port, where it
 * replaced the own renderer; here too DXVK native is the renderer (USF_DXVK=0 keeps the old one for comparisons).
 *
 * What it does: loads libdxvk_d3d9.so (USF_DXVK_LIB; else private/dxvk/libdxvk_d3d9.so next to the build on the PC,
 * the app's own library folder on Android) with DXVK_WSI_DRIVER=SDL3 (a window handle is the SDL_Window the runtime
 * made); Direct3DCreate9 returns a wrapper of DXVK's IDirect3D9. Special methods: QueryInterface/AddRef/Release,
 * the display modes (the runtime's list: the phone shapes and ultrawide, as the own renderer gave),
 * CreateDevice/Reset/CreateAdditionalSwapChain/GetPresentParameters (D3DPRESENT_PARAMETERS holds a window handle, so
 * its 64-bit layout differs; the ultrawide patch follows the back buffer), GetCreationParameters, Present (the
 * DirectShow movie drawn over the back buffer first, then dxvk_present.c), Clear and SetNPatchMode (floats),
 * GetContainer, and every Lock/Unlock (dxvk_locks.c: the game gets a copy in guest memory).
 * What it does not do: GetDC on surfaces (refused), software vertex processing beyond what DXVK does.
 */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "d3d9.h"
#include "dxvk_bridge.h"
#include "usf/x87.h"

extern volatile int32_t usf_draw_tid;                   /* android_perf.c: the thread that draws */
int32_t usf_gettid(void);

#define BAD 0x8876086Cu                                 /* D3DERR_INVALIDCALL */
#define HWND_MAIN 0x00010010u
extern SDL_Window *g_window;

uint32_t dxb_gpu_epoch = 1;
uint64_t dxb_copied_buf, dxb_copied_tex_in, dxb_copied_tex_out;   /* bytes copied by locks (statistics) */
uint32_t dxb_stream_buf[16], dxb_stream_off[16], dxb_stream_stride[16], dxb_stream_freq[16], dxb_cur_ib;   /* bound for draws */


/* ---- loading ---- */
static int state;                                       /* 0 not tried, 1 loaded, -1 not available */
static void *(*nat_create9)(uint32_t);
int dxb_enabled(void) {
    if (state) return state > 0;
    state = -1;
    const char *e = getenv("USF_DXVK");
    if (e && !strcmp(e, "0")) return 0;
    char path[1200];
    if (getenv("USF_DXVK_LIB")) snprintf(path, sizeof path, "%s", getenv("USF_DXVK_LIB"));
#ifdef __ANDROID__
    else snprintf(path, sizeof path, "libdxvk_d3d9.so");   /* in the app's library folder, next to libmain.so */
#else
    else {                                               /* private/build/usfiv -> private/dxvk/libdxvk_d3d9.so */
        char exe[1024];
        ssize_t k = readlink("/proc/self/exe", exe, sizeof exe - 1);
        exe[k > 0 ? k : 0] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) *slash = 0;
        snprintf(path, sizeof path, "%s/../dxvk/libdxvk_d3d9.so", exe);
    }
#endif
    setenv("DXVK_WSI_DRIVER", "SDL3", 0);
    /* barriers that wait for the fragment stage only (tools/android/dxvk_mobile_adreno_perf.patch, from the Rayman
     * port): on a tiling GPU a barrier reaching the vertex stage holds the next pass's binning until the previous pass
     * ends. DXVK turns it off by itself for good if a vertex shader ever samples an image. DXVK_FRAG_BARRIERS=0: off.
     * (DXVK_LEAN_SAMPLING / DXVK_LEAN_FF stay off: this game's shaders may use depth-compare, alpha test and fog.) */
    setenv("DXVK_FRAG_BARRIERS", "1", 0);
#ifdef __ANDROID__
    /* GPU memory given back (tools/android/dxvk_mobile_memory.patch): DXVK 1.9 kept every 128 MB chunk it ever made,
     * per memory type, so a fight's loading peak stayed allocated (~660 MB over what was in use on a 4 GB Galaxy Tab
     * S6 Lite: the system killed the game). Smaller chunks, freed when empty. */
    setenv("DXVK_FREE_CHUNKS", "1", 0);
    setenv("DXVK_CHUNK_MB", "32", 0);
    setenv("DXVK_DS_DETACH", "1", 0);       /* depth / stencil bound only when a draw uses it (dxvk_mobile_ds_detach.patch) */
    {   /* the pipeline state cache in our data folder: pipelines made once, not hitching again at the next start */
        extern char g_data_dir[1024];
        if (!getenv("DXVK_STATE_CACHE_PATH")) setenv("DXVK_STATE_CACHE_PATH", g_data_dir, 1);
        /* and the driver's own compiled pipelines (tools/android/dxvk_mobile_pipecache.patch, from the UMVC3 port):
         * without them the state cache had the driver compile every pipeline again at each start (UMVC3 on a Galaxy
         * A32: 75% of the CPU in the first fights) */
        static char vkp[1100];
        snprintf(vkp, sizeof vkp, "%s/usfiv.vkpipelines", g_data_dir);
        setenv("DXVK_VK_PIPELINE_CACHE", vkp, 0);
    }
    /* the display hardware enlarges the picture (tools/android/dxvk_mobile_adreno_perf.patch): the window's buffers at
     * the game's back buffer size (the Resolution scale, hle_user32.c usf_screen_mode), not the screen's, so DXVK's
     * present is no second full-screen pass on the GPU. The touch pad is an Android view of its own, unaffected.
     * Galaxy Tab S6 Lite (Rayman, 720 lines): 49.7 -> 56 fps. USF_NO_HWC=1: the swap chain at the screen's size. */
    if (!getenv("DXVK_HWC_SIZE") && !getenv("USF_NO_HWC")) {
        int usf_screen_mode(int i, uint32_t *w, uint32_t *h);
        uint32_t gw = 0, gh = 0;
        const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        int sh = m ? (m->w > m->h ? m->h : m->w) : 0;
        if (usf_screen_mode(0, &gw, &gh) && gh && (int)gh < sh) {
            char g[32];
            snprintf(g, sizeof g, "%ux%u", gw, gh);
            setenv("DXVK_HWC_SIZE", g, 1);
            fprintf(stderr, "usf: the display enlarges the picture: swap chain at %s\n", g);
        }
    }
#endif
    /* the game asks for immediate presentation and runs as fast as it can (uneven 40-90 fps on a fast GPU). Vsync is
     * no cure on a 144 Hz panel (60 does not divide 144: frames alternate 14 and 21 ms), so DXVK's frame limiter
     * paces the frames to USF_FPS (default 60; 0 = uncapped), presenting without waiting for the vblank (on Wayland
     * the compositor still shows whole frames). USF_NOVSYNC: uncapped (tests); USF_VSYNC=1: FIFO vsync as well. */
    static char cfg[256];
    int fps = getenv("USF_FPS") ? atoi(getenv("USF_FPS")) : 60;
    if (getenv("USF_NOVSYNC")) fps = 0;
    int limit = fps;
#ifdef __ANDROID__
    /* the app got the display a mode at this rate (USF_DISPLAY_HZ, GameActivity): its vsync paces the frames, and
     * DXVK's limiter beside it made them miss vblanks (S23: 55 fps); dxvk_present.c keeps a loose net under it */
    /* USF_VSYNC_OFF=1 (the launcher's VSYNC off): none of this, DXVK's time limiter paces the frames */
    int panel = getenv("USF_DISPLAY_HZ") && !getenv("USF_VSYNC_OFF") ? atoi(getenv("USF_DISPLAY_HZ")) : 0;
    if (fps > 0 && panel && abs(panel - fps) <= 1) limit = 0;
#endif
    int interval = getenv("USF_VSYNC") && !getenv("USF_NOVSYNC") ? 1 : 0;
#ifdef __ANDROID__
    /* half the panel's rate (the launcher's 30 fps on a 60 Hz panel): each frame shown for exactly 2 vblanks (FIFO,
     * present interval 2) instead of the time limiter, which let frames miss a vblank (Galaxy A32: 28.4 fps, frames
     * of 33 and 50 ms). The game (FrameRate FIXED) keeps its 60 logic steps a second by running 2 per frame. */
    if (fps > 0 && panel && abs(panel - 2 * fps) <= 1) { interval = 2; limit = 0; }
    /* FRAME RATE 120 (USF_INTERP, GameActivity): a 120 Hz panel for the game's 60: DXVK shows a frame made in between
       (block motion, tools/android/dxvk_mobile_interp.patch) before each of the game's, on the first of its 2 vblanks */
    if (interval == 2 && fps == 60 && getenv("USF_INTERP")) setenv("DXVK_INTERP", "1", 1);
#endif
    /* cachedWriteOnlyBuffers: the dynamic buffers in cached system memory, not video memory mapped over PCIe. The
     * bridge copies the game's vertices into them at each draw (3 MB a frame in a race), and those writes ran at
     * about 1 GB/s into video memory (13% of the game thread); the GPU reading 3 MB a frame from RAM costs nothing. */
    /* evictManagedOnUnlock (Android): a managed texture's system-memory copy is dropped once it is on the GPU. A phone's
     * GPU shares the RAM, so that copy doubled every texture (the Redmi 10C, 4 GB, swapped itself to 1 fps); the
     * bridge keeps its own guest copy for the game's locks. */
    snprintf(cfg, sizeof cfg, "d3d9.cachedWriteOnlyBuffers = True; d3d9.presentInterval = %d; d3d9.maxFrameRate = %d%s",
             interval, limit > 0 ? limit : 0,
#ifdef __ANDROID__
             getenv("USF_EVICT") && !strcmp(getenv("USF_EVICT"), "0") ? "" : "; d3d9.evictManagedOnUnlock = True"
#else
             ""
#endif
             );
    setenv("DXVK_CONFIG", cfg, 0);
#ifdef __ANDROID__
    /* dxvk-native 1.9.2b (Android) reads no DXVK_CONFIG, only a file (DXVK_CONFIG_FILE or ./dxvk.conf): without it
     * the game's own vsync request won (FIFO: any frame over 16.7 ms waited for the next vblank, 30 fps on a Redmi
     * 10C) and none of the options above applied. The same options as a file in the data folder; tearFree: MAILBOX,
     * never IMMEDIATE (no tearing). (Found in the Rayman Origins PC port.) */
    if (!getenv("DXVK_CONFIG_FILE")) {
        extern char g_data_dir[1024];
        static char conf[1100];
        snprintf(conf, sizeof conf, "%s/dxvk.conf", g_data_dir);
        FILE *f = fopen(conf, "w");
        if (f) {
            for (const char *p = cfg; *p; p++) fputc(*p == ';' ? '\n' : *p, f);
            fprintf(f, "\nd3d9.tearFree = True\n");
            fclose(f);
            setenv("DXVK_CONFIG_FILE", conf, 1);
        }
    }
    { void gpu_driver_prepare(void); gpu_driver_prepare(); }   /* the player's driver / BCeNabler (gpu_driver.c) */
#endif
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "usf: DXVK not loaded (%s): own renderer\n", dlerror()); return 0; }
    nat_create9 = (void *(*)(uint32_t))dlsym(h, "Direct3DCreate9");
    if (!nat_create9) return 0;
    fprintf(stderr, "usf: Direct3D 9 through DXVK native (%s)\n", path);
    state = 1;
    return 1;
}

/* ---- wrappers ---- */
#define MAXW (1u << 18)
#define HASH (1u << 20)
Wrap *dxb_wraps;
static uint32_t nwraps = 1, freelist;
static void **hkeys;                                    /* DXVK object -> wrapper index (open addressing) */
static uint32_t *hvals;
static uint32_t vtables[DXB_NTYPES];
pthread_mutex_t dxb_wlock = PTHREAD_MUTEX_INITIALIZER;
uint32_t dxb_dev_guest;
uint32_t dxb_device_guest(void) { return dxb_dev_guest; }

static uint32_t hslot(void *p) { return (uint32_t)(((uintptr_t)p >> 4) * 2654435761u) & (HASH - 1); }
static uint32_t hfind(void *p) {
    for (uint32_t i = hslot(p);; i = (i + 1) & (HASH - 1)) {
        if (!hkeys[i]) return 0;
        if (hkeys[i] == p) return hvals[i];
    }
}
void dxb_hput(void *p, uint32_t v) {
    uint32_t i = hslot(p);
    while (hkeys[i] && hkeys[i] != p && hkeys[i] != (void *)1) i = (i + 1) & (HASH - 1);
    hkeys[i] = p; hvals[i] = v;
}
void dxb_hdel(void *p) {                              /* tombstone (1) keeps later probes going */
    for (uint32_t i = hslot(p); hkeys[i]; i = (i + 1) & (HASH - 1))
        if (hkeys[i] == p) { hkeys[i] = (void *)1; return; }
}

Wrap *dxb_of(uint32_t g) {
    if (!g || g < 0x10000u) return NULL;
    uint32_t i = R32(g + 8);
    if (!i || i >= nwraps || dxb_wraps[i].guest != g) return NULL;
    return &dxb_wraps[i];
}
void *dxb_nat(uint32_t g) { Wrap *w = dxb_of(g); return w ? w->nat : NULL; }

static uint32_t vtable_of(int type);
static void unwrap(Wrap *w);
/* The wrapper of a DXVK object, made once. A wrapper found for the address with another type is stale: DXVK freed
 * that object without the game's Release reaching 0 (a texture's surface: its Release counts the texture's
 * references, so its wrapper outlives the texture) and a new object of another type took the address. Seen in USF4:
 * a new texture got the old surface's vtable, and GetSurfaceLevel (slot 18, past a surface's 17) called garbage. */
uint32_t dxb_wrap(void *nat, int type) {
    if (!nat) return 0;
    pthread_mutex_lock(&dxb_wlock);
    if (!dxb_wraps) {
        dxb_wraps = calloc(MAXW, sizeof *dxb_wraps);
        hkeys = calloc(HASH, sizeof *hkeys);
        hvals = calloc(HASH, sizeof *hvals);
    }
    uint32_t i = hfind(nat);
    if (i && dxb_wraps[i].type != type && !((dxb_wraps[i].type == DXB_VB || dxb_wraps[i].type == DXB_IB) && dxb_wraps[i].ring_on > 0)) {
        pthread_mutex_unlock(&dxb_wlock);
        unwrap(&dxb_wraps[i]);                           /* the stale wrapper goes; the game no longer uses it */
        pthread_mutex_lock(&dxb_wlock);
        i = hfind(nat);
    }
    if (i) { pthread_mutex_unlock(&dxb_wlock); return dxb_wraps[i].guest; }
    if (freelist) { i = freelist; freelist = (uint32_t)(uintptr_t)dxb_wraps[i].nat; }
    else if (nwraps < MAXW) i = nwraps++;
    else hle_fatal("DXVK bridge: too many Direct3D objects");
    Wrap *w = &dxb_wraps[i];
    memset(w, 0, sizeof *w);
    w->nat = nat; w->type = type;
    w->guest = gcalloc(16);
    W32(w->guest, vtable_of(type));
    W32(w->guest + 8, i);
    dxb_hput(nat, i);
    pthread_mutex_unlock(&dxb_wlock);
    return w->guest;
}
static void unwrap(Wrap *w) {
    pthread_mutex_lock(&dxb_wlock);
    uint32_t i = (uint32_t)(w - dxb_wraps);
    dxb_hdel(w->nat);
    if (w->shadow) gfree(w->shadow);
    if (w->tsh) { for (int k = 0; k < 6 * 16; k++) if (w->tsh[k].guest) gfree(w->tsh[k].guest); free(w->tsh); }
    for (Lock *l = w->locks, *n; l; l = n) { n = l->next; gfree(l->guest); free(l); }
    W32(w->guest + 8, 0);
    gfree(w->guest);
    memset(w, 0, sizeof *w);
    w->nat = (void *)(uintptr_t)freelist;
    freelist = i;
    pthread_mutex_unlock(&dxb_wlock);
}

/* the kind of a texture / resource DXVK returned (IDirect3DResource9::GetType) */
static int type_of_resource(void *nat) {
    switch ((uint32_t)dxb_method(nat, 10)(nat, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)) {
    case 1: return DXB_SURFACE; case 2: return DXB_VOLUME; case 3: return DXB_TEXTURE; case 4: return DXB_VOLTEX;
    case 5: return DXB_CUBE; case 6: return DXB_VB; case 7: return DXB_IB; default: return DXB_TEXTURE;
    }
}
static int out_type(char k, void *nat) {
    switch (k) {
    case 'D': return DXB_DEVICE; case '9': return DXB_D3D9; case 'S': return DXB_SURFACE; case 'V': return DXB_VOLUME;
    case 'B': return DXB_VB; case 'I': return DXB_IB; case 'v': return DXB_VS; case 'x': return DXB_PS;
    case 'd': return DXB_DECL; case 'q': return DXB_QUERY; case 'k': return DXB_STATEBLOCK; case 'w': return DXB_SWAPCHAIN;
    default: return type_of_resource(nat);              /* T, U */
    }
}

static const char *const *sigs(int type, int *n) {
    switch (type) {
    case DXB_D3D9: *n = 17; return dxb_sig_d3d9;
    case DXB_DEVICE: *n = 119; return dxb_sig_device;
    case DXB_TEXTURE: *n = 22; return dxb_sig_texture;
    case DXB_CUBE: *n = 22; return dxb_sig_cube;
    case DXB_VOLTEX: *n = 22; return dxb_sig_voltex;
    case DXB_SURFACE: *n = 17; return dxb_sig_surface;
    case DXB_VOLUME: *n = 11; return dxb_sig_volume;
    case DXB_VB: case DXB_IB: *n = 14; return dxb_sig_buffer;
    case DXB_VS: case DXB_PS: case DXB_DECL: *n = 5; return dxb_sig_shader;
    case DXB_QUERY: *n = 8; return dxb_sig_query;
    case DXB_STATEBLOCK: *n = 6; return dxb_sig_stateblock;
    default: *n = 10; return dxb_sig_swapchain;
    }
}

/* ---- the call ---- */
static uint32_t special(CPU *c, uint32_t a, Wrap *w, int slot);
static uint32_t dispatch(CPU *c, uint32_t a, int slot) {
    Wrap *w = dxb_of(ARG(0));
    if (!w) return BAD;
    int n;
    const char *s = sigs(w->type, &n)[slot];
    if (s[0] == '*') return special(c, a, w, slot);
    if (w->type == DXB_D3D9 && (slot == 6 || slot == 7)) {   /* the display modes: the runtime's list */
        int d3d_mode_count(void);
        int d3d_mode_get(int i, uint32_t *w, uint32_t *h);
        if (slot == 6) return (uint32_t)d3d_mode_count();
        uint32_t mw, mh;
        if (!d3d_mode_get((int)ARG(3), &mw, &mh)) return BAD;
        W32(ARG(4), mw); W32(ARG(4) + 4, mh); W32(ARG(4) + 8, 60); W32(ARG(4) + 12, 22);   /* X8R8G8B8 */
        return 0;
    }
    uint64_t x[11] = {0};
    void *outs[2] = {0};
    uint32_t out_at[2] = {0};
    char out_kind[2] = {0};
    int nout = 0;
    for (int i = 0; s[i] && i < 11; i++) {
        uint32_t v = ARG(i + 1);
        switch (s[i]) {
        case 'u': x[i] = v; break;
        case 'i': x[i] = (uint64_t)(int64_t)(int32_t)v; break;
        case 'p': x[i] = v ? (uint64_t)(uintptr_t)HOST(v) : 0; break;
        case 'o': x[i] = (uint64_t)(uintptr_t)dxb_nat(v); break;
        case 'h': x[i] = (uint64_t)(uintptr_t)(v ? g_window : NULL); break;
        case 'n': x[i] = 0; break;
        default:                                         /* an out interface */
            if (nout < 2) {
                out_at[nout] = v; out_kind[nout] = s[i];
                x[i] = v ? (uint64_t)(uintptr_t)&outs[nout] : 0;
                nout++;
            }
            break;
        }
    }
    uint32_t *vs_code = NULL, vs_hash = 0;              /* CreateVertexShader: the rewritten bytecode (ultrawide) */
    int vs_reg = 0;
    if (w->type == DXB_DEVICE && slot == 91 && ARG(1)) {
        uint32_t nn = 0, no = 0;
        vs_code = dxb_aspect_patch((const uint32_t *)HOST(ARG(1)), &nn, &no, &vs_reg);
        vs_hash = dxb_aspect_hash((const uint32_t *)HOST(ARG(1)), no);
        if (vs_code) x[0] = (uint64_t)(uintptr_t)vs_code;
    }
    int draw = w->type == DXB_DEVICE && slot >= 81 && slot <= 84;
    if (w->type == DXB_DEVICE) dxb_aspect_track(slot, c, a);
    if (draw) dxb_aspect_before_draw(w->nat, slot, c, a);
    if (w->type == DXB_DEVICE) switch (slot) {
    case 100: if (ARG(1) < 16) { dxb_stream_buf[ARG(1)] = ARG(2); dxb_stream_off[ARG(1)] = ARG(3); dxb_stream_stride[ARG(1)] = ARG(4); } break;
    case 102: if (ARG(1) < 16) dxb_stream_freq[ARG(1)] = ARG(2); break;
    case 104: dxb_cur_ib = ARG(1); break;
    case 81: dxb_flush_draw(0, ARG(1), 0, ARG(2), 0, 0, ARG(3)); break;
    case 82: dxb_flush_draw(1, ARG(1), (int32_t)ARG(2), ARG(3), ARG(4), ARG(5), ARG(6)); break;
    case 85: for (int k = 0; k < 16; k++) { Wrap *v = dxb_of(dxb_stream_buf[k]); if (v) dxb_flush_range(v, 0, v->shadow_size); } break;
    }
    static int rtlog = -1, idlog = -1;                 /* read once: this runs at every call the game makes */
    if (rtlog < 0) { rtlog = getenv("USF_DXB_RTLOG") != NULL; idlog = getenv("USF_DXB_IDLOG") != NULL; }
    if (w->type == DXB_DEVICE && rtlog) {   /* (analysis) render targets the game makes */
        if (slot == 23 && (ARG(4) & 3u))
            fprintf(stderr, "dxb rt texture %ux%u levels %u usage %x fmt %u pool %u\n", ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6));
        if (slot == 25 && (ARG(3) & 3u))
            fprintf(stderr, "dxb rt cube %u levels %u usage %x fmt %u\n", ARG(1), ARG(2), ARG(3), ARG(4));
        if (slot == 18 || slot == 38) fprintf(stderr, "dxb %s (frame %u)\n", slot == 18 ? "GetBackBuffer" : "GetRenderTarget", g_dev.frames);
        if (slot == 37) {
            Wrap *sw = dxb_of(ARG(2));
            uint32_t d8[8] = {0};
            if (sw && sw->nat) dxb_method(sw->nat, 12)(sw->nat, (uint64_t)(uintptr_t)d8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            static uint32_t last_w, last_h;
            if (d8[6] != last_w || d8[7] != last_h) { fprintf(stderr, "dxb SetRenderTarget(%u) %ux%u (frame %u)\n", ARG(1), d8[6], d8[7], g_dev.frames); last_w = d8[6]; last_h = d8[7]; }
        }
        if (slot == 28 || slot == 29)
            fprintf(stderr, "dxb %s %ux%u fmt %u ms %u q %u\n", slot == 28 ? "rt surface" : "depth surface", ARG(1), ARG(2), ARG(3), ARG(4), ARG(5));
    }
    uint32_t bcf = w->type == DXB_DEVICE ? dxe_create(slot, x) : 0;   /* DXT made as RGBA8 (dxvk_bcemu.c) */
    if (w->type == DXB_D3D9 && slot == 10 && dxe_on() && dxe_block(ARG(6)) && !(ARG(4) & 3u)) return 0;   /* DXT: yes */
    if (w->type == DXB_DEVICE && slot >= 81 && slot <= 84) {
        g_dev.draws++;
        if (!usf_draw_tid) usf_draw_tid = usf_gettid();   /* the thread that draws (android_perf.c) */
    }
    if (w->type == DXB_DEVICE && slot >= 30 && slot <= 35) dxb_gpu_epoch++;   /* the GPU may write a texture level */
    if (w->type == DXB_D3D9 && slot == 5 && idlog) {   /* (analysis) the adapter's GUID */
        uint32_t r5 = (uint32_t)dxb_method(w->nat, 5)(w->nat, x[0], x[1], x[2], 0, 0, 0, 0, 0, 0, 0, 0);
        uint32_t g = ARG(3) + 1056 + 8 + 4 * 4;                /* after Driver, Description, DeviceName, version, ids */
        fprintf(stderr, "dxb adapter %u '%s' guid %08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x\n", ARG(1),
                STR(ARG(3) + 512), R32(g), R16(g + 4), R16(g + 6), R8(g + 8), R8(g + 9), R8(g + 10), R8(g + 11),
                R8(g + 12), R8(g + 13), R8(g + 14), R8(g + 15));
        return r5;
    }
    uint32_t r = (uint32_t)dxb_method(w->nat, slot)(w->nat, x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], x[8],
                                                    x[9], x[10]);
    if (draw) dxb_aspect_after_draw(w->nat);
    if (w->type == DXB_STATEBLOCK && slot == 5) dxb_aspect_dirty();   /* Apply: c255 may be the state block's */
    if (w->type == DXB_DEVICE && (int32_t)r < 0 && getenv("USF_DXB_FAILLOG")) {   /* (analysis) failed calls */
        static int nfail;
        if (nfail++ < 40) {
            fprintf(stderr, "dxb device slot %d failed %08x args", slot, r);
            for (int i = 1; i <= 5; i++) fprintf(stderr, " %08x", ARG(i));
            if (slot == 34) for (int k = 2; k <= 4; k += 2) if (ARG(k)) fprintf(stderr, " rect%d %d,%d,%d,%d", k, (int32_t)R32(ARG(k)), (int32_t)R32(ARG(k) + 4), (int32_t)R32(ARG(k) + 8), (int32_t)R32(ARG(k) + 12));
            fprintf(stderr, "\n");
        }
    }
    for (int k = 0; k < nout; k++)
        if (out_at[k]) W32(out_at[k], outs[k] ? dxb_wrap(outs[k], out_type(out_kind[k], outs[k])) : 0);
    if (bcf && nout && outs[0] && out_at[0]) { Wrap *t = dxb_of(R32(out_at[0])); if (t) t->bcfmt = bcf; }
    if (w->bcfmt && (int32_t)r >= 0) {                    /* the game sees the DXT format it asked for */
        if ((w->type == DXB_TEXTURE || w->type == DXB_CUBE) && slot == 17 && ARG(2)) W32(ARG(2), w->bcfmt);
        if (w->type == DXB_SURFACE && slot == 12 && ARG(1)) W32(ARG(1), w->bcfmt);
        if ((w->type == DXB_TEXTURE || w->type == DXB_CUBE) && slot == 18 && nout && outs[0] && out_at[0]) {
            Wrap *sw = dxb_of(R32(out_at[0]));            /* a level's surface: DXT as well */
            if (sw) sw->bcfmt = w->bcfmt;
        }
    }
    if (w->type == DXB_DEVICE && slot == 91) {
        Wrap *v = ARG(2) ? dxb_of(R32(ARG(2))) : NULL;
        if (v) { v->patched = vs_code != NULL; v->vs_hash = vs_hash; v->aspect_reg = vs_reg; }
        free(vs_code);
    }
    if (w->type == DXB_DEVICE && slot == 86 && ARG(2)) dxb_aspect_decl(dxb_of(R32(ARG(2))), ARG(1));
    return r;
}

/* one thunk target per slot; the wrapper's type picks the signature */
/* USF_SLOWCALLS=1 (analysis): wall time of every Direct3D call by object type and method, the 8 costliest printed
 * every 2 s (a call where the game thread waits for the GPU shows up as milliseconds per frame) */
uint32_t usf_ms(void);                                   /* dxvk_present.c */
static int slowcalls = -1;
static double sc_ms[DXB_NTYPES][128];
static uint32_t sc_n[DXB_NTYPES][128], sc_t0;
static void slowcalls_report(void) {
    uint32_t now = usf_ms(), f0 = g_dev.frames;
    static uint32_t last_f;
    if (now - sc_t0 < 2000) return;
    uint32_t nf = f0 - last_f ? f0 - last_f : 1;
    for (int k = 0; k < 8; k++) {
        int bt = 0, bs = 0;
        for (int t = 0; t < DXB_NTYPES; t++) for (int m = 0; m < 128; m++) if (sc_ms[t][m] > sc_ms[bt][bs]) { bt = t; bs = m; }
        if (sc_ms[bt][bs] <= 0) break;
        fprintf(stderr, "usf: slowcalls: type %d method %d: %.2f ms/frame (%u calls/frame)\n", bt, bs, sc_ms[bt][bs] / nf, sc_n[bt][bs] / nf);
        sc_ms[bt][bs] = -sc_ms[bt][bs];
    }
    memset(sc_ms, 0, sizeof sc_ms); memset(sc_n, 0, sizeof sc_n);
    sc_t0 = now; last_f = f0;
}
static uint32_t timed_dispatch(CPU *c, uint32_t a, int slot) {
    if (slowcalls < 0) slowcalls = getenv("USF_SLOWCALLS") != NULL;
    if (!slowcalls) return dispatch(c, a, slot);
    Wrap *w = dxb_of(R32(a));
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uint32_t r = dispatch(c, a, slot);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (w && w->type > 0 && w->type < DXB_NTYPES && slot < 128) {
        sc_ms[w->type][slot] += (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        sc_n[w->type][slot]++;
    }
    slowcalls_report();
    return r;
}
#define S1(n) static uint32_t s##n(CPU *c, uint32_t a) { return timed_dispatch(c, a, n); }
#define S10(n) S1(n##0) S1(n##1) S1(n##2) S1(n##3) S1(n##4) S1(n##5) S1(n##6) S1(n##7) S1(n##8) S1(n##9)
S1(0) S1(1) S1(2) S1(3) S1(4) S1(5) S1(6) S1(7) S1(8) S1(9)
S10(1) S10(2) S10(3) S10(4) S10(5) S10(6) S10(7) S10(8) S10(9) S10(10) S10(11)
#define L10(n) s##n##0, s##n##1, s##n##2, s##n##3, s##n##4, s##n##5, s##n##6, s##n##7, s##n##8, s##n##9
static HleFn slot_fn[120] = {s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, L10(1), L10(2), L10(3), L10(4), L10(5),
                             L10(6), L10(7), L10(8), L10(9), L10(10), L10(11)};

static uint32_t vtable_of(int type) {
    if (vtables[type]) return vtables[type];
    static const char *names[DXB_NTYPES] = {"", "IDirect3D9 (DXVK)", "IDirect3DDevice9 (DXVK)", "IDirect3DTexture9 (DXVK)",
        "IDirect3DCubeTexture9 (DXVK)", "IDirect3DVolumeTexture9 (DXVK)", "IDirect3DSurface9 (DXVK)",
        "IDirect3DVolume9 (DXVK)", "IDirect3DVertexBuffer9 (DXVK)", "IDirect3DIndexBuffer9 (DXVK)",
        "IDirect3DVertexShader9 (DXVK)", "IDirect3DPixelShader9 (DXVK)", "IDirect3DVertexDeclaration9 (DXVK)",
        "IDirect3DQuery9 (DXVK)", "IDirect3DStateBlock9 (DXVK)", "IDirect3DSwapChain9 (DXVK)"};
    int n;
    const char *const *s = sigs(type, &n);
    uint8_t na[120];
    for (int i = 0; i < n; i++) na[i] = (uint8_t)(1 + strlen(s[i][0] == '*' ? s[i] + 1 : s[i]));
    vtables[type] = R32(obj_new_n(names[type], n, slot_fn, na, 16));
    return vtables[type];
}

/* ---- D3DPRESENT_PARAMETERS: guest (32-bit, 56 bytes) <-> DXVK (64-bit: the window handle is 8 bytes, at 32) ---- */
static void pp_in(uint32_t g, uint8_t *n) {
    memset(n, 0, 64);
    memcpy(n, HOST(g), 28);                              /* width .. swap effect */
    void *wnd = R32(g + 28) ? (void *)g_window : NULL;
    memcpy(n + 32, &wnd, 8);
    memcpy(n + 40, HOST(g + 32), 24);                    /* windowed .. presentation interval */
}
static void pp_out(const uint8_t *n, uint32_t g) {
    memcpy(HOST(g), n, 28);
    W32(g + 28, HWND_MAIN);
    memcpy(HOST(g + 32), n + 40, 24);
}

/* ---- the methods a signature cannot describe ---- */
#define CALL(nat, slot, ...) dxb_method(nat, slot)(nat, __VA_ARGS__)
__attribute__((noinline)) static uint32_t special(CPU *c, uint32_t a, Wrap *w, int slot) {
    void *n = w->nat;
    if (slot == 0) {                                    /* QueryInterface(riid, ppv) */
        void *o = NULL;
        uint32_t r = (uint32_t)CALL(n, 0, (uint64_t)(uintptr_t)HOST(ARG(1)), (uint64_t)(uintptr_t)&o, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        if (ARG(2)) W32(ARG(2), o ? dxb_wrap(o, o == n ? w->type : type_of_resource(o)) : 0);
        return r;
    }
    void *own = w->ring_on > 0 ? w->ring[0] : n;           /* the reference count is the original buffer's */
    if (slot == 1) return (uint32_t)CALL(own, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    if (slot == 2) {
        uint32_t r = (uint32_t)CALL(own, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        if (!r && w->ring_on > 0) dxb_ring_free(w);
        if (!r) unwrap(w);
        return r;
    }
    switch (w->type) {
    case DXB_D3D9:
        if (slot == 15) return 0x00010002u;              /* GetAdapterMonitor: an HMONITOR the game only passes on */
        if (slot == 16) {                                 /* CreateDevice */
            uint8_t pp[64];
            pp_in(ARG(5), pp);
            void *dev = NULL;
            uint32_t r = (uint32_t)CALL(n, 16, ARG(1), ARG(2), (uint64_t)(uintptr_t)g_window, ARG(4),
                                        (uint64_t)(uintptr_t)pp, (uint64_t)(uintptr_t)&dev, 0, 0, 0, 0, 0);
            pp_out(pp, ARG(5));
            if (!(ARG(4) & 2u)) c->fpu_cw = (uint16_t)(c->fpu_cw & ~0x0300u);   /* no FPU_PRESERVE: 24-bit x87 */
            dxb_dev_guest = dev ? dxb_wrap(dev, DXB_DEVICE) : 0;
            void d3d_apply_aspect(uint32_t w, uint32_t h);
            if ((int32_t)r >= 0) d3d_apply_aspect(R32(ARG(5)), R32(ARG(5) + 4));   /* ultrawide: the back buffer's shape */
            if ((int32_t)r >= 0) dxb_aspect_device(R32(ARG(5)), R32(ARG(5) + 4));
            W32(ARG(6), dxb_dev_guest);
            fprintf(stderr, "usf: DXVK device %ux%u -> %08x\n", R32(ARG(5)), R32(ARG(5) + 4), r);
            return r;
        }
        break;
    case DXB_DEVICE:
        switch (slot) {
        case 9: {                                         /* GetCreationParameters: HWND inside */
            struct { uint32_t adapter, type; void *wnd; uint32_t flags; } cp;
            uint32_t r = (uint32_t)CALL(n, 9, (uint64_t)(uintptr_t)&cp, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            W32(ARG(1), cp.adapter); W32(ARG(1) + 4, cp.type); W32(ARG(1) + 8, HWND_MAIN); W32(ARG(1) + 12, cp.flags);
            return r;
        }
        case 13: case 16: {                               /* CreateAdditionalSwapChain(pp, ppSwap) / Reset(pp) */
            uint8_t pp[64];
            pp_in(ARG(1), pp);
            void *sc = NULL;
            uint32_t r = (uint32_t)CALL(n, slot, (uint64_t)(uintptr_t)pp, slot == 13 ? (uint64_t)(uintptr_t)&sc : 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            pp_out(pp, ARG(1));
            if (slot == 13) W32(ARG(2), sc ? dxb_wrap(sc, DXB_SWAPCHAIN) : 0);
            void d3d_apply_aspect(uint32_t w, uint32_t h);
            if (slot == 16 && (int32_t)r >= 0) d3d_apply_aspect(R32(ARG(1)), R32(ARG(1) + 4));
            if (slot == 16 && (int32_t)r >= 0) dxb_aspect_device(R32(ARG(1)), R32(ARG(1) + 4));
            return r;
        }
        case 17: {                                        /* Present(src, dst, window, dirty) */
            dxb_movie_draw(n, NULL);                      /* a DirectShow movie over the back buffer (dxvk_present.c) */
            dxb_toast_draw(n, NULL);                      /* an achievement unlocked (ach_toast.c) */
            uint32_t r = (uint32_t)CALL(n, 17, ARG(1) ? (uint64_t)(uintptr_t)HOST(ARG(1)) : 0,
                                        ARG(2) ? (uint64_t)(uintptr_t)HOST(ARG(2)) : 0, ARG(3) ? (uint64_t)(uintptr_t)g_window : 0,
                                        ARG(4) ? (uint64_t)(uintptr_t)HOST(ARG(4)) : 0, 0, 0, 0, 0, 0, 0, 0);
            dxb_after_present(n, NULL);
            return r;
        }
        case 43: {                                        /* Clear(count, rects, flags, color, float z, stencil) */
            float z;
            uint32_t zb = ARG(5);
            memcpy(&z, &zb, 4);
            return (uint32_t)((int32_t (*)(void *, uint32_t, const void *, uint32_t, uint32_t, float, uint32_t))dxb_method(n, 43))(
                n, ARG(1), ARG(2) ? HOST(ARG(2)) : NULL, ARG(3), ARG(4), z, ARG(6));
        }
        case 79: {
            float f;
            uint32_t fb = ARG(1);
            memcpy(&f, &fb, 4);
            return (uint32_t)((int32_t (*)(void *, float))dxb_method(n, 79))(n, f);
        }
        case 80: { float f = ((float (*)(void *))dxb_method(n, 80))(n); FPUSH(f); return 0; }
        }
        break;
    case DXB_TEXTURE: case DXB_CUBE: {
        int cube = w->type == DXB_CUBE;
        uint32_t face = cube ? ARG(1) : 0, level = cube ? ARG(2) : ARG(1);
        if (slot == 19) {
            uint32_t desc[8];
            CALL(n, 17, level, (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            if (w->bcfmt) desc[0] = w->bcfmt;
            return dxb_lock_rect(w, 19, face, level, ARG(cube ? 3 : 2), ARG(cube ? 4 : 3), ARG(cube ? 5 : 4), desc, face << 8 | level);
        }
        if (slot == 20) return dxb_unlock(w, 20, face << 8 | level, cube ? face : level, cube ? level : 0);
        break;
    }
    case DXB_VOLTEX:
        if (slot == 19) {
            uint32_t desc[7];
            CALL(n, 17, ARG(1), (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            return dxb_lock_box(w, 19, ARG(1), ARG(2), ARG(3), ARG(4), desc[6], ARG(1));
        }
        if (slot == 20) return dxb_unlock(w, 20, ARG(1), ARG(1), 0);
        break;
    case DXB_SURFACE: case DXB_VOLUME:
        if (slot == (w->type == DXB_SURFACE ? 11 : 7)) { /* GetContainer(riid, pp) */
            void *o = NULL;
            uint32_t r = (uint32_t)CALL(n, slot, (uint64_t)(uintptr_t)HOST(ARG(1)), (uint64_t)(uintptr_t)&o, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            if (ARG(2)) W32(ARG(2), !o ? 0 : R32(ARG(1)) == 0xd0223b96u ? dxb_wrap(o, DXB_DEVICE) : dxb_wrap(o, type_of_resource(o)));
            return r;
        }
        if (w->type == DXB_SURFACE) {
            if (slot == 13) {
                uint32_t desc[8];
                CALL(n, 12, (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
                if (w->bcfmt) desc[0] = w->bcfmt;
                if (dxb_lock_readback(w, ARG(1), ARG(2), ARG(3), desc)) return 0;
                return dxb_lock_rect(w, 13, 0, 0, ARG(1), ARG(2), ARG(3), desc, 0);
            }
            if (slot == 14) {
                if (w->rb_open) { w->rb_open = 0; return 0; }
                return dxb_unlock(w, 14, 0, 0, 0);
            }
            if (slot == 15) return BAD;                    /* GetDC */
        } else {
            if (slot == 9) {
                uint32_t desc[7];
                CALL(n, 8, (uint64_t)(uintptr_t)desc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
                return dxb_lock_box(w, 9, 0, ARG(1), ARG(2), ARG(3), desc[6], 0);
            }
            if (slot == 10) return dxb_unlock(w, 10, 0, 0, 0);
        }
        break;
    case DXB_VB: case DXB_IB:
        if (slot == 11) return dxb_lock_buffer(w, ARG(1), ARG(2), ARG(3), ARG(4));
        if (slot == 12) return dxb_unlock_buffer(w);
        break;
    case DXB_SWAPCHAIN:
        if (slot == 3) {
            dxb_movie_draw(dxb_nat(dxb_dev_guest), n);
            dxb_toast_draw(dxb_nat(dxb_dev_guest), n);
            uint32_t r = (uint32_t)CALL(n, 3, ARG(1) ? (uint64_t)(uintptr_t)HOST(ARG(1)) : 0,
                                        ARG(2) ? (uint64_t)(uintptr_t)HOST(ARG(2)) : 0, ARG(3) ? (uint64_t)(uintptr_t)g_window : 0,
                                        ARG(4) ? (uint64_t)(uintptr_t)HOST(ARG(4)) : 0, ARG(5), 0, 0, 0, 0, 0, 0);
            dxb_after_present(dxb_nat(dxb_dev_guest), n);
            return r;
        }
        if (slot == 9) {
            uint8_t pp[64];
            uint32_t r = (uint32_t)CALL(n, 9, (uint64_t)(uintptr_t)pp, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            pp_out(pp, ARG(1));
            return r;
        }
        break;
    }
    fprintf(stderr, "usf: DXVK bridge: no special case for type %d method %d\n", w->type, slot);
    return BAD;
}

/* Direct3DCreate9 with DXVK: the wrapper of DXVK's IDirect3D9 */
uint32_t dxb_create9(uint32_t sdk);
uint32_t dxb_create9(uint32_t sdk) {
    void *d = nat_create9 ? nat_create9(sdk) : NULL;
    if (d) dxe_probe(d);                                 /* DXT on this GPU? (dxvk_bcemu.c) */
#ifdef __ANDROID__
    { void gpu_boost_start(void); if (d) gpu_boost_start(); }   /* the Adreno's slow state (gpu_boost.c) */
#endif
    return d ? dxb_wrap(d, DXB_D3D9) : 0;
}
