/* The DXVK bridge: the game's Direct3D 9 calls answered by DXVK built as a native Linux library (dxvk-native,
 * libdxvk_d3d9.so) instead of the runtime's own D3D9-on-Vulkan layer.
 *
 * What it is for: every D3D9 object the game holds is a guest wrapper (a 16-byte guest object: vtable of thunks, and
 * the index of its Wrap); a call goes through dxb_dispatch, which converts the arguments by the method's signature
 * (dxvk_sigs.c) and calls DXVK's method through its vtable. Locks hand the game a copy in guest memory (DXVK's
 * memory is outside the 4 GiB guest window) that is written back on Unlock.
 * The bridge is dxvk_bridge.c (loading, wrappers, calls, special methods), dxvk_locks.c (locks, buffers, draws),
 * dxvk_present.c (statistics, captures, movies) and dxvk_d3dx.c (D3DX textures); from the Sonic & All-Stars Racing
 * Transformed PC port. It is the renderer: USF_DXVK=0 selects the runtime's old one (runtime/src/vk).
 * What it does not do: the old renderer's 2D rescaling for ultrawide (the 3D Hor+ patch is kept).
 */
#ifndef USF_DXVK_BRIDGE_H
#define USF_DXVK_BRIDGE_H

#include <stdint.h>

#include "hle.h"

enum { DXB_D3D9 = 1, DXB_DEVICE, DXB_TEXTURE, DXB_CUBE, DXB_VOLTEX, DXB_SURFACE, DXB_VOLUME, DXB_VB, DXB_IB, DXB_VS,
       DXB_PS, DXB_DECL, DXB_QUERY, DXB_STATEBLOCK, DXB_SWAPCHAIN, DXB_NTYPES };

typedef struct Lock {                                     /* one open lock */
    uint32_t key, guest, size; void *host; struct Lock *next;
    uint32_t bc, gp, np, w, h;                             /* an emulated DXT level (dxvk_bcemu.c): how to decode it */
} Lock;
typedef struct { uint32_t guest, size, epoch; } TexShadow;   /* a texture level's guest copy */
typedef struct {
    void *nat;                 /* DXVK's object */
    int type;
    uint32_t guest;            /* the guest wrapper */
    uint32_t shadow, shadow_size;   /* buffers: a guest copy of the whole buffer, kept between locks */
    uint32_t rate_t0, rate_n;  /* buffers: locks in the current second */
    int checked;               /* buffers: locked rarely, so writes past the locked range are looked for */
    uint8_t *slice;            /* dynamic buffers: DXVK's mapping of the current slice (offset 0) */
    uint32_t dlo, dhi;         /* dynamic buffers: bytes written by the game, not yet copied to the slice */
    uint32_t isz;              /* index buffers: bytes per index (0 until asked) */
    uint32_t gen;              /* buffers: locks so far (index ranges remembered for an older one are stale) */
    TexShadow *tsh;            /* textures and surfaces: one guest copy per face and level, kept between locks */
    void *ring[4];             /* large dynamic buffers: DXVK buffers the game's one rotates through on DISCARD */
    uint32_t ring_last[4];     /* the frame each stopped being the current one */
    int ring_i, ring_on;       /* the current one; 1 ring made, -1 not possible */
    void *rb[4];               /* small render targets read back by the CPU: system-memory copies, a ring */
    uint32_t rb_n;             /* readbacks made */
    int rb_open, rb_off;       /* a readback lock is open (no DXVK lock to undo); -1: readback not possible */
    Lock *locks;
    uint32_t vs_hash;          /* vertex shaders: FNV-1a of the game's bytecode (dxvk_aspect.c) */
    int patched;               /* vertex shaders: rewritten to scale the position by c[aspect_reg] */
    int aspect_reg;
    int16_t pos_off, pos_kind; /* vertex declarations: the position's offset and kind (2..4 floats, -4 pretransformed) */
    uint32_t usage;            /* textures: level 0's usage, once asked (usage_known) */
    int usage_known;
    uint32_t bcfmt;            /* a DXT texture / surface made as RGBA8 on a GPU without BC (dxvk_bcemu.c): its format */
} Wrap;

extern const char *const dxb_sig_d3d9[17], *const dxb_sig_device[119], *const dxb_sig_texture[22],
    *const dxb_sig_cube[22], *const dxb_sig_voltex[22], *const dxb_sig_surface[17], *const dxb_sig_volume[11],
    *const dxb_sig_buffer[14], *const dxb_sig_shader[5], *const dxb_sig_query[8], *const dxb_sig_stateblock[6],
    *const dxb_sig_swapchain[10];

