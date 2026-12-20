/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_multiwriter.c
 * @brief Many writers on one ptrie: root CAS with rebase, and attempts.
 *
 * Eight threads, each owning a scheduler as a writer task's thread does,
 * write one trie at once and check exact totals: every lost CAS rebases, an
 * update's callback re-reads the key on each rebase (a stale read would lose
 * an increment), a key is removed by exactly one of its racing removers,
 * attempts' transfers conserve the sum (each re-run past one conflict takes
 * the commit gate), a check-then-insert claims each key exactly once,
 * single-op updates mixed with gated attempts lose nothing, a many-write
 * commit publishes whole under snapshot readers, a walk sees one snapshot
 * while writers commit, and a large bulk op completes under steady
 * single-op traffic. A KEYED trie
 * whose hash collides on purpose takes the sum and the removers too: every
 * write then rebuilds a shared collision bucket, and the trie's key
 * references (retained per stored key, released a grace period after its
 * removal) balance exactly.
 * Each writer reports quiescence and reclaims its own limbo as a scheduler's
 * slice boundary would, while readers run beside them. Run under TSan by
 * tools/tsan_cores.sh.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "unity.h"

/* The writer count; a build may set another (the 30-writer combining
 * variant). */
#ifndef MW_WRITERS
#define MW_WRITERS 8
#endif
/* The writers' op counts are divided by this, and MW_SINGLE_OPS_ONLY runs
 * only the update sum, the removers and the transfers: the 30-writer
 * combining variant keeps to those. */
#ifndef MW_OPS_DIV
#define MW_OPS_DIV 1
#endif
enum { WRITERS = MW_WRITERS, READERS = 2 };

static velo_ptrie_t *g_trie;
static atomic_int g_ready;
static atomic_int g_done;
static atomic_int g_readers_out;
static atomic_int g_error;
static atomic_size_t g_removed;
static atomic_size_t g_inserted;

/* The key word a reader probes for small int k: k itself in a plain trie. */
static uint64_t
probe_plain(uint64_t k)
{
    return k;
}

static uint64_t (*g_probe)(uint64_t k) = probe_plain;

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Wait for @p count to reach @p n: yield a few times, then sleep, so that
 * many waiting writers (30, under TSan, beside other tests) leave the cores
 * to the readers and the writers still working. */
static void
wait_for(atomic_int *count, int n)
{
    for (unsigned looks = 0; atomic_load(count) < n; looks++) {
        if (looks < 64) {
            velo_thread_yield();
        } else {
            velo_thread_sleep_ns(100000);
        }
    }
}

/* Start together, and keep every scheduler alive until all writers are done
 * and every reader is out: a scheduler's teardown frees its limbo at once. */
static void
barrier(atomic_int *count, int n)
{
    atomic_fetch_add(count, 1);
    wait_for(count, n);
}

typedef void (*work_fn)(unsigned writer, unsigned qid);

static work_fn g_work;

