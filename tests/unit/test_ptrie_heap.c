/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_heap.c
 * @brief The region heap under the ptrie node pool
 *        (src/velo/lib/ptrie_heap.c).
 *
 * Blocks never overlap, freed blocks merge (only full merging lets the top
 * fall and its memory go back), a chunk that empties becomes a spare, a
 * block freed on another thread reaches its owner's shard through the remote
 * list, also after the owning scheduler is gone (its id's next scheduler
 * adopts and merges it), and several schedulers allocating and freeing each
 * other's blocks at once hand out no block twice. Registered again as
 * test_ptrie_heap_chunk2m with 2 MiB chunks, so every case crosses chunk
 * ends.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h" /* VELO_ARENA_ASAN */
#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/lib/ptrie_heap.h"
#include "velo/lib/ptrie_pool.h" /* VELO_PTRIE_POOL_MAX_BLOCK */
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "unity.h"

#define CHUNK_BYTES ((size_t)1 << VELO_PTRIE_HEAP_CHUNK_LOG)

void
setUp(void)
{
}

void
tearDown(void)
{
}

static velo_ptrie_heap_stats_t
stats(void)
{
    velo_ptrie_heap_stats_t s;
    velo_ptrie_heap_stats(&s);
    return s;
}

/* Chunks some shard holds (mapped, not spare). */
static size_t
in_use(velo_ptrie_heap_stats_t s)
{
    return s.chunks - s.spare_chunks;
}

static uint64_t
mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

/* A block size from 8 to the largest pool block, in granules. */
static size_t
size_of(uint64_t i)
{
    return 8 * (1 + mix(i) % (VELO_PTRIE_POOL_MAX_BLOCK / 8));
}

static void
stamp(void *p, size_t bytes, uint64_t tag)
{
    uint64_t *w = p;
    for (size_t i = 0; i < bytes / 8; i++) {
        w[i] = tag;
    }
}

static bool
stamped(const void *p, size_t bytes, uint64_t tag)
{
    const uint64_t *w = p;
    for (size_t i = 0; i < bytes / 8; i++) {
        if (w[i] != tag) {
            return false;
        }
    }
    return true;
}

/* Fisher-Yates over @p n indexes. */
static void
shuffle(size_t *idx, size_t n, uint64_t seed)
{
    for (size_t i = 0; i < n; i++) {
        idx[i] = i;
    }
    for (size_t i = n; i > 1; i--) {
        size_t j = (size_t)(mix(seed + i) % i);
        size_t t = idx[i - 1];
        idx[i - 1] = idx[j];
        idx[j] = t;
    }
}

/* @p n blocks of mixed sizes, each stamped with its index, freed in random
 * order after every stamp is checked: an overlap rewrites a stamp. */
static void
churn(size_t n, uint64_t seed)
{
    void **blocks = (void **)calloc(n, sizeof(void *));
    size_t *idx = calloc(n, sizeof(size_t));
    TEST_ASSERT_NOT_NULL(blocks);
    TEST_ASSERT_NOT_NULL(idx);
    for (size_t i = 0; i < n; i++) {
        blocks[i] = velo_ptrie_heap_alloc(size_of(seed + i));
        TEST_ASSERT_NOT_NULL(blocks[i]);
        TEST_ASSERT_EQUAL_UINT(0, (uintptr_t)blocks[i] % 8);
        stamp(blocks[i], size_of(seed + i), seed + i);
    }
    shuffle(idx, n, seed);
    for (size_t k = 0; k < n; k++) {
        size_t i = idx[k];
        TEST_ASSERT_TRUE(stamped(blocks[i], size_of(seed + i), seed + i));
        /* Free half now, so later allocations reuse merged blocks. */
        if (k % 2 == 0) {
            velo_ptrie_heap_free(blocks[i], size_of(seed + i));
            blocks[i] = NULL;
        }
    }
    for (size_t i = 0; i < n; i++) {
        if (blocks[i] == NULL) {
            blocks[i] = velo_ptrie_heap_alloc(size_of(seed + n + i));
            TEST_ASSERT_NOT_NULL(blocks[i]);
            stamp(blocks[i], size_of(seed + n + i), seed + n + i);
            idx[i] = 1; /* reallocated */
        } else {
            idx[i] = 0;
        }
    }
    for (size_t i = 0; i < n; i++) {
        uint64_t tag = idx[i] ? seed + n + i : seed + i;
        TEST_ASSERT_TRUE(stamped(blocks[i], size_of(tag), tag));
        velo_ptrie_heap_free(blocks[i], size_of(tag));
    }
    free(idx);
    free((void *)blocks);
}

