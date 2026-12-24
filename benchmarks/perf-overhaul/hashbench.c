/*
 * Integer/string key hash-cost mirror: std SipHash-1-3 (current) vs foldhash
 * (hashbrown default), for the LRU caches in crates/json-ui/src/lru.rs, the
 * particle bookkeeping/atlas/interner maps in crates/particles, and similar
 * small integer-keyed tables.
 *
 * Tables are open addressing with linear probing, identical capacity and load
 * for both hashers, so the difference measured is the hash function itself.
 * std's Hash for integers feeds little-endian bytes through SipHash-1-3
 * (write_u32/write_u64) and for &str feeds the bytes plus a 0xff terminator;
 * foldhash folds 8-byte chunks through a widening multiply. Absolute ns will
 * differ from the Rust binaries (no SIMD group probing), ratios are the signal.
 *
 * Build: cc -O3 -std=c11 -Wall -Wextra -o hashbench hashbench.c
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void *xmalloc(size_t n) { void *p = malloc(n ? n : 8); if (!p) { fprintf(stderr, "oom\n"); exit(1); } return p; }

/* ---- SipHash-1-3 (std RandomState default) ---- */
#define ROTL(x, b) (((x) << (b)) | ((x) >> (64 - (b))))
#define SIPROUND(v0, v1, v2, v3)                                     \
    do {                                                             \
        v0 += v1; v1 = ROTL(v1, 13); v1 ^= v0; v0 = ROTL(v0, 32);    \
        v2 += v3; v3 = ROTL(v3, 16); v3 ^= v2;                       \
        v0 += v3; v3 = ROTL(v3, 21); v3 ^= v0;                       \
        v2 += v1; v1 = ROTL(v1, 17); v1 ^= v2; v2 = ROTL(v2, 32);    \
    } while (0)
static uint64_t siphash13(const uint8_t *in, size_t len, uint64_t k0, uint64_t k1) {
    uint64_t v0 = 0x736f6d6570736575ULL ^ k0, v1 = 0x646f72616e646f6dULL ^ k1;
    uint64_t v2 = 0x6c7967656e657261ULL ^ k0, v3 = 0x7465646279746573ULL ^ k1;
    size_t nblocks = len / 8;
    for (size_t i = 0; i < nblocks; i++) {
        uint64_t m; memcpy(&m, in + i * 8, 8);
        v3 ^= m; SIPROUND(v0, v1, v2, v3); v0 ^= m;
    }
    uint64_t b = (uint64_t)len << 56;
    const uint8_t *tail = in + nblocks * 8;
    for (size_t i = 0; i < len % 8; i++) b |= (uint64_t)tail[i] << (8 * i);
    v3 ^= b; SIPROUND(v0, v1, v2, v3); v0 ^= b;
    v2 ^= 0xff;
    SIPROUND(v0, v1, v2, v3); SIPROUND(v0, v1, v2, v3); SIPROUND(v0, v1, v2, v3);
    return v0 ^ v1 ^ v2 ^ v3;
}
static uint64_t g_k0 = 0x0706050403020100ULL, g_k1 = 0x0f0e0d0c0b0a0908ULL;

/* ---- foldhash (hashbrown default), approximate integer/string paths ---- */
static uint64_t foldmult(uint64_t lhs, uint64_t rhs) {
    __uint128_t r = (__uint128_t)lhs * rhs;
    return (uint64_t)(r >> 64) ^ (uint64_t)r;
}
#define FOLD_SEED 0x243f6a8885a308d3ULL
#define FOLD_P 0x9e3779b97f4a7c15ULL
static uint64_t fold_u64(uint64_t key) { return foldmult(FOLD_SEED ^ key, FOLD_P); }
static uint64_t fold_str(const uint8_t *s, size_t len) {
    uint64_t acc = foldmult(FOLD_SEED ^ (uint64_t)len, FOLD_P);
    size_t i = 0;
    while (i + 8 <= len) {
        uint64_t chunk; memcpy(&chunk, s + i, 8);
        acc = foldmult(acc ^ chunk, FOLD_P);
        i += 8;
    }
    uint64_t tail = 0;
    for (size_t j = i; j < len; j++) tail |= (uint64_t)s[j] << (8 * (j - i));
    return foldmult(acc ^ tail, FOLD_P);
}