static void *
writer_main(void *arg)
{
    unsigned writer = (unsigned)(uintptr_t)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (!sched) {
        atomic_store(&g_error, 1);
        barrier(&g_ready, WRITERS);
        barrier(&g_done, WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_ready, WRITERS);
    g_work(writer, qid);
    velo_qsbr_offline(qid);
    barrier(&g_done, WRITERS);
    wait_for(&g_readers_out, READERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* A slice boundary: hold nothing, report quiescence, reclaim a batch. */
static void
slice_boundary(unsigned qid)
{
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    (void)velo_qsbr_reclaim_quiescent(limbo, qid, VELO_QSBR_RECLAIM_BATCH);
}

static void *
reader_main(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    velo_qsbr_online(id);
    while (atomic_load(&g_done) < WRITERS) {
        for (uint64_t k = 0; k < 64; k++) {
            (void)velo_ptrie_find(g_trie, g_probe(k), 0);
        }
        velo_qsbr_quiescent(id);
    }
    velo_qsbr_offline(id);
    atomic_fetch_add(&g_readers_out, 1);
    return NULL;
}

static void
run(work_fn work)
{
    velo_scheduler_reset_ids();
    g_work = work;
    atomic_store(&g_ready, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_readers_out, 0);
    atomic_store(&g_error, 0);
    velo_thread_t writers[WRITERS];
    velo_thread_t readers[READERS];
    for (unsigned r = 0; r < READERS; r++) {
        /* Reader ids above every scheduler's. */
        velo_thread_spawn(&readers[r], reader_main,
                          (void *)(uintptr_t)(WRITERS + 16 + r));
    }
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_spawn(&writers[w], writer_main, (void *)(uintptr_t)w);
    }
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_join(&writers[w]);
    }
    for (unsigned r = 0; r < READERS; r++) {
        velo_thread_join(&readers[r]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
}

/* ---- dense appends and pops (a `shared List`) ---- */

/* Each writer appends three values for every pop: an append's index is the
 * last key + 1 of the snapshot it commits on, so none is lost or taken
 * twice, and a pop takes each value at most once. */
enum { DENSE_OPS = 4000 / MW_OPS_DIV };

static uintptr_t g_dense_popped[WRITERS][DENSE_OPS];
static unsigned g_dense_npopped[WRITERS];

static uintptr_t
dense_value(unsigned writer, unsigned i)
{
    return ((uintptr_t)(writer + 1) << 24) | i;
}

static void
dense_work(unsigned writer, unsigned qid)
{
    unsigned appended = 0;
    g_dense_npopped[writer] = 0;
    for (unsigned i = 0; i < DENSE_OPS; i++) {
        if (i % 4 == 3) {
            uintptr_t v = 0;
            int rc = velo_ptrie_pop(g_trie, &v);
            if (rc < 0) {
                atomic_store(&g_error, 1);
            } else if (rc == 1) {
                g_dense_popped[writer][g_dense_npopped[writer]++] = v;
            }
        } else if (velo_ptrie_append(g_trie, dense_value(writer, appended++),
                                     NULL) != 0) {
            atomic_store(&g_error, 1);
        }
        if ((i & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

typedef struct {
    uint64_t next_key;
    unsigned char *seen; /* [writer * DENSE_OPS + i] */
    bool bad;
} dense_check_t;

static bool
dense_mark(dense_check_t *c, uintptr_t v)
{
    unsigned w = (unsigned)(v >> 24) - 1;
    unsigned i = (unsigned)(v & 0xffffffu);
    if (w >= WRITERS || i >= DENSE_OPS || c->seen[w * DENSE_OPS + i]++) {
        c->bad = true;
        return false;
    }
    return true;
}

static bool
dense_visit(uint64_t key, uintptr_t value, void *ctx)
{
    dense_check_t *c = ctx;
    if (key != c->next_key++) {
        c->bad = true;
        return false;
    }
    return dense_mark(c, value);
}

void
test_appends_take_unique_indices_under_eight_writers(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    run(dense_work);
    dense_check_t c = {0, calloc((size_t)WRITERS * DENSE_OPS, 1), false};
    TEST_ASSERT_NOT_NULL(c.seen);
    /* The keys are 0..len-1; every value is in the list or popped, once. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_walk(g_trie, dense_visit, &c));
    TEST_ASSERT_FALSE(c.bad);
    size_t popped = 0;
    for (unsigned w = 0; w < WRITERS; w++) {
        for (unsigned i = 0; i < g_dense_npopped[w]; i++) {
            TEST_ASSERT_TRUE(dense_mark(&c, g_dense_popped[w][i]));
        }
        popped += g_dense_npopped[w];
    }
    size_t appends = (size_t)WRITERS * (DENSE_OPS - DENSE_OPS / 4);
    for (size_t k = 0; k < (size_t)WRITERS * DENSE_OPS; k++) {
        unsigned i = (unsigned)(k % DENSE_OPS);
        bool appended = i < DENSE_OPS - DENSE_OPS / 4;
        TEST_ASSERT_EQUAL(appended ? 1 : 0, c.seen[k]);
    }
    TEST_ASSERT_EQUAL_UINT64(appends - popped, c.next_key);
    TEST_ASSERT_EQUAL_size_t(appends - popped, velo_ptrie_count(g_trie));
    free(c.seen);
    velo_ptrie_destroy(g_trie);
}

/* Each writer alternates a single append with a run of three appended in
 * one commit (velo_ptrie_append_many): a run lands on consecutive indices,
 * whatever lands around it, and nothing is lost or taken twice. A value is
 * (writer + 1) << 24 | position << 20 | seq, position 1..3 within a run and
 * 0 for a single append. */
enum { RUN_ROUNDS = 400 / MW_OPS_DIV, RUN_PER_ROUND = 4 };

static uintptr_t
run_value(unsigned writer, unsigned position, unsigned seq)
{
    return ((uintptr_t)(writer + 1) << 24) | ((uintptr_t)position << 20) | seq;
}

static void
runs_work(unsigned writer, unsigned qid)
{
    unsigned seq = 0;
    for (unsigned i = 0; i < RUN_ROUNDS; i++) {
        uintptr_t run3[3];
        for (unsigned p = 0; p < 3; p++) {
            run3[p] = run_value(writer, p + 1, seq + 1 + p);
        }
        if (velo_ptrie_append(g_trie, run_value(writer, 0, seq), NULL) != 0 ||
            velo_ptrie_append_many(g_trie, run3, 3) != 0) {
            atomic_store(&g_error, 1);
        }
        seq += RUN_PER_ROUND;
        if ((i & 15) == 0) {
            slice_boundary(qid);
        }
    }
}

typedef struct {
    uint64_t next_key;
    uintptr_t *values; /* by index */
    bool bad;
} runs_check_t;

static bool
runs_visit(uint64_t key, uintptr_t value, void *ctx)
{
    runs_check_t *c = ctx;
    if (key != c->next_key++ ||
        key >= (uint64_t)WRITERS * RUN_ROUNDS * RUN_PER_ROUND) {
        c->bad = true;
        return false;
    }
    c->values[key] = value;
    return true;
}

void
test_append_runs_land_whole_under_eight_writers(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    run(runs_work);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    size_t total = (size_t)WRITERS * RUN_ROUNDS * RUN_PER_ROUND;
    runs_check_t c = {0, calloc(total, sizeof(uintptr_t)), false};
    unsigned char *seen = calloc(total, 1);
    TEST_ASSERT_NOT_NULL(c.values);
    TEST_ASSERT_NOT_NULL(seen);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_walk(g_trie, runs_visit, &c));
    TEST_ASSERT_FALSE(c.bad);
    TEST_ASSERT_EQUAL_UINT64(total, c.next_key);
    for (size_t k = 0; k < total; k++) {
        uintptr_t v = c.values[k];
        unsigned w = (unsigned)(v >> 24) - 1;
        unsigned position = (unsigned)(v >> 20) & 0xfu;
        unsigned seq = (unsigned)(v & 0xfffffu);
        TEST_ASSERT_TRUE(w < WRITERS && seq < RUN_ROUNDS * RUN_PER_ROUND);
        TEST_ASSERT_EQUAL(0, seen[w * RUN_ROUNDS * RUN_PER_ROUND + seq]++);
        if (position == 1) {
            /* The run's other two follow it at once. */
            TEST_ASSERT_TRUE(k + 2 < total);
            TEST_ASSERT_EQUAL_UINT64(run_value(w, 2, seq + 1), c.values[k + 1]);
            TEST_ASSERT_EQUAL_UINT64(run_value(w, 3, seq + 2), c.values[k + 2]);
        }
    }
    free(seen);
    free(c.values);
    velo_ptrie_destroy(g_trie);
}

/* Eight writers add one to elements of a 4-element dense trie by
 * velo_ptrie_update_at, half of them by a negative index: every increment
 * lands, and nothing is inserted. */
enum { AT_SLOTS = 4, AT_OPS = 4000 / MW_OPS_DIV / AT_SLOTS * AT_SLOTS };

static bool
at_add_one(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)ctx;
    (void)present;
    *out = old + 1;
    return true;
}

static void
update_at_work(unsigned writer, unsigned qid)
{
    for (unsigned i = 0; i < AT_OPS; i++) {
        int64_t slot = (int64_t)((i + writer) % AT_SLOTS);
        int64_t index = (i & 1) ? slot : slot - AT_SLOTS;
        if (velo_ptrie_update_at(g_trie, index, at_add_one, NULL) != 1) {
            atomic_store(&g_error, 1);
        }
        if ((i & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

void
test_update_at_sum_is_exact_under_eight_writers(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (unsigned k = 0; k < AT_SLOTS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(g_trie, 0, NULL));
    }
    run(update_at_work);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    uintptr_t sum = 0;
    for (uint64_t k = 0; k < AT_SLOTS; k++) {
        uintptr_t v = velo_ptrie_find(g_trie, k, 0);
        TEST_ASSERT_EQUAL_UINT64((uint64_t)WRITERS * AT_OPS / AT_SLOTS, v);
        sum += v;
    }
    TEST_ASSERT_EQUAL_UINT64((uint64_t)WRITERS * AT_OPS, sum);
    TEST_ASSERT_EQUAL_size_t(AT_SLOTS, velo_ptrie_count(g_trie));
    velo_ptrie_destroy(g_trie);
}

/* ---- the CAS-rebase sum ---- */

enum { SUM_KEYS = 4, SUM_OPS = 20000 / MW_OPS_DIV };

static bool
add_one(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)ctx;
    *out = (present ? old : 0) + 1;
    return true;
}

static void
sum_work(unsigned writer, unsigned qid)
{
    for (unsigned i = 0; i < SUM_OPS; i++) {
        uint64_t k = (writer + i) % SUM_KEYS;
        if (velo_ptrie_update(g_trie, k, add_one, NULL) != 1) {
            atomic_store(&g_error, 1);
        }
        if ((i & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

/* The updates sum_work makes to key @p k over every writer. */
static uintptr_t
sum_ops_on(uint64_t k)
{
    uintptr_t n = 0;
    for (unsigned w = 0; w < WRITERS; w++) {
        for (unsigned i = 0; i < SUM_OPS; i++) {
            n += (w + i) % SUM_KEYS == k;
        }
    }
    return n;
}

void
test_update_sum_is_exact_under_eight_writers(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    run(sum_work);
    uintptr_t sum = 0;
    for (uint64_t k = 0; k < SUM_KEYS; k++) {
        sum += velo_ptrie_find(g_trie, k, 0);
    }
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)WRITERS * SUM_OPS, sum);
    TEST_ASSERT_EQUAL_size_t(SUM_KEYS, velo_ptrie_count(g_trie));
    velo_ptrie_destroy(g_trie);
}

/* ---- removers racing for the same keys, inserters beside them ---- */

enum { RM_KEYS = 4000 / MW_OPS_DIV };

static uint64_t
rm_key(uint64_t i)
{
    uint64_t x = i * 0x9e3779b97f4a7c15ull;
    return x ^ (x >> 29);
}

static void
remove_work(unsigned writer, unsigned qid)
{
    /* Every writer tries to remove every key, from its own starting point;
     * odd writers also insert keys of their own, so removals collapse and
     * inserts split around each other. */
    for (unsigned j = 0; j < RM_KEYS; j++) {
        uint64_t i = (j + writer * (RM_KEYS / WRITERS)) % RM_KEYS;
        int rc = velo_ptrie_remove(g_trie, rm_key(i));
        if (rc < 0) {
            atomic_store(&g_error, 1);
        }
        if (rc == 1) {
            atomic_fetch_add(&g_removed, 1);
        }
        if (writer & 1) {
            uint64_t own = rm_key(RM_KEYS + writer * RM_KEYS + j);
            if (velo_ptrie_insert(g_trie, own, 1) != 0) {
                atomic_store(&g_error, 1);
            }
            atomic_fetch_add(&g_inserted, 1);
        }
        if ((j & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

void
test_each_key_is_removed_once_under_eight_writers(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t i = 0; i < RM_KEYS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, rm_key(i), i + 1));
    }
    while (velo_ptrie_pending(g_trie) > 0) {
        (void)velo_ptrie_reclaim(g_trie);
    }
    atomic_store(&g_removed, 0);
    atomic_store(&g_inserted, 0);
    run(remove_work);
    TEST_ASSERT_EQUAL_size_t(RM_KEYS, atomic_load(&g_removed));
    size_t inserted = atomic_load(&g_inserted);
    TEST_ASSERT_EQUAL_size_t(inserted, velo_ptrie_count(g_trie));
    for (uint64_t i = 0; i < RM_KEYS; i++) {
        TEST_ASSERT_FALSE(velo_ptrie_contains(g_trie, rm_key(i)));
    }
    for (unsigned w = 1; w < WRITERS; w += 2) {
        for (unsigned j = 0; j < RM_KEYS; j++) {
            TEST_ASSERT_TRUE(
                velo_ptrie_contains(g_trie, rm_key(RM_KEYS + w * RM_KEYS + j)));
        }
    }
    velo_ptrie_destroy(g_trie);
}

/* ---- the count is one snapshot's ---- */

/* Writers in pairs: the even one inserts fresh keys, the odd one removes
 * each as soon as it sees it, then reads the count. Every snapshot holds
 * the CNT_BASE prefilled keys, so a count read from one is never below
 * CNT_BASE; a count adjusted after the publish could be (the removal's
 * decrement landing before the insert's increment). */
enum { CNT_BASE = 1000, CNT_KEYS = 4000 / MW_OPS_DIV };

static atomic_size_t g_count_low;

static uint64_t
cnt_key(unsigned pair, unsigned i)
{
    return ((uint64_t)(pair + 1) << 40) | ((uint64_t)i << 1) | 1u;
}

static void
count_work(unsigned writer, unsigned qid)
{
    unsigned pair = writer / 2;
    for (unsigned i = 0; i < CNT_KEYS; i++) {
        uint64_t k = cnt_key(pair, i);
        if (writer % 2 == 0) {
            if (velo_ptrie_insert(g_trie, k, i + 1) != 0) {
                atomic_store(&g_error, 1);
            }
        } else {
            while (!velo_ptrie_contains(g_trie, k)) {
                if (atomic_load(&g_error) != 0) {
                    return; /* its inserter failed: nothing will come */
                }
                velo_qsbr_quiescent(qid);
            }
            if (velo_ptrie_remove(g_trie, k) != 1) {
                atomic_store(&g_error, 1);
            }
            if (velo_ptrie_count(g_trie) < CNT_BASE) {
                atomic_fetch_add(&g_count_low, 1);
            }
        }
        if ((i & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

void
test_count_is_one_snapshots_under_eight_writers(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t i = 0; i < CNT_BASE; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, i << 1, i + 1));
    }
    atomic_store(&g_count_low, 0);
    run(count_work);
    TEST_ASSERT_EQUAL_size_t(0, atomic_load(&g_count_low));
    TEST_ASSERT_EQUAL_size_t(CNT_BASE, velo_ptrie_count(g_trie));
    velo_ptrie_destroy(g_trie);
}

/* ---- attempts: transfers conserve the sum, check-then-insert inserts once */

enum {
    ACCOUNTS = 16,
    BALANCE = 1000,
    TRANSFERS = 3000 / MW_OPS_DIV,
    CLAIMS = 2000 / MW_OPS_DIV
};

static atomic_size_t g_claimed;
static atomic_size_t g_conflicts;

static void
transfer_work(unsigned writer, unsigned qid)
{
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (!a) {
        atomic_store(&g_error, 1);
        return;
    }
    uint64_t rng = 0x9e3779b97f4a7c15ull * (writer + 1);
    for (unsigned i = 0; i < TRANSFERS; i++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint64_t from = rng % ACCOUNTS;
        uint64_t to = (from + 1 + (rng >> 8) % (ACCOUNTS - 1)) % ACCOUNTS;
        uintptr_t amount = 1 + (uintptr_t)((rng >> 16) % 50);
        int rc = -1;
        do {
            if (velo_ptrie_attempt_begin(a) != 0) {
                atomic_store(&g_error, 1);
                break;
            }
            uintptr_t f = velo_ptrie_attempt_find(a, from, 0);
            uintptr_t t = velo_ptrie_attempt_find(a, to, 0);
            if (f >= amount) {
                if (velo_ptrie_attempt_insert(a, from, f - amount) != 0 ||
                    velo_ptrie_attempt_insert(a, to, t + amount) != 0) {
                    atomic_store(&g_error, 1);
                }
            }
            rc = velo_ptrie_attempt_commit(a);
            if (rc == VELO_PTRIE_CONFLICT) {
                atomic_fetch_add(&g_conflicts, 1);
            }
        } while (rc == VELO_PTRIE_CONFLICT);
        if (rc < 0) {
            atomic_store(&g_error, 1);
        }
        if ((i & 31) == 0) {
            slice_boundary(qid);
        }
    }
    velo_ptrie_attempt_destroy(a);
}

static void
transfers_on(velo_ptrie_t *trie)
{
    g_trie = trie;
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < ACCOUNTS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, k, BALANCE));
    }
    atomic_store(&g_conflicts, 0);
    run(transfer_work);
    uintptr_t sum = 0;
    for (uint64_t k = 0; k < ACCOUNTS; k++) {
        sum += velo_ptrie_find(g_trie, k, 0);
    }
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)ACCOUNTS * BALANCE, sum);
    TEST_ASSERT_EQUAL_size_t(ACCOUNTS, velo_ptrie_count(g_trie));
    /* Conflicts depend on how the OS interleaves the writers; print them
     * rather than assert (the gate path is pinned by test_ptrie_attempt). */
    printf("transfers: %zu conflicts\n", atomic_load(&g_conflicts));
    velo_ptrie_destroy(g_trie);
}

void
test_transfers_conserve_the_sum_under_eight_writers(void)
{
    transfers_on(velo_ptrie_create());
}

/* Attempts and single ops on one trie: odd writers transfer between the
 * accounts (their re-runs take the gate), even writers increment a counter
 * key by single-op updates, which must wait out every held gate. */
enum { COUNTER_KEY = 1000, COUNTER_OPS = 5000 / MW_OPS_DIV };

static void
mixed_work(unsigned writer, unsigned qid)
{
    if (writer & 1) {
        transfer_work(writer, qid);
        return;
    }
    for (unsigned i = 0; i < COUNTER_OPS; i++) {
        if (velo_ptrie_update(g_trie, COUNTER_KEY, add_one, NULL) != 1) {
            atomic_store(&g_error, 1);
        }
        if ((i & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

/* ---- batches publish whole under concurrent snapshot readers ----
 * Even writers write their own 64-key block and a 64-key block every writer
 * shares, each round all to one value, in ONE commit (a write-only attempt,
 * an insert_many, or writer 0's update_from), over a 20k-key trie whose
 * upper nodes are full (so a commit builds its writes on shared paths, in
 * place on the nodes it created). Odd writers read every block from one
 * snapshot (a read-only attempt): a block whose keys disagree is a
 * half-published batch. */
enum { BATCH_KEYS = 64, BATCH_ROUNDS = 300, BATCH_FILL = 20000 };
enum { BATCH_SHARED = 99 };

static uint64_t
batch_key(uint64_t block, uint64_t j)
{
    uint64_t x = block * 1000003u + j + 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    return x ^ (x >> 31);
}

/* Writer 0's update_from operand: its blocks plus BATCH_FILLER keys of its
 * own, so the op is large enough to take the merge walk. */
enum { BATCH_FILLER = 4000 };

/* Both blocks of @p writer and BATCH_FILLER own keys to @p v in one
 * update_from. */
static int
batch_update_from(unsigned writer, const uint64_t *keys, uintptr_t v)
{
    velo_ptrie_t *src = velo_ptrie_create();
    int rc = src ? 0 : -1;
    for (unsigned j = 0; rc == 0 && j < 2 * BATCH_KEYS; j++) {
        rc = velo_ptrie_insert(src, keys[j], v);
    }
    for (uint64_t j = 0; rc == 0 && j < BATCH_FILLER; j++) {
        rc = velo_ptrie_insert(src, batch_key(1000 + writer, j), v);
    }
    if (rc == 0) {
        rc = velo_ptrie_update_from(g_trie, src);
    }
    velo_ptrie_destroy(src);
    return rc;
}

/* One round of even @p writer: both its blocks to one value, one commit:
 * an attempt, an insert_many, or (writer 0) a merge-walk update_from. */
static void
batch_write(velo_ptrie_attempt_t *a, unsigned writer, unsigned round)
{
    uint64_t keys[2 * BATCH_KEYS];
    uintptr_t vals[2 * BATCH_KEYS];
    uintptr_t v = ((uintptr_t)writer << 20) | round;
    for (uint64_t j = 0; j < BATCH_KEYS; j++) {
        keys[j] = batch_key(writer, j);
        keys[BATCH_KEYS + j] = batch_key(BATCH_SHARED, j);
        vals[j] = vals[BATCH_KEYS + j] = v;
    }
    if (round % 3 == 0) {
        if (velo_ptrie_insert_many(g_trie, keys, vals,
                                   (size_t)2 * BATCH_KEYS) != 0) {
            atomic_store(&g_error, 1);
        }
        return;
    }
    if (round % 3 == 1 && writer == 0) {
        if (batch_update_from(writer, keys, v) != 0) {
            atomic_store(&g_error, 1);
        }
        return;
    }
    int rc;
    do {
        rc = velo_ptrie_attempt_begin(a);
        for (unsigned j = 0; rc == 0 && j < 2 * BATCH_KEYS; j++) {
            rc = velo_ptrie_attempt_insert(a, keys[j], v);
        }
        rc = rc == 0 ? velo_ptrie_attempt_commit(a) : -1;
    } while (rc == VELO_PTRIE_CONFLICT);
    if (rc != VELO_PTRIE_COMMITTED) {
        atomic_store(&g_error, 1);
    }
}

/* Every block, read from one snapshot, holds one value throughout. */
static void
batch_check(velo_ptrie_attempt_t *a)
{
    if (velo_ptrie_attempt_begin(a) != 0) {
        atomic_store(&g_error, 1);
        return;
    }
    for (uint64_t block = 0; block <= WRITERS; block += 2) {
        uint64_t b = block == WRITERS ? BATCH_SHARED : block;
        uintptr_t first = velo_ptrie_attempt_find(a, batch_key(b, 0), 0);
        for (uint64_t j = 1; j < BATCH_KEYS; j++) {
            if (velo_ptrie_attempt_find(a, batch_key(b, j), 0) != first) {
                atomic_store(&g_error, 2);
            }
        }
    }
    velo_ptrie_attempt_abort(a);
}

static void
batch_work(unsigned writer, unsigned qid)
{
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (!a) {
        atomic_store(&g_error, 1);
        return;
    }
    for (unsigned r = 1; r <= BATCH_ROUNDS; r++) {
        if ((writer & 1) == 0) {
            batch_write(a, writer, r);
        } else {
            batch_check(a);
        }
        slice_boundary(qid);
    }
    velo_ptrie_attempt_destroy(a);
}

void
test_batches_publish_whole_under_readers(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < BATCH_FILL; k++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(g_trie, batch_key(7777, k), (uintptr_t)k + 1));
    }
    run(batch_work);
    for (uint64_t k = 0; k < BATCH_FILL; k += 97) {
        TEST_ASSERT_EQUAL_UINT64(
            k + 1, velo_ptrie_find(g_trie, batch_key(7777, k), 0));
    }
    velo_ptrie_destroy(g_trie);
}

/* ---- a large bulk op completes under steady single-op traffic ----
 * Writer 0 runs large bulk ops on a 20k-key trie (an update_from the merge
 * walk builds, a difference_from that rebuilds the trie) while every other
 * writer inserts and removes its own keys one at a time without pause. A
 * bulk op whose CAS loses re-runs behind the commit gate, so each one
 * commits while the traffic runs (about 6k writes per writer in a Debug
 * build); without the gate rule a build of milliseconds loses to writes of
 * microseconds, and the traffic gives up at its bound (g_error 3). The
 * bound is in writes as well as time: a starved bulk op holds every
 * writer's limbo back, so unbounded traffic would grow without limit. */
enum { GATE_FILL = 20000, GATE_OPERAND = 5000, GATE_ROUNDS = 6 };
enum { GATE_TRAFFIC_MAX = 150000 };
#define GATE_DEADLINE_S 60.0

static atomic_int g_bulk_done;

static void
gate_work(unsigned writer, unsigned qid)
{
    if (writer != 0) {
        double start = velo_get_monotonic_time();
        for (uint64_t i = 0; !atomic_load(&g_bulk_done); i++) {
            uint64_t k = batch_key(3000 + writer, i % 512);
            if (velo_ptrie_insert(g_trie, k, (uintptr_t)i + 1) != 0 ||
                velo_ptrie_remove(g_trie, k) < 0) {
                atomic_store(&g_error, 1);
            }
            slice_boundary(qid);
            if (i >= GATE_TRAFFIC_MAX ||
                ((i & 1023) == 0 &&
                 velo_get_monotonic_time() - start > GATE_DEADLINE_S)) {
                atomic_store(&g_error, 3);
                break;
            }
        }
        return;
    }
    velo_ptrie_t *src = velo_ptrie_create();
    for (uint64_t j = 0; src && j < GATE_OPERAND; j++) {
        if (velo_ptrie_insert(src, batch_key(5555, j), j + 1) != 0) {
            atomic_store(&g_error, 1);
        }
    }
    for (unsigned r = 0; src && r < GATE_ROUNDS; r++) {
        if (velo_ptrie_update_from(g_trie, src) != 0) {
            atomic_store(&g_error, 1);
        }
        for (uint64_t j = 0; j < GATE_OPERAND; j += 7) {
            if (velo_ptrie_find(g_trie, batch_key(5555, j), 0) != j + 1) {
                atomic_store(&g_error, 4);
            }
        }
        slice_boundary(qid);
        if (velo_ptrie_difference_from(g_trie, src) != 0) {
            atomic_store(&g_error, 1);
        }
        for (uint64_t j = 0; j < GATE_OPERAND; j += 7) {
            if (velo_ptrie_contains(g_trie, batch_key(5555, j))) {
                atomic_store(&g_error, 4);
            }
        }
        slice_boundary(qid);
    }
    if (!src) {
        atomic_store(&g_error, 1);
    }
    velo_ptrie_destroy(src);
    atomic_store(&g_bulk_done, 1);
}

void
test_bulk_ops_complete_under_single_op_traffic(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < GATE_FILL; k++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(g_trie, batch_key(7777, k), (uintptr_t)k + 1));
    }
    atomic_store(&g_bulk_done, 0);
    run(gate_work);
    for (uint64_t k = 0; k < GATE_FILL; k += 97) {
        TEST_ASSERT_EQUAL_UINT64(
            k + 1, velo_ptrie_find(g_trie, batch_key(7777, k), 0));
    }
    velo_ptrie_destroy(g_trie);
}

/* ---- a walk sees one snapshot while writers commit ----
 * Even writers each round write their own 64-key block and the 64-key
 * block every writer shares to one value in ONE commit (an insert_many or
 * an attempt), or remove their own block in one attempt. Odd writers walk
 * the whole trie (velo_ptrie_walk) between slice boundaries: a block whose
 * keys disagree, or a block neither whole nor gone, is a walk that reached
 * past its snapshot. A value's top byte names its block (0: the fill). */
enum { WALK_KEYS = 64, WALK_ROUNDS = 200, WALK_FILL = 4000 };
enum { WALK_SHARED_TAG = 100, WALK_TAGS = 256 };

static uintptr_t
walk_value(unsigned tag, unsigned writer, unsigned round)
{
    return ((uintptr_t)tag << 24) | ((uintptr_t)writer << 16) | round;
}

static void
walk_write(velo_ptrie_attempt_t *a, unsigned writer, unsigned round)
{
    uint64_t keys[2 * WALK_KEYS];
    uintptr_t vals[2 * WALK_KEYS];
    for (uint64_t j = 0; j < WALK_KEYS; j++) {
        keys[j] = batch_key(200 + writer, j);
        keys[WALK_KEYS + j] = batch_key(299, j);
        vals[j] = walk_value(1 + writer, writer, round);
        vals[WALK_KEYS + j] = walk_value(WALK_SHARED_TAG, writer, round);
    }
    if (round % 4 == 0) {
        if (velo_ptrie_insert_many(g_trie, keys, vals, (size_t)2 * WALK_KEYS) !=
            0) {
            atomic_store(&g_error, 1);
        }
        return;
    }
    bool drop = round % 4 == 3; /* own block only */
    unsigned n = drop ? WALK_KEYS : 2 * WALK_KEYS;
    int rc;
    do {
        rc = velo_ptrie_attempt_begin(a);
        for (unsigned j = 0; rc == 0 && j < n; j++) {
            rc = drop ? (velo_ptrie_attempt_remove(a, keys[j]) < 0 ? -1 : 0)
                      : velo_ptrie_attempt_insert(a, keys[j], vals[j]);
        }
        rc = rc == 0 ? velo_ptrie_attempt_commit(a) : -1;
    } while (rc == VELO_PTRIE_CONFLICT);
    if (rc != VELO_PTRIE_COMMITTED) {
        atomic_store(&g_error, 1);
    }
}

typedef struct {
    uintptr_t first[WALK_TAGS];
    unsigned count[WALK_TAGS];
    bool torn;
} walk_tally_t;

static bool
walk_tally(uint64_t key, uintptr_t value, void *ctx)
{
    (void)key;
    walk_tally_t *t = ctx;
    unsigned tag = (unsigned)(value >> 24);
    if (tag == 0) {
        t->count[0]++;
        return true;
    }
    if (tag >= WALK_TAGS) {
        t->torn = true;
        return false;
    }
    if (t->count[tag]++ == 0) {
        t->first[tag] = value;
    } else if (t->first[tag] != value) {
        t->torn = true;
    }
    return true;
}

static void
walk_check(void)
{
    walk_tally_t t = {.torn = false};
    if (velo_ptrie_walk(g_trie, walk_tally, &t) != 0) {
        atomic_store(&g_error, 1);
        return;
    }
    if (t.count[0] != WALK_FILL) {
        t.torn = true;
    }
    for (unsigned tag = 1; tag < WALK_TAGS; tag++) {
        if (t.count[tag] != 0 && t.count[tag] != WALK_KEYS) {
            t.torn = true;
        }
    }
    if (t.torn) {
        atomic_store(&g_error, 2);
    }
}

static void
walk_work(unsigned writer, unsigned qid)
{
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (!a) {
        atomic_store(&g_error, 1);
        return;
    }
    for (unsigned r = 1; r <= WALK_ROUNDS; r++) {
        if ((writer & 1) == 0) {
            walk_write(a, writer, r);
        } else {
            walk_check();
        }
        slice_boundary(qid);
    }
    velo_ptrie_attempt_destroy(a);
}

void
test_walks_see_one_snapshot_under_writers(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < WALK_FILL; k++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(g_trie, batch_key(7777, k), (uintptr_t)k + 1));
    }
    run(walk_work);
    walk_check();
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    velo_ptrie_destroy(g_trie);
}

void
test_attempts_and_single_ops_mix(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    for (uint64_t k = 0; k < ACCOUNTS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, k, BALANCE));
    }
    run(mixed_work);
    uintptr_t sum = 0;
    for (uint64_t k = 0; k < ACCOUNTS; k++) {
        sum += velo_ptrie_find(g_trie, k, 0);
    }
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)ACCOUNTS * BALANCE, sum);
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)(WRITERS / 2) * COUNTER_OPS,
                             velo_ptrie_find(g_trie, COUNTER_KEY, 0));
    velo_ptrie_destroy(g_trie);
}