/* A bare thread uses the shared shard. */
void
test_blocks_never_overlap_on_a_bare_thread(void)
{
    churn(20000, 1);
}

/* An 8-byte request takes a 16-byte block (a free block needs two words). */
void
test_the_smallest_block_holds_two_words(void)
{
    uint64_t *a = velo_ptrie_heap_alloc(8);
    uint64_t *b = velo_ptrie_heap_alloc(8);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    a[0] = 1;
    a[1] = 2;
    b[0] = 3;
    b[1] = 4;
    TEST_ASSERT_EQUAL_UINT64(2, a[1]);
    velo_ptrie_heap_free(a, 8);
    velo_ptrie_heap_free(b, 8);
}

/* Fill one owned scheduler's shard well past a commit step, then free every
 * block in random order: only if every free merges with its neighbours does
 * the top fall back, and the commit with it. */
void
test_freeing_everything_gives_the_memory_back(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    velo_ptrie_heap_stats_t before = stats();
    /* About 1.5 chunks of blocks (the mean block is half the largest). */
    size_t n = 3 * CHUNK_BYTES / VELO_PTRIE_POOL_MAX_BLOCK;
    void **blocks = (void **)calloc(n, sizeof(void *));
    size_t *idx = calloc(n, sizeof(size_t));
    TEST_ASSERT_NOT_NULL(blocks);
    TEST_ASSERT_NOT_NULL(idx);
    for (size_t i = 0; i < n; i++) {
        blocks[i] = velo_ptrie_heap_alloc(size_of(i));
        TEST_ASSERT_NOT_NULL(blocks[i]);
        ((uint64_t *)blocks[i])[0] = i;
    }
    velo_ptrie_heap_stats_t full = stats();
#if !VELO_ARENA_ASAN
    /* (Under ASan a chunk is committed whole, a spare one too.) */
    TEST_ASSERT_TRUE(full.committed >= before.committed + n * 8);
#endif
    shuffle(idx, n, 7);
    for (size_t k = 0; k < n; k++) {
        size_t i = idx[k];
        TEST_ASSERT_EQUAL_UINT64(i, ((uint64_t *)blocks[i])[0]);
        velo_ptrie_heap_free(blocks[i], size_of(i));
    }
    velo_ptrie_heap_stats_t after = stats();
#if !VELO_ARENA_ASAN
    /* What is left: the current chunk's first steps, and the first page of
     * each spare. */
    TEST_ASSERT_TRUE(after.committed < full.committed / 2);
#endif
    /* The shard spanned two chunks or more; once empty it keeps only its
     * current one, the others are spares (earlier cases' spares count in
     * neither). */
    TEST_ASSERT_TRUE(in_use(full) >= in_use(before) + 2);
    TEST_ASSERT_EQUAL_size_t(in_use(before) + 1, in_use(after));
    /* Filling it again maps no chunk: the spares serve. */
    for (size_t i = 0; i < n; i++) {
        blocks[i] = velo_ptrie_heap_alloc(size_of(i));
        TEST_ASSERT_NOT_NULL(blocks[i]);
    }
    TEST_ASSERT_EQUAL_size_t(full.chunks, stats().chunks);
    for (size_t i = 0; i < n; i++) {
        velo_ptrie_heap_free(blocks[i], size_of(i));
    }
    free(idx);
    free((void *)blocks);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* A chunk whose top stops one granule short of its end: the granule is no
 * block (a one-granule free block would hold its head and tail in one
 * word), and the chunk still empties into a spare. The shard must be new
 * or empty (its top at the first granule, nothing listed), as the case
 * above leaves it. */
void
test_a_chunk_ending_in_one_granule_still_empties(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    TEST_ASSERT_EQUAL_size_t(0, stats().shard_listed);
    size_t usable = (CHUNK_BYTES / 8) - VELO_PTRIE_HEAP_FIRST_GRANULE;
    size_t g = 2;
    while (g <= VELO_PTRIE_POOL_MAX_BLOCK / 8 && usable % g != 1) {
        g++;
    }
    TEST_ASSERT_TRUE(g <= VELO_PTRIE_POOL_MAX_BLOCK / 8);
    size_t n = usable / g;
    void **blocks = (void **)calloc(n, sizeof(void *));
    TEST_ASSERT_NOT_NULL(blocks);
    for (size_t i = 0; i < n; i++) {
        blocks[i] = velo_ptrie_heap_alloc(g * 8);
        TEST_ASSERT_NOT_NULL(blocks[i]);
        /* One chunk, filled from its first granule to one short of its end. */
        TEST_ASSERT_EQUAL_PTR((char *)blocks[0] + i * g * 8, blocks[i]);
    }
    uintptr_t base = (uintptr_t)blocks[0] & ~(uintptr_t)(CHUNK_BYTES - 1);
    TEST_ASSERT_EQUAL_UINT64(VELO_PTRIE_HEAP_FIRST_GRANULE * 8,
                             (uintptr_t)blocks[0] - base);
    /* The next block does not fit: the shard moves to another chunk. */
    void *next = velo_ptrie_heap_alloc(g * 8);
    TEST_ASSERT_NOT_NULL(next);
    TEST_ASSERT_TRUE(((uintptr_t)next & ~(uintptr_t)(CHUNK_BYTES - 1)) != base);
    /* The granule left over is on no list: nothing is listed at all. */
    TEST_ASSERT_EQUAL_size_t(0, stats().shard_listed);
    size_t spares = stats().spare_chunks;
    for (size_t i = 0; i < n; i++) {
        velo_ptrie_heap_free(blocks[i], g * 8);
    }
    TEST_ASSERT_EQUAL_size_t(spares + 1, stats().spare_chunks);
    velo_ptrie_heap_free(next, g * 8);
    free((void *)blocks);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* A scheduler allocates, publishes and goes away; a bare thread frees its
 * blocks onto the dead shard's remote list; the next scheduler with that id
 * adopts the shard and merges them. */
enum { TD_BLOCKS = 5000 };
static void *g_td_blocks[TD_BLOCKS];
static uint32_t g_td_id;

static size_t
td_size(size_t i)
{
    return 16 + 8 * (i % 20);
}

static void *
td_alloc_and_die(void *arg)
{
    (void)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        return NULL;
    }
    velo_worker_attach(sched);
    g_td_id = (uint32_t)sched->header.task_id;
    for (size_t i = 0; i < TD_BLOCKS; i++) {
        g_td_blocks[i] = velo_ptrie_heap_alloc(td_size(i));
    }
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

static void *
td_adopt(void *arg)
{
    bool *same = arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        return NULL;
    }
    velo_worker_attach(sched);
    *same = (uint32_t)sched->header.task_id == g_td_id;
    velo_ptrie_heap_collect();
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

void
test_a_dead_schedulers_remote_frees_are_merged_by_its_successor(void)
{
    velo_scheduler_reset_ids();
    velo_thread_t th;
    velo_thread_spawn(&th, td_alloc_and_die, NULL);
    velo_thread_join(&th);
    size_t bytes = 0;
    for (size_t i = 0; i < TD_BLOCKS; i++) {
        TEST_ASSERT_NOT_NULL(g_td_blocks[i]);
        bytes += td_size(i);
    }
    size_t remote0 = stats().remote_bytes;
    for (size_t i = 0; i < TD_BLOCKS; i++) {
        velo_ptrie_heap_free(g_td_blocks[i], td_size(i));
    }
    TEST_ASSERT_EQUAL_size_t(remote0 + bytes, stats().remote_bytes);
    bool same = false;
    velo_thread_spawn(&th, td_adopt, &same);
    velo_thread_join(&th);
    TEST_ASSERT_TRUE(same);
    TEST_ASSERT_EQUAL_size_t(remote0, stats().remote_bytes);
}

/* S schedulers on S threads, round after round: each allocates a batch and
 * publishes it, then frees half of its own batch (local frees) and half of
 * its neighbour's (remote frees), checking every stamp first. A block
 * handed out twice, or merged into the wrong shard, rewrites a stamp or
 * trips an assert; TSan sees a shard touched by two threads. */
enum { MS_THREADS = 4, MS_ROUNDS = 60, MS_BLOCKS = 2000 };
static void *g_ms_batch[MS_THREADS][MS_BLOCKS];
static atomic_uint g_ms_arrived;
static atomic_int g_ms_error;

static void
ms_barrier(unsigned *gen)
{
    unsigned target = ++*gen * MS_THREADS;
    atomic_fetch_add_explicit(&g_ms_arrived, 1, memory_order_acq_rel);
    while (atomic_load_explicit(&g_ms_arrived, memory_order_acquire) < target) {
        velo_thread_yield();
    }
}

static uint64_t
ms_tag(unsigned t, unsigned round, unsigned i)
{
    return ((uint64_t)t << 48) | ((uint64_t)round << 24) | i;
}

static void *
ms_main(void *arg)
{
    unsigned me = (unsigned)(uintptr_t)arg;
    unsigned next = (me + 1) % MS_THREADS;
    unsigned gen = 0;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_ms_error, 1);
    } else {
        velo_worker_attach(sched);
    }
    for (unsigned round = 0; round < MS_ROUNDS; round++) {
        for (unsigned i = 0; i < MS_BLOCKS; i++) {
            uint64_t tag = ms_tag(me, round, i);
            size_t bytes = size_of(tag);
            void *p = velo_ptrie_heap_alloc(bytes);
            if (p == NULL) {
                atomic_store(&g_ms_error, 1);
            } else {
                stamp(p, bytes, tag);
            }
            g_ms_batch[me][i] = p;
        }
        ms_barrier(&gen); /* every batch published */
        for (unsigned i = 0; i < MS_BLOCKS; i++) {
            unsigned owner = i % 2 == 0 ? me : next;
            void *p = g_ms_batch[owner][i];
            uint64_t tag = ms_tag(owner, round, i);
            if (p != NULL && !stamped(p, size_of(tag), tag)) {
                atomic_store(&g_ms_error, 2);
            }
            velo_ptrie_heap_free(p, size_of(tag));
        }
        ms_barrier(&gen); /* every batch freed */
    }
    velo_ptrie_heap_collect();
    if (sched != NULL) {
        velo_worker_detach(sched);
        velo_scheduler_destroy(sched);
    }
    return NULL;
}

