/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_pool.c
 * @brief The process-wide ptrie node pool (src/velo/lib/ptrie_pool.c).
 *
 * A freed block is served again from the pool (from the owning scheduler's
 * magazines, or the shared ones on a bare thread), a block may be freed on
 * another thread than the one that allocated it, and a burst far past the
 * cache bound hands the excess back to malloc: the ASan/LSan build sees any
 * leak, double hand-out or write into a cached block.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h" /* VELO_ARENA_ASAN */
#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/lib/ptrie_pool.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The most recently freed block of a size is the next one served. */
static void
check_lifo_reuse(void)
{
    void *a = velo_ptrie_pool_alloc(40);
    TEST_ASSERT_NOT_NULL(a);
    memset(a, 0xab, 40);
    size_t cached = velo_ptrie_pool_cached_blocks();
    velo_ptrie_pool_free(a, 40);
    TEST_ASSERT_EQUAL_size_t(cached + 1, velo_ptrie_pool_cached_blocks());
#if VELO_ARENA_ASAN
    /* A cached block is poisoned whole, its header included. */
    TEST_ASSERT_TRUE(__asan_address_is_poisoned((char *)a));
    TEST_ASSERT_TRUE(__asan_address_is_poisoned((char *)a + 8));
    TEST_ASSERT_TRUE(__asan_address_is_poisoned((char *)a + 16));
    TEST_ASSERT_TRUE(__asan_address_is_poisoned((char *)a + 39));
#endif
    void *b = velo_ptrie_pool_alloc(40);
    TEST_ASSERT_EQUAL_PTR(a, b);
    TEST_ASSERT_EQUAL_size_t(cached, velo_ptrie_pool_cached_blocks());
    velo_ptrie_pool_free(b, 40);
}

void
test_bare_thread_reuses_through_the_shared_set(void)
{
    check_lifo_reuse();
}

void
test_owned_scheduler_reuses_through_its_own_set(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    TEST_ASSERT_TRUE(velo_scheduler_self_owned() == sched);
    check_lifo_reuse();
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* A QSBR participant id no scheduler of this test takes. */
#define POOL_STALL_ID 60u

/* A trie's nodes come from and go back to the pool: reclaiming a write's
 * displaced nodes fills the writer's scheduler's magazines, and the next
 * writes are served from them. */
void
test_trie_nodes_cycle_through_the_pool(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    TEST_ASSERT_NOT_NULL(limbo);
    unsigned id = (unsigned)sched->header.task_id;

    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 0; k < 64; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k * 977, k + 1));
    }
    while (velo_qsbr_pending(limbo) > 0) {
        (void)velo_qsbr_reclaim_quiescent(limbo, id, SIZE_MAX);
    }
    /* Two rounds of replaces: the first fills every size class the paths
     * use, the second is served from them. A replace copies exactly the
     * nodes it displaces, so the cache drops by the retired count and is
     * back where it was once they are reclaimed. A stalled participant holds
     * the round's grace periods open: the writer's own reclaim fires every
     * VELO_QSBR_RECLAIM_BATCH retires on a thread-local count that earlier
     * cases carry over, so it may fire mid-round, and then frees nothing.
     * The exact counts also need no decay mid-round: the pool's push count
     * is process-wide, and no class can age before PT_POOL_DECAY_AGE (256)
     * pushes, far more than the cases before this one make. */
    size_t after = 0;
    for (unsigned round = 0; round < 2; round++) {
        size_t before = velo_ptrie_pool_cached_blocks();
        velo_qsbr_online(POOL_STALL_ID);
        for (uint64_t k = 0; k < 64; k++) {
            TEST_ASSERT_EQUAL_INT(
                0, velo_ptrie_insert(trie, k * 977, k + 2 + round));
        }
        velo_qsbr_offline(POOL_STALL_ID);
        size_t retired = velo_qsbr_pending(limbo);
        TEST_ASSERT_TRUE(retired >= 64);
        if (round == 1) {
            TEST_ASSERT_EQUAL_size_t(before - retired,
                                     velo_ptrie_pool_cached_blocks());
        }
        while (velo_qsbr_pending(limbo) > 0) {
            (void)velo_qsbr_reclaim_quiescent(limbo, id, SIZE_MAX);
        }
        after = velo_ptrie_pool_cached_blocks();
        if (round == 1) {
            TEST_ASSERT_EQUAL_size_t(before, after);
        }
    }

    velo_ptrie_destroy(trie);
    TEST_ASSERT_TRUE(velo_ptrie_pool_cached_blocks() > after);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* Sizes in one 8-byte class share blocks; distinct classes never do. */