static void
claim_work(unsigned writer, unsigned qid)
{
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (!a) {
        atomic_store(&g_error, 1);
        return;
    }
    for (unsigned i = 0; i < CLAIMS; i++) {
        uint64_t k = (i + writer * 7) % CLAIMS;
        bool claimed = false;
        int rc = -1;
        do {
            claimed = false;
            if (velo_ptrie_attempt_begin(a) != 0) {
                atomic_store(&g_error, 1);
                break;
            }
            if (velo_ptrie_attempt_find(a, k, 0) == 0) {
                claimed = true;
                if (velo_ptrie_attempt_insert(a, k, writer + 1) != 0) {
                    atomic_store(&g_error, 1);
                }
            }
            rc = velo_ptrie_attempt_commit(a);
        } while (rc == VELO_PTRIE_CONFLICT);
        if (rc < 0) {
            atomic_store(&g_error, 1);
        }
        if (claimed) {
            atomic_fetch_add(&g_claimed, 1);
        }
        if ((i & 31) == 0) {
            slice_boundary(qid);
        }
    }
    velo_ptrie_attempt_destroy(a);
}

static void
claims_on(velo_ptrie_t *trie)
{
    g_trie = trie;
    TEST_ASSERT_NOT_NULL(g_trie);
    atomic_store(&g_claimed, 0);
    run(claim_work);
    TEST_ASSERT_EQUAL_size_t(CLAIMS, atomic_load(&g_claimed));
    TEST_ASSERT_EQUAL_size_t(CLAIMS, velo_ptrie_count(g_trie));
    velo_ptrie_destroy(g_trie);
}

