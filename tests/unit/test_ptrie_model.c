/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_model.c
 * @brief Random ptrie operations against a model, and the canonical shape.
 *
 * Compiles ptrie.c in with an allocator that counts live blocks and bytes.
 * Each run drives one trie (a plain or keyed map or set) with a seeded
 * random sequence of insert, update, remove, find, lookup and contains over
 * a small key pool, checks every answer and the count against a model, and
 * every CHECK_EVERY steps compares the trie's live blocks and bytes with a
 * fresh build of the keys the model holds: whatever path a key set took,
 * the trie holds exactly what a fresh build of it does. Runs over a pool
 * of a few keys compare after every step, and their fresh build inserts in
 * reverse order. Key shapes cover
 * random keys, keys sharing all but their last levels, dense ints, and
 * keyed tries whose hashes collide; it asserts no layout, so it holds for
 * every node layout the seam builds. Batched attempts (many writes in one
 * commit build) and every bulk op, built every way the trie admits, are
 * held to the same model and shape. At every shape check a walk
 * (velo_ptrie_walk) visits exactly the model's entries, in path order, and
 * a walk stopped halfway visits that prefix.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"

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

enum { POOL = 400, STEPS = 12000, CHECK_EVERY = 97 };

/* The key word of pool entry @p id. */
typedef uint64_t (*key_fn)(uint64_t id);

/* Random keys. */
static uint64_t
key_random(uint64_t id)
{
    return mix(id + 1);
}

/* Eight groups of keys equal but for their low 15 bits (the last two or
 * three levels): deepest nodes, last-level neighbours and short prefixes. */
static uint64_t
key_tail(uint64_t id)
{
    return (mix(id % 8) & ~(uint64_t)0x7fff) | (mix(id + 99) & 0x7fff);
}

/* Every third int: dense deepest nodes. */
static uint64_t
key_dense(uint64_t id)
{
    return id * 3;
}

/* Keyed tries: the key word is the pool id (unreferenced), the path one of
 * these hashes. */
static uint64_t
hash_mix(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(key);
}

/* Thirteen paths: buckets of about 30. */
static uint64_t
hash_buckets(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(key % 13);
}

/* Keys 2k and 2k+1 share a path; pairs of paths differ in the last bits
 * only. */
static uint64_t
hash_twins(void *ctx, uint64_t key)
{
    (void)ctx;
    return mix(key / 4) ^ ((key / 2) & 1);
}

static bool
key_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

/* velo_ptrie_update's callback: add 3 to a present value, store 5 in an
 * absent key, every third call declines. */
static bool
bump(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    unsigned *calls = ctx;
    if (++*calls % 3 == 0) {
        return false;
    }
    *out = present ? old + 3 : 5;
    return true;
}

typedef struct {
    unsigned pool; /* keys drawn from (0: POOL) */
    size_t value_bytes;
    key_fn key;                            /* plain, or NULL */
    uint64_t (*hash)(void *ctx, uint64_t); /* keyed, or NULL */
} run_t;

static velo_ptrie_t *
make(const run_t *r, velo_ptrie_key_ops_t *ops)
{
    if (r->hash) {
        ops->hash = r->hash;
        ops->eq = key_eq;
        ops->retain = NULL;
        ops->release = NULL;
        return velo_ptrie_create_keyed(r->value_bytes, ops, NULL, NULL);
    }
    return velo_ptrie_create_with(r->value_bytes, NULL, NULL);
}

static uint64_t
key_of(const run_t *r, uint64_t id)
{
    return r->hash ? id : r->key(id);
}

/* A walk's record: the entries in visit order, stopped after @c stop of
 * them (0: never). */
typedef struct {
    uint64_t keys[POOL];
    uintptr_t vals[POOL];
    size_t len;
    size_t stop;
} walk_t;

static bool
walk_visit(uint64_t key, uintptr_t value, void *ctx)
{
    walk_t *w = ctx;
    TEST_ASSERT_TRUE(w->len < POOL);
    w->keys[w->len] = key;
    w->vals[w->len++] = value;
    return w->len != w->stop;
}

/* The pool id of key word @p key, which the model holds. */
static uint64_t
id_of(const run_t *r, uint64_t key)
{
    if (r->hash) {
        return key;
    }
    unsigned pool = r->pool ? r->pool : POOL;
    for (uint64_t id = 0; id < pool; id++) {
        if (r->key(id) == key) {
            return id;
        }
    }
    TEST_FAIL_MESSAGE("the walk visited a key the pool does not hold");
    return 0;
}

