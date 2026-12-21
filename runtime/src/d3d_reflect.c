/*
 * d3d_reflect.c - Clean-room DXBC parser and ID3D11ShaderReflection COM implementation
 * for D3DCOMPILER_43.dll / D3DCOMPILER_47.dll!D3DReflect.
 *
 * Parses standard DXBC container chunks (RDEF/RD11, ISGN/ISG1, OSGN/OSG5/OSG1,
 * PCSG/PSG1, STAT) and exposes ID3D11ShaderReflection, ID3D11ShaderReflectionConstantBuffer,
 * ID3D11ShaderReflectionVariable, and ID3D11ShaderReflectionType with Win64 ABI layouts.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define S_OK_         0x00000000u
#define E_FAIL_       0x80004005u
#define E_INVALIDARG_ 0x80070057u
#define E_NOINTERFACE_ 0x80004002u
#define E_POINTER_    0x80004003u

static inline uint16_t u16le(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline const char *cstr_at(const uint8_t *base, size_t len, uint32_t off) {
    if (!base || off >= len) return "";
    /* verify NUL terminated inside chunk */
    if (!memchr(base + off, 0, len - off)) return "";
    return (const char *)(base + off);
}

/* ---- Forward declarations & COM objects ---- */
typedef struct WdRefl WdRefl;
typedef struct WdReflCB WdReflCB;
typedef struct WdReflVar WdReflVar;
typedef struct WdReflType WdReflType;

typedef struct {
    const char *name;
    uint32_t type;
    uint32_t bind_point;
    uint32_t bind_count;
    uint32_t flags;
    uint32_t return_type;
    uint32_t dimension;
    uint32_t num_samples;
} wd_rb_t;

typedef struct {
    const char *semantic_name;
    uint32_t semantic_index;
    uint32_t reg;
    uint32_t sys_val_type;
    uint32_t comp_type;
    uint8_t mask;
    uint8_t rw_mask;
    uint32_t stream;
} wd_sig_t;

typedef struct {
    const char *name;
    uint32_t offset;
    WdReflType *type;
} wd_member_t;

struct WdReflType {
    uint64_t *vtbl;
    int valid;
    uint32_t rdef_off;
    uint32_t var_class;
    uint32_t var_type;
    uint32_t rows;
    uint32_t cols;
    uint32_t elements;
    uint32_t member_count;
    uint32_t offset;
    const char *name;
    wd_member_t *members;
    WdReflType *next_alloc;
};

struct WdReflVar {
    uint64_t *vtbl;
    int valid;
    const char *name;
    uint32_t start_offset;
    uint32_t size;
    uint32_t flags;
    void *default_value;
    uint32_t start_tex;
    uint32_t tex_size;
    uint32_t start_samp;
    uint32_t samp_size;
    WdReflType *type;
    WdReflCB *cb;
};

struct WdReflCB {
    uint64_t *vtbl;
    int valid;
    const char *name;
    uint32_t type;
    uint32_t var_count;
    uint32_t size;
    uint32_t flags;
    WdReflVar *vars;
};

struct WdRefl {
    uint64_t *vtbl;
    int32_t refcount;
    uint8_t *dxbc;
    size_t dxbc_len;

    /* RDEF header */
    uint32_t version;
    const char *creator;
    uint32_t flags;
    uint32_t iface_slots;

    /* STAT fields */
    uint32_t stat_insns, stat_temp_reg, stat_temp_arr, stat_def, stat_dcl;
    uint32_t stat_tex_norm, stat_tex_load, stat_tex_comp, stat_tex_bias, stat_tex_grad;
    uint32_t stat_flt, stat_int, stat_uint, stat_sfc, stat_dfc, stat_macro, stat_arr;
    uint32_t stat_cut, stat_emit, stat_gs_topo, stat_gs_max_v, stat_input_prim;
    uint32_t stat_gs_inst, stat_ctrl_pts, stat_hs_out_prim, stat_hs_part, stat_tess_dom;
    uint32_t stat_barrier, stat_interlocked, stat_tex_store;
    uint32_t stat_mov, stat_movc, stat_conv, stat_bit;

    uint32_t cb_count;
    WdReflCB *cbs;
    uint32_t rb_count;
    wd_rb_t *rbs;
    uint32_t in_count;
    wd_sig_t *ins;
    uint32_t out_count;
    wd_sig_t *outs;
    uint32_t pc_count;
    wd_sig_t *pcs;
    WdReflType *types_head;
};

static uint64_t g_refl_vtbl[22];
static uint64_t g_cb_vtbl[3];
static uint64_t g_var_vtbl[4];
static uint64_t g_type_vtbl[11];

static WdReflType g_invalid_type = { g_type_vtbl, 0 };
static WdReflVar  g_invalid_var  = { g_var_vtbl,  0 };
static WdReflCB   g_invalid_cb   = { g_cb_vtbl,   0 };

