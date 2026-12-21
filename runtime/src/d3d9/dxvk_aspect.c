/* Ultrawide for the DXVK bridge: the 2D at its proportions (the 3D is widened by the Hor+ patch, d3d9_device.c).
 *
 * What it does: every vertex shader the game creates is rewritten (vs_2_0 and newer) so that its output position is
 * multiplied by a constant it does not use (x, y scale, 1, 1; c95 down for vs_1_x, c255 down for the others): the
 * writes to oPos go to a free temporary and the shader ends with mul oPos, rT, c#. Per draw the bridge sets that
 * constant by the rules the runtime's old renderer used
 * (runtime/src/vk/vk_draw.c), on a target with the back buffer's height and at least a 16:9 width, when the screen is
 * wider than 16:9:
 *  - Scaleform (its five vertex shaders, known by hash) lays its 1280x720 movie out "no border": scaled to the width
 *    and cut at the top and bottom. It is rescaled to fill the screen stretched (menus; USF_ASPECT_2D=stretch, the
 *    default) or to keep its proportions in the middle (over a 3D scene, and with USF_ASPECT_2D=fit).
 *  - In a frame with a 3D scene (16 or more depth-tested draws), the game's own 2D drawn with an ordinary texture
 *    (HUD, K.O. lettering, subtitles) is narrowed by (16/9)/A about the centre; draws from edge to edge (a cover:
 *    vignette, flash, background), full-screen passes reading render targets and untextured fades are left alone.
 * A scissor rectangle is scaled about the centre with the draw. USF_ASPECT_2D=off: no 2D change.
 * What it does not do: fixed-function draws (left as they are).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d9.h"
#include "dxvk_bridge.h"

extern float g_aspect;                                          /* d3d9_device.c: the screen's aspect (16/9 if not wider) */
const char *usf_env(const char *name);

/* ---- the vertex shader rewrite ---- */
static int rtype(uint32_t t) { return (int)(((t >> 28) & 7) | ((t >> 8) & 0x18)); }
static int no_dest(uint32_t op) {                               /* flow control and declarations: no destination register */
    return op == 0 || (op >= 25 && op <= 31) || op == 38 || op == 39 || (op >= 40 && op <= 45) || op == 96 || op == 47 ||
           op == 48 || op == 81;
}
/* an instruction's parameter count: the length field (vs_2_0 and newer), or for vs_1_x the tokens that follow with
 * bit 31 set (every parameter token has it), def having its four values */
static uint32_t inst_len(const uint32_t *code, uint32_t i, int major) {
    uint32_t op = code[i] & 0xFFFF;
    if (major >= 2) return (code[i] >> 24) & 0xF;
    if (op == 81) return 5;                                     /* def c#, 4 floats */
    if (op == 31) return 2;                                     /* dcl usage, register */
    uint32_t k = 0;
    while (k < 8 && (code[i + 1 + k] & 0x80000000u)) k++;
    return k;
}

/* A new token stream (malloc'ed, *n tokens) whose position is multiplied by c[*reg] (the highest constant the shader
 * does not use: c95 down for vs_1_x, c255 down for the others), or NULL if the shader is left as it is. */
