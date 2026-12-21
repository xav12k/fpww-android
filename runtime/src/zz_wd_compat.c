/*
 * wd_compat.c - Watch_Dogs (Disrupt Engine, Win64, DX11) Win32/DirectX/Crypto/Net shims.
 *
 * Clean-room implementations of Win32 ANSI/Unicode, drive, crypto, WTS, D3DCompiler,
 * and helper APIs imported by Disrupt_b64.dll and its companion DLLs.
 * Registered only when not already provided by core runtime modules.
 */
#define _GNU_SOURCE
#include "w64.h"
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static void wd_ret0(CPU *c) { RET(0); }
static void wd_ret1(CPU *c) { RET(1); }
static void wd_ret_this(CPU *c) { RET(A(0)); }
static void wd_ret_efail(CPU *c) { RET(0x80004005u /* E_FAIL */); }
static void wd_ret_void(CPU *c) { RETV(); }
static void wd_op_new(CPU *c) { size_t n = (size_t)A(0); void *p = calloc(1, n ? n : 16); RET((uintptr_t)p); }
static void wd_op_del(CPU *c) { free(AP(0)); RETV(); }
static void wd_what(CPU *c) { static const char s[] = "std::exception"; RET((uintptr_t)s); }
static void wd_type_name(CPU *c)
{
    /* MSVC x64 type_info: +0 vptr, +8 _M_data, +16 char _M_d_name[] */
    uint64_t ti = A(0);
    RET(ti ? ti + 16 : (uintptr_t)"unknown");
}
static void wd_exc_ctor(CPU *c)
{
    uint64_t self = A(0);
    if (self) { wr64(self + 8, A(1) ? rd64(A(1)) : 0); wr32(self + 16, 0); }
    RET(self);
}
static void wd_exc_copy(CPU *c)
{
    uint64_t self = A(0), rhs = A(1);
    if (self && rhs) memcpy((uint8_t *)AP(0) + 8, (const uint8_t *)AP(1) + 8, 16);
    RET(self);
}
static void wd_flt_max(CPU *c) { RETF(FLT_MAX); }
static void wd_flt_min(CPU *c) { RETF(FLT_MIN); }
static void wd_flt_eps(CPU *c) { RETF(FLT_EPSILON); }
static void wd_flt_inf(CPU *c) { RETF(INFINITY); }
static void wd_flt_nan(CPU *c) { RETF(NAN); }
static void wd_dbl_max(CPU *c) { RETD(DBL_MAX); }
static void wd_dbl_min(CPU *c) { RETD(DBL_MIN); }
static void wd_dbl_eps(CPU *c) { RETD(DBL_EPSILON); }
static void wd_dbl_inf(CPU *c) { RETD((double)INFINITY); }
static void wd_dbl_nan(CPU *c) { RETD((double)NAN); }
static void wd_int_max(CPU *c) { RET((uint32_t)INT_MAX); }
static void wd_int_min(CPU *c) { RET((uint32_t)INT_MIN); }
static void wd_uint_max(CPU *c) { RET(UINT_MAX); }
static void wd_i64_max(CPU *c) { RET((uint64_t)LLONG_MAX); }
static void wd_i64_min(CPU *c) { RET((uint64_t)LLONG_MIN); }
static void wd_u64_max(CPU *c) { RET(ULLONG_MAX); }
static void wd_i16_max(CPU *c) { RET(32767); }
static void wd_u16_max(CPU *c) { RET(65535); }
static void wd_i8_max(CPU *c) { RET(127); }
static void wd_u8_max(CPU *c) { RET(255); }

static void wd_smanip(CPU *c)
{
    /* Returns struct _Smanip<T> { void (*_Pfun)(ios_base&, T); T _Manarg; } via hidden sret in A(0) */
    static uint64_t noop_fn;
    if (!noop_fn) noop_fn = w64_hostfn("std::_Smanip_noop", wd_ret_void);
    if (A(0)) { wr64(A(0), noop_fn); wr64(A(0) + 8, A(1)); }
    RET(A(0));
}