/* Standard HLSL basic type name fallback when RDEF omits a type name (SM4 or basic scalars/vectors/matrices) */
static const char *fallback_type_name(uint32_t vclass, uint32_t vtype, uint32_t rows, uint32_t cols)
{
    static const char *const base[] = {
        "void", "bool", "int", "float", "string", "texture", "texture1D", "texture2D", "texture3D", "textureCube",
        "sampler", "sampler1D", "sampler2D", "sampler3D", "samplerCUBE", "pixelshader", "vertexshader",
        "pixelfragment", "vertexfragment", "uint", "uint8"
    };
    const char *b = (vtype < sizeof(base) / sizeof(base[0])) ? base[vtype] : "float";
    if (vclass == 0 /* SCALAR */) return b;
    if (vclass == 1 /* VECTOR */) {
        if (vtype == 3 /* float */) {
            if (cols == 2) return "float2";
            if (cols == 3) return "float3";
            if (cols == 4) return "float4";
        } else if (vtype == 2 /* int */) {
            if (cols == 2) return "int2";
            if (cols == 3) return "int3";
            if (cols == 4) return "int4";
        } else if (vtype == 19 /* uint */) {
            if (cols == 2) return "uint2";
            if (cols == 3) return "uint3";
            if (cols == 4) return "uint4";
        } else if (vtype == 1 /* bool */) {
            if (cols == 2) return "bool2";
            if (cols == 3) return "bool3";
            if (cols == 4) return "bool4";
        }
        return b;
    }
    if (vclass == 2 || vclass == 3 /* MATRIX_ROWS / MATRIX_COLUMNS */) {
        if (vtype == 3) {
            if (rows == 4 && cols == 4) return "float4x4";
            if (rows == 3 && cols == 4) return "float3x4";
            if (rows == 4 && cols == 3) return "float4x3";
            if (rows == 3 && cols == 3) return "float3x3";
            if (rows == 2 && cols == 4) return "float2x4";
            if (rows == 2 && cols == 2) return "float2x2";
        }
        return "float4x4";
    }
    if (vclass == 5 /* STRUCT */) return "struct";
    return b;
}

/* ---- Type parser (recursive with cycle protection via rdef_off lookup) ---- */
static WdReflType *parse_type(WdRefl *r, const uint8_t *rdef, size_t rdef_len,
                              uint32_t off, uint32_t type_stride, uint32_t member_offset, int depth)
{
    if (!off || (size_t)off >= rdef_len || (size_t)off + 16 > rdef_len || depth > 16) return &g_invalid_type;
    for (WdReflType *it = r->types_head; it; it = it->next_alloc) {
        if (it->rdef_off == off && it->offset == member_offset) return it;
    }
    WdReflType *t = (WdReflType *)calloc(1, sizeof(WdReflType));
    if (!t) return &g_invalid_type;
    t->vtbl = g_type_vtbl;
    t->valid = 1;
    t->rdef_off = off;
    t->offset = member_offset;
    t->next_alloc = r->types_head;
    r->types_head = t;

    const uint8_t *p = rdef + off;
    t->var_class    = u16le(p + 0);
    t->var_type     = u16le(p + 2);
    t->rows         = u16le(p + 4);
    t->cols         = u16le(p + 6);
    t->elements     = u16le(p + 8);
    t->member_count = u16le(p + 10);
    uint32_t mem_off = u32le(p + 12);
    if (type_stride >= 36 && (size_t)off + 36 <= rdef_len) {
        uint32_t name_off = u32le(p + 32);
        t->name = name_off ? cstr_at(rdef, rdef_len, name_off) : NULL;
    }
    if (!t->name || !t->name[0])
        t->name = fallback_type_name(t->var_class, t->var_type, t->rows, t->cols);
    if (t->member_count > 0 && mem_off > 0 && (size_t)mem_off + (size_t)t->member_count * 12 <= rdef_len) {
        t->members = (wd_member_t *)calloc(t->member_count, sizeof(wd_member_t));
        if (t->members) {
            for (uint32_t i = 0; i < t->member_count; i++) {
                const uint8_t *mp = rdef + mem_off + (size_t)i * 12;
                uint32_t mn = u32le(mp + 0);
                uint32_t mt = u32le(mp + 4);
                uint32_t mo = u32le(mp + 8);
                t->members[i].name = cstr_at(rdef, rdef_len, mn);
                t->members[i].offset = mo;
                t->members[i].type = parse_type(r, rdef, rdef_len, mt, type_stride, mo, depth + 1);
            }
        } else {
            t->member_count = 0;
        }
    } else {
        t->member_count = 0;
    }
    return t;
}

static void parse_sig_chunk(const uint8_t *chunk, size_t clen, uint32_t fourcc,
                            wd_sig_t **out_arr, uint32_t *out_cnt)
{
    if (clen < 8) return;
    uint32_t cnt = u32le(chunk + 0);
    if (cnt == 0 || cnt > 256) return;
    /* ISGN/OSGN/PCSG: 24 bytes/entry; OSG5: 28 bytes (stream first); ISG1/OSG1/PSG1: 32 bytes (stream first, minprec last) */
    int has_stream = (fourcc == 0x3547534Fu /* OSG5 */ || fourcc == 0x31475349u /* ISG1 */ ||
                      fourcc == 0x3147534Fu /* OSG1 */ || fourcc == 0x31475350u /* PSG1 */);
    size_t stride = (fourcc == 0x31475349u || fourcc == 0x3147534Fu || fourcc == 0x31475350u) ? 32 :
                    (fourcc == 0x3547534Fu) ? 28 : 24;
    if (8 + (size_t)cnt * stride > clen) return;
    wd_sig_t *arr = (wd_sig_t *)calloc(cnt, sizeof(wd_sig_t));
    if (!arr) return;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *e = chunk + 8 + (size_t)i * stride;
        if (has_stream) {
            arr[i].stream = u32le(e + 0);
            e += 4;
        } else {
            arr[i].stream = 0;
        }
        arr[i].semantic_name  = cstr_at(chunk, clen, u32le(e + 0));
        arr[i].semantic_index = u32le(e + 4);
        arr[i].sys_val_type   = u32le(e + 8);
        arr[i].comp_type      = u32le(e + 12);
        arr[i].reg            = u32le(e + 16);
        arr[i].mask           = e[20];
        arr[i].rw_mask        = e[21];
    }
    *out_arr = arr;
    *out_cnt = cnt;
}