/* velo_ptrie_walk visits each key the model holds once, with its value, in
 * path order (a keyed trie's path is its hash, so a bucket comes whole);
 * a walk stopped halfway visits exactly that prefix. */
static void
check_walk(const run_t *r, velo_ptrie_t *trie, const bool *present,
           const uintptr_t *value)
{
    walk_t w = {.len = 0, .stop = 0};
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_walk(trie, walk_visit, &w));
    unsigned pool = r->pool ? r->pool : POOL;
    size_t count = 0;
    for (uint64_t id = 0; id < pool; id++) {
        count += present[id] ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_size_t(count, w.len);
    bool seen[POOL] = {false};
    for (size_t i = 0; i < w.len; i++) {
        uint64_t id = id_of(r, w.keys[i]);
        TEST_ASSERT_TRUE(id < pool && present[id] && !seen[id]);
        seen[id] = true;
        TEST_ASSERT_EQUAL_UINT64(value[id], w.vals[i]);
        if (i > 0 && r->hash) {
            TEST_ASSERT_TRUE(r->hash(NULL, w.keys[i - 1]) <=
                             r->hash(NULL, w.keys[i]));
        } else if (i > 0) {
            TEST_ASSERT_TRUE(w.keys[i - 1] < w.keys[i]);
        }
    }
    if (count == 0) {
        return;
    }
    walk_t half = {.len = 0, .stop = 1 + count / 2};
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_walk(trie, walk_visit, &half));
    TEST_ASSERT_EQUAL_size_t(half.stop, half.len);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(w.keys, half.keys, half.len);
    for (size_t i = 0; i < half.len; i++) {
        TEST_ASSERT_EQUAL_UINT64(w.vals[i], half.vals[i]);
    }
}

/* The trie's live blocks and bytes equal a fresh build's of the model's
 * keys, and a walk visits exactly the model's entries. */
static void
check_shape(const run_t *r, velo_ptrie_t *trie, size_t blocks0, size_t bytes0,
            const bool *present, const uintptr_t *value)
{
    check_walk(r, trie, present, value);
    drain(trie);
    size_t blocks = g_live_blocks - blocks0;
    size_t bytes = g_live_bytes - bytes0;
    size_t fb0 = g_live_blocks;
    size_t fy0 = g_live_bytes;
    velo_ptrie_key_ops_t ops;
    velo_ptrie_t *fresh = make(r, &ops);
    TEST_ASSERT_NOT_NULL(fresh);
    /* A small pool's fresh build inserts in reverse: the shape is the
     * key set's, not the order's. */
    unsigned pool = r->pool ? r->pool : POOL;
    for (uint64_t i = 0; i < pool; i++) {
        uint64_t id = r->pool ? pool - 1 - i : i;
        if (present[id]) {
            TEST_ASSERT_EQUAL_INT(
                0, velo_ptrie_insert(fresh, key_of(r, id), value[id]));
        }
    }
    drain(fresh);
    TEST_ASSERT_EQUAL_size_t(blocks, g_live_blocks - fb0);
    TEST_ASSERT_EQUAL_size_t(bytes, g_live_bytes - fy0);
    velo_ptrie_destroy(fresh);
}

