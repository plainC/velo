/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_dense.c
 * @brief The dense ops a `shared List` rides on: velo_ptrie_append stores at
 *        the snapshot's last key + 1, velo_ptrie_pop removes the last key,
 *        velo_ptrie_last reads it, velo_ptrie_append_many appends a run in
 *        one commit, velo_ptrie_update_at rewrites an element in place; a
 *        keyed trie refuses them all.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
drain(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
}

typedef struct slice_seen {
    uint64_t next;    /* the next index expected */
    uint64_t count;   /* entries visited */
    uint64_t stop_at; /* stop the walk after this many (0 = never) */
    bool in_order;
} slice_seen_t;

static bool
slice_visit(uint64_t key, uintptr_t value, void *ctx)
{
    slice_seen_t *s = ctx;
    s->in_order = s->in_order && key == s->next && value == key * 7 + 1;
    s->next = key + 1;
    s->count++;
    return s->stop_at == 0 || s->count < s->stop_at;
}

/* The window the walk reads, against the Python slice rule, across lengths
 * that make a trie one node, several levels and more; every walk comes from
 * one root, in index order, and visits exactly the window. */
static void
test_walk_slice_visits_exactly_the_window(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    static const int64_t bounds[] = {
        INT64_MIN, -5000, -1025, -33, -2,   -1,   0,    1,    2,    31,
        32,        33,    63,    64,  1024, 1025, 4999, 5000, 9000, INT64_MAX};
    static const uint64_t lens[] = {0, 1, 2, 31, 32, 33, 64, 1025, 2500, 5000};
    for (size_t li = 0; li < sizeof lens / sizeof lens[0]; li++) {
        velo_ptrie_t *trie = velo_ptrie_create();
        TEST_ASSERT_NOT_NULL(trie);
        for (uint64_t i = 0; i < lens[li]; i++) {
            uint64_t key = 0;
            TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, i * 7 + 1, &key));
        }
        int64_t n = (int64_t)lens[li];
        for (size_t a = 0; a < sizeof bounds / sizeof bounds[0]; a++) {
            for (size_t b = 0; b < sizeof bounds / sizeof bounds[0]; b++) {
                for (int open = 0; open < 4; open++) {
                    bool has_lo = (open & 1) == 0;
                    bool has_hi = (open & 2) == 0;
                    int64_t lo = has_lo ? bounds[a] : 0;
                    int64_t hi = has_hi ? bounds[b] : n;
                    if (lo < 0) {
                        lo = lo + n < 0 ? 0 : lo + n;
                    } else if (lo > n) {
                        lo = n;
                    }
                    if (hi < 0) {
                        hi = hi + n < 0 ? 0 : hi + n;
                    } else if (hi > n) {
                        hi = n;
                    }
                    uint64_t want = hi > lo ? (uint64_t)(hi - lo) : 0;
                    slice_seen_t seen = {(uint64_t)lo, 0, 0, true};
                    TEST_ASSERT_EQUAL_INT(
                        0,
                        velo_ptrie_walk_slice(trie, has_lo, bounds[a], has_hi,
                                              bounds[b], slice_visit, &seen));
                    TEST_ASSERT_EQUAL_UINT64(want, seen.count);
                    TEST_ASSERT_TRUE(seen.in_order);
                }
            }
        }
        /* The visitor stops the walk: exactly that many entries, status 1. */
        if (lens[li] > 40) {
            slice_seen_t seen = {10, 0, 5, true};
            TEST_ASSERT_EQUAL_INT(1,
                                  velo_ptrie_walk_slice(trie, true, 10, false,
                                                        0, slice_visit, &seen));
            TEST_ASSERT_EQUAL_UINT64(5, seen.count);
        }
        velo_ptrie_destroy(trie);
    }
    TEST_ASSERT_TRUE(
        velo_ptrie_walk_slice(NULL, false, 0, false, 0, slice_visit, NULL) < 0);
}

static void
test_append_takes_consecutive_indices_from_zero(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    uint64_t key = 0;
    uintptr_t value = 0;
    TEST_ASSERT_FALSE(velo_ptrie_last(trie, &key, &value));
    /* Enough to fill several levels at either width. */
    for (uint64_t i = 0; i < 5000; i++) {
        uint64_t at = UINT64_MAX;
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 7 * i + 1, &at));
        TEST_ASSERT_EQUAL_UINT64(i, at);
        TEST_ASSERT_TRUE(velo_ptrie_last(trie, &key, &value));
        TEST_ASSERT_EQUAL_UINT64(i, key);
        TEST_ASSERT_EQUAL_UINT64(7 * i + 1, value);
    }
    for (uint64_t i = 0; i < 5000; i++) {
        TEST_ASSERT_EQUAL_UINT64(7 * i + 1, velo_ptrie_find(trie, i, 0));
    }
    TEST_ASSERT_EQUAL_size_t(5000, velo_ptrie_count(trie));
    drain(trie);
    velo_ptrie_destroy(trie);
}

