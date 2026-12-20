/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_writers.c
 * @brief ptrie write throughput with S schedulers writing at once: what the
 *        node pool's backing store costs when every scheduler misses the
 *        pool together, and what a lost root CAS costs when they share one
 *        trie.
 *
 * Usage: bench_ptrie_writers [S N M [own|shared|hot]] (default 4 20000 20000)
 *   S threads, each owning a scheduler, each build N random keys into a
 *   trie of its own, replace M of them, then destroy the trie. `shared`:
 *   one trie, each thread its own N random keys of it, no destroy phase.
 *   `hot`: as shared, but the S*N keys are one run of consecutive integers
 *   (thread w holds base + i*S + w), so every write shares its path down to
 *   the bottom levels with the other writers'. Prints each phase's
 *   aggregate throughput, on one trie the phase's commit statistics
 *   (velo_ptrie_commit_stats summed over the writers), the process's peak
 *   RSS and its RSS once every writer is gone (Linux; 0 elsewhere).
 *   Every thread checks its keys after the replace phase; a wrong value or
 *   count exits 1 (the ctest case bench_ptrie_writers_runs gates that exit
 *   status only, never a timing).
 *
 * `--pin off|compact|spread|<cpu list>` (anywhere on the command line, either
 *   form above) binds writer i to one CPU for its run, with the placement the
 *   `velo` driver's --cpu-affinity gives schedulers (compact, spread and a
 *   list like 5,6,7,8 / 0-3,8 mean the same; docs/scheduling.md), and prints
 *   one `pin:` line per writer so a raw output records where each ran. Each
 *   writer checks at its start and its end that it is on its CPU; a mismatch
 *   exits 1; its warnings and errors are the driver's and name
 *   `--cpu-affinity` and schedulers. Unpinned (the default) the OS places the
 * writers run by run. A list shorter than S leaves the rest unpinned, a CPU the
 * process cannot use is fatal, as in the driver.
 *
 * Usage: bench_ptrie_writers heavy int|str P S uniform|hot [SECS [REPS]]
 *   HEAVY CONTENTION on one trie prefilled with P keys (plain int keys, or
 *   keyed strings of 16-64 bytes hashed as a Dict[str, _] hashes them),
 *   then S writers for REPS runs (default 5) of a 1 s warm-up and SECS
 *   seconds (default 10) of the write mix: 70% replace a prefilled key, 20%
 *   insert a key of a spare range of P/4 keys, 10% remove a key of either.
 *   `hot` draws every write from 4096 keys of each range instead
 *   (consecutive integers for int keys, so the writers share their paths;
 *   for str keys only the popularity is skewed, the hash spreads the
 *   paths). Prints the prefill's depth histogram, then per run: commits/s,
 *   the commit statistics, the per-op latency percentiles (per-thread
 *   histograms merged after the run) and fairness (the fewest and most ops
 *   of one writer); then the median of each column and the peak RSS. After
 *   the last run the trie's count must equal its present keys, which a
 *   lost write breaks: exit 1.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/bitops.h" /* velo_bit_clz64 */
#include "velo/collections/ptrie.h"
#include "velo/core/addrspace.h"    /* velo_addrspace_page_size */
#include "velo/core/cpu_topology.h" /* --pin: the placement the velo driver uses */
#include "velo/core/thread.h"       /* velo_thread_spawn / _join / _sleep_ns */
#include "velo/engine.h"            /* VELO_ENGINE_CPU_NONE */
#include "velo/lang/int_ops.h"      /* velo_lang_hash_bytes: the str key hash */
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/timer.h"         /* velo_clock_now_ns */
#include "velo/types.h"         /* velo_scheduler_t */

#include "test_helpers.h" /* velo_get_monotonic_time, velo_get_peak_rss_kb */

/* The unity include is deliberate: the heavy rows read the prefilled
 * trie's depth through ptrie.c's own descent. Every row thus runs this
 * TU's copy of ptrie.c (same source and flags, its own inlining), not
 * libvelo_lib's. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

enum { PHASES = 3 };
static const char *const PHASE_NAME[PHASES] = {"build", "replace", "destroy"};

typedef enum { WR_OWN, WR_SHARED, WR_HOT } wr_mode_t;

static size_t g_n;
static size_t g_m;
static unsigned g_s;
static wr_mode_t g_mode;
static velo_ptrie_t *g_shared_trie;
static atomic_uint g_arrived[PHASES * 2];
static atomic_int g_error;
/* run_phases releases its writers together once every spawn succeeded
 * (GO) or tells the started ones to leave without working (ABORT). */
enum { START_WAIT, START_GO, START_ABORT };
static atomic_int g_start;
/* --pin: the CPU of writer w (VELO_ENGINE_CPU_NONE: unpinned), or NULL. */
static int32_t *g_pin;
static const char *g_pin_spec;
static unsigned g_pin_n;
static double g_phase_t0[PHASES];
static double g_phase_t1[PHASES];
/* Each writer's commit statistics per phase, [w * PHASES + p]. */
static velo_ptrie_commit_stats_t *g_phase_stats;

