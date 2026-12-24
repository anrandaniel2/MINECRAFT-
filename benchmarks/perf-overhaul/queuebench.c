/*
 * FIFO queue mirror for the world light solver (crates/world/src/light_solver/queue.rs
 * and the darken queue in solve.rs):
 *   V0 = std VecDeque (power-of-two ring buffer, grow copies two segments)
 *   V1 = retained Vec + head index, compacted with memmove when the head is
 *        far along (the variant implemented in Rust)
 *
 * Element is 16 bytes, matching (BlockPos, u32). Workloads mimic bounded
 * light-propagation BFS: waves that grow the queue, then drain it.
 * Build: cc -O3 -std=c11 -Wall -Wextra -o queuebench queuebench.c
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { int32_t x, y, z; uint32_t idx; } Entry;

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e9 + ts.tv_nsec;
}
static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* ---- V0: VecDeque-like ring ---- */
typedef struct { Entry *buf; size_t cap; size_t head; size_t len; } RingQ;
static void ring_init(RingQ *q) { q->cap = 64; q->buf = malloc(q->cap * sizeof(Entry)); q->head = 0; q->len = 0; }
static void ring_grow(RingQ *q) {
    size_t ncap = q->cap * 2;
    Entry *nb = malloc(ncap * sizeof(Entry));
    size_t first = q->cap - q->head;
    if (first > q->len) first = q->len;
    memcpy(nb, q->buf + q->head, first * sizeof(Entry));
    memcpy(nb + first, q->buf, (q->len - first) * sizeof(Entry));
    free(q->buf);
    q->buf = nb; q->cap = ncap; q->head = 0;
}
static void ring_push(RingQ *q, Entry e) {
    if (q->len == q->cap) ring_grow(q);
    q->buf[(q->head + q->len) & (q->cap - 1)] = e;
    q->len++;
}
static Entry ring_pop(RingQ *q) {
    Entry e = q->buf[q->head];
    q->head = (q->head + 1) & (q->cap - 1);
    q->len--;
    return e;
}

/* ---- V1: Vec + head index with compaction ---- */
typedef struct { Entry *buf; size_t cap; size_t len; size_t head; } VecQ;
static void vec_init(VecQ *q) { q->cap = 64; q->buf = malloc(q->cap * sizeof(Entry)); q->len = 0; q->head = 0; }
static void vec_push(VecQ *q, Entry e) {
    if (q->head == q->len) { q->head = 0; q->len = 0; }
    if (q->len == q->cap) {
        size_t ncap = q->cap * 2;
        q->buf = realloc(q->buf, ncap * sizeof(Entry));
        q->cap = ncap;
    }
    q->buf[q->len++] = e;
}
static Entry vec_pop(VecQ *q) {
    Entry e = q->buf[q->head];
    q->head++;
    if (q->head == q->len) { q->head = 0; q->len = 0; }
    else if (q->head >= 1024 && q->head * 2 >= q->len) {
        memmove(q->buf, q->buf + q->head, (q->len - q->head) * sizeof(Entry));
        q->len -= q->head;
        q->head = 0;
    }
    return e;
}

static uint64_t g_rng;
static uint64_t rnd64(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

/* Runs one workload; returns checksum, *ops receives push+pop count. */
static uint64_t run_ring(int waves, uint64_t seed, size_t *ops) {
    RingQ q; ring_init(&q);
    g_rng = seed;
    uint64_t acc = 0;
    size_t total = 0;
    uint32_t seq = 0;
    for (int w = 0; w < waves; w++) {
        /* grow phase: push 2, pop 1 */
        for (int i = 0; i < 20000; i++) {
            Entry a = {(int32_t)(rnd64() % 64), (int32_t)(rnd64() % 64), 0, seq++};
            Entry b = {(int32_t)(rnd64() % 64), (int32_t)(rnd64() % 64), 0, seq++};
            ring_push(&q, a); ring_push(&q, b);
            Entry p = ring_pop(&q);
            acc += p.idx + (uint64_t)(p.x * 1315423911u);
            total += 3;
        }
        /* drain phase: pop 2, push 1 until small */
        while (q.len > 64) {
            Entry p = ring_pop(&q); acc += p.idx;
            Entry p2 = ring_pop(&q); acc += p2.idx;
            Entry a = {(int32_t)w, 0, 0, seq++};
            ring_push(&q, a);
            total += 3;
        }
        while (q.len > 0) { Entry p = ring_pop(&q); acc += p.idx; total++; }
    }
    free(q.buf);
    *ops = total;
    return acc;
}
static uint64_t run_vec(int waves, uint64_t seed, size_t *ops) {
    VecQ q; vec_init(&q);
    g_rng = seed;
    uint64_t acc = 0;
    size_t total = 0;
    uint32_t seq = 0;
    for (int w = 0; w < waves; w++) {
        for (int i = 0; i < 20000; i++) {
            Entry a = {(int32_t)(rnd64() % 64), (int32_t)(rnd64() % 64), 0, seq++};
            Entry b = {(int32_t)(rnd64() % 64), (int32_t)(rnd64() % 64), 0, seq++};
            vec_push(&q, a); vec_push(&q, b);
            Entry p = vec_pop(&q);
            acc += p.idx + (uint64_t)(p.x * 1315423911u);
            total += 3;
        }
        while (q.len - q.head > 64) {
            Entry p = vec_pop(&q); acc += p.idx;
            Entry p2 = vec_pop(&q); acc += p2.idx;
            Entry a = {(int32_t)w, 0, 0, seq++};
            vec_push(&q, a);
            total += 3;
        }
        while (q.head < q.len) { Entry p = vec_pop(&q); acc += p.idx; total++; }
    }
    free(q.buf);
    *ops = total;
    return acc;
}

int main(void) {
    const int WAVES = 30;
    size_t ops0 = 0, ops1 = 0;
    uint64_t c0 = run_ring(WAVES, 0xABCDEF, &ops0);
    uint64_t c1 = run_vec(WAVES, 0xABCDEF, &ops1);
    if (c0 != c1 || ops0 != ops1) {
        printf("MISMATCH ring=%016llx vec=%016llx ops %zu vs %zu\n",
               (unsigned long long)c0, (unsigned long long)c1, ops0, ops1);
        return 1;
    }
    printf("queue mirror: %d waves, %zu ops per run, checksum ok\n", WAVES, ops0);
    for (int variant = 0; variant < 2; variant++) {
        double rounds[64];
        for (int round = 0; round < 11; round++) {
            size_t ops;
            double t0 = now_ns();
            if (variant == 0) run_ring(WAVES, 0xABCDEF, &ops);
            else run_vec(WAVES, 0xABCDEF, &ops);
            double t1 = now_ns();
            rounds[round] = (t1 - t0) / (double)ops;
        }
        qsort(rounds, 11, sizeof(double), cmp_double);
        printf("  %-28s %7.2f ns/op\n", variant == 0 ? "V0 VecDeque ring" : "V1 Vec+head (new)", rounds[5]);
    }
    return 0;
}
