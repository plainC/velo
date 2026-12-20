/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_combine.c
 * @brief Commit combining, deterministically: N published ops, one combiner.
 *
 * Compiles ptrie.c in with combining on and its seams set. The test pushes
 * published ops on a lane itself (as N waiting writers would) and runs the
 * lane's combiner once, then checks every op's result and the trie against
 * a model applied in arrival order (same-key ops included: last writer
 * wins), that a batch is ONE publish and never touches the published
 * snapshot while it builds (PT_COMBINE_BETWEEN), and that a batch whose CAS
 * loses (a rival published through PT_COMBINE_BEFORE_CAS) MERGES at the
 * root when the rival wrote a root branch the batch never read, and builds
 * again when the rival wrote one it read (an op decided on a key the rival
 * then inserted must see it) or when the batch reshaped the root. Every block
 * is counted: none leaks once the trie is gone.
 *
 * ENGAGEMENT, deterministically: PT_BEFORE_PUBLISH publishes rival writes
 * so each direct op loses a chosen number of root CASes; the trie engages
 * only once a writer's measured losses say so, disengages when its tenures
 * are lone single ops, and a short engagement delays the next one. A tenure
 * of several ops, or a census that counts enough writers, keeps it engaged.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/collections/ptrie.h"
#include "velo/lib/ptrie_pool.h"
#include "velo/qsbr.h"

#include "unity.h"

static size_t g_live_blocks;

static void *
counting_alloc(size_t size)
{
    void *p = velo_ptrie_pool_alloc(size);
    if (p) {
        g_live_blocks++;
    }
    return p;
}

static void
counting_release(void *p, size_t size)
{
    if (p) {
        g_live_blocks--;
    }
    velo_ptrie_pool_free(p, size);
}

struct velo_ptrie;
struct velo_qsbr_domain;
static void between_hook(struct velo_ptrie *trie);
static void before_cas_hook(struct velo_ptrie *trie);
static void lose_hook(struct velo_ptrie *trie, struct velo_qsbr_domain *limbo,
                      bool own_domain);

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
#define PT_ROOT_REC_ALLOC counting_alloc
#define PT_ROOT_REC_RELEASE counting_release
#define VELO_PTRIE_COMBINE 1
#define PT_COMBINE_BETWEEN between_hook
#define PT_COMBINE_BEFORE_CAS before_cas_hook
/* PT_COMBINE_DIE: the L3 domain this thread's publishes record. */
static unsigned g_die;
#define PT_COMBINE_DIE() g_die
#define PT_BEFORE_PUBLISH lose_hook
/* The unity include is the point: the seams and the counting allocator
 * replace ptrie.c's for this translation unit only. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

/* PT_COMBINE_BETWEEN: the published root at the batch's first op, and the
 * sum of that snapshot's entries; every later look must find both
 * unchanged. */
static bool g_watch;
static uintptr_t g_watched_root;
static uint64_t g_watched_sum;
static unsigned g_between_calls;

/* The trie whose model the snapshot sums read. */
static velo_ptrie_t *g_trie_model_for_sum;

static bool
sum_visit(uint64_t key, word_t value, void *ctx)
{
    uint64_t *sum = ctx;
    *sum += key * 31u + (uint64_t)value;
    return true;
}

static uint64_t
snapshot_sum(uintptr_t word)
{
    uint64_t sum = 0;
    (void)pt_each_root(&g_trie_model_for_sum->model, word, sum_visit, &sum);
    return sum;
}

static void
between_hook(struct velo_ptrie *trie)
{
    if (!g_watch) {
        return;
    }
    uintptr_t now = atomic_load(&trie->root);
    if (g_between_calls++ == 0) {
        g_watched_root = now;
        g_watched_sum = snapshot_sum(now);
        return;
    }
    TEST_ASSERT_EQUAL_HEX64(g_watched_root, now);
    TEST_ASSERT_EQUAL_UINT64(g_watched_sum, snapshot_sum(now));
}

/* PT_COMBINE_BEFORE_CAS: one rival single op, published alone before the
 * batch's first CAS. */
static bool g_rival_armed;
static bool g_rival_append; /* the rival is an append (its key derived) */
static bool g_rival_remove; /* the rival removes its key */
static uint64_t g_rival_key;
static uintptr_t g_rival_value;

static void
before_cas_hook(struct velo_ptrie *trie)
{
    if (!g_rival_armed) {
        return;
    }
    g_rival_armed = false;
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    pt_op_t op = {g_rival_remove ? PT_WRITE_REMOVE : PT_WRITE_STORE,
                  (word_t)g_rival_value,
                  NULL,
                  NULL,
                  g_rival_append ? PT_DERIVE_APPEND : PT_DERIVE_NONE,
                  NULL,
                  NULL};
    TEST_ASSERT_EQUAL_INT(
        1, pt_commit_op_locked(trie, g_rival_key, &op, limbo, own_domain));
}

/* PT_BEFORE_PUBLISH: before each of a direct op's next g_lose CASes, a
 * rival write (another key) is published, so that CAS loses. The rival's
 * own commit is kept out of the writer's sense; an engaged trie gets no
 * rivals (its ops publish and never reach the seam). */