/* ---- MSVCR100.dll real printf / snprintf / string / math helpers ---- */
static void msvcr_sprintf_(CPU *c)
{
    char *buf = AP(0); const char *fmt = AS(1);
    w64_va v = { c, 2, 0 };
    RET((uint32_t)w64_vformat(buf, buf ? 65536 : 0, fmt, &v));
}
static void msvcr_sprintf_s_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1); const char *fmt = AS(2);
    w64_va v = { c, 3, 0 };
    RET((uint32_t)w64_vformat(buf, buf ? cap : 0, fmt, &v));
}
static void msvcr_snprintf_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1); const char *fmt = AS(2);
    w64_va v = { c, 3, 0 };
    RET((uint32_t)w64_vformat(buf, buf ? cap : 0, fmt, &v));
}
static void msvcr_snprintf_s_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1), mc = (size_t)A(2); const char *fmt = AS(3);
    size_t lim = cap;
    if (mc != (size_t)-1 && mc + 1 < lim) lim = mc + 1;
    w64_va v = { c, 4, 0 };
    RET((uint32_t)w64_vformat(buf, buf ? lim : 0, fmt, &v));
}
static void msvcr_vsprintf_(CPU *c)
{
    char *buf = AP(0); const char *fmt = AS(1);
    w64_va v = { NULL, 0, A(2) };
    RET((uint32_t)w64_vformat(buf, buf ? 65536 : 0, fmt, &v));
}
static void msvcr_vsprintf_s_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1); const char *fmt = AS(2);
    w64_va v = { NULL, 0, A(3) };
    RET((uint32_t)w64_vformat(buf, buf ? cap : 0, fmt, &v));
}
static void msvcr_vsnprintf_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1); const char *fmt = AS(2);
    w64_va v = { NULL, 0, A(3) };
    RET((uint32_t)w64_vformat(buf, buf ? cap : 0, fmt, &v));
}
static void msvcr_vsnprintf_s_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1), mc = (size_t)A(2); const char *fmt = AS(3);
    size_t lim = cap;
    if (mc != (size_t)-1 && mc + 1 < lim) lim = mc + 1;
    w64_va v = { NULL, 0, A(4) };
    RET((uint32_t)w64_vformat(buf, buf ? lim : 0, fmt, &v));
}
static void msvcr_vscprintf_(CPU *c)
{
    const char *fmt = AS(0);
    w64_va v = { NULL, 0, A(1) };
    RET((uint32_t)w64_vformat(NULL, 0, fmt, &v));
}
static void msvcr_scprintf_(CPU *c)
{
    const char *fmt = AS(0);
    w64_va v = { c, 1, 0 };
    RET((uint32_t)w64_vformat(NULL, 0, fmt, &v));
}
static void msvcr_wfmt_conv(const uint16_t *wfmt, char *out, size_t cap)
{
    char *u = w16_to_utf8(wfmt, -1);
    size_t o = 0;
    for (const char *p = u; *p && o + 4 < cap; ) {
        if (*p != '%') { out[o++] = *p++; continue; }
        out[o++] = *p++;
        if (*p == '%') { out[o++] = *p++; continue; }
        while (*p && strchr("-+ #0'0123456789.*", *p) && o + 4 < cap) out[o++] = *p++;
        int is_h = 0, is_l = 0;
        while (*p && o + 4 < cap) {
            if (*p == 'h') { is_h = 1; out[o++] = *p++; }
            else if (*p == 'l') { is_l = 1; out[o++] = *p++; }
            else if (*p == 'I' || *p == 'z' || *p == 'j' || *p == 't' || *p == 'w') { out[o++] = *p++; }
            else break;
        }
        if (*p == 's' && !is_h && !is_l) { out[o++] = 'l'; out[o++] = 's'; p++; }
        else if (*p == 'S' && !is_h && !is_l) { out[o++] = 's'; p++; }
        else if (*p) out[o++] = *p++;
    }
    out[o] = 0;
    free(u);
}
static void msvcr_swprintf_common(uint16_t *wbuf, size_t cap, const uint16_t *wfmt, w64_va *v, CPU *c)
{
    char fmt8[1024], tmp[4096];
    msvcr_wfmt_conv(wfmt, fmt8, sizeof fmt8);
    int n = w64_vformat(tmp, sizeof tmp, fmt8, v);
    if (wbuf && cap) utf8_to_w16(tmp, wbuf, (int)cap);
    RET((uint32_t)n);
}
static void msvcr_swprintf_(CPU *c) { w64_va v = { c, 2, 0 }; msvcr_swprintf_common((uint16_t *)AP(0), 32768, AW(1), &v, c); }
static void msvcr_snwprintf_(CPU *c) { w64_va v = { c, 3, 0 }; msvcr_swprintf_common((uint16_t *)AP(0), (size_t)A(1), AW(2), &v, c); }
static void msvcr_snwprintf_s_(CPU *c)
{
    size_t cap = (size_t)A(1), mc = (size_t)A(2);
    if (mc != (size_t)-1 && mc + 1 < cap) cap = mc + 1;
    w64_va v = { c, 4, 0 };
    msvcr_swprintf_common((uint16_t *)AP(0), cap, AW(3), &v, c);
}
static void msvcr_vswprintf_(CPU *c) { w64_va v = { NULL, 0, A(3) }; msvcr_swprintf_common((uint16_t *)AP(0), (size_t)A(1), AW(2), &v, c); }
static void msvcr_vswprintf_c_l_(CPU *c) { w64_va v = { NULL, 0, A(4) }; msvcr_swprintf_common((uint16_t *)AP(0), (size_t)A(1), AW(2), &v, c); }
static void msvcr_vsnprintf_c_l_(CPU *c)
{
    char *buf = AP(0); size_t cap = (size_t)A(1); const char *fmt = AS(2);
    w64_va v = { NULL, 0, A(4) };
    RET((uint32_t)w64_vformat(buf, buf ? cap : 0, fmt, &v));
}
static void msvcr_vsnwprintf_s_(CPU *c)
{
    size_t cap = (size_t)A(1), mc = (size_t)A(2);
    if (mc != (size_t)-1 && mc + 1 < cap) cap = mc + 1;
    w64_va v = { NULL, 0, A(4) };
    msvcr_swprintf_common((uint16_t *)AP(0), cap, AW(3), &v, c);
}
static void msvcr_vscwprintf_(CPU *c) { w64_va v = { NULL, 0, A(1) }; msvcr_swprintf_common(NULL, 0, AW(0), &v, c); }
static void msvcr_printf_(CPU *c) { char b[1024]; w64_va v = { c, 1, 0 }; RET((uint32_t)w64_vformat(b, sizeof b, AS(0), &v)); }
static void msvcr_fprintf_(CPU *c) { char b[1024]; w64_va v = { c, 2, 0 }; RET((uint32_t)w64_vformat(b, sizeof b, AS(1), &v)); }
static void msvcr_vfprintf_(CPU *c) { char b[1024]; w64_va v = { NULL, 0, A(2) }; RET((uint32_t)w64_vformat(b, sizeof b, AS(1), &v)); }
static void msvcr_isnan_(CPU *c) { RET(isnan(c->xmm[0].f64[0]) ? 1 : 0); }
static void msvcr_finite_(CPU *c) { RET(isfinite(c->xmm[0].f64[0]) ? 1 : 0); }
static void msvcr_isnanf_(CPU *c) { RET(isnan(c->xmm[0].f32[0]) ? 1 : 0); }
static void msvcr_finitef_(CPU *c) { RET(isfinite(c->xmm[0].f32[0]) ? 1 : 0); }
static void msvcr_copysign_(CPU *c) { RETD(copysign(c->xmm[0].f64[0], c->xmm[1].f64[0])); }
static void msvcr_chgsign_(CPU *c) { RETD(-c->xmm[0].f64[0]); }
static void msvcr_hypotf_(CPU *c) { RETF(hypotf(c->xmm[0].f32[0], c->xmm[1].f32[0])); }
static void msvcr_aligned_malloc_(CPU *c)
{
    size_t sz = (size_t)A(0), al = (size_t)A(1);
    if (al < sizeof(void *)) al = sizeof(void *);
    void *p = NULL;
    if (posix_memalign(&p, al, sz ? sz : 16) != 0) p = NULL;
    RET((uintptr_t)p);
}
static void msvcr_aligned_realloc_(CPU *c)
{
    void *old = AP(0); size_t sz = (size_t)A(1), al = (size_t)A(2);
    if (al < sizeof(void *)) al = sizeof(void *);
    void *p = NULL;
    if (posix_memalign(&p, al, sz ? sz : 16) == 0 && old) memcpy(p, old, sz);
    free(old);
    RET((uintptr_t)p);
}
static void msvcr_strlwr_(CPU *c)
{
    char *s = (char *)AP(0);
    if (s) for (char *p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    RET(A(0));
}
static void msvcr_strupr_(CPU *c)
{
    char *s = (char *)AP(0);
    if (s) for (char *p = s; *p; p++) *p = (char)toupper((unsigned char)*p);
    RET(A(0));
}
static void msvcr_strlwr_s_(CPU *c)
{
    char *s = (char *)AP(0); size_t n = (size_t)A(1);
    if (s) for (size_t i = 0; i < n && s[i]; i++) s[i] = (char)tolower((unsigned char)s[i]);
    RET(0);
}
static void msvcr_strupr_s_(CPU *c)
{
    char *s = (char *)AP(0); size_t n = (size_t)A(1);
    if (s) for (size_t i = 0; i < n && s[i]; i++) s[i] = (char)toupper((unsigned char)s[i]);
    RET(0);
}
static void msvcr_strdup_(CPU *c) { const char *s = AS(0); RET(s ? (uintptr_t)strdup(s) : 0); }
static void msvcr_wcsdup_(CPU *c)
{
    const uint16_t *s = AW(0);
    if (!s) RET(0);
    size_t n = w16len(s) + 1;
    uint16_t *d = malloc(n * 2);
    if (d) memcpy(d, s, n * 2);
    RET((uintptr_t)d);
}
static void msvcr_strtoi64_(CPU *c)
{
    char *ep = NULL;
    int64_t r = strtoll(AS(0), &ep, AI(2));
    if (A(1)) wr64(A(1), (uint64_t)(uintptr_t)ep);
    RET((uint64_t)r);
}
static void msvcr_strtoui64_(CPU *c)
{
    char *ep = NULL;
    uint64_t r = strtoull(AS(0), &ep, AI(2));
    if (A(1)) wr64(A(1), (uint64_t)(uintptr_t)ep);
    RET(r);
}
static void msvcr_itoa_s_(CPU *c)
{
    int v = AI(0); char *b = (char *)AP(1); size_t sz = (size_t)A(2); int r = AI(3);
    if (!b || !sz) RET(22);
    snprintf(b, sz, r == 16 ? "%x" : "%d", v);
    RET(0);
}
static void msvcr_i64toa_s_(CPU *c)
{
    int64_t v = (int64_t)A(0); char *b = (char *)AP(1); size_t sz = (size_t)A(2); int r = AI(3);
    if (!b || !sz) RET(22);
    snprintf(b, sz, r == 16 ? "%llx" : "%lld", (long long)v);
    RET(0);
}
static void msvcr_ui64toa_s_(CPU *c)
{
    uint64_t v = A(0); char *b = (char *)AP(1); size_t sz = (size_t)A(2); int r = AI(3);
    if (!b || !sz) RET(22);
    snprintf(b, sz, r == 16 ? "%llx" : "%llu", (unsigned long long)v);
    RET(0);
}
static void msvcr_rand_s_(CPU *c)
{
    if (A(0)) wr32(A(0), (uint32_t)rand());
    RET(0);
}
static void msvcr_time64_(CPU *c)
{
    int64_t t = (int64_t)time(NULL);
    if (A(0)) wr64(A(0), (uint64_t)t);
    RET((uint64_t)t);
}
static void msvcr_localtime64_s_(CPU *c)
{
    struct tm *out = (struct tm *)AP(0);
    time_t t = A(1) ? (time_t)rd64(A(1)) : time(NULL);
    if (out) { struct tm tmp; localtime_r(&t, &tmp); memcpy(out, &tmp, 36); }
    RET(0);
}
static void msvcr_gmtime64_s_(CPU *c)
{
    struct tm *out = (struct tm *)AP(0);
    time_t t = A(1) ? (time_t)rd64(A(1)) : time(NULL);
    if (out) { struct tm tmp; gmtime_r(&t, &tmp); memcpy(out, &tmp, 36); }
    RET(0);
}
static void msvcr_islower_(CPU *c) { RET(islower((unsigned char)AI(0)) != 0); }
static void msvcr_isupper_(CPU *c) { RET(isupper((unsigned char)AI(0)) != 0); }
static void msvcr_isalpha_(CPU *c) { RET(isalpha((unsigned char)AI(0)) != 0); }
static void msvcr_isalnum_(CPU *c) { RET(isalnum((unsigned char)AI(0)) != 0); }
static void msvcr_isdigit_(CPU *c) { RET(isdigit((unsigned char)AI(0)) != 0); }
static void msvcr_isxdigit_(CPU *c) { RET(isxdigit((unsigned char)AI(0)) != 0); }
static void msvcr_isspace_(CPU *c) { RET(isspace((unsigned char)AI(0)) != 0); }
static void msvcr_ispunct_(CPU *c) { RET(ispunct((unsigned char)AI(0)) != 0); }
static void msvcr_isprint_(CPU *c) { RET(isprint((unsigned char)AI(0)) != 0); }
static void msvcr_isgraph_(CPU *c) { RET(isgraph((unsigned char)AI(0)) != 0); }
static void msvcr_iscntrl_(CPU *c) { RET(iscntrl((unsigned char)AI(0)) != 0); }
static void msvcr_towlower_(CPU *c) { uint16_t ch = (uint16_t)AU(0); RET(ch < 128 ? (uint32_t)tolower(ch) : ch); }
static void msvcr_towupper_(CPU *c) { uint16_t ch = (uint16_t)AU(0); RET(ch < 128 ? (uint32_t)toupper(ch) : ch); }
static void msvcr_tolower_(CPU *c) { RET((uint32_t)tolower((unsigned char)AI(0))); }
static void msvcr_toupper_(CPU *c) { RET((uint32_t)toupper((unsigned char)AI(0))); }
static void msvcr_localeconv_(CPU *c)
{
    static struct {
        const char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol,
                   *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
        char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
    } lc = { ".", "", "", "", "", "", "", "", "", "", 127, 127, 127, 127, 127, 127, 127, 127 };
    RET((uintptr_t)&lc);
}
static void msvcr_calloc_crt_(CPU *c)
{
    size_t n = (size_t)A(0), s = (size_t)A(1);
    void *p = calloc(n ? n : 1, s ? s : 16);
    RET((uintptr_t)p);
}
static void msvcr_realloc_crt_(CPU *c)
{
    void *p = realloc(AP(0), (size_t)A(1) ? (size_t)A(1) : 16);
    RET((uintptr_t)p);
}
static void msvcr_memcpy_s_(CPU *c)
{
    void *d = AP(0); size_t dsz = (size_t)A(1); const void *s = AP(2); size_t cnt = (size_t)A(3);
    if (!d || !s || cnt > dsz) RET(22);
    if (cnt) memcpy(d, s, cnt);
    RET(0);
}
static void msvcr_memmove_s_(CPU *c)
{
    void *d = AP(0); size_t dsz = (size_t)A(1); const void *s = AP(2); size_t cnt = (size_t)A(3);
    if (!d || !s || cnt > dsz) RET(22);
    if (cnt) memmove(d, s, cnt);
    RET(0);
}
static void msvcr_strncpy_s_(CPU *c)
{
    char *d = (char *)AP(0); size_t dsz = (size_t)A(1); const char *s = AS(2); size_t cnt = (size_t)A(3);
    if (!d || !dsz || !s) RET(22);
    size_t slen = strlen(s);
    size_t n = (cnt == (size_t)-1) ? slen : (slen < cnt ? slen : cnt);
    if (n >= dsz) n = dsz - 1;
    memcpy(d, s, n);
    d[n] = 0;
    RET(0);
}
static void msvcr_strcat_s_(CPU *c)
{
    char *d = (char *)AP(0); size_t dsz = (size_t)A(1); const char *s = AS(2);
    if (!d || !dsz || !s) RET(22);
    size_t dl = strlen(d), sl = strlen(s);
    if (dl + sl >= dsz) sl = dsz > dl ? dsz - dl - 1 : 0;
    memcpy(d + dl, s, sl);
    d[dl + sl] = 0;
    RET(0);
}
static void msvcr_atoi64_(CPU *c) { RET((uint64_t)(A(0) ? strtoll(AS(0), NULL, 10) : 0)); }
static void msvcr_getpid_(CPU *c) { RET(1000); }
/* Translate a Win64 scanf format string to Linux LP64 format string and gather pointer args
 * from Win64 variadic slots starting at arg_base (A(2) for sscanf/sscanf_s). */
static int wd_do_sscanf(CPU *c, const char *buf, const char *fmt, int arg_base, int secure)
{
    if (!buf || !fmt) return -1;
    char lfmt[1024];
    size_t o = 0;
    void *p[16] = { 0 };
    int np = 0, aidx = arg_base;
    for (const char *q = fmt; *q && o + 8 < sizeof lfmt; ) {
        if (*q != '%') { lfmt[o++] = *q++; continue; }
        lfmt[o++] = *q++;
        if (*q == '%') { lfmt[o++] = *q++; continue; }
        int suppress = 0;
        if (*q == '*') { suppress = 1; lfmt[o++] = *q++; }
        while (*q >= '0' && *q <= '9') lfmt[o++] = *q++;
        /* Length modifiers: Win64 %I64 -> %ll, %I32 -> (none), single %l + int -> (none) */
        int is_l = 0, is_ll = 0;
        if (q[0] == 'I' && q[1] == '6' && q[2] == '4') {
            lfmt[o++] = 'l'; lfmt[o++] = 'l'; is_ll = 1; q += 3;
        } else if (q[0] == 'I' && q[1] == '3' && q[2] == '2') {
            q += 3;
        } else if (q[0] == 'l' && q[1] == 'l') {
            lfmt[o++] = 'l'; lfmt[o++] = 'l'; is_ll = 1; q += 2;
        } else if (q[0] == 'l') {
            is_l = 1; q++;
        } else if (q[0] == 'h' && q[1] == 'h') {
            lfmt[o++] = 'h'; lfmt[o++] = 'h'; q += 2;
        } else if (q[0] == 'h' || q[0] == 'z' || q[0] == 'j' || q[0] == 't') {
            lfmt[o++] = *q++;
        }
        char spec = *q;
        if (!spec) break;
        /* Keep 'l' only for floating-point (%lf/%le/%lg/%la) or wide (%ls/%lc) */
        if (is_l && !is_ll) {
            if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' ||
                spec == 'g' || spec == 'G' || spec == 'a' || spec == 'A')
                lfmt[o++] = 'l';
        }
        lfmt[o++] = *q++;
        if (spec == '[') {
            if (*q == '^') lfmt[o++] = *q++;
            if (*q == ']') lfmt[o++] = *q++;
            while (*q && *q != ']' && o + 4 < sizeof lfmt) lfmt[o++] = *q++;
            if (*q == ']') lfmt[o++] = *q++;
        }
        if (!suppress && np < 16) {
            p[np++] = (void *)(uintptr_t)A(aidx++);
            /* sscanf_s takes an extra unsigned buffer size arg after %s / %c / %[...] */
            if (secure && (spec == 's' || spec == 'S' || spec == 'c' || spec == 'C' || spec == '['))
                aidx++;
        }
    }
    lfmt[o] = 0;
    return sscanf(buf, lfmt,
                  p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
                  p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}
static void msvcr_sscanf_(CPU *c) { RET((uint32_t)wd_do_sscanf(c, AS(0), AS(1), 2, 0)); }
static void msvcr_sscanf_s_(CPU *c) { RET((uint32_t)wd_do_sscanf(c, AS(0), AS(1), 2, 1)); }
static void msvcr_swscanf_(CPU *c)
{
    char *b = A(0) ? w16_to_utf8(AW(0), -1) : NULL;
    char *f = A(1) ? w16_to_utf8(AW(1), -1) : NULL;
    int r = wd_do_sscanf(c, b, f, 2, 0);
    free(b); free(f);
    RET((uint32_t)r);
}
static void msvcr_swscanf_s_(CPU *c)
{
    char *b = A(0) ? w16_to_utf8(AW(0), -1) : NULL;
    char *f = A(1) ? w16_to_utf8(AW(1), -1) : NULL;
    int r = wd_do_sscanf(c, b, f, 2, 1);
    free(b); free(f);
    RET((uint32_t)r);
}

static size_t wd_u64_to_str(uint64_t uv, int neg, int radix, char *tmp)
{
    static const char dig[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    if (radix < 2 || radix > 36) radix = 10;
    char rev[72];
    size_t n = 0;
    do { rev[n++] = dig[uv % (unsigned)radix]; uv /= (unsigned)radix; } while (uv);
    size_t o = 0;
    if (neg) tmp[o++] = '-';
    while (n) tmp[o++] = rev[--n];
    tmp[o] = 0;
    return o;
}
static void msvcr_itoa_(CPU *c)
{
    int32_t v = AI(0); char *buf = (char *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    int neg = (r == 10 && v < 0);
    uint64_t uv = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)(uint32_t)v;
    wd_u64_to_str(uv, neg, r, buf);
    RET(A(1));
}
static void msvcr_ultoa_(CPU *c)
{
    uint32_t v = AU(0); char *buf = (char *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    wd_u64_to_str((uint64_t)v, 0, r, buf);
    RET(A(1));
}
static void msvcr_i64toa_(CPU *c)
{
    int64_t v = (int64_t)A(0); char *buf = (char *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    int neg = (r == 10 && v < 0);
    uint64_t uv = neg ? (uint64_t)(0ull - (uint64_t)v) : (uint64_t)v;
    wd_u64_to_str(uv, neg, r, buf);
    RET(A(1));
}
static void msvcr_ui64toa_(CPU *c)
{
    uint64_t v = A(0); char *buf = (char *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    wd_u64_to_str(v, 0, r, buf);
    RET(A(1));
}
static void msvcr_itow_(CPU *c)
{
    int32_t v = AI(0); uint16_t *buf = (uint16_t *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    char tmp[72];
    int neg = (r == 10 && v < 0);
    uint64_t uv = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)(uint32_t)v;
    size_t n = wd_u64_to_str(uv, neg, r, tmp);
    for (size_t i = 0; i <= n; i++) buf[i] = (uint8_t)tmp[i];
    RET(A(1));
}
static void msvcr_ultow_(CPU *c)
{
    uint32_t v = AU(0); uint16_t *buf = (uint16_t *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    char tmp[72];
    size_t n = wd_u64_to_str((uint64_t)v, 0, r, tmp);
    for (size_t i = 0; i <= n; i++) buf[i] = (uint8_t)tmp[i];
    RET(A(1));
}
static void msvcr_i64tow_(CPU *c)
{
    int64_t v = (int64_t)A(0); uint16_t *buf = (uint16_t *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    char tmp[72];
    int neg = (r == 10 && v < 0);
    uint64_t uv = neg ? (uint64_t)(0ull - (uint64_t)v) : (uint64_t)v;
    size_t n = wd_u64_to_str(uv, neg, r, tmp);
    for (size_t i = 0; i <= n; i++) buf[i] = (uint8_t)tmp[i];
    RET(A(1));
}
static void msvcr_ui64tow_(CPU *c)
{
    uint64_t v = A(0); uint16_t *buf = (uint16_t *)AP(1); int r = AI(2);
    if (!buf) RET(0);
    char tmp[72];
    size_t n = wd_u64_to_str(v, 0, r, tmp);
    for (size_t i = 0; i <= n; i++) buf[i] = (uint8_t)tmp[i];
    RET(A(1));
}
static void msvcr_itow_s_(CPU *c)
{
    int32_t v = AI(0); uint16_t *buf = (uint16_t *)AP(1); size_t cap = (size_t)A(2); int r = AI(3);
    if (!buf || !cap) RET(22);
    char tmp[72];
    int neg = (r == 10 && v < 0);
    uint64_t uv = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)(uint32_t)v;
    size_t n = wd_u64_to_str(uv, neg, r, tmp);
    if (n >= cap) n = cap - 1;
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)tmp[i];
    buf[n] = 0;
    RET(0);
}
static void msvcr_msize_(CPU *c) { RET(A(0) ? (uint64_t)malloc_usable_size(AP(0)) : 0); }
static void msvcr_wtoi_(CPU *c)
{
    char *s = A(0) ? w16_to_utf8(AW(0), -1) : NULL;
    int32_t r = s ? (int32_t)strtol(s, NULL, 10) : 0;
    free(s); RET((uint32_t)r);
}
static void msvcr_wtoi64_(CPU *c)
{
    char *s = A(0) ? w16_to_utf8(AW(0), -1) : NULL;
    int64_t r = s ? (int64_t)strtoll(s, NULL, 10) : 0;
    free(s); RET((uint64_t)r);
}
static void msvcr_wtof_(CPU *c)
{
    char *s = A(0) ? w16_to_utf8(AW(0), -1) : NULL;
    double r = s ? strtod(s, NULL) : 0.0;
    free(s); c->xmm[0].f64[0] = r; RETV();
}
static void msvcr_wcstoi64_(CPU *c)
{
    const uint16_t *ws = AW(0); uint64_t endp = A(1); int base = AI(2);
    if (!ws) { if (endp) wr64(endp, 0); RET(0); }
    char *s = w16_to_utf8(ws, -1), *e = s;
    int64_t r = strtoll(s, &e, base);
    if (endp) wr64(endp, A(0) + (uint64_t)(e - s) * 2);
    free(s); RET((uint64_t)r);
}
static void msvcr_wcstoui64_(CPU *c)
{
    const uint16_t *ws = AW(0); uint64_t endp = A(1); int base = AI(2);
    if (!ws) { if (endp) wr64(endp, 0); RET(0); }
    char *s = w16_to_utf8(ws, -1), *e = s;
    uint64_t r = strtoull(s, &e, base);
    if (endp) wr64(endp, A(0) + (uint64_t)(e - s) * 2);
    free(s); RET(r);
}
static void msvcr_wcslwr_s_(CPU *c)
{
    uint16_t *w = (uint16_t *)AP(0); size_t cap = (size_t)A(1);
    if (!w) RET(22);
    for (size_t i = 0; i < cap && w[i]; i++) if (w[i] >= 'A' && w[i] <= 'Z') w[i] += 32;
    RET(0);
}
static void msvcr_wcsupr_s_(CPU *c)
{
    uint16_t *w = (uint16_t *)AP(0); size_t cap = (size_t)A(1);
    if (!w) RET(22);
    for (size_t i = 0; i < cap && w[i]; i++) if (w[i] >= 'a' && w[i] <= 'z') w[i] -= 32;
    RET(0);
}
static void msvcr_wcscpy_s_(CPU *c)
{
    uint16_t *d = (uint16_t *)AP(0); size_t cap = (size_t)A(1); const uint16_t *s = AW(2);
    if (!d || !cap || !s) RET(22);
    size_t i = 0;
    while (i + 1 < cap && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
    RET(0);
}
static void msvcr_wcsncpy_s_(CPU *c)
{
    uint16_t *d = (uint16_t *)AP(0); size_t cap = (size_t)A(1); const uint16_t *s = AW(2); size_t cnt = (size_t)A(3);
    if (!d || !cap || !s) RET(22);
    size_t lim = (cnt == (size_t)-1 || cnt >= cap) ? cap - 1 : cnt;
    size_t i = 0;
    while (i < lim && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
    RET(0);
}
static void msvcr_wcscat_s_(CPU *c)
{
    uint16_t *d = (uint16_t *)AP(0); size_t cap = (size_t)A(1); const uint16_t *s = AW(2);
    if (!d || !cap || !s) RET(22);
    size_t dl = 0; while (dl < cap && d[dl]) dl++;
    size_t i = 0; while (dl + i + 1 < cap && s[i]) { d[dl + i] = s[i]; i++; }
    if (dl + i < cap) d[dl + i] = 0;
    RET(0);
}
static void msvcr_strncat_s_(CPU *c)
{
    char *d = (char *)AP(0); size_t cap = (size_t)A(1); const char *s = AS(2); size_t cnt = (size_t)A(3);
    if (!d || !cap || !s) RET(22);
    size_t dl = strnlen(d, cap);
    size_t avail = cap > dl ? cap - dl - 1 : 0;
    size_t sl = (cnt == (size_t)-1) ? strlen(s) : strnlen(s, cnt);
    if (sl > avail) sl = avail;
    memcpy(d + dl, s, sl);
    d[dl + sl] = 0;
    RET(0);
}
static void msvcr_wcsncat_s_(CPU *c)
{
    uint16_t *d = (uint16_t *)AP(0); size_t cap = (size_t)A(1); const uint16_t *s = AW(2); size_t cnt = (size_t)A(3);
    if (!d || !cap || !s) RET(22);
    size_t dl = 0; while (dl < cap && d[dl]) dl++;
    size_t avail = cap > dl ? cap - dl - 1 : 0;
    size_t lim = (cnt == (size_t)-1 || cnt > avail) ? avail : cnt;
    size_t i = 0; while (i < lim && s[i]) { d[dl + i] = s[i]; i++; }
    if (dl + i < cap) d[dl + i] = 0;
    RET(0);
}
static void msvcr_strtok_s_(CPU *c)
{
    char *s = (char *)AP(0); const char *del = AS(1); char **ctx = (char **)AP(2);
    if (!del || !ctx) RET(0);
    RET((uintptr_t)strtok_r(s, del, ctx));
}
static void msvcr_memicmp_(CPU *c)
{
    const uint8_t *a = (const uint8_t *)AP(0), *b = (const uint8_t *)AP(1); size_t n = (size_t)A(2);
    for (size_t i = 0; i < n; i++) {
        int d = tolower(a[i]) - tolower(b[i]);
        if (d) RET((uint32_t)d);
    }
    RET(0);
}
static void msvcr_mbsicmp_(CPU *c)
{
    const char *a = AS(0), *b = AS(1);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    RET((uint32_t)strcasecmp(a, b));
}
static void msvcr_strnicmp_(CPU *c)
{
    const char *a = AS(0), *b = AS(1);
    size_t n = (size_t)A(2);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    RET((uint32_t)strncasecmp(a, b, n));
}
static void msvcr_strcmp_(CPU *c)
{
    const char *a = AS(0), *b = AS(1);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    RET((uint32_t)strcmp(a, b));
}
static void msvcr_strncmp_(CPU *c)
{
    const char *a = AS(0), *b = AS(1);
    size_t n = (size_t)A(2);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    RET((uint32_t)strncmp(a, b, n));
}
static inline uint16_t wd_w16_lower(uint16_t ch)
{
    return (ch >= 'A' && ch <= 'Z') ? (uint16_t)(ch + 32) : ch;
}
static void msvcr_wcscmp_(CPU *c)
{
    const uint16_t *a = AW(0), *b = AW(1);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    for (size_t i = 0;; i++) {
        uint16_t ca = a[i], cb = b[i];
        if (ca != cb) RET((uint32_t)((int)ca - (int)cb));
        if (!ca) RET(0);
    }
}
static void msvcr_wcsicmp_(CPU *c)
{
    const uint16_t *a = AW(0), *b = AW(1);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    for (size_t i = 0;; i++) {
        uint16_t ca = wd_w16_lower(a[i]), cb = wd_w16_lower(b[i]);
        if (ca != cb) RET((uint32_t)((int)ca - (int)cb));
        if (!ca) RET(0);
    }
}
static void msvcr_wcsnicmp_(CPU *c)
{
    const uint16_t *a = AW(0), *b = AW(1);
    size_t n = (size_t)A(2);
    if (!a || !b) RET(a == b ? 0u : (a ? 1u : (uint32_t)-1));
    for (size_t i = 0; i < n; i++) {
        uint16_t ca = wd_w16_lower(a[i]), cb = wd_w16_lower(b[i]);
        if (ca != cb) RET((uint32_t)((int)ca - (int)cb));
        if (!ca) RET(0);
    }
    RET(0);
}
static void msvcr_strnlen_(CPU *c)
{
    const char *s = AS(0);
    size_t n = (size_t)A(1);
    RET(s ? (uint64_t)strnlen(s, n) : 0);
}
static void msvcr_wcsnlen_(CPU *c)
{
    const uint16_t *s = AW(0);
    size_t n = (size_t)A(1), i = 0;
    if (s) while (i < n && s[i]) i++;
    RET((uint64_t)i);
}
static void msvcr_strtol_(CPU *c)
{
    const char *s = AS(0); uint64_t endp = A(1); int base = AI(2);
    if (!s) { if (endp) wr64(endp, 0); RET(0); }
    char *e = (char *)s;
    long r = strtol(s, &e, base);
    if (endp) wr64(endp, (uint64_t)(uintptr_t)e);
    RET((uint32_t)(int32_t)r);
}
static void msvcr_strtoul_(CPU *c)
{
    const char *s = AS(0); uint64_t endp = A(1); int base = AI(2);
    if (!s) { if (endp) wr64(endp, 0); RET(0); }
    char *e = (char *)s;
    unsigned long r = strtoul(s, &e, base);
    if (endp) wr64(endp, (uint64_t)(uintptr_t)e);
    RET((uint32_t)r);
}
static void msvcr_atoi_(CPU *c)
{
    const char *s = AS(0);
    RET(s ? (uint32_t)(int32_t)strtol(s, NULL, 10) : 0);
}
static void msvcr_strtod_(CPU *c)
{
    const char *s = AS(0); uint64_t endp = A(1);
    if (!s) { if (endp) wr64(endp, 0); c->xmm[0].f64[0] = 0.0; RETV(); }
    char *e = (char *)s;
    double r = strtod(s, &e);
    if (endp) wr64(endp, (uint64_t)(uintptr_t)e);
    c->xmm[0].f64[0] = r;
    RETV();
}
static void msvcr_atof_(CPU *c)
{
    const char *s = AS(0);
    c->xmm[0].f64[0] = s ? strtod(s, NULL) : 0.0;
    RETV();
}
static void msvcr_wcstod_(CPU *c)
{
    const uint16_t *ws = AW(0); uint64_t endp = A(1);
    if (!ws) { if (endp) wr64(endp, 0); c->xmm[0].f64[0] = 0.0; RETV(); }
    char *s = w16_to_utf8(ws, -1), *e = s;
    double r = strtod(s, &e);
    if (endp) wr64(endp, A(0) + (uint64_t)(e - s) * 2);
    free(s);
    c->xmm[0].f64[0] = r;
    RETV();
}
static void msvcr_wcstol_(CPU *c)
{
    const uint16_t *ws = AW(0); uint64_t endp = A(1); int base = AI(2);
    if (!ws) { if (endp) wr64(endp, 0); RET(0); }
    char *s = w16_to_utf8(ws, -1), *e = s;
    int32_t r = (int32_t)strtol(s, &e, base);
    if (endp) wr64(endp, A(0) + (uint64_t)(e - s) * 2);
    free(s); RET((uint32_t)r);
}
static void msvcr_wcstoul_(CPU *c)
{
    const uint16_t *ws = AW(0); uint64_t endp = A(1); int base = AI(2);
    if (!ws) { if (endp) wr64(endp, 0); RET(0); }
    char *s = w16_to_utf8(ws, -1), *e = s;
    uint32_t r = (uint32_t)strtoul(s, &e, base);
    if (endp) wr64(endp, A(0) + (uint64_t)(e - s) * 2);
    free(s); RET(r);
}
static void msvcr_strrev_(CPU *c)
{
    char *s = (char *)AP(0);
    if (s) { size_t n = strlen(s); for (size_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; } }
    RET(A(0));
}
static void msvcr_wcsrev_(CPU *c)
{
    uint16_t *s = (uint16_t *)AP(0);
    if (s) { size_t n = 0; while (s[n]) n++; for (size_t i = 0; i < n / 2; i++) { uint16_t t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; } }
    RET(A(0));
}

static void wd_iob_func(CPU *c)
{
    static uint8_t fake_iob[3 * 48];
    RET((uintptr_t)fake_iob);
}
static void wd_mb_cur_max(CPU *c) { RET(1); }
static void wd_lc_codepage(CPU *c) { RET(65001); }
static void wd_pctype_func(CPU *c)
{
    static uint16_t tbl[256];
    static int inited;
    if (!inited) {
        for (int i = 0; i < 256; i++) {
            uint16_t f = 0;
            if (isupper(i)) f |= 0x01;
            if (islower(i)) f |= 0x02;
            if (isdigit(i)) f |= 0x04;
            if (isspace(i)) f |= 0x08;
            if (ispunct(i)) f |= 0x10;
            if (iscntrl(i)) f |= 0x20;
            if (isxdigit(i)) f |= 0x80;
            if (isalpha(i)) f |= 0x100;
            tbl[i] = f;
        }
        inited = 1;
    }
    RET((uintptr_t)tbl);
}

/* ---- KERNEL32.dll drive & path ANSI helpers ---- */
static void GetLogicalDriveStringsA_(CPU *c)
{
    uint32_t cap = AU(0);
    char *buf = (char *)AP(1);
    const char drv[] = "C:\\\0";
    if (!buf || cap < 5) RET(4);
    memcpy(buf, drv, 5);
    RET(4);
}
static void GetLogicalDriveStringsW_(CPU *c)
{
    uint32_t cap = AU(0);
    uint16_t *buf = (uint16_t *)AP(1);
    static const uint16_t drv[5] = { 'C', ':', '\\', 0, 0 };
    if (!buf || cap < 5) RET(4);
    memcpy(buf, drv, sizeof drv);
    RET(4);
}
static void GetLogicalDrives_(CPU *c) { RET(1u << 2); /* C: */ }
static void GetDriveTypeA_(CPU *c) { RET(3 /* DRIVE_FIXED */); }
static void GetDriveTypeW_(CPU *c) { RET(3 /* DRIVE_FIXED */); }
static void GetDiskFreeSpaceExA_(CPU *c)
{
    uint64_t avail = 16ull * 1024 * 1024 * 1024;
    uint64_t total = 64ull * 1024 * 1024 * 1024;
    struct statvfs st;
    if (!statvfs(w64_userdir[0] ? w64_userdir : ".", &st)) {
        avail = (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
        total = (uint64_t)st.f_blocks * (uint64_t)st.f_frsize;
    }
    if (A(1)) wr64(A(1), avail);
    if (A(2)) wr64(A(2), total);
    if (A(3)) wr64(A(3), avail);
    RET(1);
}
static void GetDiskFreeSpaceA_(CPU *c)
{
    if (A(1)) wr32(A(1), 8);
    if (A(2)) wr32(A(2), 512);
    if (A(3)) wr32(A(3), 4000000);
    if (A(4)) wr32(A(4), 16000000);
    RET(1);
}
static void GetVolumeInformationA_(CPU *c)
{
    if (A(1) && AU(2)) snprintf((char *)AP(1), AU(2), "LocalDisk");
    if (A(3)) wr32(A(3), 0x12345678u);
    if (A(4)) wr32(A(4), 255);
    if (A(5)) wr32(A(5), 0x00000003u);
    if (A(6) && AU(7)) snprintf((char *)AP(6), AU(7), "NTFS");
    RET(1);
}
static void GetVolumeInformationW_(CPU *c)
{
    if (A(1) && AU(2)) utf8_to_w16("LocalDisk", (uint16_t *)AP(1), (int)AU(2));
    if (A(3)) wr32(A(3), 0x12345678u);
    if (A(4)) wr32(A(4), 255);
    if (A(5)) wr32(A(5), 0x00000003u);
    if (A(6) && AU(7)) utf8_to_w16("NTFS", (uint16_t *)AP(6), (int)AU(7));
    RET(1);
}
static void GetTempPathA_(CPU *c)
{
    const char *t = "C:\\Temp\\";
    uint32_t cap = AU(0);
    if (A(1) && cap > strlen(t)) snprintf((char *)AP(1), cap, "%s", t);
    RET((uint32_t)strlen(t));
}
static void GetTempFileNameA_(CPU *c)
{
    static uint32_t seq = 1;
    uint32_t u = AU(2) ? AU(2) : __atomic_fetch_add(&seq, 1, __ATOMIC_RELAXED);
    const char *dir = A(0) ? AS(0) : "C:\\Temp";
    const char *pfx = A(1) ? AS(1) : "wd";
    if (A(3)) snprintf((char *)AP(3), 260, "%s\\%.3s%04X.tmp", dir, pfx, u & 0xFFFFu);
    RET(u);
}
static void GetComputerNameA_(CPU *c)
{
    const char *nm = "WATCHDOGS-PC";
    uint32_t len = (uint32_t)strlen(nm);
    if (A(1)) {
        uint32_t cap = rd32(A(1));
        if (A(0) && cap > len) { memcpy(AP(0), nm, len + 1); wr32(A(1), len); RET(1); }
        wr32(A(1), len + 1);
    }
    RET(0);
}
static void GetComputerNameW_(CPU *c)
{
    const char *nm = "WATCHDOGS-PC";
    uint32_t len = (uint32_t)strlen(nm);
    if (A(1)) {
        uint32_t cap = rd32(A(1));
        if (A(0) && cap > len) { utf8_to_w16(nm, (uint16_t *)AP(0), (int)cap); wr32(A(1), len); RET(1); }
        wr32(A(1), len + 1);
    }
    RET(0);
}
static void GetSystemDirectoryA_(CPU *c)
{
    const char *s = "C:\\Windows\\System32";
    uint32_t len = (uint32_t)strlen(s);
    if (A(0) && AU(1) > len) memcpy(AP(0), s, len + 1);
    RET(len);
}
static void GetWindowsDirectoryA_(CPU *c)
{
    const char *s = "C:\\Windows";
    uint32_t len = (uint32_t)strlen(s);
    if (A(0) && AU(1) > len) memcpy(AP(0), s, len + 1);
    RET(len);
}
static void CheckRemoteDebuggerPresent_(CPU *c)
{
    if (w64_trace) w64_log("[k32] CheckRemoteDebuggerPresent(h=%#llx out=%#llx old=%#llx)", (unsigned long long)A(0), (unsigned long long)A(1), A(1) ? (unsigned long long)rd64(A(1)) : 0ull);
    if (A(1)) wr32(A(1), 0);
    RET(1);
}
static void GetVersion_(CPU *c)
{
    /* Windows 7 SP1: major=6, minor=1, build=7601 */
    RET(0x1DB10106u);
}
static void GetVersionExA_(CPU *c)
{
    uint8_t *p = AP(0);
    if (!p) RET(0);
    uint32_t sz = rd32(A(0));
    if (sz >= 148) {
        memset(p + 4, 0, sz - 4);
        wr32(A(0) + 4, 6);    /* Major */
        wr32(A(0) + 8, 1);    /* Minor */
        wr32(A(0) + 12, 7601); /* Build */
        wr32(A(0) + 16, 2);   /* VER_PLATFORM_WIN32_NT */
        strcpy((char *)(p + 20), "Service Pack 1");
        if (sz >= 156) { wr16(A(0) + 148, 1); wr16(A(0) + 150, 0); }
    }
    RET(1);
}
static void GetVersionExW_(CPU *c)
{
    uint8_t *p = AP(0);
    if (!p) RET(0);
    uint32_t sz = rd32(A(0));
    if (sz >= 276) {
        memset(p + 4, 0, sz - 4);
        wr32(A(0) + 4, 6);
        wr32(A(0) + 8, 1);
        wr32(A(0) + 12, 7601);
        wr32(A(0) + 16, 2);
        utf8_to_w16("Service Pack 1", (uint16_t *)(p + 20), 128);
        if (sz >= 284) { wr16(A(0) + 276, 1); wr16(A(0) + 278, 0); }
    }
    RET(1);
}
static void GetUserGeoID_(CPU *c) { RET(244 /* United States */); }
static void GetUserDefaultUILanguage_(CPU *c) { RET(0x0409 /* en-US */); }
static void GetSystemDefaultUILanguage_(CPU *c) { RET(0x0409); }
static void GetSystemDefaultLCID_(CPU *c) { RET(0x0409); }
static void GetPrivateProfileStringA_(CPU *c)
{
    const char *def = A(2) ? AS(2) : "";
    char *out = (char *)AP(3);
    uint32_t cap = AU(4);
    if (!out || !cap) RET(0);
    size_t n = strlen(def);
    if (n >= cap) n = cap - 1;
    memcpy(out, def, n);
    out[n] = 0;
    RET((uint32_t)n);
}
static void GetPrivateProfileIntA_(CPU *c) { RET(AU(2)); }
static void GetShortPathNameA_(CPU *c)
{
    const char *src = AS(0);
    char *dst = (char *)AP(1);
    uint32_t cap = AU(2);
    if (!src) RET(0);
    uint32_t len = (uint32_t)strlen(src);
    if (dst && cap > len) memcpy(dst, src, len + 1);
    RET(len);
}
static void GetLongPathNameA_(CPU *c) { GetShortPathNameA_(c); }
static void lstrlenA_(CPU *c) { RET(A(0) ? (uint32_t)strlen(AS(0)) : 0); }
static void lstrlenW_(CPU *c) { RET(A(0) ? (uint32_t)w16len(AW(0)) : 0); }
static void lstrcpyA_(CPU *c) { if (A(0) && A(1)) strcpy((char *)AP(0), AS(1)); RET(A(0)); }
static void lstrcpynA_(CPU *c)
{
    char *d = (char *)AP(0);
    const char *s = AS(1);
    int n = (int)AU(2);
    if (d && s && n > 0) { strncpy(d, s, (size_t)(n - 1)); d[n - 1] = 0; }
    RET(A(0));
}
static void lstrcatA_(CPU *c) { if (A(0) && A(1)) strcat((char *)AP(0), AS(1)); RET(A(0)); }
static void lstrcmpA_(CPU *c) { RET((uint32_t)strcmp(AS(0), AS(1))); }
static void lstrcmpiA_(CPU *c) { RET((uint32_t)strcasecmp(AS(0), AS(1))); }
static void GlobalLock_(CPU *c) { RET(A(0)); }
static void GlobalUnlock_(CPU *c) { RET(1); }
static void GlobalAlloc_(CPU *c) { void *p = calloc(1, A(1) ? A(1) : 16); RET((uintptr_t)p); }
static void GlobalFree_(CPU *c) { free(AP(0)); RET(0); }
static void LocalLock_(CPU *c) { RET(A(0)); }
static void LocalUnlock_(CPU *c) { RET(1); }
static void CreateToolhelp32Snapshot_(CPU *c) { RET(~0ull); }
static void GetProcessAffinityMask_(CPU *c)
{
    uint64_t mask = 0xFF;
    if (A(1)) wr64(A(1), mask);
    if (A(2)) wr64(A(2), mask);
    RET(1);
}
static void GetSystemFirmwareTable_(CPU *c) { RET(0); }
static void EnumSystemFirmwareTables_(CPU *c) { RET(0); }

/* ---- D3DCOMPILER_43.dll / D3DCOMPILER_47.dll ---- */
typedef struct {
    uint64_t *vtbl;
    int32_t ref;
    void *data;
    size_t size;
} wd_blob_t;

static void blob_qi_(CPU *c) { if (A(2)) wr64(A(2), A(0)); RET(0); }
static void blob_addref_(CPU *c) { wd_blob_t *b = (wd_blob_t *)AP(0); RET(b ? (uint32_t)__atomic_add_fetch(&b->ref, 1, __ATOMIC_RELAXED) : 1); }
static void blob_release_(CPU *c)
{
    wd_blob_t *b = (wd_blob_t *)AP(0);
    if (!b) RET(0);
    int32_t r = __atomic_sub_fetch(&b->ref, 1, __ATOMIC_ACQ_REL);
    if (r <= 0) { free(b->data); free(b); RET(0); }
    RET((uint32_t)r);
}
static void blob_ptr_(CPU *c) { wd_blob_t *b = (wd_blob_t *)AP(0); RET(b ? (uint64_t)(uintptr_t)b->data : 0); }
static void blob_size_(CPU *c) { wd_blob_t *b = (wd_blob_t *)AP(0); RET(b ? (uint64_t)b->size : 0); }

static uint64_t g_blob_vtbl[5];
static pthread_once_t g_blob_once = PTHREAD_ONCE_INIT;
static void blob_init_vtbl(void)
{
    g_blob_vtbl[0] = w64_hostfn("ID3DBlob::QueryInterface", blob_qi_);
    g_blob_vtbl[1] = w64_hostfn("ID3DBlob::AddRef", blob_addref_);
    g_blob_vtbl[2] = w64_hostfn("ID3DBlob::Release", blob_release_);
    g_blob_vtbl[3] = w64_hostfn("ID3DBlob::GetBufferPointer", blob_ptr_);
    g_blob_vtbl[4] = w64_hostfn("ID3DBlob::GetBufferSize", blob_size_);
}
static wd_blob_t *make_wd_blob(const void *src, size_t sz)
{
    pthread_once(&g_blob_once, blob_init_vtbl);
    wd_blob_t *b = calloc(1, sizeof *b);
    b->vtbl = g_blob_vtbl;
    b->ref = 1;
    b->data = calloc(1, sz ? sz : 16);
    if (src && sz) memcpy(b->data, src, sz);
    b->size = sz;
    return b;
}
static void D3DCreateBlob_(CPU *c)
{
    wd_blob_t *b = make_wd_blob(NULL, (size_t)A(0));
    if (A(1)) wr64(A(1), (uint64_t)(uintptr_t)b);
    RET(0);
}
static int dxbc_extract_blob(const uint8_t *src, size_t src_sz, int want_in, int want_out, uint64_t out_pp)
{
    if (!src || src_sz < 32 || memcmp(src, "DXBC", 4) != 0 || !out_pp) return -1;
    uint32_t nchunks = 0;
    memcpy(&nchunks, src + 28, 4);
    if (nchunks == 0 || nchunks > 64 || 32u + nchunks * 4u > src_sz) return -1;
    uint32_t match_off[8], match_len[8];
    uint32_t nmatch = 0;
    size_t payload = 0;
    for (uint32_t i = 0; i < nchunks && nmatch < 8; i++) {
        uint32_t off = 0;
        memcpy(&off, src + 32 + i * 4, 4);
        if ((size_t)off + 8 > src_sz) continue;
        const uint8_t *ch = src + off;
        uint32_t csz = 0;
        memcpy(&csz, ch + 4, 4);
        if ((size_t)off + 8 + csz > src_sz) continue;
        int is_in  = (!memcmp(ch, "ISGN", 4) || !memcmp(ch, "ISG1", 4));
        int is_out = (!memcmp(ch, "OSGN", 4) || !memcmp(ch, "OSG1", 4) || !memcmp(ch, "OSG5", 4));
        if ((want_in && is_in) || (want_out && is_out)) {
            match_off[nmatch] = off;
            match_len[nmatch] = 8u + csz;
            payload += 8u + csz;
            nmatch++;
        }
    }
    if (nmatch == 0) {
        /* Fallback: wrap the whole DXBC bytecode so CreateInputLayout still succeeds. */
        wd_blob_t *b = make_wd_blob(src, src_sz);
        wr64(out_pp, (uint64_t)(uintptr_t)b);
        return 0;
    }
    size_t hdr_sz = 32u + (size_t)nmatch * 4u;
    size_t total = hdr_sz + payload;
    uint8_t *dst = calloc(1, total);
    memcpy(dst, "DXBC", 4);
    uint32_t ver = 1, tot32 = (uint32_t)total;
    memcpy(dst + 20, &ver, 4);
    memcpy(dst + 24, &tot32, 4);
    memcpy(dst + 28, &nmatch, 4);
    uint32_t cur = (uint32_t)hdr_sz;
    for (uint32_t i = 0; i < nmatch; i++) {
        memcpy(dst + 32 + i * 4, &cur, 4);
        memcpy(dst + cur, src + match_off[i], match_len[i]);
        cur += match_len[i];
    }
    wd_blob_t *b = make_wd_blob(dst, total);
    free(dst);
    wr64(out_pp, (uint64_t)(uintptr_t)b);
    return 0;
}
static void D3DGetInputSignatureBlob_(CPU *c)
{
    RET(dxbc_extract_blob((const uint8_t *)AP(0), (size_t)A(1), 1, 0, A(2)) == 0 ? 0u : 0x80004005u);
}
static void D3DGetOutputSignatureBlob_(CPU *c)
{
    RET(dxbc_extract_blob((const uint8_t *)AP(0), (size_t)A(1), 0, 1, A(2)) == 0 ? 0u : 0x80004005u);
}
static void D3DGetInputAndOutputSignatureBlob_(CPU *c)
{
    RET(dxbc_extract_blob((const uint8_t *)AP(0), (size_t)A(1), 1, 1, A(2)) == 0 ? 0u : 0x80004005u);
}
static void D3DGetBlobPart_(CPU *c)
{
    /* (pSrcData, SrcDataSize, Part, Flags, ppPart) */
    uint32_t part = AU(2);
    int win = (part == 0 || part == 2);
    int wout = (part == 1 || part == 2);
    RET(dxbc_extract_blob((const uint8_t *)AP(0), (size_t)A(1), win, wout, A(4)) == 0 ? 0u : 0x80004005u);
}
static void D3DStripShader_(CPU *c)
{
    /* (pShaderBytecode, BytecodeLength, uStripFlags, ppStrippedBlob) */
    if (!A(0) || !A(1) || !A(3)) RET(0x80070057u);
    wd_blob_t *b = make_wd_blob(AP(0), (size_t)A(1));
    wr64(A(3), (uint64_t)(uintptr_t)b);
    RET(0);
}

/* ---- WTSAPI32.dll ---- */
static void WTSSendMessageW_(CPU *c)
{
    uint64_t resp_ptr = w64_arg(c, 8);
    if (resp_ptr) wr32(resp_ptr, 1 /* IDOK */);
    RET(1);
}

/* ---- OLE32 IStream (CreateStreamOnHGlobal) & GDI+ ---- */
typedef struct {
    uint64_t vtbl;
    uint64_t hglobal;
    int32_t refcnt;
    int32_t del_on_rel;
} wd_istream_t;

static uint64_t g_istream_vtbl[14];
static void istream_qi_(CPU *c) { if (A(2)) wr64(A(2), A(0)); RET(0); }
static void istream_addref_(CPU *c)
{
    wd_istream_t *s = (wd_istream_t *)AP(0);
    RET(s ? (uint32_t)(++s->refcnt) : 1u);
}
static void istream_release_(CPU *c)
{
    wd_istream_t *s = (wd_istream_t *)AP(0);
    if (!s) RET(0);
    int32_t r = --s->refcnt;
    if (r <= 0) { free(s); RET(0); }
    RET((uint32_t)r);
}
static void istream_stub_ok_(CPU *c) { RET(0); }
static void istream_read_(CPU *c) { if (A(3)) wr32(A(3), 0); RET(1 /* S_FALSE */); }
static void istream_write_(CPU *c) { if (A(3)) wr32(A(3), AU(2)); RET(0); }
static void istream_seek_(CPU *c) { if (A(3)) wr64(A(3), 0); RET(0); }
static void istream_stat_(CPU *c) { if (A(1)) memset(AP(1), 0, 80); RET(0); }

static void CreateStreamOnHGlobal_(CPU *c)
{
    if (!g_istream_vtbl[0]) {
        g_istream_vtbl[0] = w64_hostfn("IStream::QueryInterface", istream_qi_);
        g_istream_vtbl[1] = w64_hostfn("IStream::AddRef", istream_addref_);
        g_istream_vtbl[2] = w64_hostfn("IStream::Release", istream_release_);
        g_istream_vtbl[3] = w64_hostfn("IStream::Read", istream_read_);
        g_istream_vtbl[4] = w64_hostfn("IStream::Write", istream_write_);
        g_istream_vtbl[5] = w64_hostfn("IStream::Seek", istream_seek_);
        g_istream_vtbl[6] = w64_hostfn("IStream::SetSize", istream_stub_ok_);
        g_istream_vtbl[7] = w64_hostfn("IStream::CopyTo", istream_stub_ok_);
        g_istream_vtbl[8] = w64_hostfn("IStream::Commit", istream_stub_ok_);
        g_istream_vtbl[9] = w64_hostfn("IStream::Revert", istream_stub_ok_);
        g_istream_vtbl[10] = w64_hostfn("IStream::LockRegion", istream_stub_ok_);
        g_istream_vtbl[11] = w64_hostfn("IStream::UnlockRegion", istream_stub_ok_);
        g_istream_vtbl[12] = w64_hostfn("IStream::Stat", istream_stat_);
        g_istream_vtbl[13] = w64_hostfn("IStream::Clone", istream_stub_ok_);
    }
    wd_istream_t *s = calloc(1, sizeof *s);
    s->vtbl = (uint64_t)(uintptr_t)g_istream_vtbl;
    s->hglobal = A(0);
    s->del_on_rel = AI(1);
    s->refcnt = 1;
    if (A(2)) wr64(A(2), (uint64_t)(uintptr_t)s);
    RET(0 /* S_OK */);
}
static void GetHGlobalFromStream_(CPU *c)
{
    wd_istream_t *s = (wd_istream_t *)AP(0);
    if (A(1)) wr64(A(1), s ? s->hglobal : 0);
    RET(s ? 0u : 0x80004005u);
}
static void GdipAlloc_(CPU *c) { RET((uint64_t)(uintptr_t)calloc(1, A(0) ? (size_t)A(0) : 16)); }
static void GdipFree_(CPU *c) { free(AP(0)); RETV(); }
static void GdiplusStartup_(CPU *c) { if (A(0)) wr64(A(0), 0x6D1001ull); RET(0); }
static void GdipCreateBitmap_(CPU *c) { if (A(1)) wr64(A(1), (uint64_t)(uintptr_t)calloc(1, 64)); RET(0); }
static void GdipCreateHBITMAP_(CPU *c) { if (A(1)) wr64(A(1), 0x6D2001ull); RET(0); }
static void GdipGetImageWidth_(CPU *c) { if (A(1)) wr32(A(1), 640); RET(0); }
static void GdipGetImageHeight_(CPU *c) { if (A(1)) wr32(A(1), 360); RET(0); }
static void GdipDisposeImage_(CPU *c) { free(AP(0)); RET(0); }

/* ---- CRYPT32.dll / WINTRUST.dll (PE Authenticode DER CN reader) ---- */
static void WinVerifyTrust_(CPU *c) { RET(0 /* ERROR_SUCCESS */); }

typedef struct {
    uint32_t encoding;
    uint32_t _pad0;
    uint64_t pb_encoded;
    uint32_t cb_encoded;
    uint32_t _pad1;
    uint64_t p_cert_info;
    uint64_t h_store;
    char cn[256];
} wd_cert_ctx_t;

static void extract_pe_authenticode_cn(const char *host_path, char *out, size_t cap)
{
    out[0] = 0;
    FILE *f = fopen(host_path, "rb");
    if (!f) return;
    uint8_t hdr[0x400];
    if (fread(hdr, 1, sizeof hdr, f) < 0x100) { fclose(f); return; }
    uint32_t pe_off = 0;
    memcpy(&pe_off, hdr + 0x3C, 4);
    if (pe_off + 0x100 > sizeof hdr) { fclose(f); return; }
    uint16_t magic = 0;
    memcpy(&magic, hdr + pe_off + 24, 2);
    uint32_t dd_off = pe_off + 24 + (magic == 0x20B ? 112u : 96u) + 4u * 8u; /* Security dir */
    uint32_t sec_off = 0, sec_sz = 0;
    memcpy(&sec_off, hdr + dd_off, 4);
    memcpy(&sec_sz, hdr + dd_off + 4, 4);
    if (!sec_off || sec_sz < 16 || sec_sz > 256 * 1024) { fclose(f); return; }
    uint8_t *buf = malloc(sec_sz);
    if (!buf) { fclose(f); return; }
    if (fseek(f, (long)sec_off, SEEK_SET) != 0 || fread(buf, 1, sec_sz, f) != sec_sz) {
        free(buf); fclose(f); return;
    }
    fclose(f);
    /* Scan DER PKCS#7 for OID 2.5.4.3 (06 03 55 04 03 = id-at-commonName).
     * Pick the non-CA/non-timestamp leaf signer CN (fallback to last CN seen). */
    char last_cn[256] = { 0 };
    for (size_t i = 0; i + 8 < sec_sz; i++) {
        if (buf[i] == 0x06 && buf[i+1] == 0x03 && buf[i+2] == 0x55 && buf[i+3] == 0x04 && buf[i+4] == 0x03) {
            uint8_t tag = buf[i+5];
            uint8_t slen = buf[i+6];
            if ((tag == 0x0C || tag == 0x13 || tag == 0x14 || tag == 0x16) && slen > 0 && slen < 128 && i + 7 + slen <= sec_sz) {
                char tmp[256];
                memcpy(tmp, buf + i + 7, slen);
                tmp[slen] = 0;
                snprintf(last_cn, sizeof last_cn, "%s", tmp);
                if (!strstr(tmp, "CA") && !strstr(tmp, "Root") && !strstr(tmp, "Time") &&
                    !strstr(tmp, "VeriSign") && !strstr(tmp, "DigiCert") && !strstr(tmp, "Symantec") &&
                    !strstr(tmp, "Thawte") && !strstr(tmp, "Class 3")) {
                    snprintf(out, cap, "%s", tmp);
                    break;
                }
            }
        }
    }
    if (!out[0] && last_cn[0]) snprintf(out, cap, "%s", last_cn);
    free(buf);
}

static uint8_t g_fake_signer_blob[16] = { 1, 2, 3, 4 };
static uint8_t g_fake_cert_info[256];

static void CryptQueryObject_(CPU *c)
{
    uint32_t obj_type = AU(0);
    uint64_t pv_obj = A(1);
    uint64_t p_enc = A(5), p_ctype = A(6), p_ftype = A(7), p_store = A(8), p_msg = A(9), p_ctx = A(10);
    wd_cert_ctx_t *ctx = calloc(1, sizeof *ctx);
    ctx->encoding = 0x10001u;
    ctx->p_cert_info = (uint64_t)(uintptr_t)g_fake_cert_info;
    ctx->h_store = (uint64_t)(uintptr_t)ctx;
    if (obj_type == 1 /* CERT_QUERY_OBJECT_FILE */ && pv_obj) {
        char *win = w16_to_utf8((const uint16_t *)(uintptr_t)pv_obj, -1);
        char host[1024];
        w64_host_path(win, host, sizeof host);
        extract_pe_authenticode_cn(host, ctx->cn, sizeof ctx->cn);
        w64_log("[crypt] CryptQueryObject(%s) -> CN=\"%s\"", win, ctx->cn);
        free(win);
    }
    if (p_enc) wr32(p_enc, 0x10001u);
    if (p_ctype) wr32(p_ctype, 10u /* CERT_QUERY_CONTENT_PKCS7_SIGNED_EMBED */);
    if (p_ftype) wr32(p_ftype, 1u /* CERT_QUERY_FORMAT_BINARY */);
    if (p_store) wr64(p_store, (uint64_t)(uintptr_t)ctx);
    if (p_msg) wr64(p_msg, (uint64_t)(uintptr_t)ctx);
    if (p_ctx) wr64(p_ctx, 0);
    RET(1);
}
static void CryptMsgGetParam_(CPU *c)
{
    uint64_t pv = A(3), pcb = A(4);
    const uint32_t sz = 176; /* sizeof(CMSG_SIGNER_INFO) on x64 */
    if (!pcb) RET(0);
    if (!pv) { wr32(pcb, sz); RET(1); }
    uint32_t cap = rd32(pcb);
    if (cap < sz) { wr32(pcb, sz); w64_set_last_error(234); RET(0); }
    memset((void *)(uintptr_t)pv, 0, sz);
    wr32(pv + 0x00, 1); /* dwVersion */
    wr32(pv + 0x08, 4); wr64(pv + 0x10, (uint64_t)(uintptr_t)g_fake_signer_blob); /* Issuer */
    wr32(pv + 0x18, 4); wr64(pv + 0x20, (uint64_t)(uintptr_t)g_fake_signer_blob); /* SerialNumber */
    wr32(pcb, sz);
    RET(1);
}
static void CertFindCertificateInStore_(CPU *c)
{
    uint64_t hstore = A(0);
    RET(hstore ? hstore : (uint64_t)(uintptr_t)g_fake_cert_info);
}
static void CertGetNameStringW_(CPU *c)
{
    wd_cert_ctx_t *ctx = (wd_cert_ctx_t *)AP(0);
    uint16_t *out = (uint16_t *)AP(4);
    uint32_t cap = AU(5);
    const char *cn = (ctx && ctx->cn[0]) ? ctx->cn : "";
    int need = utf8_to_w16(cn, NULL, 0);
    if (!out || !cap) RET((uint32_t)need);
    utf8_to_w16(cn, out, (int)cap);
    if ((uint32_t)need > cap) out[cap - 1] = 0;
    RET((uint32_t)need < cap ? (uint32_t)need : cap);
}
static void CertGetNameStringA_(CPU *c)
{
    wd_cert_ctx_t *ctx = (wd_cert_ctx_t *)AP(0);
    char *out = (char *)AP(4);
    uint32_t cap = AU(5);
    const char *cn = (ctx && ctx->cn[0]) ? ctx->cn : "";
    uint32_t need = (uint32_t)strlen(cn) + 1;
    if (!out || !cap) RET(need);
    snprintf(out, cap, "%s", cn);
    RET(need < cap ? need : cap);
}

static const w64_export_t wd_compat_exports[] = {
    /* KERNEL32.dll */
    { "KERNEL32.dll", "GetLogicalDriveStringsA", GetLogicalDriveStringsA_ },
    { "KERNEL32.dll", "GetLogicalDriveStringsW", GetLogicalDriveStringsW_ },
    { "KERNEL32.dll", "GetLogicalDrives", GetLogicalDrives_ },
    { "KERNEL32.dll", "GetDriveTypeA", GetDriveTypeA_ },
    { "KERNEL32.dll", "GetDriveTypeW", GetDriveTypeW_ },
    { "KERNEL32.dll", "GetDiskFreeSpaceExA", GetDiskFreeSpaceExA_ },
    { "KERNEL32.dll", "GetDiskFreeSpaceA", GetDiskFreeSpaceA_ },
    { "KERNEL32.dll", "GetVolumeInformationA", GetVolumeInformationA_ },
    { "KERNEL32.dll", "GetVolumeInformationW", GetVolumeInformationW_ },
    { "KERNEL32.dll", "GetTempPathA", GetTempPathA_ },
    { "KERNEL32.dll", "GetTempFileNameA", GetTempFileNameA_ },
    { "KERNEL32.dll", "GetComputerNameA", GetComputerNameA_ },
    { "KERNEL32.dll", "GetComputerNameW", GetComputerNameW_ },
    { "KERNEL32.dll", "GetSystemDirectoryA", GetSystemDirectoryA_ },
    { "KERNEL32.dll", "GetWindowsDirectoryA", GetWindowsDirectoryA_ },
    { "KERNEL32.dll", "CheckRemoteDebuggerPresent", CheckRemoteDebuggerPresent_ },
    { "KERNEL32.dll", "GetVersion", GetVersion_ },
    { "KERNEL32.dll", "GetVersionExA", GetVersionExA_ },
    { "KERNEL32.dll", "GetVersionExW", GetVersionExW_ },
    { "KERNEL32.dll", "GetUserGeoID", GetUserGeoID_ },
    { "KERNEL32.dll", "GetUserDefaultUILanguage", GetUserDefaultUILanguage_ },
    { "KERNEL32.dll", "GetSystemDefaultUILanguage", GetSystemDefaultUILanguage_ },
    { "KERNEL32.dll", "GetSystemDefaultLCID", GetSystemDefaultLCID_ },
    { "KERNEL32.dll", "GetPrivateProfileStringA", GetPrivateProfileStringA_ },
    { "KERNEL32.dll", "GetPrivateProfileIntA", GetPrivateProfileIntA_ },
    { "KERNEL32.dll", "WritePrivateProfileStringA", wd_ret1 },
    { "KERNEL32.dll", "GetShortPathNameA", GetShortPathNameA_ },
    { "KERNEL32.dll", "GetLongPathNameA", GetLongPathNameA_ },
    { "KERNEL32.dll", "lstrlenA", lstrlenA_ },
    { "KERNEL32.dll", "lstrlenW", lstrlenW_ },
    { "KERNEL32.dll", "lstrcpyA", lstrcpyA_ },
    { "KERNEL32.dll", "lstrcpynA", lstrcpynA_ },
    { "KERNEL32.dll", "lstrcatA", lstrcatA_ },
    { "KERNEL32.dll", "lstrcmpA", lstrcmpA_ },
    { "KERNEL32.dll", "lstrcmpiA", lstrcmpiA_ },
    { "KERNEL32.dll", "GlobalAlloc", GlobalAlloc_ },
    { "KERNEL32.dll", "GlobalFree", GlobalFree_ },
    { "KERNEL32.dll", "GlobalLock", GlobalLock_ },
    { "KERNEL32.dll", "GlobalUnlock", GlobalUnlock_ },
    { "KERNEL32.dll", "LocalLock", LocalLock_ },
    { "KERNEL32.dll", "LocalUnlock", LocalUnlock_ },
    { "KERNEL32.dll", "CreateToolhelp32Snapshot", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "Process32First", wd_ret0 },
    { "KERNEL32.dll", "Process32Next", wd_ret0 },
    { "KERNEL32.dll", "Process32FirstW", wd_ret0 },
    { "KERNEL32.dll", "Process32NextW", wd_ret0 },
    { "KERNEL32.dll", "Module32First", wd_ret0 },
    { "KERNEL32.dll", "Module32Next", wd_ret0 },
    { "KERNEL32.dll", "Module32FirstW", wd_ret0 },
    { "KERNEL32.dll", "Module32NextW", wd_ret0 },
    { "KERNEL32.dll", "GetProcessAffinityMask", GetProcessAffinityMask_ },
    { "KERNEL32.dll", "SetProcessAffinityMask", wd_ret1 },
    { "KERNEL32.dll", "VirtualLock", wd_ret1 },
    { "KERNEL32.dll", "VirtualUnlock", wd_ret1 },
    { "KERNEL32.dll", "GetSystemFirmwareTable", GetSystemFirmwareTable_ },
    { "KERNEL32.dll", "EnumSystemFirmwareTables", EnumSystemFirmwareTables_ },
    { "KERNEL32.dll", "FatalAppExitA", wd_ret_void },
    { "KERNEL32.dll", "FatalAppExitW", wd_ret_void },
    { "KERNEL32.dll", "HeapValidate", wd_ret1 },
    { "KERNEL32.dll", "HeapCompact", wd_ret0 },
    { "KERNEL32.dll", "IsDBCSLeadByte", wd_ret0 },
    { "KERNEL32.dll", "IsDBCSLeadByteEx", wd_ret0 },
    { "KERNEL32.dll", "EnumSystemLocalesA", wd_ret1 },
    { "KERNEL32.dll", "GetGeoInfoW", wd_ret0 },
    { "KERNEL32.dll", "GetGeoInfoA", wd_ret0 },
    { "KERNEL32.dll", "OpenProcess", wd_ret0 },
    { "KERNEL32.dll", "GetProcessTimes", wd_ret1 },
    { "KERNEL32.dll", "GetThreadTimes", wd_ret1 },
    { "KERNEL32.dll", "SetProcessWorkingSetSize", wd_ret1 },
    { "KERNEL32.dll", "CreateIoCompletionPort", wd_ret0 },
    { "KERNEL32.dll", "GetQueuedCompletionStatus", wd_ret0 },
    { "KERNEL32.dll", "PostQueuedCompletionStatus", wd_ret0 },
    { "KERNEL32.dll", "CreateTimerQueue", wd_ret1 },
    { "KERNEL32.dll", "CreateTimerQueueTimer", wd_ret1 },
    { "KERNEL32.dll", "DeleteTimerQueueTimer", wd_ret1 },
    { "KERNEL32.dll", "DeleteTimerQueueEx", wd_ret1 },
    { "KERNEL32.dll", "RegisterWaitForSingleObject", wd_ret1 },
    { "KERNEL32.dll", "UnregisterWait", wd_ret1 },
    { "KERNEL32.dll", "UnregisterWaitEx", wd_ret1 },
    { "KERNEL32.dll", "QueueUserAPC", wd_ret1 },
    { "KERNEL32.dll", "CreateNamedPipeA", wd_ret0 },
    { "KERNEL32.dll", "WaitNamedPipeA", wd_ret0 },
    { "KERNEL32.dll", "ConnectNamedPipe", wd_ret0 },
    { "KERNEL32.dll", "DisconnectNamedPipe", wd_ret1 },
    { "KERNEL32.dll", "PeekNamedPipe", wd_ret0 },
    { "KERNEL32.dll", "OpenFileMappingA", wd_ret0 },
    { "KERNEL32.dll", "OpenFileMappingW", wd_ret0 },
    { "KERNEL32.dll", "CreateEventA", wd_ret0 },
    { "KERNEL32.dll", "OpenEventA", wd_ret0 },
    { "KERNEL32.dll", "CreateMutexA", wd_ret0 },
    { "KERNEL32.dll", "OpenMutexA", wd_ret0 },
    { "KERNEL32.dll", "CreateSemaphoreA", wd_ret0 },
    { "KERNEL32.dll", "OpenSemaphoreA", wd_ret0 },
    { "KERNEL32.dll", "CreateProcessA", wd_ret0 },
    { "KERNEL32.dll", "SetThreadPriorityBoost", wd_ret1 },
    { "KERNEL32.dll", "GetThreadPriorityBoost", wd_ret1 },
    { "KERNEL32.dll", "SetPriorityClass", wd_ret1 },
    { "KERNEL32.dll", "GetPriorityClass", wd_ret0 },
    { "KERNEL32.dll", "SetProcessPriorityBoost", wd_ret1 },
    { "KERNEL32.dll", "GetProcessPriorityBoost", wd_ret1 },
    { "KERNEL32.dll", "SetThreadIdealProcessor", wd_ret0 },
    { "KERNEL32.dll", "SetThreadIdealProcessorEx", wd_ret1 },
    { "KERNEL32.dll", "GetThreadIdealProcessorEx", wd_ret1 },
    { "KERNEL32.dll", "GetActiveProcessorCount", wd_ret1 },
    { "KERNEL32.dll", "GetMaximumProcessorCount", wd_ret1 },
    { "KERNEL32.dll", "GetActiveProcessorGroupCount", wd_ret1 },
    { "KERNEL32.dll", "GetMaximumProcessorGroupCount", wd_ret1 },
    { "KERNEL32.dll", "GetProcessHandleCount", wd_ret1 },
    { "KERNEL32.dll", "GetProcessIoCounters", wd_ret1 },
    { "KERNEL32.dll", "GetProcessId", wd_ret1 },
    { "KERNEL32.dll", "GetThreadId", wd_ret1 },
    { "KERNEL32.dll", "GetProcessIdOfThread", wd_ret1 },
    { "KERNEL32.dll", "OpenThread", wd_ret0 },
    { "KERNEL32.dll", "CreateRemoteThread", wd_ret0 },
    { "KERNEL32.dll", "ReadProcessMemory", wd_ret0 },
    { "KERNEL32.dll", "WriteProcessMemory", wd_ret0 },
    { "KERNEL32.dll", "VirtualAllocEx", wd_ret0 },
    { "KERNEL32.dll", "VirtualFreeEx", wd_ret1 },
    { "KERNEL32.dll", "VirtualProtectEx", wd_ret1 },
    { "KERNEL32.dll", "VirtualQueryEx", wd_ret0 },
    { "KERNEL32.dll", "GetSystemTimes", wd_ret1 },
    { "KERNEL32.dll", "QueryThreadCycleTime", wd_ret1 },
    { "KERNEL32.dll", "QueryProcessCycleTime", wd_ret1 },
    { "KERNEL32.dll", "QueryUnbiasedInterruptTime", wd_ret1 },
    { "KERNEL32.dll", "GetThreadLocale", GetSystemDefaultLCID_ },
    { "KERNEL32.dll", "SetThreadLocale", wd_ret1 },
    { "KERNEL32.dll", "GetThreadUILanguage", GetUserDefaultUILanguage_ },
    { "KERNEL32.dll", "SetThreadUILanguage", GetUserDefaultUILanguage_ },
    { "KERNEL32.dll", "FindResourceA", wd_ret0 },
    { "KERNEL32.dll", "FindResourceW", wd_ret0 },
    { "KERNEL32.dll", "FindResourceExA", wd_ret0 },
    { "KERNEL32.dll", "FindResourceExW", wd_ret0 },
    { "KERNEL32.dll", "LoadResource", wd_ret0 },
    { "KERNEL32.dll", "LockResource", wd_ret0 },
    { "KERNEL32.dll", "SizeofResource", wd_ret0 },
    { "KERNEL32.dll", "FreeResource", wd_ret0 },
    { "KERNEL32.dll", "SetDllDirectoryA", wd_ret1 },
    { "KERNEL32.dll", "SetDllDirectoryW", wd_ret1 },
    { "KERNEL32.dll", "GetDllDirectoryA", wd_ret0 },
    { "KERNEL32.dll", "GetDllDirectoryW", wd_ret0 },
    { "KERNEL32.dll", "SearchPathA", wd_ret0 },
    { "KERNEL32.dll", "SearchPathW", wd_ret0 },
    { "KERNEL32.dll", "CreateHardLinkA", wd_ret0 },
    { "KERNEL32.dll", "CreateHardLinkW", wd_ret0 },
    { "KERNEL32.dll", "CreateSymbolicLinkA", wd_ret0 },
    { "KERNEL32.dll", "CreateSymbolicLinkW", wd_ret0 },
    { "KERNEL32.dll", "GetFinalPathNameByHandleA", wd_ret0 },
    { "KERNEL32.dll", "GetFinalPathNameByHandleW", wd_ret0 },
    { "KERNEL32.dll", "ReadDirectoryChangesW", wd_ret0 },
    { "KERNEL32.dll", "FindFirstChangeNotificationA", wd_ret0 },
    { "KERNEL32.dll", "FindFirstChangeNotificationW", wd_ret0 },
    { "KERNEL32.dll", "FindNextChangeNotification", wd_ret0 },
    { "KERNEL32.dll", "FindCloseChangeNotification", wd_ret1 },
    { "KERNEL32.dll", "CreateWaitableTimerA", wd_ret0 },
    { "KERNEL32.dll", "CreateWaitableTimerW", wd_ret0 },
    { "KERNEL32.dll", "SetWaitableTimer", wd_ret1 },
    { "KERNEL32.dll", "CancelWaitableTimer", wd_ret1 },
    { "KERNEL32.dll", "SignalObjectAndWait", wd_ret0 },
    { "KERNEL32.dll", "SetThreadErrorMode", wd_ret1 },
    { "KERNEL32.dll", "GetThreadErrorMode", wd_ret0 },
    { "KERNEL32.dll", "SetThreadStackGuarantee", wd_ret1 },
    { "KERNEL32.dll", "CreateJobObjectA", wd_ret0 },
    { "KERNEL32.dll", "CreateJobObjectW", wd_ret0 },
    { "KERNEL32.dll", "AssignProcessToJobObject", wd_ret1 },
    { "KERNEL32.dll", "SetInformationJobObject", wd_ret1 },
    { "KERNEL32.dll", "QueryInformationJobObject", wd_ret1 },
    { "KERNEL32.dll", "AllocConsole", wd_ret1 },
    { "KERNEL32.dll", "FreeConsole", wd_ret1 },
    { "KERNEL32.dll", "GetConsoleWindow", wd_ret0 },
    { "KERNEL32.dll", "SetConsoleTextAttribute", wd_ret1 },
    { "KERNEL32.dll", "SetConsoleTitleA", wd_ret1 },
    { "KERNEL32.dll", "SetConsoleTitleW", wd_ret1 },
    { "KERNEL32.dll", "WriteConsoleA", wd_ret1 },
    { "KERNEL32.dll", "ReadConsoleA", wd_ret0 },
    { "KERNEL32.dll", "GetConsoleScreenBufferInfo", wd_ret0 },
    { "KERNEL32.dll", "GlobalMemoryStatus", wd_ret_void },
    { "KERNEL32.dll", "GlobalSize", wd_ret0 },
    { "KERNEL32.dll", "GlobalReAlloc", GlobalAlloc_ },
    { "KERNEL32.dll", "LocalReAlloc", GlobalAlloc_ },
    { "KERNEL32.dll", "LocalSize", wd_ret0 },
    { "KERNEL32.dll", "GetEnvironmentStringsA", wd_ret0 },
    { "KERNEL32.dll", "GetEnvironmentStrings", wd_ret0 },
    { "KERNEL32.dll", "FreeEnvironmentStringsA", wd_ret1 },
    { "KERNEL32.dll", "ExpandEnvironmentStringsA", GetShortPathNameA_ },
    { "KERNEL32.dll", "ExpandEnvironmentStringsW", wd_ret0 },
    { "KERNEL32.dll", "Beep", wd_ret1 },
    { "KERNEL32.dll", "CopyFileA", wd_ret0 },
    { "KERNEL32.dll", "CopyFileExA", wd_ret0 },
    { "KERNEL32.dll", "CopyFileExW", wd_ret0 },
    { "KERNEL32.dll", "MoveFileA", wd_ret0 },
    { "KERNEL32.dll", "MoveFileW", wd_ret0 },
    { "KERNEL32.dll", "MoveFileExA", wd_ret0 },
    { "KERNEL32.dll", "MoveFileExW", wd_ret0 },
    { "KERNEL32.dll", "ReplaceFileA", wd_ret0 },
    { "KERNEL32.dll", "ReplaceFileW", wd_ret0 },
    { "KERNEL32.dll", "DeleteFileA", wd_ret0 },
    { "KERNEL32.dll", "CreateDirectoryA", wd_ret1 },
    { "KERNEL32.dll", "RemoveDirectoryA", wd_ret1 },
    { "KERNEL32.dll", "SetFileAttributesA", wd_ret1 },
    { "KERNEL32.dll", "GetFileAttributesExA", wd_ret0 },
    { "KERNEL32.dll", "FindFirstFileExA", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "FindFirstFileA", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "FindNextFileA", wd_ret0 },
    { "KERNEL32.dll", "GetCurrentDirectoryA", GetSystemDirectoryA_ },
    { "KERNEL32.dll", "SetCurrentDirectoryA", wd_ret1 },
    { "KERNEL32.dll", "GetFullPathNameA", GetShortPathNameA_ },
    { "KERNEL32.dll", "DosDateTimeToFileTime", wd_ret1 },
    { "KERNEL32.dll", "FileTimeToDosDateTime", wd_ret1 },
    { "KERNEL32.dll", "SystemTimeToTzSpecificLocalTime", wd_ret1 },
    { "KERNEL32.dll", "TzSpecificLocalTimeToSystemTime", wd_ret1 },
    { "KERNEL32.dll", "GetDynamicTimeZoneInformation", wd_ret0 },
    { "KERNEL32.dll", "GetNumberFormatA", wd_ret0 },
    { "KERNEL32.dll", "GetNumberFormatW", wd_ret0 },
    { "KERNEL32.dll", "GetCurrencyFormatA", wd_ret0 },
    { "KERNEL32.dll", "GetCurrencyFormatW", wd_ret0 },
    { "KERNEL32.dll", "LCMapStringA", wd_ret0 },
    { "KERNEL32.dll", "GetStringTypeA", wd_ret0 },
    { "KERNEL32.dll", "GetStringTypeExA", wd_ret0 },
    { "KERNEL32.dll", "GetStringTypeExW", wd_ret0 },
    { "KERNEL32.dll", "GetCPInfoExA", wd_ret0 },
    { "KERNEL32.dll", "GetCPInfoExW", wd_ret0 },
    { "KERNEL32.dll", "LCIDToLocaleName", wd_ret0 },
    { "KERNEL32.dll", "LocaleNameToLCID", GetSystemDefaultLCID_ },
    { "KERNEL32.dll", "GlobalAddAtomA", wd_ret1 },
    { "KERNEL32.dll", "GlobalAddAtomW", wd_ret1 },
    { "KERNEL32.dll", "GlobalFindAtomA", wd_ret0 },
    { "KERNEL32.dll", "GlobalFindAtomW", wd_ret0 },
    { "KERNEL32.dll", "GlobalDeleteAtom", wd_ret0 },
    { "KERNEL32.dll", "AddAtomA", wd_ret1 },
    { "KERNEL32.dll", "AddAtomW", wd_ret1 },
    { "KERNEL32.dll", "FindAtomA", wd_ret0 },
    { "KERNEL32.dll", "FindAtomW", wd_ret0 },
    { "KERNEL32.dll", "DeleteAtom", wd_ret0 },
    { "KERNEL32.dll", "GetAtomNameA", wd_ret0 },
    { "KERNEL32.dll", "GetAtomNameW", wd_ret0 },
    { "KERNEL32.dll", "RegisterApplicationRestart", wd_ret0 },
    { "KERNEL32.dll", "WerRegisterMemoryBlock", wd_ret0 },
    { "KERNEL32.dll", "WerRegisterFile", wd_ret0 },
    { "KERNEL32.dll", "WerSetFlags", wd_ret0 },
    { "KERNEL32.dll", "GetNamedPipeHandleStateA", wd_ret0 },
    { "KERNEL32.dll", "GetNamedPipeHandleStateW", wd_ret0 },
    { "KERNEL32.dll", "GetNamedPipeInfo", wd_ret0 },
    { "KERNEL32.dll", "GetNamedPipeClientProcessId", wd_ret0 },
    { "KERNEL32.dll", "TransactNamedPipe", wd_ret0 },
    { "KERNEL32.dll", "CallNamedPipeA", wd_ret0 },
    { "KERNEL32.dll", "CallNamedPipeW", wd_ret0 },
    { "KERNEL32.dll", "GetHandleInformation", wd_ret1 },
    { "KERNEL32.dll", "GetTimeFormatA", wd_ret0 },
    { "KERNEL32.dll", "GetDateFormatA", wd_ret0 },
    { "KERNEL32.dll", "GetUserDefaultLangID", GetUserDefaultUILanguage_ },
    { "KERNEL32.dll", "GetSystemDefaultLangID", GetSystemDefaultUILanguage_ },
    { "KERNEL32.dll", "PulseEvent", wd_ret1 },
    { "KERNEL32.dll", "OpenEventW", wd_ret0 },
    { "KERNEL32.dll", "OpenMutexW", wd_ret0 },
    { "KERNEL32.dll", "OpenSemaphoreW", wd_ret0 },
    { "KERNEL32.dll", "CreateEventExA", wd_ret0 },
    { "KERNEL32.dll", "CreateEventExW", wd_ret0 },
    { "KERNEL32.dll", "CreateMutexExA", wd_ret0 },
    { "KERNEL32.dll", "CreateMutexExW", wd_ret0 },
    { "KERNEL32.dll", "CreateSemaphoreExA", wd_ret0 },
    { "KERNEL32.dll", "CreateSemaphoreExW", wd_ret0 },
    { "KERNEL32.dll", "GetDiskFreeSpaceW", GetDiskFreeSpaceA_ },
    { "KERNEL32.dll", "GetShortPathNameW", wd_ret0 },
    { "KERNEL32.dll", "GetLongPathNameW", wd_ret0 },
    { "KERNEL32.dll", "GetSystemWindowsDirectoryW", wd_ret0 },
    { "KERNEL32.dll", "GetSystemWindowsDirectoryA", GetWindowsDirectoryA_ },
    { "KERNEL32.dll", "GetSystemWow64DirectoryA", GetSystemDirectoryA_ },
    { "KERNEL32.dll", "GetSystemWow64DirectoryW", wd_ret0 },
    { "KERNEL32.dll", "Wow64DisableWow64FsRedirection", wd_ret1 },
    { "KERNEL32.dll", "Wow64RevertWow64FsRedirection", wd_ret1 },
    { "KERNEL32.dll", "GetProcessHeaps", wd_ret0 },
    { "KERNEL32.dll", "HeapLock", wd_ret1 },
    { "KERNEL32.dll", "HeapUnlock", wd_ret1 },
    { "KERNEL32.dll", "HeapWalk", wd_ret0 },
    { "KERNEL32.dll", "GlobalFlags", wd_ret0 },
    { "KERNEL32.dll", "GlobalHandle", GlobalLock_ },
    { "KERNEL32.dll", "LocalFlags", wd_ret0 },
    { "KERNEL32.dll", "LocalHandle", LocalLock_ },
    { "KERNEL32.dll", "CancelIoEx", wd_ret1 },
    { "KERNEL32.dll", "GetCommState", wd_ret0 },
    { "KERNEL32.dll", "SetCommState", wd_ret0 },
    { "KERNEL32.dll", "GetCommTimeouts", wd_ret0 },
    { "KERNEL32.dll", "SetCommTimeouts", wd_ret0 },
    { "KERNEL32.dll", "SetupComm", wd_ret0 },
    { "KERNEL32.dll", "PurgeComm", wd_ret0 },
    { "KERNEL32.dll", "ClearCommError", wd_ret0 },
    { "KERNEL32.dll", "FindFirstVolumeA", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "FindFirstVolumeW", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "FindNextVolumeA", wd_ret0 },
    { "KERNEL32.dll", "FindNextVolumeW", wd_ret0 },
    { "KERNEL32.dll", "FindVolumeClose", wd_ret1 },
    { "KERNEL32.dll", "GetVolumePathNameA", wd_ret0 },
    { "KERNEL32.dll", "GetVolumePathNameW", wd_ret0 },
    { "KERNEL32.dll", "GetVolumeNameForVolumeMountPointA", wd_ret0 },
    { "KERNEL32.dll", "GetVolumeNameForVolumeMountPointW", wd_ret0 },
    { "KERNEL32.dll", "QueryDosDeviceA", wd_ret0 },
    { "KERNEL32.dll", "QueryDosDeviceW", wd_ret0 },
    { "KERNEL32.dll", "GetBinaryTypeA", wd_ret0 },
    { "KERNEL32.dll", "GetBinaryTypeW", wd_ret0 },
    { "KERNEL32.dll", "GetCompressedFileSizeA", wd_ret0 },
    { "KERNEL32.dll", "GetCompressedFileSizeW", wd_ret0 },
    { "KERNEL32.dll", "ReadFileEx", wd_ret0 },
    { "KERNEL32.dll", "WriteFileEx", wd_ret0 },
    { "KERNEL32.dll", "ReadFileScatter", wd_ret0 },
    { "KERNEL32.dll", "WriteFileGather", wd_ret0 },
    { "KERNEL32.dll", "SetFileCompletionNotificationModes", wd_ret1 },
    { "KERNEL32.dll", "GetProcessVersion", GetVersion_ },
    { "KERNEL32.dll", "FreeLibraryAndExitThread", wd_ret_void },
    { "KERNEL32.dll", "AddVectoredContinueHandler", wd_ret1 },
    { "KERNEL32.dll", "RemoveVectoredContinueHandler", wd_ret1 },
    { "KERNEL32.dll", "EncodeSystemPointer", GlobalLock_ },
    { "KERNEL32.dll", "DecodeSystemPointer", GlobalLock_ },
    { "KERNEL32.dll", "GetPhysicallyInstalledSystemMemory", wd_ret0 },
    { "KERNEL32.dll", "VerifyVersionInfoA", wd_ret1 },
    { "KERNEL32.dll", "SetFileApisToOEM", wd_ret_void },
    { "KERNEL32.dll", "SetFileApisToANSI", wd_ret_void },
    { "KERNEL32.dll", "GetCalendarInfoA", wd_ret0 },
    { "KERNEL32.dll", "GetCalendarInfoW", wd_ret0 },
    { "KERNEL32.dll", "FoldStringA", wd_ret0 },
    { "KERNEL32.dll", "FoldStringW", wd_ret0 },
    { "KERNEL32.dll", "EnumDateFormatsA", wd_ret1 },
    { "KERNEL32.dll", "EnumDateFormatsW", wd_ret1 },
    { "KERNEL32.dll", "EnumTimeFormatsA", wd_ret1 },
    { "KERNEL32.dll", "EnumTimeFormatsW", wd_ret1 },
    { "KERNEL32.dll", "GetUserDefaultLocaleName", wd_ret0 },
    { "KERNEL32.dll", "GetSystemDefaultLocaleName", wd_ret0 },
    { "KERNEL32.dll", "lstrcmpW", msvcr_wcscmp_ },
    { "KERNEL32.dll", "lstrcmpiW", msvcr_wcsicmp_ },
    { "KERNEL32.dll", "lstrcpyW", GlobalLock_ },
    { "KERNEL32.dll", "lstrcpynW", GlobalLock_ },
    { "KERNEL32.dll", "lstrcatW", GlobalLock_ },
    { "KERNEL32.dll", "PeekConsoleInputA", wd_ret0 },
    { "KERNEL32.dll", "PeekConsoleInputW", wd_ret0 },
    { "KERNEL32.dll", "ReadConsoleInputA", wd_ret0 },
    { "KERNEL32.dll", "ReadConsoleInputW", wd_ret0 },
    { "KERNEL32.dll", "GetNumberOfConsoleInputEvents", wd_ret0 },
    { "KERNEL32.dll", "FlushConsoleInputBuffer", wd_ret1 },
    { "KERNEL32.dll", "GenerateConsoleCtrlEvent", wd_ret1 },
    { "KERNEL32.dll", "SetConsoleCP", wd_ret1 },
    { "KERNEL32.dll", "SetConsoleOutputCP", wd_ret1 },
    { "KERNEL32.dll", "GetConsoleTitleA", wd_ret0 },
    { "KERNEL32.dll", "GetConsoleTitleW", wd_ret0 },
    { "KERNEL32.dll", "SetConsoleCursorPosition", wd_ret1 },
    { "KERNEL32.dll", "GetProcessWorkingSetSize", wd_ret1 },
    { "KERNEL32.dll", "GetProcessWorkingSetSizeEx", wd_ret1 },
    { "KERNEL32.dll", "SetProcessWorkingSetSizeEx", wd_ret1 },
    { "KERNEL32.dll", "GetWriteWatch", wd_ret0 },
    { "KERNEL32.dll", "ResetWriteWatch", wd_ret0 },
    { "KERNEL32.dll", "GetLargePageMinimum", wd_ret0 },
    { "KERNEL32.dll", "ProcessIdToSessionId", wd_ret1 },
    { "KERNEL32.dll", "WTSGetActiveConsoleSessionId", wd_ret1 },
    { "KERNEL32.dll", "GetProductInfo", wd_ret1 },
    { "KERNEL32.dll", "GetThreadGroupAffinity", wd_ret1 },
    { "KERNEL32.dll", "SetThreadGroupAffinity", wd_ret1 },
    { "KERNEL32.dll", "GetProcessGroupAffinity", wd_ret1 },
    { "KERNEL32.dll", "K32GetProcessMemoryInfo", wd_ret1 },
    { "KERNEL32.dll", "K32EnumProcessModules", wd_ret0 },
    { "KERNEL32.dll", "K32GetModuleInformation", wd_ret0 },
    { "KERNEL32.dll", "K32GetModuleBaseNameA", wd_ret0 },
    { "KERNEL32.dll", "K32GetModuleBaseNameW", wd_ret0 },
    { "KERNEL32.dll", "K32GetModuleFileNameExA", wd_ret0 },
    { "KERNEL32.dll", "K32GetModuleFileNameExW", wd_ret0 },
    { "KERNEL32.dll", "K32EmptyWorkingSet", wd_ret1 },
    { "KERNEL32.dll", "K32EnumProcesses", wd_ret0 },
    { "KERNEL32.dll", "InterlockedPushEntrySList", wd_ret0 },
    { "KERNEL32.dll", "InterlockedPopEntrySList", wd_ret0 },
    { "KERNEL32.dll", "InterlockedFlushSList", wd_ret0 },
    { "KERNEL32.dll", "InitializeSListHead", wd_ret_void },
    { "KERNEL32.dll", "QueryDepthSList", wd_ret0 },
    { "KERNEL32.dll", "GetNumaNodeProcessorMask", wd_ret1 },
    { "KERNEL32.dll", "GetNumaNodeProcessorMaskEx", wd_ret1 },
    { "KERNEL32.dll", "GetNumaProcessorNode", wd_ret1 },
    { "KERNEL32.dll", "GetNumaProcessorNodeEx", wd_ret1 },
    { "KERNEL32.dll", "GetNumaAvailableMemoryNode", wd_ret1 },
    { "KERNEL32.dll", "GetNumaAvailableMemoryNodeEx", wd_ret1 },
    { "KERNEL32.dll", "GetSystemTimeAdjustment", wd_ret1 },
    { "KERNEL32.dll", "SetSystemTimeAdjustment", wd_ret1 },
    { "KERNEL32.dll", "GetOverlappedResultEx", wd_ret0 },
    { "KERNEL32.dll", "HasOverlappedIoCompleted", wd_ret1 },
    { "KERNEL32.dll", "CancelSynchronousIo", wd_ret0 },
    { "KERNEL32.dll", "GetThreadIOPendingFlag", wd_ret1 },
    { "KERNEL32.dll", "GetEnvironmentVariableW", wd_ret0 },
    { "KERNEL32.dll", "SetStdHandle", wd_ret1 },
    { "KERNEL32.dll", "SetSystemTime", wd_ret1 },
    { "KERNEL32.dll", "SetLocalTime", wd_ret1 },
    { "KERNEL32.dll", "SetFileValidData", wd_ret1 },
    { "KERNEL32.dll", "GetFileInformationByHandleEx", wd_ret0 },
    { "KERNEL32.dll", "SetFileInformationByHandle", wd_ret1 },
    { "KERNEL32.dll", "CreateDirectoryExA", wd_ret1 },
    { "KERNEL32.dll", "CreateDirectoryExW", wd_ret1 },
    { "KERNEL32.dll", "AddDllDirectory", wd_ret1 },
    { "KERNEL32.dll", "RemoveDllDirectory", wd_ret1 },
    { "KERNEL32.dll", "SetDefaultDllDirectories", wd_ret1 },
    { "KERNEL32.dll", "SetSearchPathMode", wd_ret1 },
    { "KERNEL32.dll", "EnumResourceTypesA", wd_ret1 },
    { "KERNEL32.dll", "EnumResourceTypesW", wd_ret1 },
    { "KERNEL32.dll", "EnumResourceNamesA", wd_ret1 },
    { "KERNEL32.dll", "EnumResourceLanguagesA", wd_ret1 },
    { "KERNEL32.dll", "EnumResourceLanguagesW", wd_ret1 },
    { "KERNEL32.dll", "EnumCodePagesA", wd_ret1 },
    { "KERNEL32.dll", "EnumCodePagesW", wd_ret1 },
    { "KERNEL32.dll", "EnumSystemLocalesEx", wd_ret1 },
    { "KERNEL32.dll", "FindNLSStringEx", wd_ret0 },
    { "KERNEL32.dll", "RegisterApplicationRecoveryCallback", wd_ret0 },
    { "KERNEL32.dll", "InitializeProcThreadAttributeList", wd_ret1 },
    { "KERNEL32.dll", "UpdateProcThreadAttribute", wd_ret1 },
    { "KERNEL32.dll", "DeleteProcThreadAttributeList", wd_ret_void },
    { "KERNEL32.dll", "TerminateJobObject", wd_ret1 },
    { "KERNEL32.dll", "IsProcessInJob", wd_ret1 },
    { "KERNEL32.dll", "CreateWaitableTimerExA", wd_ret0 },
    { "KERNEL32.dll", "CreateWaitableTimerExW", wd_ret0 },
    { "KERNEL32.dll", "OpenWaitableTimerA", wd_ret0 },
    { "KERNEL32.dll", "OpenWaitableTimerW", wd_ret0 },
    { "KERNEL32.dll", "SetWaitableTimerEx", wd_ret1 },
    { "KERNEL32.dll", "GetTimeZoneInformationForYear", wd_ret1 },
    { "KERNEL32.dll", "GlobalGetAtomNameA", wd_ret0 },
    { "KERNEL32.dll", "GlobalGetAtomNameW", wd_ret0 },
    { "KERNEL32.dll", "IsBadReadPtr", wd_ret0 },
    { "KERNEL32.dll", "IsBadWritePtr", wd_ret0 },
    { "KERNEL32.dll", "IsBadCodePtr", wd_ret0 },
    { "KERNEL32.dll", "IsBadStringPtrA", wd_ret0 },
    { "KERNEL32.dll", "IsBadStringPtrW", wd_ret0 },
    { "KERNEL32.dll", "IsBadHugeReadPtr", wd_ret0 },
    { "KERNEL32.dll", "IsBadHugeWritePtr", wd_ret0 },
    { "KERNEL32.dll", "GetTickCount", wd_ret1 },
    { "KERNEL32.dll", "GetStartupInfoA", wd_ret_void },
    { "KERNEL32.dll", "GetFileAttributesA", wd_ret0 },
    { "KERNEL32.dll", "SetHandleCount", wd_ret1 },
    { "KERNEL32.dll", "GetModuleHandleA", wd_ret0 },
    { "KERNEL32.dll", "OpenProcessToken", wd_ret0 },
    { "KERNEL32.dll", "GetUserDefaultLCID", GetSystemDefaultLCID_ },
    { "KERNEL32.dll", "GetLocaleInfoA", wd_ret0 },
    { "KERNEL32.dll", "SetThreadAffinityMask", wd_ret1 },
    { "KERNEL32.dll", "GetCurrentDirectoryW", wd_ret0 },
    { "KERNEL32.dll", "SetCurrentDirectoryW", wd_ret1 },
    { "KERNEL32.dll", "GetSystemDirectoryW", wd_ret0 },
    { "KERNEL32.dll", "GetWindowsDirectoryW", wd_ret0 },
    { "KERNEL32.dll", "GetTempPathW", wd_ret0 },
    { "KERNEL32.dll", "GetTempFileNameW", wd_ret1 },
    { "KERNEL32.dll", "GetCommandLineA", wd_ret0 },
    { "KERNEL32.dll", "GetCommandLineW", wd_ret0 },
    { "KERNEL32.dll", "GetStdHandle", wd_ret0 },
    { "KERNEL32.dll", "GetConsoleMode", wd_ret0 },
    { "KERNEL32.dll", "SetConsoleMode", wd_ret1 },
    { "KERNEL32.dll", "SetFilePointer", wd_ret0 },
    { "KERNEL32.dll", "GetFileSize", wd_ret0 },
    { "KERNEL32.dll", "CreateFileMappingA", wd_ret0 },
    { "KERNEL32.dll", "CreateFileA", CreateToolhelp32Snapshot_ },
    { "KERNEL32.dll", "GetFileTime", wd_ret1 },
    { "KERNEL32.dll", "SetFileTime", wd_ret1 },
    { "KERNEL32.dll", "CompareFileTime", wd_ret0 },
    { "KERNEL32.dll", "FileTimeToLocalFileTime", wd_ret1 },
    { "KERNEL32.dll", "LocalFileTimeToFileTime", wd_ret1 },
    { "KERNEL32.dll", "FileTimeToSystemTime", wd_ret1 },
    { "KERNEL32.dll", "SystemTimeToFileTime", wd_ret1 },
    { "KERNEL32.dll", "GetTimeZoneInformation", wd_ret0 },
    { "KERNEL32.dll", "SetUnhandledExceptionFilter", wd_ret0 },
    { "KERNEL32.dll", "UnhandledExceptionFilter", wd_ret0 },
    { "KERNEL32.dll", "SwitchToThread", wd_ret1 },
    { "KERNEL32.dll", "GetExitCodeThread", wd_ret1 },
    { "KERNEL32.dll", "GetThreadContext", wd_ret1 },
    { "KERNEL32.dll", "SetThreadContext", wd_ret1 },
    { "KERNEL32.dll", "SuspendThread", wd_ret0 },
    { "KERNEL32.dll", "ResumeThread", wd_ret0 },
    { "KERNEL32.dll", "TerminateThread", wd_ret1 },
    { "KERNEL32.dll", "GetThreadPriority", wd_ret0 },
    { "KERNEL32.dll", "SetThreadPriority", wd_ret1 },
    /* USER32.dll common ANSI/Unicode fallbacks */
    { "USER32.dll", "CharLowerA", GlobalLock_ },
    { "USER32.dll", "CharUpperA", GlobalLock_ },
    { "USER32.dll", "CharLowerW", GlobalLock_ },
    { "USER32.dll", "CharUpperW", GlobalLock_ },
    { "USER32.dll", "CharLowerBuffA", wd_ret0 },
    { "USER32.dll", "CharUpperBuffA", wd_ret0 },
    { "USER32.dll", "CharLowerBuffW", wd_ret0 },
    { "USER32.dll", "CharUpperBuffW", wd_ret0 },
    { "USER32.dll", "CharNextA", GlobalLock_ },
    { "USER32.dll", "CharPrevA", GlobalLock_ },
    { "USER32.dll", "CharNextW", GlobalLock_ },
    { "USER32.dll", "CharPrevW", GlobalLock_ },
    { "USER32.dll", "OemToCharA", wd_ret1 },
    { "USER32.dll", "OemToCharW", wd_ret1 },
    { "USER32.dll", "CharToOemA", wd_ret1 },
    { "USER32.dll", "CharToOemW", wd_ret1 },
    { "USER32.dll", "wsprintfA", wd_ret0 },
    { "USER32.dll", "wvsprintfA", wd_ret0 },
    { "USER32.dll", "wvsprintfW", wd_ret0 },
    { "USER32.dll", "GetKeyboardLayout", wd_ret0 },
    { "USER32.dll", "GetKeyboardLayoutList", wd_ret0 },
    { "USER32.dll", "GetKeyboardLayoutNameA", wd_ret1 },
    { "USER32.dll", "GetKeyboardLayoutNameW", wd_ret1 },
    { "USER32.dll", "ActivateKeyboardLayout", wd_ret0 },
    { "USER32.dll", "LoadKeyboardLayoutA", wd_ret0 },
    { "USER32.dll", "LoadKeyboardLayoutW", wd_ret0 },
    { "USER32.dll", "ToAscii", wd_ret0 },
    { "USER32.dll", "ToAsciiEx", wd_ret0 },
    { "USER32.dll", "ToUnicodeEx", wd_ret0 },
    { "USER32.dll", "VkKeyScanA", wd_ret0 },
    { "USER32.dll", "VkKeyScanW", wd_ret0 },
    { "USER32.dll", "VkKeyScanExA", wd_ret0 },
    { "USER32.dll", "VkKeyScanExW", wd_ret0 },
    { "USER32.dll", "MapVirtualKeyA", wd_ret0 },
    { "USER32.dll", "MapVirtualKeyW", wd_ret0 },
    { "USER32.dll", "MapVirtualKeyExA", wd_ret0 },
    { "USER32.dll", "MapVirtualKeyExW", wd_ret0 },
    { "USER32.dll", "GetKeyNameTextA", wd_ret0 },
    { "USER32.dll", "GetKeyNameTextW", wd_ret0 },
    { "USER32.dll", "EnumDisplayDevicesA", wd_ret0 },
    { "USER32.dll", "EnumDisplayDevicesW", wd_ret0 },
    { "USER32.dll", "EnumDisplaySettingsA", wd_ret0 },
    { "USER32.dll", "EnumDisplaySettingsW", wd_ret0 },
    { "USER32.dll", "EnumDisplaySettingsExA", wd_ret0 },
    { "USER32.dll", "EnumDisplaySettingsExW", wd_ret0 },
    { "USER32.dll", "ChangeDisplaySettingsA", wd_ret0 },
    { "USER32.dll", "ChangeDisplaySettingsW", wd_ret0 },
    { "USER32.dll", "ChangeDisplaySettingsExA", wd_ret0 },
    { "USER32.dll", "ChangeDisplaySettingsExW", wd_ret0 },
    { "USER32.dll", "RegisterDeviceNotificationA", wd_ret1 },
    { "USER32.dll", "RegisterDeviceNotificationW", wd_ret1 },
    { "USER32.dll", "UnregisterDeviceNotification", wd_ret1 },
    { "USER32.dll", "RegisterPowerSettingNotification", wd_ret1 },
    { "USER32.dll", "UnregisterPowerSettingNotification", wd_ret1 },
    { "USER32.dll", "BlockInput", wd_ret1 },
    { "USER32.dll", "FlashWindow", wd_ret1 },
    { "USER32.dll", "FlashWindowEx", wd_ret1 },
    { "USER32.dll", "SetWindowRgn", wd_ret1 },
    { "USER32.dll", "GetWindowThreadProcessId", wd_ret1 },
    { "USER32.dll", "EnumWindows", wd_ret1 },
    { "USER32.dll", "EnumThreadWindows", wd_ret1 },
    { "USER32.dll", "FindWindowA", wd_ret0 },
    { "USER32.dll", "FindWindowW", wd_ret0 },
    { "USER32.dll", "FindWindowExA", wd_ret0 },
    { "USER32.dll", "FindWindowExW", wd_ret0 },
    { "USER32.dll", "GetClassNameA", wd_ret0 },
    { "USER32.dll", "GetClassNameW", wd_ret0 },
    { "USER32.dll", "GetWindowTextA", wd_ret0 },
    { "USER32.dll", "GetWindowTextW", wd_ret0 },
    { "USER32.dll", "GetWindowTextLengthA", wd_ret0 },
    { "USER32.dll", "GetWindowTextLengthW", wd_ret0 },
    { "USER32.dll", "SetWindowTextA", wd_ret1 },
    { "USER32.dll", "SetWindowTextW", wd_ret1 },
    { "USER32.dll", "SendMessageTimeoutA", wd_ret1 },
    { "USER32.dll", "SendMessageTimeoutW", wd_ret1 },
    { "USER32.dll", "PostThreadMessageA", wd_ret1 },
    { "USER32.dll", "PostThreadMessageW", wd_ret1 },
    { "USER32.dll", "RegisterWindowMessageA", wd_ret1 },
    { "USER32.dll", "RegisterWindowMessageW", wd_ret1 },
    { "USER32.dll", "SetWindowsHookExA", wd_ret1 },
    { "USER32.dll", "SetWindowsHookExW", wd_ret1 },
    { "USER32.dll", "UnhookWindowsHookEx", wd_ret1 },
    { "USER32.dll", "CallNextHookEx", wd_ret0 },
    { "USER32.dll", "GetRawInputDeviceList", wd_ret0 },
    { "USER32.dll", "GetRawInputDeviceInfoA", wd_ret0 },
    { "USER32.dll", "GetRawInputDeviceInfoW", wd_ret0 },
    { "USER32.dll", "RegisterRawInputDevices", wd_ret1 },
    { "USER32.dll", "GetRawInputData", wd_ret0 },
    { "USER32.dll", "GetRawInputBuffer", wd_ret0 },
    { "USER32.dll", "SystemParametersInfoA", wd_ret1 },
    { "USER32.dll", "SystemParametersInfoW", wd_ret1 },
    { "USER32.dll", "GetSystemMetrics", wd_ret0 },
    { "USER32.dll", "LoadStringA", wd_ret0 },
    { "USER32.dll", "LoadStringW", wd_ret0 },
    { "kernelbase.dll", "LoadStringA", wd_ret0 },
    { "kernelbase.dll", "LoadStringW", wd_ret0 },
    { "USER32.dll", "LoadImageA", wd_ret1 },
    { "USER32.dll", "LoadImageW", wd_ret1 },
    { "USER32.dll", "LoadIconA", wd_ret1 },
    { "USER32.dll", "LoadIconW", wd_ret1 },
    { "USER32.dll", "LoadCursorA", wd_ret1 },
    { "USER32.dll", "LoadCursorW", wd_ret1 },
    { "USER32.dll", "CreateIconIndirect", wd_ret1 },
    { "USER32.dll", "DestroyIcon", wd_ret1 },
    { "USER32.dll", "DestroyCursor", wd_ret1 },
    { "USER32.dll", "CopyImage", wd_ret1 },
    { "USER32.dll", "GetIconInfo", wd_ret0 },
    { "USER32.dll", "OpenClipboard", wd_ret0 },
    { "USER32.dll", "CloseClipboard", wd_ret1 },
    { "USER32.dll", "EmptyClipboard", wd_ret1 },
    { "USER32.dll", "GetClipboardData", wd_ret0 },
    { "USER32.dll", "SetClipboardData", wd_ret0 },
    { "USER32.dll", "IsClipboardFormatAvailable", wd_ret0 },
    { "USER32.dll", "GetDoubleClickTime", wd_ret1 },
    { "USER32.dll", "GetCaretBlinkTime", wd_ret1 },
    { "USER32.dll", "GetMenu", wd_ret0 },
    { "USER32.dll", "SetMenu", wd_ret1 },
    { "USER32.dll", "GetSystemMenu", wd_ret0 },
    { "USER32.dll", "EnableMenuItem", wd_ret0 },
    { "USER32.dll", "RemoveMenu", wd_ret1 },
    { "USER32.dll", "MessageBeep", wd_ret1 },
    { "USER32.dll", "MessageBoxA", wd_ret1 },
    { "USER32.dll", "GetDesktopWindow", wd_ret1 },
    { "USER32.dll", "GetShellWindow", wd_ret1 },
    { "USER32.dll", "GetForegroundWindow", wd_ret1 },
    { "USER32.dll", "SetForegroundWindow", wd_ret1 },
    { "USER32.dll", "BringWindowToTop", wd_ret1 },
    { "USER32.dll", "AllowSetForegroundWindow", wd_ret1 },
    { "USER32.dll", "GetActiveWindow", wd_ret1 },
    { "USER32.dll", "SetActiveWindow", wd_ret1 },
    { "USER32.dll", "GetFocus", wd_ret1 },
    { "USER32.dll", "SetFocus", wd_ret1 },
    { "USER32.dll", "GetCapture", wd_ret0 },
    { "USER32.dll", "SetCapture", wd_ret0 },
    { "USER32.dll", "ReleaseCapture", wd_ret1 },
    { "USER32.dll", "IsIconic", wd_ret0 },
    { "USER32.dll", "IsZoomed", wd_ret0 },
    { "USER32.dll", "IsWindowVisible", wd_ret1 },
    { "USER32.dll", "IsWindowEnabled", wd_ret1 },
    { "USER32.dll", "IsWindow", wd_ret1 },
    { "USER32.dll", "IsWindowUnicode", wd_ret1 },
    { "USER32.dll", "EnableWindow", wd_ret1 },
    { "USER32.dll", "SetWindowPlacement", wd_ret1 },
    { "USER32.dll", "GetWindowPlacement", wd_ret1 },
    { "USER32.dll", "GetWindowInfo", wd_ret1 },
    { "USER32.dll", "GetMonitorInfoA", wd_ret1 },
    { "USER32.dll", "GetMonitorInfoW", wd_ret1 },
    { "USER32.dll", "MonitorFromWindow", wd_ret1 },
    { "USER32.dll", "MonitorFromPoint", wd_ret1 },
    { "USER32.dll", "MonitorFromRect", wd_ret1 },
    { "USER32.dll", "EnumDisplayMonitors", wd_ret1 },
    { "USER32.dll", "ClipCursor", wd_ret1 },
    { "USER32.dll", "GetClipCursor", wd_ret1 },
    { "USER32.dll", "SetCursorPos", wd_ret1 },
    { "USER32.dll", "GetCursorPos", wd_ret1 },
    { "USER32.dll", "ShowCursor", wd_ret1 },
    { "USER32.dll", "SetCursor", wd_ret0 },
    { "USER32.dll", "GetCursor", wd_ret0 },
    { "USER32.dll", "ScreenToClient", wd_ret1 },
    { "USER32.dll", "ClientToScreen", wd_ret1 },
    { "USER32.dll", "MapWindowPoints", wd_ret0 },
    { "USER32.dll", "AdjustWindowRect", wd_ret1 },
    { "USER32.dll", "AdjustWindowRectEx", wd_ret1 },
    { "USER32.dll", "MoveWindow", wd_ret1 },
    { "USER32.dll", "SetWindowPos", wd_ret1 },
    { "USER32.dll", "GetWindowRect", wd_ret1 },
    { "USER32.dll", "GetClientRect", wd_ret1 },
    { "USER32.dll", "UpdateWindow", wd_ret1 },
    { "USER32.dll", "InvalidateRect", wd_ret1 },
    { "USER32.dll", "ValidateRect", wd_ret1 },
    { "USER32.dll", "RedrawWindow", wd_ret1 },
    { "USER32.dll", "BeginPaint", wd_ret1 },
    { "USER32.dll", "EndPaint", wd_ret1 },
    { "USER32.dll", "GetDC", wd_ret1 },
    { "USER32.dll", "GetWindowDC", wd_ret1 },
    { "USER32.dll", "ReleaseDC", wd_ret1 },
    { "USER32.dll", "FillRect", wd_ret1 },
    { "USER32.dll", "SetTimer", wd_ret1 },
    { "USER32.dll", "KillTimer", wd_ret1 },
    { "USER32.dll", "TrackMouseEvent", wd_ret1 },
    { "USER32.dll", "GetMessagePos", wd_ret0 },
    { "USER32.dll", "GetMessageTime", wd_ret1 },
    { "USER32.dll", "GetMessageExtraInfo", wd_ret0 },
    { "USER32.dll", "WaitMessage", wd_ret1 },
    { "USER32.dll", "MsgWaitForMultipleObjects", wd_ret0 },
    { "USER32.dll", "MsgWaitForMultipleObjectsEx", wd_ret0 },
    { "USER32.dll", "CreateDialogParamA", wd_ret0 },
    { "USER32.dll", "CreateDialogParamW", wd_ret0 },
    { "USER32.dll", "DialogBoxParamA", wd_ret0 },
    { "USER32.dll", "DialogBoxParamW", wd_ret0 },
    { "USER32.dll", "EndDialog", wd_ret1 },
    { "USER32.dll", "GetDlgItem", wd_ret0 },
    { "USER32.dll", "SetDlgItemTextA", wd_ret1 },
    { "USER32.dll", "SetDlgItemTextW", wd_ret1 },
    { "USER32.dll", "SendDlgItemMessageA", wd_ret0 },
    { "USER32.dll", "SendDlgItemMessageW", wd_ret0 },
    { "USER32.dll", "IsDialogMessageA", wd_ret0 },
    { "USER32.dll", "IsDialogMessageW", wd_ret0 },
    { "USER32.dll", "GetParent", wd_ret0 },
    { "USER32.dll", "SetParent", wd_ret0 },
    { "USER32.dll", "GetAncestor", wd_ret0 },
    { "USER32.dll", "GetWindow", wd_ret0 },
    { "USER32.dll", "GetTopWindow", wd_ret0 },
    { "USER32.dll", "GetLastActivePopup", wd_ret0 },
    { "USER32.dll", "ChildWindowFromPoint", wd_ret0 },
    { "USER32.dll", "WindowFromPoint", wd_ret0 },
    { "USER32.dll", "SetPropA", wd_ret1 },
    { "USER32.dll", "SetPropW", wd_ret1 },
    { "USER32.dll", "GetPropA", wd_ret0 },
    { "USER32.dll", "GetPropW", wd_ret0 },
    { "USER32.dll", "RemovePropA", wd_ret0 },
    { "USER32.dll", "RemovePropW", wd_ret0 },
    { "USER32.dll", "GetQueueStatus", wd_ret0 },
    { "USER32.dll", "InSendMessage", wd_ret0 },
    { "USER32.dll", "ReplyMessage", wd_ret1 },
    { "USER32.dll", "SetProcessDPIAware", wd_ret1 },
    { "USER32.dll", "GetProcessDefaultLayout", wd_ret1 },
    { "USER32.dll", "UpdateLayeredWindow", wd_ret1 },
    { "USER32.dll", "SetLayeredWindowAttributes", wd_ret1 },
    { "USER32.dll", "GetLayeredWindowAttributes", wd_ret1 },
    { "USER32.dll", "GetKeyboardType", wd_ret0 },
    { "USER32.dll", "SetRect", wd_ret1 },
    { "USER32.dll", "OffsetRect", wd_ret1 },
    { "USER32.dll", "InflateRect", wd_ret1 },
    { "USER32.dll", "UnionRect", wd_ret1 },
    { "USER32.dll", "EqualRect", wd_ret0 },
    { "USER32.dll", "IsRectEmpty", wd_ret0 },
    { "USER32.dll", "PtInRect", wd_ret0 },
    { "USER32.dll", "CopyRect", wd_ret1 },
    { "USER32.dll", "SubtractRect", wd_ret0 },
    { "USER32.dll", "GetClassInfoA", wd_ret0 },
    { "USER32.dll", "GetClassInfoW", wd_ret0 },
    { "USER32.dll", "GetClassInfoExA", wd_ret0 },
    { "USER32.dll", "GetClassInfoExW", wd_ret0 },
    { "USER32.dll", "GetClassLongA", wd_ret0 },
    { "USER32.dll", "GetClassLongW", wd_ret0 },
    { "USER32.dll", "GetClassLongPtrA", wd_ret0 },
    { "USER32.dll", "GetClassLongPtrW", wd_ret0 },
    { "USER32.dll", "SetClassLongA", wd_ret0 },
    { "USER32.dll", "SetClassLongW", wd_ret0 },
    { "USER32.dll", "SetClassLongPtrA", wd_ret0 },
    { "USER32.dll", "SetClassLongPtrW", wd_ret0 },
    { "USER32.dll", "CreatePopupMenu", wd_ret1 },
    { "USER32.dll", "CreateMenu", wd_ret1 },
    { "USER32.dll", "DestroyMenu", wd_ret1 },
    { "USER32.dll", "AppendMenuA", wd_ret1 },
    { "USER32.dll", "AppendMenuW", wd_ret1 },
    { "USER32.dll", "InsertMenuA", wd_ret1 },
    { "USER32.dll", "InsertMenuW", wd_ret1 },
    { "USER32.dll", "TrackPopupMenu", wd_ret0 },
    { "USER32.dll", "TrackPopupMenuEx", wd_ret0 },
    { "USER32.dll", "CheckMenuItem", wd_ret0 },
    { "USER32.dll", "LoadMenuA", wd_ret0 },
    { "USER32.dll", "LoadMenuW", wd_ret0 },
    { "USER32.dll", "LoadBitmapA", wd_ret1 },
    { "USER32.dll", "LoadBitmapW", wd_ret1 },
    { "USER32.dll", "LoadAcceleratorsA", wd_ret0 },
    { "USER32.dll", "LoadAcceleratorsW", wd_ret0 },
    { "USER32.dll", "TranslateAcceleratorA", wd_ret0 },
    { "USER32.dll", "TranslateAcceleratorW", wd_ret0 },
    { "USER32.dll", "DrawTextA", wd_ret0 },
    { "USER32.dll", "DrawTextExA", wd_ret0 },
    { "USER32.dll", "DrawTextExW", wd_ret0 },
    { "USER32.dll", "FrameRect", wd_ret1 },
    { "USER32.dll", "InvertRect", wd_ret1 },
    { "USER32.dll", "GetSysColor", wd_ret0 },
    { "USER32.dll", "GetSysColorBrush", wd_ret1 },
    { "USER32.dll", "CreateCaret", wd_ret1 },
    { "USER32.dll", "DestroyCaret", wd_ret1 },
    { "USER32.dll", "ShowCaret", wd_ret1 },
    { "USER32.dll", "HideCaret", wd_ret1 },
    { "USER32.dll", "SetCaretPos", wd_ret1 },
    { "USER32.dll", "GetCaretPos", wd_ret1 },
    { "USER32.dll", "ScrollWindow", wd_ret1 },
    { "USER32.dll", "ScrollWindowEx", wd_ret1 },
    { "USER32.dll", "SetScrollInfo", wd_ret0 },
    { "USER32.dll", "GetScrollInfo", wd_ret0 },
    { "USER32.dll", "SetScrollPos", wd_ret0 },
    { "USER32.dll", "GetScrollPos", wd_ret0 },
    { "USER32.dll", "SetScrollRange", wd_ret1 },
    { "USER32.dll", "GetScrollRange", wd_ret1 },
    { "USER32.dll", "GetUpdateRect", wd_ret0 },
    { "USER32.dll", "GetDlgCtrlID", wd_ret0 },
    { "USER32.dll", "GetDlgItemTextA", wd_ret0 },
    { "USER32.dll", "CheckDlgButton", wd_ret1 },
    { "USER32.dll", "IsDlgButtonChecked", wd_ret0 },
    { "USER32.dll", "SendNotifyMessageA", wd_ret1 },
    { "USER32.dll", "SendNotifyMessageW", wd_ret1 },
    { "USER32.dll", "GetLastInputInfo", wd_ret1 },
    { "USER32.dll", "GetThreadDesktop", wd_ret1 },
    { "USER32.dll", "OpenInputDesktop", wd_ret1 },
    { "USER32.dll", "CloseDesktop", wd_ret1 },
    { "USER32.dll", "IsCharAlphaA", wd_ret0 },
    { "USER32.dll", "IsCharAlphaW", wd_ret0 },
    { "USER32.dll", "IsCharAlphaNumericA", wd_ret0 },
    { "USER32.dll", "IsCharAlphaNumericW", wd_ret0 },
    { "USER32.dll", "RegisterClipboardFormatA", wd_ret1 },
    { "USER32.dll", "RegisterClipboardFormatW", wd_ret1 },
    { "USER32.dll", "GetCursorInfo", wd_ret1 },
    { "USER32.dll", "CreateCursor", wd_ret1 },
    { "USER32.dll", "CreateIcon", wd_ret1 },
    { "USER32.dll", "DrawIcon", wd_ret1 },
    { "USER32.dll", "DrawIconEx", wd_ret1 },
    { "USER32.dll", "GetUserObjectInformationA", wd_ret1 },
    { "USER32.dll", "SetWindowLongW", wd_ret0 },
    { "USER32.dll", "GetWindowLongW", wd_ret0 },
    { "USER32.dll", "PostQuitMessage", wd_ret_void },
    { "USER32.dll", "WinHelpA", wd_ret1 },
    { "USER32.dll", "WinHelpW", wd_ret1 },
    { "USER32.dll", "GetSystemMetrics", wd_ret0 },
    { "USER32.dll", "GetKeyState", wd_ret0 },
    { "USER32.dll", "GetAsyncKeyState", wd_ret0 },
    { "USER32.dll", "GetKeyboardState", wd_ret1 },
    { "USER32.dll", "SetKeyboardState", wd_ret1 },
    /* SHELL32.dll / ADVAPI32.dll / GDI32.dll / WINMM.dll / VERSION.dll / SHLWAPI.dll / OLE32.dll */
    { "SHELL32.dll", "SHGetFolderPathA", wd_ret0 },
    { "SHELL32.dll", "SHGetFolderPathW", wd_ret0 },
    { "SHELL32.dll", "SHGetSpecialFolderPathA", wd_ret1 },
    { "SHELL32.dll", "SHGetSpecialFolderPathW", wd_ret1 },
    { "SHELL32.dll", "SHGetSpecialFolderLocation", wd_ret0 },
    { "SHELL32.dll", "SHGetPathFromIDListA", wd_ret1 },
    { "SHELL32.dll", "SHGetPathFromIDListW", wd_ret1 },
    { "SHELL32.dll", "SHCreateDirectoryExA", wd_ret0 },
    { "SHELL32.dll", "SHCreateDirectoryExW", wd_ret0 },
    { "SHELL32.dll", "ShellExecuteA", wd_ret0 },
    { "SHELL32.dll", "ShellExecuteW", wd_ret0 },
    { "SHELL32.dll", "ShellExecuteExA", wd_ret0 },
    { "SHELL32.dll", "ShellExecuteExW", wd_ret0 },
    { "SHELL32.dll", "CommandLineToArgvW", wd_ret0 },
    { "SHELL32.dll", "DragAcceptFiles", wd_ret_void },
    { "SHELL32.dll", "DragQueryFileA", wd_ret0 },
    { "SHELL32.dll", "DragQueryFileW", wd_ret0 },
    { "SHELL32.dll", "DragFinish", wd_ret_void },
    { "ADVAPI32.dll", "GetUserNameA", wd_ret0 },
    { "ADVAPI32.dll", "GetUserNameW", wd_ret0 },
    { "ADVAPI32.dll", "RegOpenKeyA", wd_ret1 },
    { "ADVAPI32.dll", "RegOpenKeyW", wd_ret1 },
    { "ADVAPI32.dll", "RegCreateKeyA", wd_ret1 },
    { "ADVAPI32.dll", "RegQueryValueA", wd_ret1 },
    { "ADVAPI32.dll", "RegQueryValueW", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumKeyA", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumKeyW", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumKeyExA", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumKeyExW", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumValueA", wd_ret1 },
    { "ADVAPI32.dll", "RegEnumValueW", wd_ret1 },
    { "ADVAPI32.dll", "RegDeleteKeyA", wd_ret0 },
    { "ADVAPI32.dll", "RegDeleteKeyW", wd_ret0 },
    { "ADVAPI32.dll", "RegDeleteValueA", wd_ret0 },
    { "ADVAPI32.dll", "RegDeleteValueW", wd_ret0 },
    { "ADVAPI32.dll", "RegFlushKey", wd_ret0 },
    { "ADVAPI32.dll", "RegQueryInfoKeyA", wd_ret1 },
    { "ADVAPI32.dll", "RegQueryInfoKeyW", wd_ret1 },
    { "ADVAPI32.dll", "CryptAcquireContextA", wd_ret1 },
    { "ADVAPI32.dll", "CryptCreateHash", wd_ret1 },
    { "ADVAPI32.dll", "CryptHashData", wd_ret1 },
    { "ADVAPI32.dll", "CryptGetHashParam", wd_ret0 },
    { "ADVAPI32.dll", "CryptDestroyHash", wd_ret1 },
    { "ADVAPI32.dll", "OpenProcessToken", wd_ret0 },
    { "ADVAPI32.dll", "GetTokenInformation", wd_ret0 },
    { "ADVAPI32.dll", "LookupPrivilegeValueA", wd_ret0 },
    { "ADVAPI32.dll", "LookupPrivilegeValueW", wd_ret0 },
    { "ADVAPI32.dll", "AdjustTokenPrivileges", wd_ret0 },
    { "ADVAPI32.dll", "AllocateAndInitializeSid", wd_ret0 },
    { "ADVAPI32.dll", "CheckTokenMembership", wd_ret0 },
    { "ADVAPI32.dll", "FreeSid", wd_ret0 },
    { "ADVAPI32.dll", "InitializeSecurityDescriptor", wd_ret1 },
    { "ADVAPI32.dll", "SetSecurityDescriptorDacl", wd_ret1 },
    { "ADVAPI32.dll", "SetEntriesInAclA", wd_ret0 },
    { "ADVAPI32.dll", "SetEntriesInAclW", wd_ret0 },
    { "ADVAPI32.dll", "SetNamedSecurityInfoA", wd_ret0 },
    { "ADVAPI32.dll", "SetNamedSecurityInfoW", wd_ret0 },
    { "ADVAPI32.dll", "OpenSCManagerA", wd_ret0 },
    { "ADVAPI32.dll", "OpenSCManagerW", wd_ret0 },
    { "ADVAPI32.dll", "CloseServiceHandle", wd_ret1 },
    { "ADVAPI32.dll", "EventRegister", wd_ret0 },
    { "ADVAPI32.dll", "EventUnregister", wd_ret0 },
    { "ADVAPI32.dll", "EventWrite", wd_ret0 },
    { "ADVAPI32.dll", "EventWriteTransfer", wd_ret0 },
    { "ADVAPI32.dll", "EventEnabled", wd_ret0 },
    { "ADVAPI32.dll", "RegisterTraceGuidsA", wd_ret0 },
    { "ADVAPI32.dll", "RegisterTraceGuidsW", wd_ret0 },
    { "ADVAPI32.dll", "UnregisterTraceGuids", wd_ret0 },
    { "ADVAPI32.dll", "GetTraceLoggerHandle", wd_ret0 },
    { "ADVAPI32.dll", "GetTraceEnableLevel", wd_ret0 },
    { "ADVAPI32.dll", "GetTraceEnableFlags", wd_ret0 },
    { "ADVAPI32.dll", "TraceMessage", wd_ret0 },
    { "ADVAPI32.dll", "TraceEvent", wd_ret0 },
    { "ADVAPI32.dll", "RegGetValueA", wd_ret1 },
    { "ADVAPI32.dll", "RegGetValueW", wd_ret1 },
    { "ADVAPI32.dll", "RegSetValueA", wd_ret0 },
    { "ADVAPI32.dll", "RegSetValueW", wd_ret0 },
    { "ADVAPI32.dll", "RegDeleteTreeA", wd_ret0 },
    { "ADVAPI32.dll", "RegDeleteTreeW", wd_ret0 },
    { "ADVAPI32.dll", "RegNotifyChangeKeyValue", wd_ret0 },
    { "ADVAPI32.dll", "RegOpenCurrentUser", wd_ret0 },
    { "ADVAPI32.dll", "LookupAccountNameA", wd_ret0 },
    { "ADVAPI32.dll", "LookupAccountNameW", wd_ret0 },
    { "ADVAPI32.dll", "LookupAccountSidA", wd_ret0 },
    { "ADVAPI32.dll", "LookupAccountSidW", wd_ret0 },
    { "ADVAPI32.dll", "ConvertSidToStringSidA", wd_ret0 },
    { "ADVAPI32.dll", "ConvertSidToStringSidW", wd_ret0 },
    { "ADVAPI32.dll", "ConvertStringSidToSidA", wd_ret0 },
    { "ADVAPI32.dll", "ConvertStringSidToSidW", wd_ret0 },
    { "ADVAPI32.dll", "GetSidSubAuthority", wd_ret0 },
    { "ADVAPI32.dll", "GetSidSubAuthorityCount", wd_ret0 },
    { "ADVAPI32.dll", "GetLengthSid", wd_ret0 },
    { "ADVAPI32.dll", "CopySid", wd_ret0 },
    { "ADVAPI32.dll", "EqualSid", wd_ret0 },
    { "ADVAPI32.dll", "IsValidSid", wd_ret0 },
    { "ADVAPI32.dll", "OpenThreadToken", wd_ret0 },
    { "ADVAPI32.dll", "DuplicateToken", wd_ret0 },
    { "ADVAPI32.dll", "DuplicateTokenEx", wd_ret0 },
    { "ADVAPI32.dll", "RevertToSelf", wd_ret1 },
    { "ADVAPI32.dll", "GetSecurityDescriptorDacl", wd_ret0 },
    { "ADVAPI32.dll", "GetNamedSecurityInfoA", wd_ret1 },
    { "ADVAPI32.dll", "GetNamedSecurityInfoW", wd_ret1 },
    { "ADVAPI32.dll", "InitializeAcl", wd_ret1 },
    { "ADVAPI32.dll", "AddAccessAllowedAce", wd_ret1 },
    { "ADVAPI32.dll", "GetFileSecurityA", wd_ret0 },
    { "ADVAPI32.dll", "GetFileSecurityW", wd_ret0 },
    { "ADVAPI32.dll", "SetFileSecurityA", wd_ret1 },
    { "ADVAPI32.dll", "SetFileSecurityW", wd_ret1 },
    { "ADVAPI32.dll", "CryptExportKey", wd_ret0 },
    { "ADVAPI32.dll", "CryptImportKey", wd_ret0 },
    { "ADVAPI32.dll", "CryptDestroyKey", wd_ret1 },
    { "ADVAPI32.dll", "CryptDecrypt", wd_ret0 },
    { "ADVAPI32.dll", "CryptEncrypt", wd_ret0 },
    { "ADVAPI32.dll", "CryptDeriveKey", wd_ret0 },
    { "ADVAPI32.dll", "CryptVerifySignatureA", wd_ret1 },
    { "ADVAPI32.dll", "CryptVerifySignatureW", wd_ret1 },
    { "ADVAPI32.dll", "CryptSignHashA", wd_ret0 },
    { "ADVAPI32.dll", "CryptSignHashW", wd_ret0 },
    { "ADVAPI32.dll", "CryptSetHashParam", wd_ret1 },
    { "ADVAPI32.dll", "CryptDuplicateHash", wd_ret0 },
    { "ADVAPI32.dll", "CryptGetProvParam", wd_ret0 },
    { "ADVAPI32.dll", "CryptSetProvParam", wd_ret1 },
    { "ADVAPI32.dll", "RegisterEventSourceA", wd_ret0 },
    { "ADVAPI32.dll", "RegisterEventSourceW", wd_ret0 },
    { "ADVAPI32.dll", "DeregisterEventSource", wd_ret1 },
    { "ADVAPI32.dll", "ReportEventA", wd_ret1 },
    { "ADVAPI32.dll", "ReportEventW", wd_ret1 },
    { "ADVAPI32.dll", "CredReadA", wd_ret0 },
    { "ADVAPI32.dll", "CredReadW", wd_ret0 },
    { "ADVAPI32.dll", "CredWriteA", wd_ret1 },
    { "ADVAPI32.dll", "CredWriteW", wd_ret1 },
    { "ADVAPI32.dll", "CredFree", wd_ret_void },
    { "ADVAPI32.dll", "OpenServiceA", wd_ret0 },
    { "ADVAPI32.dll", "OpenServiceW", wd_ret0 },
    { "ADVAPI32.dll", "QueryServiceStatus", wd_ret0 },
    { "ADVAPI32.dll", "QueryServiceStatusEx", wd_ret0 },
    { "GDI32.dll", "GetDeviceCaps", wd_ret0 },
    { "GDI32.dll", "CreateCompatibleDC", wd_ret1 },
    { "GDI32.dll", "DeleteDC", wd_ret1 },
    { "GDI32.dll", "SelectObject", wd_ret1 },
    { "GDI32.dll", "DeleteObject", wd_ret1 },
    { "GDI32.dll", "GetStockObject", wd_ret1 },
    { "GDI32.dll", "CreateSolidBrush", wd_ret1 },
    { "GDI32.dll", "CreateBitmap", wd_ret1 },
    { "GDI32.dll", "CreateCompatibleBitmap", wd_ret1 },
    { "GDI32.dll", "CreateDIBSection", wd_ret1 },
    { "GDI32.dll", "GetDIBits", wd_ret0 },
    { "GDI32.dll", "SetDIBits", wd_ret0 },
    { "GDI32.dll", "BitBlt", wd_ret1 },
    { "GDI32.dll", "StretchBlt", wd_ret1 },
    { "GDI32.dll", "CreateFontA", wd_ret1 },
    { "GDI32.dll", "CreateFontW", wd_ret1 },
    { "GDI32.dll", "CreateFontIndirectA", wd_ret1 },
    { "GDI32.dll", "CreateFontIndirectW", wd_ret1 },
    { "GDI32.dll", "GetObjectA", wd_ret0 },
    { "GDI32.dll", "GetObjectW", wd_ret0 },
    { "GDI32.dll", "GetTextMetricsA", wd_ret1 },
    { "GDI32.dll", "GetTextMetricsW", wd_ret1 },
    { "GDI32.dll", "GetGlyphOutlineA", wd_ret0 },
    { "GDI32.dll", "GetGlyphOutlineW", wd_ret0 },
    { "GDI32.dll", "GetCharABCWidthsA", wd_ret0 },
    { "GDI32.dll", "GetCharABCWidthsW", wd_ret0 },
    { "GDI32.dll", "GetTextExtentPoint32A", wd_ret1 },
    { "GDI32.dll", "GetTextExtentPoint32W", wd_ret1 },
    { "GDI32.dll", "ExtTextOutA", wd_ret1 },
    { "GDI32.dll", "ExtTextOutW", wd_ret1 },
    { "GDI32.dll", "SetBkMode", wd_ret1 },
    { "GDI32.dll", "SetBkColor", wd_ret0 },
    { "GDI32.dll", "SetTextColor", wd_ret0 },
    { "GDI32.dll", "SetMapMode", wd_ret1 },
    { "GDI32.dll", "GetDeviceGammaRamp", wd_ret1 },
    { "GDI32.dll", "SetDeviceGammaRamp", wd_ret1 },
    { "GDI32.dll", "CreateDCA", wd_ret1 },
    { "GDI32.dll", "CreateDCW", wd_ret1 },
    { "GDI32.dll", "EnumFontFamiliesExA", wd_ret1 },
    { "GDI32.dll", "EnumFontFamiliesExW", wd_ret1 },
    { "GDI32.dll", "AddFontResourceExA", wd_ret1 },
    { "GDI32.dll", "AddFontResourceExW", wd_ret1 },
    { "GDI32.dll", "AddFontMemResourceEx", wd_ret1 },
    { "GDI32.dll", "RemoveFontResourceExA", wd_ret1 },
    { "GDI32.dll", "RemoveFontResourceExW", wd_ret1 },
    { "GDI32.dll", "RemoveFontMemResourceEx", wd_ret1 },
    { "GDI32.dll", "GdiFlush", wd_ret1 },
    { "GDI32.dll", "ExtEscape", wd_ret0 },
    { "GDI32.dll", "Escape", wd_ret0 },
    { "GDI32.dll", "D3DKMTOpenAdapterFromHdc", wd_ret_efail },
    { "GDI32.dll", "D3DKMTQueryAdapterInfo", wd_ret_efail },
    { "GDI32.dll", "D3DKMTCloseAdapter", wd_ret0 },
    { "GDI32.dll", "CreateRectRgn", wd_ret1 },
    { "GDI32.dll", "CreateRectRgnIndirect", wd_ret1 },
    { "GDI32.dll", "CombineRgn", wd_ret1 },
    { "GDI32.dll", "SelectClipRgn", wd_ret1 },
    { "GDI32.dll", "ExcludeClipRect", wd_ret1 },
    { "GDI32.dll", "IntersectClipRect", wd_ret1 },
    { "GDI32.dll", "GetClipBox", wd_ret1 },
    { "GDI32.dll", "CreatePen", wd_ret1 },
    { "GDI32.dll", "MoveToEx", wd_ret1 },
    { "GDI32.dll", "LineTo", wd_ret1 },
    { "GDI32.dll", "Rectangle", wd_ret1 },
    { "GDI32.dll", "Ellipse", wd_ret1 },
    { "GDI32.dll", "Polygon", wd_ret1 },
    { "GDI32.dll", "Polyline", wd_ret1 },
    { "GDI32.dll", "SetPixel", wd_ret0 },
    { "GDI32.dll", "GetPixel", wd_ret0 },
    { "GDI32.dll", "PatBlt", wd_ret1 },
    { "GDI32.dll", "SetDIBitsToDevice", wd_ret0 },
    { "GDI32.dll", "StretchDIBits", wd_ret0 },
    { "GDI32.dll", "SetStretchBltMode", wd_ret1 },
    { "GDI32.dll", "CreateDIBitmap", wd_ret1 },
    { "GDI32.dll", "GetBitmapBits", wd_ret0 },
    { "GDI32.dll", "SetBitmapBits", wd_ret0 },
    { "GDI32.dll", "ChoosePixelFormat", wd_ret1 },
    { "GDI32.dll", "SetPixelFormat", wd_ret1 },
    { "GDI32.dll", "DescribePixelFormat", wd_ret1 },
    { "GDI32.dll", "SwapBuffers", wd_ret1 },
    { "GDI32.dll", "SaveDC", wd_ret1 },
    { "GDI32.dll", "RestoreDC", wd_ret1 },
    { "GDI32.dll", "GetCurrentObject", wd_ret1 },
    { "GDI32.dll", "GetTextAlign", wd_ret0 },
    { "GDI32.dll", "SetTextAlign", wd_ret0 },
    { "GDI32.dll", "GetTextFaceA", wd_ret0 },
    { "GDI32.dll", "GetTextFaceW", wd_ret0 },
    { "GDI32.dll", "GetOutlineTextMetricsA", wd_ret0 },
    { "GDI32.dll", "GetOutlineTextMetricsW", wd_ret0 },
    { "GDI32.dll", "GetFontData", wd_ret0 },
    { "GDI32.dll", "GetTextExtentPointA", wd_ret1 },
    { "GDI32.dll", "GetTextExtentPointW", wd_ret1 },
    { "GDI32.dll", "GetTextExtentExPointA", wd_ret1 },
    { "GDI32.dll", "GetTextExtentExPointW", wd_ret1 },
    { "GDI32.dll", "GetCharWidth32A", wd_ret0 },
    { "GDI32.dll", "GetCharWidth32W", wd_ret0 },
    { "GDI32.dll", "GetGlyphIndicesA", wd_ret0 },
    { "GDI32.dll", "GetGlyphIndicesW", wd_ret0 },
    { "GDI32.dll", "CreateICA", wd_ret1 },
    { "GDI32.dll", "CreateICW", wd_ret1 },
    { "GDI32.dll", "SetWindowOrgEx", wd_ret1 },
    { "GDI32.dll", "SetViewportOrgEx", wd_ret1 },
    { "GDI32.dll", "LPtoDP", wd_ret1 },
    { "GDI32.dll", "DPtoLP", wd_ret1 },
    { "GDI32.dll", "CreatePalette", wd_ret1 },
    { "GDI32.dll", "SelectPalette", wd_ret1 },
    { "GDI32.dll", "RealizePalette", wd_ret0 },
    { "GDI32.dll", "GetSystemPaletteEntries", wd_ret0 },
    { "GDI32.dll", "GetRegionData", wd_ret0 },
    { "GDI32.dll", "ExtCreateRegion", wd_ret1 },
    { "GDI32.dll", "PtInRegion", wd_ret0 },
    { "GDI32.dll", "RectInRegion", wd_ret0 },
    { "GDI32.dll", "OffsetRgn", wd_ret1 },
    { "GDI32.dll", "GetRgnBox", wd_ret1 },
    { "WINMM.dll", "timeGetDevCaps", wd_ret0 },
    { "WINMM.dll", "timeBeginPeriod", wd_ret0 },
    { "WINMM.dll", "timeEndPeriod", wd_ret0 },
    { "WINMM.dll", "timeGetTime", wd_ret1 },
    { "WINMM.dll", "timeSetEvent", wd_ret1 },
    { "WINMM.dll", "timeKillEvent", wd_ret0 },
    { "WINMM.dll", "joyGetNumDevs", wd_ret0 },
    { "WINMM.dll", "joyGetDevCapsA", wd_ret1 },
    { "WINMM.dll", "joyGetDevCapsW", wd_ret1 },
    { "WINMM.dll", "joyGetPos", wd_ret1 },
    { "WINMM.dll", "joyGetPosEx", wd_ret1 },
    { "WINMM.dll", "waveOutGetNumDevs", wd_ret0 },
    { "WINMM.dll", "waveInGetNumDevs", wd_ret0 },
    { "WINMM.dll", "mixerGetNumDevs", wd_ret0 },
    { "VERSION.dll", "GetFileVersionInfoSizeA", wd_ret0 },
    { "VERSION.dll", "GetFileVersionInfoSizeW", wd_ret0 },
    { "VERSION.dll", "GetFileVersionInfoA", wd_ret0 },
    { "VERSION.dll", "GetFileVersionInfoW", wd_ret0 },
    { "VERSION.dll", "VerQueryValueA", wd_ret0 },
    { "VERSION.dll", "VerQueryValueW", wd_ret0 },
    { "SHLWAPI.dll", "PathFileExistsA", wd_ret0 },
    { "SHLWAPI.dll", "PathFileExistsW", wd_ret0 },
    { "SHLWAPI.dll", "PathFindFileNameA", GlobalLock_ },
    { "SHLWAPI.dll", "PathFindFileNameW", GlobalLock_ },
    { "SHLWAPI.dll", "PathFindExtensionA", GlobalLock_ },
    { "SHLWAPI.dll", "PathFindExtensionW", GlobalLock_ },
    { "SHLWAPI.dll", "PathRemoveFileSpecA", wd_ret1 },
    { "SHLWAPI.dll", "PathRemoveFileSpecW", wd_ret1 },
    { "SHLWAPI.dll", "PathCombineA", GlobalLock_ },
    { "SHLWAPI.dll", "PathCombineW", GlobalLock_ },
    { "SHLWAPI.dll", "PathAppendA", wd_ret1 },
    { "SHLWAPI.dll", "PathAppendW", wd_ret1 },
    { "SHLWAPI.dll", "PathIsRelativeA", wd_ret0 },
    { "SHLWAPI.dll", "PathIsRelativeW", wd_ret0 },
    { "SHLWAPI.dll", "PathCanonicalizeA", wd_ret1 },
    { "SHLWAPI.dll", "PathCanonicalizeW", wd_ret1 },
    { "SHLWAPI.dll", "StrStrIA", wd_ret0 },
    { "SHLWAPI.dll", "StrStrIW", wd_ret0 },
    { "OLE32.dll", "CoInitializeEx", wd_ret0 },
    { "OLE32.dll", "CoCreateInstance", wd_ret_efail },
    { "OLE32.dll", "CoInitializeSecurity", wd_ret0 },
    { "OLE32.dll", "OleInitialize", wd_ret0 },
    { "OLE32.dll", "OleUninitialize", wd_ret_void },
    { "OLE32.dll", "CLSIDFromString", wd_ret0 },
    { "OLE32.dll", "CLSIDFromProgID", wd_ret_efail },
    { "OLE32.dll", "StringFromCLSID", wd_ret_efail },
    { "OLE32.dll", "CoTaskMemRealloc", GlobalAlloc_ },
    { "OLE32.dll", "CreateStreamOnHGlobal", CreateStreamOnHGlobal_ },
    { "OLE32.dll", "GetHGlobalFromStream", GetHGlobalFromStream_ },
    { "OLE32.dll", "CoFreeUnusedLibraries", wd_ret_void },
    { "OLE32.dll", "CoGetClassObject", wd_ret_efail },
    { "OLE32.dll", "CoRegisterClassObject", wd_ret0 },
    { "OLE32.dll", "CoRevokeClassObject", wd_ret0 },
    { "OLE32.dll", "CoCreateInstanceEx", wd_ret_efail },
    { "OLE32.dll", "CoGetMalloc", wd_ret_efail },
    { "OLE32.dll", "CoWaitForMultipleHandles", wd_ret0 },
    { "OLE32.dll", "CreateBindCtx", wd_ret_efail },
    { "OLE32.dll", "StgOpenStorage", wd_ret_efail },
    { "OLE32.dll", "StgCreateDocfile", wd_ret_efail },
    { "OLE32.dll", "RegisterDragDrop", wd_ret0 },
    { "OLE32.dll", "RevokeDragDrop", wd_ret0 },
    { "OLE32.dll", "ReleaseStgMedium", wd_ret_void },
    /* gdiplus.dll */
    { "gdiplus.dll", "GdiplusStartup", GdiplusStartup_ },
    { "gdiplus.dll", "GdiplusShutdown", wd_ret_void },
    { "gdiplus.dll", "GdipAlloc", GdipAlloc_ },
    { "gdiplus.dll", "GdipFree", GdipFree_ },
    { "gdiplus.dll", "GdipCreateBitmapFromStream", GdipCreateBitmap_ },
    { "gdiplus.dll", "GdipCreateBitmapFromFile", GdipCreateBitmap_ },
    { "gdiplus.dll", "GdipCreateHBITMAPFromBitmap", GdipCreateHBITMAP_ },
    { "gdiplus.dll", "GdipDisposeImage", GdipDisposeImage_ },
    { "gdiplus.dll", "GdipCloneImage", GdipCreateBitmap_ },
    { "gdiplus.dll", "GdipGetImageWidth", GdipGetImageWidth_ },
    { "gdiplus.dll", "GdipGetImageHeight", GdipGetImageHeight_ },
    { "gdiplus.dll", "GdipCreateFromHDC", wd_ret1 },
    { "gdiplus.dll", "GdipDeleteGraphics", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImageI", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImageRectI", wd_ret0 },
    { "gdiplus.dll", "GdipLoadImageFromStream", wd_ret1 },
    { "gdiplus.dll", "GdipLoadImageFromFile", wd_ret1 },
    { "gdiplus.dll", "GdipCreateBitmapFromStreamICM", wd_ret1 },
    { "gdiplus.dll", "GdipCreateBitmapFromFileICM", wd_ret1 },
    { "gdiplus.dll", "GdipCreateBitmapFromScan0", wd_ret1 },
    { "gdiplus.dll", "GdipCreateBitmapFromHBITMAP", wd_ret1 },
    { "gdiplus.dll", "GdipCreateBitmapFromResource", wd_ret1 },
    { "gdiplus.dll", "GdipBitmapLockBits", wd_ret1 },
    { "gdiplus.dll", "GdipBitmapUnlockBits", wd_ret0 },
    { "gdiplus.dll", "GdipGetImagePixelFormat", wd_ret0 },
    { "gdiplus.dll", "GdipGetImageRawFormat", wd_ret0 },
    { "gdiplus.dll", "GdipGetImageGraphicsContext", wd_ret1 },
    { "gdiplus.dll", "GdipSetInterpolationMode", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImage", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImageRect", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImageRectRect", wd_ret0 },
    { "gdiplus.dll", "GdipDrawImageRectRectI", wd_ret0 },
    { "gdiplus.dll", "GdipGraphicsClear", wd_ret0 },
    { "gdiplus.dll", "GdipCreateSolidFill", wd_ret1 },
    { "gdiplus.dll", "GdipDeleteBrush", wd_ret0 },
    { "gdiplus.dll", "GdipFillRectangle", wd_ret0 },
    { "gdiplus.dll", "GdipFillRectangleI", wd_ret0 },
    { "gdiplus.dll", "GdipSaveImageToFile", wd_ret1 },
    { "gdiplus.dll", "GdipSaveImageToStream", wd_ret1 },
    { "gdiplus.dll", "GdipGetImageEncodersSize", wd_ret0 },
    { "gdiplus.dll", "GdipGetImageEncoders", wd_ret0 },
    { "gdiplus.dll", "GdipGetImageDecodersSize", wd_ret0 },
    { "gdiplus.dll", "GdipGetImageDecoders", wd_ret0 },
    { "OLEAUT32.dll", "SysAllocString", wd_ret0 },
    { "OLEAUT32.dll", "SysAllocStringLen", wd_ret0 },
    { "OLEAUT32.dll", "SysFreeString", wd_ret_void },
    { "OLEAUT32.dll", "SysStringLen", wd_ret0 },
    { "OLEAUT32.dll", "VariantInit", wd_ret_void },
    { "OLEAUT32.dll", "VariantClear", wd_ret0 },
    { "OLEAUT32.dll", "VariantCopy", wd_ret0 },
    { "OLEAUT32.dll", "SafeArrayCreate", wd_ret0 },
    { "OLEAUT32.dll", "SafeArrayDestroy", wd_ret0 },
    { "OLEAUT32.dll", "SafeArrayAccessData", wd_ret_efail },
    { "OLEAUT32.dll", "SafeArrayUnaccessData", wd_ret0 },
    { "IMM32.dll", "ImmGetContext", wd_ret0 },
    { "IMM32.dll", "ImmReleaseContext", wd_ret1 },
    { "IMM32.dll", "ImmAssociateContext", wd_ret0 },
    { "IMM32.dll", "ImmAssociateContextEx", wd_ret1 },
    { "IMM32.dll", "ImmGetCompositionStringA", wd_ret0 },
    { "IMM32.dll", "ImmGetCompositionStringW", wd_ret0 },
    { "IMM32.dll", "ImmGetCandidateListA", wd_ret0 },
    { "IMM32.dll", "ImmGetCandidateListW", wd_ret0 },
    { "IMM32.dll", "ImmGetOpenStatus", wd_ret0 },
    { "IMM32.dll", "ImmSetOpenStatus", wd_ret1 },
    { "IMM32.dll", "ImmNotifyIME", wd_ret1 },
    { "IMM32.dll", "ImmIsIME", wd_ret0 },
    { "IMM32.dll", "ImmGetDefaultIMEWnd", wd_ret0 },
    { "IMM32.dll", "ImmGetConversionStatus", wd_ret0 },
    { "IMM32.dll", "ImmSetConversionStatus", wd_ret1 },
    { "IMM32.dll", "ImmGetProperty", wd_ret0 },
    { "COMCTL32.dll", "InitCommonControls", wd_ret_void },
    { "COMCTL32.dll", "#17", wd_ret_void },
    { "COMCTL32.dll", "InitCommonControlsEx", wd_ret1 },
    { "COMCTL32.dll", "#410", wd_ret1 }, { "COMCTL32.dll", "SetWindowSubclass", wd_ret1 },
    { "COMCTL32.dll", "#411", wd_ret0 }, { "COMCTL32.dll", "GetWindowSubclass", wd_ret0 },
    { "COMCTL32.dll", "#412", wd_ret1 }, { "COMCTL32.dll", "RemoveWindowSubclass", wd_ret1 },
    { "COMCTL32.dll", "#413", wd_ret0 }, { "COMCTL32.dll", "DefSubclassProc", wd_ret0 },
    { "COMCTL32.dll", "TaskDialog", wd_ret0 },
    { "COMCTL32.dll", "TaskDialogIndirect", wd_ret0 },
    { "COMCTL32.dll", "ImageList_Create", wd_ret1 },
    { "COMCTL32.dll", "ImageList_Destroy", wd_ret1 },
    { "COMCTL32.dll", "ImageList_Add", wd_ret0 },
    { "COMCTL32.dll", "ImageList_ReplaceIcon", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiGetClassDevsA", CreateToolhelp32Snapshot_ },
    { "SETUPAPI.dll", "SetupDiGetClassDevsW", CreateToolhelp32Snapshot_ },
    { "SETUPAPI.dll", "SetupDiEnumDeviceInterfaces", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiEnumDeviceInfo", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiGetDeviceInterfaceDetailA", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiGetDeviceInterfaceDetailW", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiGetDeviceRegistryPropertyA", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiGetDeviceRegistryPropertyW", wd_ret0 },
    { "SETUPAPI.dll", "SetupDiDestroyDeviceInfoList", wd_ret1 },
    /* D3DCOMPILER_43.dll / D3DCOMPILER_47.dll */
    { "D3DCOMPILER_43.dll", "D3DCompile", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DDisassemble", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DStripShader", D3DStripShader_ },
    { "D3DCOMPILER_43.dll", "D3DCreateBlob", D3DCreateBlob_ },
    { "D3DCOMPILER_43.dll", "D3DPreprocess", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DGetBlobPart", D3DGetBlobPart_ },
    { "D3DCOMPILER_43.dll", "D3DGetInputSignatureBlob", D3DGetInputSignatureBlob_ },
    { "D3DCOMPILER_43.dll", "D3DGetOutputSignatureBlob", D3DGetOutputSignatureBlob_ },
    { "D3DCOMPILER_43.dll", "D3DGetInputAndOutputSignatureBlob", D3DGetInputAndOutputSignatureBlob_ },
    { "D3DCOMPILER_43.dll", "D3DGetDebugInfo", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DCompressShaders", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DDecompressShaders", wd_ret_efail },
    { "D3DCOMPILER_43.dll", "D3DDisassemble10Effect", wd_ret_efail },
    { "D3DCOMPILER_47.dll", "D3DCompile", wd_ret_efail },
    { "D3DCOMPILER_47.dll", "D3DDisassemble", wd_ret_efail },
    { "D3DCOMPILER_47.dll", "D3DStripShader", wd_ret_efail },
    { "D3DCOMPILER_47.dll", "D3DCreateBlob", D3DCreateBlob_ },
    /* WTSAPI32.dll */
    { "WTSAPI32.dll", "WTSSendMessageW", WTSSendMessageW_ },
    { "WTSAPI32.dll", "WTSSendMessageA", WTSSendMessageW_ },
    { "WTSAPI32.dll", "WTSQuerySessionInformationW", wd_ret0 },
    { "WTSAPI32.dll", "WTSQuerySessionInformationA", wd_ret0 },
    { "WTSAPI32.dll", "WTSFreeMemory", wd_ret_void },
    { "WTSAPI32.dll", "WTSRegisterSessionNotification", wd_ret1 },
    { "WTSAPI32.dll", "WTSUnRegisterSessionNotification", wd_ret1 },
    /* CRYPT32.dll & WINTRUST.dll */
    { "CRYPT32.dll", "CryptQueryObject", CryptQueryObject_ },
    { "CRYPT32.dll", "CryptMsgGetParam", CryptMsgGetParam_ },
    { "CRYPT32.dll", "CryptMsgClose", wd_ret1 },
    { "CRYPT32.dll", "CertFindCertificateInStore", CertFindCertificateInStore_ },
    { "CRYPT32.dll", "CertGetNameStringA", CertGetNameStringA_ },
    { "CRYPT32.dll", "CertGetNameStringW", CertGetNameStringW_ },
    { "CRYPT32.dll", "CertFreeCertificateContext", wd_ret1 },
    { "CRYPT32.dll", "CertCloseStore", wd_ret1 },
    { "CRYPT32.dll", "CryptUnprotectData", wd_ret0 },
    { "CRYPT32.dll", "CryptProtectData", wd_ret0 },
    { "CRYPT32.dll", "CryptStringToBinaryA", wd_ret0 },
    { "CRYPT32.dll", "CryptBinaryToStringA", wd_ret0 },
    { "WINTRUST.dll", "WinVerifyTrust", WinVerifyTrust_ },
    /* IPHLPAPI.dll */
    { "IPHLPAPI.dll", "GetAdaptersInfo", wd_ret0 },
    { "IPHLPAPI.dll", "GetAdaptersAddresses", wd_ret0 },
    { "IPHLPAPI.dll", "GetNetworkParams", wd_ret0 },
    { "IPHLPAPI.dll", "GetIfTable", wd_ret0 },
    { "IPHLPAPI.dll", "GetIpAddrTable", wd_ret0 },
    { "IPHLPAPI.dll", "GetBestInterface", wd_ret0 },
    { "IPHLPAPI.dll", "GetBestRoute", wd_ret0 },
    { "IPHLPAPI.dll", "SendARP", wd_ret0 },
    { "IPHLPAPI.dll", "GetExtendedTcpTable", wd_ret0 },
    { "IPHLPAPI.dll", "GetBestInterfaceEx", wd_ret1 },
    { "IPHLPAPI.dll", "GetIfEntry", wd_ret1 },
    { "IPHLPAPI.dll", "GetIfEntry2", wd_ret1 },
    { "IPHLPAPI.dll", "GetIfTable2", wd_ret1 },
    { "IPHLPAPI.dll", "FreeMibTable", wd_ret_void },
    { "IPHLPAPI.dll", "GetIpForwardTable", wd_ret1 },
    { "IPHLPAPI.dll", "GetIpNetTable", wd_ret1 },
    { "IPHLPAPI.dll", "GetTcpTable", wd_ret1 },
    { "IPHLPAPI.dll", "GetUdpTable", wd_ret1 },
    { "IPHLPAPI.dll", "GetPerAdapterInfo", wd_ret1 },
    { "IPHLPAPI.dll", "NotifyAddrChange", wd_ret1 },
    { "IPHLPAPI.dll", "CancelIPChangeNotify", wd_ret1 },
    { "IPHLPAPI.dll", "IcmpCreateFile", CreateToolhelp32Snapshot_ },
    { "IPHLPAPI.dll", "IcmpCloseHandle", wd_ret1 },
    { "IPHLPAPI.dll", "IcmpSendEcho", wd_ret0 },
    /* WININET.dll */
    { "WININET.dll", "InternetOpenA", wd_ret0 },
    { "WININET.dll", "InternetOpenW", wd_ret0 },
    { "WININET.dll", "InternetConnectA", wd_ret0 },
    { "WININET.dll", "InternetConnectW", wd_ret0 },
    { "WININET.dll", "InternetOpenUrlA", wd_ret0 },
    { "WININET.dll", "InternetOpenUrlW", wd_ret0 },
    { "WININET.dll", "InternetReadFile", wd_ret0 },
    { "WININET.dll", "InternetCloseHandle", wd_ret1 },
    { "WININET.dll", "InternetGetConnectedState", wd_ret0 },
    { "WININET.dll", "HttpOpenRequestA", wd_ret0 },
    { "WININET.dll", "HttpSendRequestA", wd_ret0 },
    { "WININET.dll", "HttpQueryInfoA", wd_ret0 },
    { "WININET.dll", "InternetSetOptionA", wd_ret1 },
    { "WININET.dll", "InternetQueryOptionA", wd_ret0 },
    { "WININET.dll", "InternetCrackUrlA", wd_ret0 },
    { "WININET.dll", "InternetCrackUrlW", wd_ret0 },
    /* PSAPI.dll / DBGHELP.dll */
    { "PSAPI.dll", "GetProcessMemoryInfo", wd_ret1 },
    { "PSAPI.dll", "EnumProcessModules", wd_ret0 },
    { "PSAPI.dll", "GetModuleInformation", wd_ret0 },
    { "PSAPI.dll", "GetModuleBaseNameA", wd_ret0 },
    { "PSAPI.dll", "GetModuleBaseNameW", wd_ret0 },
    { "PSAPI.dll", "GetModuleFileNameExA", wd_ret0 },
    { "PSAPI.dll", "GetModuleFileNameExW", wd_ret0 },
    { "PSAPI.dll", "EmptyWorkingSet", wd_ret1 },
    { "DBGHELP.dll", "MiniDumpWriteDump", wd_ret0 },
    { "DBGHELP.dll", "SymInitialize", wd_ret0 },
    { "DBGHELP.dll", "SymCleanup", wd_ret1 },
    { "DBGHELP.dll", "SymSetOptions", wd_ret0 },
    { "DBGHELP.dll", "SymFromAddr", wd_ret0 },
    { "DBGHELP.dll", "SymGetLineFromAddr64", wd_ret0 },
    { "DBGHELP.dll", "StackWalk64", wd_ret0 },
    { "DBGHELP.dll", "SymFunctionTableAccess64", wd_ret0 },
    { "DBGHELP.dll", "SymGetModuleBase64", wd_ret0 },
    { "DBGHELP.dll", "UnDecorateSymbolName", wd_ret0 },
    /* POWRPROF.dll / AVRT.dll / NETAPI32.dll / SECUR32.dll / RPCRT4.dll */
    { "POWRPROF.dll", "CallNtPowerInformation", wd_ret0 },
    { "AVRT.dll", "AvSetMmThreadCharacteristicsW", wd_ret1 },
    { "AVRT.dll", "AvSetMmThreadCharacteristicsA", wd_ret1 },
    { "AVRT.dll", "AvRevertMmThreadCharacteristics", wd_ret1 },
    { "AVRT.dll", "AvSetMmThreadPriority", wd_ret1 },
    { "NETAPI32.dll", "Netbios", wd_ret0 },
    { "NETAPI32.dll", "NetApiBufferFree", wd_ret0 },
    { "SECUR32.dll", "GetUserNameExA", wd_ret0 },
    { "SECUR32.dll", "GetUserNameExW", wd_ret0 },
    { "RPCRT4.dll", "UuidCreate", wd_ret0 },
    { "RPCRT4.dll", "UuidToStringA", wd_ret0 },
    { "RPCRT4.dll", "RpcStringFreeA", wd_ret0 },
    { "RPCRT4.dll", "UuidFromStringA", wd_ret0 },
    /* DSOUND.dll */
    { "DSOUND.dll", "DirectSoundCreate8", wd_ret_efail },
    { "DSOUND.dll", "DirectSoundCreate", wd_ret_efail },
    { "DSOUND.dll", "DirectSoundEnumerateA", wd_ret0 },
    { "DSOUND.dll", "DirectSoundEnumerateW", wd_ret0 },
    { "DSOUND.dll", "DirectSoundCaptureCreate8", wd_ret_efail },
    { "DSOUND.dll", "DirectSoundCaptureEnumerateA", wd_ret0 },
    { "DSOUND.dll", "DirectSoundCaptureEnumerateW", wd_ret0 },
    /* MSVCP100.dll VS2010 C++ STL helpers */
    { "MSVCP100.dll", "?_Orphan_all@_Container_base0@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Swap_all@_Container_base0@std@@QEAAXAEAU12@@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Orphan_all@_Container_base12@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Swap_all@_Container_base12@std@@QEAAXAEAU12@@Z", wd_ret_void },
    { "MSVCP100.dll", "??0_Container_base12@std@@QEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1_Container_base12@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??0_Mutex@std@@QEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1_Mutex@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "?_Lock@_Mutex@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Unlock@_Mutex@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Xfunc@tr1@std@@YAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Xbad_alloc@std@@YAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Xlength_error@std@@YAXPEBD@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Xout_of_range@std@@YAXPEBD@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Xoverflow_error@std@@YAXPEBD@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Xruntime_error@std@@YAXPEBD@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Syserror_map@std@@YAPEBDH@Z", wd_what },
    { "MSVCP100.dll", "?_Winerror_map@std@@YAPEBDH@Z", wd_what },
    /* MSVCP100.dll basic_istream / basic_ostream / basic_iostream / basic_ios / basic_streambuf (char & wchar_t, mbstate_t=int) */
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@P6AAEAVios_base@1@AEAV21@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@P6AAEAV01@AEAV01@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@P6AAEAV?$basic_ios@DU?$char_traits@D@std@@@1@AEAV21@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAF@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAG@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAH@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAI@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAJ@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAK@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEA_J@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEA_K@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAM@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAN@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAO@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEA_N@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@AEAPEAX@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@P6AAEAVios_base@1@AEAV21@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@P6AAEAV01@AEAV01@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@AEAH@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@AEAI@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@AEAM@Z", wd_ret_this },
    { "MSVCP100.dll", "??5?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@AEAN@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@P6AAEAV?$basic_ios@DU?$char_traits@D@std@@@1@AEAV21@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@J@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@O@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@_N@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@P6AAEAV?$basic_ios@_WU?$char_traits@_W@std@@@1@AEAV21@@Z@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@J@Z", wd_ret_this },
    { "MSVCP100.dll", "??6?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@_N@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekp@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@V?$fpos@H@2@@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekp@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@_JH@Z", wd_ret_this },
    { "MSVCP100.dll", "?tellp@?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAA?AV?$fpos@H@2@XZ", wd_ret_this },
    { "MSVCP100.dll", "?seekg@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@V?$fpos@H@2@@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekg@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@_JH@Z", wd_ret_this },
    { "MSVCP100.dll", "?tellg@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAA?AV?$fpos@H@2@XZ", wd_ret_this },
    { "MSVCP100.dll", "?seekpos@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA?AV?$fpos@H@2@V32@H@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekoff@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MEAA?AV?$fpos@H@2@_JHH@Z", wd_ret_this },
    { "MSVCP100.dll", "?pubseekpos@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAA?AV?$fpos@H@2@V32@H@Z", wd_ret_this },
    { "MSVCP100.dll", "?pubseekoff@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAA?AV?$fpos@H@2@_JHH@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekpos@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA?AV?$fpos@H@2@V32@H@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekoff@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@MEAA?AV?$fpos@H@2@_JHH@Z", wd_ret_this },
    { "MSVCP100.dll", "?pubseekpos@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAA?AV?$fpos@H@2@V32@H@Z", wd_ret_this },
    { "MSVCP100.dll", "?pubseekoff@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAA?AV?$fpos@H@2@_JHH@Z", wd_ret_this },
    { "MSVCP100.dll", "?_Getcat@?$codecvt@DDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", wd_ret1 },
    { "MSVCP100.dll", "?_Getcat@?$codecvt@_WDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", wd_ret1 },
    { "MSVCP100.dll", "?in@?$codecvt@DDH@std@@QEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z", wd_ret0 },
    { "MSVCP100.dll", "?out@?$codecvt@DDH@std@@QEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z", wd_ret0 },
    { "MSVCP100.dll", "?unshift@?$codecvt@DDH@std@@QEBAHAEAHPEAD1AEAPEAD@Z", wd_ret0 },
    { "MSVCP100.dll", "?in@?$codecvt@_WDH@std@@QEBAHAEAHPEBD1AEAPEBDPEA_W3AEAPEA_W@Z", wd_ret0 },
    { "MSVCP100.dll", "?out@?$codecvt@_WDH@std@@QEBAHAEAHPEB_W1AEAPEB_WPEAD3AEAPEAD@Z", wd_ret0 },
    { "MSVCP100.dll", "?unshift@?$codecvt@_WDH@std@@QEBAHAEAHPEAD1AEAPEAD@Z", wd_ret0 },
    { "MSVCP100.dll", "?always_noconv@codecvt_base@std@@QEBA_NXZ", wd_ret1 },
    { "MSVCP100.dll", "?getline@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@PEAD_J@Z", wd_ret_this },
    { "MSVCP100.dll", "?getline@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@PEAD_JD@Z", wd_ret_this },
    { "MSVCP100.dll", "?ignore@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@_JH@Z", wd_ret_this },
    { "MSVCP100.dll", "?peek@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?gcount@?$basic_istream@DU?$char_traits@D@std@@@std@@QEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?sync@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?get@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@AEAD@Z", wd_ret_this },
    { "MSVCP100.dll", "?putback@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@D@Z", wd_ret_this },
    { "MSVCP100.dll", "?unget@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAAEAV12@XZ", wd_ret_this },
    { "MSVCP100.dll", "?good@ios_base@std@@QEBA_NXZ", wd_ret1 },
    { "MSVCP100.dll", "?eof@ios_base@std@@QEBA_NXZ", wd_ret0 },
    { "MSVCP100.dll", "?fail@ios_base@std@@QEBA_NXZ", wd_ret0 },
    { "MSVCP100.dll", "?bad@ios_base@std@@QEBA_NXZ", wd_ret0 },
    { "MSVCP100.dll", "?rdstate@ios_base@std@@QEBAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?flags@ios_base@std@@QEBAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?flags@ios_base@std@@QEAAHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?setf@ios_base@std@@QEAAHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?setf@ios_base@std@@QEAAHHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?unsetf@ios_base@std@@QEAAXH@Z", wd_ret_void },
    { "MSVCP100.dll", "?width@ios_base@std@@QEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?width@ios_base@std@@QEAA_J_J@Z", wd_ret0 },
    { "MSVCP100.dll", "?precision@ios_base@std@@QEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?precision@ios_base@std@@QEAA_J_J@Z", wd_ret0 },
    { "MSVCP100.dll", "?tie@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBAPEAV?$basic_ostream@DU?$char_traits@D@std@@@2@XZ", wd_ret0 },
    { "MSVCP100.dll", "?fill@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBADXZ", wd_ret0 },
    { "MSVCP100.dll", "?fill@?$basic_ios@DU?$char_traits@D@std@@@std@@QEAADD@Z", wd_ret0 },
    { "MSVCP100.dll", "?rdbuf@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBAPEAV?$basic_streambuf@DU?$char_traits@D@std@@@2@XZ", wd_ret0 },
    { "MSVCP100.dll", "?widen@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBADD@Z", wd_ret0 },
    { "MSVCP100.dll", "?narrow@?$basic_ios@DU?$char_traits@D@std@@@std@@QEBADDD@Z", wd_ret0 },
    { "MSVCP100.dll", "?clear@?$basic_ios@DU?$char_traits@D@std@@@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?setstate@?$basic_ios@DU?$char_traits@D@std@@@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?clear@ios_base@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?setstate@ios_base@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Ios_base_dtor@ios_base@std@@CAXPEAV12@@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Init@ios_base@std@@IEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Addstd@ios_base@std@@SAXPEAV12@@Z", wd_ret_void },
    { "MSVCP100.dll", "??0ios_base@std@@IEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1ios_base@std@@UEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "?_Incref@facet@locale@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Decref@facet@locale@std@@QEAAPEAV123@XZ", wd_ret0 },
    { "MSVCP100.dll", "?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ", wd_ret1 },
    { "MSVCP100.dll", "?_Init@locale@std@@CAPEAV_Locimp@12@XZ", wd_ret1 },
    { "MSVCP100.dll", "?_Gettrue@_Locinfo@std@@QEBAPEBDXZ", wd_what },
    { "MSVCP100.dll", "?_Getfalse@_Locinfo@std@@QEBAPEBDXZ", wd_what },
    { "MSVCP100.dll", "??0_Locinfo@std@@QEAA@PEBD@Z", wd_ret_this },
    { "MSVCP100.dll", "??1_Locinfo@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??0_Winit@std@@QEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1_Winit@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??0Init@ios_base@std@@QEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1Init@ios_base@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "?id@?$ctype@D@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$ctype@_W@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$codecvt@DDH@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$codecvt@_WDH@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$num_put@DV?$ostreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$num_get@DV?$istreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?id@?$numpunct@D@std@@2V0locale@2@A", wd_ret0 },
    { "MSVCP100.dll", "?cout@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?clog@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?cin@std@@3V?$basic_istream@DU?$char_traits@D@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?wcout@std@@3V?$basic_ostream@_WU?$char_traits@_W@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?wcerr@std@@3V?$basic_ostream@_WU?$char_traits@_W@std@@@1@A", wd_ret0 },
    { "MSVCP100.dll", "?wcin@std@@3V?$basic_istream@_WU?$char_traits@_W@std@@@1@A", wd_ret0 },
    /* MSVCP100.dll std::numeric_limits<T> */
    { "MSVCP100.dll", "?max@?$numeric_limits@M@std@@SAMXZ", wd_flt_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@M@std@@SAMXZ", wd_flt_min },
    { "MSVCP100.dll", "?epsilon@?$numeric_limits@M@std@@SAMXZ", wd_flt_eps },
    { "MSVCP100.dll", "?infinity@?$numeric_limits@M@std@@SAMXZ", wd_flt_inf },
    { "MSVCP100.dll", "?quiet_NaN@?$numeric_limits@M@std@@SAMXZ", wd_flt_nan },
    { "MSVCP100.dll", "?signaling_NaN@?$numeric_limits@M@std@@SAMXZ", wd_flt_nan },
    { "MSVCP100.dll", "?denorm_min@?$numeric_limits@M@std@@SAMXZ", wd_flt_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@N@std@@SANXZ", wd_dbl_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@N@std@@SANXZ", wd_dbl_min },
    { "MSVCP100.dll", "?epsilon@?$numeric_limits@N@std@@SANXZ", wd_dbl_eps },
    { "MSVCP100.dll", "?infinity@?$numeric_limits@N@std@@SANXZ", wd_dbl_inf },
    { "MSVCP100.dll", "?quiet_NaN@?$numeric_limits@N@std@@SANXZ", wd_dbl_nan },
    { "MSVCP100.dll", "?denorm_min@?$numeric_limits@N@std@@SANXZ", wd_dbl_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@O@std@@SAOXZ", wd_dbl_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@O@std@@SAOXZ", wd_dbl_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@H@std@@SAHXZ", wd_int_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@H@std@@SAHXZ", wd_int_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@I@std@@SAIXZ", wd_uint_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@I@std@@SAIXZ", wd_ret0 },
    { "MSVCP100.dll", "?max@?$numeric_limits@J@std@@SAJXZ", wd_int_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@J@std@@SAJXZ", wd_int_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@K@std@@SAKXZ", wd_uint_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@K@std@@SAKXZ", wd_ret0 },
    { "MSVCP100.dll", "?max@?$numeric_limits@_J@std@@SA_JXZ", wd_i64_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@_J@std@@SA_JXZ", wd_i64_min },
    { "MSVCP100.dll", "?max@?$numeric_limits@_K@std@@SA_KXZ", wd_u64_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@_K@std@@SA_KXZ", wd_ret0 },
    { "MSVCP100.dll", "?max@?$numeric_limits@F@std@@SAFXZ", wd_i16_max },
    { "MSVCP100.dll", "?max@?$numeric_limits@G@std@@SAGXZ", wd_u16_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@G@std@@SAGXZ", wd_ret0 },
    { "MSVCP100.dll", "?max@?$numeric_limits@D@std@@SADXZ", wd_i8_max },
    { "MSVCP100.dll", "?max@?$numeric_limits@C@std@@SACXZ", wd_i8_max },
    { "MSVCP100.dll", "?max@?$numeric_limits@E@std@@SAEXZ", wd_u8_max },
    { "MSVCP100.dll", "?min@?$numeric_limits@E@std@@SAEXZ", wd_ret0 },
    /* MSVCP100.dll basic_streambuf / basic_ios / basic_iostream / ctype helpers */
    { "MSVCP100.dll", "?pbump@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXH@Z", wd_ret_void },
    { "MSVCP100.dll", "?gbump@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXH@Z", wd_ret_void },
    { "MSVCP100.dll", "?pbase@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?pptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?epptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?eback@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?gptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?egptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?setp@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXPEAD0@Z", wd_ret_void },
    { "MSVCP100.dll", "?setp@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXPEAD00@Z", wd_ret_void },
    { "MSVCP100.dll", "?setg@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXPEAD00@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Pninc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gninc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gndec@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Pnavail@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gnavail@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Init@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Init@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAXPEAPEAD0PEAH001@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?in_avail@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?pubsync@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?snextc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?sputbackc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHD@Z", wd_ret0 },
    { "MSVCP100.dll", "?sungetc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?pbump@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXH@Z", wd_ret_void },
    { "MSVCP100.dll", "?gbump@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXH@Z", wd_ret_void },
    { "MSVCP100.dll", "?pbase@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?pptr@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?epptr@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?eback@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?gptr@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?egptr@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?setp@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXPEA_W0@Z", wd_ret_void },
    { "MSVCP100.dll", "?setp@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXPEA_W00@Z", wd_ret_void },
    { "MSVCP100.dll", "?setg@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXPEA_W00@Z", wd_ret_void },
    { "MSVCP100.dll", "?_Pninc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gninc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Init@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Lock@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@UEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?_Unlock@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@UEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "??0?$basic_ios@DU?$char_traits@D@std@@@std@@IEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1?$basic_ios@DU?$char_traits@D@std@@@std@@UEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??0?$basic_ios@_WU?$char_traits@_W@std@@@std@@IEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??1?$basic_ios@_WU?$char_traits@_W@std@@@std@@UEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "?init@?$basic_ios@DU?$char_traits@D@std@@@std@@IEAAXPEAV?$basic_streambuf@DU?$char_traits@D@std@@@2@_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?init@?$basic_ios@_WU?$char_traits@_W@std@@@std@@IEAAXPEAV?$basic_streambuf@_WU?$char_traits@_W@std@@@2@_N@Z", wd_ret_void },
    { "MSVCP100.dll", "??0?$basic_iostream@DU?$char_traits@D@std@@@std@@QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", wd_ret_this },
    { "MSVCP100.dll", "??1?$basic_iostream@DU?$char_traits@D@std@@@std@@UEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??_D?$basic_iostream@DU?$char_traits@D@std@@@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "??0?$basic_iostream@_WU?$char_traits@_W@std@@@std@@QEAA@PEAV?$basic_streambuf@_WU?$char_traits@_W@std@@@1@@Z", wd_ret_this },
    { "MSVCP100.dll", "??1?$basic_iostream@_WU?$char_traits@_W@std@@@std@@UEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??_D?$basic_iostream@_WU?$char_traits@_W@std@@@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?widen@?$ctype@D@std@@QEBADD@Z", wd_ret0 },
    { "MSVCP100.dll", "?narrow@?$ctype@D@std@@QEBADDD@Z", wd_ret0 },
    { "MSVCP100.dll", "?is@?$ctype@D@std@@QEBA_NFD@Z", wd_ret0 },
    { "MSVCP100.dll", "?tolower@?$ctype@D@std@@QEBADD@Z", wd_ret0 },
    { "MSVCP100.dll", "?toupper@?$ctype@D@std@@QEBADD@Z", wd_ret0 },
    { "MSVCP100.dll", "?widen@?$ctype@_W@std@@QEBA_WD@Z", wd_ret0 },
    { "MSVCP100.dll", "?narrow@?$ctype@_W@std@@QEBAD_WD@Z", wd_ret0 },
    { "MSVCP100.dll", "?tolower@?$ctype@_W@std@@QEBA_W_W@Z", wd_ret0 },
    { "MSVCP100.dll", "?toupper@?$ctype@_W@std@@QEBA_W_W@Z", wd_ret0 },
    { "MSVCP100.dll", "?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?_Fiopen@std@@YAPEAU_iobuf@@PEBGHH@Z", wd_ret0 },
    { "MSVCP100.dll", "?uncaught_exception@std@@YA_NXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Raise_handler@std@@3P6AXAEBVexception@stdext@@@ZEA", wd_ret0 },
    { "MSVCP100.dll", "??_7ios_base@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_ios@DU?$char_traits@D@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_ios@_WU?$char_traits@_W@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_streambuf@DU?$char_traits@D@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_ostream@DU?$char_traits@D@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_ostream@_WU?$char_traits@_W@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_istream@DU?$char_traits@D@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_istream@_WU?$char_traits@_W@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_iostream@DU?$char_traits@D@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$basic_iostream@_WU?$char_traits@_W@std@@@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7facet@locale@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7ctype_base@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$ctype@D@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$ctype@_W@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7codecvt_base@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$codecvt@DDH@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_7?$codecvt@_WDH@std@@6B@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_ostream@DU?$char_traits@D@std@@@std@@7B@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_ostream@_WU?$char_traits@_W@std@@@std@@7B@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_istream@DU?$char_traits@D@std@@@std@@7B@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_istream@_WU?$char_traits@_W@std@@@std@@7B@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_iostream@DU?$char_traits@D@std@@@std@@7B?$basic_istream@DU?$char_traits@D@std@@@1@@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_iostream@DU?$char_traits@D@std@@@std@@7B?$basic_ostream@DU?$char_traits@D@std@@@1@@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_iostream@_WU?$char_traits@_W@std@@@std@@7B?$basic_istream@_WU?$char_traits@_W@std@@@1@@", wd_ret0 },
    { "MSVCP100.dll", "??_8?$basic_iostream@_WU?$char_traits@_W@std@@@std@@7B?$basic_ostream@_WU?$char_traits@_W@std@@@1@@", wd_ret0 },
    { "MSVCP100.dll", "?_BADOFF@std@@3_JB", wd_ret0 },
    { "MSVCP100.dll", "?_Fpz@std@@3_JA", wd_ret0 },
    { "MSVCP100.dll", "?_Index@ios_base@std@@0HA", wd_ret0 },
    { "MSVCP100.dll", "?_Sync@ios_base@std@@0_NA", wd_ret0 },
    { "MSVCP100.dll", "?npos@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@2_KB", wd_ret0 },
    { "MSVCP100.dll", "?npos@?$basic_string@_WU?$char_traits@_W@std@@V?$allocator@_W@2@@std@@2_KB", wd_ret0 },
    { "MSVCP100.dll", "?_Id_cnt@id@locale@std@@0HA", wd_ret0 },
    { "MSVCP100.dll", "?_Clocptr@_Locimp@locale@std@@0PEAV123@EA", wd_ret0 },
    { "MSVCP100.dll", "?_Global@_Locimp@locale@std@@0PEAV123@EA", wd_ret0 },
    { "MSVCP100.dll", "?classic@locale@std@@SAAEBV12@XZ", wd_ret1 },
    { "MSVCP100.dll", "?empty@locale@std@@SA?AV12@XZ", wd_ret_this },
    { "MSVCP100.dll", "?global@locale@std@@SA?AV12@AEBV12@@Z", wd_ret_this },
    { "MSVCP100.dll", "??0locale@std@@QEAA@XZ", wd_ret_this },
    { "MSVCP100.dll", "??0locale@std@@QEAA@AEBV01@@Z", wd_ret_this },
    { "MSVCP100.dll", "??0locale@std@@QEAA@PEBDH@Z", wd_ret_this },
    { "MSVCP100.dll", "??1locale@std@@QEAA@XZ", wd_ret_void },
    { "MSVCP100.dll", "??4locale@std@@QEAAAEAV01@AEBV01@@Z", wd_ret_this },
    { "MSVCP100.dll", "?_Getfacet@locale@std@@QEBAPEBVfacet@12@_K@Z", wd_ret1 },
    { "MSVCP100.dll", "?_Gnpreinc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IEAAPEADXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gnpreinc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Pnavail@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gnavail@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Gndec@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAPEA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Init@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@IEAAXPEAPEA_W0PEAH001@Z", wd_ret_void },
    { "MSVCP100.dll", "?in_avail@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?pubsync@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?snextc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAAGXZ", wd_ret0 },
    { "MSVCP100.dll", "?sputbackc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAAG_W@Z", wd_ret0 },
    { "MSVCP100.dll", "?sungetc@?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@QEAAGXZ", wd_ret0 },
    { "MSVCP100.dll", "?get@?$basic_istream@DU?$char_traits@D@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?get@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAGXZ", wd_ret0 },
    { "MSVCP100.dll", "?get@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@AEA_W@Z", wd_ret_this },
    { "MSVCP100.dll", "?getline@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@PEA_W_J@Z", wd_ret_this },
    { "MSVCP100.dll", "?getline@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@PEA_W_J_W@Z", wd_ret_this },
    { "MSVCP100.dll", "?read@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@PEA_W_J@Z", wd_ret_this },
    { "MSVCP100.dll", "?ignore@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@_JG@Z", wd_ret_this },
    { "MSVCP100.dll", "?peek@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAGXZ", wd_ret0 },
    { "MSVCP100.dll", "?gcount@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEBA_JXZ", wd_ret0 },
    { "MSVCP100.dll", "?sync@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAHXZ", wd_ret0 },
    { "MSVCP100.dll", "?_Ipfx@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAA_N_N@Z", wd_ret0 },
    { "MSVCP100.dll", "?_Osfx@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAXXZ", wd_ret_void },
    { "MSVCP100.dll", "?put@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@_W@Z", wd_ret_this },
    { "MSVCP100.dll", "?write@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@PEB_W_J@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekp@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@V?$fpos@H@2@@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekp@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@_JH@Z", wd_ret_this },
    { "MSVCP100.dll", "?tellp@?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAA?AV?$fpos@H@2@XZ", wd_ret_this },
    { "MSVCP100.dll", "?seekg@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@V?$fpos@H@2@@Z", wd_ret_this },
    { "MSVCP100.dll", "?seekg@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV12@_JH@Z", wd_ret_this },
    { "MSVCP100.dll", "?tellg@?$basic_istream@_WU?$char_traits@_W@std@@@std@@QEAA?AV?$fpos@H@2@XZ", wd_ret_this },
    { "MSVCP100.dll", "?tie@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEBAPEAV?$basic_ostream@_WU?$char_traits@_W@std@@@2@XZ", wd_ret0 },
    { "MSVCP100.dll", "?fill@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEBA_WXZ", wd_ret0 },
    { "MSVCP100.dll", "?fill@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEAA_W_W@Z", wd_ret0 },
    { "MSVCP100.dll", "?rdbuf@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEBAPEAV?$basic_streambuf@_WU?$char_traits@_W@std@@@2@XZ", wd_ret0 },
    { "MSVCP100.dll", "?widen@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEBA_WD@Z", wd_ret0 },
    { "MSVCP100.dll", "?narrow@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEBAD_WD@Z", wd_ret0 },
    { "MSVCP100.dll", "?clear@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?setstate@?$basic_ios@_WU?$char_traits@_W@std@@@std@@QEAAXH_N@Z", wd_ret_void },
    { "MSVCP100.dll", "?setw@std@@YA?AU?$_Smanip@_J@1@_J@Z", wd_smanip },
    { "MSVCP100.dll", "?setprecision@std@@YA?AU?$_Smanip@_J@1@_J@Z", wd_smanip },
    { "MSVCP100.dll", "?setbase@std@@YA?AU?$_Smanip@H@1@H@Z", wd_smanip },
    { "MSVCP100.dll", "?setiosflags@std@@YA?AU?$_Smanip@H@1@H@Z", wd_smanip },
    { "MSVCP100.dll", "?resetiosflags@std@@YA?AU?$_Smanip@H@1@H@Z", wd_smanip },
    /* MSVCR100.dll VS2010 C++ / CRT helpers */
    { "MSVCR100.dll", "??2@YAPEAX_K@Z", wd_op_new },
    { "MSVCR100.dll", "??3@YAXPEAX@Z", wd_op_del },
    { "MSVCR100.dll", "??_U@YAPEAX_K@Z", wd_op_new },
    { "MSVCR100.dll", "??_V@YAXPEAX@Z", wd_op_del },
    { "MSVCR100.dll", "??0exception@std@@QEAA@AEBQEBD@Z", wd_exc_ctor },
    { "MSVCR100.dll", "??0exception@std@@QEAA@AEBQEBDH@Z", wd_exc_ctor },
    { "MSVCR100.dll", "??0exception@std@@QEAA@AEBV01@@Z", wd_exc_copy },
    { "MSVCR100.dll", "??0exception@std@@QEAA@XZ", wd_ret_this },
    { "MSVCR100.dll", "??1exception@std@@UEAA@XZ", wd_ret_void },
    { "MSVCR100.dll", "??4exception@std@@QEAAAEAV01@AEBV01@@Z", wd_exc_copy },
    { "MSVCR100.dll", "?what@exception@std@@UEBAPEBDXZ", wd_what },
    { "MSVCR100.dll", "??0bad_cast@std@@QEAA@PEBD@Z", wd_ret_this },
    { "MSVCR100.dll", "??0bad_cast@std@@QEAA@AEBV01@@Z", wd_exc_copy },
    { "MSVCR100.dll", "??1bad_cast@std@@UEAA@XZ", wd_ret_void },
    { "MSVCR100.dll", "?terminate@@YAXXZ", wd_ret_void },
    { "MSVCR100.dll", "?_type_info_dtor_internal_method@type_info@@QEAAXXZ", wd_ret_void },
    { "MSVCR100.dll", "?name@type_info@@QEBAPEBDPEAU__type_info_node@@@Z", wd_type_name },
    { "MSVCR100.dll", "__clean_type_info_names_internal", wd_ret_void },
    { "MSVCR100.dll", "_crt_debugger_hook", wd_ret_void },
    { "MSVCR100.dll", "__crt_debugger_hook", wd_ret_void },
    { "MSVCR100.dll", "__crtTerminateProcess", wd_ret_void },
    { "MSVCR100.dll", "__crtUnhandledException", wd_ret0 },
    { "MSVCR100.dll", "_amsg_exit", wd_ret_void },
    { "MSVCR100.dll", "_unlock", wd_ret_void },
    { "MSVCR100.dll", "_lock", wd_ret_void },
    { "MSVCR100.dll", "__dllonexit", wd_ret_this },
    { "MSVCR100.dll", "_onexit", wd_ret_this },
    { "MSVCR100.dll", "_encoded_null", wd_ret0 },
    { "MSVCR100.dll", "__CppXcptFilter", wd_ret0 },
    { "MSVCR100.dll", "__iob_func", wd_iob_func },
    { "MSVCR100.dll", "__pctype_func", wd_pctype_func },
    { "MSVCR100.dll", "___mb_cur_max_func", wd_mb_cur_max },
    { "MSVCR100.dll", "___lc_codepage_func", wd_lc_codepage },
    { "MSVCR100.dll", "_invalid_parameter_noinfo", wd_ret_void },
    { "MSVCR100.dll", "_invalid_parameter_noinfo_noreturn", wd_ret_void },
    { "MSVCR100.dll", "_purecall", wd_ret0 },
    { "MSVCR100.dll", "_set_se_translator", wd_ret0 },
    { "MSVCR100.dll", "_set_invalid_parameter_handler", wd_ret0 },
    { "MSVCR100.dll", "_set_new_handler", wd_ret0 },
    { "MSVCR100.dll", "?set_new_handler@@YAP6AXXZP6AXXZ@Z", wd_ret0 },
    { "MSVCR100.dll", "_configthreadlocale", wd_ret0 },
    { "MSVCR100.dll", "_controlfp_s", wd_ret0 },
    { "MSVCR100.dll", "_clearfp", wd_ret0 },
    { "MSVCR100.dll", "_statusfp", wd_ret0 },
    /* MSVCR100.dll stdio / string / stdlib / math / time / io */
    { "MSVCR100.dll", "sprintf", msvcr_sprintf_ },
    { "MSVCR100.dll", "sprintf_s", msvcr_sprintf_s_ },
    { "MSVCR100.dll", "_snprintf", msvcr_snprintf_ },
    { "MSVCR100.dll", "_snprintf_s", msvcr_snprintf_s_ },
    { "MSVCR100.dll", "_snprintf_l", msvcr_snprintf_ },
    { "MSVCR100.dll", "vsprintf", msvcr_vsprintf_ },
    { "MSVCR100.dll", "vsprintf_s", msvcr_vsprintf_s_ },
    { "MSVCR100.dll", "_vsnprintf", msvcr_vsnprintf_ },
    { "MSVCR100.dll", "_vsnprintf_s", msvcr_vsnprintf_s_ },
    { "MSVCR100.dll", "_vsnprintf_l", msvcr_vsnprintf_ },
    { "MSVCR100.dll", "_vscprintf", msvcr_vscprintf_ },
    { "MSVCR100.dll", "_scprintf", msvcr_scprintf_ },
    { "MSVCR100.dll", "swprintf", msvcr_swprintf_ },
    { "MSVCR100.dll", "swprintf_s", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_snwprintf", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_snwprintf_s", msvcr_snwprintf_s_ },
    { "MSVCR100.dll", "_snwprintf_l", msvcr_snwprintf_ },
    { "MSVCR100.dll", "vswprintf", msvcr_vswprintf_ },
    { "MSVCR100.dll", "vswprintf_s", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_vsnwprintf", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_vsnwprintf_s", msvcr_vsnwprintf_s_ },
    { "MSVCR100.dll", "_vscwprintf", msvcr_vscwprintf_ },
    { "MSVCR100.dll", "printf", msvcr_printf_ },
    { "MSVCR100.dll", "vprintf", msvcr_vfprintf_ },
    { "MSVCR100.dll", "fprintf", msvcr_fprintf_ },
    { "MSVCR100.dll", "vfprintf", msvcr_vfprintf_ },
    { "MSVCR100.dll", "sscanf", msvcr_sscanf_ },
    { "MSVCR100.dll", "sscanf_s", msvcr_sscanf_s_ },
    { "MSVCR100.dll", "swscanf", msvcr_swscanf_ },
    { "MSVCR100.dll", "swscanf_s", msvcr_swscanf_s_ },
    { "MSVCR100.dll", "_isnan", msvcr_isnan_ },
    { "MSVCR100.dll", "_finite", msvcr_finite_ },
    { "MSVCR100.dll", "_isnanf", msvcr_isnanf_ },
    { "MSVCR100.dll", "_finitef", msvcr_finitef_ },
    { "MSVCR100.dll", "_copysign", msvcr_copysign_ },
    { "MSVCR100.dll", "_chgsign", msvcr_chgsign_ },
    { "MSVCR100.dll", "_hypotf", msvcr_hypotf_ },
    { "MSVCR100.dll", "_fpclass", wd_ret0 },
    { "MSVCR100.dll", "_aligned_malloc", msvcr_aligned_malloc_ },
    { "MSVCR100.dll", "_aligned_offset_malloc", msvcr_aligned_malloc_ },
    { "MSVCR100.dll", "_aligned_realloc", msvcr_aligned_realloc_ },
    { "MSVCR100.dll", "_aligned_free", wd_op_del },
    { "MSVCR100.dll", "_msize", msvcr_msize_ },
    { "MSVCR100.dll", "_strlwr", msvcr_strlwr_ },
    { "MSVCR100.dll", "_strupr", msvcr_strupr_ },
    { "MSVCR100.dll", "_strlwr_s", msvcr_strlwr_s_ },
    { "MSVCR100.dll", "_strupr_s", msvcr_strupr_s_ },
    { "MSVCR100.dll", "_wcslwr_s", msvcr_wcslwr_s_ },
    { "MSVCR100.dll", "_wcsupr_s", msvcr_wcsupr_s_ },
    { "MSVCR100.dll", "_strdup", msvcr_strdup_ },
    { "MSVCR100.dll", "_wcsdup", msvcr_wcsdup_ },
    { "MSVCR100.dll", "_strtoi64", msvcr_strtoi64_ },
    { "MSVCR100.dll", "_strtoui64", msvcr_strtoui64_ },
    { "MSVCR100.dll", "_wcstoi64", msvcr_wcstoi64_ },
    { "MSVCR100.dll", "_wcstoui64", msvcr_wcstoui64_ },
    { "MSVCR100.dll", "_itoa_s", msvcr_itoa_s_ },
    { "MSVCR100.dll", "_ltoa_s", msvcr_itoa_s_ },
    { "MSVCR100.dll", "_ultoa_s", msvcr_itoa_s_ },
    { "MSVCR100.dll", "_i64toa_s", msvcr_i64toa_s_ },
    { "MSVCR100.dll", "_ui64toa_s", msvcr_ui64toa_s_ },
    { "MSVCR100.dll", "_itow_s", msvcr_itow_s_ },
    { "MSVCR100.dll", "rand_s", msvcr_rand_s_ },
    { "MSVCR100.dll", "_time64", msvcr_time64_ },
    { "MSVCR100.dll", "_localtime64_s", msvcr_localtime64_s_ },
    { "MSVCR100.dll", "_gmtime64_s", msvcr_gmtime64_s_ },
    { "MSVCR100.dll", "_mktime64", msvcr_time64_ },
    { "MSVCR100.dll", "_difftime64", wd_dbl_min },
    { "MSVCR100.dll", "_getpid", msvcr_getpid_ },
    { "MSVCR100.dll", "_stat64", wd_ret0 },
    { "MSVCR100.dll", "_wstat64", wd_ret0 },
    { "MSVCR100.dll", "_stat64i32", wd_ret0 },
    { "MSVCR100.dll", "_wstat64i32", wd_ret0 },
    { "MSVCR100.dll", "_fstat64", wd_ret0 },
    { "MSVCR100.dll", "_fstat64i32", wd_ret0 },
    { "MSVCR100.dll", "_access", wd_ret0 },
    { "MSVCR100.dll", "_waccess", wd_ret0 },
    { "MSVCR100.dll", "_chmod", wd_ret0 },
    { "MSVCR100.dll", "_wchmod", wd_ret0 },
    { "MSVCR100.dll", "_mkdir", wd_ret0 },
    { "MSVCR100.dll", "_wmkdir", wd_ret0 },
    { "MSVCR100.dll", "_rmdir", wd_ret0 },
    { "MSVCR100.dll", "_wrmdir", wd_ret0 },
    { "MSVCR100.dll", "_unlink", wd_ret0 },
    { "MSVCR100.dll", "_wunlink", wd_ret0 },
    { "MSVCR100.dll", "_fullpath", GlobalLock_ },
    { "MSVCR100.dll", "_wfullpath", GlobalLock_ },
    { "MSVCR100.dll", "_splitpath_s", wd_ret0 },
    { "MSVCR100.dll", "_wsplitpath_s", wd_ret0 },
    { "MSVCR100.dll", "_makepath_s", wd_ret0 },
    { "MSVCR100.dll", "_wmakepath_s", wd_ret0 },
    { "MSVCR100.dll", "_findfirst64", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_findnext64", wd_ret0 },
    { "MSVCR100.dll", "_findfirst64i32", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_findnext64i32", wd_ret0 },
    { "MSVCR100.dll", "_wfindfirst64", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_wfindnext64", wd_ret0 },
    { "MSVCR100.dll", "_wfindfirst64i32", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_wfindnext64i32", wd_ret0 },
    { "MSVCR100.dll", "_findclose", wd_ret0 },
    { "MSVCR100.dll", "_filelength", wd_ret0 },
    { "MSVCR100.dll", "_filelengthi64", wd_ret0 },
    { "MSVCR100.dll", "_lseeki64", wd_ret0 },
    { "MSVCR100.dll", "_telli64", wd_ret0 },
    { "MSVCR100.dll", "_get_osfhandle", wd_ret0 },
    { "MSVCR100.dll", "_open_osfhandle", wd_ret0 },
    { "MSVCR100.dll", "_fileno", wd_ret0 },
    { "MSVCR100.dll", "_isatty", wd_ret0 },
    { "MSVCR100.dll", "_setmode", wd_ret0 },
    { "MSVCR100.dll", "_commit", wd_ret0 },
    { "MSVCR100.dll", "_sopen_s", wd_ret1 },
    { "MSVCR100.dll", "_wsopen_s", wd_ret1 },
    { "MSVCR100.dll", "_open", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_wopen", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_close", wd_ret0 },
    { "MSVCR100.dll", "_read", wd_ret0 },
    { "MSVCR100.dll", "_write", wd_ret0 },
    { "MSVCR100.dll", "getenv_s", wd_ret0 },
    { "MSVCR100.dll", "_wgetenv", wd_ret0 },
    { "MSVCR100.dll", "_wgetenv_s", wd_ret0 },
    { "MSVCR100.dll", "_dupenv_s", wd_ret0 },
    { "MSVCR100.dll", "_putenv", wd_ret0 },
    { "MSVCR100.dll", "_putenv_s", wd_ret0 },
    { "MSVCR100.dll", "_getcwd", wd_ret0 },
    { "MSVCR100.dll", "_wgetcwd", wd_ret0 },
    { "MSVCR100.dll", "_chdir", wd_ret0 },
    { "MSVCR100.dll", "_wchdir", wd_ret0 },
    { "MSVCR100.dll", "_get_errno", wd_ret0 },
    { "MSVCR100.dll", "_set_errno", wd_ret0 },
    { "MSVCR100.dll", "__doserrno", wd_iob_func },
    { "MSVCR100.dll", "strerror_s", wd_ret0 },
    { "MSVCR100.dll", "_wassert", wd_ret_void },
    { "MSVCR100.dll", "_assert", wd_ret_void },
    { "MSVCR100.dll", "_resetstkoflw", wd_ret1 },
    { "MSVCR100.dll", "_heapchk", wd_ret0 },
    { "MSVCR100.dll", "_heapmin", wd_ret0 },
    { "MSVCR100.dll", "qsort_s", wd_ret_void },
    { "MSVCR100.dll", "bsearch_s", wd_ret0 },
    { "MSVCR100.dll", "_create_locale", wd_ret1 },
    { "MSVCR100.dll", "_free_locale", wd_ret_void },
    { "MSVCR100.dll", "_get_current_locale", wd_ret1 },
    { "MSVCR100.dll", "_wsetlocale", wd_ret0 },
    { "MSVCR100.dll", "ctime_s", wd_ret0 },
    { "MSVCR100.dll", "_ctime64_s", wd_ret0 },
    { "MSVCR100.dll", "asctime_s", wd_ret0 },
    { "MSVCR100.dll", "_strftime_l", wd_ret0 },
    { "MSVCR100.dll", "_wcsftime_l", wd_ret0 },
    { "MSVCR100.dll", "_mbsicmp", msvcr_mbsicmp_ },
    { "MSVCR100.dll", "_memicmp", msvcr_memicmp_ },
    { "MSVCR100.dll", "_strrev", msvcr_strrev_ },
    { "MSVCR100.dll", "strtok_s", msvcr_strtok_s_ },
    { "MSVCR100.dll", "wcstok_s", wd_ret0 },
    { "MSVCR100.dll", "strncat_s", msvcr_strncat_s_ },
    { "MSVCR100.dll", "wcsncat_s", msvcr_wcsncat_s_ },
    { "MSVCR100.dll", "wcscpy_s", msvcr_wcscpy_s_ },
    { "MSVCR100.dll", "wcsncpy_s", msvcr_wcsncpy_s_ },
    { "MSVCR100.dll", "wcscat_s", msvcr_wcscat_s_ },
    { "MSVCR100.dll", "_wfopen_s", wd_ret1 },
    { "MSVCR100.dll", "_endthread", wd_ret_void },
    { "MSVCR100.dll", "_beginthread", wd_ret0 },
    { "MSVCR100.dll", "clearerr", wd_ret_void },
    { "MSVCR100.dll", "clearerr_s", wd_ret0 },
    { "MSVCR100.dll", "feof", wd_ret1 },
    { "MSVCR100.dll", "ferror", wd_ret0 },
    { "MSVCR100.dll", "rewind", wd_ret_void },
    { "MSVCR100.dll", "tmpfile", wd_ret0 },
    { "MSVCR100.dll", "tmpfile_s", wd_ret1 },
    { "MSVCR100.dll", "tmpnam", wd_ret0 },
    { "MSVCR100.dll", "tmpnam_s", wd_ret1 },
    { "MSVCR100.dll", "fgetpos", wd_ret0 },
    { "MSVCR100.dll", "fsetpos", wd_ret0 },
    { "MSVCR100.dll", "ungetc", wd_ret0 },
    { "MSVCR100.dll", "ungetwc", wd_ret0 },
    { "MSVCR100.dll", "fgetwc", wd_ret0 },
    { "MSVCR100.dll", "fputwc", wd_ret0 },
    { "MSVCR100.dll", "fputws", wd_ret0 },
    { "MSVCR100.dll", "fgetws", wd_ret0 },
    { "MSVCR100.dll", "gets_s", wd_ret0 },
    { "MSVCR100.dll", "puts", wd_ret0 },
    { "MSVCR100.dll", "putchar", wd_ret0 },
    { "MSVCR100.dll", "getchar", wd_ret0 },
    { "MSVCR100.dll", "getc", wd_ret0 },
    { "MSVCR100.dll", "putc", wd_ret0 },
    { "MSVCR100.dll", "perror", wd_ret_void },
    { "MSVCR100.dll", "freopen", wd_ret0 },
    { "MSVCR100.dll", "freopen_s", wd_ret1 },
    { "MSVCR100.dll", "_wfreopen", wd_ret0 },
    { "MSVCR100.dll", "_wfreopen_s", wd_ret1 },
    { "MSVCR100.dll", "setvbuf", wd_ret0 },
    { "MSVCR100.dll", "setbuf", wd_ret_void },
    { "MSVCR100.dll", "_wremove", wd_ret0 },
    { "MSVCR100.dll", "_wrename", wd_ret0 },
    { "MSVCR100.dll", "fscanf", wd_ret0 },
    { "MSVCR100.dll", "fscanf_s", wd_ret0 },
    { "MSVCR100.dll", "wprintf", wd_ret0 },
    { "MSVCR100.dll", "vwprintf", wd_ret0 },
    { "MSVCR100.dll", "fwprintf", wd_ret0 },
    { "MSVCR100.dll", "vfwprintf", wd_ret0 },
    { "MSVCR100.dll", "strcoll", wd_ret0 },
    { "MSVCR100.dll", "wcscoll", wd_ret0 },
    { "MSVCR100.dll", "strxfrm", wd_ret0 },
    { "MSVCR100.dll", "wcsxfrm", wd_ret0 },
    { "MSVCR100.dll", "mblen", wd_ret0 },
    { "MSVCR100.dll", "mbtowc", wd_ret0 },
    { "MSVCR100.dll", "wctomb", wd_ret0 },
    { "MSVCR100.dll", "mbrtowc", wd_ret0 },
    { "MSVCR100.dll", "wcrtomb", wd_ret0 },
    { "MSVCR100.dll", "mbstowcs_s", wd_ret0 },
    { "MSVCR100.dll", "wcstombs_s", wd_ret0 },
    { "MSVCR100.dll", "btowc", wd_ret0 },
    { "MSVCR100.dll", "wctob", wd_ret0 },
    { "MSVCR100.dll", "system", wd_ret0 },
    { "MSVCR100.dll", "_wsystem", wd_ret0 },
    { "MSVCR100.dll", "_fpreset", wd_ret_void },
    { "MSVCR100.dll", "_control87", wd_ret0 },
    { "MSVCR100.dll", "_controlfp", wd_ret0 },
    { "MSVCR100.dll", "_gmtime64", wd_iob_func },
    { "MSVCR100.dll", "_localtime64", wd_iob_func },
    { "MSVCR100.dll", "_ctime64", wd_what },
    { "MSVCR100.dll", "_ftime64", wd_ret_void },
    { "MSVCR100.dll", "_ftime64_s", wd_ret0 },
    { "MSVCR100.dll", "_tzset", wd_ret_void },
    { "MSVCR100.dll", "_nextafter", wd_dbl_min },
    { "MSVCR100.dll", "_scalb", wd_dbl_min },
    { "MSVCR100.dll", "_logb", wd_dbl_min },
    { "MSVCR100.dll", "_hypot", wd_dbl_min },
    { "MSVCR100.dll", "_swprintf_c", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_vswprintf_c", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_swprintf_p", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_vswprintf_p", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_sprintf_p", msvcr_snprintf_ },
    { "MSVCR100.dll", "_vsprintf_p", msvcr_vsnprintf_ },
    { "MSVCR100.dll", "_scprintf_p", msvcr_scprintf_ },
    { "MSVCR100.dll", "_vscprintf_p", msvcr_vscprintf_ },
    { "MSVCR100.dll", "_vscwprintf_p", msvcr_vscwprintf_ },
    { "MSVCR100.dll", "_swprintf_l", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_vswprintf_l", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_snprintf_s_l", msvcr_snprintf_s_ },
    { "MSVCR100.dll", "_vsnprintf_s_l", msvcr_vsnprintf_s_ },
    { "MSVCR100.dll", "_stricmp_l", msvcr_mbsicmp_ },
    { "MSVCR100.dll", "_strnicmp_l", msvcr_strnicmp_ },
    { "MSVCR100.dll", "_wcsicmp_l", msvcr_wcsicmp_ },
    { "MSVCR100.dll", "_wcsnicmp_l", msvcr_wcsnicmp_ },
    { "MSVCR100.dll", "_tolower_l", msvcr_tolower_ },
    { "MSVCR100.dll", "_toupper_l", msvcr_toupper_ },
    { "MSVCR100.dll", "_towlower_l", msvcr_tolower_ },
    { "MSVCR100.dll", "_towupper_l", msvcr_toupper_ },
    { "MSVCR100.dll", "_strtod_l", msvcr_strtod_ },
    { "MSVCR100.dll", "_strtol_l", msvcr_strtol_ },
    { "MSVCR100.dll", "_strtoul_l", msvcr_strtoul_ },
    { "MSVCR100.dll", "_strtoi64_l", msvcr_strtoi64_ },
    { "MSVCR100.dll", "_strtoui64_l", msvcr_strtoui64_ },
    { "MSVCR100.dll", "_wcstod_l", msvcr_wcstod_ },
    { "MSVCR100.dll", "_wcstol_l", msvcr_wcstol_ },
    { "MSVCR100.dll", "_wcstoul_l", msvcr_wcstoul_ },
    { "MSVCR100.dll", "_atoi_l", msvcr_atoi_ },
    { "MSVCR100.dll", "_atof_l", msvcr_atof_ },
    { "MSVCR100.dll", "_XcptFilter", wd_ret0 },
    { "MSVCR100.dll", "__CxxExceptionFilter", wd_ret0 },
    { "MSVCR100.dll", "__CxxDetectRethrow", wd_ret0 },
    { "MSVCR100.dll", "__CxxQueryExceptionSize", wd_ret0 },
    { "MSVCR100.dll", "__CxxRegisterExceptionObject", wd_ret1 },
    { "MSVCR100.dll", "__CxxUnregisterExceptionObject", wd_ret_void },
    { "MSVCR100.dll", "__DestructExceptionObject", wd_ret_void },
    { "MSVCR100.dll", "__RTDynamicCast", wd_ret0 },
    { "MSVCR100.dll", "__RTtypeid", wd_ret0 },
    { "MSVCR100.dll", "__RTCastToVoid", GlobalLock_ },
    { "MSVCR100.dll", "__uncaught_exception", wd_ret0 },
    { "MSVCR100.dll", "?_set_new_mode@@YAHH@Z", wd_ret0 },
    { "MSVCR100.dll", "?_query_new_mode@@YAHXZ", wd_ret0 },
    { "MSVCR100.dll", "?_set_new_handler@@YAP6AH_K@ZP6AH0@Z@Z", wd_ret0 },
    { "MSVCR100.dll", "??0bad_typeid@std@@QEAA@PEBD@Z", wd_ret_this },
    { "MSVCR100.dll", "??0bad_typeid@std@@QEAA@AEBV01@@Z", wd_exc_copy },
    { "MSVCR100.dll", "??1bad_typeid@std@@UEAA@XZ", wd_ret_void },
    { "MSVCR100.dll", "??0__non_rtti_object@std@@QEAA@PEBD@Z", wd_ret_this },
    { "MSVCR100.dll", "??1__non_rtti_object@std@@UEAA@XZ", wd_ret_void },
    { "MSVCR100.dll", "?set_terminate@@YAP6AXXZP6AXXZ@Z", wd_ret0 },
    { "MSVCR100.dll", "?set_unexpected@@YAP6AXXZP6AXXZ@Z", wd_ret0 },
    { "MSVCR100.dll", "?unexpected@@YAXXZ", wd_ret_void },
    { "MSVCR100.dll", "_set_purecall_handler", wd_ret0 },
    { "MSVCR100.dll", "__getmainargs", wd_ret0 },
    { "MSVCR100.dll", "__wgetmainargs", wd_ret0 },
    { "MSVCR100.dll", "__p__fmode", wd_iob_func },
    { "MSVCR100.dll", "__p__commode", wd_iob_func },
    { "MSVCR100.dll", "__p___argc", wd_iob_func },
    { "MSVCR100.dll", "__p___argv", wd_iob_func },
    { "MSVCR100.dll", "__p___wargv", wd_iob_func },
    { "MSVCR100.dll", "__p__environ", wd_iob_func },
    { "MSVCR100.dll", "__p__wenviron", wd_iob_func },
    { "MSVCR100.dll", "__p__pgmptr", wd_iob_func },
    { "MSVCR100.dll", "__p__wpgmptr", wd_iob_func },
    { "MSVCR100.dll", "_fmode", wd_ret0 },
    { "MSVCR100.dll", "_commode", wd_ret0 },
    { "MSVCR100.dll", "_acmdln", wd_ret0 },
    { "MSVCR100.dll", "_wcmdln", wd_ret0 },
    { "MSVCR100.dll", "__argc", wd_ret0 },
    { "MSVCR100.dll", "__argv", wd_ret0 },
    { "MSVCR100.dll", "__wargv", wd_ret0 },
    { "MSVCR100.dll", "_environ", wd_ret0 },
    { "MSVCR100.dll", "_wenviron", wd_ret0 },
    { "MSVCR100.dll", "_pgmptr", wd_ret0 },
    { "MSVCR100.dll", "_wpgmptr", wd_ret0 },
    { "MSVCR100.dll", "_daylight", wd_ret0 },
    { "MSVCR100.dll", "_timezone", wd_ret0 },
    { "MSVCR100.dll", "_tzname", wd_ret0 },
    { "MSVCR100.dll", "_recalloc", wd_op_new },
    { "MSVCR100.dll", "_expand", GlobalLock_ },
    { "MSVCR100.dll", "_chsize", wd_ret0 },
    { "MSVCR100.dll", "_chsize_s", wd_ret0 },
    { "MSVCR100.dll", "_locking", wd_ret0 },
    { "MSVCR100.dll", "_umask", wd_ret0 },
    { "MSVCR100.dll", "_umask_s", wd_ret0 },
    { "MSVCR100.dll", "_dup", wd_ret0 },
    { "MSVCR100.dll", "_dup2", wd_ret0 },
    { "MSVCR100.dll", "_getdrive", wd_ret1 },
    { "MSVCR100.dll", "_chdrive", wd_ret0 },
    { "MSVCR100.dll", "_setmbcp", wd_ret0 },
    { "MSVCR100.dll", "_getmbcp", wd_ret0 },
    { "MSVCR100.dll", "_mbsnbcpy_s", wd_ret0 },
    { "MSVCR100.dll", "_swab", wd_ret_void },
    { "MSVCR100.dll", "_lfind", wd_ret0 },
    { "MSVCR100.dll", "_lsearch", wd_ret0 },
    { "MSVCR100.dll", "_strerror", wd_what },
    { "MSVCR100.dll", "_wcserror", wd_what },
    { "MSVCR100.dll", "_wcserror_s", wd_ret0 },
    { "MSVCR100.dll", "_tempnam", wd_ret0 },
    { "MSVCR100.dll", "_wtempnam", wd_ret0 },
    { "MSVCR100.dll", "_wputenv", wd_ret0 },
    { "MSVCR100.dll", "_wputenv_s", wd_ret0 },
    { "MSVCR100.dll", "_wdupenv_s", wd_ret0 },
    { "MSVCR100.dll", "_strtok_s_l", wd_ret0 },
    { "MSVCR100.dll", "asctime", wd_what },
    { "MSVCR100.dll", "ctime", wd_what },
    { "MSVCR100.dll", "gmtime", wd_iob_func },
    { "MSVCR100.dll", "localtime", wd_iob_func },
    { "MSVCR100.dll", "mktime", msvcr_time64_ },
    { "MSVCR100.dll", "time", msvcr_time64_ },
    { "MSVCR100.dll", "difftime", wd_dbl_min },
    { "MSVCR100.dll", "clock", wd_ret0 },
    { "MSVCR100.dll", "_abs64", wd_ret0 },
    { "MSVCR100.dll", "lldiv", wd_ret0 },
    { "MSVCR100.dll", "_setjmp", wd_ret0 },
    { "MSVCR100.dll", "_setjmpex", wd_ret0 },
    { "MSVCR100.dll", "longjmp", wd_ret_void },
    { "MSVCR100.dll", "_fdopen", wd_ret0 },
    { "MSVCR100.dll", "_wfdopen", wd_ret0 },
    { "MSVCR100.dll", "_fsopen", wd_ret0 },
    { "MSVCR100.dll", "_wfsopen", wd_ret0 },
    { "MSVCR100.dll", "_popen", wd_ret0 },
    { "MSVCR100.dll", "_wpopen", wd_ret0 },
    { "MSVCR100.dll", "_pclose", wd_ret0 },
    { "MSVCR100.dll", "_flushall", wd_ret0 },
    { "MSVCR100.dll", "_fcloseall", wd_ret0 },
    { "MSVCR100.dll", "_rmtmp", wd_ret0 },
    { "MSVCR100.dll", "_snprintf_c", msvcr_snprintf_ },
    { "MSVCR100.dll", "_vsnprintf_c", msvcr_vsnprintf_ },
    { "MSVCR100.dll", "_vsnwprintf_l", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_snwprintf_s_l", msvcr_snwprintf_s_ },
    { "MSVCR100.dll", "_vsnwprintf_s_l", msvcr_vsnwprintf_s_ },
    { "MSVCR100.dll", "_sprintf_s_l", msvcr_sprintf_s_ },
    { "MSVCR100.dll", "_vsprintf_s_l", msvcr_vsprintf_s_ },
    { "MSVCR100.dll", "_sscanf_s_l", msvcr_sscanf_ },
    { "MSVCR100.dll", "_swscanf_s_l", msvcr_sscanf_ },
    { "MSVCR100.dll", "_swscanf_l", msvcr_sscanf_ },
    { "MSVCR100.dll", "_sscanf_l", msvcr_sscanf_ },
    { "MSVCR100.dll", "_swprintf", msvcr_swprintf_ },
    { "MSVCR100.dll", "_vswprintf", msvcr_vswprintf_ },
    { "MSVCR100.dll", "_makepath", wd_ret_void },
    { "MSVCR100.dll", "_wmakepath", wd_ret_void },
    { "MSVCR100.dll", "_splitpath", wd_ret_void },
    { "MSVCR100.dll", "_wsplitpath", wd_ret_void },
    { "MSVCR100.dll", "_stat32", wd_ret0 },
    { "MSVCR100.dll", "_stat32i64", wd_ret0 },
    { "MSVCR100.dll", "_wstat32", wd_ret0 },
    { "MSVCR100.dll", "_wstat32i64", wd_ret0 },
    { "MSVCR100.dll", "_fstat32", wd_ret0 },
    { "MSVCR100.dll", "_fstat32i64", wd_ret0 },
    { "MSVCR100.dll", "_utime64", wd_ret0 },
    { "MSVCR100.dll", "_wutime64", wd_ret0 },
    { "MSVCR100.dll", "_futime64", wd_ret0 },
    { "MSVCR100.dll", "_eof", wd_ret1 },
    { "MSVCR100.dll", "_tell", wd_ret0 },
    { "MSVCR100.dll", "_lseek", wd_ret0 },
    { "MSVCR100.dll", "_creat", CreateToolhelp32Snapshot_ },
    { "MSVCR100.dll", "_mktemp", GlobalLock_ },
    { "MSVCR100.dll", "_mktemp_s", wd_ret0 },
    { "MSVCR100.dll", "_wmktemp_s", wd_ret0 },
    { "MSVCR100.dll", "_setmaxstdio", wd_ret1 },
    { "MSVCR100.dll", "_getmaxstdio", wd_ret1 },
    { "MSVCR100.dll", "_get_fmode", wd_ret0 },
    { "MSVCR100.dll", "_set_fmode", wd_ret0 },
    { "MSVCR100.dll", "_strdate_s", wd_ret0 },
    { "MSVCR100.dll", "_strtime_s", wd_ret0 },
    { "MSVCR100.dll", "_strdate", GlobalLock_ },
    { "MSVCR100.dll", "_strtime", GlobalLock_ },
    { "MSVCR100.dll", "_mkgmtime64", msvcr_time64_ },
    { "MSVCR100.dll", "_mkgmtime", msvcr_time64_ },
    { "MSVCR100.dll", "_time32", msvcr_time64_ },
    { "MSVCR100.dll", "_localtime32_s", msvcr_localtime64_s_ },
    { "MSVCR100.dll", "_gmtime32_s", msvcr_gmtime64_s_ },
    { "MSVCR100.dll", "_mktime32", msvcr_time64_ },
    { "MSVCR100.dll", "_itoa", msvcr_itoa_ },
    { "MSVCR100.dll", "_itow", msvcr_itow_ },
    { "MSVCR100.dll", "_ltoa", msvcr_itoa_ },
    { "MSVCR100.dll", "_ltow", msvcr_itow_ },
    { "MSVCR100.dll", "_ultoa", msvcr_ultoa_ },
    { "MSVCR100.dll", "_ultow", msvcr_ultow_ },
    { "MSVCR100.dll", "_i64toa", msvcr_i64toa_ },
    { "MSVCR100.dll", "_i64tow", msvcr_i64tow_ },
    { "MSVCR100.dll", "_ui64toa", msvcr_ui64toa_ },
    { "MSVCR100.dll", "_ui64tow", msvcr_ui64tow_ },
    { "MSVCR100.dll", "_ecvt", wd_what },
    { "MSVCR100.dll", "_fcvt", wd_what },
    { "MSVCR100.dll", "_gcvt", GlobalLock_ },
    { "MSVCR100.dll", "_gcvt_s", wd_ret0 },
    { "MSVCR100.dll", "_wtoi", msvcr_wtoi_ },
    { "MSVCR100.dll", "_wtoi64", msvcr_wtoi64_ },
    { "MSVCR100.dll", "_wtol", msvcr_wtoi_ },
    { "MSVCR100.dll", "_wtof", msvcr_wtof_ },
    { "MSVCR100.dll", "_strset", GlobalLock_ },
    { "MSVCR100.dll", "_strnset", GlobalLock_ },
    { "MSVCR100.dll", "_wcsrev", msvcr_wcsrev_ },
    { "MSVCR100.dll", "_stricoll", msvcr_mbsicmp_ },
    { "MSVCR100.dll", "_strncoll", msvcr_strncmp_ },
    { "MSVCR100.dll", "_strnicoll", msvcr_strnicmp_ },
    { "MSVCR100.dll", "_wcsicoll", msvcr_wcsicmp_ },
    { "MSVCR100.dll", "___lc_handle_func", wd_iob_func },
    { "MSVCR100.dll", "___lc_collate_cp_func", wd_lc_codepage },
    { "MSVCR100.dll", "__pwctype_func", wd_pctype_func },
    { "MSVCR100.dll", "__lconv_init", wd_ret0 },
    { "MSVCR100.dll", "__set_app_type", wd_ret_void },
    { "MSVCR100.dll", "__setusermatherr", wd_ret_void },
    { "MSVCR100.dll", "_set_controlfp", wd_ret_void },
    { "MSVCR100.dll", "_set_SSE2_enable", wd_ret1 },
    { "MSVCR100.dll", "_chgsignf", msvcr_chgsign_ },
    { "MSVCR100.dll", "_copysignf", msvcr_copysign_ },
    { "MSVCR100.dll", "_nextafterf", wd_flt_min },
    { "MSVCR100.dll", "_fpclassf", wd_ret0 },
    { "MSVCR100.dll", "_set_abort_behavior", wd_ret0 },
    { "MSVCR100.dll", "_set_error_mode", wd_ret0 },
    { "MSVCR100.dll", "_set_printf_count_output", wd_ret0 },
    { "MSVCR100.dll", "_get_printf_count_output", wd_ret0 },
    { "MSVCR100.dll", "_set_output_format", wd_ret0 },
    { "MSVCR100.dll", "_get_output_format", wd_ret0 },
    { "MSVCR100.dll", "_lock_file", wd_ret_void },
    { "MSVCR100.dll", "_unlock_file", wd_ret_void },
    { "MSVCR100.dll", "_fread_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fwrite_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fseek_nolock", wd_ret0 },
    { "MSVCR100.dll", "_ftell_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fseeki64_nolock", wd_ret0 },
    { "MSVCR100.dll", "_ftelli64_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fflush_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fclose_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fgetc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fputc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_ungetc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fgetwc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fputwc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_ungetwc_nolock", wd_ret0 },
    { "MSVCR100.dll", "_fread_nolock_s", wd_ret0 },
    { "MSVCR100.dll", "fread_s", wd_ret0 },
    { "MSVCR100.dll", "_aligned_offset_realloc", msvcr_aligned_realloc_ },
    { "MSVCR100.dll", "_aligned_recalloc", msvcr_aligned_realloc_ },
    { "MSVCR100.dll", "_aligned_offset_recalloc", msvcr_aligned_realloc_ },
    { "MSVCR100.dll", "_getch", wd_ret0 },
    { "MSVCR100.dll", "_kbhit", wd_ret0 },
    { "MSVCR100.dll", "_putch", wd_ret0 },
    { "MSVCR100.dll", "_cprintf", msvcr_printf_ },
    { "MSVCR100.dll", "_cputs", wd_ret0 },
    { "MSVCR100.dll", "_get_daylight", wd_ret0 },
    { "MSVCR100.dll", "_get_timezone", wd_ret0 },
    { "MSVCR100.dll", "_get_dstbias", wd_ret0 },
    { "MSVCR100.dll", "_get_tzname", wd_ret0 },
    { "MSVCR100.dll", "_get_pgmptr", wd_ret0 },
    { "MSVCR100.dll", "_get_wpgmptr", wd_ret0 },
    { "MSVCR100.dll", "_get_environ", wd_ret0 },
    { "MSVCR100.dll", "_get_wenviron", wd_ret0 },
    { "MSVCR100.dll", "_atoi64", msvcr_atoi64_ },
    { "MSVCR100.dll", "_atoi64_l", msvcr_atoi64_ },
    { "MSVCR100.dll", "_strtoi64", msvcr_strtoi64_ },
    { "MSVCR100.dll", "strtoll", msvcr_strtoi64_ },
    { "MSVCR100.dll", "strtoull", msvcr_strtoui64_ },
    { "MSVCR100.dll", "_byteswap_ushort", wd_ret0 },
    { "MSVCR100.dll", "_byteswap_ulong", wd_ret0 },
    { "MSVCR100.dll", "_byteswap_uint64", wd_ret0 },
    { "MSVCR100.dll", "_rotl", wd_ret0 },
    { "MSVCR100.dll", "_rotr", wd_ret0 },
    { "MSVCR100.dll", "_rotl64", wd_ret0 },
    { "MSVCR100.dll", "_rotr64", wd_ret0 },
    { "MSVCR100.dll", "_lrotl", wd_ret0 },
    { "MSVCR100.dll", "_lrotr", wd_ret0 },
    { "MSVCR100.dll", "_local_unwind", wd_ret_void },
    { "MSVCR100.dll", "_is_exception_typeof", wd_ret0 },
    { "MSVCR100.dll", "_except_handler4_common", wd_ret0 },
    { "MSVCR100.dll", "_ismbblead", wd_ret0 },
    { "MSVCR100.dll", "_ismbbtrail", wd_ret0 },
    { "MSVCR100.dll", "_mbschr", wd_ret0 },
    { "MSVCR100.dll", "_mbsrchr", wd_ret0 },
    { "MSVCR100.dll", "_mbsstr", wd_ret0 },
    { "MSVCR100.dll", "_mbsinc", GlobalLock_ },
    { "MSVCR100.dll", "_mbsdec", GlobalLock_ },
    { "MSVCR100.dll", "_mbslen", wd_ret0 },
    { "MSVCR100.dll", "_mbscmp", msvcr_strcmp_ },
    { "MSVCR100.dll", "_mbsncmp", msvcr_strncmp_ },
    { "MSVCR100.dll", "_mbsnbcmp", msvcr_strncmp_ },
    { "MSVCR100.dll", "_mbsnbicmp", msvcr_strnicmp_ },
    { "MSVCR100.dll", "_mbsupr", msvcr_strupr_ },
    { "MSVCR100.dll", "_mbslwr", msvcr_strlwr_ },
    { "MSVCR100.dll", "_mbscspn", wd_ret0 },
    { "MSVCR100.dll", "_mbsspn", wd_ret0 },
    { "MSVCR100.dll", "_mbspbrk", wd_ret0 },
    { "MSVCR100.dll", "_mbstok", wd_ret0 },
    { "MSVCR100.dll", "_mbstok_s", wd_ret0 },
    { "MSVCR100.dll", "_mbscpy", GlobalLock_ },
    { "MSVCR100.dll", "_mbscpy_s", wd_ret0 },
    { "MSVCR100.dll", "_mbsncpy", GlobalLock_ },
    { "MSVCR100.dll", "_mbsncpy_s", wd_ret0 },
    { "MSVCR100.dll", "_mbsnbcpy", GlobalLock_ },
    { "MSVCR100.dll", "_mbscat", GlobalLock_ },
    { "MSVCR100.dll", "_mbscat_s", wd_ret0 },
    { "MSVCR100.dll", "_mbsncat", GlobalLock_ },
    { "MSVCR100.dll", "_mbsnbcat", GlobalLock_ },
    { "MSVCR100.dll", "_mbsnbcat_s", wd_ret0 },
    { "MSVCR100.dll", "_mbsnlen", msvcr_strnlen_ },
    { "MSVCR100.dll", "_mbsnbcnt", wd_ret0 },
    { "MSVCR100.dll", "_mbsnccnt", wd_ret0 },
    { "MSVCR100.dll", "_mbsrev", GlobalLock_ },
    { "MSVCR100.dll", "_mbsnextc", wd_ret0 },
    { "MSVCR100.dll", "_mbsninc", GlobalLock_ },
    { "MSVCR100.dll", "_mbsbtype", wd_ret0 },
    { "MSVCR100.dll", "_mbclen", wd_ret1 },
    { "MSVCR100.dll", "_mbccpy", wd_ret_void },
    { "MSVCR100.dll", "_strnlen", msvcr_strnlen_ },
    { "MSVCR100.dll", "_wcsnlen", msvcr_wcsnlen_ },
    { "MSVCR100.dll", "_aligned_msize", wd_ret0 },
    { "MSVCR100.dll", "_filbuf", wd_ret0 },
    { "MSVCR100.dll", "_flsbuf", wd_ret0 },
    { "MSVCR100.dll", "_ungetc_nolock", wd_ret0 },
    { "MSVCR100.dll", "__sys_errlist", wd_iob_func },
    { "MSVCR100.dll", "__sys_nerr", wd_iob_func },
    { "MSVCR100.dll", "___lc_codepage_func", wd_lc_codepage },
    { "MSVCR100.dll", "__lc_codepage", wd_lc_codepage },
    { "MSVCR100.dll", "__mb_cur_max", wd_mb_cur_max },
    { "MSVCR100.dll", "_wsplitpath_s", wd_ret0 },
    { "MSVCR100.dll", "_wmakepath_s", wd_ret0 },
    { "MSVCR100.dll", "_strnicmp", msvcr_strnicmp_ },
    { "MSVCR100.dll", "_wcsnicmp", msvcr_wcsnicmp_ },
    { "MSVCR100.dll", "_stricmp", msvcr_mbsicmp_ },
    { "MSVCR100.dll", "_wcsicmp", msvcr_wcsicmp_ },
    { "MSVCR100.dll", "_getdcwd", wd_ret0 },
    { "MSVCR100.dll", "_getdrives", wd_ret1 },
    { "MSVCR100.dll", "_searchenv", wd_ret_void },
    { "MSVCR100.dll", "_searchenv_s", wd_ret0 },
    { "MSVCR100.dll", "_pipe", wd_ret1 },
    { "MSVCR100.dll", "_spawnv", wd_ret0 },
    { "MSVCR100.dll", "_spawnvp", wd_ret0 },
    { "MSVCR100.dll", "_cwait", wd_ret0 },
    { "MSVCR100.dll", "_get_invalid_parameter_handler", wd_ret0 },
    { "MSVCR100.dll", "_get_purecall_handler", wd_ret0 },
    { "MSVCR100.dll", "_get_unexpected", wd_ret0 },
    { "MSVCR100.dll", "_get_terminate", wd_ret0 },
    { "MSVCR100.dll", "_matherr", wd_ret0 },
    { "MSVCR100.dll", "_fpieee_flt", wd_ret0 },
    { "MSVCR100.dll", "isblank", wd_ret0 },
    { "MSVCR100.dll", "iswgraph", wd_ret0 },
    { "MSVCR100.dll", "iswcntrl", wd_ret0 },
    { "MSVCR100.dll", "iswpunct", wd_ret0 },
    { "MSVCR100.dll", "iswprint", wd_ret0 },
    { "MSVCR100.dll", "iswlower", wd_ret0 },
    { "MSVCR100.dll", "iswupper", wd_ret0 },
    { "MSVCR100.dll", "iswxdigit", wd_ret0 },
    { "MSVCR100.dll", "iswdigit", wd_ret0 },
    { "MSVCR100.dll", "iswalnum", wd_ret0 },
    { "MSVCR100.dll", "iswalpha", wd_ret0 },
    { "MSVCR100.dll", "iswspace", wd_ret0 },
    { "MSVCR100.dll", "_vswprintf_c_l", msvcr_vswprintf_c_l_ },
    { "MSVCR100.dll", "_swprintf_c_l", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_vsnprintf_c_l", msvcr_vsnprintf_c_l_ },
    { "MSVCR100.dll", "_snprintf_c_l", msvcr_snprintf_ },
    { "MSVCR100.dll", "_vsprintf_l", msvcr_vsnprintf_c_l_ },
    { "MSVCR100.dll", "_sprintf_l", msvcr_snprintf_ },
    { "MSVCR100.dll", "_vscprintf_l", msvcr_vscprintf_ },
    { "MSVCR100.dll", "_scprintf_l", msvcr_scprintf_ },
    { "MSVCR100.dll", "_vscwprintf_l", msvcr_vscwprintf_ },
    { "MSVCR100.dll", "_scwprintf_l", msvcr_vscwprintf_ },
    { "MSVCR100.dll", "_vswprintf_p_l", msvcr_vswprintf_c_l_ },
    { "MSVCR100.dll", "_swprintf_p_l", msvcr_snwprintf_ },
    { "MSVCR100.dll", "_vsprintf_p_l", msvcr_vsnprintf_c_l_ },
    { "MSVCR100.dll", "_sprintf_p_l", msvcr_snprintf_ },
    { "MSVCR100.dll", "_vscprintf_p_l", msvcr_vscprintf_ },
    { "MSVCR100.dll", "_vscwprintf_p_l", msvcr_vscwprintf_ },
    { "MSVCR100.dll", "_vfprintf_l", msvcr_vfprintf_ },
    { "MSVCR100.dll", "_fprintf_l", msvcr_fprintf_ },
    { "MSVCR100.dll", "_vprintf_l", msvcr_vfprintf_ },
    { "MSVCR100.dll", "_printf_l", msvcr_printf_ },
    { "MSVCR100.dll", "islower", msvcr_islower_ },
    { "MSVCR100.dll", "isupper", msvcr_isupper_ },
    { "MSVCR100.dll", "isalpha", msvcr_isalpha_ },
    { "MSVCR100.dll", "isalnum", msvcr_isalnum_ },
    { "MSVCR100.dll", "isdigit", msvcr_isdigit_ },
    { "MSVCR100.dll", "isxdigit", msvcr_isxdigit_ },
    { "MSVCR100.dll", "isspace", msvcr_isspace_ },
    { "MSVCR100.dll", "ispunct", msvcr_ispunct_ },
    { "MSVCR100.dll", "isprint", msvcr_isprint_ },
    { "MSVCR100.dll", "isgraph", msvcr_isgraph_ },
    { "MSVCR100.dll", "iscntrl", msvcr_iscntrl_ },
    { "MSVCR100.dll", "tolower", msvcr_tolower_ },
    { "MSVCR100.dll", "toupper", msvcr_toupper_ },
    { "MSVCR100.dll", "towlower", msvcr_towlower_ },
    { "MSVCR100.dll", "towupper", msvcr_towupper_ },
    { "MSVCR100.dll", "__isascii", wd_ret1 },
    { "MSVCR100.dll", "__toascii", msvcr_tolower_ },
    { "MSVCR100.dll", "localeconv", msvcr_localeconv_ },
    { "MSVCR100.dll", "setlocale", wd_what },
    { "MSVCR100.dll", "strftime", wd_ret0 },
    { "MSVCR100.dll", "wcsftime", wd_ret0 },
    { "MSVCR100.dll", "getwc", wd_ret0 },
    { "MSVCR100.dll", "putwc", wd_ret0 },
    { "MSVCR100.dll", "gets", wd_ret0 },
    { "MSVCR100.dll", "scanf", wd_ret0 },
    { "MSVCR100.dll", "scanf_s", wd_ret0 },
    { "MSVCR100.dll", "vfscanf", wd_ret0 },
    { "MSVCR100.dll", "iswblank", wd_ret0 },
    { "MSVCR100.dll", "strerror", wd_what },
    { "MSVCR100.dll", "getenv", wd_ret0 },
    { "MSVCR100.dll", "mbstowcs", wd_ret0 },
    { "MSVCR100.dll", "wcstombs", wd_ret0 },
    { "MSVCR100.dll", "strpbrk", wd_ret0 },
    { "MSVCR100.dll", "wcspbrk", wd_ret0 },
    { "MSVCR100.dll", "strspn", wd_ret0 },
    { "MSVCR100.dll", "wcsspn", wd_ret0 },
    { "MSVCR100.dll", "strcspn", wd_ret0 },
    { "MSVCR100.dll", "wcscspn", wd_ret0 },
    { "MSVCR100.dll", "strtok", wd_ret0 },
    { "MSVCR100.dll", "wcstok", wd_ret0 },
    { "MSVCR100.dll", "wcstod", wd_dbl_min },
    { "MSVCR100.dll", "wcstol", wd_ret0 },
    { "MSVCR100.dll", "wcstoul", wd_ret0 },
    { "MSVCR100.dll", "atof", wd_dbl_min },
    { "MSVCR100.dll", "atoi", wd_ret0 },
    { "MSVCR100.dll", "atol", wd_ret0 },
    { "MSVCR100.dll", "strtod", wd_dbl_min },
    { "MSVCR100.dll", "strtol", wd_ret0 },
    { "MSVCR100.dll", "strtoul", wd_ret0 },
    { "MSVCR100.dll", "rand", wd_ret0 },
    { "MSVCR100.dll", "srand", wd_ret_void },
    { "MSVCR100.dll", "div", wd_ret0 },
    { "MSVCR100.dll", "ldiv", wd_ret0 },
    { "MSVCR100.dll", "abs", wd_ret0 },
    { "MSVCR100.dll", "labs", wd_ret0 },
    { "MSVCR100.dll", "bsearch", wd_ret0 },
    { "MSVCR100.dll", "qsort", wd_ret_void },
    { "MSVCR100.dll", "signal", wd_ret0 },
    { "MSVCR100.dll", "raise", wd_ret0 },
    { "MSVCR100.dll", "abort", wd_ret_void },
    { "MSVCR100.dll", "exit", wd_ret_void },
    { "MSVCR100.dll", "_exit", wd_ret_void },
    { "MSVCR100.dll", "_cexit", wd_ret_void },
    { "MSVCR100.dll", "_c_exit", wd_ret_void },
    { "MSVCR100.dll", "atexit", wd_ret0 },
    { "MSVCR100.dll", "remove", wd_ret0 },
    { "MSVCR100.dll", "rename", wd_ret0 },
    { "MSVCR100.dll", "_HUGE", wd_ret0 },
    { "MSVCR100.dll", "_adjust_fdiv", wd_ret0 },
    { "MSVCR100.dll", "_pctype", wd_ret0 },
    { "MSVCR100.dll", "_pwctype", wd_ret0 },
    { "MSVCR100.dll", "memcpy_s", msvcr_memcpy_s_ },
    { "MSVCR100.dll", "memmove_s", msvcr_memmove_s_ },
    { "MSVCR100.dll", "wmemcpy_s", msvcr_memcpy_s_ },
    { "MSVCR100.dll", "wmemmove_s", msvcr_memmove_s_ },
    { "MSVCR100.dll", "strncpy_s", msvcr_strncpy_s_ },
    { "MSVCR100.dll", "strcat_s", msvcr_strcat_s_ },
    { "MSVCR100.dll", "_malloc_crt", wd_op_new },
    { "MSVCR100.dll", "_calloc_crt", msvcr_calloc_crt_ },
    { "MSVCR100.dll", "_realloc_crt", msvcr_realloc_crt_ },
    { "MSVCR100.dll", "_recalloc_crt", msvcr_calloc_crt_ },
    { 0 }
};

__attribute__((constructor)) static void wd_compat_init(void)
{
    w64_register_fallback(wd_compat_exports);
}