int dxb_enabled(void);                                    /* the DXVK library is loaded (USF_DXVK, default on) */
uint32_t dxb_wrap(void *nat, int type);                   /* the guest wrapper of a DXVK object (made once) */
Wrap *dxb_of(uint32_t guest);                             /* NULL if not a wrapper */
void *dxb_nat(uint32_t guest);                            /* DXVK object of a wrapper (NULL for 0) */
uint32_t dxb_device_guest(void);

/* calling DXVK: method `slot` of a native COM object (System V: `this` and integer arguments in registers) */
typedef uint64_t (*DxbFn)(void *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                          uint64_t, uint64_t, uint64_t);
static inline DxbFn dxb_method(void *nat, int slot) { return ((DxbFn *)*(void **)nat)[slot]; }

uint32_t dxb_d3dx_texture(CPU *c, uint32_t device, uint32_t src, uint32_t size, uint32_t levels, uint32_t usage,
                          uint32_t pool, uint32_t info, uint32_t out, int kind);   /* dxvk_d3dx.c */

/* ---- shared between the bridge's files ---- */
#include <pthread.h>
extern uint32_t dxb_gpu_epoch, dxb_dev_guest, dxb_stream_buf[16], dxb_stream_off[16], dxb_stream_stride[16],
    dxb_stream_freq[16], dxb_cur_ib;
extern uint64_t dxb_copied_buf, dxb_copied_tex_in, dxb_copied_tex_out;
extern Wrap *dxb_wraps;
extern pthread_mutex_t dxb_wlock;
void dxb_hput(void *p, uint32_t v);
void dxb_hdel(void *p);
/* dxvk_locks.c */
uint32_t dxb_lock_rect(Wrap *w, int slot, uint64_t face, uint64_t level, uint32_t g_lr, uint32_t g_rect,
                       uint32_t flags, const uint32_t *desc, uint32_t key);
int dxb_lock_readback(Wrap *w, uint32_t g_lr, uint32_t g_rect, uint32_t flags, const uint32_t *desc);
uint32_t dxb_unlock(Wrap *w, int slot, uint32_t key, uint64_t a1, uint64_t a2);
uint32_t dxb_lock_box(Wrap *w, int slot, uint64_t level, uint32_t g_lb, uint32_t g_box, uint32_t flags,
                      uint32_t depth, uint32_t key);
void dxb_ring_free(Wrap *w);
uint32_t dxb_lock_buffer(Wrap *w, uint32_t off, uint32_t size, uint32_t g_pp, uint32_t flags);
uint32_t dxb_unlock_buffer(Wrap *w);
void dxb_flush_range(Wrap *w, uint32_t lo, uint32_t hi);
void dxb_flush_draw(int indexed, uint32_t type, int32_t base, uint32_t first, uint32_t num, uint32_t start_index,
                    uint32_t prims);
/* dxvk_aspect.c: ultrawide 2D */
uint32_t *dxb_aspect_patch(const uint32_t *code, uint32_t *n, uint32_t *n_orig, int *reg);
uint32_t dxb_aspect_hash(const uint32_t *code, uint32_t ntok);
void dxb_aspect_device(uint32_t w, uint32_t h);
void dxb_aspect_frame_end(void);
void dxb_aspect_decl(Wrap *d, uint32_t elems);
void dxb_aspect_track(int slot, CPU *c, uint32_t a);
void dxb_aspect_dirty(void);
int dxb_aspect_before_draw(void *dev, int slot, CPU *c, uint32_t a);
void dxb_aspect_after_draw(void *dev);
/* dxvk_bcemu.c: DXT textures on GPUs without BC formats */
void dxe_probe(void *d3d9);
int dxe_on(void);
int dxe_block(uint32_t f);
uint32_t dxe_create(int slot, uint64_t *x);
uint32_t dxe_format(void);           /* what an emulated DXT texture is made as (ETC2 or A8B8G8R8) */
uint32_t dxe_rows_per_pitch(void);   /* lines per DXVK lock pitch: 1 (ETC2: a block row) or 4 (RGBA8) */
void dxe_decode(uint32_t fmt, const uint8_t *src, uint32_t gp, uint32_t rows, uint8_t *dst, uint32_t np, uint32_t w, uint32_t h);
/* dxvk_present.c */
void dxb_after_present(void *dev, void *chain);
void dxb_movie_draw(void *dev, void *chain);
void dxb_toast_draw(void *dev, void *chain);      /* ach_toast.c: the achievement toast, before Present */

#endif