void
test_schedulers_free_each_others_blocks_at_once(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_ms_arrived, 0);
    atomic_store(&g_ms_error, 0);
    size_t remote0 = stats().remote_bytes;
    velo_thread_t th[MS_THREADS];
    for (unsigned t = 0; t < MS_THREADS; t++) {
        velo_thread_spawn(&th[t], ms_main, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < MS_THREADS; t++) {
        velo_thread_join(&th[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_ms_error));
    /* Every free happened before the last barrier, every collect after. */
    TEST_ASSERT_EQUAL_size_t(remote0, stats().remote_bytes);
}

/* Drain @p limbo of scheduler @p id. */
static void
reclaim_all(velo_qsbr_domain_t *limbo, unsigned id)
{
    while (limbo != NULL && velo_qsbr_pending(limbo) > 0) {
        (void)velo_qsbr_reclaim_quiescent(limbo, id, SIZE_MAX);
    }
}

static bool
trie_holds(const velo_ptrie_t *trie, uint64_t n, uint64_t salt, uint64_t step)
{
    for (uint64_t k = 0; k < n; k++) {
        uintptr_t want = (k % step == 0) ? (uintptr_t)(k ^ salt) | 1u : 0;
        if (velo_ptrie_find(trie, mix(k), 0) != want) {
            return false;
        }
    }
    return true;
}

/* Through the pool: a trie of TR_KEYS random keys (several MB of nodes, so
 * with 2 MiB chunks it spans many), every value replaced, every other key
 * removed, its displaced nodes reclaimed into the heap each time. */
enum { TR_KEYS = 200000 };

void
test_a_trie_over_many_chunks(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    unsigned id = (unsigned)sched->header.task_id;
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 0; k < TR_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(k), k | 1u));
    }
    reclaim_all(limbo, id);
    TEST_ASSERT_TRUE(trie_holds(trie, TR_KEYS, 0, 1));
    for (uint64_t k = 0; k < TR_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(trie, mix(k), (k ^ 0x5a5a) | 1u));
    }
    reclaim_all(limbo, id);
    TEST_ASSERT_TRUE(trie_holds(trie, TR_KEYS, 0x5a5a, 1));
    for (uint64_t k = 1; k < TR_KEYS; k += 2) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, mix(k)));
    }
    reclaim_all(limbo, id);
    TEST_ASSERT_TRUE(trie_holds(trie, TR_KEYS, 0x5a5a, 2));
    velo_ptrie_destroy(trie);
    reclaim_all(limbo, id);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* Several schedulers each build, rewrite and destroy a trie of their own at
 * once: the pool's depots move blocks between them, so many frees reach the
 * heap on a thread that does not own the block's chunk. */