uint32_t *dxb_aspect_patch(const uint32_t *code, uint32_t *n, uint32_t *n_orig, int *reg) {
    if ((code[0] & 0xFFFF0000u) != 0xFFFE0000u) return NULL;
    int major = (int)((code[0] >> 8) & 0xFF), vs3 = major >= 3;
    int pos_type = vs3 ? 6 : 4, pos_num = vs3 ? -1 : 0, maxtemp = -1;
    uint8_t cused[256] = {0};
    uint32_t i = 1;
    while (code[i] != 0x0000FFFFu) {                            /* pass 1: the end, temporaries, constants, oPos */
        uint32_t op = code[i] & 0xFFFF;
        if (op == 0xFFFE) { i += 1 + ((code[i] >> 16) & 0x7FFF); continue; }
        uint32_t len = inst_len(code, i, major);
        if (i + len >= 1u << 16) return NULL;
        if (op == 31) {                                         /* dcl: usage token, register */
            uint32_t u = code[i + 1], r = code[i + 2];
            if (vs3 && rtype(r) == 6 && (u & 0x1F) == 0 && ((u >> 16) & 0xF) == 0) pos_num = (int)(r & 0x7FF);
        } else {
            uint32_t vals = op == 81 || op == 48 ? 4 : op == 47 ? 1 : 0;   /* def / defi / defb carry values */
            for (uint32_t k = 1; k <= len - (len >= vals ? vals : 0); k++) {
                uint32_t t = code[i + k];
                if (rtype(t) == 0 && (int)(t & 0x7FF) > maxtemp) maxtemp = (int)(t & 0x7FF);
                if (rtype(t) == 2 && (t & 0x7FF) < 256) cused[t & 0x7FF] = 1;
            }
        }
        i += 1 + len;
    }
    uint32_t end = i;
    *n_orig = end + 1;
    int temp = maxtemp + 1, c = major >= 2 ? 255 : 95;
    while (c >= 0 && cused[c]) c--;
    if (pos_num < 0 || c < 0 || temp >= (vs3 ? 32 : 12)) return NULL;
    uint32_t *o = malloc((end + 8) * sizeof *o);
    if (!o) return NULL;
    memcpy(o, code, end * sizeof *o);
    for (i = 1; i < end;) {                                     /* pass 2: oPos writes -> rTemp */
        uint32_t op = o[i] & 0xFFFF;
        if (op == 0xFFFE) { i += 1 + ((o[i] >> 16) & 0x7FFF); continue; }
        uint32_t len = inst_len(o, i, major);
        if (!no_dest(op) && len && rtype(o[i + 1]) == pos_type && (int)(o[i + 1] & 0x7FF) == pos_num)
            o[i + 1] = (o[i + 1] & ~(0x70000000u | 0x1800u | 0x7FFu)) | (uint32_t)temp;   /* type 0 = temp */
        i += 1 + len;
    }
    uint32_t pt = ((uint32_t)pos_type & 7) << 28 | ((uint32_t)pos_type & 0x18) << 8;
    o[end] = 5u | (major >= 2 ? 3u << 24 : 0);                  /* mul (vs_1_x: no length field) */
    o[end + 1] = 0x80000000u | pt | 0xF0000u | (uint32_t)pos_num;    /* oPos.xyzw */
    o[end + 2] = 0x80000000u | 0xE40000u | (uint32_t)temp;           /* rTemp.xyzw */
    o[end + 3] = 0x80000000u | 2u << 28 | 0xE40000u | (uint32_t)c;   /* c#.xyzw */
    o[end + 4] = 0x0000FFFFu;
    *n = end + 5;
    *reg = c;
    return o;
}

/* FNV-1a of the game's bytecode, over the length the old renderer measured (d3d9_device.c copy_code: token by token,
 * comments skipped, up to the end token): the same hashes, so its list of Scaleform's shaders holds. */
uint32_t dxb_aspect_hash(const uint32_t *code, uint32_t ntok) {
    (void)ntok;
    uint32_t i = 1;
    for (;;) {
        uint32_t t = code[i];
        if (t == 0x0000FFFFu) { i++; break; }
        if ((t & 0xFFFF) == 0xFFFE) { i += 1 + ((t >> 16) & 0x7FFF); continue; }
        i++;
        if (i > 1 << 20) break;
    }
    uint32_t h = 2166136261u;
    const uint8_t *b = (const uint8_t *)code;
    for (uint32_t k = 0; k < i * 4; k++) { h ^= b[k]; h *= 16777619u; }
    return h ? h : 1;
}
static int is_scaleform(uint32_t h) {
    return h == 0x8359ee0du || h == 0xa5813c47u || h == 0xeeb6de99u || h == 0xa7b69242u || h == 0x1aa52b0du;
}

/* ---- the state the rules need ---- */
static uint32_t bb_w, bb_h, rt_w, rt_h, zenable = 1, ds_bound, scissor_on, fvf, depth_draws, depth_draws_prev;
static int32_t scissor[4];
static uint32_t cur_vs, cur_decl, cur_tex0;
static float vsc[4][4];                                          /* c0..c3 */
static float creg[256][2];                                       /* the scale DXVK has in each register we use */
static uint8_t creg_ok[256];
static int scissor_changed;