void
test_check_then_insert_claims_each_key_once(void)
{
    claims_on(velo_ptrie_create());
}

/* ---- a keyed trie under a colliding hash ---- */

static uint64_t
mix64(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    return x ^ (x >> 33);
}

static uint64_t
int_hash_const(void *ctx, uint64_t key)
{
    (void)ctx;
    (void)key;
    return 7;
}

static bool
int_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

void
test_keyed_update_sum_in_one_bucket_under_eight_writers(void)
{
    /* All SUM_KEYS keys share one path: each update rebuilds the bucket. */
    velo_ptrie_key_ops_t ops = {int_hash_const, int_eq, NULL, NULL};
    g_trie = velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(g_trie);
    run(sum_work);
    uintptr_t sum = 0;
    for (uint64_t k = 0; k < SUM_KEYS; k++) {
        uintptr_t v = velo_ptrie_find(g_trie, k, 0);
        TEST_ASSERT_EQUAL_UINT64(sum_ops_on(k), v);
        sum += v;
    }
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)WRITERS * SUM_OPS, sum);
    TEST_ASSERT_EQUAL_size_t(SUM_KEYS, velo_ptrie_count(g_trie));
    velo_ptrie_destroy(g_trie);
}

static uint64_t
int_hash_mod8(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix64(key % 8);
}

