/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie.c
 * @brief Microbenchmark to decide whether ptrie Phase 4 (allocator/compaction)
 *        is warranted.
 *
 * Phase 4 would replace malloc-per-node with an arena / per-size freelists and
 * possibly add copying compaction. That only pays off if (a) allocation is a
 * large fraction of insert/replace time, or (b) per-node memory overhead is
 * high. This harness measures both, plus read throughput, and prints the
 * isolated allocation cost so the decision is data-driven rather than a guess.
 *
 * Usage: bench_ptrie [N keys] [M churn ops] [sched | keyed | dict |
 *        slices [OPS] [PEER]]
 *
 * `keyed` runs the same rows on a KEYED trie (velo_ptrie_create_keyed) of
 * str keys "key<i>" hashed by the str hash, the shape a shared Dict[str, _]
 * builds (no key references: the strings outlive the trie); a miss probes
 * "miss<i>". Its bytes/key counts the trie, not the strings (allocated
 * before the first RSS reading). The hash is the unseeded str hash
 * (shared Dict also mixes in a per-collection seed): the rows compare node
 * layouts, not shared Dict's absolute cost. `dict` is `keyed` on a shared
 * Dict's path: the str hash mixed with a fixed seed by the int hash's mixer
 * (shared_coll.c's shared_str_hash), which builds a random-key trie.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/ptrie.h"
#include "velo/collections/ptrie_gc.h"
#include "velo/config.h" /* VELO_CONFIG_MAX_SCHEDULERS */
#include "velo/engine.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "bench_ptrie_keys.h" /* the keyed modes' str key ops */
#include "test_helpers.h" /* velo_get_monotonic_time, velo_get_peak_rss_kb --
                            * gitea #245: the portable seams that replaced a
                            * raw clock_gettime + an unconditional
                            * <sys/resource.h>/getrusage, which did not
                            * cross-compile for Windows. */

/* The trie's compile-time width, so the report is labelled correctly:
 * bench/CMakeLists.txt passes the configured VELO_PTRIE_WIDTH. */
#ifndef VELO_PTRIE_WIDTH
#error "bench_ptrie is built through CMake, which defines VELO_PTRIE_WIDTH"
#endif

static uint64_t
now_ns(void)
{
    return (uint64_t)(velo_get_monotonic_time() * 1e9);
}

/* A walk's visit: folds the entry into the sum at @p ctx. */
static bool
walk_visit(uint64_t key, uintptr_t value, void *ctx)
{
    uint64_t *sum = ctx;
    *sum ^= key + value;
    return true;
}

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static long
rss_kb(void)
{
    return velo_get_peak_rss_kb();
}

/* Per-op cost of k malloc+free pairs of node-sized blocks — the allocation
 * traffic a single copy-on-write path-copy generates. */
static double
bench_alloc_pairs(size_t ops, int k, size_t sz)
{
    void *bufs[32];
    if (k > 32) {
        k = 32;
    }
    volatile uintptr_t sink = 0;
    uint64_t t0 = now_ns();
    for (size_t i = 0; i < ops; i++) {
        for (int j = 0; j < k; j++) {
            bufs[j] = malloc(sz);
        }
        sink ^= (uintptr_t)bufs[0];
        for (int j = 0; j < k; j++) {
            free(bufs[j]);
        }
    }
    (void)sink;
    return (double)(now_ns() - t0) / (double)ops;
}

static bool g_keyed;
static bool g_dict;

/* A trie for the run: plain, or keyed on str words. */
static velo_ptrie_t *
bench_trie_create(void)
{
    if (g_dict) {
        return velo_ptrie_create_keyed(
            sizeof(uintptr_t), &bench_ptrie_dict_ops, NULL,
            (void *)(uintptr_t)BENCH_PTRIE_DICT_SEED);
    }
    return g_keyed ? velo_ptrie_create_keyed(sizeof(uintptr_t),
                                             &bench_ptrie_str_ops, NULL, NULL)
                   : velo_ptrie_create();
}

/* @p n str key words "<prefix><i>", i from 0, in one block (release with
 * str_keys_free). */
static uint64_t *
str_keys(const char *prefix, size_t n)
{
    uint64_t *keys = malloc(n * sizeof(uint64_t));
    char *text = malloc(n * 24);
    if (!keys || !text) {
        fprintf(stderr, "bench_ptrie: out of memory\n");
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        char *s = text + i * 24;
        snprintf(s, 24, "%s%zu", prefix, i);
        keys[i] = (uint64_t)(uintptr_t)s;
    }
    return keys;
}

static void
str_keys_free(uint64_t *keys)
{
    if (keys) {
        free((void *)(uintptr_t)keys[0]);
        free(keys);
    }
}

/* With `sched`, the bench thread OWNS a scheduler, as a writer task does:
 * displaced nodes retire into the scheduler's limbo, and nodes come from that
 * scheduler's own pool magazines instead of the shared, locked ones. */
static velo_qsbr_domain_t *g_limbo;

static size_t
reclaim(velo_ptrie_t *trie)
{
    return g_limbo ? velo_qsbr_reclaim(g_limbo) : velo_ptrie_reclaim(trie);
}

static size_t
pending(velo_ptrie_t *trie)
{
    return g_limbo ? velo_qsbr_pending(g_limbo) : velo_ptrie_pending(trie);
}

/* ---- `slices`: trie churn on an engine, beside a slow peer ----
 * A writer task replaces OPS keys (default 64) per run beside the scheduler's
 * GC task, one task per slice, on an engine (so the GC task's timer retries
 * fire). A second participant, standing in for a busy scheduler, reports
 * quiescence only every PEER ticks (default 64), so the limbo waits on its
 * grace period and sits deep, as it does across schedulers; the participant
 * mark is at the maximum, as one big cluster leaves it for the process. Every
 * slice boundary pays what the scheduler's reclaim policy makes it pay: this
 * row shows whether trie limbo trips the task-header depth valve (gitea
 * #1029). */
static unsigned g_slice_ops = 64u;
static unsigned g_peer_every = 64u;
#define PEER_ID (VELO_CONFIG_MAX_SCHEDULERS - 1u)

typedef struct {
    velo_task_header_t header;
    velo_ptrie_t *trie;
    const uint64_t *keys;
    size_t n;
    size_t left;
    uint64_t rng;
    uint64_t runs;
    uint64_t pending_sum; /* the trie limbo's depth at each run's start */
    uint64_t over_mark;   /* runs that started at the high-water mark */
} slice_writer_t;

static velo_task_status_t
slice_writer_run(velo_task_header_t *self)
{
    slice_writer_t *w = VELO_CONTAINER_OF(self, slice_writer_t, header);
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING || w->left == 0) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    w->runs++;
    w->pending_sum += velo_qsbr_pending(limbo);
    w->over_mark += velo_qsbr_over_high_water(limbo);
    for (unsigned i = 0; i < g_slice_ops && w->left > 0; i++, w->left--) {
        w->rng ^= w->rng << 13;
        w->rng ^= w->rng >> 7;
        w->rng ^= w->rng << 17;
        velo_ptrie_insert(w->trie, w->keys[w->rng % w->n],
                          (uintptr_t)w->left | 1u);
    }
    VELO_TASK_YIELD(self);
}

