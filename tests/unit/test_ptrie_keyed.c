/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_keyed.c
 * @brief A KEYED ptrie: hashed keys, stored key words, collision buckets.
 *
 * The keys are refcounted objects whose hash the test chooses: a constant
 * (every key in one bucket), a few values (a few buckets), or a mix (no
 * collision). Every op runs on a map and a set and is checked against a
 * model, lookups through an EQUAL but distinct key word. ptrie.c is compiled
 * in with an allocator that counts live blocks and bytes, so the storage is
 * stated exactly: with no collision a keyed trie stores the key word of
 * every key in a deepest node, and an inline key (alone in its subtree)
 * stores its key word in either trie, and a bucket left one key folds back
 * to that. The trie's key references balance: one per stored key, dropped a
 * grace period after the key leaves, or at destroy.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"

#include "unity.h"

static size_t g_live_blocks;
static size_t g_live_bytes;

static void *
counting_alloc(size_t size)
{
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        g_live_blocks++;
        g_live_bytes += size;
    }
    return p;
}

static void
counting_release(void *p, size_t size)
{
    if (p) {
        g_live_blocks--;
        g_live_bytes -= size;
    }
    velo_ptrie_pool_free(p, size);
}

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
/* The unity include is the point: the counting allocator replaces the
 * seam's for this translation unit only, and the walk is reachable. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

#define WORD_BYTES ((size_t)sizeof(uintptr_t))

/* -------------------------------------------------------------------------- */
/*                                   KEYS */
/* -------------------------------------------------------------------------- */

typedef struct {
    int refs;
    uint64_t id;
} tkey_t;

static size_t g_keys_live;

static uint64_t
mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t
tkey(uint64_t id)
{
    tkey_t *k = malloc(sizeof(*k));
    TEST_ASSERT_NOT_NULL(k);
    k->refs = 1;
    k->id = id;
    g_keys_live++;
    return (uint64_t)(uintptr_t)k;
}

static tkey_t *
tk(uint64_t key)
{
    return (tkey_t *)(uintptr_t)key;
}

static void
tkey_release(void *key)
{
    tkey_t *k = key;
    TEST_ASSERT_TRUE(k->refs > 0);
    if (--k->refs == 0) {
        g_keys_live--;
        free(k);
    }
}

static void
tkey_retain(void *ctx, uint64_t key)
{
    (void)ctx;
    tk(key)->refs++;
}

static void
tkey_drop(void *ctx, uint64_t key)
{
    (void)ctx;
    tkey_release(tk(key));
}

static bool
tkey_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return tk(a)->id == tk(b)->id;
}

/* The hash decides the collision rate. */
static uint64_t
hash_const(void *ctx, uint64_t key)
{
    (void)ctx;
    (void)key;
    return 42;
}

static uint64_t
hash_four(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(tk(key)->id % 4);
}

static uint64_t
hash_pairs(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(tk(key)->id / 2);
}

static uint64_t
hash_mix(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(tk(key)->id);
}

static velo_ptrie_key_ops_t
ops_of(uint64_t (*hash)(void *, uint64_t))
{
    velo_ptrie_key_ops_t ops = {hash, tkey_eq, tkey_retain, tkey_drop};
    return ops;
}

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

/* Find through a fresh, equal key word, then drop it. */
static uintptr_t
find_id(velo_ptrie_t *trie, uint64_t id, uintptr_t not_found)
{
    uint64_t probe = tkey(id);
    uintptr_t v = velo_ptrie_find(trie, probe, not_found);
    TEST_ASSERT_EQUAL_INT(velo_ptrie_contains(trie, probe) ? 1 : 0,
                          v != not_found ? 1 : 0);
    tkey_release(tk(probe));
    return v;
}

static int
remove_id(velo_ptrie_t *trie, uint64_t id)
{
    uint64_t probe = tkey(id);
    int rc = velo_ptrie_remove(trie, probe);
    tkey_release(tk(probe));
    return rc;
}

static int
insert_id(velo_ptrie_t *trie, uint64_t id, uintptr_t value)
{
    uint64_t k = tkey(id);
    int rc = velo_ptrie_insert(trie, k, value);
    tkey_release(tk(k));
    return rc;
}

static bool
add_ten(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    uintptr_t *seen = ctx;
    *seen = present ? old : (uintptr_t)-1;
    *out = (present ? old : 0) + 10;
    return true;
}