/* Attempts on a keyed trie: the accounts share eight buckets, two each... */
void
test_keyed_transfers_conserve_the_sum_under_eight_writers(void)
{
    velo_ptrie_key_ops_t ops = {int_hash_mod8, int_eq, NULL, NULL};
    transfers_on(velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL));
}

/* ...and the claimed keys eight buckets: a claim validates its absent read by
 * key equality inside a bucket that other claims keep changing. */
void
test_keyed_check_then_insert_claims_each_key_once(void)
{
    velo_ptrie_key_ops_t ops = {int_hash_mod8, int_eq, NULL, NULL};
    claims_on(velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL));
}

/* Refcounted key objects; 64 buckets of about 60 keys each. */
typedef struct {
    atomic_int refs;
    uint64_t id;
} mkey_t;

static atomic_size_t g_mkeys_live;

static uint64_t
mkey_new(uint64_t id)
{
    mkey_t *k = malloc(sizeof(*k));
    if (!k) {
        abort();
    }
    atomic_init(&k->refs, 1);
    k->id = id;
    atomic_fetch_add(&g_mkeys_live, 1);
    return (uint64_t)(uintptr_t)k;
}

static mkey_t *
mk(uint64_t key)
{
    return (mkey_t *)(uintptr_t)key;
}

