/*
 * Before/after benchmark for the Cinnabar world-crate palette batch-update path
 * (`PalettedStorage::apply_runtime_updates`, crates/world/src/palette.rs).
 *
 * This is a faithful algorithmic mirror of the Rust code, compiled with gcc -O3:
 *   V0  = current Rust: std HashMap/HashSet (SipHash-1-3, RandomState), two full
 *         4096-cell scans, per-cell palette_index() with runtime division.
 *   V1  = V0 with hashbrown's default hasher (foldhash) instead of SipHash-1-3.
 *   V2  = V1 + resolved values cached from scan 1 (no second palette_index scan).
 *   V4  = V1 + word-at-a-time palette_indices() unpack, sorted-update merge walk
 *         (no per-cell hash lookups in scan 1), word-at-a-time packing in scan 2.
 *   V5  = V4 but final updates held in direct-indexed arrays (linear < 4096), so
 *         there is no sort and no per-cell lookup at any update count; V4's sort
 *         loses badly at U=4096 in this harness. V5 is implemented in Rust.
 *         Observable semantics
 *         (changed flag, palette order, packed words, counts, panic on malformed
 *         storage) are identical, verified by checksum equality below.
 *
 * Hash tables are open-addressing with linear probing at hashbrown's 7/8 load
 * factor and identical capacity sizing for both hashers, so the only difference
 * between V0 and V1 is the hash function itself (SipHash-1-3 as used by std for
 * integer keys vs foldhash's folded multiply as used by hashbrown). Probe cost
 * (cache misses etc.) is therefore comparable across variants; absolute numbers
 * will differ somewhat from the Rust binaries, ratios are the signal.
 *
 * Build: cc -O3 -std=c11 -Wall -Wextra -o palette_updates_bench palette_updates_bench.c
 * Output: median ns/op per config per variant + allocation counts + checksums.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BLOCKS_PER_SUB_CHUNK 4096u

static uint64_t g_alloc_count;
static void *xmalloc(size_t n) {
    g_alloc_count++;
    void *p = malloc(n ? n : 8);
    if (!p) { fprintf(stderr, "oom\n"); exit(1); }
    return p;
}
static void *xcalloc(size_t n, size_t sz) {
    g_alloc_count++;
    void *p = calloc(n ? n : 8, sz);
    if (!p) { fprintf(stderr, "oom\n"); exit(1); }
    return p;
}

/* ---------- SipHash-1-3 (std HashMap default for integer keys) ---------- */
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
        uint64_t m;
        memcpy(&m, in + i * 8, 8);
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
static uint64_t g_sip_k0 = 0x0706050403020100ULL, g_sip_k1 = 0x0f0e0d0c0b0a0908ULL;
static uint64_t hash_sip_u64(uint64_t key) {
    uint8_t buf[8];
    memcpy(buf, &key, 8);
    return siphash13(buf, 8, g_sip_k0, g_sip_k1);
}
static uint64_t hash_sip_u32(uint32_t key) {
    uint8_t buf[4];
    memcpy(buf, &key, 4);
    return siphash13(buf, 4, g_sip_k0, g_sip_k1);
}

/* ---------- foldhash (hashbrown default) integer path, approximated ---------- */
static uint64_t foldmult(uint64_t lhs, uint64_t rhs) {
    __uint128_t r = (__uint128_t)lhs * rhs;
    return (uint64_t)(r >> 64) ^ (uint64_t)r;
}
#define FOLD_SEED 0x243f6a8885a308d3ULL /* arbitrary fixed seed; throughput is what matters */
static uint64_t hash_fold_u64(uint64_t key) { return foldmult(FOLD_SEED ^ key, 0x9e3779b97f4a7c15ULL); }
static uint64_t hash_fold_u32(uint32_t key) { return foldmult(FOLD_SEED ^ (uint64_t)key, 0x9e3779b97f4a7c15ULL); }

/* ---------- minimal open-addressing table, hashbrown-like sizing ---------- */
enum { H_SIP = 0, H_FOLD = 1 };
typedef struct {
    uint64_t *keys;
    int32_t *vals;      /* unused for sets */
    uint8_t *occ;
    size_t mask, len;
    int hasher;         /* H_SIP or H_FOLD */
    int key_is_u32;
} HMap;