/* The bucket at @p key's branch, or NULL (a plain entry, or absent). */
static const pt_bucket_t *
bucket_of(velo_ptrie_t *trie, uint64_t key)
{
    pt_path_t path;
    pt_descend(&trie->model, pt_root_node(atomic_load(&trie->root)), key,
               &path);
    if (path.end == PT_END_SPLIT || path.end == PT_END_EMPTY) {
        return NULL;
    }
    const pt_step_t *step = &path.steps[path.depth - 1];
    if (!pt_node_has_child(step->node, step->index)) {
        return NULL;
    }
    const word_t *entries;
    unsigned n;
    return pt_leaf_branch(step->node,
                          pt_node_shape(&trie->model, step->node, true),
                          step->index, &entries, &n);
}

/* -------------------------------------------------------------------------- */
/*                         EVERY OP, ONE BUCKET */
/* -------------------------------------------------------------------------- */

enum { BUCKET_KEYS = 40 };

static void
every_op_on(size_t value_bytes, uint64_t (*hash)(void *, uint64_t))
{
    size_t blocks0 = g_live_blocks;
    velo_ptrie_key_ops_t ops = ops_of(hash);
    velo_ptrie_t *trie = velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    bool set = (value_bytes == 0);

    for (uint64_t id = 0; id < BUCKET_KEYS; id++) {
        TEST_ASSERT_EQUAL_INT(0, insert_id(trie, id, id + 100));
        TEST_ASSERT_EQUAL_size_t(id + 1, velo_ptrie_count(trie));
    }
    for (uint64_t id = 0; id < BUCKET_KEYS; id++) {
        TEST_ASSERT_EQUAL_UINT64(set ? 1 : id + 100, find_id(trie, id, 0));
    }
    TEST_ASSERT_EQUAL_UINT64(7, find_id(trie, BUCKET_KEYS, 7));

    /* A replace through an equal key word keeps the stored one. */
    uint64_t again = tkey(3);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, again, 333));
    TEST_ASSERT_EQUAL_INT(1, tk(again)->refs);
    tkey_release(tk(again));
    TEST_ASSERT_EQUAL_UINT64(set ? 1 : 333, find_id(trie, 3, 0));
    TEST_ASSERT_EQUAL_size_t(BUCKET_KEYS, velo_ptrie_count(trie));

    /* update: the callback sees the key's own value, present or absent. */
    uintptr_t seen = 0;
    uint64_t k5 = tkey(5);
    TEST_ASSERT_EQUAL_INT(set ? 0 : 1,
                          velo_ptrie_update(trie, k5, add_ten, &seen));
    TEST_ASSERT_EQUAL_UINT64(set ? 1 : 105, seen);
    tkey_release(tk(k5));
    TEST_ASSERT_EQUAL_UINT64(set ? 1 : 115, find_id(trie, 5, 0));
    uint64_t knew = tkey(BUCKET_KEYS);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, knew, add_ten, &seen));
    TEST_ASSERT_EQUAL_UINT64((uintptr_t)-1, seen);
    TEST_ASSERT_EQUAL_INT(2, tk(knew)->refs); /* now the trie's too */
    tkey_release(tk(knew));
    TEST_ASSERT_EQUAL_UINT64(set ? 1 : 10, find_id(trie, BUCKET_KEYS, 0));
    TEST_ASSERT_EQUAL_size_t(BUCKET_KEYS + 1, velo_ptrie_count(trie));

    /* remove, every key, in an order that leaves buckets of every size. */
    TEST_ASSERT_EQUAL_INT(0, remove_id(trie, BUCKET_KEYS + 1));
    for (uint64_t j = 0; j <= BUCKET_KEYS; j++) {
        uint64_t id = (j * 7) % (BUCKET_KEYS + 1);
        TEST_ASSERT_EQUAL_INT(1, remove_id(trie, id));
        TEST_ASSERT_EQUAL_INT(0, remove_id(trie, id));
        TEST_ASSERT_EQUAL_UINT64(9, find_id(trie, id, 9));
        TEST_ASSERT_EQUAL_size_t(BUCKET_KEYS - j, velo_ptrie_count(trie));
    }
    /* The last key's removal empties the trie. */
    TEST_ASSERT_NULL(pt_root_node(atomic_load(&trie->root)));
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
    velo_ptrie_destroy(trie);
}

void
test_every_op_on_one_bucket_map(void)
{
    every_op_on(sizeof(uintptr_t), hash_const);
}

void
test_every_op_on_one_bucket_set(void)
{
    every_op_on(0, hash_const);
}

void
test_every_op_on_four_buckets(void)
{
    every_op_on(sizeof(uintptr_t), hash_four);
    every_op_on(0, hash_four);
}

void
test_every_op_without_collisions(void)
{
    every_op_on(sizeof(uintptr_t), hash_mix);
    every_op_on(0, hash_mix);
}

/* -------------------------------------------------------------------------- */
/*                           STORAGE, EXACTLY */
/* -------------------------------------------------------------------------- */