static void
test_pop_removes_the_last_and_returns_its_value(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    uintptr_t value = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_pop(trie, &value));
    for (uint64_t i = 0; i < 300; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, i + 100, NULL));
    }
    for (uint64_t i = 300; i-- > 200;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_pop(trie, &value));
        TEST_ASSERT_EQUAL_UINT64(i + 100, value);
    }
    /* An append after pops takes the index the last pop freed. */
    uint64_t at = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 9, &at));
    TEST_ASSERT_EQUAL_UINT64(200, at);
    uint64_t key = 0;
    TEST_ASSERT_TRUE(velo_ptrie_last(trie, &key, &value));
    TEST_ASSERT_EQUAL_UINT64(200, key);
    TEST_ASSERT_EQUAL_UINT64(9, value);
    while (velo_ptrie_pop(trie, NULL) == 1) {
    }
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    TEST_ASSERT_FALSE(velo_ptrie_last(trie, &key, &value));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 5, &at));
    TEST_ASSERT_EQUAL_UINT64(0, at);
    drain(trie);
    velo_ptrie_destroy(trie);
}

static uint64_t
hash_word(void *ctx, uint64_t key)
{
    (void)ctx;
    return key * 0x9e3779b97f4a7c15ull;
}

static bool
eq_word(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

static void
test_append_many_takes_the_next_consecutive_indices(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append_many(trie, NULL, 0));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_append_many(trie, NULL, 3));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 5, NULL));
    /* Enough to cross several levels at either width. */
    enum { RUN = 3000 };
    static uintptr_t run[RUN];
    for (uintptr_t i = 0; i < RUN; i++) {
        run[i] = 11 * i + 3;
    }
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append_many(trie, run, RUN));
    TEST_ASSERT_EQUAL_size_t(RUN + 1, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_UINT64(5, velo_ptrie_find(trie, 0, 0));
    for (uint64_t i = 0; i < RUN; i++) {
        TEST_ASSERT_EQUAL_UINT64(11 * i + 3, velo_ptrie_find(trie, i + 1, 0));
    }
    /* After pops, a run starts at the index the last pop freed. */
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_pop(trie, NULL));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_pop(trie, NULL));
    uintptr_t two[2] = {77, 78};
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append_many(trie, two, 2));
    uint64_t key = 0;
    uintptr_t value = 0;
    TEST_ASSERT_TRUE(velo_ptrie_last(trie, &key, &value));
    TEST_ASSERT_EQUAL_UINT64(RUN, key);
    TEST_ASSERT_EQUAL_UINT64(78, value);
    TEST_ASSERT_EQUAL_UINT64(77, velo_ptrie_find(trie, RUN - 1, 0));
    drain(trie);
    velo_ptrie_destroy(trie);
}

static void
test_append_after_the_greatest_key_fails(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, UINT64_MAX, 111));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_append(trie, 333, NULL));
    uintptr_t run[2] = {444, 555};
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_append_many(trie, run, 2));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 0));
    TEST_ASSERT_EQUAL_size_t(1, velo_ptrie_count(trie));
    drain(trie);
    velo_ptrie_destroy(trie);
}

static void
test_a_keyed_trie_refuses_the_dense_ops(void)
{
    velo_ptrie_key_ops_t ops = {hash_word, eq_word, NULL, NULL};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    uint64_t key = 0;
    uintptr_t value = 0;
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_append(trie, 1, NULL));
    uintptr_t run[2] = {1, 2};
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_append_many(trie, run, 2));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_pop(trie, &value));
    TEST_ASSERT_FALSE(velo_ptrie_last(trie, &key, &value));
    velo_ptrie_destroy(trie);
}

/* A trie that references its values: pop hands its reference to the
 * caller, and a popped value outlives the trie's grace period. */
static atomic_long g_refs;

static void
ref_retain(void *ctx, uintptr_t value)
{
    (void)ctx;
    (void)value;
    atomic_fetch_add(&g_refs, 1);
}

static void
ref_release(void *ctx, uintptr_t value)
{
    (void)ctx;
    (void)value;
    atomic_fetch_sub(&g_refs, 1);
}

static void
test_pop_hands_the_trie_reference_to_the_caller(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_value_ops_t vops = {ref_retain, ref_release};
    velo_ptrie_t *trie = velo_ptrie_create_with(sizeof(uintptr_t), &vops, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    atomic_store(&g_refs, 0);
    for (uintptr_t i = 0; i < 10; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 0x1000 + i, NULL));
    }
    TEST_ASSERT_EQUAL_INT64(10, atomic_load(&g_refs));
    /* A run takes one reference per value, as single appends do. */
    uintptr_t run[3] = {0x2000, 0x2001, 0x2002};
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append_many(trie, run, 3));
    TEST_ASSERT_EQUAL_INT64(13, atomic_load(&g_refs));
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_pop(trie, NULL));
    }
    drain(trie);
    TEST_ASSERT_EQUAL_INT64(10, atomic_load(&g_refs));
    uintptr_t value = 0;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_pop(trie, &value));
    TEST_ASSERT_EQUAL_UINT64(0x1009, value);
    drain(trie);
    /* The trie's own reference went after the grace; the caller's stays. */
    TEST_ASSERT_EQUAL_INT64(10, atomic_load(&g_refs));
    ref_release(NULL, value);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_refs));
}