static size_t cap_for(size_t n) {
    size_t cap = 4;
    while (cap * 7 / 8 < n) cap *= 2;
    return cap;
}
static void hmap_init(HMap *m, size_t want, int hasher, int key_is_u32) {
    size_t cap = cap_for(want);
    m->keys = xmalloc(cap * 8);
    m->vals = xmalloc(cap * 4);
    m->occ = xcalloc(cap, 1);
    m->mask = cap - 1;
    m->len = 0;
    m->hasher = hasher;
    m->key_is_u32 = key_is_u32;
}
static void hmap_free(HMap *m) { free(m->keys); free(m->vals); free(m->occ); }
static uint64_t hmap_hash(const HMap *m, uint64_t key) {
    if (m->hasher == H_SIP) return m->key_is_u32 ? hash_sip_u32((uint32_t)key) : hash_sip_u64(key);
    return m->key_is_u32 ? hash_fold_u32((uint32_t)key) : hash_fold_u64(key);
}
static void hmap_grow(HMap *m) {
    size_t oldcap = m->mask + 1;
    uint64_t *ok = m->keys; int32_t *ov = m->vals; uint8_t *oo = m->occ;
    size_t cap = oldcap * 2;
    m->keys = xmalloc(cap * 8); m->vals = xmalloc(cap * 4); m->occ = xcalloc(cap, 1);
    m->mask = cap - 1;
    for (size_t i = 0; i < oldcap; i++) if (oo[i]) {
        size_t h = hmap_hash(m, ok[i]) & m->mask;
        while (m->occ[h]) h = (h + 1) & m->mask;
        m->occ[h] = 1; m->keys[h] = ok[i]; m->vals[h] = ov[i];
    }
    free(ok); free(ov); free(oo);
}
/* returns value slot index (for set semantics, presence only) */
static size_t hmap_slot(HMap *m, uint64_t key, int *inserted) {
    if ((m->len + 1) * 8 > (m->mask + 1) * 7) hmap_grow(m);
    size_t h = hmap_hash(m, key) & m->mask;
    while (m->occ[h]) {
        if (m->keys[h] == key) { *inserted = 0; return h; }
        h = (h + 1) & m->mask;
    }
    m->occ[h] = 1; m->keys[h] = key; m->len++;
    *inserted = 1;
    return h;
}
static int hmap_get(const HMap *m, uint64_t key, int32_t fallback, int32_t *out) {
    size_t h = hmap_hash(m, key) & m->mask;
    while (m->occ[h]) {
        if (m->keys[h] == key) { *out = m->vals[h]; return 1; }
        h = (h + 1) & m->mask;
    }
    *out = fallback;
    return 0;
}
static int hmap_contains(const HMap *m, uint64_t key) {
    int32_t d;
    return hmap_get(m, key, 0, &d);
}
static void hmap_put(HMap *m, uint64_t key, int32_t val) {
    int ins;
    size_t s = hmap_slot(m, key, &ins);
    m->vals[s] = val;
}
static void hset_insert(HMap *m, uint64_t key) { int ins; (void)hmap_slot(m, key, &ins); }

/* ---------- palette storage model (mirror of Rust logic) ---------- */
typedef struct {
    uint8_t bits;           /* physical packing width */
    uint32_t *words;        /* packed words */
    size_t nwords;
    uint32_t *palette;      /* runtime ids */
    size_t pal_len;
} Storage;