typedef struct {
    size_t blocks;
    size_t bytes;
    size_t leaves;   /* deepest nodes */
    size_t nodes;    /* every node (walked) */
    size_t inlined;  /* inline entries */
    size_t datamaps; /* internal nodes holding inline entries */
} storage_t;

static void
count_leaf(velo_ptrie_node_t *node, unsigned bit, void *ctx)
{
    storage_t *st = ctx;
    st->nodes++;
    if (pt_node_deepest(node, bit)) {
        st->leaves++;
    } else if (pt_node_inline_count(node) > 0) {
        st->inlined += pt_node_inline_count(node);
        st->datamaps++;
    }
}

static storage_t
storage(velo_ptrie_t *trie, size_t blocks0, size_t bytes0)
{
    drain(trie);
    storage_t st = {g_live_blocks - blocks0, g_live_bytes - bytes0, 0, 0, 0, 0};
    velo_ptrie_node_t *root = pt_root_node(atomic_load(&trie->root));
    if (root) {
        pt_walk_post(root, 0, count_leaf, &st);
    }
    return st;
}

/* A keyed trie of ids [0, n) under @p hash, its storage; destroyed. */
static storage_t
load_keyed(size_t value_bytes, uint64_t (*hash)(void *, uint64_t), size_t n)
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops = ops_of(hash);
    velo_ptrie_t *trie = velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t id = 0; id < n; id++) {
        TEST_ASSERT_EQUAL_INT(0, insert_id(trie, id, id + 1));
    }
    storage_t st = storage(trie, blocks0, bytes0);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
    return st;
}

/* A plain map of the keys @p path(0..n), its storage; destroyed. */
static storage_t
load_plain(uint64_t (*path)(uint64_t), size_t n)
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, path(i), i + 1));
    }
    storage_t st = storage(trie, blocks0, bytes0);
    velo_ptrie_destroy(trie);
    return st;
}

static uint64_t
path_mix(uint64_t i)
{
    return mix(i);
}

/* With no collision a key costs its stored word and nothing else: no
 * bucket, no mask. */
void
test_no_collision_costs_one_key_word(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE(
        "a node-layout pin: VELO_PTRIE_KB packs small subtrees as buckets");
#endif
    for (size_t n = 1; n <= 100000; n *= 10) {
        storage_t plain = load_plain(path_mix, n);
        storage_t map = load_keyed(sizeof(uintptr_t), hash_mix, n);
        storage_t set = load_keyed(0, hash_mix, n);
        TEST_ASSERT_EQUAL_size_t(plain.blocks, map.blocks);
        TEST_ASSERT_EQUAL_size_t(plain.blocks, set.blocks);
        /* An inline entry stores the key word in either trie: the keyed
         * map pays its word only in a deepest node, the keyed set's
         * inline entry has no value word. */
        TEST_ASSERT_EQUAL_size_t(plain.inlined, map.inlined);
        TEST_ASSERT_EQUAL_size_t(plain.inlined, set.inlined);
        TEST_ASSERT_EQUAL_size_t(plain.bytes + WORD_BYTES * (n - plain.inlined),
                                 map.bytes);
        TEST_ASSERT_EQUAL_size_t(plain.bytes - WORD_BYTES * plain.inlined,
                                 set.bytes);
        printf("keyed, no collision n=%zu: plain map %.2f, keyed map %.2f, "
               "keyed set %.2f B/key\n",
               n, (double)plain.bytes / (double)n,
               (double)map.bytes / (double)n, (double)set.bytes / (double)n);
    }
}

/* Every path shared by two keys: each path is a bucket of two (header and
 * two entries) behind a two-word entry, and each deepest node leads with a
 * mask word. */
void
test_forced_collisions_cost_a_bucket_per_path(void)
{
    enum { N = 20000 };
    storage_t plain = load_plain(path_mix, N / 2);
    storage_t map = load_keyed(sizeof(uintptr_t), hash_pairs, N);
    storage_t set = load_keyed(0, hash_pairs, N);
    size_t paths = N / 2;
    /* Every path holds two keys, so nothing folds: a node per walked node
     * and a bucket per path; header, edges, a mask per leaf, a bucket
     * entry per path and the bucket. */
    TEST_ASSERT_EQUAL_size_t(0, map.inlined);
    TEST_ASSERT_EQUAL_size_t(0, set.inlined);
    TEST_ASSERT_EQUAL_size_t(map.nodes + paths, map.blocks);
    TEST_ASSERT_EQUAL_size_t(16 * map.nodes + WORD_BYTES * (map.nodes - 1) +
                                 WORD_BYTES * map.leaves +
                                 2 * WORD_BYTES * paths +
                                 paths * pt_bucket_size(2, 2),
                             map.bytes);
    TEST_ASSERT_EQUAL_size_t(16 * set.nodes + WORD_BYTES * (set.nodes - 1) +
                                 WORD_BYTES * set.leaves + WORD_BYTES * paths +
                                 paths * pt_bucket_size(2, 1),
                             set.bytes);
    printf("keyed, every path shared by 2, n=%d: keyed map %.2f, keyed set "
           "%.2f B/key (plain map of the paths %.2f B/path)\n",
           N, (double)map.bytes / N, (double)set.bytes / N,
           (double)plain.bytes / (double)paths);
}