static unsigned g_lose;
static bool g_lose_append; /* the rivals append instead */
static bool g_lose_pop;    /* the rivals pop instead */
static bool g_in_rival;
static uint64_t g_rival_seq;

enum { RIVAL_KEY = 0x5eed };

static void
lose_hook(struct velo_ptrie *trie, struct velo_qsbr_domain *limbo,
          bool own_domain)
{
    if (g_lose == 0 || g_in_rival) {
        return;
    }
    g_lose--;
    g_in_rival = true;
    pt_sense_t saved = tl_pt_sense;
    pt_op_t op = {g_lose_pop ? PT_WRITE_REMOVE : PT_WRITE_STORE,
                  (word_t)(++g_rival_seq * 2 + 1),
                  NULL,
                  NULL,
                  g_lose_pop      ? PT_DERIVE_POP
                  : g_lose_append ? PT_DERIVE_APPEND
                                  : PT_DERIVE_NONE,
                  NULL,
                  NULL};
    TEST_ASSERT_EQUAL_INT(
        1, pt_commit_op_locked(trie, RIVAL_KEY, &op, limbo, own_domain));
    tl_pt_sense = saved;
    g_in_rival = false;
}

void
setUp(void)
{
    g_watch = false;
    g_between_calls = 0;
    g_rival_armed = false;
    g_rival_append = false;
    g_rival_remove = false;
    g_lose = 0;
    g_lose_append = false;
    g_lose_pop = false;
    g_in_rival = false;
    g_die = 0;
    memset(&tl_pt_sense, 0, sizeof(tl_pt_sense));
    velo_ptrie_commit_stats_reset();
}

void
tearDown(void)
{
}

/* The model: up to MODEL_KEYS keys, by slot. */
enum { MODEL_KEYS = 64, OPS = 48 };

typedef struct {
    uint64_t key[MODEL_KEYS];
    bool present[MODEL_KEYS];
    uintptr_t value[MODEL_KEYS];
} model_t;

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

/* An update callback: add one, or start at @p ctx's value. */
static bool
add_one(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    *out = present ? old + 1 : (uintptr_t)ctx;
    return true;
}

/* One op of a batch and what the model says it returns. */
typedef struct {
    pt_op_t op;
    unsigned slot;
    int want;
} op_t;

/* Apply @p o to @p m in order; its result. */
static int
model_apply(model_t *m, const op_t *o)
{
    unsigned s = o->slot;
    if (o->op.kind == PT_WRITE_REMOVE) {
        bool was = m->present[s];
        m->present[s] = false;
        return was ? 1 : 0;
    }
    uintptr_t v = (uintptr_t)o->op.value;
    if (o->op.fn) {
        (void)o->op.fn(m->value[s], m->present[s], o->op.ctx, &v);
    }
    if (m->present[s] && m->value[s] == v) {
        return 0;
    }
    m->present[s] = true;
    m->value[s] = v;
    return 1;
}

/* Run one combiner tenure over @p n ops pushed on lane 0 in order. */
static void
combine(velo_ptrie_t *trie, const model_t *m, op_t *ops, unsigned n,
        pt_pub_t *pubs)
{
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    for (unsigned i = 0; i < n; i++) {
        pubs[i].key = m->key[ops[i].slot];
        pubs[i].op = ops[i].op;
        atomic_init(&pubs[i].state, PT_PUB_WAITING);
        pt_combine_push(&c->lanes[0], &pubs[i]);
    }
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    pt_domain_lock(trie);
    pt_combine_run(trie, c, &c->lanes[0], limbo, own_domain);
    pt_domain_unlock(trie);
}

/* The trie holds the model's keys as the model says, and @p others more. */
static void
check_model(velo_ptrie_t *trie, const model_t *m, size_t others)
{
    size_t live = others;
    for (unsigned s = 0; s < MODEL_KEYS; s++) {
        uintptr_t v = 0;
        bool got = velo_ptrie_lookup(trie, m->key[s], &v);
        TEST_ASSERT_EQUAL(m->present[s], got);
        if (got) {
            TEST_ASSERT_EQUAL_UINT64(m->value[s], v);
            live++;
        }
    }
    TEST_ASSERT_EQUAL_size_t(live, velo_ptrie_count(trie));
}

static void
finish(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(0, g_live_blocks);
}

/* A model of MODEL_KEYS random keys, the first half present. */
static velo_ptrie_t *
prefilled(model_t *m, uint64_t seed)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (unsigned s = 0; s < MODEL_KEYS; s++) {
        m->key[s] = splitmix64(seed + s);
        m->present[s] = s < MODEL_KEYS / 2;
        m->value[s] = 1000 + s;
        if (m->present[s]) {
            TEST_ASSERT_EQUAL_INT(0,
                                  velo_ptrie_insert(trie, m->key[s], 1000 + s));
        }
    }
    return trie;
}

/* A random batch: inserts, updates and removes over the model's keys, many
 * on the same keys. Every op gets the result the model, applied in arrival
 * order, gives it; the trie ends as the model; the batch is one publish
 * that never touched the published snapshot while it built. */