static void parse_rdef(WdRefl *r, const uint8_t *rdef, size_t rlen)
{
    if (rlen < 28) return;
    uint32_t cb_cnt = u32le(rdef + 0);
    uint32_t cb_off = u32le(rdef + 4);
    uint32_t rb_cnt = u32le(rdef + 8);
    uint32_t rb_off = u32le(rdef + 12);
    uint8_t minor = rdef[16], major = rdef[17];
    uint16_t ptype = u16le(rdef + 18);
    r->version = ((uint32_t)ptype << 16) | (((uint32_t)major & 0xFu) << 4) | ((uint32_t)minor & 0xFu);
    r->flags = u32le(rdef + 20);
    r->creator = cstr_at(rdef, rlen, u32le(rdef + 24));

    uint32_t cb_stride = 24, rb_stride = 32, var_stride = 24, type_stride = 16;
    if (rlen >= 60 && u32le(rdef + 28) == 0x31314452u /* "RD11" */) {
        /* RD11 extended header:
         * +32: header_size (0x3c)
         * +36: cb_stride   (0x18 = 24)
         * +40: rb_stride   (0x20 = 32)
         * +44: var_stride  (0x28 = 40)
         * +48: type_stride (0x24 = 36)
         * +52: member_stride (0x0c = 12)
         * +56: interface_slot_count */
        cb_stride   = u32le(rdef + 36);
        rb_stride   = u32le(rdef + 40);
        var_stride  = u32le(rdef + 44);
        type_stride = u32le(rdef + 48);
        r->iface_slots = u32le(rdef + 56);
        if (cb_stride < 24) cb_stride = 24;
        if (rb_stride < 32) rb_stride = 32;
        if (var_stride < 24) var_stride = 24;
        if (type_stride < 16) type_stride = 16;
    }

    if (rb_cnt > 0 && rb_cnt <= 512 && rb_off > 0 && (size_t)rb_off + (size_t)rb_cnt * rb_stride <= rlen) {
        r->rbs = (wd_rb_t *)calloc(rb_cnt, sizeof(wd_rb_t));
        if (r->rbs) {
            r->rb_count = rb_cnt;
            for (uint32_t i = 0; i < rb_cnt; i++) {
                const uint8_t *e = rdef + rb_off + (size_t)i * rb_stride;
                r->rbs[i].name        = cstr_at(rdef, rlen, u32le(e + 0));
                r->rbs[i].type        = u32le(e + 4);
                r->rbs[i].return_type = u32le(e + 8);
                r->rbs[i].dimension   = u32le(e + 12);
                r->rbs[i].num_samples = u32le(e + 16);
                r->rbs[i].bind_point  = u32le(e + 20);
                r->rbs[i].bind_count  = u32le(e + 24);
                r->rbs[i].flags       = u32le(e + 28);
            }
        }
    }

    if (cb_cnt > 0 && cb_cnt <= 256 && cb_off > 0 && (size_t)cb_off + (size_t)cb_cnt * cb_stride <= rlen) {
        r->cbs = (WdReflCB *)calloc(cb_cnt, sizeof(WdReflCB));
        if (r->cbs) {
            r->cb_count = cb_cnt;
            for (uint32_t i = 0; i < cb_cnt; i++) {
                const uint8_t *e = rdef + cb_off + (size_t)i * cb_stride;
                WdReflCB *cb = &r->cbs[i];
                cb->vtbl      = g_cb_vtbl;
                cb->valid     = 1;
                cb->name      = cstr_at(rdef, rlen, u32le(e + 0));
                cb->var_count = u32le(e + 4);
                uint32_t voff = u32le(e + 8);
                cb->size      = u32le(e + 12);
                cb->flags     = u32le(e + 16);
                cb->type      = u32le(e + 20);
                if (cb->var_count > 0 && cb->var_count <= 4096 && voff > 0 &&
                    (size_t)voff + (size_t)cb->var_count * var_stride <= rlen) {
                    cb->vars = (WdReflVar *)calloc(cb->var_count, sizeof(WdReflVar));
                    if (cb->vars) {
                        for (uint32_t v = 0; v < cb->var_count; v++) {
                            const uint8_t *ve = rdef + voff + (size_t)v * var_stride;
                            WdReflVar *var = &cb->vars[v];
                            var->vtbl         = g_var_vtbl;
                            var->valid        = 1;
                            var->cb           = cb;
                            var->name         = cstr_at(rdef, rlen, u32le(ve + 0));
                            var->start_offset = u32le(ve + 4);
                            var->size         = u32le(ve + 8);
                            var->flags        = u32le(ve + 12);
                            uint32_t toff     = u32le(ve + 16);
                            uint32_t dvoff    = u32le(ve + 20);
                            if (dvoff > 0 && (size_t)dvoff + var->size <= rlen)
                                var->default_value = (void *)(rdef + dvoff);
                            if (var_stride >= 40) {
                                var->start_tex  = u32le(ve + 24);
                                var->tex_size   = u32le(ve + 28);
                                var->start_samp = u32le(ve + 32);
                                var->samp_size  = u32le(ve + 36);
                            } else {
                                var->start_tex = 0xFFFFFFFFu;
                                var->start_samp = 0xFFFFFFFFu;
                            }
                            var->type = parse_type(r, rdef, rlen, toff, type_stride, 0, 0);
                        }
                    } else {
                        cb->var_count = 0;
                    }
                } else {
                    cb->var_count = 0;
                }
            }
        }
    }
}