void
test_classes_are_eight_byte_granules(void)
{
    void *a = velo_ptrie_pool_alloc(17);
    TEST_ASSERT_NOT_NULL(a);
    velo_ptrie_pool_free(a, 17);
    void *b = velo_ptrie_pool_alloc(24);
    TEST_ASSERT_EQUAL_PTR(a, b);
    void *c = velo_ptrie_pool_alloc(176);
    TEST_ASSERT_TRUE(c != a);
    velo_ptrie_pool_free(b, 24);
    velo_ptrie_pool_free(c, 176);
    velo_ptrie_pool_free(NULL, 64); /* NULL-safe */
}

/* Far more blocks than every magazine and the depot bound hold: the excess
 * goes back to malloc (LSan sees a block that goes nowhere), and every block
 * handed out is distinct and writable over its whole size. */
void
test_burst_past_the_cache_bound(void)
{
    enum { N = 40000, SIZE = VELO_PTRIE_POOL_MAX_BLOCK };
    static void *blocks[N];
    for (unsigned i = 0; i < N; i++) {
        blocks[i] = velo_ptrie_pool_alloc(SIZE);
        TEST_ASSERT_NOT_NULL(blocks[i]);
        memset(blocks[i], (int)(i & 0xff), SIZE);
    }
    for (unsigned i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_UINT8(i & 0xff,
                                ((unsigned char *)blocks[i])[SIZE - 1]);
        velo_ptrie_pool_free(blocks[i], SIZE);
    }
    /* The cache is bounded: most of the burst went back to malloc. */
    TEST_ASSERT_TRUE(velo_ptrie_pool_cached_blocks() < N / 4);
    for (unsigned i = 0; i < N; i++) {
        blocks[i] = velo_ptrie_pool_alloc(SIZE);
        TEST_ASSERT_NOT_NULL(blocks[i]);
        memset(blocks[i], 0, SIZE);
    }
    for (unsigned i = 0; i < N; i++) {
        velo_ptrie_pool_free(blocks[i], SIZE);
    }
}

/* Blocks allocated on one thread and freed on others: the shared set is
 * locked, so concurrent bare threads may use it (TSan sees a missing lock). */
enum { XT_THREADS = 4, XT_BLOCKS = 5000 };
static void *g_xt_blocks[XT_THREADS][XT_BLOCKS];
static atomic_int g_xt_error;

static void *
xt_free_and_churn(void *arg)
{
    unsigned t = (unsigned)(uintptr_t)arg;
    for (unsigned i = 0; i < XT_BLOCKS; i++) {
        velo_ptrie_pool_free(g_xt_blocks[t][i], 24 + 8 * (i % 8));
        void *p = velo_ptrie_pool_alloc(24 + 8 * (i % 8));
        if (p == NULL) {
            atomic_store(&g_xt_error, 1);
            return NULL;
        }
        memset(p, 0x5a, 24 + 8 * (i % 8));
        g_xt_blocks[t][i] = p;
    }
    return NULL;
}