/* One bucket of n: the root leaf (header, mask, one entry) and the bucket;
 * a set's bucket holds no value word. */
void
test_one_bucket_storage(void)
{
    for (size_t n = 2; n <= 64; n *= 2) {
        storage_t map = load_keyed(sizeof(uintptr_t), hash_const, n);
        storage_t set = load_keyed(0, hash_const, n);
        TEST_ASSERT_EQUAL_size_t(2, map.blocks);
        TEST_ASSERT_EQUAL_size_t(16 + WORD_BYTES + 2 * WORD_BYTES + 8 +
                                     n * 2 * WORD_BYTES,
                                 map.bytes);
        TEST_ASSERT_EQUAL_size_t(2, set.blocks);
        TEST_ASSERT_EQUAL_size_t(
            16 + WORD_BYTES + WORD_BYTES + 8 + n * WORD_BYTES, set.bytes);
    }
}

/* A bucket left one key folds back: the trie then stores exactly what a
 * fresh build of the survivors does. */
static bool
keep_even(uint64_t id)
{
    return id % 2 == 0;
}

/* One key of each of hash_four's buckets. */
static bool
keep_first_four(uint64_t id)
{
    return id < 4;
}

static void
fold_back_on(size_t value_bytes, uint64_t (*hash)(void *, uint64_t), size_t n,
             bool (*keep)(uint64_t))
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops = ops_of(hash);
    velo_ptrie_t *trie = velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t id = 0; id < n; id++) {
        TEST_ASSERT_EQUAL_INT(0, insert_id(trie, id, id + 1));
    }
    for (uint64_t id = 0; id < n; id++) {
        if (!keep(id)) {
            TEST_ASSERT_EQUAL_INT(1, remove_id(trie, id));
        }
    }
    storage_t after = storage(trie, blocks0, bytes0);
    for (uint64_t id = 0; id < n; id++) {
        uint64_t probe = tkey(id);
        if (keep(id)) {
            TEST_ASSERT_NULL(bucket_of(trie, probe));
        }
        tkey_release(tk(probe));
    }

    velo_ptrie_t *fresh =
        velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(fresh);
    size_t blocks1 = g_live_blocks;
    size_t bytes1 = g_live_bytes;
    for (uint64_t id = 0; id < n; id++) {
        if (keep(id)) {
            TEST_ASSERT_EQUAL_INT(0, insert_id(fresh, id, id + 1));
        }
    }
    storage_t want = storage(fresh, blocks1, bytes1);
    TEST_ASSERT_EQUAL_size_t(want.blocks, after.blocks);
    TEST_ASSERT_EQUAL_size_t(want.bytes, after.bytes);
    for (uint64_t id = 0; id < n; id++) {
        TEST_ASSERT_EQUAL_UINT64(!keep(id)     ? 0
                                 : value_bytes ? id + 1
                                               : 1,
                                 find_id(trie, id, 0));
    }
    velo_ptrie_destroy(fresh);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
}

void
test_a_bucket_of_one_folds_back(void)
{
    /* Two keys share the path; the pair folds to the survivor. */
    fold_back_on(sizeof(uintptr_t), hash_const, 2, keep_even);
    fold_back_on(0, hash_const, 2, keep_even);
    /* Four buckets of ten, each left one key. */
    fold_back_on(sizeof(uintptr_t), hash_four, 40, keep_first_four);
    fold_back_on(0, hash_four, 40, keep_first_four);
    /* Pairs: every bucket folds. */
    fold_back_on(sizeof(uintptr_t), hash_pairs, 2000, keep_even);
    fold_back_on(0, hash_pairs, 2000, keep_even);
}

/* -------------------------------------------------------------------------- */
/*                        PUSH-DOWN AND FOLD-BACK */
/* -------------------------------------------------------------------------- */

/* The path of each id, chosen by the test. */
static uint64_t g_paths[4];

static uint64_t
hash_table(void *ctx, uint64_t key)
{
    (void)ctx;
    return g_paths[tk(key)->id];
}

/* @p trie (blocks from @p blocks0 / @p bytes0 on) holds the ids in @p held:
 * each reads back, and it stores exactly the blocks, bytes and shape of a
 * fresh build of them. */