/* The hot rows' run of consecutive integer keys starts here. */
#define HOT_BASE 0x5a5a000000000000ull

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t
xorshift(uint64_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

/* The resident set now, in KB; 0 where /proc/self/statm is missing. */
static size_t
rss_now_kb(void)
{
    size_t kb = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f != NULL) {
        char line[128];
        if (fgets(line, sizeof line, f) != NULL) {
            /* "size resident ...", in pages. */
            char *end = NULL;
            (void)strtoul(line, &end, 10);
            unsigned long resident = strtoul(end, NULL, 10);
            kb = (size_t)resident * (velo_addrspace_page_size() / 1024u);
        }
        fclose(f);
    }
    return kb;
}

/* @p add summed into @p sum, field by field. */
static void
stats_add(velo_ptrie_commit_stats_t *sum, const velo_ptrie_commit_stats_t *add)
{
    for (unsigned i = 0; i < VELO_PTRIE_RETRY_BUCKETS; i++) {
        sum->retries[i] += add->retries[i];
    }
    sum->commits += add->commits;
    sum->lost_cas += add->lost_cas;
    if (add->max_retries > sum->max_retries) {
        sum->max_retries = add->max_retries;
    }
    sum->retry_blocks += add->retry_blocks;
    sum->retry_bytes += add->retry_bytes;
    sum->rebased += add->rebased;
    sum->rebuilt += add->rebuilt;
    sum->gate_waits += add->gate_waits;
    sum->gate_takes += add->gate_takes;
    sum->conflicts += add->conflicts;
    sum->published += add->published;
    sum->combine_waits += add->combine_waits;
    sum->combine_yields += add->combine_yields;
    sum->combine_holds += add->combine_holds;
    sum->combine_batches += add->combine_batches;
    sum->combine_ops += add->combine_ops;
    if (add->combine_max_tenure > sum->combine_max_tenure) {
        sum->combine_max_tenure = add->combine_max_tenure;
    }
    sum->combine_merged += add->combine_merged;
    sum->combine_rebuilt += add->combine_rebuilt;
    sum->combine_engages += add->combine_engages;
    sum->combine_disengages += add->combine_disengages;
    sum->combine_censuses += add->combine_censuses;
    sum->combine_census_writers += add->combine_census_writers;
    sum->combine_home_moves += add->combine_home_moves;
    for (unsigned i = 0; i < VELO_PTRIE_BATCH_BUCKETS; i++) {
        sum->batch_sizes[i] += add->batch_sizes[i];
    }
}

/* The commit statistics' derived columns. */
typedef struct {
    double lost_per_commit; /* = the mean retries per commit */
    double bytes_per_retry; /* of the single-op retries */
    double rebased_share;
} stats_cols_t;

static stats_cols_t
stats_cols(const velo_ptrie_commit_stats_t *st)
{
    stats_cols_t c = {0, 0, 0};
    uint64_t retried = st->rebased + st->rebuilt;
    if (st->commits > 0) {
        c.lost_per_commit = (double)st->lost_cas / (double)st->commits;
    }
    if (retried > 0) {
        c.bytes_per_retry = (double)st->retry_bytes / (double)retried;
        c.rebased_share = (double)st->rebased / (double)retried;
    }
    return c;
}

/* Every thread arrives; the last one in stamps @p t. A waiting thread stays
 * a QSBR participant that keeps reporting quiescent states. */
static void
barrier(unsigned slot, unsigned qid, double *t)
{
    unsigned k = atomic_fetch_add(&g_arrived[slot], 1) + 1;
    if (k == g_s) {
        *t = velo_get_monotonic_time();
        atomic_fetch_add(&g_arrived[slot], 1);
    }
    while (atomic_load(&g_arrived[slot]) <= g_s) {
        velo_qsbr_quiescent(qid);
        velo_thread_yield();
    }
}

/* The value key index @p i holds after the replace phase: its last
 * replace's, else its insert's. */
static uintptr_t
expected(const uint64_t *keys, size_t i, const size_t *last)
{
    return last[i] != SIZE_MAX ? (uintptr_t)last[i] << 1 | 1u
                               : (uintptr_t)keys[i] | 1u;
}

/* A scheduler for the calling thread, attached; NULL on failure. */
static velo_scheduler_t *
sched_enter(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched) {
        velo_worker_attach(sched);
    }
    return sched;
}

/* Writers of the current phase that have not finished writing. A
 * scheduler's teardown frees its limbo at once, nodes other writers may
 * still be reading included, so no writer tears its scheduler down before
 * every writer is done (sched_leave). */
static atomic_uint g_writing;

/* Set before a phase's writers start: @p n of them will call sched_leave. */
static void
writers_begin(unsigned n)
{
    atomic_store(&g_writing, n);
}

/* Done writing: wait until every writer is (reporting quiescence, holding
 * no node), drain the calling thread's limbo, then detach and destroy
 * @p sched. A teardown with nodes pending while a writer still writes would
 * free nodes it reads: reported loudly (error 3), a tripwire for the wait. */