static void
test_batch_applies_every_op_in_arrival_order(void)
{
    for (uint64_t seed = 1; seed <= 20; seed++) {
        model_t m;
        velo_ptrie_t *trie = prefilled(&m, seed * 7919u);
        g_trie_model_for_sum = trie;
        op_t ops[OPS];
        _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[OPS];
        uint64_t r = seed;
        for (unsigned i = 0; i < OPS; i++) {
            r = splitmix64(r);
            /* A quarter of the ops land on four keys: same-key runs. */
            unsigned slot = (r & 3) == 0 ? (unsigned)(r >> 8) % 4
                                         : (unsigned)(r >> 8) % MODEL_KEYS;
            ops[i].slot = slot;
            unsigned pick = (unsigned)(r >> 32) % 10;
            if (pick < 5) {
                ops[i].op = (pt_op_t){PT_WRITE_STORE, (word_t)(r >> 40) | 1,
                                      NULL, NULL};
            } else if (pick < 7) {
                ops[i].op =
                    (pt_op_t){PT_WRITE_STORE, 0, add_one, (void *)(uintptr_t)7};
            } else {
                ops[i].op = (pt_op_t){PT_WRITE_REMOVE, 0, NULL, NULL};
            }
            ops[i].want = model_apply(&m, &ops[i]);
        }
        velo_ptrie_commit_stats_reset();
        g_watch = true;
        g_between_calls = 0;
        combine(trie, &m, ops, OPS, pubs);
        g_watch = false;
        TEST_ASSERT_EQUAL_UINT(OPS, g_between_calls);
        for (unsigned i = 0; i < OPS; i++) {
            TEST_ASSERT_EQUAL_INT(ops[i].want + PT_PUB_DONE,
                                  atomic_load(&pubs[i].state));
        }
        check_model(trie, &m, 0);
        velo_ptrie_commit_stats_t st;
        velo_ptrie_commit_stats(&st);
        TEST_ASSERT_EQUAL_UINT64(1, st.combine_batches);
        TEST_ASSERT_EQUAL_UINT64(OPS, st.combine_ops);
        TEST_ASSERT_EQUAL_UINT64(1, st.batch_sizes[5]); /* 32 or more */
        /* The snapshot the batch replaced is still whole. */
        TEST_ASSERT_EQUAL_UINT64(g_watched_sum, snapshot_sum(g_watched_root));
        finish(trie);
    }
}

/* Keys under root branch @p hi (the top nibble: the root's branch at both
 * widths once the keys are random). */
static uint64_t
key_under(unsigned hi, uint64_t i)
{
    return ((uint64_t)hi << 60) | (splitmix64(i) >> 4);
}

/* A trie of 256 random keys over every root branch, mirrored in @p m's
 * first slots: the batch's keys live under branch 1. */
static velo_ptrie_t *
branchy(model_t *m)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t i = 0; i < 256; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, splitmix64(i), i));
    }
    for (unsigned s = 0; s < MODEL_KEYS; s++) {
        m->key[s] = key_under(1, 5000 + s);
        m->present[s] = false;
        m->value[s] = 0;
    }
    return trie;
}

/* A batch under root branch 1 loses its CAS to a rival under branch 8: it
 * merges at the root (no build again), and every write lands. */
static void
test_lost_batch_merges_when_the_rival_wrote_elsewhere(void)
{
    model_t m;
    velo_ptrie_t *trie = branchy(&m);
    g_trie_model_for_sum = trie;
    op_t ops[8];
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[8];
    for (unsigned i = 0; i < 8; i++) {
        ops[i].slot = i;
        ops[i].op = (pt_op_t){PT_WRITE_STORE, (word_t)(40 + i), NULL, NULL};
        ops[i].want = model_apply(&m, &ops[i]);
    }
    g_rival_armed = true;
    g_rival_key = key_under(8, 77);
    g_rival_value = 99;
    velo_ptrie_commit_stats_reset();
    combine(trie, &m, ops, 8, pubs);
    TEST_ASSERT_FALSE(g_rival_armed);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
#if VELO_PTRIE_KB
    /* A K-bucket build never merges: the lost batch builds again. */
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_merged);
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_rebuilt);
#else
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_merged);
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_rebuilt);
#endif
    for (unsigned i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_INT(ops[i].want + PT_PUB_DONE,
                              atomic_load(&pubs[i].state));
    }
    check_model(trie, &m, 256 + 1);
    TEST_ASSERT_EQUAL_UINT64(99, velo_ptrie_find(trie, g_rival_key, 0));
    finish(trie);
}

/* A batch whose remove found its key absent loses its CAS to a rival that
 * inserted that key (a branch the batch READ but did not change): it must
 * build again, so the remove removes. */
