/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_remove.c
 * @brief velo_ptrie_remove, and the shape a removal leaves.
 *
 * Compiles ptrie.c in with an allocator that counts live nodes and bytes. A
 * removal folds away the node a key leaves empty and the internal node it
 * leaves with one child, and puts a key it leaves alone in its subtree
 * inline in the parent, so a trie whose keys were inserted and removed has
 * exactly the nodes and bytes of a fresh build of the keys it holds.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"

#include "unity.h"

static size_t g_live_nodes;
static size_t g_live_bytes;

static void *
counting_alloc(size_t size)
{
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        g_live_nodes++;
        g_live_bytes += size;
    }
    return p;
}

static void
counting_release(void *p, size_t size)
{
    if (p) {
        g_live_nodes--;
        g_live_bytes -= size;
    }
    velo_ptrie_pool_free(p, size);
}

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
/* The unity include is the point: the counting allocator replaces the
 * seam's for this translation unit only. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

void
setUp(void)
{
}

void
tearDown(void)
{
}

static uint64_t
mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static void
drain(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
}

typedef struct {
    size_t nodes;
    size_t bytes;
} storage_t;

static storage_t
storage_now(void)
{
    storage_t st = {g_live_nodes, g_live_bytes};
    return st;
}

void
test_remove_present_and_absent(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(trie, 7)); /* empty trie */
    for (uint64_t i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), i + 1));
    }
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(trie, mix(1000)));
    TEST_ASSERT_EQUAL_size_t(100, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, mix(10)));
    TEST_ASSERT_EQUAL_size_t(99, velo_ptrie_count(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, mix(10)));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(trie, mix(10)));
    for (uint64_t i = 0; i < 100; i++) {
        if (i != 10) {
            TEST_ASSERT_EQUAL_UINT64(i + 1, velo_ptrie_find(trie, mix(i), 0));
        }
    }
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_remove(NULL, 1));
    velo_ptrie_destroy(trie);
}

/* Removing every key empties the trie: no node is left once its limbo
 * drains, and it is usable again. */
void
test_remove_the_last_key(void)
{
    storage_t empty = storage_now();
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 42, 1));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, 42));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 42));
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(empty.nodes, g_live_nodes);

    for (uint64_t i = 0; i < 300; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, mix(i), i + 1));
    }
    for (uint64_t i = 0; i < 300; i++) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, mix(i)));
    }
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(empty.nodes, g_live_nodes);
    TEST_ASSERT_EQUAL_size_t(empty.bytes, g_live_bytes);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 5, 6));
    TEST_ASSERT_EQUAL_UINT64(6, velo_ptrie_find(trie, 5, 0));
    velo_ptrie_destroy(trie);
}

typedef uint64_t (*key_fn)(uint64_t i);

static uint64_t
key_random(uint64_t i)
{
    return mix(i);
}

static uint64_t
key_seq(uint64_t i)
{
    return i;
}

static uint64_t
key_clustered(uint64_t i)
{
    /* Runs of near keys under far-apart prefixes: deep splits. */
    return (mix(i / 8) & ~(uint64_t)0xffff) | (i % 8) * 37;
}

/* Below 1000000 a random key; from there the TWIN of a random key (its last
 * level differs), so the two share a deepest node, and removing the twin
 * leaves the key alone in its subtree: inline in the parent again. */
static uint64_t
key_twin(uint64_t i)
{
    return i < 1000000 ? mix(i) : mix((i - 1000000) % 1000) ^ 1;
}

/* Insert the keep set plus extras, remove the extras (in another order), and
 * the trie holds exactly the nodes and bytes of a fresh build of the keep
 * set; one insert-then-remove gives the bytes back. */