static void
against_model(const run_t *r, uint64_t seed)
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops;
    velo_ptrie_t *trie = make(r, &ops);
    TEST_ASSERT_NOT_NULL(trie);
    bool present[POOL] = {false};
    uintptr_t value[POOL] = {0};
    size_t count = 0;
    unsigned calls = 0;
    uint64_t rng = seed;
    unsigned pool = r->pool ? r->pool : POOL;
    TEST_ASSERT_TRUE(pool <= POOL);
    unsigned every = r->pool ? 1u : CHECK_EVERY;
    /* Thirds bias the mix: the trie grows, drains, then grows again. */
    for (unsigned step = 0; step < STEPS; step++) {
        rng = mix(rng);
        uint64_t id = rng % pool;
        uint64_t k = key_of(r, id);
        unsigned phase = step / (STEPS / 3);
        unsigned roll = (unsigned)((rng >> 32) % 10);
        unsigned op;
        if (roll < 4) {
            op = phase == 1 ? 1 : 0; /* insert, or remove in the drain */
        } else if (roll < 6) {
            op = phase == 1 ? 0 : 1;
        } else if (roll < 7) {
            op = 2; /* update */
        } else {
            op = 3; /* reads */
        }
        bool set = r->value_bytes == 0;
        if (op == 0) {
            uintptr_t v = (uintptr_t)(rng >> 44) + 1;
            TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, v));
            count += present[id] ? 0 : 1;
            present[id] = true;
            value[id] = set ? 1 : v;
        } else if (op == 1) {
            TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                                  velo_ptrie_remove(trie, k));
            count -= present[id] ? 1 : 0;
            present[id] = false;
        } else if (op == 2 && !set) {
            unsigned before = calls;
            int rc = velo_ptrie_update(trie, k, bump, &calls);
            TEST_ASSERT_EQUAL_UINT(before + 1, calls);
            TEST_ASSERT_EQUAL_INT((before + 1) % 3 != 0 ? 1 : 0, rc);
            if ((before + 1) % 3 != 0) {
                count += present[id] ? 0 : 1;
                value[id] = present[id] ? value[id] + 3 : 5;
                present[id] = true;
            }
        } else {
            uintptr_t got = 0;
            TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0,
                                     velo_ptrie_find(trie, k, 0));
            TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                                  velo_ptrie_lookup(trie, k, &got));
            TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0, got);
            TEST_ASSERT_EQUAL(present[id], velo_ptrie_contains(trie, k));
        }
        TEST_ASSERT_EQUAL_size_t(count, velo_ptrie_count(trie));
        if (step % every == 0) {
            check_shape(r, trie, blocks0, bytes0, present, value);
        }
    }
    for (uint64_t id = 0; id < pool; id++) {
        TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0,
                                 velo_ptrie_find(trie, key_of(r, id), 0));
    }
    check_shape(r, trie, blocks0, bytes0, present, value);
    /* Every key out: the trie holds no node once its limbo drains. */
    for (uint64_t id = 0; id < pool; id++) {
        TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                              velo_ptrie_remove(trie, key_of(r, id)));
    }
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(bytes0, g_live_bytes);
}

/* Writes grouped into attempts of 1..64 (sometimes 300) writes, each
 * committed alone (so never conflicting): one commit builds many writes on
 * overlapping paths, the shape a write batch takes. Reads inside an attempt
 * see its own writes; after each commit the trie matches the model. */
static void
batched_against_model(const run_t *r, uint64_t seed)
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops;
    velo_ptrie_t *trie = make(r, &ops);
    TEST_ASSERT_NOT_NULL(trie);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    bool present[POOL] = {false};
    uintptr_t value[POOL] = {0};
    size_t count = 0;
    uint64_t rng = seed;
    bool set = r->value_bytes == 0;
    unsigned nbatch = 0;
    unsigned pool = r->pool ? r->pool : POOL;
    unsigned every = r->pool ? 1u : 4u;
    for (unsigned step = 0; step < STEPS;) {
        rng = mix(rng);
        unsigned b = (rng % 16 == 0) ? 300 : 1 + (unsigned)((rng >> 8) % 64);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
        for (unsigned j = 0; j < b; j++, step++) {
            rng = mix(rng);
            uint64_t id = rng % pool;
            uint64_t k = key_of(r, id);
            unsigned phase = step / (STEPS / 3);
            unsigned roll = (unsigned)((rng >> 32) % 10);
            bool ins = roll < 6 ? (phase != 1) : (roll < 9 && phase == 1);
            if (roll == 9) {
                uintptr_t got = 0;
                TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                                      velo_ptrie_attempt_lookup(a, k, &got));
                TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0, got);
            } else if (ins) {
                uintptr_t v = (uintptr_t)(rng >> 44) + 1;
                TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k, v));
                count += present[id] ? 0 : 1;
                present[id] = true;
                value[id] = set ? 1 : v;
            } else {
                TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                                      velo_ptrie_attempt_remove(a, k));
                count -= present[id] ? 1 : 0;
                present[id] = false;
            }
        }
        TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED,
                              velo_ptrie_attempt_commit(a));
        TEST_ASSERT_EQUAL_size_t(count, velo_ptrie_count(trie));
        if (++nbatch % every == 0) {
            for (uint64_t id = 0; id < pool; id++) {
                TEST_ASSERT_EQUAL_UINT64(
                    present[id] ? value[id] : 0,
                    velo_ptrie_find(trie, key_of(r, id), 0));
            }
            check_shape(r, trie, blocks0, bytes0, present, value);
        }
    }
    check_shape(r, trie, blocks0, bytes0, present, value);
    /* Every key out in one commit. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    for (uint64_t id = 0; id < pool; id++) {
        TEST_ASSERT_EQUAL_INT(present[id] ? 1 : 0,
                              velo_ptrie_attempt_remove(a, key_of(r, id)));
    }
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    velo_ptrie_attempt_destroy(a);
    drain(trie);
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(bytes0, g_live_bytes);
}

/* Bulk op @p op (0 insert_many, 1 update_from, 2 intersect_from,
 * 3 difference_from) built the way @p way says (-1: the op's own choice,
 * else a pt_bulk_way_t forced). */