static void parse_stat(WdRefl *r, const uint8_t *s, size_t slen)
{
    if (slen < 116) return;
    r->stat_insns    = u32le(s + 0);
    r->stat_temp_reg = u32le(s + 4);
    r->stat_def      = u32le(s + 8);
    r->stat_dcl      = u32le(s + 12);
    r->stat_flt      = u32le(s + 16);
    r->stat_int      = u32le(s + 20);
    r->stat_uint     = u32le(s + 24);
    r->stat_sfc      = u32le(s + 28);
    r->stat_dfc      = u32le(s + 32);
    r->stat_macro    = u32le(s + 36);
    r->stat_temp_arr = u32le(s + 40);
    r->stat_arr      = u32le(s + 44);
    r->stat_cut      = u32le(s + 48);
    r->stat_emit     = u32le(s + 52);
    r->stat_gs_topo  = u32le(s + 56);
    r->stat_gs_max_v = u32le(s + 60);
    r->stat_tex_norm = u32le(s + 68);
    r->stat_tex_load = u32le(s + 72);
    r->stat_tex_comp = u32le(s + 76);
    r->stat_tex_bias = u32le(s + 80);
    r->stat_tex_grad = u32le(s + 84);
    r->stat_mov      = u32le(s + 88);
    r->stat_movc     = u32le(s + 92);
    r->stat_conv     = u32le(s + 96);
    r->stat_bit      = u32le(s + 104);
    r->stat_input_prim = u32le(s + 108);
    if (slen >= 148) {
        r->stat_gs_inst     = u32le(s + 116);
        r->stat_ctrl_pts    = u32le(s + 120);
        r->stat_hs_out_prim = u32le(s + 124);
        r->stat_hs_part     = u32le(s + 128);
        r->stat_tess_dom    = u32le(s + 132);
        r->stat_barrier     = u32le(s + 136);
        r->stat_interlocked = u32le(s + 140);
        r->stat_tex_store   = u32le(s + 144);
    }
}

static void free_refl(WdRefl *r)
{
    if (!r) return;
    if (r->cbs) {
        for (uint32_t i = 0; i < r->cb_count; i++) free(r->cbs[i].vars);
        free(r->cbs);
    }
    WdReflType *t = r->types_head;
    while (t) {
        WdReflType *n = t->next_alloc;
        free(t->members);
        free(t);
        t = n;
    }
    free(r->rbs);
    free(r->ins);
    free(r->outs);
    free(r->pcs);
    free(r->dxbc);
    free(r);
}

/* ---- ID3D11ShaderReflectionType methods ---- */
static void type_GetDesc_(CPU *c)
{
    WdReflType *t = (WdReflType *)AP(0);
    uint64_t out = A(1);
    if (!out) { RET(E_FAIL_); }
    if (!t || !t->valid) {
        memset((void *)(uintptr_t)out, 0, 40);
        wr64(out + 32, (uint64_t)(uintptr_t)"");
        RET(E_FAIL_);
    }
    wr32(out + 0,  t->var_class);
    wr32(out + 4,  t->var_type);
    wr32(out + 8,  t->rows);
    wr32(out + 12, t->cols);
    wr32(out + 16, t->elements);
    wr32(out + 20, t->member_count);
    wr32(out + 24, t->offset);
    wr32(out + 28, 0);
    wr64(out + 32, (uint64_t)(uintptr_t)(t->name ? t->name : ""));
    RET(S_OK_);
}
static void type_GetMemberTypeByIndex_(CPU *c)
{
    WdReflType *t = (WdReflType *)AP(0);
    uint32_t idx = AU(1);
    if (!t || !t->valid || idx >= t->member_count) { RET((uint64_t)(uintptr_t)&g_invalid_type); }
    RET((uint64_t)(uintptr_t)t->members[idx].type);
}
static void type_GetMemberTypeByName_(CPU *c)
{
    WdReflType *t = (WdReflType *)AP(0);
    const char *nm = (const char *)AP(1);
    if (!t || !t->valid || !nm) { RET((uint64_t)(uintptr_t)&g_invalid_type); }
    for (uint32_t i = 0; i < t->member_count; i++)
        if (t->members[i].name && !strcmp(t->members[i].name, nm)) { RET((uint64_t)(uintptr_t)t->members[i].type); }
    RET((uint64_t)(uintptr_t)&g_invalid_type);
}
static void type_GetMemberTypeName_(CPU *c)
{
    WdReflType *t = (WdReflType *)AP(0);
    uint32_t idx = AU(1);
    if (!t || !t->valid || idx >= t->member_count) { RET(0); }
    RET((uint64_t)(uintptr_t)t->members[idx].name);
}
static void type_IsEqual_(CPU *c)
{
    WdReflType *a = (WdReflType *)AP(0), *b = (WdReflType *)AP(1);
    if (!a || !b || !a->valid || !b->valid) { RET(E_FAIL_); }
    if (a == b || (a->var_class == b->var_class && a->var_type == b->var_type &&
                   a->rows == b->rows && a->cols == b->cols && a->elements == b->elements &&
                   a->member_count == b->member_count)) { RET(S_OK_); }
    RET(1); /* S_FALSE */
}
static void type_GetSubType_(CPU *c) { RET((uint64_t)(uintptr_t)&g_invalid_type); }
static void type_GetBaseClass_(CPU *c) { RET(0); }
static void type_GetNumInterfaces_(CPU *c) { RET(0); }
static void type_GetInterfaceByIndex_(CPU *c) { RET((uint64_t)(uintptr_t)&g_invalid_type); }
static void type_IsOfType_(CPU *c) { RET(1); }
static void type_ImplementsInterface_(CPU *c) { RET(1); }

