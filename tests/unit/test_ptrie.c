/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie.c
 * @brief Unit tests for the path-compressed trie.
 *
 * Single-threaded tests cover empty-trie behaviour, insert/find, value
 * replacement, branch growth, prefix splits (top-level and mid-prefix),
 * boundary keys, and large randomised round-trips. Concurrency tests exercise
 * the single-writer / many-reader contract (insert-only growth and concurrent
 * replacement) and are the primary check under ThreadSanitizer.
 */

#include <stdatomic.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/qsbr.h"

#include "unity.h"

#define NOT_FOUND ((uintptr_t)0)

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Mix a key into a non-zero value so 0 stays a safe "absent" sentinel. */
static uintptr_t
val_of(uint64_t key)
{
    return (uintptr_t)(key ^ 0x9e3779b97f4a7c15ull) | 1u;
}

/* ========================================================================== */
/* lifecycle / empty                                                          */
/* ========================================================================== */

void
test_create_is_empty(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_UINT(0, velo_ptrie_count(t));
    velo_ptrie_destroy(t);
}

void
test_destroy_null_is_noop(void)
{
    velo_ptrie_destroy(NULL);
}

void
test_find_on_empty_returns_not_found(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    TEST_ASSERT_EQUAL_UINT64(NOT_FOUND, velo_ptrie_find(t, 42, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_find_null_trie_returns_not_found(void)
{
    TEST_ASSERT_EQUAL_UINT64(NOT_FOUND, velo_ptrie_find(NULL, 1, NOT_FOUND));
}

/* ========================================================================== */
/* basic insert / find / replace                                              */
/* ========================================================================== */

void
test_insert_then_find(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(t, 12345, val_of(12345)));
    TEST_ASSERT_EQUAL_UINT(1, velo_ptrie_count(t));
    TEST_ASSERT_EQUAL_UINT64(val_of(12345),
                             velo_ptrie_find(t, 12345, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_missing_key_returns_not_found(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    velo_ptrie_insert(t, 100, val_of(100));
    TEST_ASSERT_EQUAL_UINT64(NOT_FOUND, velo_ptrie_find(t, 200, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_replace_keeps_count_updates_value(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    velo_ptrie_insert(t, 7, val_of(7));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(t, 7, 0xABCDu));
    TEST_ASSERT_EQUAL_UINT(1, velo_ptrie_count(t));
    TEST_ASSERT_EQUAL_UINT64(0xABCDu, velo_ptrie_find(t, 7, NOT_FOUND));
    velo_ptrie_destroy(t);
}

/* ========================================================================== */
/* structural cases: branching and prefix splits                             */
/* ========================================================================== */

void
test_two_keys_diverging_at_top_level(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    /* Differ in the most-significant bits -> split with no shared prefix. */
    uint64_t a = 0x0000000000000001ull;
    uint64_t b = 0xF000000000000001ull;
    velo_ptrie_insert(t, a, val_of(a));
    velo_ptrie_insert(t, b, val_of(b));
    TEST_ASSERT_EQUAL_UINT(2, velo_ptrie_count(t));
    TEST_ASSERT_EQUAL_UINT64(val_of(a), velo_ptrie_find(t, a, NOT_FOUND));
    TEST_ASSERT_EQUAL_UINT64(val_of(b), velo_ptrie_find(t, b, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_two_keys_diverging_at_bottom_level(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    /* Share all but the least-significant level. */
    uint64_t a = 0xABCDEF1234567800ull;
    uint64_t b = 0xABCDEF1234567801ull;
    velo_ptrie_insert(t, a, val_of(a));
    velo_ptrie_insert(t, b, val_of(b));
    TEST_ASSERT_EQUAL_UINT(2, velo_ptrie_count(t));
    TEST_ASSERT_EQUAL_UINT64(val_of(a), velo_ptrie_find(t, a, NOT_FOUND));
    TEST_ASSERT_EQUAL_UINT64(val_of(b), velo_ptrie_find(t, b, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_mid_prefix_split(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    /* Share a long prefix, then diverge somewhere in the middle. */
    uint64_t a = 0x1111111111111111ull;
    uint64_t b = 0x1111111122221111ull;
    uint64_t c = 0x1111111111111112ull;
    velo_ptrie_insert(t, a, val_of(a));
    velo_ptrie_insert(t, b, val_of(b));
    velo_ptrie_insert(t, c, val_of(c));
    TEST_ASSERT_EQUAL_UINT(3, velo_ptrie_count(t));
    TEST_ASSERT_EQUAL_UINT64(val_of(a), velo_ptrie_find(t, a, NOT_FOUND));
    TEST_ASSERT_EQUAL_UINT64(val_of(b), velo_ptrie_find(t, b, NOT_FOUND));
    TEST_ASSERT_EQUAL_UINT64(val_of(c), velo_ptrie_find(t, c, NOT_FOUND));
    velo_ptrie_destroy(t);
}

void
test_boundary_keys(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    uint64_t keys[] = {0,
                       1,
                       UINT64_MAX,
                       UINT64_MAX - 1,
                       0x8000000000000000ull,
                       0x7FFFFFFFFFFFFFFFull};
    unsigned n = sizeof(keys) / sizeof(keys[0]);
    for (unsigned i = 0; i < n; i++)
        TEST_ASSERT_EQUAL_INT(0,
                              velo_ptrie_insert(t, keys[i], val_of(keys[i])));
    TEST_ASSERT_EQUAL_UINT(n, velo_ptrie_count(t));
    for (unsigned i = 0; i < n; i++)
        TEST_ASSERT_EQUAL_UINT64(val_of(keys[i]),
                                 velo_ptrie_find(t, keys[i], NOT_FOUND));
    velo_ptrie_destroy(t);
}

/* ========================================================================== */
/* bulk round-trips */
/* ========================================================================== */

void
test_sequential_keys(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    const uint64_t n = 5000;
    for (uint64_t k = 0; k < n; k++)
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(t, k, val_of(k)));
    TEST_ASSERT_EQUAL_UINT(n, velo_ptrie_count(t));
    for (uint64_t k = 0; k < n; k++)
        TEST_ASSERT_EQUAL_UINT64(val_of(k), velo_ptrie_find(t, k, NOT_FOUND));
    /* A key just past the range must be absent. */
    TEST_ASSERT_EQUAL_UINT64(NOT_FOUND, velo_ptrie_find(t, n, NOT_FOUND));
    velo_ptrie_destroy(t);
}

/* Deterministic xorshift so the run is reproducible. */
static uint64_t
next_rand(uint64_t *s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

void
test_random_keys_roundtrip(void)
{
    velo_ptrie_t *t = velo_ptrie_create();
    const unsigned n = 20000;
    uint64_t seed = 0xdeadbeefcafef00dull;
    uint64_t s = seed;

    for (unsigned i = 0; i < n; i++) {
        uint64_t k = next_rand(&s);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(t, k, val_of(k)));
    }

    /* Re-run the same stream and confirm every key resolves. */
    s = seed;
    for (unsigned i = 0; i < n; i++) {
        uint64_t k = next_rand(&s);
        TEST_ASSERT_EQUAL_UINT64(val_of(k), velo_ptrie_find(t, k, NOT_FOUND));
    }
    velo_ptrie_destroy(t);
}

/* ========================================================================== */
/* concurrency: lock-free reads vs a single writer                            */
/* ========================================================================== */

#define CC_KEYS 4000
#define CC_READERS 4

/* Bijection: distinct i -> distinct key, so the trie holds exactly CC_KEYS. */
static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static velo_ptrie_t *g_trie;
static uint64_t g_keys[CC_KEYS];
static atomic_int g_error;
static atomic_int g_writer_done;

static void *
cc_writer(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < CC_KEYS; i++) {
        if (velo_ptrie_insert(g_trie, g_keys[i], val_of(g_keys[i])) != 0) {
            atomic_store(&g_error, 1);
            break;
        }
    }
    atomic_store_explicit(&g_writer_done, 1, memory_order_release);
    return NULL;
}

static void *
cc_reader(void *arg)
{
    uint64_t s = (uint64_t)(uintptr_t)arg * 2654435761ull + 1;
    int extra_passes = 0;

    for (;;) {
        for (int j = 0; j < 2000; j++) {
            uint64_t k = g_keys[next_rand(&s) % CC_KEYS];
            uintptr_t v = velo_ptrie_find(g_trie, k, NOT_FOUND);
            /* A snapshot read must never produce a torn / wrong value: it is
             * either absent or exactly the value stored for that key. */
            if (v != NOT_FOUND && v != val_of(k)) {
                atomic_store(&g_error, 1);
                return NULL;
            }
        }
        if (atomic_load_explicit(&g_writer_done, memory_order_acquire) &&
            ++extra_passes >= 2)
            break;
    }
    return NULL;
}

void
test_concurrent_readers_single_writer(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    atomic_store(&g_error, 0);
    atomic_store(&g_writer_done, 0);
    for (unsigned i = 0; i < CC_KEYS; i++)
        g_keys[i] = splitmix64(i);

    velo_thread_t readers[CC_READERS];
    velo_thread_t writer;
    for (int i = 0; i < CC_READERS; i++)
        velo_thread_spawn(&readers[i], cc_reader, (void *)(uintptr_t)(i + 1));
    velo_thread_spawn(&writer, cc_writer, NULL);

    velo_thread_join(&writer);
    for (int i = 0; i < CC_READERS; i++)
        velo_thread_join(&readers[i]);

    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_UINT(CC_KEYS, velo_ptrie_count(g_trie));
    for (unsigned i = 0; i < CC_KEYS; i++)
        TEST_ASSERT_EQUAL_UINT64(val_of(g_keys[i]),
                                 velo_ptrie_find(g_trie, g_keys[i], NOT_FOUND));
    velo_ptrie_destroy(g_trie);
}

/* A second distinct, non-zero value mapping for the replace test. */
static uintptr_t
val2_of(uint64_t key)
{
    return (uintptr_t)(key * 0xff51afd7ed558ccdull) | 1u;
}

static void *
cc_replacer(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < CC_KEYS; i++) {
        if (velo_ptrie_insert(g_trie, g_keys[i], val2_of(g_keys[i])) != 0) {
            atomic_store(&g_error, 1);
            break;
        }
    }
    atomic_store_explicit(&g_writer_done, 1, memory_order_release);
    return NULL;
}

static void *
cc_replace_reader(void *arg)
{
    uint64_t s = (uint64_t)(uintptr_t)arg * 40503ull + 7;
    int extra_passes = 0;

    for (;;) {
        for (int j = 0; j < 2000; j++) {
            uint64_t k = g_keys[next_rand(&s) % CC_KEYS];
            uintptr_t v = velo_ptrie_find(g_trie, k, NOT_FOUND);
            /* The key is present in every published snapshot, so it is never
             * absent; the value is either the old or the new one, never torn.
             */
            if (v != val_of(k) && v != val2_of(k)) {
                atomic_store(&g_error, 1);
                return NULL;
            }
        }
        if (atomic_load_explicit(&g_writer_done, memory_order_acquire) &&
            ++extra_passes >= 2)
            break;
    }
    return NULL;
}

void
test_concurrent_replace_single_writer(void)
{
    g_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_trie);
    atomic_store(&g_error, 0);
    atomic_store(&g_writer_done, 0);
    for (unsigned i = 0; i < CC_KEYS; i++) {
        g_keys[i] = splitmix64(i);
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(g_trie, g_keys[i], val_of(g_keys[i])));
    }

    velo_thread_t readers[CC_READERS];
    velo_thread_t writer;
    for (int i = 0; i < CC_READERS; i++)
        velo_thread_spawn(&readers[i], cc_replace_reader,
                          (void *)(uintptr_t)(i + 1));
    velo_thread_spawn(&writer, cc_replacer, NULL);

    velo_thread_join(&writer);
    for (int i = 0; i < CC_READERS; i++)
        velo_thread_join(&readers[i]);

    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_UINT(CC_KEYS, velo_ptrie_count(g_trie));
    for (unsigned i = 0; i < CC_KEYS; i++)
        TEST_ASSERT_EQUAL_UINT64(val2_of(g_keys[i]),
                                 velo_ptrie_find(g_trie, g_keys[i], NOT_FOUND));
    velo_ptrie_destroy(g_trie);
}

/* ========================================================================== */
/* concurrency: QSBR reclamation under sustained writes + reads               */
/* ========================================================================== */

#define RC_KEYS 2000
#define RC_READERS 3
#define RC_ITERS 60000

static velo_ptrie_t *g_rc_trie;
static uint64_t g_rc_keys[RC_KEYS];
static atomic_int g_rc_stop;
static atomic_int g_rc_error;
static atomic_uint g_rc_progress[RC_READERS]; /* quiescent reports per reader */

static void *
rc_reader(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    uint64_t s = (uint64_t)id * 2654435761ull + 1;
    velo_qsbr_online(id);
    while (!atomic_load_explicit(&g_rc_stop, memory_order_acquire)) {
        /* A whole batch of finds without quiescing: the reader's snapshot
         * stays protected until it next reports quiescent. */
        for (int j = 0; j < 256; j++) {
            uint64_t k = g_rc_keys[next_rand(&s) % RC_KEYS];
            uintptr_t v = velo_ptrie_find(g_rc_trie, k, NOT_FOUND);
            if (v != val_of(k) && v != val2_of(k))
                atomic_store(&g_rc_error, 1);
        }
        velo_qsbr_quiescent(id);
        atomic_fetch_add_explicit(&g_rc_progress[id - 1], 1,
                                  memory_order_release);
    }
    velo_qsbr_offline(id);
    return NULL;
}

void
test_concurrent_reclaim_bounded(void)
{
    g_rc_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_rc_trie);
    atomic_store(&g_rc_stop, 0);
    atomic_store(&g_rc_error, 0);
    for (unsigned r = 0; r < RC_READERS; r++)
        atomic_store(&g_rc_progress[r], 0);

    velo_qsbr_online(0); /* writer is a participant too */
    for (unsigned i = 0; i < RC_KEYS; i++) {
        g_rc_keys[i] = splitmix64(i + 0x1000);
        velo_ptrie_insert(g_rc_trie, g_rc_keys[i], val_of(g_rc_keys[i]));
    }
    velo_qsbr_quiescent(0);

    velo_thread_t readers[RC_READERS];
    for (unsigned i = 0; i < RC_READERS; i++)
        velo_thread_spawn(&readers[i], rc_reader, (void *)(uintptr_t)(i + 1));

    size_t reclaimed_total = 0;
    size_t max_pending = 0;
    unsigned seen[RC_READERS] = {0};
    for (int i = 0; i < RC_ITERS; i++) {
        uint64_t k = g_rc_keys[i % RC_KEYS];
        velo_ptrie_insert(g_rc_trie, k, (i & 1) ? val2_of(k) : val_of(k));
        velo_qsbr_quiescent(0); /* writer holds nothing after publishing */
        if ((i & 0xff) == 0) {
            reclaimed_total += velo_ptrie_reclaim(g_rc_trie);
            size_t pending = velo_ptrie_pending(g_rc_trie);
            if (pending > max_pending)
                max_pending = pending;
        }
        /* Wait for every reader to report quiescent after this pass, so no
         * reader's stale epoch can pin reclamation while the writer runs
         * ahead; pending is then bounded by two passes of retirements however
         * the OS schedules the readers. */
        if ((i & 0xff) == 0) {
            for (unsigned r = 0; r < RC_READERS; r++) {
                while (atomic_load_explicit(&g_rc_progress[r],
                                            memory_order_acquire) == seen[r])
                    velo_thread_yield();
                seen[r] = atomic_load_explicit(&g_rc_progress[r],
                                               memory_order_acquire);
            }
        }
    }

    atomic_store_explicit(&g_rc_stop, 1, memory_order_release);
    for (unsigned i = 0; i < RC_READERS; i++)
        velo_thread_join(&readers[i]);
    velo_qsbr_offline(0);

    /* No readers left: reclamation must drain everything. */
    while (velo_ptrie_pending(g_rc_trie) > 0)
        velo_ptrie_reclaim(g_rc_trie);

    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_rc_error));
    /* Reclamation ran mid-flight, not just at destroy. */
    TEST_ASSERT_TRUE(reclaimed_total > 0);
    /* Memory stayed bounded: pending never approached the total retired
     * (~RC_ITERS nodes). A stalled reclaimer would blow far past this. */
    TEST_ASSERT_TRUE(max_pending < (size_t)RC_ITERS);
    TEST_ASSERT_EQUAL_UINT(0, velo_ptrie_pending(g_rc_trie));
    for (unsigned i = 0; i < RC_KEYS; i++) {
        uintptr_t v = velo_ptrie_find(g_rc_trie, g_rc_keys[i], NOT_FOUND);
        TEST_ASSERT_TRUE(v == val_of(g_rc_keys[i]) ||
                         v == val2_of(g_rc_keys[i]));
    }
    velo_ptrie_destroy(g_rc_trie);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_create_is_empty);
    RUN_TEST(test_destroy_null_is_noop);
    RUN_TEST(test_find_on_empty_returns_not_found);
    RUN_TEST(test_find_null_trie_returns_not_found);

    RUN_TEST(test_insert_then_find);
    RUN_TEST(test_missing_key_returns_not_found);
    RUN_TEST(test_replace_keeps_count_updates_value);

    RUN_TEST(test_two_keys_diverging_at_top_level);
    RUN_TEST(test_two_keys_diverging_at_bottom_level);
    RUN_TEST(test_mid_prefix_split);
    RUN_TEST(test_boundary_keys);

    RUN_TEST(test_sequential_keys);
    RUN_TEST(test_random_keys_roundtrip);

    RUN_TEST(test_concurrent_readers_single_writer);
    RUN_TEST(test_concurrent_replace_single_writer);
    RUN_TEST(test_concurrent_reclaim_bounded);

    return UNITY_END();
}