static int
bulk_op(velo_ptrie_t *trie, velo_ptrie_t *src, unsigned op, int way,
        const uint64_t *keys, const uintptr_t *values, size_t n)
{
    static const pt_bulk_op_t ops[] = {PT_BULK_UNION, PT_BULK_UNION,
                                       PT_BULK_INTERSECT, PT_BULK_DIFFERENCE};
    if (way < 0) {
        switch (op) {
        case 0:
            return velo_ptrie_insert_many(trie, keys, values, n);
        case 1:
            return velo_ptrie_update_from(trie, src);
        case 2:
            return velo_ptrie_intersect_from(trie, src);
        default:
            return velo_ptrie_difference_from(trie, src);
        }
    }
    if (op == 0) {
        return n == 0 ? 0
                      : pt_bulk_run(trie, NULL, PT_BULK_UNION,
                                    (pt_bulk_way_t)way, keys, values, n);
    }
    return pt_bulk_run(trie, src, ops[op], (pt_bulk_way_t)way, NULL, NULL, 0);
}

/* Every bulk op, built every way the trie admits (a keyed trie only by the
 * attempt), against the model: an operand of random density (sometimes
 * dense, sometimes the trie itself), insert_many keys with duplicates (a
 * later one wins), and after each op the canonical shape. */
static void
bulk_against_model(const run_t *r, uint64_t seed)
{
    size_t blocks0 = g_live_blocks;
    size_t bytes0 = g_live_bytes;
    velo_ptrie_key_ops_t ops;
    velo_ptrie_key_ops_t sops;
    velo_ptrie_t *trie = make(r, &ops);
    TEST_ASSERT_NOT_NULL(trie);
    bool present[POOL] = {false};
    uintptr_t value[POOL] = {0};
    bool set = r->value_bytes == 0;
    uint64_t rng = seed;
    unsigned pool = r->pool ? r->pool : POOL;
    for (unsigned round = 0; round < 160; round++) {
        rng = mix(rng);
        unsigned op = (unsigned)(rng % 4);
        int way = (int)((rng >> 4) % 4) - 1;
        if (r->hash && way > (int)PT_BULK_ATTEMPT) {
            way = -1;
        }
        if (way == (int)PT_BULK_MERGE && op >= 2) {
            way = (int)PT_BULK_REBUILD;
        }
        unsigned density = 1 + (unsigned)((rng >> 8) % 4); /* 1/16..4/16 */
        if (round % 10 == 0) {
            density = 12;
        }
        bool self = op > 0 && round % 13 == 5;
        velo_ptrie_t *src = make(r, &sops);
        TEST_ASSERT_NOT_NULL(src);
        bool sp[POOL] = {false};
        uintptr_t sv[POOL] = {0};
        uint64_t keys[2 * POOL];
        uintptr_t vals[2 * POOL];
        size_t nk = 0;
        for (uint64_t id = 0; id < pool; id++) {
            rng = mix(rng);
            if (self ? present[id] : rng % 16 < density) {
                sp[id] = true;
                sv[id] = set    ? 1
                         : self ? value[id]
                                : (uintptr_t)(rng >> 44) + 1;
                if (rng % 8 == 0 && !set) {
                    /* A duplicate first: the later key wins. */
                    keys[nk] = key_of(r, id);
                    vals[nk++] = sv[id] + 7;
                }
                keys[nk] = key_of(r, id);
                vals[nk++] = sv[id];
                TEST_ASSERT_EQUAL_INT(
                    0, velo_ptrie_insert(src, key_of(r, id), sv[id]));
            }
        }
        TEST_ASSERT_EQUAL_INT(0, bulk_op(trie, self ? trie : src, op, way, keys,
                                         set ? NULL : vals, nk));
        for (uint64_t id = 0; id < pool; id++) {
            if (op <= 1 && sp[id]) {
                present[id] = true;
                value[id] = sv[id];
            } else if ((op == 2 && !sp[id]) || (op == 3 && sp[id])) {
                present[id] = false;
            }
        }
        velo_ptrie_destroy(src);
        size_t count = 0;
        for (uint64_t id = 0; id < pool; id++) {
            count += present[id] ? 1 : 0;
            TEST_ASSERT_EQUAL_UINT64(present[id] ? value[id] : 0,
                                     velo_ptrie_find(trie, key_of(r, id), 0));
        }
        TEST_ASSERT_EQUAL_size_t(count, velo_ptrie_count(trie));
        check_shape(r, trie, blocks0, bytes0, present, value);
    }
    drain(trie);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(blocks0, g_live_blocks);
    TEST_ASSERT_EQUAL_size_t(bytes0, g_live_bytes);
}

