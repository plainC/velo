/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_value_refs.c
 * @brief A ptrie that references its VALUE words (velo_ptrie_value_ops_t).
 *
 * The values are refcounted objects. The trie's references balance: one per
 * stored value, taken by the write that stores it and dropped a grace period
 * after the value is replaced or its key removed, or at destroy; storing the
 * word a key already holds takes none. Plain and keyed tries, single ops,
 * the update callback and attempts (an abort included); and readers that
 * dereference a found value while writers replace it, one by single ops and
 * one by attempts (under ASan a value released too early is a
 * use-after-free).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/collections/ptrie.h"
#include "velo/core/thread.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "unity.h"

#define MAGIC 0x5eedf00dU

typedef struct {
    atomic_int refs;
    unsigned magic;
    uint64_t id;
} tval_t;

static atomic_long g_live;
static bool g_spread; /* see K() */
static atomic_long g_retains;
static atomic_long g_releases;
/* The trie's one ctx: every value op must receive it. */
static int g_ctx;
static atomic_int g_bad_ctx;

void
setUp(void)
{
    atomic_store(&g_live, 0);
    atomic_store(&g_retains, 0);
    atomic_store(&g_releases, 0);
    atomic_store(&g_bad_ctx, 0);
    g_spread = false;
}

/* Every test ends with the trie destroyed: each retain was released. */
void
tearDown(void)
{
    TEST_ASSERT_EQUAL_INT64(atomic_load(&g_retains), atomic_load(&g_releases));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_bad_ctx));
}

/* A fresh value holding the caller's one reference. */
static uintptr_t
tval(uint64_t id)
{
    tval_t *v = malloc(sizeof(*v));
    TEST_ASSERT_NOT_NULL(v);
    atomic_init(&v->refs, 1);
    v->magic = MAGIC;
    v->id = id;
    atomic_fetch_add(&g_live, 1);
    return (uintptr_t)v;
}

static tval_t *
tv(uintptr_t w)
{
    return (tval_t *)w;
}

static void
tval_drop(uintptr_t w)
{
    tval_t *v = tv(w);
    if (atomic_fetch_sub(&v->refs, 1) == 1) {
        v->magic = 0;
        atomic_fetch_sub(&g_live, 1);
        free(v);
    }
}

static int
refs_of(uintptr_t w)
{
    return atomic_load(&tv(w)->refs);
}

static void
vretain(void *ctx, uintptr_t w)
{
    if (ctx != &g_ctx) {
        atomic_store(&g_bad_ctx, 1);
    }
    atomic_fetch_add(&g_retains, 1);
    atomic_fetch_add(&tv(w)->refs, 1);
}

static void
vrelease(void *ctx, uintptr_t w)
{
    if (ctx != &g_ctx) {
        atomic_store(&g_bad_ctx, 1);
    }
    atomic_fetch_add(&g_releases, 1);
    tval_drop(w);
}

static const velo_ptrie_value_ops_t k_vops = {vretain, vrelease};

/* Keys are small ints; the keyed form hashes them all onto one path. */
static uint64_t
hash_const(void *ctx, uint64_t key)
{
    (void)ctx;
    (void)key;
    return 7;
}

static bool
key_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

static const velo_ptrie_key_ops_t k_bucket_keys = {hash_const, key_eq, NULL,
                                                   NULL};

/* Keys hashed apart, so each sits alone in its subtree: inline. */
static uint64_t
hash_mix(void *ctx, uint64_t key)
{
    (void)ctx;
    key += 0x9e3779b97f4a7c15ull;
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ull;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebull;
    return key ^ (key >> 31);
}

static const velo_ptrie_key_ops_t k_mix_keys = {hash_mix, key_eq, NULL, NULL};

/* Spread: key n is n << 58, so keys part at the top levels and every key
 * is held INLINE in its parent; else n, so they share one deepest node. */

static uint64_t
K(uint64_t n)
{
    return g_spread ? n << 58 : n;
}

static void
drain(velo_ptrie_t *trie)
{
    while (velo_ptrie_pending(trie) > 0) {
        (void)velo_ptrie_reclaim(trie);
    }
}