static void
test_lost_batch_builds_again_when_the_rival_wrote_a_branch_it_read(void)
{
    model_t m;
    velo_ptrie_t *trie = branchy(&m);
    g_trie_model_for_sum = trie;
    op_t ops[2];
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[2];
    /* The remove's key sits under branch 1 alone; the store under 2. */
    ops[0].slot = 0;
    ops[0].op = (pt_op_t){PT_WRITE_REMOVE, 0, NULL, NULL};
    m.key[1] = key_under(2, 6000);
    ops[1].slot = 1;
    ops[1].op = (pt_op_t){PT_WRITE_STORE, 5, NULL, NULL};
    g_rival_armed = true;
    g_rival_key = m.key[0];
    g_rival_value = 3;
    /* The rival lands first: the batch's ops see it. */
    m.present[0] = true;
    m.value[0] = 3;
    for (unsigned i = 0; i < 2; i++) {
        ops[i].want = model_apply(&m, &ops[i]);
    }
    TEST_ASSERT_EQUAL_INT(1, ops[0].want);
    velo_ptrie_commit_stats_reset();
    combine(trie, &m, ops, 2, pubs);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_merged);
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_rebuilt);
    for (unsigned i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_INT(ops[i].want + PT_PUB_DONE,
                              atomic_load(&pubs[i].state));
    }
    check_model(trie, &m, 256);
    finish(trie);
}

/* A batch whose one remove loses its CAS to a rival removing the same key
 * builds again and has nothing to write: it frees the record it had aimed
 * (finish counts every block, records included), and the count is the
 * rival's snapshot's. */
static void
test_lost_batch_with_nothing_left_to_write(void)
{
    model_t m;
    velo_ptrie_t *trie = branchy(&m);
    g_trie_model_for_sum = trie;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, m.key[0], 4));
    op_t ops[1];
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[1];
    ops[0].slot = 0;
    ops[0].op = (pt_op_t){PT_WRITE_REMOVE, 0, NULL, NULL};
    g_rival_armed = true;
    g_rival_remove = true;
    g_rival_key = m.key[0];
    /* The rival lands first: the remove finds nothing. */
    ops[0].want = model_apply(&m, &ops[0]);
    TEST_ASSERT_EQUAL_INT(0, ops[0].want);
    velo_ptrie_commit_stats_reset();
    combine(trie, &m, ops, 1, pubs);
    TEST_ASSERT_FALSE(g_rival_armed);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_INT(PT_PUB_DONE, atomic_load(&pubs[0].state));
    check_model(trie, &m, 256);
    finish(trie);
}

/* A batch whose first op collapses the root (a remove leaving one key) and
 * whose second splits it back to the old shape loses its CAS to a rival
 * under branch 9, which the batch re-created after the collapse: its descents
 * after the collapse name no root branch, so it must build again, and the
 * rival's key stays. */
static void
test_lost_batch_that_reshaped_the_root_builds_again(void)
{
    model_t m;
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    g_trie_model_for_sum = trie;
    for (unsigned s = 0; s < MODEL_KEYS; s++) {
        m.key[s] = key_under(15, 9000 + s);
        m.present[s] = false;
        m.value[s] = 0;
    }
    m.key[0] = key_under(1, 11);
    m.key[1] = key_under(2, 22);
    m.key[2] = key_under(9, 33);
    m.present[0] = m.present[1] = true;
    m.value[0] = 10;
    m.value[1] = 20;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, m.key[0], 10));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, m.key[1], 20));
    op_t ops[2];
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[2];
    ops[0].slot = 0;
    ops[0].op = (pt_op_t){PT_WRITE_REMOVE, 0, NULL, NULL};
    ops[1].slot = 2;
    ops[1].op = (pt_op_t){PT_WRITE_STORE, 30, NULL, NULL};
    for (unsigned i = 0; i < 2; i++) {
        ops[i].want = model_apply(&m, &ops[i]);
    }
    g_rival_armed = true;
    g_rival_key = key_under(9, 44);
    g_rival_value = 99;
    velo_ptrie_commit_stats_reset();
    combine(trie, &m, ops, 2, pubs);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_merged);
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_rebuilt);
    for (unsigned i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_INT(ops[i].want + PT_PUB_DONE,
                              atomic_load(&pubs[i].state));
    }
    check_model(trie, &m, 1);
    TEST_ASSERT_EQUAL_UINT64(99, velo_ptrie_find(trie, g_rival_key, 0));
    finish(trie);
}

/* Dense ops in one batch: each APPEND takes the last key + 1 of the build
 * so far and each POP the last, in arrival order, so the batch's appends
 * get consecutive indices; their keys and the popped values come back.
 * With @p rival an append published before the batch's CAS makes it build
 * again on the rival's root: every index moves up by one. */