static void
plain_runs(key_fn key)
{
    run_t map = {0, sizeof(uintptr_t), key, NULL};
    run_t set = {0, 0, key, NULL};
    for (uint64_t seed = 1; seed <= 3; seed++) {
        against_model(&map, seed);
        against_model(&set, seed + 100);
        batched_against_model(&map, seed + 400);
        batched_against_model(&set, seed + 500);
        bulk_against_model(&map, seed + 800);
        bulk_against_model(&set, seed + 900);
    }
}

static void
keyed_runs(uint64_t (*hash)(void *, uint64_t))
{
    run_t map = {0, sizeof(uintptr_t), NULL, hash};
    run_t set = {0, 0, NULL, hash};
    for (uint64_t seed = 1; seed <= 3; seed++) {
        against_model(&map, seed + 200);
        against_model(&set, seed + 300);
        batched_against_model(&map, seed + 600);
        batched_against_model(&set, seed + 700);
        bulk_against_model(&map, seed + 1000);
        bulk_against_model(&set, seed + 1100);
    }
}

/* Small tries whose size keeps crossing the shape changes of a few keys (a
 * root chain, a root that splits, a subtree of two, a collapse) and any
 * per-leaf bound a layout adds (a K-bucket's split and merge): every step,
 * batch commit and bulk op checks the shape against a fresh build. */
static void
small_runs(key_fn key)
{
    static const unsigned pools[] = {3, 6, 12, 20, 40};
    for (unsigned i = 0; i < sizeof pools / sizeof pools[0]; i++) {
        run_t map = {pools[i], sizeof(uintptr_t), key, NULL};
        run_t set = {pools[i], 0, key, NULL};
        against_model(&map, 400 + i);
        against_model(&set, 500 + i);
        batched_against_model(&map, 600 + i);
        batched_against_model(&set, 700 + i);
        bulk_against_model(&map, 1000 + i);
        bulk_against_model(&set, 1100 + i);
    }
}

void
test_small_random_tries_match_the_model(void)
{
    small_runs(key_random);
}

void
test_small_shared_prefix_tries_match_the_model(void)
{
    small_runs(key_tail);
}

void
test_small_dense_tries_match_the_model(void)
{
    small_runs(key_dense);
}

void
test_random_keys_match_the_model(void)
{
    plain_runs(key_random);
}

void
test_shared_prefix_keys_match_the_model(void)
{
    plain_runs(key_tail);
}

void
test_dense_keys_match_the_model(void)
{
    plain_runs(key_dense);
}

void
test_keyed_random_hashes_match_the_model(void)
{
    keyed_runs(hash_mix);
}

void
test_keyed_buckets_match_the_model(void)
{
    keyed_runs(hash_buckets);
}

void
test_keyed_twin_paths_match_the_model(void)
{
    keyed_runs(hash_twins);
}

/* A walk of an empty trie visits nothing; NULL arguments are refused. */
void
test_walk_of_an_empty_trie_visits_nothing(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    walk_t w = {.len = 0, .stop = 0};
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_walk(trie, walk_visit, &w));
    TEST_ASSERT_EQUAL_size_t(0, w.len);
    TEST_ASSERT_LESS_THAN_INT(0, velo_ptrie_walk(NULL, walk_visit, &w));
    TEST_ASSERT_LESS_THAN_INT(0, velo_ptrie_walk(trie, NULL, &w));
    velo_ptrie_destroy(trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_random_keys_match_the_model);
    RUN_TEST(test_shared_prefix_keys_match_the_model);
    RUN_TEST(test_dense_keys_match_the_model);
    RUN_TEST(test_keyed_random_hashes_match_the_model);
    RUN_TEST(test_keyed_buckets_match_the_model);
    RUN_TEST(test_keyed_twin_paths_match_the_model);
    RUN_TEST(test_small_random_tries_match_the_model);
    RUN_TEST(test_small_shared_prefix_tries_match_the_model);
    RUN_TEST(test_small_dense_tries_match_the_model);
    RUN_TEST(test_walk_of_an_empty_trie_visits_nothing);
    return UNITY_END();
}
