/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_lost_cas.c
 * @brief A single op's lost root CAS, forced deterministically.
 *
 * Compiles ptrie.c in with ptrie_commit.inc's PT_BEFORE_PUBLISH seam set:
 * between an op's build and its publish, the seam publishes a RIVAL write
 * (through pt_commit_op_locked, under the own-domain lock the op already holds;
 * the test thread owns no scheduler), so the op's CAS loses and it must retry
 * on the rival's root. Checks the commit statistics a lost CAS leaves
 * (velo_ptrie_commit_stats: the retry histogram's buckets, and an
 * attempt's commit, conflict and gate), that both writes land, and, at
 * random, a
 * model of every key against ops whose CASes lose one to three times to
 * rival inserts, updates and removes on plain, keyed (colliding) and set
 * tries. Every block is counted: none leaks once the trie is gone.
 *
 * Built as the build's ptrie is (commit combining on, so a run of heavily
 * contended ops engages the trie and publishes; at WIDTH 5 too), and as
 * test_ptrie_lost_cas_alone with VELO_PTRIE_COMBINE_OFF, the opt-out arm,
 * where every op retries alone and nothing is ever published.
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

static void rival_publish(velo_ptrie_t *trie, velo_qsbr_domain_t *limbo,
                          bool own_domain);

#define PT_NODE_ALLOC counting_alloc
#define PT_NODE_RELEASE counting_release
#define PT_ROOT_REC_ALLOC counting_alloc
#define PT_ROOT_REC_RELEASE counting_release
#define PT_BEFORE_PUBLISH rival_publish
static void after_publish(velo_ptrie_t *trie, velo_qsbr_domain_t *limbo,
                          bool own_domain);
#define PT_AFTER_PUBLISH after_publish
/* The unity include is the point: the seam and the counting allocator
 * replace ptrie.c's for this translation unit only. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

/* The rival writes the seam publishes, in order, one per build. */
enum { RIVALS_MAX = 40 };
typedef struct {
    uint64_t key;
    pt_op_t op;
} rival_t;

static rival_t g_rivals[RIVALS_MAX];
static unsigned g_nrivals;
static unsigned g_next_rival;
static bool g_in_rival; /* a rival's own build passes the seam untouched */

static void
rival_publish(velo_ptrie_t *trie, velo_qsbr_domain_t *limbo, bool own_domain)
{
    if (g_in_rival || g_next_rival >= g_nrivals) {
        return;
    }
    const rival_t *r = &g_rivals[g_next_rival++];
    g_in_rival = true;
#if PT_COMBINE
    /* The rival stands for another writer: kept out of this one's sense. */
    pt_sense_t sense = tl_pt_sense;
#endif
    int rc = pt_commit_op_locked(trie, r->key, &r->op, limbo, own_domain);
#if PT_COMBINE
    tl_pt_sense = sense;
#endif
    g_in_rival = false;
    TEST_ASSERT_TRUE(rc >= 0);
}

/* PT_AFTER_PUBLISH: once armed, right after the next single op publishes,
 * another writer removes g_after_key and the count is read. */
static bool g_after_armed;
static uint64_t g_after_key;
static size_t g_after_count;

static void
after_publish(velo_ptrie_t *trie, velo_qsbr_domain_t *limbo, bool own_domain)
{
    if (!g_after_armed) {
        return;
    }
    g_after_armed = false;
    pt_op_t op = {PT_WRITE_REMOVE, 0, NULL, NULL};
    TEST_ASSERT_EQUAL_INT(
        1, pt_commit_op_locked(trie, g_after_key, &op, limbo, own_domain));
    g_after_count = velo_ptrie_count(trie);
}

static void
arm(uint64_t key, pt_write_kind_t kind, uintptr_t value)
{
    TEST_ASSERT_TRUE(g_nrivals < RIVALS_MAX);
    rival_t *r = &g_rivals[g_nrivals++];
    r->key = key;
    r->op.kind = kind;
    r->op.value = (word_t)value;
    r->op.fn = NULL;
    r->op.ctx = NULL;
}

static void
disarm(void)
{
    g_nrivals = 0;
    g_next_rival = 0;
}

void
setUp(void)
{
    disarm();
    g_after_armed = false;
    velo_ptrie_commit_stats_reset();
}

void
tearDown(void)
{
}

/* Drain the trie's own domain (no participant holds a node here). */
static void
drain(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
}