/* ---- ID3D11ShaderReflectionVariable methods ---- */
static void var_GetDesc_(CPU *c)
{
    WdReflVar *v = (WdReflVar *)AP(0);
    uint64_t out = A(1);
    if (!v || !v->valid || !out) { RET(E_FAIL_); }
    wr64(out + 0,  (uint64_t)(uintptr_t)v->name);
    wr32(out + 8,  v->start_offset);
    wr32(out + 12, v->size);
    wr32(out + 16, v->flags);
    wr32(out + 20, 0);
    wr64(out + 24, (uint64_t)(uintptr_t)v->default_value);
    wr32(out + 32, v->start_tex);
    wr32(out + 36, v->tex_size);
    wr32(out + 40, v->start_samp);
    wr32(out + 44, v->samp_size);
    RET(S_OK_);
}
static void var_GetType_(CPU *c)
{
    WdReflVar *v = (WdReflVar *)AP(0);
    if (!v || !v->valid || !v->type) { RET((uint64_t)(uintptr_t)&g_invalid_type); }
    RET((uint64_t)(uintptr_t)v->type);
}
static void var_GetBuffer_(CPU *c)
{
    WdReflVar *v = (WdReflVar *)AP(0);
    if (!v || !v->valid || !v->cb) { RET((uint64_t)(uintptr_t)&g_invalid_cb); }
    RET((uint64_t)(uintptr_t)v->cb);
}
static void var_GetInterfaceSlot_(CPU *c) { RET(0xFFFFFFFFu); }

/* ---- ID3D11ShaderReflectionConstantBuffer methods ---- */
static void cb_GetDesc_(CPU *c)
{
    WdReflCB *cb = (WdReflCB *)AP(0);
    uint64_t out = A(1);
    if (!cb || !cb->valid || !out) { RET(E_FAIL_); }
    wr64(out + 0,  (uint64_t)(uintptr_t)cb->name);
    wr32(out + 8,  cb->type);
    wr32(out + 12, cb->var_count);
    wr32(out + 16, cb->size);
    wr32(out + 20, cb->flags);
    RET(S_OK_);
}
static void cb_GetVariableByIndex_(CPU *c)
{
    WdReflCB *cb = (WdReflCB *)AP(0);
    uint32_t idx = AU(1);
    if (!cb || !cb->valid || idx >= cb->var_count) { RET((uint64_t)(uintptr_t)&g_invalid_var); }
    RET((uint64_t)(uintptr_t)&cb->vars[idx]);
}
static void cb_GetVariableByName_(CPU *c)
{
    WdReflCB *cb = (WdReflCB *)AP(0);
    const char *nm = (const char *)AP(1);
    if (!cb || !cb->valid || !nm) { RET((uint64_t)(uintptr_t)&g_invalid_var); }
    for (uint32_t i = 0; i < cb->var_count; i++)
        if (cb->vars[i].name && !strcmp(cb->vars[i].name, nm)) { RET((uint64_t)(uintptr_t)&cb->vars[i]); }
    RET((uint64_t)(uintptr_t)&g_invalid_var);
}