static void
check_collapse(key_fn key, size_t value_bytes, size_t keep, size_t extra)
{
    storage_t base = storage_now();
    velo_ptrie_t *fresh = velo_ptrie_create_with(value_bytes, NULL, NULL);
    TEST_ASSERT_NOT_NULL(fresh);
    for (uint64_t i = 0; i < keep; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(fresh, key(i), i + 1));
    }
    drain(fresh);
    storage_t want = {g_live_nodes - base.nodes, g_live_bytes - base.bytes};

    storage_t base2 = storage_now();
    velo_ptrie_t *trie = velo_ptrie_create_with(value_bytes, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    /* Extras interleaved with the keep set, so removals cut inside it. */
    for (uint64_t i = 0; i < keep + extra; i++) {
        uint64_t k = i < keep ? key(i) : key(1000000 + i);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, i + 1));
    }
    for (uint64_t j = 0; j < extra; j++) {
        uint64_t i = keep + (j * 7919) % extra;
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, key(1000000 + i)));
    }
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(keep, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_size_t(want.nodes, g_live_nodes - base2.nodes);
    TEST_ASSERT_EQUAL_size_t(want.bytes, g_live_bytes - base2.bytes);
    for (uint64_t i = 0; i < keep; i++) {
        TEST_ASSERT_TRUE(velo_ptrie_contains(trie, key(i)));
    }

    /* One key in and out: bytes per key back to the value before it. */
    for (uint64_t i = 0; i < 64; i++) {
        uint64_t k = key(2000000 + i);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, 1));
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, k));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(want.nodes, g_live_nodes - base2.nodes);
        TEST_ASSERT_EQUAL_size_t(want.bytes, g_live_bytes - base2.bytes);
    }
    velo_ptrie_destroy(trie);
    velo_ptrie_destroy(fresh);
}

void
test_collapse_restores_the_fresh_shape(void)
{
    check_collapse(key_random, sizeof(uintptr_t), 2000, 1500);
    check_collapse(key_seq, sizeof(uintptr_t), 3000, 2000);
    check_collapse(key_clustered, sizeof(uintptr_t), 2000, 2000);
    check_collapse(key_random, 0, 2000, 1500);
    check_collapse(key_seq, 0, 3000, 2000);
    check_collapse(key_clustered, 0, 2000, 2000);
    check_collapse(key_twin, sizeof(uintptr_t), 2000, 1000);
    check_collapse(key_twin, 0, 2000, 1000);
    check_collapse(key_random, sizeof(uintptr_t), 1, 1);
    check_collapse(key_random, sizeof(uintptr_t), 2, 300);
}

/* The root's shapes as keys come and go: one key is the root's chain (a
 * deepest node holding its value word), two keys apart above the last level
 * are one internal node holding both inline (a datamap word, then each key
 * word and value word), and two keys that differ only in the last level are
 * one deepest node; each removal returns to the one-key chain. */
static void
check_root_transitions(size_t value_bytes)
{
    size_t vw = value_bytes ? 1 : 0; /* value words per key */
    size_t w = sizeof(uintptr_t);
    storage_t base = storage_now();
    velo_ptrie_t *trie = velo_ptrie_create_with(value_bytes, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    const uint64_t a = 0x0123456789abcdefull;
    const uint64_t far_key = a ^ 0x8000000000000000ull; /* apart at the top */
    const uint64_t near_key = a ^ 1; /* apart at the bottom */
    const size_t chain = 16 + vw * w;
    for (int round = 0; round < 3; round++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, a, 1));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(chain, g_live_bytes - base.bytes);

        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, far_key, 2));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(16 + w + 2 * (1 + vw) * w,
                                 g_live_bytes - base.bytes);
        TEST_ASSERT_EQUAL_UINT64(value_bytes ? 2 : 1,
                                 velo_ptrie_find(trie, far_key, 0));
        TEST_ASSERT_EQUAL_INT(
            1, velo_ptrie_remove(trie, round == 1 ? a : far_key));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(chain, g_live_bytes - base.bytes);
        if (round == 1) {
            TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, far_key));
            TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, a, 1));
        }

        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, near_key, 3));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(16 + 2 * vw * w, g_live_bytes - base.bytes);
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, near_key));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(chain, g_live_bytes - base.bytes);
        TEST_ASSERT_EQUAL_UINT64(1, velo_ptrie_find(trie, a, 0));

        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, a));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(0, g_live_nodes - base.nodes);
    }
    velo_ptrie_destroy(trie);
}