static void
sched_leave(velo_scheduler_t *sched)
{
    unsigned qid = (unsigned)sched->header.task_id;
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    atomic_fetch_sub(&g_writing, 1);
    while (atomic_load(&g_writing) > 0) {
        velo_qsbr_quiescent(qid);
        (void)velo_qsbr_reclaim_quiescent(limbo, qid, (size_t)1 << 20);
        velo_thread_yield();
    }
    for (int i = 0; i < 1000 && limbo && velo_qsbr_pending(limbo) > 0; i++) {
        (void)velo_qsbr_reclaim_quiescent(limbo, qid, (size_t)1 << 20);
        velo_thread_yield();
    }
    if (limbo && velo_qsbr_pending(limbo) > 0 && atomic_load(&g_writing) > 0) {
        fprintf(stderr,
                "bench_ptrie_writers: scheduler %u torn down with %zu nodes "
                "pending while writers still write\n",
                qid, velo_qsbr_pending(limbo));
        atomic_store(&g_error, 3);
    }
    velo_qsbr_offline(qid);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* Binds the calling writer to its --pin CPU. */
static void
pin_enter(unsigned w)
{
    if (g_pin == NULL || w >= g_pin_n || g_pin[w] == VELO_ENGINE_CPU_NONE) {
        return;
    }
    velo_thread_affinity_t saved;
    if (velo_thread_bind_cpu((uint32_t)g_pin[w], &saved) != 0 ||
        velo_thread_current_cpu() != g_pin[w]) {
        fprintf(stderr, "bench_ptrie_writers: writer %u is not on CPU %d\n", w,
                g_pin[w]);
        atomic_store(&g_error, 1);
    }
}

/* The writer is still on its CPU when it finishes. */
static void
pin_leave(unsigned w)
{
    if (g_pin != NULL && w < g_pin_n && g_pin[w] != VELO_ENGINE_CPU_NONE &&
        velo_thread_current_cpu() != g_pin[w]) {
        fprintf(stderr, "bench_ptrie_writers: writer %u left CPU %d\n", w,
                g_pin[w]);
        atomic_store(&g_error, 1);
    }
}

/* Resolves --pin @p spec for @p s writers and prints each writer's CPU. The
 * driver's own resolution (velo_cpu_affinity_assign) does the work, so the
 * orders and the fatal/warning rules are the ones --cpu-affinity has. */
static bool
pin_init(const char *spec, unsigned s)
{
    if (spec == NULL) {
        return true;
    }
    if (!velo_cpu_affinity_set_spec(spec)) {
        fprintf(stderr,
                "bench_ptrie_writers: --pin %s is not off, compact, spread or "
                "a CPU list like 5,6,7,8 / 0-3,8\n",
                spec);
        return false;
    }
    g_pin = velo_cpu_affinity_assign(s);
    g_pin_n = g_pin != NULL ? s : 0;
    char shown[256];
    velo_cpu_affinity_format(shown, sizeof shown);
    printf("pin: %s\n", shown);
    for (unsigned w = 0; w < g_pin_n; w++) {
        if (g_pin[w] == VELO_ENGINE_CPU_NONE) {
            printf("pin: writer %u unpinned\n", w);
        } else {
            printf("pin: writer %u -> CPU %d\n", w, g_pin[w]);
        }
    }
    return true;
}

static void *
writer_main(void *arg)
{
    unsigned w = (unsigned)(uintptr_t)arg;
    int start;
    while ((start = atomic_load(&g_start)) == START_WAIT) {
        velo_thread_yield();
    }
    if (start == START_ABORT) {
        atomic_fetch_sub(&g_writing, 1);
        return NULL;
    }
    pin_enter(w);
    /* Read once: every loop below runs over the same counts. */
    const size_t n = g_n;
    const size_t m = g_m;
    velo_scheduler_t *sched = sched_enter();
    if (!sched) {
        atomic_fetch_sub(&g_writing, 1);
        atomic_store(&g_error, 1);
        return NULL;
    }
    unsigned qid = (unsigned)sched->header.task_id;
    bool one_trie = g_mode != WR_OWN;
    velo_ptrie_t *trie = one_trie ? g_shared_trie : velo_ptrie_create();
    uint64_t *keys = malloc(n * sizeof(uint64_t));
    size_t *last = malloc(n * sizeof(size_t));
    bool ok = trie != NULL && keys != NULL && last != NULL;
    if (!ok) {
        atomic_store(&g_error, 1);
    }
    for (size_t i = 0; ok && i < n; i++) {
        keys[i] = g_mode == WR_HOT ? HOT_BASE + i * g_s + w
                                   : splitmix64(((uint64_t)w << 40) + i + 1);
        last[i] = SIZE_MAX;
    }
    for (unsigned p = 0; p < PHASES; p++) {
        velo_ptrie_commit_stats_reset();
        barrier(2 * p, qid, &g_phase_t0[p]);
        if (ok && p == 0) {
            for (size_t i = 0; i < n; i++) {
                if (velo_ptrie_insert(trie, keys[i], (uintptr_t)keys[i] | 1u) !=
                    0) {
                    atomic_store(&g_error, 1);
                }
            }
        } else if (ok && p == 1) {
            uint64_t rng = 0x243f6a8885a308d3ull + w;
            for (size_t i = 0; i < m; i++) {
                size_t k = (size_t)(xorshift(&rng) % n);
                last[k] = i;
                if (velo_ptrie_insert(trie, keys[k], (uintptr_t)i << 1 | 1u) !=
                    0) {
                    atomic_store(&g_error, 1);
                }
            }
        } else if (ok && !one_trie) {
            velo_ptrie_destroy(trie);
            trie = NULL;
        }
        barrier(2 * p + 1, qid, &g_phase_t1[p]);
        velo_ptrie_commit_stats(&g_phase_stats[w * PHASES + p]);
        if (ok && p == 1) {
            /* Outside the timed phase: every key holds its last value. */
            for (size_t i = 0; i < n; i++) {
                if (velo_ptrie_find(trie, keys[i], 0) !=
                    expected(keys, i, last)) {
                    atomic_store(&g_error, 2);
                    break;
                }
            }
            if (!one_trie && velo_ptrie_count(trie) != n) {
                atomic_store(&g_error, 2);
            }
        }
    }
    free(last);
    free(keys);
    pin_leave(w);
    sched_leave(sched);
    return NULL;
}

/* Phase @p p's commit statistics, summed over the writers. */
static void
print_phase_stats(unsigned p, const char *mode)
{
    velo_ptrie_commit_stats_t sum;
    memset(&sum, 0, sizeof(sum));
    for (unsigned w = 0; w < g_s; w++) {
        stats_add(&sum, &g_phase_stats[w * PHASES + p]);
    }
    stats_cols_t c = stats_cols(&sum);
    printf("writers S=%u %s %-7s commits %llu lost/commit %.4f max retries "
           "%llu B/retry %.0f rebased %.1f%% gate waits %llu\n",
           g_s, mode, PHASE_NAME[p], (unsigned long long)sum.commits,
           c.lost_per_commit, (unsigned long long)sum.max_retries,
           c.bytes_per_retry, 100.0 * c.rebased_share,
           (unsigned long long)sum.gate_waits);
}

static int
run_phases(unsigned s, size_t n, size_t m, wr_mode_t mode)
{
    static const char *const MODE_NAME[] = {"own", "shared", "hot"};
    velo_scheduler_reset_ids();
    g_s = s;
    g_n = n;
    g_m = m;
    g_mode = mode;
    g_shared_trie = mode != WR_OWN ? velo_ptrie_create() : NULL;
    g_phase_stats = calloc((size_t)s * PHASES, sizeof(*g_phase_stats));
    velo_thread_t *th = calloc(s, sizeof(*th));
    if (!th || !g_phase_stats || (mode != WR_OWN && !g_shared_trie)) {
        free(th);
        free(g_phase_stats);
        velo_ptrie_destroy(g_shared_trie);
        return 1;
    }
    writers_begin(s);
    atomic_store(&g_start, START_WAIT);
    /* Test seam: VELO_BENCH_FAIL_SPAWN=<i> makes writer i's spawn fail. */
    const char *fail_env = getenv("VELO_BENCH_FAIL_SPAWN");
    long fail_at = fail_env && *fail_env ? strtol(fail_env, NULL, 10) : -1;
    unsigned spawned = 0;
    while (spawned < s && (long)spawned != fail_at &&
           velo_thread_spawn(&th[spawned], writer_main,
                             (void *)(uintptr_t)spawned) == 0) {
        spawned++;
    }
    bool all_started = spawned == s;
    if (!all_started) {
        /* The phase barriers wait for s arrivals, so a missing writer would
         * hang the rest: none of them works. */
        fprintf(stderr, "bench_ptrie_writers: writer %u failed to start\n",
                spawned);
        atomic_store(&g_error, 1);
    }
    atomic_store(&g_start, all_started ? START_GO : START_ABORT);
    for (unsigned i = 0; i < spawned; i++) {
        velo_thread_join(&th[i]);
    }
    free(th);
    if (!all_started) {
        velo_ptrie_destroy(g_shared_trie);
        free(g_phase_stats);
        return 1;
    }
    if (mode != WR_OWN && atomic_load(&g_error) == 0 &&
        velo_ptrie_count(g_shared_trie) != n * s) {
        atomic_store(&g_error, 2);
    }
    for (unsigned p = 0; p < PHASES; p++) {
        if (mode != WR_OWN && p == 2) {
            continue;
        }
        size_t ops = p == 1 ? m : n;
        double sec = g_phase_t1[p] - g_phase_t0[p];
        printf("writers S=%u N=%zu M=%zu %s %-7s %8.3f Mops/s %8.1f ms\n", s, n,
               m, MODE_NAME[mode], PHASE_NAME[p],
               sec > 0 ? (double)ops * s / sec / 1e6 : 0.0, sec * 1e3);
        if (mode != WR_OWN) {
            print_phase_stats(p, MODE_NAME[mode]);
        }
    }
    /* After every writer is gone: what the process keeps once its tries
     * are destroyed and their nodes reclaimed. */
    printf("writers peak RSS %zu KB, after %zu KB\n",
           (size_t)velo_get_peak_rss_kb(), rss_now_kb());
    if (g_shared_trie) {
        velo_ptrie_destroy(g_shared_trie);
    }
    free(g_phase_stats);
    if (atomic_load(&g_error) != 0) {
        fprintf(stderr, "bench_ptrie_writers: a writer failed (%d)\n",
                atomic_load(&g_error));
        return 1;
    }
    return 0;
}

/* -------------------------------------------------------------------------- */
/*                              HEAVY CONTENTION */
/* -------------------------------------------------------------------------- */

enum {
    HOT_N = 4096, /* the hot rows' keys per range */
    LAT_SUB = 32, /* latency buckets per power of two */
    LAT_BUCKETS = 64 + 40 * LAT_SUB,
    CHECK_EVERY = 64, /* ops between two looks at the run's state */
    MAX_REPS = 32,
};

/* The heavy row's key universe: slots [0, P) prefilled, [P, P + P/4) the
 * spare range inserts draw from. Int keys are words (the hot slots a run
 * of consecutive integers); str keys point at length-prefixed strings. */
static bool hv_str;
static size_t hv_p;
static size_t hv_f;
static bool hv_hot;
static char **hv_keys; /* str: each slot's key string */
static velo_ptrie_t *hv_trie;
/* 0 warming up, 1 measuring, 2 stop. */
static atomic_int hv_state;

static uint64_t
hv_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    const unsigned char *s = (const unsigned char *)(uintptr_t)key;
    return velo_lang_hash_bytes((const char *)s + 1, s[0]);
}

