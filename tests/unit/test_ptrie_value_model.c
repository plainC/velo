/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_value_model.c
 * @brief What a ptrie stores per key: the value model.
 *
 * Compiles ptrie.c in with an allocator that counts live nodes and bytes, so
 * a trie's storage can be stated exactly. A map stores a 16-byte header per
 * node, one word per edge (a child pointer) and one word per key (its
 * value): no index, because the path is the key. A key alone in its subtree
 * is held INLINE in its parent instead, as its key word and its value word,
 * behind one datamap word per parent that holds any. A set (a trie of no
 * value, velo_ptrie_create_with(0, NULL, NULL)) stores the same minus the
 * value word. The key shapes are a dense int sequence (a list), random keys
 * and keys spread over the high bits.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"

#include "unity.h"

static size_t g_live_nodes;
static size_t g_live_bytes;
static size_t g_max_block; /* the largest block allocated */

static void *
counting_alloc(size_t size)
{
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        g_live_nodes++;
        g_live_bytes += size;
        g_max_block = size > g_max_block ? size : g_max_block;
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

#define HEADER_BYTES 16u
#define WORD_BYTES ((size_t)sizeof(uintptr_t))

void
setUp(void)
{
}

void
tearDown(void)
{
}

typedef enum { SHAPE_SEQ, SHAPE_RANDOM, SHAPE_HIGH } shape_t;

static uint64_t
mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t
key_of(shape_t shape, uint64_t i)
{
    switch (shape) {
    case SHAPE_SEQ:
        return i;
    case SHAPE_RANDOM:
        return mix(i);
    case SHAPE_HIGH:
        return (i << 40) | 0x8000000000000000ull;
    }
    return i;
}

typedef struct {
    size_t nodes;
    size_t bytes;
    size_t walked;   /* nodes the walk visits */
    size_t inlined;  /* inline entries */
    size_t datamaps; /* internal nodes holding inline entries */
} storage_t;

static void
count_node(velo_ptrie_node_t *node, unsigned bit, void *ctx)
{
    storage_t *st = ctx;
    st->walked++;
    if (!pt_node_deepest(node, bit) && pt_node_inline_count(node) > 0) {
        st->inlined += pt_node_inline_count(node);
        st->datamaps++;
    }
}

/* Load @p n keys of @p shape into a fresh trie of @p value_bytes, drain its
 * limbo, and return the live storage; checks every key reads back. */
static storage_t
load(shape_t shape, size_t n, size_t value_bytes)
{
    size_t nodes0 = g_live_nodes;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_t *trie = velo_ptrie_create_with(value_bytes, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_ptrie_insert(trie, key_of(shape, i), i + 7));
    }
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
    TEST_ASSERT_EQUAL_size_t(n, velo_ptrie_count(trie));
    for (uint64_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(velo_ptrie_contains(trie, key_of(shape, i)));
        uintptr_t want = value_bytes ? (uintptr_t)(i + 7) : 1;
        TEST_ASSERT_EQUAL_UINT64(want,
                                 velo_ptrie_find(trie, key_of(shape, i), 0));
    }
    storage_t st = {g_live_nodes - nodes0, g_live_bytes - bytes0, 0, 0, 0};
    velo_ptrie_node_t *root = pt_root_node(atomic_load(&trie->root));
    if (root) {
        pt_walk_post(root, 0, count_node, &st);
    }
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(nodes0, g_live_nodes);
    TEST_ASSERT_EQUAL_size_t(bytes0, g_live_bytes);
    return st;
}

/* Headers, one word per edge, one value word per key, and per inline key
 * its key word behind its parent's datamap word: nothing else (no index).
 * @p inlined is how many keys are alone in their subtree, so inline. */
