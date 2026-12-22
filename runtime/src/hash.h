/* MD5, SHA-1 and SHA-256 for CryptoAPI's hash objects (hle_advapi.c). */
#ifndef USF_HASH_H
#define USF_HASH_H
#include <stdint.h>
#include <string.h>
typedef struct { uint32_t h[8]; uint64_t n; uint8_t buf[64]; int kind; } Hash;       /* kind: 5, 1, 256 */
static uint32_t h_rol(uint32_t x, int k) { return x << k | x >> (32 - k); }
static void h_block(Hash *s, const uint8_t *p) {
    uint32_t w[80], v[8];
    memcpy(v, s->h, 32);
    if (s->kind == 5) {
        static const uint8_t R[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
        static uint32_t K[64];
        if (!K[63]) for (int i = 0; i < 64; i++) { double x = __builtin_sin(i + 1); K[i] = (uint32_t)((x < 0 ? -x : x) * 4294967296.0); }
        memcpy(w, p, 64);
        uint32_t a = v[0], b = v[1], c = v[2], d = v[3];
        for (int i = 0; i < 64; i++) {
            uint32_t f = i < 16 ? (b & c) | (~b & d) : i < 32 ? (d & b) | (~d & c) : i < 48 ? b ^ c ^ d : c ^ (b | ~d);
            int g = i < 16 ? i : i < 32 ? (5 * i + 1) & 15 : i < 48 ? (3 * i + 5) & 15 : (7 * i) & 15;
            uint32_t t = d; d = c; c = b;
            b += h_rol(a + f + K[i] + w[g], R[(i / 16) * 4 + (i & 3)]);
            a = t;
        }
        s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
        return;
    }
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    if (s->kind == 1) {
        for (int i = 16; i < 80; i++) w[i] = h_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = v[0], b = v[1], c = v[2], d = v[3], e = v[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            static const uint32_t K[4] = {0x5A827999u, 0x6ED9EBA1u, 0x8F1BBCDCu, 0xCA62C1D6u};
            uint32_t t = h_rol(a, 5) + f + e + K[i / 20] + w[i];
            e = d; d = c; c = h_rol(b, 30); b = a; a = t;
        }
        s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
        return;
    }
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define H_ROR(x, k) h_rol(x, 32 - (k))
    for (int i = 16; i < 64; i++) {
        uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + w[i - 7] + (H_ROR(a, 7) ^ H_ROR(a, 18) ^ a >> 3) + (H_ROR(b, 17) ^ H_ROR(b, 19) ^ b >> 10);
    }
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (H_ROR(v[4], 6) ^ H_ROR(v[4], 11) ^ H_ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        uint32_t t2 = (H_ROR(v[0], 2) ^ H_ROR(v[0], 13) ^ H_ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j > 0; j--) v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int j = 0; j < 8; j++) s->h[j] += v[j];
}
static void hash_init(Hash *s, int kind) {
    static const uint32_t a[8] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0, 0, 0, 0};
    static const uint32_t b[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memset(s, 0, sizeof *s);
    s->kind = kind;
    memcpy(s->h, kind == 256 ? b : a, 32);
}
static void hash_add(Hash *s, const uint8_t *p, uint32_t n) {
    while (n) {
        uint32_t at = (uint32_t)(s->n & 63), k = 64 - at < n ? 64 - at : n;
        memcpy(s->buf + at, p, k);
        s->n += k; p += k; n -= k;
        if (!(s->n & 63)) h_block(s, s->buf);
    }
}
static uint32_t hash_end(const Hash *from, uint8_t out[32]) {
    Hash s = *from;
    uint64_t bits = s.n * 8;
    uint8_t one = 0x80, zero = 0, len[8];
    hash_add(&s, &one, 1);
    while ((s.n & 63) != 56) hash_add(&s, &zero, 1);
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (s.kind == 5 ? 8 * i : 56 - 8 * i));
    hash_add(&s, len, 8);
    uint32_t n = s.kind == 5 ? 16 : s.kind == 1 ? 20 : 32;
    for (uint32_t i = 0; i < n; i++) out[i] = (uint8_t)(s.h[i / 4] >> (s.kind == 5 ? 8 * (i & 3) : 24 - 8 * (i & 3)));
    return n;
}
#endif