static int
bench_slices(size_t n, size_t m)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    if (!sched) {
        return 1;
    }
    velo_worker_attach(sched);
    velo_scheduler_set_quantum(sched, 1); /* a boundary per task run */
    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    uint64_t *keys = malloc(n * sizeof(uint64_t));
    velo_ptrie_t *trie = velo_ptrie_create();
    if (!engine || !keys || !trie) {
        velo_ptrie_destroy(trie);
        velo_engine_destroy(engine);
        free(keys);
        return 1;
    }
    velo_qsbr_online(PEER_ID);

    velo_ptrie_gc_task_t gc;
    velo_ptrie_gc_task_init(&gc);
    velo_scheduler_queue_task(sched, &gc.header);
    slice_writer_t w = {.trie = trie,
                        .keys = keys,
                        .n = n,
                        .left = m,
                        .rng = 0x9e3779b97f4a7c15ull};
    velo_task_header_init(&w.header, 0x57, slice_writer_run);
    for (size_t i = 0; i < n; i++) {
        keys[i] = splitmix64(i + 1);
        velo_ptrie_insert(trie, keys[i], (uintptr_t)keys[i] | 1u);
    }
    velo_scheduler_queue_task(sched, &w.header);

    uint64_t t0 = now_ns();
    size_t ticks = 0;
    while (w.left > 0) {
        (void)velo_engine_tick(engine);
        if (++ticks % g_peer_every == 0) {
            velo_qsbr_quiescent(PEER_ID);
        }
    }
    uint64_t t1 = now_ns();
    printf("ptrie slice churn (WIDTH=%d)  N=%zu keys  M=%zu replaces, %u per "
           "run, peer quiesces every %u ticks, participant mark %u\n",
           VELO_PTRIE_WIDTH, n, m, g_slice_ops, g_peer_every,
           VELO_CONFIG_MAX_SCHEDULERS);
    printf("churn   : %7.1f ns/op      over %zu ticks (%.0f ns/tick)\n",
           (double)(t1 - t0) / (double)m, ticks,
           (double)(t1 - t0) / (double)ticks);
    printf("limbo   : %7.0f nodes mean at a run's start, %.1f%% of runs at "
           "the high-water mark\n",
           (double)w.pending_sum / (double)w.runs,
           100.0 * (double)w.over_mark / (double)w.runs);

    velo_qsbr_offline(PEER_ID);
    velo_engine_destroy(engine);
    velo_ptrie_destroy(trie);
    free(keys);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return 0;
}