static void
dense_batch(bool rival)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    g_trie_model_for_sum = trie;
    enum { PRE = 70, N = 12 };
    for (uintptr_t i = 0; i < PRE; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 1000 + i, NULL));
    }
    /* A list model: the values at indices 0..len-1. */
    uintptr_t list[PRE + N + 1];
    size_t len = PRE;
    for (size_t i = 0; i < PRE; i++) {
        list[i] = 1000 + i;
    }
    if (rival) {
        list[len++] = 77;
        g_rival_armed = true;
        g_rival_append = true;
        g_rival_value = 77;
    }
    uint64_t keys[N];
    word_t popped[N];
    uint64_t want_key[N];
    uintptr_t want_value[N];
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[N];
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    for (unsigned i = 0; i < N; i++) {
        bool pop = i % 4 == 3;
        pubs[i].key = 0;
        pubs[i].op =
            pop ? (pt_op_t){PT_WRITE_REMOVE, 0,        NULL,      NULL,
                            PT_DERIVE_POP,   &keys[i], &popped[i]}
                : (pt_op_t){PT_WRITE_STORE,   (word_t)(2000 + i), NULL, NULL,
                            PT_DERIVE_APPEND, &keys[i],           NULL};
        atomic_init(&pubs[i].state, PT_PUB_WAITING);
        pt_combine_push(&c->lanes[0], &pubs[i]);
        if (pop) {
            len--;
            want_key[i] = len;
            want_value[i] = list[len];
        } else {
            want_key[i] = len;
            list[len++] = 2000 + i;
        }
    }
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    velo_ptrie_commit_stats_reset();
    pt_domain_lock(trie);
    pt_combine_run(trie, c, &c->lanes[0], limbo, own_domain);
    pt_domain_unlock(trie);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_merged);
    TEST_ASSERT_EQUAL_UINT64(rival ? 1 : 0, st.combine_rebuilt);
    for (unsigned i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pubs[i].state));
        TEST_ASSERT_EQUAL_UINT64(want_key[i], keys[i]);
        if (i % 4 == 3) {
            TEST_ASSERT_EQUAL_UINT64(want_value[i], popped[i]);
        }
    }
    TEST_ASSERT_EQUAL_size_t(len, velo_ptrie_count(trie));
    for (size_t i = 0; i < len; i++) {
        TEST_ASSERT_EQUAL_UINT64(list[i], velo_ptrie_find(trie, i, 0));
    }
    finish(trie);
}

/* A direct append whose root CAS loses to a rival append decides its index
 * again on the rival's root: it takes the next one, never the rival's. */
static void
test_a_direct_append_that_loses_takes_the_next_index(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uintptr_t i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 100 + i, NULL));
    }
    velo_ptrie_commit_stats_reset();
    g_lose = 1;
    g_lose_append = true;
    uint64_t at = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 99, &at));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(6, at);
    TEST_ASSERT_EQUAL_UINT64(g_rival_seq * 2 + 1, velo_ptrie_find(trie, 5, 0));
    TEST_ASSERT_EQUAL_UINT64(99, velo_ptrie_find(trie, 6, 0));
    TEST_ASSERT_EQUAL_size_t(7, velo_ptrie_count(trie));
    finish(trie);
}

/* A batch of one POP of the last key of a root branch loses to a rival
 * APPEND in the next branch: a merge would keep both and leave a hole, so
 * the batch builds again and pops the rival's value. */
static void
test_a_lost_pop_never_merges_past_a_rival_append(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    g_trie_model_for_sum = trie;
    enum { PRE = 128 }; /* the last key ends root branch 1 at either width */
    for (uintptr_t i = 0; i < PRE; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 1000 + i, NULL));
    }
    g_rival_armed = true;
    g_rival_append = true;
    g_rival_value = 77;
    uint64_t key = 0;
    word_t popped = 0;
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pub;
    pub.key = 0;
    pub.op =
        (pt_op_t){PT_WRITE_REMOVE, 0, NULL, NULL, PT_DERIVE_POP, &key, &popped};
    atomic_init(&pub.state, PT_PUB_WAITING);
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    pt_combine_push(&c->lanes[0], &pub);
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    velo_ptrie_commit_stats_reset();
    pt_domain_lock(trie);
    pt_combine_run(trie, c, &c->lanes[0], limbo, own_domain);
    pt_domain_unlock(trie);
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_merged);
    TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pub.state));
    TEST_ASSERT_EQUAL_UINT64(PRE, key);
    TEST_ASSERT_EQUAL_UINT64(77, popped);
    TEST_ASSERT_EQUAL_size_t(PRE, velo_ptrie_count(trie));
    uint64_t last = 0;
    uintptr_t v = 0;
    TEST_ASSERT_TRUE(velo_ptrie_last(trie, &last, &v));
    TEST_ASSERT_EQUAL_UINT64(PRE - 1, last);
    finish(trie);
}

/* A negative-index store_at decides its key on the root it commits on: one
 * that loses its CAS to a rival append writes the new last element. */
static void
test_a_store_at_from_the_end_that_loses_writes_the_new_last(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uintptr_t i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 100 + i, NULL));
    }
    velo_ptrie_commit_stats_reset();
    g_lose = 1;
    g_lose_append = true;
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_store_at(trie, -1, 42));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(104, velo_ptrie_find(trie, 4, 0));
    TEST_ASSERT_EQUAL_UINT64(42, velo_ptrie_find(trie, 5, 0));
    TEST_ASSERT_EQUAL_size_t(6, velo_ptrie_count(trie));
    finish(trie);
}

/* One that loses to a rival pop of the only element finds no key on the
 * root it commits on: it answers out of range and writes nothing. */
static void
test_a_store_at_from_the_end_that_loses_to_a_pop_writes_nothing(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 100, NULL));
    velo_ptrie_commit_stats_reset();
    g_lose = 1;
    g_lose_pop = true;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_store_at(trie, -1, 42));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));
    finish(trie);
}

/* A combined batch of an append and then a store_at(-1) applies them in
 * arrival order: the store writes the element the append just added. */