static void
mkey_retain(void *ctx, uint64_t key)
{
    (void)ctx;
    atomic_fetch_add(&mk(key)->refs, 1);
}

static void
mkey_unref(mkey_t *k)
{
    int was = atomic_fetch_sub(&k->refs, 1);
    if (was <= 0) {
        atomic_store(&g_error, 1);
    }
    if (was == 1) {
        atomic_fetch_sub(&g_mkeys_live, 1);
        free(k);
    }
}

static void
mkey_release(void *ctx, uint64_t key)
{
    (void)ctx;
    mkey_unref(mk(key));
}

static uint64_t
mkey_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix64(mk(key)->id % 64);
}

static bool
mkey_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return mk(a)->id == mk(b)->id;
}

static uint64_t g_mkeys[RM_KEYS];

/* Readers probe the first 64 keys (each a key of its own bucket). */
static uint64_t
probe_mkey(uint64_t k)
{
    return g_mkeys[k];
}

static bool
mkey_contains(uint64_t id)
{
    uint64_t probe = mkey_new(id);
    bool present = velo_ptrie_contains(g_trie, probe);
    mkey_unref(mk(probe));
    return present;
}

static void
keyed_remove_work(unsigned writer, unsigned qid)
{
    for (unsigned j = 0; j < RM_KEYS; j++) {
        uint64_t i = (j + writer * (RM_KEYS / WRITERS)) % RM_KEYS;
        /* Through an equal key word of its own, not the stored one. */
        uint64_t probe = mkey_new(i);
        int rc = velo_ptrie_remove(g_trie, probe);
        mkey_unref(mk(probe));
        if (rc < 0) {
            atomic_store(&g_error, 1);
        }
        if (rc == 1) {
            atomic_fetch_add(&g_removed, 1);
        }
        if (writer & 1) {
            uint64_t own = mkey_new(RM_KEYS + writer * RM_KEYS + j);
            if (velo_ptrie_insert(g_trie, own, j) != 0) {
                atomic_store(&g_error, 1);
            }
            mkey_unref(mk(own));
            atomic_fetch_add(&g_inserted, 1);
        }
        if ((j & 63) == 0) {
            slice_boundary(qid);
        }
    }
}