/* ---- ID3D11ShaderReflection methods ---- */
static void refl_QueryInterface_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    if (!r || !A(2)) { RET(E_POINTER_); }
    __atomic_add_fetch(&r->refcount, 1, __ATOMIC_RELAXED);
    wr64(A(2), (uint64_t)(uintptr_t)r);
    RET(S_OK_);
}
static void refl_AddRef_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    RET(r ? (uint32_t)__atomic_add_fetch(&r->refcount, 1, __ATOMIC_RELAXED) : 0);
}
static void refl_Release_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    if (!r) { RET(0); }
    int32_t rc = __atomic_sub_fetch(&r->refcount, 1, __ATOMIC_ACQ_REL);
    if (rc <= 0) { free_refl(r); RET(0); }
    RET((uint32_t)rc);
}
static void refl_GetDesc_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint64_t o = A(1);
    if (!r || !o) { RET(E_INVALIDARG_); }
    memset((void *)(uintptr_t)o, 0, 160);
    wr32(o + 0,   r->version);
    wr64(o + 8,   (uint64_t)(uintptr_t)(r->creator ? r->creator : ""));
    wr32(o + 16,  r->flags);
    wr32(o + 20,  r->cb_count);
    wr32(o + 24,  r->rb_count);
    wr32(o + 28,  r->in_count);
    wr32(o + 32,  r->out_count);
    wr32(o + 36,  r->stat_insns);
    wr32(o + 40,  r->stat_temp_reg);
    wr32(o + 44,  r->stat_temp_arr);
    wr32(o + 48,  r->stat_def);
    wr32(o + 52,  r->stat_dcl);
    wr32(o + 56,  r->stat_tex_norm);
    wr32(o + 60,  r->stat_tex_load);
    wr32(o + 64,  r->stat_tex_comp);
    wr32(o + 68,  r->stat_tex_bias);
    wr32(o + 72,  r->stat_tex_grad);
    wr32(o + 76,  r->stat_flt);
    wr32(o + 80,  r->stat_int);
    wr32(o + 84,  r->stat_uint);
    wr32(o + 88,  r->stat_sfc);
    wr32(o + 92,  r->stat_dfc);
    wr32(o + 96,  r->stat_macro);
    wr32(o + 100, r->stat_arr);
    wr32(o + 104, r->stat_cut);
    wr32(o + 108, r->stat_emit);
    wr32(o + 112, r->stat_gs_topo);
    wr32(o + 116, r->stat_gs_max_v);
    wr32(o + 120, r->stat_input_prim);
    wr32(o + 124, r->pc_count);
    wr32(o + 128, r->stat_gs_inst);
    wr32(o + 132, r->stat_ctrl_pts);
    wr32(o + 136, r->stat_hs_out_prim);
    wr32(o + 140, r->stat_hs_part);
    wr32(o + 144, r->stat_tess_dom);
    wr32(o + 148, r->stat_barrier);
    wr32(o + 152, r->stat_interlocked);
    wr32(o + 156, r->stat_tex_store);
    RET(S_OK_);
}
static void refl_GetCBByIndex_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint32_t idx = AU(1);
    if (!r || idx >= r->cb_count) { RET((uint64_t)(uintptr_t)&g_invalid_cb); }
    RET((uint64_t)(uintptr_t)&r->cbs[idx]);
}
static void refl_GetCBByName_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    const char *nm = (const char *)AP(1);
    if (!r || !nm) { RET((uint64_t)(uintptr_t)&g_invalid_cb); }
    for (uint32_t i = 0; i < r->cb_count; i++)
        if (r->cbs[i].name && !strcmp(r->cbs[i].name, nm)) { RET((uint64_t)(uintptr_t)&r->cbs[i]); }
    RET((uint64_t)(uintptr_t)&g_invalid_cb);
}
static void write_rb(uint64_t out, const wd_rb_t *rb)
{
    wr64(out + 0,  (uint64_t)(uintptr_t)rb->name);
    wr32(out + 8,  rb->type);
    wr32(out + 12, rb->bind_point);
    wr32(out + 16, rb->bind_count);
    wr32(out + 20, rb->flags);
    wr32(out + 24, rb->return_type);
    wr32(out + 28, rb->dimension);
    wr32(out + 32, rb->num_samples);
}
static void refl_GetRBDesc_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint32_t idx = AU(1);
    uint64_t out = A(2);
    if (!r || !out || idx >= r->rb_count) { RET(E_INVALIDARG_); }
    write_rb(out, &r->rbs[idx]);
    RET(S_OK_);
}
static void write_sig(uint64_t out, const wd_sig_t *s)
{
    /* D3DCOMPILER_43 layout is 32 bytes (no MinPrecision field) */
    wr64(out + 0,  (uint64_t)(uintptr_t)s->semantic_name);
    wr32(out + 8,  s->semantic_index);
    wr32(out + 12, s->reg);
    wr32(out + 16, s->sys_val_type);
    wr32(out + 20, s->comp_type);
    wr8(out + 24,  s->mask);
    wr8(out + 25,  s->rw_mask);
    wr16(out + 26, 0);
    wr32(out + 28, s->stream);
}
static void refl_GetInParam_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint32_t idx = AU(1);
    uint64_t out = A(2);
    if (!r || !out || idx >= r->in_count) { RET(E_INVALIDARG_); }
    write_sig(out, &r->ins[idx]);
    RET(S_OK_);
}
static void refl_GetOutParam_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint32_t idx = AU(1);
    uint64_t out = A(2);
    if (!r || !out || idx >= r->out_count) { RET(E_INVALIDARG_); }
    write_sig(out, &r->outs[idx]);
    RET(S_OK_);
}
static void refl_GetPCParam_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    uint32_t idx = AU(1);
    uint64_t out = A(2);
    if (!r || !out || idx >= r->pc_count) { RET(E_INVALIDARG_); }
    write_sig(out, &r->pcs[idx]);
    RET(S_OK_);
}
static void refl_GetVarByName_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    const char *nm = (const char *)AP(1);
    if (!r || !nm) { RET((uint64_t)(uintptr_t)&g_invalid_var); }
    for (uint32_t i = 0; i < r->cb_count; i++)
        for (uint32_t v = 0; v < r->cbs[i].var_count; v++)
            if (r->cbs[i].vars[v].name && !strcmp(r->cbs[i].vars[v].name, nm))
                { RET((uint64_t)(uintptr_t)&r->cbs[i].vars[v]); }
    RET((uint64_t)(uintptr_t)&g_invalid_var);
}
static void refl_GetRBDescByName_(CPU *c)
{
    WdRefl *r = (WdRefl *)AP(0);
    const char *nm = (const char *)AP(1);
    uint64_t out = A(2);
    if (!r || !nm || !out) { RET(E_INVALIDARG_); }
    for (uint32_t i = 0; i < r->rb_count; i++) {
        if (r->rbs[i].name && !strcmp(r->rbs[i].name, nm)) {
            write_rb(out, &r->rbs[i]);
            RET(S_OK_);
        }
    }
    RET(E_INVALIDARG_);
}
static void refl_GetMov_(CPU *c)   { WdRefl *r = (WdRefl *)AP(0); RET(r ? r->stat_mov  : 0); }
static void refl_GetMovc_(CPU *c)  { WdRefl *r = (WdRefl *)AP(0); RET(r ? r->stat_movc : 0); }
static void refl_GetConv_(CPU *c)  { WdRefl *r = (WdRefl *)AP(0); RET(r ? r->stat_conv : 0); }
static void refl_GetBit_(CPU *c)   { WdRefl *r = (WdRefl *)AP(0); RET(r ? r->stat_bit  : 0); }
static void refl_GetGSPrim_(CPU *c){ WdRefl *r = (WdRefl *)AP(0); RET(r ? r->stat_input_prim : 0); }
static void refl_IsSampleFreq_(CPU *c) { RET(0); }
static void refl_GetNumIfaceSlots_(CPU *c) { WdRefl *r = (WdRefl *)AP(0); RET(r ? r->iface_slots : 0); }
static void refl_GetMinFeatureLevel_(CPU *c)
{
    if (!A(1)) { RET(E_INVALIDARG_); }
    wr32(A(1), 0xB000u); /* D3D_FEATURE_LEVEL_11_0 */
    RET(S_OK_);
}
static void refl_GetThreadGroupSize_(CPU *c)
{
    if (A(1)) wr32(A(1), 1);
    if (A(2)) wr32(A(2), 1);
    if (A(3)) wr32(A(3), 1);
    RET(1);
}
static void refl_GetRequiresFlags_(CPU *c) { RET(0); }