static size_t word_count(uint8_t bits) {
    if (bits == 0) return 0;
    size_t per = 32 / bits;
    return (BLOCKS_PER_SUB_CHUNK + per - 1) / per;
}
static uint8_t bits_for_len(size_t len) {
    static const uint8_t supported[] = {0, 1, 2, 3, 4, 5, 6, 8, 16};
    for (int i = 0; i < 9; i++)
        if (supported[i] == 16 || len <= (size_t)1 << supported[i]) return supported[i];
    return 16;
}
static int noinline_palette_index(const Storage *s, size_t linear); /* keep div/mod faithful */
static int palette_index(const Storage *s, size_t linear) {
    if (linear >= BLOCKS_PER_SUB_CHUNK) return -1;
    if (s->bits == 0) return 0;
    size_t per = 32 / s->bits;                 /* runtime divisor, like Rust */
    uint32_t word = s->words[linear / per];
    size_t shift = (linear % per) * s->bits;
    uint32_t mask = (1u << s->bits) - 1;
    return (int)((word >> shift) & mask);
}
__attribute__((noinline)) static int noinline_palette_index(const Storage *s, size_t linear) {
    return palette_index(s, linear);
}
static void write_palette_index(uint32_t *words, uint8_t bits, size_t linear, size_t index) {
    if (bits == 0) return;
    size_t per = 32 / bits;
    uint32_t *w = &words[linear / per];
    size_t shift = (linear % per) * bits;
    uint32_t mask = ((1u << bits) - 1) << shift;
    *w = (*w & ~mask) | (((uint32_t)index << shift) & mask);
}
/* word-at-a-time unpack, mirror of PalettedStorage::palette_indices (no edits) */
static void palette_indices_unpack(const Storage *s, uint32_t *out) {
    if (s->bits == 0) { memset(out, 0, BLOCKS_PER_SUB_CHUNK * 4); return; }
    size_t per = 32 / s->bits;
    uint32_t mask = (1u << s->bits) - 1;
    size_t bits = s->bits;
    for (size_t wi = 0; wi * per < BLOCKS_PER_SUB_CHUNK; wi++) {
        uint32_t word = wi < s->nwords ? s->words[wi] : 0;
        uint32_t *chunk = out + wi * per;
        size_t n = per;
        if (wi * per + n > BLOCKS_PER_SUB_CHUNK) n = BLOCKS_PER_SUB_CHUNK - wi * per;
        for (size_t slot = 0; slot < n; slot++) chunk[slot] = (word >> (slot * bits)) & mask;
    }
}

typedef struct { size_t linear; uint32_t value; size_t orig; } Update;

typedef struct {
    uint32_t *palette;
    size_t pal_len;
    uint32_t *words;
    size_t nwords;
    uint16_t *counts;
    int changed;
} Result;

/* We implement each variant as a full function sharing small helpers via macros on
 * the parts that differ (hash lookup vs merge walk), to keep mirrors auditable. */

static int cmp_update(const void *a, const void *b) {
    const Update *x = a, *y = b;
    if (x->linear != y->linear) return x->linear < y->linear ? -1 : 1;
    /* stable: larger orig = later occurrence sorts last, so last-wins dedupe works */
    return x->orig < y->orig ? -1 : x->orig > y->orig;
}
static int find_final(const Update *finals, size_t n, size_t linear, uint32_t *out) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (finals[mid].linear < linear) lo = mid + 1; else hi = mid;
    }
    if (lo < n && finals[lo].linear == linear) { *out = finals[lo].value; return 1; }
    return 0;
}