/* Keys in two halves of the root: A_i under the top bit, B_i without it,
 * each half differing only at one level, so each half is one node of
 * inline entries under the root. */
#define KEY_A(i) (((uint64_t)1 << 63) | ((uint64_t)(i) << 24))
#define KEY_B(i) ((uint64_t)(i) << 24)

static velo_ptrie_t *
two_halves(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (unsigned i = 0; i < 16; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_A(i), 100 + i));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_B(i), 200 + i));
    }
    velo_ptrie_commit_stats_reset();
    return trie;
}

static void
finish(velo_ptrie_t *trie)
{
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_size_t(0, g_live_blocks);
}

/* A rival in the other half of the root: the op loses once, and both
 * writes land. */
static void
test_rival_elsewhere_both_land(void)
{
    velo_ptrie_t *trie = two_halves();
    arm(KEY_B(3), PT_WRITE_STORE, 7);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_A(5), 9));
    TEST_ASSERT_EQUAL_UINT(1, g_next_rival);
    TEST_ASSERT_EQUAL_UINT(9, velo_ptrie_find(trie, KEY_A(5), 0));
    TEST_ASSERT_EQUAL_UINT(7, velo_ptrie_find(trie, KEY_B(3), 0));
    TEST_ASSERT_EQUAL_size_t(32, velo_ptrie_count(trie));

    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(2, st.commits); /* the rival's and the op's */
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(1, st.retries[0]);
    TEST_ASSERT_EQUAL_UINT64(1, st.retries[1]);
    TEST_ASSERT_EQUAL_UINT64(1, st.max_retries);
    TEST_ASSERT_TRUE(st.retry_bytes > 0);
#if PT_CAS_REBASE
    /* The op's own half is the rival's too: only the root is copied
     * again. */
    TEST_ASSERT_EQUAL_UINT64(1, st.rebased);
    TEST_ASSERT_EQUAL_UINT64(0, st.rebuilt);
    TEST_ASSERT_EQUAL_UINT64(1, st.retry_blocks);
#else
    /* The whole path is built again. */
    pt_path_t path;
    pt_descend(&trie->model, pt_root_node(atomic_load(&trie->root)), KEY_A(5),
               &path);
    TEST_ASSERT_EQUAL_UINT64(1, st.rebuilt);
#if !VELO_PTRIE_KB /* a bucket block is copied beside the path's blocks */
    TEST_ASSERT_EQUAL_UINT64(path.depth, st.retry_blocks);
#endif
#endif
    drain(trie);
    finish(trie);
}

/* A rival in the op's own bottom node (KEY_A(4) and KEY_A(5) differ in
 * bit 24 alone, one bottom node at either width): the paths share no node,
 * so the op falls back to a whole rebuild, and both land too. */
static void
test_rival_same_node_both_land(void)
{
    velo_ptrie_t *trie = two_halves();
    arm(KEY_A(4), PT_WRITE_STORE, 7);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_A(5), 9));
    TEST_ASSERT_EQUAL_UINT(9, velo_ptrie_find(trie, KEY_A(5), 0));
    TEST_ASSERT_EQUAL_UINT(7, velo_ptrie_find(trie, KEY_A(4), 0));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(1, st.rebuilt);
    TEST_ASSERT_EQUAL_UINT64(0, st.rebased);
    drain(trie);
    finish(trie);
}

/* Three rivals: the op loses three times, the histogram says so. */
static void
test_three_losses(void)
{
    velo_ptrie_t *trie = two_halves();
    arm(KEY_B(1), PT_WRITE_STORE, 1);
    arm(KEY_B(2), PT_WRITE_REMOVE, 0);
    arm(KEY_A(7), PT_WRITE_STORE, 3);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, KEY_A(5)));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, KEY_A(5)));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, KEY_B(2)));
    TEST_ASSERT_EQUAL_UINT(1, velo_ptrie_find(trie, KEY_B(1), 0));
    TEST_ASSERT_EQUAL_UINT(3, velo_ptrie_find(trie, KEY_A(7), 0));
    TEST_ASSERT_EQUAL_size_t(30, velo_ptrie_count(trie));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(3, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(3, st.retries[0]);
    TEST_ASSERT_EQUAL_UINT64(1, st.retries[3]);
    TEST_ASSERT_EQUAL_UINT64(3, st.max_retries);
    drain(trie);
    finish(trie);
}