static bool
hv_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    const unsigned char *x = (const unsigned char *)(uintptr_t)a;
    const unsigned char *y = (const unsigned char *)(uintptr_t)b;
    return a == b || (x[0] == y[0] && memcmp(x + 1, y + 1, x[0]) == 0);
}

static uint64_t
hv_key(size_t slot)
{
    if (hv_str) {
        return (uint64_t)(uintptr_t)hv_keys[slot];
    }
    if (hv_hot && slot < HOT_N) {
        return HOT_BASE + slot;
    }
    if (hv_hot && slot >= hv_p && slot < hv_p + HOT_N) {
        return HOT_BASE + HOT_N + (slot - hv_p);
    }
    return splitmix64(slot);
}

/* Every slot's key string: 16-64 bytes, unique by its hex prefix. */
static bool
hv_make_strings(size_t slots)
{
    hv_keys = (char **)calloc(slots, sizeof(*hv_keys));
    if (!hv_keys) {
        return false;
    }
    for (size_t i = 0; i < slots; i++) {
        uint64_t h = splitmix64(i ^ 0x5bd1e995u);
        unsigned len = 16 + (unsigned)(h % 49);
        char *s = malloc((size_t)len + 2);
        if (!s) {
            return false;
        }
        s[0] = (char)len;
        (void)snprintf(s + 1, 17, "%016llx", (unsigned long long)splitmix64(i));
        for (unsigned j = 16; j < len; j++) {
            s[1 + j] = (char)('a' + (h >> (j % 58)) % 26);
        }
        s[1 + len] = '\0';
        hv_keys[i] = s;
    }
    return true;
}

