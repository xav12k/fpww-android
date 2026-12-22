/* Windows Core Audio (WASAPI), as much of it as FMOD (Unity's sound engine) uses: one playback device, no microphone.
 *
 * What it does: CoCreateInstance(MMDeviceEnumerator) gives an enumerator with one device ("Android"); its IAudioClient
 * takes any PCM or float format (SDL3 converts) and plays what the render client hands over. GetCurrentPadding is what
 * SDL has not taken yet; in event mode the event is set whenever a period of the buffer is free.
 * What it does not do: exclusive mode's exact timing, loopback, sessions and volumes.
 */
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hle.h"

int k32_set_event_handle(uint32_t h);
void usf_sdl_audio(void);
#define E_NOINTERFACE_ 0x80004002u
#define E_POINTER_ 0x80004003u
#define NOT_FOUND 0x80070490u                                 /* E_NOTFOUND: no such device */

typedef struct {
    uint32_t obj, render, clock;                              /* guest objects */
    int used, running, stop, event_mode;
    uint32_t rate, frame, frames, data, event;                /* bytes per frame, buffer size in frames, guest buffer */
    uint64_t written;                                         /* frames handed over */
    SDL_AudioStream *st;
    pthread_t th;
} Client;
static Client cl[4];
static uint32_t g_enum, g_dev, g_coll, g_store;
static const uint32_t IID[][4] = {
    {0x00000000, 0x00000000, 0x000000C0, 0x46000000},         /* 0 IUnknown */
    {0x1CB9AD4C, 0x4C32DBFA, 0xF5C278B1, 0xB203A768},         /* 1 IAudioClient */
    {0xF294ACFC, 0x44833146, 0xDDADBFA7, 0xE260C2A7},         /* 2 IAudioRenderClient */
    {0xCD63314F, 0x4A1B3FBA, 0x96EF2C81, 0xE7285863},         /* 3 IAudioClock */
};
static int is_iid(uint32_t p, int k) {
    if (k) return R32(p) == IID[k][0] && R32(p + 4) == IID[k][1];                    /* the first 8 bytes tell them apart */
    return !R32(p) && !R32(p + 4);
}
static uint32_t one(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }                /* AddRef, Release: they live on */
static uint32_t ok(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
static uint32_t self(CPU *c, uint32_t a) { (void)c; if (!ARG(2)) return E_POINTER_; W32(ARG(2), ARG(0)); return 0; }  /* QueryInterface */
static uint32_t wide(const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1, p = gmalloc(2 * n);
    utf8_to_w(s, p, n);
    return p;
}

/* ---- playing ---- */
static uint32_t padding(Client *k) {
    int q = k->st ? SDL_GetAudioStreamQueued(k->st) : 0;
    uint32_t n = q > 0 ? (uint32_t)q / k->frame : 0;
    return n > k->frames ? k->frames : n;
}
static void *pump(void *p) {
    Client *k = p;
    uint32_t period = k->rate / 100;
    while (!k->stop) {
        if (k->running && k->event && k->frames - padding(k) >= period) k32_set_event_handle(k->event);
        struct timespec d = {0, 5000000};
        nanosleep(&d, NULL);
    }
    return NULL;
}
static Client *of(uint32_t o) {
    for (int i = 0; i < 4; i++) if (cl[i].used && (cl[i].obj == o || cl[i].render == o || cl[i].clock == o)) return &cl[i];
    return &cl[0];
}
static uint32_t mix_format(void) {                            /* 48 kHz stereo float */
    uint32_t p = gcalloc(40);
    W16(p, 0xFFFE); W16(p + 2, 2); W32(p + 4, 48000); W32(p + 8, 48000 * 8); W16(p + 12, 8); W16(p + 14, 32); W16(p + 16, 22);
    W16(p + 18, 32); W32(p + 20, 3);
    W32(p + 24, 3); W32(p + 28, 0x00100000u); W32(p + 32, 0xAA000080u); W32(p + 36, 0x719B3800u);
    return p;
}
static uint32_t cl_init(CPU *c, uint32_t a) {                 /* this, mode, flags, duration (64), period (64), format, session */
    Client *k = of(ARG(0));
    uint32_t f = ARG(7), tag = R16(f), ch = R16(f + 2), rate = R32(f + 4), bits = R16(f + 14);
    (void)c;
    if (tag == 0xFFFEu) tag = R16(f + 24);
    if (!ch || !rate || (tag != 1 && tag != 3) || bits == 24) return 0x88890008u;       /* UNSUPPORTED_FORMAT */
    if (k->st) return 0x88890002u;                            /* ALREADY_INITIALIZED */
    SDL_AudioSpec s = {tag == 3 ? SDL_AUDIO_F32 : bits == 8 ? SDL_AUDIO_U8 : bits == 32 ? SDL_AUDIO_S32 : SDL_AUDIO_S16, (int)ch, (int)rate};
    usf_sdl_audio();
    k->st = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &s, NULL, NULL);
    if (!k->st) { fprintf(stderr, "usf: no sound: %s\n", SDL_GetError()); return 0x88890004u; }
    if (getenv("USF_VOLUME")) SDL_SetAudioStreamGain(k->st, (float)atoi(getenv("USF_VOLUME")) / 100.0f);   /* percent */
    uint64_t dur = R64(a + 12);                               /* in 100 ns */
    k->rate = rate;
    k->frame = ch * bits / 8;
    k->frames = (uint32_t)(dur * rate / 10000000u);
    if (k->frames < rate / 50) k->frames = rate / 50;
    if (k->frames > rate) k->frames = rate;
    k->data = gcalloc(k->frames * k->frame);
    k->event_mode = (ARG(2) & 0x00040000u) != 0;
    k->written = 0;
    fprintf(stderr, "usf: sound: %u Hz, %u channels, %u bits, buffer %u frames%s\n", rate, ch, bits, k->frames, k->event_mode ? ", event driven" : "");
    k->stop = 0;
    pthread_create(&k->th, NULL, pump, k);
    return 0;
}
static uint32_t cl_size(CPU *c, uint32_t a) { (void)c; W32(ARG(1), of(ARG(0))->frames); return 0; }
static uint32_t cl_latency(CPU *c, uint32_t a) { (void)c; W64(ARG(1), 100000); return 0; }
static uint32_t cl_padding(CPU *c, uint32_t a) { (void)c; W32(ARG(1), padding(of(ARG(0)))); return 0; }
static uint32_t cl_supported(CPU *c, uint32_t a) { (void)c; if (ARG(3)) W32(ARG(3), 0); return R16(ARG(2) + 14) == 24 ? 0x88890008u : 0; }
static uint32_t cl_mix(CPU *c, uint32_t a) { (void)c; W32(ARG(1), mix_format()); return 0; }
static uint32_t cl_period(CPU *c, uint32_t a) { (void)c; if (ARG(1)) W64(ARG(1), 100000); if (ARG(2)) W64(ARG(2), 30000); return 0; }
static uint32_t cl_start(CPU *c, uint32_t a) { Client *k = of(ARG(0)); (void)c; if (!k->st) return 0x88890001u; SDL_ResumeAudioStreamDevice(k->st); k->running = 1; return 0; }
static uint32_t cl_stop(CPU *c, uint32_t a) { Client *k = of(ARG(0)); (void)c; if (k->st) SDL_PauseAudioStreamDevice(k->st); k->running = 0; return 0; }
static uint32_t cl_reset(CPU *c, uint32_t a) { Client *k = of(ARG(0)); (void)c; if (k->st) SDL_ClearAudioStream(k->st); k->written = 0; return 0; }
static uint32_t cl_event(CPU *c, uint32_t a) { (void)c; of(ARG(0))->event = ARG(1); return 0; }
static uint32_t cl_release(CPU *c, uint32_t a) {
    Client *k = of(ARG(0));
    (void)c;
    if (k->st) {                                              /* the last reference goes: the device is free again */
        k->stop = 1;
        pthread_join(k->th, NULL);
        SDL_DestroyAudioStream(k->st);
        k->st = NULL;
        k->running = 0;
    }
    return 0;
}
static uint32_t rc_get(CPU *c, uint32_t a) {                  /* this, frames, data** */
    Client *k = of(ARG(0));
    (void)c;
    if (ARG(1) > k->frames - padding(k)) { W32(ARG(2), 0); return 0x88890006u; }           /* BUFFER_TOO_LARGE */
    W32(ARG(2), k->data);
    return 0;
}
static uint32_t rc_release(CPU *c, uint32_t a) {              /* this, frames, flags (2: silence) */
    Client *k = of(ARG(0));
    uint32_t n = ARG(1);
    (void)c;
    if (!n || !k->st) return 0;
    if (n > k->frames) n = k->frames;
    if (ARG(2) & 2u) memset(HOST(k->data), 0, n * k->frame);
    SDL_PutAudioStreamData(k->st, HOST(k->data), (int)(n * k->frame));
    k->written += n;
    return 0;
}
static uint32_t ck_freq(CPU *c, uint32_t a) { (void)c; W64(ARG(1), of(ARG(0))->rate); return 0; }
static uint32_t ck_pos(CPU *c, uint32_t a) {
    Client *k = of(ARG(0));
    (void)c;
    W64(ARG(1), k->written - padding(k));
    if (ARG(2)) W64(ARG(2), SDL_GetTicksNS() / 100);
    return 0;
}
static uint32_t ck_chars(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 1); return 0; }
static uint32_t cl_service(CPU *c, uint32_t a) {              /* this, iid, out */
    Client *k = of(ARG(0));
    (void)c;
    if (is_iid(ARG(1), 2)) {
        static const HleFn m[] = {self, one, one, rc_get, rc_release};
        static const uint8_t n[] = {3, 1, 1, 3, 3};
        if (!k->render) k->render = obj_new_n("IAudioRenderClient", 5, m, n, 16);
        W32(ARG(2), k->render);
        return 0;
    }
    if (is_iid(ARG(1), 3)) {
        static const HleFn m[] = {self, one, one, ck_freq, ck_pos, ck_chars};
        static const uint8_t n[] = {3, 1, 1, 2, 3, 2};
        if (!k->clock) k->clock = obj_new_n("IAudioClock", 6, m, n, 16);
        W32(ARG(2), k->clock);
        return 0;
    }
    W32(ARG(2), 0);
    return E_NOINTERFACE_;
}
static uint32_t new_client(void) {
    static const HleFn m[] = {self, one, cl_release, cl_init, cl_size, cl_latency, cl_padding, cl_supported, cl_mix, cl_period,
                              cl_start, cl_stop, cl_reset, cl_event, cl_service};
    static const uint8_t n[] = {3, 1, 1, 9, 2, 2, 2, 4, 2, 3, 1, 1, 1, 2, 3};
    for (int i = 0; i < 4; i++) {
        if (cl[i].used && (cl[i].st || i == 3)) continue;     /* a client that was released is used again */
        if (!cl[i].obj) cl[i].obj = obj_new_n("IAudioClient", 15, m, n, 16);
        cl[i].used = 1;
        cl[i].event = 0;
        return cl[i].obj;
    }
    return 0;
}