/* N rivals: the op lands in the histogram's bucket for N losses. */
static void
test_retry_buckets(void)
{
    static const unsigned n[] = {3, 4, 7, 8, 15, 16, 31, 32, 33};
    static const unsigned bucket[] = {3, 4, 4, 5, 5, 6, 6, 7, 7};
    velo_ptrie_t *trie = two_halves();
    uintptr_t v = 1000;
    for (unsigned c = 0; c < sizeof(n) / sizeof(n[0]); c++) {
        disarm();
        velo_ptrie_commit_stats_reset();
        for (unsigned i = 0; i < n[c]; i++) {
            arm(KEY_B(i % 16), PT_WRITE_STORE, v++);
        }
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_A(5), v++));
        velo_ptrie_commit_stats_t st;
        velo_ptrie_commit_stats(&st);
        TEST_ASSERT_EQUAL_UINT64(n[c], st.lost_cas);
        TEST_ASSERT_EQUAL_UINT64(n[c], st.max_retries);
        TEST_ASSERT_EQUAL_UINT64(n[c], st.retries[0]); /* the rivals */
        TEST_ASSERT_EQUAL_UINT64(1, st.retries[bucket[c]]);
        TEST_ASSERT_EQUAL_UINT64(n[c] + 1, st.commits);
        drain(trie);
    }
    disarm();
    finish(trie);
}

/* An attempt's commit, its conflict (a rival changed a key it read, with
 * the attempt's own-domain lock held), and the gate its re-run takes. */
static void
test_attempt_counts(void)
{
    velo_ptrie_t *trie = two_halves();
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, KEY_A(1), 5));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.commits);
    TEST_ASSERT_EQUAL_UINT64(0, st.gate_takes);

    velo_ptrie_commit_stats_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT(5, velo_ptrie_attempt_find(a, KEY_A(1), 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, KEY_A(2), 6));
    pt_op_t op = {PT_WRITE_STORE, 7, NULL, NULL};
    TEST_ASSERT_EQUAL_INT(
        1, pt_commit_op_locked(trie, KEY_A(1), &op, a->limbo, a->own_domain));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.conflicts);
    TEST_ASSERT_EQUAL_UINT64(1, st.lost_cas);
    TEST_ASSERT_EQUAL_UINT64(1, st.commits); /* the rival's */

    velo_ptrie_commit_stats_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, KEY_A(2), 6));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_EQUAL_UINT64(1, st.gate_takes);
    TEST_ASSERT_EQUAL_UINT64(1, st.commits);
    TEST_ASSERT_EQUAL_UINT(6, velo_ptrie_find(trie, KEY_A(2), 0));

    velo_ptrie_attempt_destroy(a);
    drain(trie);
    finish(trie);
}

static unsigned g_calls;

static bool
count_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)present;
    (void)ctx;
    g_calls++;
    *out = old + 1;
    return true;
}

/* An update losing to a rival elsewhere keeps its decision on a splice:
 * its callback runs once (twice when every retry rebuilds); a rival on
 * its own key makes it re-read the key. */
static void
test_update_fn_runs_once_on_splice(void)
{
    velo_ptrie_t *trie = two_halves();
    g_calls = 0;
    arm(KEY_B(3), PT_WRITE_STORE, 7);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, KEY_A(5), count_fn, NULL));
    TEST_ASSERT_EQUAL_UINT(106, velo_ptrie_find(trie, KEY_A(5), 0));
#if PT_CAS_REBASE
    TEST_ASSERT_EQUAL_UINT(1, g_calls);
#else
    TEST_ASSERT_EQUAL_UINT(2, g_calls);
#endif

    disarm();
    g_calls = 0;
    arm(KEY_A(5), PT_WRITE_STORE, 50);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, KEY_A(5), count_fn, NULL));
    TEST_ASSERT_EQUAL_UINT(2, g_calls);
    TEST_ASSERT_EQUAL_UINT(51, velo_ptrie_find(trie, KEY_A(5), 0));
    disarm();
    drain(trie);
    finish(trie);
}

/* ------------------------------------------------------------------------ */
/*                        RANDOM RIVALS AGAINST A MODEL                     */
/* ------------------------------------------------------------------------ */

enum { POOL = 96, STEPS = 3000 };

typedef struct {
    bool present[POOL];
    uintptr_t value[POOL];
    size_t count;
} model_t;