enum { MT_THREADS = 4, MT_KEYS = 50000 };
static atomic_int g_mt_error;

static void *
mt_main(void *arg)
{
    uint64_t salt = (uint64_t)(uintptr_t)arg << 40;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_mt_error, 1);
        return NULL;
    }
    velo_worker_attach(sched);
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    unsigned id = (unsigned)sched->header.task_id;
    for (unsigned round = 0; round < 3; round++) {
        velo_ptrie_t *trie = velo_ptrie_create();
        if (trie == NULL) {
            atomic_store(&g_mt_error, 1);
            break;
        }
        for (uint64_t k = 0; k < MT_KEYS; k++) {
            if (velo_ptrie_insert(trie, mix(salt + k), k | 1u) != 0) {
                atomic_store(&g_mt_error, 1);
            }
        }
        for (uint64_t k = 0; k < MT_KEYS; k += 3) {
            if (velo_ptrie_insert(trie, mix(salt + k), (k + round) | 1u) != 0) {
                atomic_store(&g_mt_error, 1);
            }
        }
        velo_qsbr_quiescent(id);
        reclaim_all(limbo, id);
        for (uint64_t k = 0; k < MT_KEYS; k++) {
            uintptr_t want = (k % 3 == 0 ? k + round : k) | 1u;
            if (velo_ptrie_find(trie, mix(salt + k), 0) != want) {
                atomic_store(&g_mt_error, 2);
            }
        }
        velo_ptrie_destroy(trie);
        velo_qsbr_quiescent(id);
        reclaim_all(limbo, id);
    }
    velo_qsbr_offline(id);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