/* Store @p id under @p key, the caller's reference dropped after. */
static void
put(velo_ptrie_t *trie, uint64_t key, uint64_t id)
{
    uintptr_t v = tval(id);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, key, v));
    tval_drop(v);
}

static uint64_t
id_at(velo_ptrie_t *trie, uint64_t key)
{
    uintptr_t w = 0;
    TEST_ASSERT_TRUE(velo_ptrie_lookup(trie, key, &w));
    TEST_ASSERT_EQUAL_UINT(MAGIC, tv(w)->magic);
    return tv(w)->id;
}

/* Every single op on @p trie keeps the references balanced. */
static void
single_ops(velo_ptrie_t *trie)
{
    for (uint64_t k = 0; k < 6; k++) {
        put(trie, K(k), 100 + k);
    }
    TEST_ASSERT_EQUAL_INT64(6, atomic_load(&g_live));
    TEST_ASSERT_EQUAL_INT64(6, atomic_load(&g_retains));
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_releases));
    TEST_ASSERT_EQUAL_UINT64(103, id_at(trie, K(3)));
    /* A replace keeps the old value alive for readers until a grace. */
    uintptr_t old = 0;
    TEST_ASSERT_TRUE(velo_ptrie_lookup(trie, K(3), &old));
    put(trie, K(3), 203);
    TEST_ASSERT_EQUAL_UINT64(203, id_at(trie, K(3)));
    TEST_ASSERT_EQUAL_INT64(7, atomic_load(&g_live));
    TEST_ASSERT_EQUAL_UINT(MAGIC, tv(old)->magic);
    drain(trie);
    TEST_ASSERT_EQUAL_INT64(6, atomic_load(&g_live));
    /* Storing the word already held takes no reference. */
    uintptr_t cur = 0;
    TEST_ASSERT_TRUE(velo_ptrie_lookup(trie, K(3), &cur));
    TEST_ASSERT_EQUAL_INT(1, refs_of(cur));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, K(3), cur));
    TEST_ASSERT_EQUAL_INT(1, refs_of(cur));
    TEST_ASSERT_EQUAL_INT64(7, atomic_load(&g_retains));
    TEST_ASSERT_EQUAL_INT64(1, atomic_load(&g_releases));
    /* A remove releases after a grace. */
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, K(4)));
    TEST_ASSERT_EQUAL_INT64(6, atomic_load(&g_live));
    drain(trie);
    TEST_ASSERT_EQUAL_INT64(5, atomic_load(&g_live));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_remove(trie, K(4)));
    /* destroy releases every stored value */
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_live));
}

static void
test_plain_trie_single_ops(void)
{
    velo_ptrie_t *trie =
        velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx);
    TEST_ASSERT_NOT_NULL(trie);
    single_ops(trie);
}

static void
test_keyed_bucket_single_ops(void)
{
    velo_ptrie_t *trie = velo_ptrie_create_keyed(
        sizeof(uintptr_t), &k_bucket_keys, &k_vops, &g_ctx);
    TEST_ASSERT_NOT_NULL(trie);
    single_ops(trie);
}

typedef struct {
    uintptr_t next;
} swap_t;

static bool
swap_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)old;
    if (!present) {
        return false;
    }
    *out = ((swap_t *)ctx)->next;
    return true;
}

/* An update's stored word is referenced, the one it replaced released. */
static void
test_update_references_its_value(void)
{
    velo_ptrie_t *trie =
        velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx);
    TEST_ASSERT_NOT_NULL(trie);
    put(trie, 1, 1);
    swap_t sw = {tval(2)};
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_update(trie, 1, swap_fn, &sw));
    TEST_ASSERT_EQUAL_INT(2, refs_of(sw.next));
    tval_drop(sw.next);
    drain(trie);
    TEST_ASSERT_EQUAL_INT64(1, atomic_load(&g_live));
    TEST_ASSERT_EQUAL_UINT64(2, id_at(trie, 1));
    /* declined (absent key): nothing taken */
    swap_t miss = {tval(3)};
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_update(trie, 9, swap_fn, &miss));
    TEST_ASSERT_EQUAL_INT(1, refs_of(miss.next));
    tval_drop(miss.next);
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_live));
}