static uint64_t g_pool[POOL];

static uint64_t
xorshift(uint64_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

/* Colliding hashes: 8 paths for the whole pool, so rivals meet in one
 * collision bucket, one deepest node, or a node's prefix. */
static uint64_t
weak_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    return (key & 7u) * 0x9e3779b97f4a7c15ull;
}

static bool
word_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

static void
model_apply(model_t *m, unsigned k, pt_write_kind_t kind, uintptr_t v)
{
    if (kind == PT_WRITE_REMOVE) {
        m->count -= m->present[k] ? 1 : 0;
        m->present[k] = false;
        return;
    }
    m->count += m->present[k] ? 0 : 1;
    m->present[k] = true;
    m->value[k] = v;
}

static void
model_check(velo_ptrie_t *trie, const model_t *m, bool set)
{
    for (unsigned k = 0; k < POOL; k++) {
        uintptr_t got = 0;
        bool present = velo_ptrie_lookup(trie, g_pool[k], &got);
        TEST_ASSERT_EQUAL(m->present[k], present);
        if (present && !set) {
            TEST_ASSERT_EQUAL_UINT64(m->value[k], got);
        }
    }
    TEST_ASSERT_EQUAL_size_t(m->count, velo_ptrie_count(trie));
}

/* One random trie run: every op may lose to one to three rivals. */
static void
random_run(velo_ptrie_t *trie, bool set, uint64_t seed)
{
    model_t m;
    memset(&m, 0, sizeof(m));
    uint64_t rng = seed;
    for (unsigned k = 0; k < POOL; k++) {
        /* Dense ints, near neighbours, and spread keys. */
        uint64_t r = xorshift(&rng);
        g_pool[k] = k < POOL / 3       ? (uint64_t)k
                    : k < 2 * POOL / 3 ? 0x7000000000000000ull + (r & 0xfff)
                                       : r;
        for (unsigned j = 0; j < k; j++) {
            if (g_pool[j] == g_pool[k]) {
                g_pool[k] ^= (uint64_t)k << 40; /* stay distinct */
            }
        }
    }
    velo_ptrie_commit_stats_reset();
    for (unsigned step = 0; step < STEPS; step++) {
        disarm();
        unsigned nr = (unsigned)(xorshift(&rng) % 4); /* 0..3 rivals */
        for (unsigned i = 0; i < nr; i++) {
            unsigned k = (unsigned)(xorshift(&rng) % POOL);
            bool rm = xorshift(&rng) % 3 == 0;
            uintptr_t v = set ? 1 : (uintptr_t)(xorshift(&rng) | 1);
            arm(g_pool[k], rm ? PT_WRITE_REMOVE : PT_WRITE_STORE, v);
        }
        unsigned k = (unsigned)(xorshift(&rng) % POOL);
        bool rm = xorshift(&rng) % 3 == 0;
        uintptr_t v = set ? 1 : (uintptr_t)(xorshift(&rng) | 1);
        int rc = rm ? velo_ptrie_remove(trie, g_pool[k])
                    : velo_ptrie_insert(trie, g_pool[k], v);
        TEST_ASSERT_TRUE(rc >= 0);
        /* The rivals that reached the seam went first, in order (an op
         * that found nothing to write never reaches it). */
        for (unsigned i = 0; i < g_next_rival; i++) {
            unsigned rk = 0;
            while (g_pool[rk] != g_rivals[i].key) {
                rk++;
            }
            model_apply(&m, rk, g_rivals[i].op.kind,
                        (uintptr_t)g_rivals[i].op.value);
        }
        model_apply(&m, k, rm ? PT_WRITE_REMOVE : PT_WRITE_STORE, v);
        model_check(trie, &m, set);
        drain(trie);
    }
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    TEST_ASSERT_TRUE(st.lost_cas > STEPS / 8);
#if PT_CAS_REBASE
    /* Both ways ran: a splice, and a fallback to the whole rebuild. */
    TEST_ASSERT_TRUE(st.rebased > 0);
    TEST_ASSERT_TRUE(st.rebuilt > 0);
#endif
    disarm();
    finish(trie);
}

/* 200 inserts, each losing 10 CASes to a rival: a combining build engages
 * the trie (200 ops clear PT_SENSE_WARM) and publishes; the opt-out arm
 * never does and loses every CAS itself. */