/* The same race through attempts: each removal (and an odd writer's
 * insert) is one attempt, re-run until it commits, so a commit's removed
 * key words are released through its deferred records. */
static void
keyed_attempt_remove_work(unsigned writer, unsigned qid)
{
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_trie);
    if (!a) {
        atomic_store(&g_error, 1);
        return;
    }
    for (unsigned j = 0; j < RM_KEYS; j++) {
        uint64_t i = (j + writer * (RM_KEYS / WRITERS)) % RM_KEYS;
        /* Both words stay valid until the commit returns. */
        uint64_t probe = mkey_new(i);
        uint64_t own =
            (writer & 1) ? mkey_new(RM_KEYS + writer * RM_KEYS + j) : 0;
        int removed;
        int rc = -1;
        do {
            removed = 0;
            if (velo_ptrie_attempt_begin(a) != 0) {
                atomic_store(&g_error, 1);
                break;
            }
            removed = velo_ptrie_attempt_remove(a, probe);
            if (removed < 0 ||
                (own && velo_ptrie_attempt_insert(a, own, j) != 0)) {
                atomic_store(&g_error, 1);
            }
            rc = velo_ptrie_attempt_commit(a);
        } while (rc == VELO_PTRIE_CONFLICT);
        if (rc != VELO_PTRIE_COMMITTED) {
            atomic_store(&g_error, 1);
        }
        if (removed == 1) {
            atomic_fetch_add(&g_removed, 1);
        }
        mkey_unref(mk(probe));
        if (own) {
            atomic_fetch_add(&g_inserted, 1);
            mkey_unref(mk(own));
        }
        if ((j & 63) == 0) {
            slice_boundary(qid);
        }
    }
    velo_ptrie_attempt_destroy(a);
}