/* An attempt's commit references what it stores and releases what it
 * replaces or removes; an abort takes nothing. */
static void
attempt_ops(velo_ptrie_t *trie)
{
    put(trie, K(1), 1);
    put(trie, K(2), 2);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    /* an aborted attempt takes nothing */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    uintptr_t lost = tval(50);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, K(3), lost));
    velo_ptrie_attempt_abort(a);
    TEST_ASSERT_EQUAL_INT(1, refs_of(lost));
    tval_drop(lost);
    /* a commit of a store, a replace and a remove */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    uintptr_t v3 = tval(3);
    uintptr_t v1 = tval(111);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, K(3), v3));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, K(1), v1));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_remove(a, K(2)));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_INT(2, refs_of(v3));
    TEST_ASSERT_EQUAL_INT(2, refs_of(v1));
    tval_drop(v3);
    tval_drop(v1);
    velo_ptrie_attempt_destroy(a);
    drain(trie);
    TEST_ASSERT_EQUAL_INT64(2, atomic_load(&g_live));
    TEST_ASSERT_EQUAL_UINT64(111, id_at(trie, K(1)));
    TEST_ASSERT_EQUAL_UINT64(3, id_at(trie, K(3)));
    velo_ptrie_destroy(trie);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_live));
}

static void
test_plain_attempts(void)
{
    attempt_ops(velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx));
}

static void
test_keyed_bucket_attempts(void)
{
    attempt_ops(velo_ptrie_create_keyed(sizeof(uintptr_t), &k_bucket_keys,
                                        &k_vops, &g_ctx));
}

/* The same ops on keys held inline in their parents (spread keys; a keyed
 * trie under a mixing hash): an inline value is referenced, released after
 * a grace on replace and remove, and at destroy. */
static void
test_inline_values_plain_single_ops(void)
{
    g_spread = true;
    single_ops(velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx));
}

static void
test_inline_values_keyed_single_ops(void)
{
    g_spread = true;
    single_ops(velo_ptrie_create_keyed(sizeof(uintptr_t), &k_mix_keys, &k_vops,
                                       &g_ctx));
}

static void
test_inline_values_plain_attempts(void)
{
    g_spread = true;
    attempt_ops(velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx));
}

static void
test_inline_values_keyed_attempts(void)
{
    g_spread = true;
    attempt_ops(velo_ptrie_create_keyed(sizeof(uintptr_t), &k_mix_keys, &k_vops,
                                        &g_ctx));
}

static void
test_create_refuses_incomplete_value_ops(void)
{
    velo_ptrie_value_ops_t half = {vretain, NULL};
    TEST_ASSERT_NULL(velo_ptrie_create_with(0, &k_vops, &g_ctx));
    TEST_ASSERT_NULL(velo_ptrie_create_with(sizeof(uintptr_t), &half, NULL));
    velo_ptrie_key_ops_t no_eq = {hash_const, NULL, NULL, NULL};
    TEST_ASSERT_NULL(
        velo_ptrie_create_keyed(sizeof(uintptr_t), &no_eq, &k_vops, &g_ctx));
    velo_ptrie_t *plain = velo_ptrie_create_with(sizeof(uintptr_t), NULL, NULL);
    TEST_ASSERT_NOT_NULL(plain);
    velo_ptrie_destroy(plain);
    /* a record of two NULLs is plain words, on a set too */
    velo_ptrie_value_ops_t none = {NULL, NULL};
    velo_ptrie_t *set = velo_ptrie_create_with(0, &none, NULL);
    TEST_ASSERT_NOT_NULL(set);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, 1, 0));
    velo_ptrie_destroy(set);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_retains));
}

/* ---- readers dereference values writers replace -------------------------
 */

enum { KEYS = 32, READERS = 4, WRITERS = 2, ROUNDS = 2000 };

static velo_ptrie_t *g_trie;
static atomic_int g_ready;
static atomic_int g_done;
static atomic_int g_error;