static void init_reflect_vtables(void)
{
    g_type_vtbl[0]  = w64_hostfn("ID3D11ShaderReflectionType::GetDesc", type_GetDesc_);
    g_type_vtbl[1]  = w64_hostfn("ID3D11ShaderReflectionType::GetMemberTypeByIndex", type_GetMemberTypeByIndex_);
    g_type_vtbl[2]  = w64_hostfn("ID3D11ShaderReflectionType::GetMemberTypeByName", type_GetMemberTypeByName_);
    g_type_vtbl[3]  = w64_hostfn("ID3D11ShaderReflectionType::GetMemberTypeName", type_GetMemberTypeName_);
    g_type_vtbl[4]  = w64_hostfn("ID3D11ShaderReflectionType::IsEqual", type_IsEqual_);
    g_type_vtbl[5]  = w64_hostfn("ID3D11ShaderReflectionType::GetSubType", type_GetSubType_);
    g_type_vtbl[6]  = w64_hostfn("ID3D11ShaderReflectionType::GetBaseClass", type_GetBaseClass_);
    g_type_vtbl[7]  = w64_hostfn("ID3D11ShaderReflectionType::GetNumInterfaces", type_GetNumInterfaces_);
    g_type_vtbl[8]  = w64_hostfn("ID3D11ShaderReflectionType::GetInterfaceByIndex", type_GetInterfaceByIndex_);
    g_type_vtbl[9]  = w64_hostfn("ID3D11ShaderReflectionType::IsOfType", type_IsOfType_);
    g_type_vtbl[10] = w64_hostfn("ID3D11ShaderReflectionType::ImplementsInterface", type_ImplementsInterface_);

    g_var_vtbl[0] = w64_hostfn("ID3D11ShaderReflectionVariable::GetDesc", var_GetDesc_);
    g_var_vtbl[1] = w64_hostfn("ID3D11ShaderReflectionVariable::GetType", var_GetType_);
    g_var_vtbl[2] = w64_hostfn("ID3D11ShaderReflectionVariable::GetBuffer", var_GetBuffer_);
    g_var_vtbl[3] = w64_hostfn("ID3D11ShaderReflectionVariable::GetInterfaceSlot", var_GetInterfaceSlot_);

    g_cb_vtbl[0] = w64_hostfn("ID3D11ShaderReflectionConstantBuffer::GetDesc", cb_GetDesc_);
    g_cb_vtbl[1] = w64_hostfn("ID3D11ShaderReflectionConstantBuffer::GetVariableByIndex", cb_GetVariableByIndex_);
    g_cb_vtbl[2] = w64_hostfn("ID3D11ShaderReflectionConstantBuffer::GetVariableByName", cb_GetVariableByName_);

    g_refl_vtbl[0]  = w64_hostfn("ID3D11ShaderReflection::QueryInterface", refl_QueryInterface_);
    g_refl_vtbl[1]  = w64_hostfn("ID3D11ShaderReflection::AddRef", refl_AddRef_);
    g_refl_vtbl[2]  = w64_hostfn("ID3D11ShaderReflection::Release", refl_Release_);
    g_refl_vtbl[3]  = w64_hostfn("ID3D11ShaderReflection::GetDesc", refl_GetDesc_);
    g_refl_vtbl[4]  = w64_hostfn("ID3D11ShaderReflection::GetConstantBufferByIndex", refl_GetCBByIndex_);
    g_refl_vtbl[5]  = w64_hostfn("ID3D11ShaderReflection::GetConstantBufferByName", refl_GetCBByName_);
    g_refl_vtbl[6]  = w64_hostfn("ID3D11ShaderReflection::GetResourceBindingDesc", refl_GetRBDesc_);
    g_refl_vtbl[7]  = w64_hostfn("ID3D11ShaderReflection::GetInputParameterDesc", refl_GetInParam_);
    g_refl_vtbl[8]  = w64_hostfn("ID3D11ShaderReflection::GetOutputParameterDesc", refl_GetOutParam_);
    g_refl_vtbl[9]  = w64_hostfn("ID3D11ShaderReflection::GetPatchConstantParameterDesc", refl_GetPCParam_);
    g_refl_vtbl[10] = w64_hostfn("ID3D11ShaderReflection::GetVariableByName", refl_GetVarByName_);
    g_refl_vtbl[11] = w64_hostfn("ID3D11ShaderReflection::GetResourceBindingDescByName", refl_GetRBDescByName_);
    g_refl_vtbl[12] = w64_hostfn("ID3D11ShaderReflection::GetMovInstructionCount", refl_GetMov_);
    g_refl_vtbl[13] = w64_hostfn("ID3D11ShaderReflection::GetMovcInstructionCount", refl_GetMovc_);
    g_refl_vtbl[14] = w64_hostfn("ID3D11ShaderReflection::GetConversionInstructionCount", refl_GetConv_);
    g_refl_vtbl[15] = w64_hostfn("ID3D11ShaderReflection::GetBitwiseInstructionCount", refl_GetBit_);
    g_refl_vtbl[16] = w64_hostfn("ID3D11ShaderReflection::GetGSInputPrimitive", refl_GetGSPrim_);
    g_refl_vtbl[17] = w64_hostfn("ID3D11ShaderReflection::IsSampleFrequencyShader", refl_IsSampleFreq_);
    g_refl_vtbl[18] = w64_hostfn("ID3D11ShaderReflection::GetNumInterfaceSlots", refl_GetNumIfaceSlots_);
    g_refl_vtbl[19] = w64_hostfn("ID3D11ShaderReflection::GetMinFeatureLevel", refl_GetMinFeatureLevel_);
    g_refl_vtbl[20] = w64_hostfn("ID3D11ShaderReflection::GetThreadGroupSize", refl_GetThreadGroupSize_);
    g_refl_vtbl[21] = w64_hostfn("ID3D11ShaderReflection::GetRequiresFlags", refl_GetRequiresFlags_);
}