static void
check_exact(shape_t shape, size_t n, size_t inlined)
{
    storage_t map = load(shape, n, sizeof(uintptr_t));
    storage_t set = load(shape, n, 0);
    TEST_ASSERT_EQUAL_size_t(inlined, map.inlined);
    TEST_ASSERT_EQUAL_size_t(inlined, set.inlined);
    TEST_ASSERT_EQUAL_size_t(map.walked, map.nodes);
    TEST_ASSERT_EQUAL_size_t(map.walked, set.walked);
    TEST_ASSERT_EQUAL_size_t(map.datamaps, set.datamaps);
    size_t edges = map.walked - 1;
    TEST_ASSERT_EQUAL_size_t(HEADER_BYTES * map.walked + WORD_BYTES * edges +
                                 WORD_BYTES * map.datamaps +
                                 WORD_BYTES * (n + inlined),
                             map.bytes);
    TEST_ASSERT_EQUAL_size_t(map.nodes, set.nodes);
    TEST_ASSERT_EQUAL_size_t(HEADER_BYTES * set.walked + WORD_BYTES * edges +
                                 WORD_BYTES * set.datamaps +
                                 WORD_BYTES * inlined,
                             set.bytes);
    TEST_ASSERT_EQUAL_size_t(map.bytes - WORD_BYTES * n, set.bytes);
    printf("value model: %s n=%zu: map %.2f B/key, set %.2f B/key\n",
           shape == SHAPE_SEQ      ? "seq"
           : shape == SHAPE_RANDOM ? "random"
                                   : "high",
           n, (double)map.bytes / (double)n, (double)set.bytes / (double)n);
}

void
test_a_list_stores_no_index(void)
{
    /* Dense keys fill deepest nodes: none is alone in its subtree. */
    check_exact(SHAPE_SEQ, 1, 0);
    check_exact(SHAPE_SEQ, 1000, 0);
    check_exact(SHAPE_SEQ, 100000, 0);
}

void
test_random_keys_are_inline(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE(
        "a node-layout pin: VELO_PTRIE_KB packs small subtrees as buckets");
#endif
    /* No two of these share a deepest node: every key is inline, but a
     * lone key, which is the root's chain. */
    check_exact(SHAPE_RANDOM, 1, 0);
    check_exact(SHAPE_RANDOM, 1000, 1000);
    check_exact(SHAPE_RANDOM, 100000, 100000);
}

void
test_high_bit_keys_are_inline(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE(
        "a node-layout pin: VELO_PTRIE_KB packs small subtrees as buckets");
#endif
    check_exact(SHAPE_HIGH, 1000, 1000);
}

/* The largest node: 2^WIDTH keys alone in their subtrees under one branch
 * level, every branch inline (a datamap word and 2^WIDTH key and value
 * words). It is a pool block, not malloc: 1048 bytes at WIDTH 6. */
void
test_the_largest_node_is_a_pool_block(void)
{
    velo_ptrie_t *map = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(map);
    g_max_block = 0;
    for (uint64_t i = 0; i < BRANCHES; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, i << WIDTH, i + 1));
    }
    size_t largest = HEADER_BYTES + (1 + 2 * (size_t)BRANCHES) * WORD_BYTES;
    TEST_ASSERT_EQUAL_size_t(largest, g_max_block);
    TEST_ASSERT_EQUAL_size_t(BRANCHES == 64 ? 1048 : 536, largest);
    TEST_ASSERT_TRUE(largest <= VELO_PTRIE_POOL_MAX_BLOCK);
    velo_ptrie_node_t *root = pt_root_node(atomic_load(&map->root));
    TEST_ASSERT_EQUAL_UINT(BRANCHES, pt_node_inline_count(root));
    TEST_ASSERT_EQUAL_size_t(largest, pt_node_bytes(&map->model, root, false));
    for (uint64_t i = 0; i < BRANCHES; i++) {
        TEST_ASSERT_EQUAL_UINT64(i + 1, velo_ptrie_find(map, i << WIDTH, 0));
    }
    velo_ptrie_destroy(map);
}

/* velo_ptrie_lookup tells every stored word, the find sentinels included,
 * from an absent key; a set's present key reads 1. */