static void
check_fresh_shape(velo_ptrie_t *trie, size_t blocks0, size_t bytes0,
                  size_t value_bytes, const bool *held)
{
    for (uint64_t id = 0; id < 4; id++) {
        TEST_ASSERT_EQUAL_UINT64(!held[id]     ? 0
                                 : value_bytes ? id + 1
                                               : 1,
                                 find_id(trie, id, 0));
    }
    storage_t now = storage(trie, blocks0, bytes0);
    velo_ptrie_key_ops_t ops = ops_of(hash_table);
    size_t blocks1 = g_live_blocks;
    size_t bytes1 = g_live_bytes;
    velo_ptrie_t *fresh =
        velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(fresh);
    for (uint64_t id = 0; id < 4; id++) {
        if (held[id]) {
            TEST_ASSERT_EQUAL_INT(0, insert_id(fresh, id, id + 1));
        }
    }
    storage_t want = storage(fresh, blocks1, bytes1);
    velo_ptrie_destroy(fresh);
    TEST_ASSERT_EQUAL_size_t(want.blocks, now.blocks);
    TEST_ASSERT_EQUAL_size_t(want.bytes, now.bytes);
    TEST_ASSERT_EQUAL_size_t(want.nodes, now.nodes);
    TEST_ASSERT_EQUAL_size_t(want.leaves, now.leaves);
    TEST_ASSERT_EQUAL_size_t(want.inlined, now.inlined);
}

/* An insert that meets an inline entry pushes both keys down, re-hashing
 * the stored key for its path: at the last level into one deepest node, as
 * a bucket when the paths are equal. Each removal folds back to the shape
 * a fresh build of the survivors has, down to the root's one-key chain. */
static void
push_down_on(size_t value_bytes)
{
    /* 0 and 1 apart at the top; 2 shares 0's path; 3 differs from 1 in the
     * last level only. */
    g_paths[0] = mix(100);
    g_paths[1] = g_paths[0] ^ 0x8000000000000000ull;
    g_paths[2] = g_paths[0];
    g_paths[3] = g_paths[1] ^ 1;
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops = ops_of(hash_table);
    velo_ptrie_t *trie = velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    bool held[4] = {false, false, false, false};
    for (uint64_t id = 0; id < 4; id++) {
        TEST_ASSERT_EQUAL_INT(0, insert_id(trie, id, id + 1));
        held[id] = true;
        check_fresh_shape(trie, blocks0, bytes0, value_bytes, held);
    }
    storage_t full = storage(trie, blocks0, bytes0);
    /* The root, two deepest nodes (one holding 0 and 2 in a bucket), and
     * no key inline. */
    TEST_ASSERT_EQUAL_size_t(3, full.nodes);
    TEST_ASSERT_EQUAL_size_t(2, full.leaves);
    TEST_ASSERT_EQUAL_size_t(0, full.inlined);
    uint64_t probe = tkey(2);
    const pt_bucket_t *bucket = bucket_of(trie, probe);
    tkey_release(tk(probe));
    TEST_ASSERT_NOT_NULL(bucket);
    /* A bucket of the two keys: its size says how many entries. */
    TEST_ASSERT_EQUAL_size_t(
        pt_bucket_size(2, value_bytes ? 2 : 1),
        pt_block_bytes((pt_block_t)bucket | PT_BLK_BUCKET));

    static const uint64_t order[4] = {2, 3, 1, 0};
    for (unsigned i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT(1, remove_id(trie, order[i]));
        held[order[i]] = false;
        check_fresh_shape(trie, blocks0, bytes0, value_bytes, held);
    }
    storage_t empty = storage(trie, blocks0, bytes0);
    TEST_ASSERT_EQUAL_size_t(0, empty.nodes);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
}

void
test_push_down_and_fold_back(void)
{
    push_down_on(sizeof(uintptr_t));
    push_down_on(0);
}

/* -------------------------------------------------------------------------- */
/*                             KEY REFERENCES */
/* -------------------------------------------------------------------------- */

/* The trie holds one reference per stored key, drops a removed key's only
 * after a grace period, and every live one at destroy. */
