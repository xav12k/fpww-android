/* Shared part of the differential test: image loading, seeded guest memory, result printing and the
 * fork-per-sample loop. See common.h for the memory layout. Reads `<func hex> <seed hex>` lines on stdin and prints
 * one result line per sample on stdout:
 *   <func> <seed> <ok|crash|timeout> eax ecx edx ebx esp ebp esi edi top st0 xmmhash memhash
 * What it does not do: decide what matches (difftest.py) or know how to run code (oracle32.c / lifted64.c).
 */
#include "common.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

uint8_t *g_base;
static uint32_t g_data_lo, g_data_hi;          /* the writable .data section, hashed after each run */
static uint8_t *g_data_init;                   /* its content right after loading */

static uint64_t rng_state;
static uint64_t rnd(void) {                    /* splitmix64: identical on both sides */
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

int load_image(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc(n);
    if (fread(file, 1, n, f) != (size_t)n) return -1;
    fclose(f);
    uint32_t pe = rd32(file + 0x3C);
    uint32_t nsec = file[pe + 6] | file[pe + 7] << 8;
    uint32_t opt = pe + 24, optsize = file[pe + 20] | file[pe + 21] << 8;
    uint32_t size_image = rd32(file + opt + 56);
    if (platform_map(G_IMAGE, size_image) || platform_map(G_SCRATCH, REGION) || platform_map(G_STACK, REGION) ||
        platform_map(G_TEB, 0x1000) || platform_map(G_TRAP, 0x1000))
        return -2;
    memcpy(G(G_IMAGE), file, 0x1000);
    for (uint32_t i = 0; i < nsec; i++) {
        const uint8_t *s = file + opt + optsize + 40 * i;
        uint32_t vsize = rd32(s + 8), va = rd32(s + 12), raw = rd32(s + 16), off = rd32(s + 20);
        memcpy(G(G_IMAGE + va), file + off, raw < vsize ? raw : vsize);
        if (!memcmp(s, ".data", 6)) { g_data_lo = G_IMAGE + va; g_data_hi = G_IMAGE + va + vsize; }
    }
    /* every import slot points into the trap page */
    uint32_t imp = rd32(file + opt + 104);
    for (uint32_t d = G_IMAGE + imp; rd32(G(d + 12)); d += 20) {
        for (uint32_t t = G_IMAGE + rd32(G(d + 16)); rd32(G(t)); t += 4) {
            uint32_t v = G_TRAP + 0x10;
            memcpy(G(t), &v, 4);
        }
    }
    memset(G(G_TRAP), 0xCC, 0x1000);
    g_data_init = malloc(g_data_hi - g_data_lo);
    memcpy(g_data_init, G(g_data_lo), g_data_hi - g_data_lo);
    free(file);
    return 0;
}

static uint32_t value(void) {
    uint64_t r = rnd();
    switch (r & 7) {
    case 0: case 1: case 2: case 3:                     /* pointer into scratch, 4-aligned, away from the ends */
        return G_SCRATCH + 0x1000 + (uint32_t)((r >> 8) % (REGION - 0x2000)) / 4 * 4;
    case 4: return (uint32_t)(r >> 32) & 0xFF;          /* small integer */
    case 5: {                                           /* a float in a sane range */
        float f = (float)((int32_t)(r >> 32) % 100000) / 100.0f;
        uint32_t u; memcpy(&u, &f, 4); return u;
    }
    case 6: return 0;
    default: return (uint32_t)(r >> 32);
    }
}

void build_sample(uint64_t seed, GuestIn *in) {
    rng_state = seed;
    for (uint32_t a = 0; a < REGION; a += 4) { uint32_t v = value(); memcpy(G(G_SCRATCH + a), &v, 4); }
    for (uint32_t a = 0; a < REGION; a += 4) { uint32_t v = value(); memcpy(G(G_STACK + a), &v, 4); }
    memcpy(G(g_data_lo), g_data_init, g_data_hi - g_data_lo);
    memset(G(G_TEB), 0, 0x1000);
    uint32_t teb[] = {0xFFFFFFFFu, G_STACK + REGION, G_STACK, 0, 0, 0, G_TEB};
    memcpy(G(G_TEB), teb, sizeof teb);
    uint32_t tls = G_SCRATCH + 0x800, peb = G_SCRATCH + 0x400;
    memcpy(G(G_TEB + 0x2C), &tls, 4);
    memcpy(G(G_TEB + 0x30), &peb, 4);
    for (int i = 0; i < 8; i++) in->r[i] = value();
    in->r[4] = G_ESP;
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 4; k++) in->xmm[i][k] = value();
}

static uint64_t fnv(uint64_t h, const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

void print_result(uint32_t target, uint64_t seed, const char *status, const GuestOut *o) {
    if (!o) { printf("%08x %016llx %s\n", target, (unsigned long long)seed, status); return; }
    uint32_t zero = 0;
    memcpy(G(RET_SLOT), &zero, 4);
    const char *dump = getenv("DIFFTEST_DUMP");          /* a directory: write the regions to compare them byte by byte */
    if (dump) {
        char path[512];
        const uint32_t lo[3] = {G_SCRATCH, G_STACK, g_data_lo}, n[3] = {REGION, REGION, g_data_hi - g_data_lo};
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof path, "%s/%08x.bin", dump, lo[i]);
            FILE *f = fopen(path, "wb");
            if (f) { fwrite(G(lo[i]), 1, n[i], f); fclose(f); }
        }
    }
    uint64_t mh = fnv(0xCBF29CE484222325ull, G(G_SCRATCH), REGION);
    mh = fnv(mh, G(G_STACK), REGION);
    mh = fnv(mh, G(g_data_lo), g_data_hi - g_data_lo);
    uint64_t xh = fnv(0xCBF29CE484222325ull, (const uint8_t *)o->xmm, sizeof o->xmm);
    printf("%08x %016llx %s", target, (unsigned long long)seed, status);
    for (int i = 0; i < 8; i++) printf(" %08x", o->r[i]);
    printf(" %u %016llx %016llx %016llx\n", o->top, (unsigned long long)(o->top ? o->st0 : 0),
           (unsigned long long)xh, (unsigned long long)mh);
}

int difftest_main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <SSFIV.exe> < samples\n", argv[0]); return 2; }
    int e = load_image(argv[1]);
    if (e) { fprintf(stderr, "image load failed (%d)\n", e); return 1; }
    platform_init();
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        unsigned target;
        unsigned long long seed;
        if (sscanf(line, "%x %llx", &target, &seed) != 2) continue;
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            alarm(2);
            GuestIn in;
            GuestOut out;
            memset(&out, 0, sizeof out);
            build_sample(seed, &in);
            platform_run(target, &in, &out);
            print_result(target, seed, "ok", &out);
            fflush(stdout);
            _exit(0);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0))
            print_result(target, seed, WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM ? "timeout" :
                         WIFEXITED(st) && WEXITSTATUS(st) == 6 ? "outside" : "crash", NULL);
        fflush(stdout);
    }
    return 0;
}