typedef struct {
    char pad[128]; /* off the neighbouring writer's last line */
    uint64_t lat[LAT_BUCKETS];
    uint64_t ops;
    velo_ptrie_commit_stats_t st;
    unsigned w;
    /* The prefill: this writer's slice of [0, P). */
    size_t from;
    size_t to;
} hv_writer_t;

static unsigned
lat_bucket(uint64_t ns)
{
    if (ns < 64) {
        return (unsigned)ns;
    }
    unsigned e = 63u - velo_bit_clz64(ns); /* >= 6 */
    unsigned b =
        64 + (e - 6) * LAT_SUB + (unsigned)((ns >> (e - 5)) & (LAT_SUB - 1));
    return b < LAT_BUCKETS ? b : LAT_BUCKETS - 1;
}

/* The lower bound of bucket @p b, in ns. */
static uint64_t
lat_floor(unsigned b)
{
    if (b < 64) {
        return b;
    }
    unsigned e = 6 + (b - 64) / LAT_SUB;
    uint64_t sub = (b - 64) % LAT_SUB;
    return ((uint64_t)1 << e) | (sub << (e - 5));
}

static void *
hv_prefill_main(void *arg)
{
    hv_writer_t *wr = arg;
    pin_enter(wr->w);
    velo_scheduler_t *sched = sched_enter();
    if (!sched) {
        atomic_fetch_sub(&g_writing, 1);
        atomic_store(&g_error, 1);
        return NULL;
    }
    for (size_t i = wr->from; i < wr->to; i++) {
        if (velo_ptrie_insert(hv_trie, hv_key(i), (uintptr_t)i << 1 | 1u) !=
            0) {
            atomic_store(&g_error, 1);
            break;
        }
    }
    pin_leave(wr->w);
    sched_leave(sched);
    return NULL;
}

/* One write of the mix; @p v a value no other write stores. */
static void
hv_op(uint64_t *rng, uintptr_t v)
{
    uint64_t r = xorshift(rng);
    unsigned pick = (unsigned)(r % 100);
    uint64_t x = r >> 8;
    size_t slot;
    if (pick < 70) {
        slot = (size_t)(x % (hv_hot ? HOT_N : hv_p));
    } else if (pick < 90) {
        slot = hv_p + (size_t)(x % (hv_hot ? HOT_N : hv_f));
    } else {
        size_t span = hv_hot ? 2 * (size_t)HOT_N : hv_p + hv_f;
        slot = (size_t)(x % span);
        if (hv_hot && slot >= HOT_N) {
            slot = hv_p + (slot - HOT_N);
        }
        if (velo_ptrie_remove(hv_trie, hv_key(slot)) < 0) {
            atomic_store(&g_error, 1);
        }
        return;
    }
    if (velo_ptrie_insert(hv_trie, hv_key(slot), v) != 0) {
        atomic_store(&g_error, 1);
    }
}