void
test_root_chain_and_inline_transitions(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE(
        "a node-layout pin: VELO_PTRIE_KB packs small subtrees as buckets");
#endif
    check_root_transitions(sizeof(uintptr_t));
    check_root_transitions(0);
}

/* K-bucket leaves (VELO_PTRIE_KB=K): K keys in pairs under the top levels,
 * each pair apart far below, are ONE block, the root bucket (a header word,
 * K value words, K 8-byte suffixes); the K+1st key splits it into a root
 * node over a bucket per pair, and removing that key merges them back into
 * the same bucket. */
#if VELO_PTRIE_KB
static uint64_t
pair_key(uint64_t i)
{
    return ((i / 2 + 1) << 56) | ((i % 2) << 20) | 0x1234;
}
#endif

static void
check_root_bucket(size_t value_bytes)
{
#if VELO_PTRIE_KB
    const unsigned k = VELO_PTRIE_KB;
    size_t vw = value_bytes ? 1 : 0;
    size_t w = sizeof(uintptr_t);
    const size_t bucket = w + k * vw * w + k * w;
    storage_t base = storage_now();
    velo_ptrie_t *trie = velo_ptrie_create_with(value_bytes, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    for (unsigned round = 0; round < 3; round++) {
        for (uint64_t i = 0; i < k; i++) {
            TEST_ASSERT_EQUAL_INT(0,
                                  velo_ptrie_insert(trie, pair_key(i), i + 1));
        }
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(bucket, g_live_bytes - base.bytes);
        const uint64_t extra = pair_key(2 * ((k + 1) / 2) + 2);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, extra, 99));
        drain(trie);
        TEST_ASSERT_TRUE(g_live_nodes - base.nodes > 1);
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, extra));
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(1, g_live_nodes - base.nodes);
        TEST_ASSERT_EQUAL_size_t(bucket, g_live_bytes - base.bytes);
        for (uint64_t i = 0; i < k; i++) {
            uint64_t key = pair_key(i);
            TEST_ASSERT_EQUAL_UINT64(value_bytes ? i + 1 : 1,
                                     velo_ptrie_find(trie, key, 0));
            TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, key));
        }
        drain(trie);
        TEST_ASSERT_EQUAL_size_t(0, g_live_nodes - base.nodes);
    }
    velo_ptrie_destroy(trie);
#else
    (void)value_bytes;
#endif
}

void
test_k_buckets_split_and_merge_at_the_root(void)
{
#if !VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("needs a VELO_PTRIE_KB build");
#endif
    check_root_bucket(sizeof(uintptr_t));
    check_root_bucket(0);
}

/* Removing from a set reports presence as a map does. */
void
test_remove_from_a_set(void)
{
    velo_ptrie_t *set = velo_ptrie_create_with(0, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    for (uint64_t i = 0; i < 64; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, i, 0));
    }
    for (uint64_t i = 0; i < 64; i += 2) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(set, i));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(set, i));
    }
    TEST_ASSERT_EQUAL_size_t(32, velo_ptrie_count(set));
    for (uint64_t i = 0; i < 64; i++) {
        TEST_ASSERT_EQUAL(i % 2 == 1, velo_ptrie_contains(set, i));
    }
    velo_ptrie_destroy(set);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_remove_present_and_absent);
    RUN_TEST(test_remove_the_last_key);
    RUN_TEST(test_collapse_restores_the_fresh_shape);
    RUN_TEST(test_remove_from_a_set);
    RUN_TEST(test_root_chain_and_inline_transitions);
    RUN_TEST(test_k_buckets_split_and_merge_at_the_root);
    return UNITY_END();
}
