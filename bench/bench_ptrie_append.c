/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_append.c
 * @brief The `shared List` spike row (gitea #68 S5): append is a hot key.
 *
 * Usage: bench_ptrie_append shared|mutex|owner S N R [P]
 *   S threads, each N ops on one dense list prefilled with P elements
 *   (default 65536): R% of them read a random index below P, the rest
 *   append a value no other append stores. `shared` is a ptrie appended by
 *   velo_ptrie_append (the key re-derived from each snapshot's last entry);
 *   `mutex` a growable array behind one mutex; `owner` an owner thread
 *   polling one request slot per client (a spinning best case of the task +
 *   message control). Prints one line: Mops/s, and for `shared` the commit
 *   statistics summed over the threads. Afterwards the list must hold P +
 *   every append exactly once, each client's appends in its own order:
 *   else exit 1.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/ptrie.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "ptrie.c" // NOLINT(bugprone-suspicious-include)
#include "test_helpers.h"

enum { MAX_S = 64 };
typedef enum { M_SHARED, M_MUTEX, M_OWNER } mode_t_;

static mode_t_ g_mode;
static unsigned g_s;
static size_t g_n;
static unsigned g_r;
static size_t g_p;
static velo_ptrie_t *g_trie;
static atomic_uint g_ready;
static atomic_bool g_go;
static atomic_int g_error;
static double g_t1[MAX_S];
static velo_ptrie_commit_stats_t g_stats[MAX_S];

/* The mutex control. */
static velo_mutex_t *g_mu;
static uintptr_t *g_arr;
static size_t g_len;
static size_t g_cap;

/* The owner control: one slot per client. */
typedef struct {
    _Alignas(64) _Atomic uint64_t req; /* seq << 2 | op (1 get, 2 append) */
    uint64_t arg;
    _Atomic uint64_t done; /* seq of the last answered request */
    uint64_t result;
} slot_t;
static slot_t g_slots[MAX_S];
static atomic_bool g_owner_stop;

static uint64_t
xorshift(uint64_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

static bool
arr_push(uintptr_t v)
{
    if (g_len == g_cap) {
        size_t cap = g_cap ? g_cap * 2 : 1024;
        uintptr_t *a = realloc(g_arr, cap * sizeof *a);
        if (!a) {
            return false;
        }
        g_arr = a;
        g_cap = cap;
    }
    g_arr[g_len++] = v;
    return true;
}

static void *
owner_main(void *arg)
{
    (void)arg;
    uint64_t seen[MAX_S] = {0};
    while (!atomic_load_explicit(&g_owner_stop, memory_order_relaxed)) {
        for (unsigned w = 0; w < g_s; w++) {
            slot_t *sl = &g_slots[w];
            uint64_t r = atomic_load_explicit(&sl->req, memory_order_acquire);
            if ((r >> 2) == seen[w]) {
                continue;
            }
            seen[w] = r >> 2;
            if ((r & 3u) == 1u) {
                sl->result = g_arr[sl->arg];
            } else if (!arr_push((uintptr_t)sl->arg)) {
                atomic_store(&g_error, 1);
            }
            atomic_store_explicit(&sl->done, r >> 2, memory_order_release);
        }
    }
    return NULL;
}

/* One op of client @p w; @p seq its count of requests so far. */
static void
op(unsigned w, uint64_t *rng, uint64_t *seq, uint64_t *appended)
{
    uint64_t x = xorshift(rng);
    bool get = (unsigned)(x % 100) < g_r;
    uint64_t idx = (x >> 8) % g_p;
    uintptr_t v = ((uintptr_t)(w + 1) << 40) | (uintptr_t)*appended;
    volatile uintptr_t sink;
    switch (g_mode) {
    case M_SHARED:
        if (get) {
            sink = velo_ptrie_find(g_trie, idx, 0);
        } else if (velo_ptrie_append(g_trie, v, NULL) != 0) {
            atomic_store(&g_error, 1);
        }
        break;
    case M_MUTEX:
        velo_mutex_lock(g_mu);
        if (get) {
            sink = g_arr[idx];
        } else if (!arr_push(v)) {
            atomic_store(&g_error, 1);
        }
        velo_mutex_unlock(g_mu);
        break;
    case M_OWNER: {
        slot_t *sl = &g_slots[w];
        sl->arg = get ? idx : (uint64_t)v;
        ++*seq;
        atomic_store_explicit(&sl->req, *seq << 2 | (get ? 1u : 2u),
                              memory_order_release);
        while (atomic_load_explicit(&sl->done, memory_order_acquire) != *seq) {
            velo_thread_spin_pause();
        }
        sink = sl->result;
        break;
    }
    }
    (void)sink;
    if (!get) {
        ++*appended;
    }
}

static void *
client_main(void *arg)
{
    unsigned w = (unsigned)(uintptr_t)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (!sched) {
        atomic_store(&g_error, 1);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    velo_ptrie_commit_stats_reset();
    uint64_t rng = 0x9e3779b97f4a7c15ull * (w + 1);
    uint64_t seq = 0;
    uint64_t appended = 0;
    atomic_fetch_add(&g_ready, 1);
    while (!atomic_load(&g_go)) {
        velo_qsbr_quiescent(qid);
        velo_thread_spin_pause();
    }
    for (size_t i = 0; i < g_n; i++) {
        op(w, &rng, &seq, &appended);
        if ((i & 63) == 63) {
            velo_qsbr_quiescent(qid);
        }
    }
    g_t1[w] = velo_get_monotonic_time();
    velo_ptrie_commit_stats(&g_stats[w]);
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    for (int i = 0; i < 1000 && limbo && velo_qsbr_pending(limbo) > 0; i++) {
        (void)velo_qsbr_reclaim_quiescent(limbo, qid, (size_t)1 << 20);
        velo_thread_yield();
    }
    velo_qsbr_offline(qid);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* The check: P prefill words, then every client's appends in its order. */
typedef struct {
    uint64_t next_key;
    uint64_t next[MAX_S + 1];
    bool bad;
} check_t;

static bool
check_visit(uint64_t key, uintptr_t value, void *ctx)
{
    check_t *c = ctx;
    if (key != c->next_key++) {
        c->bad = true;
        return false;
    }
    uint64_t owner = value >> 40;
    if (owner > g_s || (value & ((1ull << 40) - 1)) != c->next[owner]++) {
        c->bad = true;
        return false;
    }
    return true;
}

static bool
check_all(uint64_t appends_total)
{
    check_t c;
    memset(&c, 0, sizeof c);
    if (g_mode == M_SHARED) {
        (void)velo_ptrie_walk(g_trie, check_visit, &c);
    } else {
        for (size_t i = 0; i < g_len && !c.bad; i++) {
            (void)check_visit(i, g_arr[i], &c);
        }
    }
    return !c.bad && c.next_key == g_p + appends_total && c.next[0] == g_p;
}

int
main(int argc, char **argv)
{
#if VELO_PTRIE_KB
    fprintf(stderr, "bench_ptrie_append: a K-bucket build refuses the "
                    "dense ops; skipping\n");
    return 77;
#endif
    if (argc < 5) {
        fprintf(stderr, "usage: %s shared|mutex|owner S N R [P]\n", argv[0]);
        return 2;
    }
    g_mode = strcmp(argv[1], "mutex") == 0   ? M_MUTEX
             : strcmp(argv[1], "owner") == 0 ? M_OWNER
                                             : M_SHARED;
    g_s = (unsigned)strtoul(argv[2], NULL, 10);
    g_n = (size_t)strtoull(argv[3], NULL, 10);
    g_r = (unsigned)strtoul(argv[4], NULL, 10);
    g_p = argc > 5 ? (size_t)strtoull(argv[5], NULL, 10) : 65536;
    if (g_s == 0 || g_s > MAX_S || g_p == 0) {
        return 2;
    }
    velo_scheduler_t *main_sched = velo_scheduler_create();
    velo_worker_attach(main_sched);
    g_trie = velo_ptrie_create();
    g_mu = velo_mutex_create();
    for (size_t i = 0; i < g_p; i++) {
        if (g_mode == M_SHARED) {
            uint64_t at = 0;
            if (velo_ptrie_append(g_trie, (uintptr_t)i, &at) != 0 || at != i) {
                fprintf(stderr, "prefill append %zu landed at %llu\n", i,
                        (unsigned long long)at);
                return 1;
            }
        } else if (!arr_push((uintptr_t)i)) {
            return 1;
        }
    }
    velo_thread_t owner;
    if (g_mode == M_OWNER) {
        velo_thread_spawn(&owner, owner_main, NULL);
    }
    velo_thread_t th[MAX_S];
    for (unsigned w = 0; w < g_s; w++) {
        velo_thread_spawn(&th[w], client_main, (void *)(uintptr_t)w);
    }
    while (atomic_load(&g_ready) < g_s) {
        velo_thread_yield();
    }
    double t0 = velo_get_monotonic_time();
    atomic_store(&g_go, true);
    for (unsigned w = 0; w < g_s; w++) {
        velo_thread_join(&th[w]);
    }
    if (g_mode == M_OWNER) {
        atomic_store(&g_owner_stop, true);
        velo_thread_join(&owner);
    }
    double t1 = t0;
    velo_ptrie_commit_stats_t sum;
    memset(&sum, 0, sizeof sum);
    for (unsigned w = 0; w < g_s; w++) {
        t1 = g_t1[w] > t1 ? g_t1[w] : t1;
        sum.commits += g_stats[w].commits;
        sum.lost_cas += g_stats[w].lost_cas;
        sum.published += g_stats[w].published;
        sum.combine_batches += g_stats[w].combine_batches;
        sum.combine_ops += g_stats[w].combine_ops;
        sum.combine_engages += g_stats[w].combine_engages;
    }
    /* Every client's appends: its op stream is replayed for the count. */
    uint64_t appends = 0;
    for (unsigned w = 0; w < g_s; w++) {
        uint64_t rng = 0x9e3779b97f4a7c15ull * (w + 1);
        for (size_t i = 0; i < g_n; i++) {
            if ((unsigned)(xorshift(&rng) % 100) >= g_r) {
                appends++;
            }
        }
    }
    bool ok = atomic_load(&g_error) == 0 && check_all(appends);
    double ops = (double)g_s * (double)g_n;
    printf("%s S=%u N=%zu R=%u P=%zu combine=%d: %.3f Mops/s appends=%llu "
           "commits=%llu lost_cas=%llu published=%llu batches=%llu "
           "batch_ops=%llu engages=%llu %s\n",
           argv[1], g_s, g_n, g_r, g_p, PT_COMBINE, ops / (t1 - t0) / 1e6,
           (unsigned long long)appends, (unsigned long long)sum.commits,
           (unsigned long long)sum.lost_cas, (unsigned long long)sum.published,
           (unsigned long long)sum.combine_batches,
           (unsigned long long)sum.combine_ops,
           (unsigned long long)sum.combine_engages, ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}