void
test_key_references_balance(void)
{
    velo_ptrie_key_ops_t ops = ops_of(hash_four);
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    uint64_t keys[12];
    for (uint64_t id = 0; id < 12; id++) {
        keys[id] = tkey(id);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, keys[id], id));
        TEST_ASSERT_EQUAL_INT(2, tk(keys[id])->refs);
    }
    /* A re-insert of a stored word, or a write that changes nothing, takes
     * no second reference. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, keys[4], 44));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, keys[4], 44));
    TEST_ASSERT_EQUAL_INT(2, tk(keys[4])->refs);

    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, keys[6]));
    /* A reader may still compare against it until the grace period ends. */
    TEST_ASSERT_EQUAL_INT(2, tk(keys[6])->refs);
    drain(trie);
    TEST_ASSERT_EQUAL_INT(1, tk(keys[6])->refs);

    /* Removed through an equal word: the STORED word's reference goes. */
    uint64_t probe = tkey(7);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, probe));
    drain(trie);
    TEST_ASSERT_EQUAL_INT(1, tk(probe)->refs);
    TEST_ASSERT_EQUAL_INT(1, tk(keys[7])->refs);
    tkey_release(tk(probe));

    velo_ptrie_destroy(trie);
    for (uint64_t id = 0; id < 12; id++) {
        TEST_ASSERT_EQUAL_INT(1, tk(keys[id])->refs);
        tkey_release(tk(keys[id]));
    }
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
}

/* Without retain/release the key words are the caller's alone; a key word
 * may be a plain integer. */
static bool
int_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

static uint64_t
int_hash_mod3(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(key % 3);
}

void
test_unreferenced_integer_keys(void)
{
    velo_ptrie_key_ops_t ops = {int_hash_mod3, int_eq, NULL, NULL};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 0; k < 300; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, k * 3));
    }
    for (uint64_t k = 0; k < 300; k += 2) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, k));
    }
    for (uint64_t k = 0; k < 300; k++) {
        TEST_ASSERT_EQUAL_UINT64(k % 2 ? k * 3 : 999,
                                 velo_ptrie_find(trie, k, 999));
    }
    TEST_ASSERT_EQUAL_size_t(150, velo_ptrie_count(trie));
    velo_ptrie_destroy(trie);
}

/* The trie's context reaches every op: two tries over the same ops, one
 * whose context makes every key collide and one whose context spreads them,
 * each hold the same keys (key word 0 among them, a key like any other)
 * and count their own calls. */
typedef struct {
    uint64_t modulus; /* the "seed": keys equal modulo it share a path */
    size_t hashes;
    size_t eqs;
    size_t retains;
    size_t releases;
} kctx_t;

static uint64_t
ctx_hash(void *ctx, uint64_t key)
{
    kctx_t *c = ctx;
    c->hashes++;
    return mix(key % c->modulus);
}

static bool
ctx_eq(void *ctx, uint64_t a, uint64_t b)
{
    ((kctx_t *)ctx)->eqs++;
    return a == b;
}

static void
ctx_retain(void *ctx, uint64_t key)
{
    (void)key;
    ((kctx_t *)ctx)->retains++;
}

static void
ctx_release(void *ctx, uint64_t key)
{
    (void)key;
    ((kctx_t *)ctx)->releases++;
}

enum { CTX_KEYS = 100 };

void
test_context_reaches_every_op_and_seeds_the_hash(void)
{
    velo_ptrie_key_ops_t ops = {ctx_hash, ctx_eq, ctx_retain, ctx_release};
    kctx_t one = {1, 0, 0, 0, 0};
    kctx_t spread = {1000003, 0, 0, 0, 0};
    velo_ptrie_t *a =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, &one);
    velo_ptrie_t *b =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, &spread);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    for (uint64_t k = 0; k < CTX_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(a, k, k + 1));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(b, k, k + 1));
    }
    for (uint64_t k = 0; k < CTX_KEYS; k++) {
        TEST_ASSERT_EQUAL_UINT64(k + 1, velo_ptrie_find(a, k, 0));
        TEST_ASSERT_EQUAL_UINT64(k + 1, velo_ptrie_find(b, k, 0));
    }
    TEST_ASSERT_FALSE(velo_ptrie_contains(a, CTX_KEYS));
    TEST_ASSERT_FALSE(velo_ptrie_contains(b, CTX_KEYS));
    /* Each trie hashed with its own context: one bucket, or none. */
    TEST_ASSERT_NOT_NULL(bucket_of(a, 5));
    TEST_ASSERT_NULL(bucket_of(b, 5));
    TEST_ASSERT_TRUE(one.hashes >= (size_t)2 * CTX_KEYS);
    TEST_ASSERT_TRUE(spread.hashes >= (size_t)2 * CTX_KEYS);
    TEST_ASSERT_TRUE(one.eqs > spread.eqs);
    TEST_ASSERT_EQUAL_size_t(CTX_KEYS, one.retains);
    TEST_ASSERT_EQUAL_size_t(CTX_KEYS, spread.retains);

    /* Key word 0 is removed like any key; its release waits a grace. */
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(a, 0));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(b, 0));
    TEST_ASSERT_EQUAL_size_t(0, one.releases);
    TEST_ASSERT_EQUAL_size_t(0, spread.releases);
    drain(a);
    drain(b);
    TEST_ASSERT_EQUAL_size_t(1, one.releases);
    TEST_ASSERT_EQUAL_size_t(1, spread.releases);
    /* Back in one trie, key word 0 is among those destroy releases. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(a, 0, 1));
    velo_ptrie_destroy(a);
    velo_ptrie_destroy(b);
    TEST_ASSERT_EQUAL_size_t(CTX_KEYS + 1, one.releases);
    TEST_ASSERT_EQUAL_size_t(CTX_KEYS, spread.releases);
}

/* An attempt hashes a key ONCE per operation (gitea #1050): the read and
 * write indexes keep each key's path, so neither a repeated read, nor a read
 * of its own write, nor an index doubling hashes again, and the commit's
 * validation and build re-descend from the kept paths: the commit rebases over
 * an outside write, so validation runs. Replacing present keys and removing
 * one pushes nothing down, so the commit hashes nothing at all. */