static void
barrier(atomic_int *count, int n)
{
    atomic_fetch_add(count, 1);
    while (atomic_load(count) < n) {
        velo_thread_yield();
    }
}

/* @p k -> @p v in a one-write attempt, re-run on a conflict: its commit
 * races the other writer's single ops (a lost CAS gives its reference back,
 * a rebase takes it again). */
static bool
attempt_store(velo_ptrie_attempt_t *a, uint64_t k, uintptr_t v)
{
    int rc;
    do {
        if (velo_ptrie_attempt_begin(a) != 0 ||
            velo_ptrie_attempt_insert(a, k, v) != 0) {
            return false;
        }
        rc = velo_ptrie_attempt_commit(a);
    } while (rc == VELO_PTRIE_CONFLICT);
    return rc == VELO_PTRIE_COMMITTED;
}

static void *
race_main(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    bool writer = id < WRITERS;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_ready, READERS + WRITERS);
        barrier(&g_done, READERS + WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    velo_ptrie_attempt_t *attempt = velo_ptrie_attempt_create(g_trie);
    if (attempt == NULL) {
        atomic_store(&g_error, 5);
    }
    barrier(&g_ready, READERS + WRITERS);
    for (int r = 0; r < ROUNDS && attempt != NULL; r++) {
        for (uint64_t k = 0; k < KEYS; k++) {
            if (!writer) {
                uintptr_t w = 0;
                if (velo_ptrie_lookup(g_trie, K(k), &w) &&
                    (tv(w)->magic != MAGIC || tv(w)->id % KEYS != k)) {
                    atomic_store(&g_error, 2);
                }
            } else if (k % WRITERS == id) {
                uintptr_t v = tval(k + KEYS * (uint64_t)r);
                if (id == 0 ? velo_ptrie_insert(g_trie, K(k), v) != 0
                            : !attempt_store(attempt, K(k), v)) {
                    atomic_store(&g_error, 3);
                }
                tval_drop(v);
                if (r % 7 == 0 && velo_ptrie_remove(g_trie, K(k)) < 0) {
                    atomic_store(&g_error, 4);
                }
            }
        }
        (void)velo_qsbr_reclaim_quiescent(velo_scheduler_gc_domain(), qid,
                                          VELO_QSBR_RECLAIM_BATCH);
    }
    velo_ptrie_attempt_destroy(attempt);
    velo_qsbr_offline(qid);
    barrier(&g_done, READERS + WRITERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* A value replaced or removed while readers dereference it stays live for
 * them, and every value is released by the end. */
static void
values_replaced_under_readers(bool spread)
{
    g_spread = spread;
    velo_scheduler_reset_ids();
    g_trie = velo_ptrie_create_with(sizeof(uintptr_t), &k_vops, &g_ctx);
    TEST_ASSERT_NOT_NULL(g_trie);
    atomic_store(&g_ready, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_error, 0);
    enum { N = READERS + WRITERS };
    velo_thread_t threads[N];
    for (unsigned t = 0; t < N; t++) {
        velo_thread_spawn(&threads[t], race_main, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < N; t++) {
        velo_thread_join(&threads[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    velo_ptrie_destroy(g_trie);
    TEST_ASSERT_EQUAL_INT64(0, atomic_load(&g_live));
    g_spread = false;
}

/* Keys in one deepest node, then keys held inline in their parents. */
static void
test_values_replaced_under_readers(void)
{
    values_replaced_under_readers(false);
    values_replaced_under_readers(true);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_plain_trie_single_ops);
    RUN_TEST(test_keyed_bucket_single_ops);
    RUN_TEST(test_update_references_its_value);
    RUN_TEST(test_plain_attempts);
    RUN_TEST(test_keyed_bucket_attempts);
    RUN_TEST(test_inline_values_plain_single_ops);
    RUN_TEST(test_inline_values_keyed_single_ops);
    RUN_TEST(test_inline_values_plain_attempts);
    RUN_TEST(test_inline_values_keyed_attempts);
    RUN_TEST(test_create_refuses_incomplete_value_ops);
    RUN_TEST(test_values_replaced_under_readers);
    return UNITY_END();
}
