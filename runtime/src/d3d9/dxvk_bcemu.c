/* DXT textures on GPUs without BC formats, for the DXVK bridge (see dxvk_bridge.h).
 *
 * Why: the game's textures are DXT1/3/5. Many phone GPUs (the Redmi 10C's Adreno 610, for one) have no BC formats in
 * Vulkan: DXVK cannot make the texture (D3DERR_OUTOFVIDEOMEMORY) and the game crashes filling the one it did not get.
 * What it does: when DXVK's IDirect3D9 says DXT1 textures are not available (or USF_BC_EMU=1; USF_BC_EMU=0 never),
 * a DXT texture or surface is made as A8B8G8R8 (bytes R G B A) and its wrapper remembers the DXT format: the game
 * still sees DXT (GetLevelDesc / GetDesc, CheckDeviceFormat, its lock's pitch and its guest copy), and each Unlock
 * decodes the locked rows of blocks into DXVK's level (vk/vk_bcdec.c). Textures from DDS files (dxvk_d3dx.c) and
 * D3DXLoadSurfaceFromMemory (d3dx9.c) likewise. From the Rayman Origins PC port (the same bridge).
 * ETC2: where the GPU takes ETC2 textures (every Adreno and Mali; DXVK knows them through
 * tools/android/dxvk_mobile_etc2.patch) and the runtime has the encoder (etcpak, Android builds: etc2_encode.cpp),
 * the decoded blocks are encoded again as ETC2 + EAC alpha (16 bytes a 4x4 block, a quarter of RGBA8, as the MK9
 * Android port does): the memory and the texture bandwidth the GPU reads stay close to DXT's (RGBA8 made a Galaxy
 * Tab S6 Lite's fight GPU-bound and its 4 GB short). Always here: a match holds about 1 GB of DXT textures, 4-8 GB as
 * RGBA8 (USF_ETC2=0 forces RGBA8). The rows of a large level are shared by up to 4 threads.
 * What it does not do: DXT volume textures.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d9.h"
#include "dxvk_bridge.h"

#define A8B8G8R8 32u
#define ETC2_RGBA 0x41325445u                           /* MAKEFOURCC('E','T','2','A'): dxvk_mobile_etc2.patch */
void bc_decode(int kind, const uint8_t *src, uint8_t *dst, uint32_t w, uint32_t h);   /* vk/vk_bcdec.c */
/* etcpak's ETC2 RGBA encoder (etc2_encode.cpp, Android builds only): `blocks` 4x4 blocks from a strip of 4 rows of
 * `width` pixels (bytes B G R A) */
void etc2_encode_rgba(const uint32_t *bgra, void *dst, uint32_t blocks, size_t width) __attribute__((weak));

static int emu = -1, etc;
/* once DXVK's IDirect3D9 exists: does the GPU take DXT1 textures? if not, ETC2? */
void dxe_probe(void *d3d9) {
    const char *e = getenv("USF_BC_EMU");
    if (e && *e) emu = *e != '0';
    else {
        /* CheckDeviceFormat(adapter 0, HAL, X8R8G8B8, usage 0, D3DRTYPE_TEXTURE, DXT1) */
        int32_t r = (int32_t)dxb_method(d3d9, 10)(d3d9, 0, 1, 22, 0, 3, 0x31545844u, 0, 0, 0, 0, 0);
        emu = r < 0;
    }
    const char *ee = getenv("USF_ETC2");
    long mb = 0;
    FILE *mi = fopen("/proc/meminfo", "r");
    if (mi) { if (fscanf(mi, "MemTotal: %ld", &mb) != 1) mb = 0; fclose(mi); mb /= 1024; }
    int want = ee && *ee ? *ee != '0' : 1;
    if (emu > 0 && etc2_encode_rgba && want)
        etc = (int32_t)dxb_method(d3d9, 10)(d3d9, 0, 1, 22, 0, 3, ETC2_RGBA, 0, 0, 0, 0, 0) >= 0;
    if (emu > 0) fprintf(stderr, "usf: the GPU has no DXT textures: they are decoded on the CPU into %s (%ld MB of RAM)\n",
                         etc ? "ETC2" : "RGBA8", mb);
}
int dxe_on(void) { return emu > 0; }
int dxe_block(uint32_t f) { return f == 0x31545844u || f == 0x32545844u || f == 0x33545844u || f == 0x34545844u || f == 0x35545844u; }
uint32_t dxe_format(void) { return etc ? ETC2_RGBA : A8B8G8R8; }   /* what an emulated DXT texture is made as */
uint32_t dxe_rows_per_pitch(void) { return etc ? 1u : 4u; }          /* DXVK's lock pitch: a block row (ETC2) or a line */
static int kind_of(uint32_t f) { return f == 0x31545844u ? 1 : f == 0x32545844u || f == 0x33545844u ? 2 : 3; }