enum { ATT_KEYS = 64, ATT_READS = 40 };

void
test_an_attempt_hashes_a_key_once_per_op(void)
{
    velo_ptrie_key_ops_t ops = {ctx_hash, ctx_eq, ctx_retain, ctx_release};
    kctx_t c = {1000003, 0, 0, 0, 0};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, &c);
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 0; k < ATT_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, k + 1));
    }
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    c.hashes = 0;
    size_t ops_run = 0;
    uintptr_t v = 0;
    /* 40 reads grow the read index from 16 slots to 128. */
    for (uint64_t k = 0; k < ATT_READS; k++) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_lookup(a, k, &v));
        TEST_ASSERT_EQUAL_UINT64(k + 1, v);
        ops_run++;
    }
    TEST_ASSERT_EQUAL_size_t(ops_run, c.hashes);
    for (uint64_t k = 0; k < ATT_READS; k++) {
        TEST_ASSERT_EQUAL_UINT64(k + 1, velo_ptrie_attempt_find(a, k, 0));
        ops_run++;
    }
    TEST_ASSERT_EQUAL_size_t(ops_run, c.hashes);
    for (uint64_t k = ATT_READS; k < ATT_KEYS; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k, k + 100));
        TEST_ASSERT_EQUAL_UINT64(k + 100, velo_ptrie_attempt_find(a, k, 0));
        ops_run += 2;
    }
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_remove(a, ATT_KEYS - 1));
    ops_run++;
    TEST_ASSERT_EQUAL_size_t(ops_run, c.hashes);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, ATT_KEYS - 2, 7));
    ops_run = c.hashes;
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_size_t(ops_run, c.hashes);
    velo_ptrie_attempt_destroy(a);
    TEST_ASSERT_EQUAL_UINT64(ATT_READS + 100,
                             velo_ptrie_find(trie, ATT_READS, 0));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, ATT_KEYS - 1));
    velo_ptrie_destroy(trie);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* velo_ptrie_lookup finds a key in its bucket by eq, through an equal key
 * word, and tells any stored word (the find sentinels 0 and ~0 included)
 * from a colliding key's absence. */
static bool
lookup_id(velo_ptrie_t *trie, uint64_t id, uintptr_t *out)
{
    uint64_t probe = tkey(id);
    bool present = velo_ptrie_lookup(trie, probe, out);
    tkey_release(tk(probe));
    return present;
}