static void *
hv_writer_main(void *arg)
{
    hv_writer_t *wr = arg;
    pin_enter(wr->w);
    velo_scheduler_t *sched = sched_enter();
    if (!sched) {
        atomic_fetch_sub(&g_writing, 1);
        atomic_store(&g_error, 1);
        return NULL;
    }
    uint64_t rng = splitmix64(0x243f6a8885a308d3ull + wr->w) | 1u;
    uint64_t seq = 0;
    bool measuring = false;
    for (;;) {
        int state = atomic_load_explicit(&hv_state, memory_order_relaxed);
        if (state == 2) {
            break;
        }
        if (state == 1 && !measuring) {
            measuring = true;
            memset(wr->lat, 0, sizeof(wr->lat));
            wr->ops = 0;
            velo_ptrie_commit_stats_reset();
        }
        for (unsigned i = 0; i < CHECK_EVERY; i++) {
            uintptr_t v = (uintptr_t)(((uint64_t)wr->w << 48 | ++seq) << 1 | 1);
            uint64_t t0 = velo_clock_now_ns();
            hv_op(&rng, v);
            wr->lat[lat_bucket(velo_clock_now_ns() - t0)]++;
        }
        wr->ops += CHECK_EVERY;
    }
    velo_ptrie_commit_stats(&wr->st);
    pin_leave(wr->w);
    sched_leave(sched);
    return NULL;
}