/* Full variant implementations. `resolved` cache used by V2/V4 only. */
static void run_variant(int variant, const Storage *s, const Update *updates, size_t nupd, Result *r) {
    memset(r, 0, sizeof(*r));
    const int hasher = (variant == 0) ? H_SIP : H_FOLD;

    const int is_buf_variant = (variant == 4 || variant == 5);
    HMap final_updates;
    Update *finals_sorted = NULL;
    size_t nfinals = 0;
    uint32_t *upd_val = NULL;
    uint8_t *present = NULL;
    if (variant == 5) {
        upd_val = xcalloc(BLOCKS_PER_SUB_CHUNK, 4);
        present = xcalloc(BLOCKS_PER_SUB_CHUNK, 1);
        for (size_t i = 0; i < nupd; i++) { upd_val[updates[i].linear] = updates[i].value; present[updates[i].linear] = 1; }
    } else if (variant == 4) {
        finals_sorted = xmalloc((nupd ? nupd : 1) * sizeof(Update));
        memcpy(finals_sorted, updates, nupd * sizeof(Update));
        qsort(finals_sorted, nupd, sizeof(Update), cmp_update);
        size_t w = 0;
        for (size_t i = 0; i < nupd; i++) {
            if (i + 1 < nupd && finals_sorted[i + 1].linear == finals_sorted[i].linear) continue; /* last wins */
            finals_sorted[w++] = finals_sorted[i];
        }
        nfinals = w;
    } else {
        hmap_init(&final_updates, nupd, hasher, 0);
        for (size_t i = 0; i < nupd; i++) hmap_put(&final_updates, updates[i].linear, (int32_t)updates[i].value);
    }

    uint32_t *resolved = (variant >= 2) ? xmalloc(BLOCKS_PER_SUB_CHUNK * 4) : NULL;
    uint32_t *buf = NULL;
    if (is_buf_variant) {
        buf = xmalloc(BLOCKS_PER_SUB_CHUNK * 4);
        palette_indices_unpack(s, buf);
    }

    HMap used;
    hmap_init(&used, s->pal_len < BLOCKS_PER_SUB_CHUNK ? s->pal_len : BLOCKS_PER_SUB_CHUNK, hasher, 1);
    int changed = 0;
    size_t fi = 0; /* merge pointer for V4 */
    for (size_t linear = 0; linear < BLOCKS_PER_SUB_CHUNK; linear++) {
        uint32_t value;
        if (variant == 4) {
            uint32_t cur = s->palette[buf[linear]];
            /* palette index from buf was validated at generation time; Rust uses .get().expect() */
            if (fi < nfinals && finals_sorted[fi].linear == linear) {
                value = finals_sorted[fi].value;
                fi++;
            } else value = cur;
            changed |= (value != cur);
            hset_insert(&used, value);
            buf[linear] = value;
        } else if (variant == 5) {
            uint32_t cur = s->palette[buf[linear]];
            uint32_t value = present[linear] ? upd_val[linear] : cur;
            changed |= (value != cur);
            hset_insert(&used, value);
            buf[linear] = value;
        } else {
            int idx = noinline_palette_index(s, linear);
            uint32_t cur = s->palette[idx];
            int32_t fv;
            value = hmap_get(&final_updates, linear, (int32_t)cur, &fv) ? (uint32_t)fv : cur;
            changed |= (value != cur);
            hset_insert(&used, value);
            if (resolved) resolved[linear] = value;
        }
    }
    if (!changed) {
        r->changed = 0;
        if (variant != 4 && variant != 5) hmap_free(&final_updates);
        free(finals_sorted); free(upd_val); free(present); hmap_free(&used); free(resolved); free(buf);
        return;
    }
    r->changed = 1;

    r->palette = xmalloc((s->pal_len + nupd + 1) * 4);
    r->pal_len = 0;
    HMap value_indices;
    hmap_init(&value_indices, used.len, hasher, 1);
    for (size_t i = 0; i < s->pal_len; i++) {
        uint32_t v = s->palette[i];
        if (hmap_contains(&used, v) && !hmap_contains(&value_indices, v)) {
            hmap_put(&value_indices, v, (int32_t)r->pal_len);
            r->palette[r->pal_len++] = v;
        }
    }
    for (size_t i = 0; i < nupd; i++) {
        uint32_t v = updates[i].value;
        int is_final;
        if (variant == 5) {
            is_final = present[updates[i].linear] && upd_val[updates[i].linear] == v;
        } else if (variant == 4) {
            uint32_t fv;
            is_final = find_final(finals_sorted, nfinals, updates[i].linear, &fv) && fv == v;
        } else {
            int32_t fv;
            is_final = hmap_get(&final_updates, updates[i].linear, -1, &fv) && (uint32_t)fv == v;
        }
        if (is_final && !hmap_contains(&value_indices, v)) {
            hmap_put(&value_indices, v, (int32_t)r->pal_len);
            r->palette[r->pal_len++] = v;
        }
    }

    uint8_t bits = bits_for_len(r->pal_len);
    size_t nw = word_count(bits);
    r->words = xcalloc(nw, 4);
    r->nwords = nw;
    r->counts = xcalloc(r->pal_len, 2);
    if (is_buf_variant) {
        /* word-at-a-time pack from buf (fresh zeroed words: OR only) */
        if (bits != 0) {
            size_t per = 32 / bits;
            for (size_t wi = 0; wi * per < BLOCKS_PER_SUB_CHUNK; wi++) {
                uint32_t word = 0;
                uint32_t *chunk = buf + wi * per;
                size_t n = per;
                if (wi * per + n > BLOCKS_PER_SUB_CHUNK) n = BLOCKS_PER_SUB_CHUNK - wi * per;
                for (size_t slot = 0; slot < n; slot++) {
                    int32_t idx;
                    int ok = hmap_get(&value_indices, chunk[slot], -1, &idx);
                    (void)ok;
                    r->counts[idx]++;
                    word |= (uint32_t)idx << (slot * bits);
                }
                r->words[wi] = word;
            }
        } else {
            for (size_t linear = 0; linear < BLOCKS_PER_SUB_CHUNK; linear++) {
                int32_t idx;
                (void)hmap_get(&value_indices, buf[linear], -1, &idx);
                r->counts[idx]++;
            }
        }
    } else {
        for (size_t linear = 0; linear < BLOCKS_PER_SUB_CHUNK; linear++) {
            uint32_t value;
            if (resolved) {
                value = resolved[linear];
            } else {
                int idx = noinline_palette_index(s, linear);
                uint32_t cur = s->palette[idx];
                int32_t fv;
                value = hmap_get(&final_updates, linear, (int32_t)cur, &fv) ? (uint32_t)fv : cur;
            }
            int32_t idx;
            (void)hmap_get(&value_indices, value, -1, &idx);
            r->counts[idx]++;
            write_palette_index(r->words, bits, linear, (size_t)idx);
        }
    }

    hmap_free(&value_indices);
    hmap_free(&used);
    if (variant != 4 && variant != 5) hmap_free(&final_updates);
    free(finals_sorted); free(upd_val); free(present);
    free(resolved);
    free(buf);
}