void
test_cross_thread_free(void)
{
    for (unsigned t = 0; t < XT_THREADS; t++) {
        for (unsigned i = 0; i < XT_BLOCKS; i++) {
            g_xt_blocks[t][i] = velo_ptrie_pool_alloc(24 + 8 * (i % 8));
            TEST_ASSERT_NOT_NULL(g_xt_blocks[t][i]);
        }
    }
    velo_thread_t threads[XT_THREADS];
    for (unsigned t = 0; t < XT_THREADS; t++) {
        velo_thread_spawn(&threads[t], xt_free_and_churn, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < XT_THREADS; t++) {
        velo_thread_join(&threads[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_xt_error));
    for (unsigned t = 0; t < XT_THREADS; t++) {
        for (unsigned i = 0; i < XT_BLOCKS; i++) {
            velo_ptrie_pool_free(g_xt_blocks[t][i], 24 + 8 * (i % 8));
        }
    }
}

/* The production topology: two threads, each owning a scheduler, free each
 * other's blocks round after round, so blocks travel between two owned sets
 * through the depot (TSan sees a race, ASan a block handed out twice). */
enum { OS_ROUNDS = 200, OS_BLOCKS = 300 };
static void *g_os_batch[2][OS_BLOCKS];
static atomic_uint g_os_phase[2]; /* each side's last phase reached */
static atomic_int g_os_error;

/* Reach @p phase, then wait for the other side to reach it. */
static void
os_phase(unsigned me, unsigned phase)
{
    atomic_store_explicit(&g_os_phase[me], phase, memory_order_release);
    while (atomic_load_explicit(&g_os_phase[1 - me], memory_order_acquire) <
           phase) {
        velo_thread_yield();
    }
}

static size_t
os_size(unsigned i)
{
    return 24 + 8 * (i % 6);
}

static void *
os_main(void *arg)
{
    unsigned me = (unsigned)(uintptr_t)arg;
    unsigned other = 1 - me;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (!sched) {
        atomic_store(&g_os_error, 1);
        return NULL;
    }
    velo_worker_attach(sched);
    if (velo_scheduler_self_owned() != sched) {
        atomic_store(&g_os_error, 1);
    }
    for (unsigned round = 0; round < OS_ROUNDS; round++) {
        for (unsigned i = 0; i < OS_BLOCKS; i++) {
            void *p = velo_ptrie_pool_alloc(os_size(i));
            if (!p) {
                atomic_store(&g_os_error, 1);
                continue;
            }
            memset(p, (int)me, os_size(i));
            g_os_batch[me][i] = p;
        }
        os_phase(me, 2 * round + 1); /* published */
        for (unsigned i = 0; i < OS_BLOCKS; i++) {
            velo_ptrie_pool_free(g_os_batch[other][i], os_size(i));
        }
        os_phase(me, 2 * round + 2); /* freed: both batches may refill */
    }
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

void
test_owned_schedulers_free_each_others_blocks(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_os_error, 0);
    atomic_store(&g_os_phase[0], 0);
    atomic_store(&g_os_phase[1], 0);
    velo_thread_t threads[2];
    for (unsigned t = 0; t < 2; t++) {
        velo_thread_spawn(&threads[t], os_main, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < 2; t++) {
        velo_thread_join(&threads[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_os_error));
}

/* The largest class serves the largest ptrie node, 1048 bytes (a WIDTH 6
 * node of 64 two-word entries behind one word): it is cached, and comes
 * back. */
void
test_the_largest_node_is_cached(void)
{
    TEST_ASSERT_EQUAL_UINT(16 + (1 + 2 * 64) * 8, VELO_PTRIE_POOL_MAX_BLOCK);
    void *node = velo_ptrie_pool_alloc(VELO_PTRIE_POOL_MAX_BLOCK);
    TEST_ASSERT_NOT_NULL(node);
    memset(node, 1, VELO_PTRIE_POOL_MAX_BLOCK);
    /* Counted after the allocation: it left room in the class's magazine
     * however full earlier cases left the class. */
    size_t cached = velo_ptrie_pool_cached_blocks();
    velo_ptrie_pool_free(node, VELO_PTRIE_POOL_MAX_BLOCK);
    TEST_ASSERT_EQUAL_size_t(cached + 1, velo_ptrie_pool_cached_blocks());
    TEST_ASSERT_EQUAL_PTR(node,
                          velo_ptrie_pool_alloc(VELO_PTRIE_POOL_MAX_BLOCK));
    velo_ptrie_pool_free(node, VELO_PTRIE_POOL_MAX_BLOCK);
}

/* A block past the largest class is plain malloc, never a class. */
void
test_oversize_blocks_bypass_the_pool(void)
{
    size_t cached = velo_ptrie_pool_cached_blocks();
    void *big = velo_ptrie_pool_alloc(VELO_PTRIE_POOL_MAX_BLOCK + 8);
    TEST_ASSERT_NOT_NULL(big);
    memset(big, 1, VELO_PTRIE_POOL_MAX_BLOCK + 8);
    velo_ptrie_pool_free(big, VELO_PTRIE_POOL_MAX_BLOCK + 8);
    TEST_ASSERT_EQUAL_size_t(cached, velo_ptrie_pool_cached_blocks());
}

/* Depot traffic in one class: @p rounds of allocating and freeing three
 * magazines' worth, so every round pulls one full magazine from the depot
 * and pushes one back. */
enum { DECAY_HOT = 48, DECAY_COLD = 1000, DECAY_ROUNDS = 1500 };

static void
churn(size_t size, unsigned rounds, size_t *min_depot)
{
    enum { N = 3 * 64 };
    static void *blocks[N];
    for (unsigned r = 0; r < rounds; r++) {
        for (unsigned i = 0; i < N; i++) {
            blocks[i] = velo_ptrie_pool_alloc(size);
            TEST_ASSERT_NOT_NULL(blocks[i]);
        }
        for (unsigned i = 0; i < N; i++) {
            velo_ptrie_pool_free(blocks[i], size);
        }
        size_t depot = velo_ptrie_pool_depot_blocks(size);
        if (min_depot != NULL && (r == 0 || depot < *min_depot)) {
            *min_depot = depot;
        }
    }
}

/* A class that only takes frees (a growing trie's old class) gives its full
 * magazines back to malloc once PT_POOL_DECAY_AGE (256) depot pushes have
 * passed without a pull from it. */
void
test_a_class_only_pushed_empties_after_the_age(void)
{
    enum { N = 6 * 64 };
    static void *blocks[N];
    for (unsigned i = 0; i < N; i++) {
        blocks[i] = velo_ptrie_pool_alloc(DECAY_COLD);
        TEST_ASSERT_NOT_NULL(blocks[i]);
    }
    for (unsigned i = 0; i < N; i++) {
        velo_ptrie_pool_free(blocks[i], DECAY_COLD);
    }
    TEST_ASSERT_TRUE(velo_ptrie_pool_depot_blocks(DECAY_COLD) > 0);
    /* One push per round: past the age, then some decay passes. */
    churn(DECAY_HOT, DECAY_ROUNDS, NULL);
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pool_depot_blocks(DECAY_COLD));
}

/* A class allocations keep pulling from keeps its depot through every decay
 * pass. */
void
test_a_hot_class_keeps_its_depot(void)
{
    size_t min_depot = 0;
    churn(DECAY_HOT, DECAY_ROUNDS, &min_depot);
    TEST_ASSERT_TRUE(min_depot >= 64);
}

/* However many blocks of one class come back at once, its depot keeps at most
 * PT_POOL_DEPOT_BYTES (1 MiB) of them: for 512-byte blocks, 32 magazines. */
void
test_the_depot_cap_bounds_a_class(void)
{
    enum { N = 4000, SIZE = 512 };
    static void *blocks[N];
    for (unsigned i = 0; i < N; i++) {
        blocks[i] = velo_ptrie_pool_alloc(SIZE);
        TEST_ASSERT_NOT_NULL(blocks[i]);
    }
    for (unsigned i = 0; i < N; i++) {
        velo_ptrie_pool_free(blocks[i], SIZE);
    }
    TEST_ASSERT_EQUAL_size_t((size_t)1024 * 1024 / SIZE,
                             velo_ptrie_pool_depot_blocks(SIZE));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bare_thread_reuses_through_the_shared_set);
    RUN_TEST(test_owned_scheduler_reuses_through_its_own_set);
    RUN_TEST(test_trie_nodes_cycle_through_the_pool);
    RUN_TEST(test_classes_are_eight_byte_granules);
    RUN_TEST(test_burst_past_the_cache_bound);
    RUN_TEST(test_cross_thread_free);
    RUN_TEST(test_owned_schedulers_free_each_others_blocks);
    RUN_TEST(test_the_largest_node_is_cached);
    RUN_TEST(test_oversize_blocks_bypass_the_pool);
    RUN_TEST(test_a_class_only_pushed_empties_after_the_age);
    RUN_TEST(test_a_hot_class_keeps_its_depot);
    RUN_TEST(test_the_depot_cap_bounds_a_class);
    return UNITY_END();
}