/* The median of @p n values (sorted in place). */
static double
median(double *v, unsigned n)
{
    for (unsigned i = 1; i < n; i++) {
        for (unsigned j = i; j > 0 && v[j - 1] > v[j]; j--) {
            double t = v[j];
            v[j] = v[j - 1];
            v[j - 1] = t;
        }
    }
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

/* The prefilled trie's depth histogram: nodes passed per key. */
static void
hv_depth_histogram(void)
{
    size_t hist[MAX_LEVELS + 1] = {0};
    velo_ptrie_node_t *root = pt_root_node(
        atomic_load_explicit(&hv_trie->root, memory_order_acquire));
    for (size_t i = 0; i < hv_p; i++) {
        pt_path_t path;
        pt_descend(&hv_trie->model, root, hv_key(i), &path);
        hist[path.depth]++;
    }
    printf("heavy depth (nodes per key)");
    for (unsigned d = 1; d <= MAX_LEVELS; d++) {
        if (hist[d] > 0) {
            printf(" %u:%.2f%%", d, 100.0 * (double)hist[d] / (double)hv_p);
        }
    }
    printf("\n");
}

/* Columns of one run, for the medians. */
enum {
    COL_COMMITS_S,
    COL_LOST,
    COL_MAXR,
    COL_BPR,
    COL_REBASED,
    COL_GATE,
    COL_P50,
    COL_P99,
    COL_P999,
    COL_MIN,
    COL_MAX,
    COL_PUB,
    COL_BATCH,
    COL_BATCHES_S,
    COL_YIELDS_S,
    COL_TENURE,
    COL_MERGED,
    COL_ENGAGES_S,
    COL_DISENGAGES_S,
    COL_CENSUS,
    COL_HOME_MOVES,
    NCOLS
};

static void
hv_print(const char *what, const double *c)
{
    printf("heavy %s %-6s %s S=%u %s commits/s %.0f lost/commit %.4f "
           "max retries %.0f B/retry %.0f rebased %.1f%% gate waits/s %.0f "
           "p50 %.0f p99 %.0f p99.9 %.0f ns ops/writer min %.0f max %.0f "
           "%s published %.1f%% batch %.1f batches/s %.0f yields/s %.0f "
           "tenure max %.0f merged %.1f%% engages/s %.0f disengages/s %.0f "
           "census writers %.1f home moves %.0f\n",
           hv_str ? "str" : "int", what, hv_hot ? "hot" : "uniform", g_s,
           PT_CAS_REBASE ? "rebase" : "rebuild", c[COL_COMMITS_S], c[COL_LOST],
           c[COL_MAXR], c[COL_BPR], c[COL_REBASED], c[COL_GATE], c[COL_P50],
           c[COL_P99], c[COL_P999], c[COL_MIN], c[COL_MAX],
           PT_COMBINE ? "combine" : "alone", c[COL_PUB], c[COL_BATCH],
           c[COL_BATCHES_S], c[COL_YIELDS_S], c[COL_TENURE], c[COL_MERGED],
           c[COL_ENGAGES_S], c[COL_DISENGAGES_S], c[COL_CENSUS],
           c[COL_HOME_MOVES]);
}

/* The latency the share @p q of @p ops ops stayed under: a bucket floor. */
static double
lat_quantile(const uint64_t *lat, uint64_t ops, double q)
{
    uint64_t want = (uint64_t)((double)ops * q);
    uint64_t seen = 0;
    unsigned b = 0;
    while (b < LAT_BUCKETS - 1 && seen + lat[b] <= want) {
        seen += lat[b++];
    }
    return (double)lat_floor(b);
}

/* One run: warm up, measure @p secs, stop; its columns into @p c. */
static bool
hv_run(hv_writer_t *wr, double secs, double *c)
{
    velo_thread_t *th = calloc(g_s, sizeof(*th));
    if (!th) {
        return false;
    }
    atomic_store(&hv_state, 0);
    velo_scheduler_reset_ids();
    unsigned spawned = 0;
    writers_begin(g_s);
    while (spawned < g_s &&
           velo_thread_spawn(&th[spawned], hv_writer_main, &wr[spawned]) == 0) {
        spawned++;
    }
    if (spawned < g_s) {
        atomic_fetch_sub(&g_writing, g_s - spawned);
        atomic_store(&g_error, 1);
    }
    velo_thread_sleep_ns(1000000000ull);
    atomic_store(&hv_state, 1);
    double t0 = velo_get_monotonic_time();
    velo_thread_sleep_ns((uint64_t)(secs * 1e9));
    atomic_store(&hv_state, 2);
    double t1 = velo_get_monotonic_time();
    for (unsigned i = 0; i < spawned; i++) {
        velo_thread_join(&th[i]);
    }
    free(th);
    if (spawned < g_s) {
        return false;
    }

    velo_ptrie_commit_stats_t sum;
    memset(&sum, 0, sizeof(sum));
    static uint64_t lat[LAT_BUCKETS];
    memset(lat, 0, sizeof(lat));
    uint64_t ops = 0;
    double lo = 0;
    double hi = 0;
    for (unsigned i = 0; i < g_s; i++) {
        stats_add(&sum, &wr[i].st);
        for (unsigned b = 0; b < LAT_BUCKETS; b++) {
            lat[b] += wr[i].lat[b];
        }
        ops += wr[i].ops;
        double o = (double)wr[i].ops;
        lo = i == 0 || o < lo ? o : lo;
        hi = o > hi ? o : hi;
    }
    double sec = t1 - t0;
    stats_cols_t sc = stats_cols(&sum);
    c[COL_COMMITS_S] = (double)sum.commits / sec;
    c[COL_LOST] = sc.lost_per_commit;
    c[COL_MAXR] = (double)sum.max_retries;
    c[COL_BPR] = sc.bytes_per_retry;
    c[COL_REBASED] = 100.0 * sc.rebased_share;
    c[COL_GATE] = (double)sum.gate_waits / sec;
    c[COL_P50] = lat_quantile(lat, ops, 0.50);
    c[COL_P99] = lat_quantile(lat, ops, 0.99);
    c[COL_P999] = lat_quantile(lat, ops, 0.999);
    c[COL_MIN] = lo;
    c[COL_MAX] = hi;
    c[COL_PUB] = sum.commits > 0
                     ? 100.0 * (double)sum.published / (double)sum.commits
                     : 0;
    c[COL_BATCH] = sum.combine_batches > 0
                       ? (double)sum.combine_ops / (double)sum.combine_batches
                       : 0;
    c[COL_BATCHES_S] = (double)sum.combine_batches / sec;
    c[COL_YIELDS_S] = (double)sum.combine_yields / sec;
    c[COL_TENURE] = (double)sum.combine_max_tenure;
    uint64_t lost = sum.combine_merged + sum.combine_rebuilt;
    c[COL_MERGED] =
        lost > 0 ? 100.0 * (double)sum.combine_merged / (double)lost : 0;
    c[COL_ENGAGES_S] = (double)sum.combine_engages / sec;
    c[COL_DISENGAGES_S] = (double)sum.combine_disengages / sec;
    c[COL_CENSUS] =
        sum.combine_censuses > 0
            ? (double)sum.combine_census_writers / (double)sum.combine_censuses
            : 0;
    c[COL_HOME_MOVES] = (double)sum.combine_home_moves;
    return true;
}

/* The prefill, by every writer (each its slice of [0, P)). */
static bool
hv_prefill(hv_writer_t *wr)
{
    velo_thread_t *th = calloc(g_s, sizeof(*th));
    if (!th) {
        return false;
    }
    velo_scheduler_reset_ids();
    for (unsigned i = 0; i < g_s; i++) {
        wr[i].w = i;
        wr[i].from = hv_p * i / g_s;
        wr[i].to = hv_p * (i + 1) / g_s;
    }
    unsigned spawned = 0;
    writers_begin(g_s);
    while (spawned < g_s && velo_thread_spawn(&th[spawned], hv_prefill_main,
                                              &wr[spawned]) == 0) {
        spawned++;
    }
    if (spawned < g_s) {
        atomic_fetch_sub(&g_writing, g_s - spawned);
        atomic_store(&g_error, 1);
    }
    for (unsigned i = 0; i < spawned; i++) {
        velo_thread_join(&th[i]);
    }
    free(th);
    return atomic_load(&g_error) == 0 && velo_ptrie_count(hv_trie) == hv_p;
}

/* After the runs: every write the count saw is in the structure. */
static bool
hv_check(void)
{
    size_t present = 0;
    for (size_t i = 0; i < hv_p + hv_f; i++) {
        present += velo_ptrie_contains(hv_trie, hv_key(i)) ? 1 : 0;
    }
    size_t count = velo_ptrie_count(hv_trie);
    if (present != count || atomic_load(&g_error) != 0) {
        fprintf(stderr,
                "bench_ptrie_writers heavy: %zu keys present, count %zu "
                "(error %d)\n",
                present, count, atomic_load(&g_error));
        return false;
    }
    return true;
}

static int
run_heavy(int argc, char **argv)
{
    if (argc < 6) {
        fprintf(stderr, "usage: bench_ptrie_writers heavy int|str P S "
                        "uniform|hot [SECS [REPS]]\n");
        return 2;
    }
    hv_str = strcmp(argv[2], "str") == 0;
    hv_p = strtoull(argv[3], NULL, 10);
    unsigned s = (unsigned)strtoul(argv[4], NULL, 10);
    hv_hot = strcmp(argv[5], "hot") == 0;
    double secs = argc > 6 ? strtod(argv[6], NULL) : 10.0;
    unsigned reps = argc > 7 ? (unsigned)strtoul(argv[7], NULL, 10) : 5;
    if (hv_p < 4 * (size_t)HOT_N || s == 0 || s > 256 || reps == 0 ||
        reps > MAX_REPS || !(secs > 0)) {
        fprintf(stderr,
                "bench_ptrie_writers heavy: P >= %u, 1 <= S <= 256, "
                "1 <= REPS <= %u, SECS > 0\n",
                4 * HOT_N, MAX_REPS);
        return 2;
    }
    hv_f = hv_p / 4;
    g_s = s;
    if (!pin_init(g_pin_spec, s)) {
        return 2;
    }
    static const velo_ptrie_key_ops_t key_ops = {hv_hash, hv_eq, NULL, NULL};
    hv_trie = hv_str ? velo_ptrie_create_keyed(sizeof(uintptr_t), &key_ops,
                                               NULL, NULL)
                     : velo_ptrie_create();
    hv_writer_t *wr = calloc(s, sizeof(*wr));
    bool ok = hv_trie != NULL && wr != NULL &&
              (!hv_str || hv_make_strings(hv_p + hv_f));
    double t0 = velo_get_monotonic_time();
    ok = ok && hv_prefill(wr);
    if (ok) {
        printf("heavy %s P=%zu spare=%zu prefill %.1f s, mix 70%% replace / "
               "20%% insert / 10%% remove, %u x (1 s warm-up + %.1f s)\n",
               hv_str ? "str" : "int", hv_p, hv_f,
               velo_get_monotonic_time() - t0, reps, secs);
        hv_depth_histogram();
    }
    double cols[NCOLS][MAX_REPS];
    for (unsigned r = 0; ok && r < reps; r++) {
        double c[NCOLS] = {0};
        ok = hv_run(wr, secs, c);
        if (!ok) {
            break;
        }
        char what[16];
        snprintf(what, sizeof what, "run%u", r + 1);
        hv_print(what, c);
        for (unsigned k = 0; k < NCOLS; k++) {
            cols[k][r] = c[k];
        }
        fflush(stdout);
    }
    if (ok) {
        double med[NCOLS];
        for (unsigned k = 0; k < NCOLS; k++) {
            med[k] = median(cols[k], reps);
        }
        hv_print("median", med);
        printf("heavy peak RSS %zu KB\n", (size_t)velo_get_peak_rss_kb());
        ok = hv_check();
    } else {
        fprintf(stderr, "bench_ptrie_writers heavy: setup failed\n");
    }
    velo_ptrie_destroy(hv_trie);
    free(wr);
    if (hv_keys) {
        for (size_t i = 0; i < hv_p + hv_f; i++) {
            free(hv_keys[i]);
        }
        free((void *)hv_keys);
    }
    return ok ? 0 : 1;
}

/* Takes `--pin SPEC` out of argv, wherever it stands. */
static bool
take_pin_option(int *argc, char **argv)
{
    for (int i = 1; i < *argc; i++) {
        if (strcmp(argv[i], "--pin") != 0) {
            continue;
        }
        if (i + 1 >= *argc) {
            return false;
        }
        if (g_pin_spec != NULL) {
            return false;
        }
        g_pin_spec = argv[i + 1];
        for (int j = i; j + 2 < *argc; j++) {
            argv[j] = argv[j + 2];
        }
        *argc -= 2;
        i--;
    }
    return true;
}

int
main(int argc, char **argv)
{
    if (!take_pin_option(&argc, argv)) {
        fprintf(stderr, "bench_ptrie_writers: --pin needs exactly one value\n");
        return 2;
    }
    if (argc > 1 && strcmp(argv[1], "heavy") == 0) {
        return run_heavy(argc, argv);
    }
    unsigned s = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 4;
    size_t n = argc > 2 ? strtoull(argv[2], NULL, 10) : 20000;
    size_t m = argc > 3 ? strtoull(argv[3], NULL, 10) : 20000;
    wr_mode_t mode = WR_OWN;
    if (argc > 4 && strcmp(argv[4], "shared") == 0) {
        mode = WR_SHARED;
    } else if (argc > 4 && strcmp(argv[4], "hot") == 0) {
        mode = WR_HOT;
    }
    if (s == 0 || n == 0 || s > 256) {
        fprintf(stderr, "usage: bench_ptrie_writers [S N M [own|shared|hot]] "
                        "(1 <= S <= 256, N >= 1)\n"
                        "       bench_ptrie_writers heavy int|str P S "
                        "uniform|hot [SECS [REPS]]\n"
                        "       either form takes --pin "
                        "off|compact|spread|<cpu list>\n");
        return 2;
    }
    if (!pin_init(g_pin_spec, s)) {
        return 2;
    }
    return run_phases(s, n, m, mode);
}