void
test_lookup_in_a_bucket_tells_value_from_absence(void)
{
    velo_ptrie_key_ops_t ops = ops_of(hash_const);
    velo_ptrie_t *map =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(map);
    uintptr_t v = 77;
    TEST_ASSERT_FALSE(lookup_id(map, 1, &v));
    TEST_ASSERT_EQUAL_INT(0, insert_id(map, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, insert_id(map, 2, ~(uintptr_t)0));
    TEST_ASSERT_EQUAL_INT(0, insert_id(map, 3, 33));
    TEST_ASSERT_TRUE(lookup_id(map, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(0, v);
    TEST_ASSERT_TRUE(lookup_id(map, 2, &v));
    TEST_ASSERT_EQUAL_UINT64(~(uintptr_t)0, v);
    TEST_ASSERT_TRUE(lookup_id(map, 3, &v));
    TEST_ASSERT_EQUAL_UINT64(33, v);
    /* Absent on the shared path: out is untouched. */
    v = 77;
    TEST_ASSERT_FALSE(lookup_id(map, 4, &v));
    TEST_ASSERT_EQUAL_UINT64(77, v);
    /* A bucket left one key still answers it. */
    TEST_ASSERT_EQUAL_INT(1, remove_id(map, 2));
    TEST_ASSERT_EQUAL_INT(1, remove_id(map, 3));
    TEST_ASSERT_TRUE(lookup_id(map, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(0, v);
    TEST_ASSERT_FALSE(lookup_id(map, 2, &v));
    velo_ptrie_destroy(map);

    velo_ptrie_t *set = velo_ptrie_create_keyed(0, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    TEST_ASSERT_EQUAL_INT(0, insert_id(set, 5, 0));
    TEST_ASSERT_EQUAL_INT(0, insert_id(set, 6, 0));
    TEST_ASSERT_TRUE(lookup_id(set, 5, &v));
    TEST_ASSERT_EQUAL_UINT64(1, v);
    TEST_ASSERT_FALSE(lookup_id(set, 7, &v));
    velo_ptrie_destroy(set);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
}

void
test_create_keyed_refuses_incomplete_ops(void)
{
    velo_ptrie_key_ops_t ops = ops_of(hash_mix);
    TEST_ASSERT_NULL(
        velo_ptrie_create_keyed(sizeof(uintptr_t), NULL, NULL, NULL));
    TEST_ASSERT_NULL(velo_ptrie_create_keyed(3, &ops, NULL, NULL));
    velo_ptrie_key_ops_t bad = ops;
    bad.hash = NULL;
    TEST_ASSERT_NULL(velo_ptrie_create_keyed(0, &bad, NULL, NULL));
    bad = ops;
    bad.eq = NULL;
    TEST_ASSERT_NULL(velo_ptrie_create_keyed(0, &bad, NULL, NULL));
    bad = ops;
    bad.release = NULL;
    TEST_ASSERT_NULL(velo_ptrie_create_keyed(0, &bad, NULL, NULL));
    bad = ops;
    bad.retain = NULL;
    TEST_ASSERT_NULL(velo_ptrie_create_keyed(0, &bad, NULL, NULL));
}

/* -------------------------------------------------------------------------- */
/*                          AGAINST A MODEL */
/* -------------------------------------------------------------------------- */

enum { MODEL_IDS = 120, MODEL_STEPS = 6000 };

static void
against_model(size_t value_bytes, uint64_t (*hash)(void *, uint64_t))
{
    size_t blocks0 = g_live_blocks;
    velo_ptrie_key_ops_t ops = ops_of(hash);
    velo_ptrie_t *trie = velo_ptrie_create_keyed(value_bytes, &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    bool present[MODEL_IDS] = {false};
    uintptr_t value[MODEL_IDS] = {0};
    size_t count = 0;
    uint64_t rng = 12345;
    for (unsigned step = 0; step < MODEL_STEPS; step++) {
        rng = mix(rng);
        uint64_t id = rng % MODEL_IDS;
        unsigned op = (unsigned)((rng >> 32) % 3);
        if (op == 0) {
            uintptr_t v = (uintptr_t)(rng >> 40);
            TEST_ASSERT_EQUAL_INT(0, insert_id(trie, id, v));
            count += present[id] ? 0 : 1;
            present[id] = true;
            value[id] = value_bytes ? v : 1;
        } else if (op == 1) {
            TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0, remove_id(trie, id));
            count -= present[id] ? 1 : 0;
            present[id] = false;
        } else {
            TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0,
                                     find_id(trie, id, 0));
        }
        TEST_ASSERT_EQUAL_size_t(count, velo_ptrie_count(trie));
    }
    for (uint64_t id = 0; id < MODEL_IDS; id++) {
        TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0,
                                 find_id(trie, id, 0));
    }
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(0, g_keys_live);
}

void
test_random_ops_match_a_model(void)
{
    against_model(sizeof(uintptr_t), hash_const);
    against_model(0, hash_const);
    against_model(sizeof(uintptr_t), hash_four);
    against_model(0, hash_four);
    against_model(sizeof(uintptr_t), hash_pairs);
    against_model(sizeof(uintptr_t), hash_mix);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_op_on_one_bucket_map);
    RUN_TEST(test_every_op_on_one_bucket_set);
    RUN_TEST(test_every_op_on_four_buckets);
    RUN_TEST(test_every_op_without_collisions);
    RUN_TEST(test_no_collision_costs_one_key_word);
    RUN_TEST(test_forced_collisions_cost_a_bucket_per_path);
    RUN_TEST(test_one_bucket_storage);
    RUN_TEST(test_a_bucket_of_one_folds_back);
    RUN_TEST(test_push_down_and_fold_back);
    RUN_TEST(test_key_references_balance);
    RUN_TEST(test_unreferenced_integer_keys);
    RUN_TEST(test_context_reaches_every_op_and_seeds_the_hash);
    RUN_TEST(test_lookup_in_a_bucket_tells_value_from_absence);
    RUN_TEST(test_create_keyed_refuses_incomplete_ops);
    RUN_TEST(test_random_ops_match_a_model);
    RUN_TEST(test_an_attempt_hashes_a_key_once_per_op);
    return UNITY_END();
}