static void
test_at_reads_an_index_and_counts_back_from_the_end(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    uintptr_t value = 0;
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, 0, &value));
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, -1, &value));
    for (uint64_t i = 0; i < 3000; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 3 * i + 2, NULL));
    }
    for (int64_t i = 0; i < 3000; i++) {
        value = 0;
        TEST_ASSERT_TRUE(velo_ptrie_at(trie, i, &value));
        TEST_ASSERT_EQUAL_UINT64(3 * (uint64_t)i + 2, value);
        value = 0;
        TEST_ASSERT_TRUE(velo_ptrie_at(trie, -1 - i, &value));
        TEST_ASSERT_EQUAL_UINT64(3 * (uint64_t)(2999 - i) + 2, value);
    }
    value = 77;
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, 3000, &value));
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, -3001, &value));
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, INT64_MIN, &value));
    TEST_ASSERT_EQUAL_UINT64(77, value);
    drain(trie);
    velo_ptrie_destroy(trie);
}

static void
test_store_at_replaces_in_range_and_never_inserts(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, 0, 5));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, -1, 5));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    for (uintptr_t i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, i, NULL));
    }
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, 10, 1010));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, -1, 9999));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, -100, 4242));
    /* Already that value: still in range. */
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, 10, 1010));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, -1, 9999));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, 100, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, -101, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, INT64_MIN, 1));
    TEST_ASSERT_EQUAL_size_t(100, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_UINT64(1010, velo_ptrie_find(trie, 10, 0));
    TEST_ASSERT_EQUAL_UINT64(9999, velo_ptrie_find(trie, 99, 0));
    TEST_ASSERT_EQUAL_UINT64(4242, velo_ptrie_find(trie, 0, 0));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 100));
    drain(trie);
    velo_ptrie_destroy(trie);
}

/* update_at's callback: add ctx's step; a step of 0 declines. */
static unsigned g_update_calls;

static bool
add_step(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    g_update_calls++;
    TEST_ASSERT_TRUE(present);
    uintptr_t step = *(const uintptr_t *)ctx;
    *out = old + step;
    return step != 0;
}

static void
test_update_at_computes_in_range_and_never_inserts(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    uintptr_t step = 5;
    g_update_calls = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update_at(trie, 0, add_step, &step));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update_at(trie, -1, add_step, &step));
    TEST_ASSERT_EQUAL_UINT(0, g_update_calls); /* never on an absent one */
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    for (uintptr_t i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, i * 100, NULL));
    }
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update_at(trie, 10, add_step, &step));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update_at(trie, -1, add_step, &step));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update_at(trie, -100, add_step, &step));
    TEST_ASSERT_EQUAL_UINT64(1005, velo_ptrie_find(trie, 10, 0));
    TEST_ASSERT_EQUAL_UINT64(9905, velo_ptrie_find(trie, 99, 0));
    TEST_ASSERT_EQUAL_UINT64(5, velo_ptrie_find(trie, 0, 0));
    /* A declined update is still in range, and writes nothing. */
    uintptr_t none = 0;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update_at(trie, 10, add_step, &none));
    TEST_ASSERT_EQUAL_UINT64(1005, velo_ptrie_find(trie, 10, 0));
    unsigned calls = g_update_calls;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update_at(trie, 100, add_step, &step));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update_at(trie, -101, add_step, &step));
    TEST_ASSERT_EQUAL_INT(
        0, velo_ptrie_update_at(trie, INT64_MIN, add_step, &step));
    TEST_ASSERT_EQUAL_UINT(calls, g_update_calls);
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_update_at(trie, 0, NULL, &step));
    TEST_ASSERT_EQUAL_size_t(100, velo_ptrie_count(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 100));
    drain(trie);
    velo_ptrie_destroy(trie);
}

static void
test_dense_reads_and_stores_refuse_a_keyed_trie(void)
{
    velo_ptrie_key_ops_t ops = {hash_word, eq_word, NULL, NULL};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    uintptr_t value = 0;
    TEST_ASSERT_FALSE(velo_ptrie_at(trie, 0, &value));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_store_at(trie, 0, 1));
    uintptr_t step = 1;
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_update_at(trie, 0, add_step, &step));
    velo_ptrie_destroy(trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_append_takes_consecutive_indices_from_zero);
    RUN_TEST(test_pop_removes_the_last_and_returns_its_value);
    RUN_TEST(test_append_many_takes_the_next_consecutive_indices);
    RUN_TEST(test_append_after_the_greatest_key_fails);
    RUN_TEST(test_a_keyed_trie_refuses_the_dense_ops);
    RUN_TEST(test_pop_hands_the_trie_reference_to_the_caller);
    RUN_TEST(test_at_reads_an_index_and_counts_back_from_the_end);
    RUN_TEST(test_store_at_replaces_in_range_and_never_inserts);
    RUN_TEST(test_update_at_computes_in_range_and_never_inserts);
    RUN_TEST(test_dense_reads_and_stores_refuse_a_keyed_trie);
    RUN_TEST(test_walk_slice_visits_exactly_the_window);
    return UNITY_END();
}