/* A device create call about to go to DXVK: the format argument is swapped when it is DXT; returns the DXT format
 * (to remember on the new wrapper) or 0. slot 23 CreateTexture, 25 CreateCubeTexture, 36 CreateOffscreenPlainSurface */
uint32_t dxe_create(int slot, uint64_t *x) {
    int at = slot == 23 ? 4 : slot == 25 ? 3 : slot == 36 ? 2 : -1;
    if (at < 0 || !dxe_on() || !dxe_block((uint32_t)x[at])) return 0;
    uint32_t f = (uint32_t)x[at];
    x[at] = dxe_format();
    return f;
}

/* Unlock of an emulated level: `rows` of blocks (pitch `gp` in the guest copy) into DXVK's level at dst (pitch np: a
 * line of RGBA8, or a row of ETC2 blocks), at most w x h pixels */
typedef struct { uint32_t fmt; const uint8_t *src; uint32_t gp, r0, r1; uint8_t *dst; uint32_t np, w, h; } Job;
static void *decode_rows(void *arg) {
    const Job *j = arg;
    uint32_t w = j->w, h = j->h, w4 = (w + 3) & ~3u;
    uint8_t *strip = malloc((size_t)w4 * 4 * 4);
    if (!strip) return NULL;
    for (uint32_t r = j->r0; r < j->r1; r++) {
        uint32_t lines = h - r * 4 < 4 ? h - r * 4 : 4;
        const uint8_t *src = j->src + (size_t)r * j->gp;
        if (etc) {
            bc_decode(kind_of(j->fmt), src, strip, w4, 4);
            for (size_t i = 0; i < (size_t)w4 * 4; i++) { uint8_t t = strip[4 * i]; strip[4 * i] = strip[4 * i + 2]; strip[4 * i + 2] = t; }
            etc2_encode_rgba((const uint32_t *)strip, j->dst + (size_t)r * j->np, w4 / 4, w4);
        } else {
            bc_decode(kind_of(j->fmt), src, strip, w, lines);
            for (uint32_t y = 0; y < lines; y++) memcpy(j->dst + (size_t)(r * 4 + y) * j->np, strip + (size_t)y * w * 4, (size_t)w * 4);
        }
    }
    free(strip);
    return NULL;
}
void dxe_decode(uint32_t fmt, const uint8_t *src, uint32_t gp, uint32_t rows, uint8_t *dst, uint32_t np, uint32_t w, uint32_t h) {
    if (!w || !h) return;
    if (rows > (h + 3) / 4) rows = (h + 3) / 4;
    int n = (uint64_t)w * rows * 4 >= 128 * 1024 ? 4 : 1;       /* 512 x 256 and larger */
    Job j[4];
    pthread_t th[4];
    int made[4] = {0};
    for (int k = 0; k < n; k++) j[k] = (Job){fmt, src, gp, rows * (uint32_t)k / (uint32_t)n, rows * (uint32_t)(k + 1) / (uint32_t)n, dst, np, w, h};
    for (int k = 1; k < n; k++) { made[k] = !pthread_create(&th[k], NULL, decode_rows, &j[k]); if (!made[k]) decode_rows(&j[k]); }
    decode_rows(&j[0]);
    for (int k = 1; k < n; k++) if (made[k]) pthread_join(th[k], NULL);
}
