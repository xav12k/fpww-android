/* winmm: sound output through the waveOut calls (SDL3 plays it); no microphones.
 *
 * What it does: one output device; each waveOutWrite queues its buffer into an SDL audio stream and is reported done
 * (flag, callback, event) when that much sound has been played, as a sound card's driver would.
 */
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hle.h"

typedef struct Buf { uint32_t hdr, len; struct Buf *next; } Buf;
typedef struct {
    int open, stop;
    SDL_AudioStream *st;
    uint32_t cb, inst, flags, bytes_per_sec;
    uint64_t written, done;
    Buf *head, **tail;
    pthread_t th;
    pthread_mutex_t m;
} WaveOut;
static WaveOut wo;
CPU *cpu_guest_thread_context(uint32_t stack);
int k32_set_event_handle(uint32_t h);
void usf_sdl_audio(void);                                     /* hle_user32.c: SDL's audio part, once */

static void tell(CPU *c, uint32_t msg, uint32_t p1) {
    uint32_t t = wo.flags & 0x70000u;
    if (t == 0x30000u) guest_call(c, wo.cb, CONV_STDCALL, 5, 0x5741u, msg, wo.inst, p1, 0u);   /* CALLBACK_FUNCTION */
    else if (t == 0x50000u) k32_set_event_handle(wo.cb);                                       /* CALLBACK_EVENT */
}
static void *feeder(void *arg) {
    (void)arg;
    CPU *c = cpu_guest_thread_context(0x40000u);
    c->in_hle = 1;
    while (!wo.stop) {
        struct timespec d = {0, 2000000};
        nanosleep(&d, NULL);
        for (;;) {
            pthread_mutex_lock(&wo.m);
            int queued = wo.st ? SDL_GetAudioStreamQueued(wo.st) : 0;
            Buf *b = wo.head;
            if (b && wo.written - (uint64_t)(queued > 0 ? queued : 0) >= wo.done + b->len) {
                wo.done += b->len;
                wo.head = b->next;
                if (!wo.head) wo.tail = &wo.head;
            } else b = NULL;
            pthread_mutex_unlock(&wo.m);
            if (!b) break;
            W32(b->hdr + 16, (R32(b->hdr + 16) & ~0x10u) | 1u);          /* WHDR_DONE, not INQUEUE */
            tell(c, 0x3BDu, b->hdr);                                      /* WOM_DONE */
            free(b);
        }
    }
    return NULL;
}
uint32_t x_waveOutGetNumDevs(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }
static uint32_t caps(uint32_t p, uint32_t n, int wide) {
    memset(HOST(p), 0, n);
    W32(p + 4, 0x0100);
    if (wide) { utf8_to_w("Android", p + 8, 32); W32(p + 72, 0xFFFFFu); W16(p + 76, 2); W32(p + 80, 0x2Cu); }
    else { strcpy((char *)HOST(p + 8), "Android"); W32(p + 40, 0xFFFFFu); W16(p + 44, 2); W32(p + 48, 0x2Cu); }
    return 0;
}
uint32_t x_waveOutGetDevCapsA(CPU *c, uint32_t a) { (void)c; return caps(ARG(1), ARG(2), 0); }
uint32_t x_waveOutGetDevCapsW(CPU *c, uint32_t a) { (void)c; return caps(ARG(1), ARG(2), 1); }
uint32_t x_waveOutOpen(CPU *c, uint32_t a) {
    uint32_t f = ARG(2), tag = R16(f), ch = R16(f + 2), rate = R32(f + 4), bits = R16(f + 14);
    if (tag == 0xFFFEu) tag = R16(f + 24);                    /* WAVE_FORMAT_EXTENSIBLE: the sub-format */
    SDL_AudioSpec s = {tag == 3 ? SDL_AUDIO_F32 : bits == 8 ? SDL_AUDIO_U8 : bits == 32 ? SDL_AUDIO_S32 : SDL_AUDIO_S16, (int)ch, (int)rate};
    if (!ch || !rate || (tag != 1 && tag != 3) || bits == 24) return 32;   /* WAVERR_BADFORMAT */
    if (ARG(5) & 1u) return 0;                                /* WAVE_FORMAT_QUERY */
    if (wo.open) return 4;                                    /* MMSYSERR_ALLOCATED */
    usf_sdl_audio();
    memset(&wo, 0, sizeof wo);
    pthread_mutex_init(&wo.m, NULL);
    wo.tail = &wo.head;
    wo.st = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &s, NULL, NULL);
    if (!wo.st) { fprintf(stderr, "usf: no sound: %s\n", SDL_GetError()); return 2; }
    SDL_ResumeAudioStreamDevice(wo.st);
    wo.bytes_per_sec = rate * ch * bits / 8;
    wo.cb = ARG(3); wo.inst = ARG(4); wo.flags = ARG(5);
    wo.open = 1;
    fprintf(stderr, "usf: sound: %u Hz, %u channels, %u bits\n", rate, ch, bits);
    if (ARG(0)) W32(ARG(0), 0x5741u);
    tell(c, 0x3BBu, 0);                                       /* WOM_OPEN */
    pthread_create(&wo.th, NULL, feeder, NULL);
    return 0;
}
uint32_t x_waveOutPrepareHeader(CPU *c, uint32_t a) { (void)c; W32(ARG(1) + 16, R32(ARG(1) + 16) | 2u); return 0; }
uint32_t x_waveOutUnprepareHeader(CPU *c, uint32_t a) { (void)c; if (R32(ARG(1) + 16) & 0x10u) return 33; W32(ARG(1) + 16, R32(ARG(1) + 16) & ~2u); return 0; }
uint32_t x_waveOutWrite(CPU *c, uint32_t a) {
    uint32_t h = ARG(1);
    (void)c;
    if (!wo.open) return 5;
    Buf *b = calloc(1, sizeof *b);
    b->hdr = h; b->len = R32(h + 4);
    W32(h + 16, (R32(h + 16) & ~1u) | 0x10u);
    pthread_mutex_lock(&wo.m);
    SDL_PutAudioStreamData(wo.st, HOST(R32(h)), (int)b->len);
    wo.written += b->len;
    *wo.tail = b;
    wo.tail = &b->next;
    pthread_mutex_unlock(&wo.m);
    return 0;
}
uint32_t x_waveOutReset(CPU *c, uint32_t a) {
    (void)a;
    if (!wo.open) return 5;
    pthread_mutex_lock(&wo.m);
    SDL_ClearAudioStream(wo.st);
    Buf *b = wo.head;
    wo.head = NULL; wo.tail = &wo.head;
    wo.done = wo.written = 0;
    pthread_mutex_unlock(&wo.m);
    while (b) { Buf *n = b->next; W32(b->hdr + 16, (R32(b->hdr + 16) & ~0x10u) | 1u); tell(c, 0x3BDu, b->hdr); free(b); b = n; }
    return 0;
}
uint32_t x_waveOutClose(CPU *c, uint32_t a) {
    (void)a;
    if (!wo.open) return 5;
    if (wo.head) return 33;                                   /* WAVERR_STILLPLAYING */
    wo.stop = 1;
    pthread_join(wo.th, NULL);
    SDL_DestroyAudioStream(wo.st);
    wo.open = 0;
    tell(c, 0x3BCu, 0);                                       /* WOM_CLOSE */
    return 0;
}
uint32_t x_waveOutGetPosition(CPU *c, uint32_t a) {
    (void)c;
    uint32_t p = ARG(1);
    pthread_mutex_lock(&wo.m);
    int q = wo.st ? SDL_GetAudioStreamQueued(wo.st) : 0;
    uint64_t at = wo.written - (uint64_t)(q > 0 ? q : 0);
    pthread_mutex_unlock(&wo.m);
    W32(p, 4);                                                /* TIME_BYTES */
    W32(p + 4, (uint32_t)at);
    return 0;
}
uint32_t x_timeGetDevCaps(CPU *c, uint32_t a) { (void)c; W32(ARG(0), 1); W32(ARG(0) + 4, 1000000); return 0; }

#define NONE(n, v) uint32_t x_##n(CPU *c, uint32_t a) { (void)c; (void)a; return v; }
NONE(waveInGetNumDevs, 0)
NONE(waveInGetDevCapsA, 2)
NONE(waveInGetDevCapsW, 2)
NONE(waveInOpen, 2)
NONE(waveInClose, 5)
NONE(waveInStart, 5)
NONE(waveInReset, 5)
NONE(waveInAddBuffer, 5)
NONE(waveInPrepareHeader, 5)
NONE(waveInUnprepareHeader, 5)