static void
keyed_removers(work_fn work)
{
    velo_ptrie_key_ops_t ops = {mkey_hash, mkey_eq, mkey_retain, mkey_release};
    g_trie = velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(g_trie);
    atomic_store(&g_mkeys_live, 0);
    for (uint64_t i = 0; i < RM_KEYS; i++) {
        g_mkeys[i] = mkey_new(i);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(g_trie, g_mkeys[i], i + 1));
    }
    while (velo_ptrie_pending(g_trie) > 0) {
        (void)velo_ptrie_reclaim(g_trie);
    }
    atomic_store(&g_removed, 0);
    atomic_store(&g_inserted, 0);
    g_probe = probe_mkey;
    run(work);
    g_probe = probe_plain;
    TEST_ASSERT_EQUAL_size_t(RM_KEYS, atomic_load(&g_removed));
    TEST_ASSERT_EQUAL_size_t(atomic_load(&g_inserted),
                             velo_ptrie_count(g_trie));
    for (uint64_t i = 0; i < RM_KEYS; i++) {
        TEST_ASSERT_FALSE(mkey_contains(i));
    }
    for (unsigned w = 1; w < WRITERS; w += 2) {
        for (unsigned j = 0; j < RM_KEYS; j++) {
            TEST_ASSERT_TRUE(mkey_contains(RM_KEYS + w * RM_KEYS + j));
        }
    }
    velo_ptrie_destroy(g_trie);
    /* Every scheduler's limbo is drained and the trie is gone: each removed
     * key's reference went exactly once, and the inserted keys with it. */
    for (uint64_t i = 0; i < RM_KEYS; i++) {
        TEST_ASSERT_EQUAL_INT(1, atomic_load(&mk(g_mkeys[i])->refs));
        mkey_unref(mk(g_mkeys[i]));
    }
    TEST_ASSERT_EQUAL_size_t(0, atomic_load(&g_mkeys_live));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
}

void
test_keyed_removers_in_shared_buckets_under_eight_writers(void)
{
    keyed_removers(keyed_remove_work);
}

void
test_keyed_attempt_removers_under_eight_writers(void)
{
    keyed_removers(keyed_attempt_remove_work);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_update_sum_is_exact_under_eight_writers);
    RUN_TEST(test_each_key_is_removed_once_under_eight_writers);
    RUN_TEST(test_count_is_one_snapshots_under_eight_writers);
    RUN_TEST(test_transfers_conserve_the_sum_under_eight_writers);
    RUN_TEST(test_appends_take_unique_indices_under_eight_writers);
#ifndef MW_SINGLE_OPS_ONLY
    RUN_TEST(test_check_then_insert_claims_each_key_once);
    RUN_TEST(test_append_runs_land_whole_under_eight_writers);
    RUN_TEST(test_update_at_sum_is_exact_under_eight_writers);
    RUN_TEST(test_attempts_and_single_ops_mix);
    RUN_TEST(test_batches_publish_whole_under_readers);
    RUN_TEST(test_bulk_ops_complete_under_single_op_traffic);
    RUN_TEST(test_walks_see_one_snapshot_under_writers);
    RUN_TEST(test_keyed_update_sum_in_one_bucket_under_eight_writers);
    RUN_TEST(test_keyed_removers_in_shared_buckets_under_eight_writers);
    RUN_TEST(test_keyed_attempt_removers_under_eight_writers);
    RUN_TEST(test_keyed_transfers_conserve_the_sum_under_eight_writers);
    RUN_TEST(test_keyed_check_then_insert_claims_each_key_once);
#endif
    return UNITY_END();
}