/* ---- key hashing per kind/hasher ---- */
enum { K_U32, K_U64, K_TUPLE, K_STR };
typedef struct { uint64_t a, b; const char *s; } Key;
static uint64_t hash_key(int kind, int fold, const Key *k) {
    uint8_t buf[16];
    if (kind == K_U32) {
        uint32_t v = (uint32_t)k->a;
        if (fold) return fold_u64(v);
        memcpy(buf, &v, 4);
        return siphash13(buf, 4, g_k0, g_k1);
    }
    if (kind == K_U64) {
        if (fold) return fold_u64(k->a);
        memcpy(buf, &k->a, 8);
        return siphash13(buf, 8, g_k0, g_k1);
    }
    if (kind == K_TUPLE) {
        if (fold) return foldmult(fold_u64(k->a), fold_u64(k->b) ^ FOLD_P);
        memcpy(buf, &k->a, 8); memcpy(buf + 8, &k->b, 8);
        return siphash13(buf, 16, g_k0, g_k1);
    }
    /* K_STR: std Hash for str = bytes + 0xff terminator */
    size_t len = strlen(k->s);
    if (fold) return fold_str((const uint8_t *)k->s, len);
    uint8_t *tmp = xmalloc(len + 1);
    memcpy(tmp, k->s, len); tmp[len] = 0xff;
    uint64_t h = siphash13(tmp, len + 1, g_k0, g_k1);
    free(tmp);
    return h;
}
static int key_eq(int kind, const Key *x, const Key *y) {
    switch (kind) {
        case K_U32: return (uint32_t)x->a == (uint32_t)y->a;
        case K_U64: return x->a == y->a;
        case K_TUPLE: return x->a == y->a && x->b == y->b;
        default: return strcmp(x->s, y->s) == 0;
    }
}

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e9 + ts.tv_nsec;
}
static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
static uint64_t g_rng;
static uint64_t rnd64(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

static const char *const IDENTIFIERS[] = {
    "minecraft:basic_flame_particle", "minecraft:basic_smoke_particle",
    "minecraft:enchanting_table_particle", "minecraft:endrod_particle",
    "minecraft:falling_dust_particle", "minecraft:mob_block_particle",
    "minecraft:note_particle", "minecraft:portal_particle",
    "minecraft:heart_particle", "minecraft:villager_happy",
    "minecraft:campfire_smoke_particle", "minecraft:dragon_breath_lingering",
    "minecraft:soul_fire_flame_particle", "minecraft:mycelium_particle",
    "minecraft:sonic_boom_particle", "minecraft:electric_spark_particle",
    "variable.particle_age", "variable.particle_lifetime", "v.particle_random_1",
    "v.particle_random_2", "v.particle_random_3", "v.particle_random_4",
    "query.life_time", "query.delta_time", "math.random(0,1)", "math.sin(query.life_time)",
};

static void run_case(const char *name, int kind, size_t n_entries, size_t cap_pow2) {
    size_t cap = cap_pow2;
    Key *keys = xmalloc(n_entries * sizeof(Key));
    g_rng = 0x5eed1234;
    for (size_t i = 0; i < n_entries; i++) {
        switch (kind) {
            case K_U32: keys[i].a = (uint64_t)(uint32_t)(i * 2654435761u + 97); break;
            case K_U64: keys[i].a = (uint64_t)i * 0x9e3779b97f4a7c15ULL ^ 0x51ab3d9; break;
            case K_TUPLE: keys[i].a = 0x100000 + (uint64_t)i * 256; keys[i].b = (uint64_t)(i / 7 + 1); break;
            default: keys[i].s = IDENTIFIERS[i % (sizeof(IDENTIFIERS) / sizeof(IDENTIFIERS[0]))]; break;
        }
    }
    size_t n = (kind == K_STR) ? (sizeof(IDENTIFIERS) / sizeof(IDENTIFIERS[0])) : n_entries;
    /* probe sequence: random entry indices */
    const size_t NPROBE = 400000;
    uint32_t *probes = xmalloc(NPROBE * 4);
    for (size_t i = 0; i < NPROBE; i++) probes[i] = (uint32_t)(rnd64() % n);

    double med[2] = {0, 0};
    for (int fold = 0; fold < 2; fold++) {
        Key *slots = xmalloc(cap * sizeof(Key));
        uint8_t *occ = calloc(cap, 1);
        size_t mask = cap - 1;
        for (size_t i = 0; i < n; i++) {
            size_t h = hash_key(kind, fold, &keys[i]) & mask;
            while (occ[h]) h = (h + 1) & mask;
            occ[h] = 1; slots[h] = keys[i];
        }
        double rounds[64];
        volatile uint64_t sink = 0;
        for (int round = 0; round < 11; round++) {
            double t0 = now_ns();
            uint64_t acc = 0;
            for (size_t i = 0; i < NPROBE; i++) {
                const Key *k = &keys[probes[i]];
                size_t h = hash_key(kind, fold, k) & mask;
                while (occ[h] && !key_eq(kind, &slots[h], k)) h = (h + 1) & mask;
                acc += h + 1;
            }
            double t1 = now_ns();
            rounds[round] = (t1 - t0) / NPROBE;
            sink += acc;
        }
        qsort(rounds, 11, sizeof(double), cmp_double);
        med[fold] = rounds[5];
        (void)sink;
        free(slots); free(occ);
    }
    printf("%-28s sip=%7.1f ns/get  fold=%7.1f ns/get  speedup=%.2fx\n",
           name, med[0], med[1], med[0] / med[1]);
    free(keys); free(probes);
}

int main(void) {
    printf("hash-cost mirror: std SipHash-1-3 vs foldhash (hit lookups)\n");
    run_case("u32 key, 4096 entries", K_U32, 4096, 8192);
    run_case("u64 key, 4096 entries", K_U64, 4096, 8192);
    run_case("(usize,u64) tuple, 4096", K_TUPLE, 4096, 8192);
    run_case("identifier str, 26 entries", K_STR, 26, 64);
    /* a larger string table: reuse identifiers with numeric suffixes is\n       approximated by repeating the tuple case scale via u64-derived keys */
    run_case("u64 key, 64 entries", K_U64, 64, 128);
    return 0;
}