static void
test_a_batch_store_at_from_the_end_sees_the_batch_append(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    g_trie_model_for_sum = trie;
    for (uintptr_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 100 + i, NULL));
    }
    uint64_t key = 0;
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[2];
    pubs[0].key = 0;
    pubs[0].op =
        (pt_op_t){PT_WRITE_STORE, 7, NULL, NULL, PT_DERIVE_APPEND, &key, NULL};
    pt_store_at_t at = {.value = 42, .hit = false};
    bool found = false;
    pubs[1].key = 0;
    pubs[1].op = (pt_op_t){.kind = PT_WRITE_STORE,
                           .fn = pt_store_at_fn,
                           .ctx = &at,
                           .derive = PT_DERIVE_BACK,
                           .back = 1,
                           .out_found = &found};
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    for (int i = 0; i < 2; i++) {
        atomic_init(&pubs[i].state, PT_PUB_WAITING);
        pt_combine_push(&c->lanes[0], &pubs[i]);
    }
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    pt_domain_lock(trie);
    pt_combine_run(trie, c, &c->lanes[0], limbo, own_domain);
    pt_domain_unlock(trie);
    TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pubs[0].state));
    TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pubs[1].state));
    TEST_ASSERT_EQUAL_UINT64(3, key);
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(at.hit);
    TEST_ASSERT_EQUAL_UINT64(42, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_UINT64(102, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_size_t(4, velo_ptrie_count(trie));
    finish(trie);
}

static void
test_a_batch_of_appends_and_pops_takes_consecutive_indices(void)
{
    dense_batch(false);
}

static void
test_a_lost_dense_batch_builds_again_on_the_rival_append(void)
{
    dense_batch(true);
}

/* An update callback run by a combiner that writes a ptrie is refused (-1),
 * never a deadlock on its own lane. */
static velo_ptrie_t *g_nested;
static int g_nested_rc;

static bool
nested_write(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)old;
    (void)present;
    (void)ctx;
    g_nested_rc = velo_ptrie_insert(g_nested, 1, 1);
    *out = 5;
    return true;
}

static void
test_a_callback_that_writes_is_refused(void)
{
    model_t m;
    velo_ptrie_t *trie = prefilled(&m, 3);
    g_trie_model_for_sum = trie;
    g_nested = trie;
    g_nested_rc = 0;
    op_t op = {{PT_WRITE_STORE, 0, nested_write, NULL}, 0, 1};
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pub;
    combine(trie, &m, &op, 1, &pub);
    TEST_ASSERT_EQUAL_INT(-1, g_nested_rc);
    TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pub.state));
    TEST_ASSERT_EQUAL_UINT64(5, velo_ptrie_find(trie, m.key[0], 0));
    finish(trie);
}

static bool
engaged(velo_ptrie_t *trie)
{
    return (atomic_load(&trie->combine) & PT_COMBINE_ENGAGED) != 0;
}

static velo_ptrie_commit_stats_t
stats(void)
{
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    return st;
}

/* Insert key @p i, its direct commit losing @p lose root CASes. */
static void
contended_insert(velo_ptrie_t *trie, unsigned i, unsigned lose)
{
    g_lose = lose;
    TEST_ASSERT_EQUAL_INT(
        0, velo_ptrie_insert(trie, splitmix64(i) | 1u, (uintptr_t)i * 2 + 1));
    g_lose = 0;
}

/* Ops until @p trie's engagement is @p want, inserting keys from *@p next,
 * each losing @p lose CASes; at most @p limit. */
static unsigned
ops_until(velo_ptrie_t *trie, bool want, unsigned *next, unsigned lose,
          unsigned limit)
{
    unsigned n = 0;
    while (engaged(trie) != want && n < limit) {
        contended_insert(trie, (*next)++, lose);
        n++;
    }
    return n;
}

/* A trie whose ops lose no CAS, or fewer than PT_COMBINE_ENGAGE_LOST on
 * average, is never engaged: its ops commit alone, and one never contended
 * has no lanes at all. */
static void
test_moderate_contention_never_engages(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    unsigned next = 1;
    for (unsigned i = 0; i < 2000; i++) {
        contended_insert(trie, next++, 0);
    }
    TEST_ASSERT_EQUAL_UINT64(0, atomic_load(&trie->combine));
    for (unsigned i = 0; i < 4000; i++) {
        contended_insert(trie, next++, 3);
    }
    TEST_ASSERT_FALSE(engaged(trie));
    velo_ptrie_commit_stats_t st = stats();
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_engages);
    TEST_ASSERT_EQUAL_UINT64(0, st.published);
    TEST_ASSERT_EQUAL_UINT64(4000 * 3, st.lost_cas);
    finish(trie);
}

/* Ops losing 10 CASes each engage the trie once the writer measured
 * PT_SENSE_WARM of them; engaged, every op publishes; a lone writer's
 * tenures (one op each) vote it out; that short engagement is a strike, so
 * engaging again takes twice the measuring. */