void
test_lookup_tells_value_from_absence(void)
{
    velo_ptrie_t *map = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(map);
    uintptr_t v = 7;
    TEST_ASSERT_FALSE(velo_ptrie_lookup(map, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(7, v);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, 2, UINTPTR_MAX));
    TEST_ASSERT_TRUE(velo_ptrie_lookup(map, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(0, v);
    TEST_ASSERT_TRUE(velo_ptrie_lookup(map, 2, &v));
    TEST_ASSERT_EQUAL_UINT64(UINTPTR_MAX, v);
    TEST_ASSERT_FALSE(velo_ptrie_lookup(map, 3, &v));
    TEST_ASSERT_FALSE(velo_ptrie_lookup(NULL, 1, &v));
    velo_ptrie_destroy(map);
    velo_ptrie_t *set = velo_ptrie_create_with(0, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, 5, 0));
    TEST_ASSERT_TRUE(velo_ptrie_lookup(set, 5, &v));
    TEST_ASSERT_EQUAL_UINT64(1, v);
    velo_ptrie_destroy(set);
}

/* A set takes the map's calls: the value is ignored, a re-insert writes
 * nothing, and presence is the answer. */
void
test_set_semantics(void)
{
    velo_ptrie_t *set = velo_ptrie_create_with(0, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    TEST_ASSERT_FALSE(velo_ptrie_contains(set, 42));
    TEST_ASSERT_EQUAL_UINT64(99, velo_ptrie_find(set, 42, 99));
    for (uint64_t i = 0; i < 500; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, mix(i), i));
    }
    while (velo_ptrie_pending(set) > 0) {
        (void)velo_ptrie_reclaim(set);
    }
    size_t nodes = g_live_nodes;
    for (uint64_t i = 0; i < 500; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, mix(i), i + 1));
    }
    /* Nothing was written: no node retired, none allocated. */
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(set));
    TEST_ASSERT_EQUAL_size_t(nodes, g_live_nodes);
    TEST_ASSERT_EQUAL_size_t(500, velo_ptrie_count(set));
    TEST_ASSERT_FALSE(velo_ptrie_contains(set, mix(500)));
    velo_ptrie_destroy(set);
}

/* A map key re-inserted with its current value writes nothing; a new value
 * still writes. */
void
test_map_reinsert_same_value_writes_nothing(void)
{
    velo_ptrie_t *map = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(map);
    for (uint64_t i = 0; i < 500; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, mix(i), i));
    }
    while (velo_ptrie_pending(map) > 0) {
        (void)velo_ptrie_reclaim(map);
    }
    size_t nodes = g_live_nodes;
    for (uint64_t i = 0; i < 500; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, mix(i), i));
    }
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(map));
    TEST_ASSERT_EQUAL_size_t(nodes, g_live_nodes);
    TEST_ASSERT_EQUAL_size_t(500, velo_ptrie_count(map));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, mix(7), 1234));
    TEST_ASSERT_TRUE(velo_ptrie_pending(map) > 0);
    TEST_ASSERT_EQUAL_UINT64(1234, velo_ptrie_find(map, mix(7), 0));
    velo_ptrie_destroy(map);
}

/* contains answers presence in a map even for a value equal to the
 * not-found sentinel; only 0 and a word are value sizes. */
void
test_contains_and_value_sizes(void)
{
    velo_ptrie_t *map = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(map);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(map, 5, 0));
    TEST_ASSERT_TRUE(velo_ptrie_contains(map, 5));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_find(map, 5, 0));
    TEST_ASSERT_FALSE(velo_ptrie_contains(map, 6));
    TEST_ASSERT_FALSE(velo_ptrie_contains(NULL, 5));
    velo_ptrie_destroy(map);
    TEST_ASSERT_NULL(velo_ptrie_create_with(1, NULL, NULL));
    TEST_ASSERT_NULL(velo_ptrie_create_with(2 * sizeof(uintptr_t), NULL, NULL));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_list_stores_no_index);
    RUN_TEST(test_random_keys_are_inline);
    RUN_TEST(test_high_bit_keys_are_inline);
    RUN_TEST(test_the_largest_node_is_a_pool_block);
    RUN_TEST(test_lookup_tells_value_from_absence);
    RUN_TEST(test_set_semantics);
    RUN_TEST(test_map_reinsert_same_value_writes_nothing);
    RUN_TEST(test_contains_and_value_sizes);
    return UNITY_END();
}