int
main(int argc, char **argv)
{
    size_t n = argc > 1 ? strtoull(argv[1], NULL, 10) : 500000;
    size_t m = argc > 2 ? strtoull(argv[2], NULL, 10) : 1000000;
    if (argc > 3 && strcmp(argv[3], "slices") == 0) {
        if (argc > 4) {
            g_slice_ops = (unsigned)strtoul(argv[4], NULL, 10);
        }
        if (argc > 5) {
            g_peer_every = (unsigned)strtoul(argv[5], NULL, 10);
        }
        return bench_slices(n, m);
    }
    bool on_sched = argc > 3 && strcmp(argv[3], "sched") == 0;
    g_dict = argc > 3 && strcmp(argv[3], "dict") == 0;
    g_keyed = g_dict || (argc > 3 && strcmp(argv[3], "keyed") == 0);
    if (n == 0) {
        fprintf(stderr, "bench_ptrie: N must be at least 1\n");
        return 2;
    }
    velo_scheduler_t *sched = NULL;
    unsigned qid = 0;
    if (on_sched) {
        sched = velo_scheduler_create();
        if (!sched) {
            return 1;
        }
        velo_worker_attach(sched);
        g_limbo = velo_scheduler_gc_domain();
        qid = (unsigned)sched->header.task_id;
    }

    printf("ptrie benchmark (WIDTH=%d)  N=%zu keys  M=%zu churn ops  %s\n",
           VELO_PTRIE_WIDTH, n, m,
           on_sched  ? "(owned scheduler)"
           : g_dict  ? "(bare thread, keyed str keys, shared Dict path)"
           : g_keyed ? "(bare thread, keyed str keys)"
                     : "(bare thread)");
    printf("------------------------------------------------------------\n");

    uint64_t *keys;
    uint64_t *misses = NULL;
    if (g_keyed) {
        keys = str_keys("key", n);
        misses = str_keys("miss", n);
    } else {
        keys = malloc(n * sizeof(uint64_t));
        for (size_t i = 0; i < n; i++) {
            keys[i] = splitmix64(i + 1);
        }
    }

    /* Reclaim every RECLAIM_EVERY writes, as a GC task would each slice. The
     * single participant quiesces just before each pass, so steady-state
     * pending stays ~one batch and memory stays bounded. */
    const size_t reclaim_every = 256;
    velo_qsbr_online(qid);

    /* ---- BUILD: N inserts with periodic reclamation (realistic memory) ----
     * Measured first so peak RSS is not polluted by a later no-GC spike
     * (ru_maxrss only ever rises). */
    long rss_before = rss_kb();
    velo_ptrie_t *trie = bench_trie_create();
    uint64_t t0 = now_ns();
    for (size_t i = 0; i < n; i++) {
        velo_ptrie_insert(trie, keys[i], (uintptr_t)keys[i] | 1u);
        if ((i % reclaim_every) == 0) {
            velo_qsbr_quiescent(qid);
            reclaim(trie);
        }
    }
    uint64_t t1 = now_ns();
    velo_qsbr_quiescent(qid);
    while (reclaim(trie) > 0) {
        velo_qsbr_quiescent(qid); /* a reclaim frees one bounded batch */
    }
    long rss_after = rss_kb();
    double build_ns = (double)(t1 - t0) / (double)n;
    double bytes_per_key =
        (double)(rss_after - rss_before) * 1024.0 / (double)n;
    printf("insert  : %7.1f ns/op      %6.2f M/s   (with GC)   ~%.0f live "
           "bytes/key\n",
           build_ns, 1000.0 / build_ns, bytes_per_key);

    /* ---- FIND: present and absent lookups (lock-free read path) ---- */
    volatile uintptr_t sink = 0;
    uint64_t rng = 0x243f6a8885a308d3ull;
    t0 = now_ns();
    for (size_t i = 0; i < n; i++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        sink ^= velo_ptrie_find(trie, keys[rng % n], 0);
    }
    t1 = now_ns();
    printf("find hit : %7.1f ns/find    %6.2f M/s\n",
           (double)(t1 - t0) / (double)n,
           1000.0 / ((double)(t1 - t0) / (double)n));

    t0 = now_ns();
    if (misses) {
        for (size_t i = 0; i < n; i++) {
            sink ^= velo_ptrie_find(trie, misses[i], 0);
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            sink ^= velo_ptrie_find(trie, splitmix64(i + 1 + n) | 1, 0);
        }
    }
    t1 = now_ns();
    printf("find miss: %7.1f ns/find    %6.2f M/s\n",
           (double)(t1 - t0) / (double)n,
           1000.0 / ((double)(t1 - t0) / (double)n));

    /* ---- WALK: every entry of one snapshot, best of three ---- */
    uint64_t walk_best = UINT64_MAX;
    for (int rep = 0; rep < 3; rep++) {
        uint64_t sum = 0;
        t0 = now_ns();
        (void)velo_ptrie_walk(trie, walk_visit, &sum);
        t1 = now_ns();
        sink ^= (uintptr_t)sum;
        walk_best = t1 - t0 < walk_best ? t1 - t0 : walk_best;
    }
    printf("walk    : %7.1f ns/entry   %6.2f M/s\n",
           (double)walk_best / (double)n,
           1000.0 / ((double)walk_best / (double)n));
    (void)sink;

    /* ---- CHURN: M replaces with periodic reclamation (steady state) ---- */
    uint64_t reclaim_ns = 0;
    size_t reclaim_calls = 0;
    size_t max_pending = 0;
    t0 = now_ns();
    for (size_t i = 0; i < m; i++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        size_t idx = rng % n;
        velo_ptrie_insert(trie, keys[idx], (uintptr_t)i | 1u);
        if ((i % reclaim_every) == 0) {
            velo_qsbr_quiescent(qid);
            uint64_t r0 = now_ns();
            reclaim(trie);
            reclaim_ns += now_ns() - r0;
            reclaim_calls++;
            size_t p = pending(trie);
            if (p > max_pending) {
                max_pending = p;
            }
        }
    }
    t1 = now_ns();
    double churn_ns = (double)(t1 - t0) / (double)m;
    double reclaim_per_op =
        (double)reclaim_ns / (double)m; /* amortized over writes */
    printf("replace : %7.1f ns/op      %6.2f M/s   (with GC; reclaim is %.1f "
           "ns/op of that)\n",
           churn_ns, 1000.0 / churn_ns, reclaim_per_op);
    printf("reclaim : %7.1f ns/call    over %zu calls, steady pending ~%zu "
           "nodes\n",
           reclaim_calls ? (double)reclaim_ns / (double)reclaim_calls : 0.0,
           reclaim_calls, max_pending);

    velo_qsbr_offline(qid);
    while (pending(trie) > 0) {
        reclaim(trie);
    }
    velo_ptrie_destroy(trie);

    /* ---- Pure insert compute (no GC interleaved), for comparison ---- */
    velo_ptrie_t *trie2 = bench_trie_create();
    t0 = now_ns();
    for (size_t i = 0; i < n; i++) {
        velo_ptrie_insert(trie2, keys[i], (uintptr_t)keys[i] | 1u);
    }
    t1 = now_ns();
    printf("insert  : %7.1f ns/op      %6.2f M/s   (compute only, no GC)\n",
           (double)(t1 - t0) / (double)n,
           1000.0 / ((double)(t1 - t0) / (double)n));
    velo_ptrie_destroy(trie2);

    /* ---- Isolated allocation cost: how much of a write IS malloc/free? ----
     */
    printf("------------------------------------------------------------\n");
    printf("allocation traffic (malloc+free of 48-byte node blocks):\n");
    for (int k = 2; k <= 8; k += 2) {
        printf("  %d pairs/op : %7.1f ns/op\n", k,
               bench_alloc_pairs(500000, k, 48));
    }
    double est_depth = 1.0;
    for (size_t s = n; s > 1; s >>= VELO_PTRIE_WIDTH) {
        est_depth += 1.0;
    }
    printf("  (a build/replace path-copies ~%.0f nodes for N=%zu;"
           " compare to replace ns/op above)\n",
           est_depth, n);

    printf("------------------------------------------------------------\n");
    printf("interpretation (is Phase 4 warranted?):\n");
    printf(
        "  - reclamation is %.0f%% of write cost (freeing scattered nodes);\n"
        "    an arena with bulk reset is where Phase 4 would help writes.\n",
        100.0 * reclaim_per_op / churn_ns);
    printf("  - live overhead ~%.0f bytes/key -> memory is NOT a concern,\n"
           "    so compaction for footprint is not justified.\n",
           bytes_per_key);
    printf(
        "  - reads allocate nothing; their cost is cache misses per level,\n"
        "    addressed by a wider WIDTH (fewer levels), not the allocator.\n");

    if (g_keyed) {
        str_keys_free(keys);
        str_keys_free(misses);
    } else {
        free(keys);
    }
    if (sched) {
        velo_worker_detach(sched);
        velo_scheduler_destroy(sched);
    }
    return 0;
}