static void
test_contention_engages_and_lone_ops_disengage(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    unsigned next = 1;
    unsigned n = ops_until(trie, true, &next, 10, 10000);
    TEST_ASSERT_TRUE(engaged(trie));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(PT_SENSE_WARM, n);
    TEST_ASSERT_LESS_THAN_UINT(2 * PT_SENSE_WARM, n);
    velo_ptrie_commit_stats_t st = stats();
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_engages);
    TEST_ASSERT_EQUAL_UINT64(1, st.published);

    unsigned engaged_ops = ops_until(trie, false, &next, 10, 1000);
    TEST_ASSERT_FALSE(engaged(trie));
    TEST_ASSERT_LESS_THAN_UINT(16, engaged_ops);
    st = stats();
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_disengages);
    TEST_ASSERT_EQUAL_UINT64(1 + engaged_ops, st.published);
    TEST_ASSERT_EQUAL_UINT64(st.combine_holds, st.combine_censuses);
    TEST_ASSERT_EQUAL_UINT64(st.combine_censuses, st.combine_census_writers);

    n = ops_until(trie, true, &next, 10, 10000);
    TEST_ASSERT_TRUE(engaged(trie));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(2 * PT_SENSE_WARM, n);
    TEST_ASSERT_EQUAL_UINT64(2, stats().combine_engages);
    for (unsigned k = 1; k < next; k++) {
        TEST_ASSERT_EQUAL_UINT64((uintptr_t)k * 2 + 1,
                                 velo_ptrie_find(trie, splitmix64(k) | 1u, 0));
    }
    finish(trie);
}

/* One tenure on lane 0 over @p n stores of fresh keys from *@p next. */
static void
tenure(velo_ptrie_t *trie, unsigned n, unsigned *next)
{
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    _Alignas(VELO_CACHE_LINE_SIZE) pt_pub_t pubs[4];
    TEST_ASSERT_LESS_OR_EQUAL_UINT(4, n);
    for (unsigned i = 0; i < n; i++) {
        unsigned k = (*next)++;
        pubs[i].key = splitmix64(k) | 1u;
        pubs[i].op = (pt_op_t){PT_WRITE_STORE, (word_t)k * 2 + 1, NULL, NULL};
        atomic_init(&pubs[i].state, PT_PUB_WAITING);
        pt_combine_push(&c->lanes[0], &pubs[i]);
    }
    bool own_domain;
    velo_qsbr_domain_t *limbo = pt_limbo(trie, &own_domain);
    pt_domain_lock(trie);
    pt_combine_run(trie, c, &c->lanes[0], limbo, own_domain);
    pt_domain_unlock(trie);
    for (unsigned i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(1 + PT_PUB_DONE, atomic_load(&pubs[i].state));
    }
}

/* An engaged trie stays engaged while its tenures batch two ops or more,
 * or while its census counts PT_COMBINE_KEEP_WRITERS writers in flight;
 * lone single ops then vote it out within a few tenures. */
static void
test_batches_or_writers_keep_the_trie_engaged(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    unsigned next = 1;
    TEST_ASSERT_GREATER_THAN_UINT(0, ops_until(trie, true, &next, 10, 10000));
    struct pt_combine *c = pt_combine_of(trie);
    velo_ptrie_commit_stats_reset();
    for (unsigned i = 0; i < 200; i++) {
        tenure(trie, 2 + i % 3, &next);
    }
    TEST_ASSERT_TRUE(engaged(trie));
    /* Writers in flight on the other lanes: one less than the census
     * wants, with the combiner itself, is enough. */
    atomic_store(&c->lanes[3].waiting, PT_COMBINE_KEEP_WRITERS - 1);
    for (unsigned i = 0; i < 200; i++) {
        tenure(trie, 1, &next);
    }
    TEST_ASSERT_TRUE(engaged(trie));
    velo_ptrie_commit_stats_t st = stats();
    TEST_ASSERT_EQUAL_UINT64(0, st.combine_disengages);
    TEST_ASSERT_EQUAL_UINT64(400, st.combine_censuses);
    atomic_store(&c->lanes[3].waiting, PT_COMBINE_KEEP_WRITERS - 2);
    unsigned lone = 0;
    while (engaged(trie) && lone < 64) {
        tenure(trie, 1, &next);
        lone++;
    }
    TEST_ASSERT_FALSE(engaged(trie));
    TEST_ASSERT_LESS_THAN_UINT(16, lone);
    TEST_ASSERT_EQUAL_UINT64(1, stats().combine_disengages);
    /* Engaged for PT_COMBINE_SHORT censuses or more: no strike. */
    TEST_ASSERT_EQUAL_UINT(0, atomic_load(&c->strikes));
    atomic_store(&c->lanes[3].waiting, 0);
    finish(trie);
}

/* The combining home follows the publishers: tenures whose ops mostly come
 * from another L3 domain move it there once the away share's EWMA passes
 * PT_COMBINE_AWAY_MOVE (from 0, at 5 of 6 ops away, on the 11th vote); an
 * even split never moves it, nor do ops from past the domains it tracks. */