static void
test_contended_ops_publish_only_when_combining(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
#if PT_COMBINE
    memset(&tl_pt_sense, 0, sizeof(tl_pt_sense));
#endif
    for (unsigned i = 0; i < 200; i++) {
        disarm();
        for (unsigned r = 0; r < 10; r++) {
            arm(KEY_B(1000 + r), PT_WRITE_STORE,
                (uintptr_t)(i * 10 + r) * 2 + 1);
        }
        TEST_ASSERT_EQUAL_INT(
            0, velo_ptrie_insert(trie, KEY_A(i + 1), (uintptr_t)i * 2 + 1));
    }
    disarm();
    velo_ptrie_commit_stats_t st;
    velo_ptrie_commit_stats(&st);
    /* What the target asked for, not what ptrie.c made of it. */
#if VELO_PTRIE_COMBINE && !defined(VELO_PTRIE_COMBINE_OFF)
    TEST_ASSERT_TRUE(200 > PT_SENSE_WARM);
    TEST_ASSERT_GREATER_THAN_UINT64(0, st.combine_engages);
    TEST_ASSERT_GREATER_THAN_UINT64(0, st.published);
#else
    TEST_ASSERT_EQUAL_UINT64(0, st.published);
    TEST_ASSERT_EQUAL_UINT64(200 * 10, st.lost_cas);
#endif
    for (unsigned i = 0; i < 200; i++) {
        TEST_ASSERT_EQUAL_UINT64((uintptr_t)i * 2 + 1,
                                 velo_ptrie_find(trie, KEY_A(i + 1), 0));
    }
    finish(trie);
}

static void
test_random_rivals_plain_map(void)
{
    random_run(velo_ptrie_create(), false, 0x9e3779b97f4a7c15ull);
}

static void
test_random_rivals_set(void)
{
    random_run(velo_ptrie_create_with(0, NULL, NULL), true,
               0x2545f4914f6cdd1dull);
}

static void
test_random_rivals_keyed_colliding(void)
{
    static const velo_ptrie_key_ops_t ops = {weak_hash, word_eq, NULL, NULL};
    random_run(velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL),
               false, 0x853c49e6748fea9bull);
}

/* The count is the published snapshot's: a key inserted and removed by
 * another writer right after the insert publishes leaves the count of the
 * snapshot that removal published, the 32 keys before it, never 31 (a
 * count adjusted after the publish takes the decrement first). */
void
test_count_is_the_published_snapshots(void)
{
    velo_ptrie_t *trie = two_halves();
    TEST_ASSERT_EQUAL_size_t(32, velo_ptrie_count(trie));
    g_after_key = KEY_A(40);
    g_after_armed = true;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, KEY_A(40), 1));
    TEST_ASSERT_FALSE(g_after_armed);
    TEST_ASSERT_EQUAL_size_t(32, g_after_count);
    TEST_ASSERT_EQUAL_size_t(32, velo_ptrie_count(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, KEY_A(40)));
    drain(trie);
    finish(trie);
}

/* A remove whose CAS loses to a rival removing the same key decides again
 * on the rival's root and writes nothing: it frees the record it had made
 * (finish counts every block, records included) and the count is the
 * rival's snapshot's. */
void
test_lost_remove_of_a_removed_key_writes_nothing(void)
{
    velo_ptrie_t *trie = two_halves();
    arm(KEY_A(5), PT_WRITE_REMOVE, 0);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(trie, KEY_A(5)));
    TEST_ASSERT_EQUAL_UINT(1, g_next_rival);
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, KEY_A(5)));
    TEST_ASSERT_EQUAL_size_t(31, velo_ptrie_count(trie));
    drain(trie);
    finish(trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_rival_elsewhere_both_land);
    RUN_TEST(test_count_is_the_published_snapshots);
    RUN_TEST(test_lost_remove_of_a_removed_key_writes_nothing);
    RUN_TEST(test_rival_same_node_both_land);
    RUN_TEST(test_three_losses);
    RUN_TEST(test_retry_buckets);
    RUN_TEST(test_attempt_counts);
    RUN_TEST(test_update_fn_runs_once_on_splice);
    RUN_TEST(test_contended_ops_publish_only_when_combining);
    RUN_TEST(test_random_rivals_plain_map);
    RUN_TEST(test_random_rivals_set);
    RUN_TEST(test_random_rivals_keyed_colliding);
    return UNITY_END();
}