void
test_schedulers_write_tries_of_their_own_at_once(void)
{
    velo_scheduler_reset_ids();
    atomic_store(&g_mt_error, 0);
    velo_thread_t th[MT_THREADS];
    for (unsigned t = 0; t < MT_THREADS; t++) {
        velo_thread_spawn(&th[t], mt_main, (void *)(uintptr_t)(t + 1));
    }
    for (unsigned t = 0; t < MT_THREADS; t++) {
        velo_thread_join(&th[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_mt_error));
}

/* The up-front reservation: one range, refused a second time; chunks still
 * come (from it now). */
void
test_the_reservation_is_taken_once(void)
{
#if VELO_PTRIE_HEAP
    size_t before = stats().reserved;
    if (before == 0) {
        TEST_ASSERT_TRUE(velo_ptrie_reserve_node_space(4 * CHUNK_BYTES - 1));
        TEST_ASSERT_EQUAL_size_t(4 * CHUNK_BYTES, stats().reserved);
    }
    TEST_ASSERT_FALSE(velo_ptrie_reserve_node_space(CHUNK_BYTES));
    TEST_ASSERT_TRUE(velo_ptrie_reserve_node_space(0));
    churn(30000, 99);
#else
    TEST_ASSERT_FALSE(velo_ptrie_reserve_node_space(CHUNK_BYTES));
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_blocks_never_overlap_on_a_bare_thread);
    RUN_TEST(test_the_smallest_block_holds_two_words);
    RUN_TEST(test_freeing_everything_gives_the_memory_back);
    RUN_TEST(test_a_chunk_ending_in_one_granule_still_empties);
    RUN_TEST(test_a_dead_schedulers_remote_frees_are_merged_by_its_successor);
    RUN_TEST(test_schedulers_free_each_others_blocks_at_once);
    RUN_TEST(test_a_trie_over_many_chunks);
    RUN_TEST(test_schedulers_write_tries_of_their_own_at_once);
    RUN_TEST(test_the_reservation_is_taken_once);
    return UNITY_END();
}