/* HRESULT D3DReflect(LPCVOID pSrcData, SIZE_T SrcDataSize, REFIID pInterface, void **ppReflector) */
static void D3DReflect_(CPU *c)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, init_reflect_vtables);

    const uint8_t *src = (const uint8_t *)AP(0);
    size_t sz = (size_t)A(1);
    uint64_t out_pp = A(3);
    if (out_pp) wr64(out_pp, 0);
    if (!src || sz < 32 || !out_pp) { RET(E_INVALIDARG_); }
    if (memcmp(src, "DXBC", 4) != 0) { RET(E_FAIL_); }

    uint32_t total = u32le(src + 24);
    uint32_t nchunks = u32le(src + 28);
    if (total > sz) total = (uint32_t)sz;
    if (nchunks == 0 || nchunks > 64 || 32 + (size_t)nchunks * 4 > total) { RET(E_FAIL_); }

    WdRefl *r = (WdRefl *)calloc(1, sizeof(WdRefl));
    if (!r) { RET(E_FAIL_); }
    r->dxbc = (uint8_t *)malloc(total);
    if (!r->dxbc) { free(r); RET(E_FAIL_); }
    memcpy(r->dxbc, src, total);
    r->dxbc_len = total;
    r->vtbl = g_refl_vtbl;
    r->refcount = 1;

    for (uint32_t i = 0; i < nchunks; i++) {
        uint32_t coff = u32le(r->dxbc + 32 + (size_t)i * 4);
        if ((size_t)coff + 8 > total) continue;
        uint32_t fcc = u32le(r->dxbc + coff);
        uint32_t clen = u32le(r->dxbc + coff + 4);
        if ((size_t)coff + 8 + (size_t)clen > total) clen = (uint32_t)(total - ((size_t)coff + 8));
        const uint8_t *cp = r->dxbc + coff + 8;
        if (fcc == 0x46454452u /* RDEF */) {
            parse_rdef(r, cp, clen);
        } else if (fcc == 0x4E475349u /* ISGN */ || fcc == 0x31475349u /* ISG1 */) {
            if (!r->ins) parse_sig_chunk(cp, clen, fcc, &r->ins, &r->in_count);
        } else if (fcc == 0x4E47534Fu /* OSGN */ || fcc == 0x3547534Fu /* OSG5 */ || fcc == 0x3147534Fu /* OSG1 */) {
            if (!r->outs) parse_sig_chunk(cp, clen, fcc, &r->outs, &r->out_count);
        } else if (fcc == 0x47534350u /* PCSG */ || fcc == 0x31475350u /* PSG1 */) {
            if (!r->pcs) parse_sig_chunk(cp, clen, fcc, &r->pcs, &r->pc_count);
        } else if (fcc == 0x54415453u /* STAT */) {
            parse_stat(r, cp, clen);
        }
    }

    static long refl_n = 0;
    long k = __atomic_add_fetch(&refl_n, 1, __ATOMIC_RELAXED);
    if (k <= 5 || (k % 200) == 0)
        w64_log("[d3dreflect] #%ld ver=%#x cbs=%u rbs=%u in=%u out=%u",
                k, r->version, r->cb_count, r->rb_count, r->in_count, r->out_count);

    wr64(out_pp, (uint64_t)(uintptr_t)r);
    RET(S_OK_);
}

static const w64_export_t d3d_reflect_exports[] = {
    { "D3DCOMPILER_43.dll", "D3DReflect", D3DReflect_ },
    { "D3DCOMPILER_47.dll", "D3DReflect", D3DReflect_ },
    { 0 }
};

__attribute__((constructor(109))) static void d3d_reflect_init(void)
{
    w64_register(d3d_reflect_exports);
}