/* ---- the device ---- */
static uint32_t st_count(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 1); return 0; }
static uint32_t st_value(CPU *c, uint32_t a) {                /* this, key, PROPVARIANT */
    uint32_t key = ARG(1), v = ARG(2);
    (void)c;
    memset(HOST(v), 0, 16);
    if (R32(key) == 0xA45C254Eu || R32(key) == 0xB3F8FA53u || R32(key) == 0x026E516Eu) { W16(v, 31); W32(v + 8, wide("Android")); }   /* names */
    else if (R32(key) == 0xF19F064Du) { W16(v, 65); W32(v + 8, 40); W32(v + 12, mix_format()); }                                     /* the format */
    return 0;
}
static uint32_t dev_activate(CPU *c, uint32_t a) {            /* this, iid, context, params, out */
    (void)c;
    if (!ARG(4)) return E_POINTER_;
    uint32_t o = is_iid(ARG(1), 1) ? new_client() : 0;
    W32(ARG(4), o);
    return o ? 0 : E_NOINTERFACE_;
}
static uint32_t dev_store(CPU *c, uint32_t a) {
    static const HleFn m[] = {self, one, one, st_count, ok, st_value, ok, ok};
    static const uint8_t n[] = {3, 1, 1, 2, 3, 3, 3, 1};
    (void)c;
    if (!g_store) g_store = obj_new_n("IPropertyStore", 8, m, n, 16);
    W32(ARG(2), g_store);
    return 0;
}
static uint32_t dev_id(CPU *c, uint32_t a) { (void)c; W32(ARG(1), wide("{0.0.0.00000000}.{android}")); return 0; }
static uint32_t dev_state(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 1); return 0; }
static uint32_t ep_flow(CPU *c, uint32_t a) { (void)c; W32(ARG(1), 0); return 0; }       /* eRender */
static uint32_t dev_query(CPU *c, uint32_t a) {               /* IMMDevice, or IMMEndpoint: an object of its own */
    static uint32_t ep;
    (void)c;
    if (!ARG(2)) return E_POINTER_;
    if (R32(ARG(1)) == 0x1BE09788u) {
        static const HleFn m[] = {self, one, one, ep_flow};
        static const uint8_t n[] = {3, 1, 1, 2};
        if (!ep) ep = obj_new_n("IMMEndpoint", 4, m, n, 16);
        W32(ARG(2), ep);
    } else W32(ARG(2), ARG(0));
    return 0;
}
static uint32_t device(void) {
    static const HleFn m[] = {dev_query, one, one, dev_activate, dev_store, dev_id, dev_state};
    static const uint8_t n[] = {3, 1, 1, 5, 3, 2, 2};
    if (!g_dev) g_dev = obj_new_n("IMMDevice", 7, m, n, 16);
    return g_dev;
}
static int coll_n;
static uint32_t co_count(CPU *c, uint32_t a) { (void)c; W32(ARG(1), (uint32_t)coll_n); return 0; }
static uint32_t co_item(CPU *c, uint32_t a) { (void)c; if (ARG(1) >= (uint32_t)coll_n) { W32(ARG(2), 0); return 0x80070057u; } W32(ARG(2), device()); return 0; }
static uint32_t en_list(CPU *c, uint32_t a) {                 /* this, flow (0 render, 1 capture, 2 all), states, out */
    static const HleFn m[] = {self, one, one, co_count, co_item};
    static const uint8_t n[] = {3, 1, 1, 2, 3};
    (void)c;
    if (!g_coll) g_coll = obj_new_n("IMMDeviceCollection", 5, m, n, 16);
    coll_n = ARG(1) != 1;
    W32(ARG(3), g_coll);
    return 0;
}
static uint32_t en_default(CPU *c, uint32_t a) { (void)c; if (ARG(1) == 1) { W32(ARG(3), 0); return NOT_FOUND; } W32(ARG(3), device()); return 0; }
static uint32_t en_get(CPU *c, uint32_t a) { (void)c; W32(ARG(2), device()); return 0; }

uint32_t usf_mm_enumerator(void);
uint32_t usf_mm_enumerator(void) {
    static const HleFn m[] = {self, one, one, en_list, en_default, en_get, ok, ok};
    static const uint8_t n[] = {3, 1, 1, 4, 4, 3, 2, 2};
    if (!g_enum) g_enum = obj_new_n("IMMDeviceEnumerator", 8, m, n, 16);
    return g_enum;
}