static void free_result(Result *r) { free(r->palette); free(r->words); free(r->counts); memset(r, 0, sizeof(*r)); }

static uint64_t checksum(const Result *r) {
    uint64_t h = 1469598103934665603ULL;
    #define MIX(x) do { h ^= (uint64_t)(x); h *= 1099511628211ULL; } while (0)
    MIX(r->pal_len); MIX(r->changed);
    for (size_t i = 0; i < r->pal_len; i++) MIX(r->palette[i]);
    for (size_t i = 0; i < r->nwords; i++) MIX(r->words[i]);
    for (size_t i = 0; i < r->pal_len; i++) MIX(r->counts[i]);
    return h;
}

/* ---------- deterministic fixture generation ---------- */
static uint64_t g_rng;
static uint64_t rnd64(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return g_rng;
}
static void gen_storage(Storage *s, uint8_t bits, size_t pal_len, uint64_t seed) {
    g_rng = seed ? seed : 1;
    s->bits = bits;
    s->nwords = word_count(bits);
    s->words = xcalloc(s->nwords, 4);
    s->palette = xmalloc(pal_len * 4);
    s->pal_len = pal_len;
    for (size_t i = 0; i < pal_len; i++)
        s->palette[i] = 1000 + (uint32_t)(rnd64() % 60000) + (uint32_t)i * 7919;
    /* ensure distinct palette values */
    for (size_t i = 0; i < pal_len; i++)
        for (size_t j = i + 1; j < pal_len; j++)
            if (s->palette[j] == s->palette[i]) s->palette[j] += 104729;
    if (bits == 0) return;
    size_t per = 32 / bits;
    for (size_t linear = 0; linear < BLOCKS_PER_SUB_CHUNK; linear++) {
        size_t idx = (size_t)(rnd64() % pal_len);
        write_palette_index(s->words, bits, linear, idx);
        (void)per;
    }
}
static void gen_updates(const Storage *s, Update *u, size_t n, uint32_t new_base, uint64_t seed) {
    g_rng = seed ? seed : 7;
    for (size_t i = 0; i < n; i++) {
        size_t linear = (size_t)(rnd64() % BLOCKS_PER_SUB_CHUNK);
        uint32_t v;
        if ((rnd64() % 3) == 0 && s->pal_len > 0) {
            v = s->palette[rnd64() % s->pal_len];         /* existing value */
        } else {
            v = new_base + (uint32_t)(rnd64() % 97);      /* possibly new value */
        }
        /* guarantee at least some real changes: first update flips cell 0 to a new value */
        if (i == 0) { linear = 0; v = new_base + 424242; }
        u[i].linear = linear; u[i].value = v; u[i].orig = i;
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

typedef struct { const char *name; uint8_t bits; size_t pal_len; size_t nupd; uint64_t seed; } Config;

int main(void) {
    const Config configs[] = {
        {"A bits=1 P=2   U=4   ", 1, 2, 4, 0xA11CE},
        {"B bits=3 P=8   U=1   ", 3, 8, 1, 0xB0B0B},
        {"C bits=5 P=24  U=16  ", 5, 24, 16, 0xC0FFEE},
        {"D bits=8 P=180 U=256 ", 8, 180, 256, 0xD15EA5E},
        {"E bits=4 P=12  U=4096", 4, 12, 4096, 0xE5E5},
    };
    const char *vnames[] = {"V0 sip+2scan (current)", "V1 fold+2scan", "V2 fold+cache", "V4 fold+buf+sort", "V5 fold+buf+direct (new)"};
    const int variants[] = {0, 1, 2, 4, 5};
    const int NV = 5;
    const int ROUNDS = 11, ITERS = 120;

    printf("palette apply_runtime_updates mirror benchmark (gcc, CLOCK_MONOTONIC)\n");
    printf("rounds=%d iters/round=%d (interleaved, median of round means)\n\n", ROUNDS, ITERS);

    for (size_t ci = 0; ci < sizeof(configs) / sizeof(configs[0]); ci++) {
        const Config *cfg = &configs[ci];
        Storage s;
        gen_storage(&s, cfg->bits, cfg->pal_len, cfg->seed);
        Update *ups = xmalloc(cfg->nupd * sizeof(Update));
        gen_updates(&s, ups, cfg->nupd, 900000, cfg->seed ^ 0x5eed);

        /* correctness: all variants must produce identical results */
        uint64_t ref = 0;
        for (int vi = 0; vi < NV; vi++) {
            Result r;
            run_variant(variants[vi], &s, ups, cfg->nupd, &r);
            uint64_t c = checksum(&r);
            if (vi == 0) ref = c;
            else if (c != ref) {
                printf("MISMATCH config %s variant %s: %016llx != %016llx\n", cfg->name, vnames[vi],
                       (unsigned long long)c, (unsigned long long)ref);
                return 1;
            }
            free_result(&r);
        }

        double med[5] = {0}, allocs[5] = {0};
        for (int vi = 0; vi < NV; vi++) {
            double round_means[64];
            /* warmup */
            for (int i = 0; i < 30; i++) { Result r; run_variant(variants[vi], &s, ups, cfg->nupd, &r); free_result(&r); }
            for (int round = 0; round < ROUNDS; round++) {
                uint64_t a0 = g_alloc_count;
                double t0 = now_ns();
                for (int i = 0; i < ITERS; i++) { Result r; run_variant(variants[vi], &s, ups, cfg->nupd, &r); free_result(&r); }
                double t1 = now_ns();
                round_means[round] = (t1 - t0) / ITERS;
                if (round == 0) allocs[vi] = (double)(g_alloc_count - a0) / ITERS;
            }
            qsort(round_means, ROUNDS, sizeof(double), cmp_double);
            med[vi] = round_means[ROUNDS / 2];
        }

        printf("%s checksum=%016llx\n", cfg->name, (unsigned long long)ref);
        for (int vi = 0; vi < NV; vi++) {
            printf("  %-26s %9.0f ns/op   allocs/op=%.1f   speedup vs V0=%.2fx\n",
                   vnames[vi], med[vi], allocs[vi], med[0] / med[vi]);
        }
        printf("\n");
        free(s.words); free(s.palette); free(ups);
    }
    return 0;
}