static void
test_home_moves_to_where_most_ops_come_from(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_NOT_NULL(c);
    atomic_store(&c->home, 0u);
    atomic_store(&c->away, 0u);
    unsigned even[PT_COMBINE_DOMAINS + 1] = {3, 3};
    for (unsigned i = 0; i < 200; i++) {
        pt_combine_home_vote(c, 0, even, 3, 6);
    }
    TEST_ASSERT_EQUAL_UINT(0, atomic_load(&c->home));
    atomic_store(&c->away, 0u);
    unsigned away[PT_COMBINE_DOMAINS + 1] = {1, 5};
    unsigned votes = 0;
    while (atomic_load(&c->home) == 0 && votes < 100) {
        pt_combine_home_vote(c, 0, away, 1, 6);
        votes++;
    }
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&c->home));
    TEST_ASSERT_EQUAL_UINT(11, votes);
    TEST_ASSERT_EQUAL_UINT64(1, stats().combine_home_moves);
    unsigned there[PT_COMBINE_DOMAINS + 1] = {0, 6};
    for (unsigned i = 0; i < 50; i++) {
        pt_combine_home_vote(c, 1, there, 6, 6);
    }
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&c->home));
    TEST_ASSERT_EQUAL_UINT64(1, stats().combine_home_moves);
    /* Every op from a domain past the tracked ones: the home stays. */
    atomic_store(&c->home, 9u);
    unsigned beyond[PT_COMBINE_DOMAINS + 1] = {0};
    beyond[PT_COMBINE_DOMAINS] = 6;
    for (unsigned i = 0; i < 100; i++) {
        pt_combine_home_vote(c, 9, beyond, 0, 6);
    }
    TEST_ASSERT_EQUAL_UINT(9, atomic_load(&c->home));
    TEST_ASSERT_EQUAL_UINT64(1, stats().combine_home_moves);
    finish(trie);
}

/* End to end: an engaged trie's publishes record their L3 domain. A waiter
 * from another domain that takes over its lane leaves the home where it
 * is; the home moves only once the votes say most ops come from there. */
static void
test_a_foreign_takeover_keeps_the_home_until_the_votes_move_it(void)
{
    g_die = 0;
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    unsigned next = 1;
    TEST_ASSERT_GREATER_THAN_UINT(0, ops_until(trie, true, &next, 10, 10000));
    struct pt_combine *c = pt_combine_of(trie);
    TEST_ASSERT_EQUAL_UINT(0, atomic_load(&c->home));
    /* Writers in flight elsewhere keep the lone ops' tenures engaged. */
    atomic_store(&c->lanes[3].waiting, PT_COMBINE_KEEP_WRITERS - 1);
    velo_ptrie_commit_stats_reset();
    g_die = 1;
    contended_insert(trie, next++, 0);
    TEST_ASSERT_TRUE(engaged(trie));
    TEST_ASSERT_EQUAL_UINT64(1, stats().published);
    TEST_ASSERT_EQUAL_UINT(0, atomic_load(&c->home));
    unsigned n = 1;
    while (atomic_load(&c->home) == 0 && n < 400) {
        contended_insert(trie, next++, 0);
        n++;
    }
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&c->home));
    TEST_ASSERT_TRUE(engaged(trie));
    velo_ptrie_commit_stats_t st = stats();
    TEST_ASSERT_EQUAL_UINT64(n, st.published);
    TEST_ASSERT_EQUAL_UINT64(1, st.combine_home_moves);
    /* One vote in PT_COMBINE_VOTE_EVERY tenures; all ops away, the EWMA
     * passes PT_COMBINE_AWAY_MOVE on the 8th vote from 0. */
    TEST_ASSERT_GREATER_THAN_UINT(7 * PT_COMBINE_VOTE_EVERY, n);
    TEST_ASSERT_LESS_OR_EQUAL_UINT(8 * PT_COMBINE_VOTE_EVERY, n);
    atomic_store(&c->lanes[3].waiting, 0);
    g_die = 0;
    finish(trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_batch_applies_every_op_in_arrival_order);
    RUN_TEST(test_lost_batch_merges_when_the_rival_wrote_elsewhere);
    RUN_TEST(test_a_direct_append_that_loses_takes_the_next_index);
    RUN_TEST(test_a_batch_of_appends_and_pops_takes_consecutive_indices);
    RUN_TEST(test_a_lost_pop_never_merges_past_a_rival_append);
    RUN_TEST(test_a_lost_dense_batch_builds_again_on_the_rival_append);
    RUN_TEST(
        test_lost_batch_builds_again_when_the_rival_wrote_a_branch_it_read);
    RUN_TEST(test_lost_batch_that_reshaped_the_root_builds_again);
    RUN_TEST(test_lost_batch_with_nothing_left_to_write);
    RUN_TEST(test_a_store_at_from_the_end_that_loses_writes_the_new_last);
    RUN_TEST(test_a_store_at_from_the_end_that_loses_to_a_pop_writes_nothing);
    RUN_TEST(test_a_batch_store_at_from_the_end_sees_the_batch_append);
    RUN_TEST(test_a_callback_that_writes_is_refused);
    RUN_TEST(test_moderate_contention_never_engages);
    RUN_TEST(test_contention_engages_and_lone_ops_disengage);
    RUN_TEST(test_batches_or_writers_keep_the_trie_engaged);
    RUN_TEST(test_home_moves_to_where_most_ops_come_from);
    RUN_TEST(test_a_foreign_takeover_keeps_the_home_until_the_votes_move_it);
    return UNITY_END();
}