static void surface_size(uint32_t guest, uint32_t *w, uint32_t *h) {
    void *s = dxb_nat(guest);
    uint32_t d[8] = {0};
    if (s) dxb_method(s, 12)(s, (uint64_t)(uintptr_t)d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    *w = d[6]; *h = d[7];
}

void dxb_aspect_device(uint32_t w, uint32_t h) {                /* CreateDevice / Reset */
    bb_w = rt_w = w; bb_h = rt_h = h;
    zenable = 1; ds_bound = 1; scissor_on = 0; cur_vs = cur_decl = cur_tex0 = 0;
    memset(creg_ok, 0, sizeof creg_ok);                         /* set again at the next draw */
}
void dxb_aspect_frame_end(void) { depth_draws_prev = depth_draws; depth_draws = 0; }

/* the declaration's position: offset and kind (2..4 floats, or -4 pretransformed), from D3DVERTEXELEMENT9s */
void dxb_aspect_decl(Wrap *d, uint32_t elems) {
    if (!d) return;
    d->pos_kind = 0;
    for (uint32_t e = elems; R16(e) != 0xFF && e < elems + 64 * 8; e += 8) {
        uint32_t stream = R16(e), off = R16(e + 2), type = R8(e + 4), usage = R8(e + 6), idx = R8(e + 7);
        if (stream || idx || (usage != 0 && usage != 9) || type > 3) continue;
        d->pos_off = (int16_t)off;
        d->pos_kind = (int16_t)(usage == 9 ? -4 : (int)type + 1);
    }
}

/* before a device method is called: what it changes */
void dxb_aspect_track(int slot, CPU *c, uint32_t a) {
    (void)c;
    switch (slot) {
    case 37: if (ARG(1) == 0) { if (ARG(2)) surface_size(ARG(2), &rt_w, &rt_h); } break;   /* SetRenderTarget(0, s) */
    case 39: ds_bound = ARG(1) != 0; break;                                                /* SetDepthStencilSurface */
    case 57: if (ARG(1) == 7) zenable = ARG(2); else if (ARG(1) == 174) scissor_on = ARG(2); break;   /* SetRenderState */
    case 75: if (ARG(1)) for (int k = 0; k < 4; k++) scissor[k] = (int32_t)R32(ARG(1) + 4 * k); break;
    case 65: if (ARG(1) == 0) cur_tex0 = ARG(2); break;                                    /* SetTexture(0, t) */
    case 87: cur_decl = ARG(1); fvf = 0; break;                                            /* SetVertexDeclaration */
    case 89: fvf = ARG(1); cur_decl = 0; break;                                            /* SetFVF */
    case 92: cur_vs = ARG(1); break;                                                       /* SetVertexShader */
    case 94: {                                                                             /* SetVertexShaderConstantF */
        uint32_t s = ARG(1), n = ARG(3);
        for (uint32_t r = s; r < s + n && r < 4; r++) memcpy(vsc[r], HOST(ARG(2) + (r - s) * 16), 16);
        for (uint32_t r = s; r < s + n && r < 256; r++) creg_ok[r] = 0;
        break;
    }
    }
}
void dxb_aspect_dirty(void) { memset(creg_ok, 0, sizeof creg_ok); }   /* a state block was applied */

static uint32_t vcount(uint32_t type, uint32_t prims) {
    switch (type) { case 1: return prims; case 2: return prims * 2; case 3: return prims + 1; case 4: return prims * 3;
                    default: return prims + 2; }
}
/* a draw from edge to edge of the target: its positions through c0 and c3 (or in pixels, pretransformed) */
static int is_cover(uint32_t base, uint32_t stride, uint32_t nv) {
    int kind = 0, off = 0;
    Wrap *d = dxb_of(cur_decl);
    if (d) { kind = d->pos_kind; off = d->pos_off; }
    else if (fvf) { kind = (fvf & 0xE) == 4 ? -4 : (fvf & 0xE) == 2 ? 3 : 0; }
    if (!kind || !base || !stride || !nv || nv > 64) return 0;
    float mn = 1e9f, mx = -1e9f;
    for (uint32_t v = 0; v < nv; v++) {
        float p[4] = {0, 0, 0, 1};
        memcpy(p, HOST(base + v * stride + (uint32_t)off), (size_t)(kind < 0 ? 4 : kind) * 4);
        float x;
        if (kind < 0) x = rt_w ? p[0] / (float)rt_w * 2 - 1 : 0;
        else {
            float w = p[0] * vsc[3][0] + p[1] * vsc[3][1] + p[2] * vsc[3][2] + p[3] * vsc[3][3];
            if (w == 0) return 0;
            x = (p[0] * vsc[0][0] + p[1] * vsc[0][1] + p[2] * vsc[0][2] + p[3] * vsc[0][3]) / w;
        }
        if (x < mn) mn = x;
        if (x > mx) mx = x;
    }
    return mn <= -0.97f && mx >= 0.97f;
}
static int is_target_texture(uint32_t guest) {                  /* the texture is a render target (or depth) */
    Wrap *t = dxb_of(guest);
    if (!t || (t->type != DXB_TEXTURE && t->type != DXB_CUBE)) return 0;
    if (!t->usage_known) {
        uint32_t d[8] = {0};
        dxb_method(t->nat, 17)(t->nat, 0, (uint64_t)(uintptr_t)d, 0, 0, 0, 0, 0, 0, 0, 0, 0);   /* GetLevelDesc(0) */
        t->usage = d[2]; t->usage_known = 1;
    }
    return (t->usage & 3u) != 0;
}

/* the draw's vertices in guest memory (for the cover test) */
static void draw_vertices(int slot, CPU *c, uint32_t a, uint32_t *base, uint32_t *stride, uint32_t *nv) {
    *base = *stride = *nv = 0;
    if (slot == 83) { *base = ARG(3); *stride = ARG(4); *nv = vcount(ARG(1), ARG(2)); return; }
    if (slot == 84) { *stride = ARG(8); *base = ARG(7) + ARG(2) * *stride; *nv = ARG(3); return; }
    Wrap *v = dxb_of(dxb_stream_buf[0]);
    if (!v || !v->shadow) return;
    *stride = dxb_stream_stride[0];
    uint32_t first = slot == 81 ? ARG(2) : ARG(2) + ARG(3), n = slot == 81 ? vcount(ARG(1), ARG(3)) : ARG(4);
    if (dxb_stream_off[0] + (uint64_t)(first + n) * *stride > v->shadow_size) return;
    *base = v->shadow + dxb_stream_off[0] + first * *stride;
    *nv = n;
    (void)c;
}

/* before a draw: the scale constant and the scissor for this draw; 1 if the scissor was changed (restore it after) */
int dxb_aspect_before_draw(void *dev, int slot, CPU *c, uint32_t a) {
    float sx = 1, sy = 1;
    int depth = zenable && ds_bound;
    if (depth) depth_draws++;
    const char *m = usf_env("USF_ASPECT_2D");
    Wrap *vs = dxb_of(cur_vs);
    if (g_aspect >= 16.0f / 9.0f + 0.002f && !depth && rt_h == bb_h && (uint64_t)rt_w * 9 * 100 >= (uint64_t)rt_h * 16 * 98 &&
        vs && vs->patched && !(m && !strcmp(m, "off"))) {
        int scene = depth_draws_prev >= 16 || depth_draws >= 16;
        if (is_scaleform(vs->vs_hash)) {
            if (rt_w == bb_w) {
                float fx = (float)rt_w / 1280.0f, fy = (float)rt_h / 720.0f, nb = fx > fy ? fx : fy;
                if (scene || (m && !strcmp(m, "fit"))) sx = sy = (fx < fy ? fx : fy) / nb;
                else { sx = fx / nb; sy = fy / nb; }
            }
        } else if (scene && cur_tex0 && !is_target_texture(cur_tex0)) {
            uint32_t base, stride, nv;
            draw_vertices(slot, c, a, &base, &stride, &nv);
            if (!is_cover(base, stride, nv)) sx = (16.0f / 9.0f) / g_aspect;
        }
    }
    if (usf_env("USF_ASPECT_LOG")) {                            /* (analysis) one line per vertex shader seen */
        static uint32_t seen[256];
        static int nseen;
        uint32_t h = vs ? vs->vs_hash : 0;
        int k = 0;
        while (k < nseen && seen[k] != h) k++;
        if (k == nseen && nseen < 256) {
            seen[nseen++] = h;
            fprintf(stderr, "usf: aspect: vs %08x patched %d rt %ux%u bb %ux%u depth %d tex0 %08x scale %.3f %.3f (g_aspect %.3f)\n",
                    h, vs ? vs->patched : -1, rt_w, rt_h, bb_w, bb_h, depth, cur_tex0, sx, sy, g_aspect);
        }
    }
    if (vs && vs->patched) {
        int r = vs->aspect_reg & 255;
        if (!creg_ok[r] || creg[r][0] != sx || creg[r][1] != sy) {
            float k[4] = {sx, sy, 1, 1};
            dxb_method(dev, 94)(dev, (uint64_t)r, (uint64_t)(uintptr_t)k, 1, 0, 0, 0, 0, 0, 0, 0, 0);
            creg[r][0] = sx; creg[r][1] = sy; creg_ok[r] = 1;
        }
    }
    scissor_changed = 0;
    if (scissor_on && (sx != 1 || sy != 1)) {
        float cx = rt_w * 0.5f, cy = rt_h * 0.5f;
        int32_t r[4] = {(int32_t)(cx + (scissor[0] - cx) * sx), (int32_t)(cy + (scissor[1] - cy) * sy),
                        (int32_t)(cx + (scissor[2] - cx) * sx), (int32_t)(cy + (scissor[3] - cy) * sy)};
        dxb_method(dev, 75)(dev, (uint64_t)(uintptr_t)r, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        scissor_changed = 1;
    }
    return scissor_changed;
}
void dxb_aspect_after_draw(void *dev) {
    if (!scissor_changed) return;
    dxb_method(dev, 75)(dev, (uint64_t)(uintptr_t)scissor, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    scissor_changed = 0;
}
