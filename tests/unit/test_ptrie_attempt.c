/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_attempt.c
 * @brief The ptrie attempt API: read set, write set, validation, the gate.
 *
 * Deterministic, one thread that owns a scheduler (as a task's does): an
 * outside write is committed between an attempt's reads and its commit, and
 * the commit must answer as the read set says. Compiles ptrie.c in to see
 * the root word's gate bit and the ticket order directly. One case runs on a
 * bare thread, where an attempt holds the trie's own-domain lock. On a KEYED
 * trie whose hash collides, a read is validated by key equality inside the
 * bucket: a colliding insert of a DIFFERENT key rebases, the same key
 * (through an equal word) conflicts, and the trie's key references balance
 * across commits and conflicts.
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

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "unity.h"

/* The unity include is the point: the root word's gate bit is private. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

static velo_scheduler_t *g_sched;

void
setUp(void)
{
    velo_scheduler_reset_ids();
    g_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_sched);
    velo_worker_attach(g_sched);
}

void
tearDown(void)
{
    velo_worker_detach(g_sched);
    velo_scheduler_destroy(g_sched);
}

static bool
gate_set(const velo_ptrie_t *trie)
{
    return pt_root_gated(atomic_load(&trie->root));
}

static bool
gate_free(const velo_ptrie_t *trie)
{
    return !gate_set(trie) &&
           atomic_load(&trie->ticket_owner) == atomic_load(&trie->ticket_next);
}

/* The phantom: the attempt reads k ABSENT, an outside insert of k commits,
 * and the attempt's commit must fail validation and re-run, though k is not
 * in its write set. The re-run holds the gate and commits. */
void
test_absent_read_catches_a_phantom(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 7, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 7, 70)); /* outside */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 8, 80));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 8));
    TEST_ASSERT_TRUE(gate_free(trie));

    /* The re-run takes the gate: no other commit can pass it. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_TRUE(gate_set(trie));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_insert(trie, 9, 90)); /* holder */
    TEST_ASSERT_EQUAL_UINT64(70, velo_ptrie_attempt_find(a, 7, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 8, 80));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_TRUE(gate_free(trie));
    TEST_ASSERT_EQUAL_UINT64(80, velo_ptrie_find(trie, 8, 0));
    TEST_ASSERT_EQUAL_size_t(3, velo_ptrie_count(trie));

    /* Eligibility ends with the commit: the next begin is ungated. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_FALSE(gate_set(trie));
    velo_ptrie_attempt_abort(a);
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* A present read whose value changed re-runs too. */
void
test_changed_value_conflicts(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(10, velo_ptrie_attempt_find(a, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 11));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 1, 20));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(11, velo_ptrie_find(trie, 1, 0));
    velo_ptrie_attempt_destroy(a); /* also gives up its eligibility */
    velo_ptrie_destroy(trie);
}

/* An outside commit on keys the attempt never read: the attempt rebases
 * onto it and commits, keeping both writes. */
void
test_disjoint_commit_rebases(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(10, velo_ptrie_attempt_find(a, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 2, 20)); /* outside */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 3, 30));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(10, velo_ptrie_find(trie, 1, 0));
    TEST_ASSERT_EQUAL_UINT64(20, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(30, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_size_t(3, velo_ptrie_count(trie));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* A read the attempt's own write answers records nothing: a blind write
 * then a read does not conflict with an outside write of the same key. */
void
test_own_write_is_not_a_read(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 5, 50));
    TEST_ASSERT_EQUAL_UINT64(50, velo_ptrie_attempt_find(a, 5, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 5, 51)); /* outside */
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(50, velo_ptrie_find(trie, 5, 0));
    TEST_ASSERT_EQUAL_size_t(1, velo_ptrie_count(trie));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* Remove inside an attempt reads the key, buffers its removal, and the
 * attempt then sees it gone; the commit folds the trie back. */
void
test_attempt_remove(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 0; k < 100; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k * 1000003, k + 1));
    }
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    for (uint64_t k = 0; k < 100; k += 2) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_remove(a, k * 1000003));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_remove(a, k * 1000003));
        TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, k * 1000003, 0));
    }
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_remove(a, 7)); /* absent */
    /* Removed, then inserted again in the same attempt: it stays. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 0, 99));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_size_t(51, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_UINT64(99, velo_ptrie_find(trie, 0, 0));
    for (uint64_t k = 1; k < 100; k++) {
        TEST_ASSERT_EQUAL(k % 2 == 1, velo_ptrie_contains(trie, k * 1000003));
    }
    /* An outside insert of a key the attempt read absent through remove. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0,
                          velo_ptrie_attempt_remove(a, (uint64_t)2 * 1000003));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, (uint64_t)2 * 1000003, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 4, 4));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* A discard is a BLIND remove: present or absent, the key is gone after the
 * commit and the attempt sees it gone at once; it reads nothing, so an
 * outside write of the key does not fail the commit, where a remove's read
 * does (test_attempt_remove's last half). */
void
test_attempt_discard(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (uint64_t k = 1; k <= 4; k++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, k * 10));
    }
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_discard(a, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_discard(a, 9)); /* absent */
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 1, 0));
    /* Outside writes of both discarded keys, and of one the attempt never
     * touched: none was read, so the commit rebases. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 11));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 9, 90));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 3, 33));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 5, 50));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 1));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 9));
    TEST_ASSERT_EQUAL_UINT64(20, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(33, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_UINT64(50, velo_ptrie_find(trie, 5, 0));
    TEST_ASSERT_EQUAL_size_t(4, velo_ptrie_count(trie));
    /* Discarded, then inserted again in the same attempt: it stays. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_discard(a, 2));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 2, 22));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(22, velo_ptrie_find(trie, 2, 0));
    velo_ptrie_attempt_destroy(a);
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_discard(NULL, 1));
    velo_ptrie_destroy(trie);
}

/* A gate holder that aborts still releases the gate, and the next commit
 * from anyone goes through. */
void
test_gate_holder_abort_releases_the_gate(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    (void)velo_ptrie_attempt_find(a, 3, 0);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 3, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 4, 1));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_TRUE(gate_set(trie));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 4, 1));
    velo_ptrie_attempt_abort(a); /* the body faulted */
    TEST_ASSERT_TRUE(gate_free(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 4));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 5, 1));

    /* Destroying an open holder releases the gate too. */
    velo_ptrie_attempt_t *b = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a)); /* still eligible */
    TEST_ASSERT_TRUE(gate_set(trie));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_begin(b)); /* this thread */
    velo_ptrie_attempt_destroy(a);
    TEST_ASSERT_TRUE(gate_free(trie));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(b));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(b, 6, 1));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(b));
    TEST_ASSERT_EQUAL_size_t(3, velo_ptrie_count(trie));
    velo_ptrie_attempt_destroy(b);
    velo_ptrie_destroy(trie);
}

/* A read-only attempt commits without writing; an attempt on a set reads
 * presence as 1. */
void
test_read_only_and_set_attempts(void)
{
    velo_ptrie_t *set = velo_ptrie_create_with(0, NULL, NULL);
    TEST_ASSERT_NOT_NULL(set);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(set, 11, 0));
    uintptr_t root = atomic_load(&set->root);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(set);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(1, velo_ptrie_attempt_find(a, 11, 0));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 12, 0));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(root, atomic_load(&set->root));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 12, 555));
    TEST_ASSERT_EQUAL_UINT64(1, velo_ptrie_attempt_find(a, 12, 0));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(1, velo_ptrie_find(set, 12, 0));
    TEST_ASSERT_EQUAL_size_t(2, velo_ptrie_count(set));

    /* A closed attempt refuses its calls. */
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_insert(a, 1, 1));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(9, velo_ptrie_attempt_find(a, 11, 9));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(set);
}

/* Many writes in one attempt build on each other: the nodes an earlier
 * write built and a later one displaced go straight back, and the trie ends
 * as the single ops would leave it. */
void
test_many_writes_in_one_attempt(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    velo_ptrie_t *ref = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_NOT_NULL(ref);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    for (uint64_t k = 0; k < 3000; k++) {
        uint64_t key = (k * 0x9e3779b97f4a7c15ull) >> (k % 7);
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, key, k + 1));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(ref, key, k + 1));
    }
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_size_t(velo_ptrie_count(ref), velo_ptrie_count(trie));
    for (uint64_t k = 0; k < 3000; k++) {
        uint64_t key = (k * 0x9e3779b97f4a7c15ull) >> (k % 7);
        TEST_ASSERT_EQUAL_UINT64(velo_ptrie_find(ref, key, 0),
                                 velo_ptrie_find(trie, key, 0));
    }
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(ref);
    velo_ptrie_destroy(trie);
}

/* On a thread without a scheduler an attempt holds the own-domain lock from
 * begin to commit: a single write from that thread is refused meanwhile, and
 * goes through again after. */
static int g_bare_result;

static void *
bare_attempt(void *arg)
{
    velo_ptrie_t *trie = arg;
    int fails = 0;
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    fails += a == NULL;
    fails += velo_ptrie_attempt_begin(a) != 0;
    fails += velo_ptrie_attempt_find(a, 1, 0) != 10;
    fails += velo_ptrie_insert(trie, 2, 20) != -1; /* it would self-lock */
    fails += velo_ptrie_pending(trie) != 0;        /* runs under the hold */
    (void)velo_ptrie_reclaim(trie);
    fails += velo_ptrie_attempt_insert(a, 3, 30) != 0;
    fails += velo_ptrie_attempt_commit(a) != VELO_PTRIE_COMMITTED;
    fails += velo_ptrie_insert(trie, 2, 20) != 0;
    velo_ptrie_attempt_destroy(a);
    g_bare_result = fails;
    return NULL;
}

void
test_bare_thread_attempt_holds_the_domain_lock(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    velo_thread_t t;
    velo_thread_spawn(&t, bare_attempt, trie);
    velo_thread_join(&t);
    TEST_ASSERT_EQUAL_INT(0, g_bare_result);
    TEST_ASSERT_EQUAL_UINT64(20, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(30, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_size_t(3, velo_ptrie_count(trie));
    velo_ptrie_destroy(trie);
}

/* Make @p a's next begin take @p trie's gate: a phantom conflict. */
static void
make_eligible(velo_ptrie_t *trie, velo_ptrie_attempt_t *a, uint64_t k)
{
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    (void)velo_ptrie_attempt_find(a, k, 0);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k + 1, 1));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
}

/* A thread holds at most one trie: while it holds X's gate, a write to X or
 * to Y and a begin on Y are all refused (each could otherwise wait forever,
 * on itself or on a thread waiting on it). */
void
test_a_thread_holds_one_trie(void)
{
    velo_ptrie_t *x = velo_ptrie_create();
    velo_ptrie_t *y = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(x);
    TEST_ASSERT_NOT_NULL(y);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(x);
    velo_ptrie_attempt_t *b = velo_ptrie_attempt_create(y);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    make_eligible(x, a, 10);
    make_eligible(y, b, 20);

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_TRUE(gate_set(x));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_insert(x, 1, 1));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_insert(y, 1, 1));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_remove(y, 20));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_begin(b));
    TEST_ASSERT_FALSE(gate_set(y));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));

    TEST_ASSERT_TRUE(gate_free(x));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(x, 1, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(b));
    TEST_ASSERT_TRUE(gate_set(y));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(b));
    TEST_ASSERT_TRUE(gate_free(y));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(y, 1, 1));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_attempt_destroy(b);
    velo_ptrie_destroy(x);
    velo_ptrie_destroy(y);
}

/* A single op from another thread waits out a held gate and lands only after
 * the holder commits. The assertion holds whatever the timing; the wait
 * only decides how sharp the check is. */
static velo_ptrie_t *g_gw_trie;
static atomic_int g_gw_started;

static void *
gate_waiter(void *arg)
{
    (void)arg;
    atomic_store(&g_gw_started, 1);
    (void)velo_ptrie_insert(g_gw_trie, 77, 7);
    return NULL;
}

void
test_single_op_waits_out_the_gate(void)
{
    g_gw_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_gw_trie);
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(g_gw_trie);
    TEST_ASSERT_NOT_NULL(a);
    make_eligible(g_gw_trie, a, 30);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_TRUE(gate_set(g_gw_trie));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 31, 1));

    velo_thread_t t;
    velo_thread_spawn(&t, gate_waiter, NULL);
    while (!atomic_load(&g_gw_started)) {
        velo_thread_yield();
    }
    double until = velo_get_monotonic_time() + 0.01;
    while (velo_get_monotonic_time() < until) {
        velo_thread_yield();
    }
    TEST_ASSERT_FALSE(velo_ptrie_contains(g_gw_trie, 77));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    velo_thread_join(&t);
    TEST_ASSERT_EQUAL_UINT64(7, velo_ptrie_find(g_gw_trie, 77, 0));
    TEST_ASSERT_TRUE(velo_ptrie_contains(g_gw_trie, 31));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(g_gw_trie);
}

/* LOCK ORDER: a thread that holds a trie's gate (or any hold) never waits for
 * a trie's own-domain lock, since a bare-thread writer holds that lock while
 * it waits for the gate. The interleaving is forced: a scheduler thread holds
 * the gate, a bare thread's insert takes the lock and waits on the gate, and
 * only then does the holder's body call velo_ptrie_reclaim and
 * velo_ptrie_pending. Each must answer without waiting; the deadline is a
 * hang guard, so a deadlock fails the case instead of hanging the run. */
static velo_ptrie_t *g_lo_trie;
static velo_ptrie_t *g_lo_other; /* its lock held throughout by the test */
static velo_ptrie_attempt_t *g_lo_attempt;
static atomic_int g_lo_gated;    /* the holder took the gate */
static atomic_int g_lo_go;       /* the bare writer holds the lock */
static atomic_int g_lo_done;     /* the holder committed */
static atomic_int g_lo_failures; /* checks that failed on a worker thread */

/* The hold of @p trie's own-domain lock by another thread: taking it
 * succeeds only while no one has it, and gives it straight back. */
static bool
domain_lock_held(velo_ptrie_t *trie)
{
    if (atomic_flag_test_and_set_explicit(&trie->domain_lock,
                                          memory_order_acquire)) {
        return true;
    }
    atomic_flag_clear_explicit(&trie->domain_lock, memory_order_release);
    return false;
}

static void *
gate_holder_body(void *arg)
{
    velo_scheduler_t *sched = arg;
    velo_worker_attach(sched);
    velo_ptrie_attempt_t *a = g_lo_attempt;
    int fails = 0;
    /* A phantom conflict makes the next begin take the gate. */
    fails += velo_ptrie_attempt_begin(a) != 0;
    (void)velo_ptrie_attempt_find(a, 40, 0);
    fails += velo_ptrie_insert(g_lo_trie, 40, 1) != 0;
    fails += velo_ptrie_attempt_insert(a, 41, 1) != 0;
    fails += velo_ptrie_attempt_commit(a) != VELO_PTRIE_CONFLICT;
    fails += velo_ptrie_attempt_begin(a) != 0;
    fails += !gate_set(g_lo_trie);
    fails += velo_ptrie_attempt_insert(a, 41, 1) != 0;
    atomic_store(&g_lo_gated, 1);
    while (!atomic_load(&g_lo_go)) {
        velo_thread_yield();
    }
    /* The bare writer holds the lock: neither may wait for it, nor for
     * another trie's. */
    fails += velo_ptrie_reclaim(g_lo_trie) != 0;
    fails += velo_ptrie_pending(g_lo_trie) != 0;
    fails += velo_ptrie_reclaim(g_lo_other) != 0;
    fails += velo_ptrie_pending(g_lo_other) != 0;
    fails += velo_ptrie_attempt_commit(a) != VELO_PTRIE_COMMITTED;
    atomic_fetch_add(&g_lo_failures, fails);
    velo_worker_detach(sched);
    atomic_store(&g_lo_done, 1);
    return NULL;
}

static void *
bare_writer_body(void *arg)
{
    (void)arg;
    while (!atomic_load(&g_lo_gated)) {
        velo_thread_yield();
    }
    /* Takes the own-domain lock, then waits out the gate. */
    atomic_fetch_add(&g_lo_failures, velo_ptrie_insert(g_lo_trie, 42, 7) != 0);
    return NULL;
}

void
test_gate_holder_never_waits_for_the_domain_lock(void)
{
    g_lo_trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_lo_trie);
    g_lo_attempt = velo_ptrie_attempt_create(g_lo_trie);
    TEST_ASSERT_NOT_NULL(g_lo_attempt);
    g_lo_other = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_lo_other);
    /* This thread takes the other trie's lock and keeps it. */
    TEST_ASSERT_FALSE(atomic_flag_test_and_set_explicit(
        &g_lo_other->domain_lock, memory_order_acquire));
    atomic_store(&g_lo_gated, 0);
    atomic_store(&g_lo_go, 0);
    atomic_store(&g_lo_done, 0);
    atomic_store(&g_lo_failures, 0);

    velo_thread_t holder;
    velo_thread_t writer;
    /* The holder thread owns the scheduler until it is joined. */
    velo_worker_detach(g_sched);
    velo_thread_spawn(&holder, gate_holder_body, g_sched);
    velo_thread_spawn(&writer, bare_writer_body, NULL);
    double until = velo_get_monotonic_time() + 60.0;
    while (!domain_lock_held(g_lo_trie)) {
        if (velo_get_monotonic_time() >= until) {
            g_sched = NULL; /* the holder is still bound to it */
            TEST_FAIL_MESSAGE("the bare writer never held the domain lock");
        }
        velo_thread_yield();
    }
    atomic_store(&g_lo_go, 1);
    while (!atomic_load(&g_lo_done) && velo_get_monotonic_time() < until) {
        velo_thread_yield();
    }
    if (!atomic_load(&g_lo_done)) {
        /* Deadlocked: both threads stay stuck, so leak what they hold. */
        g_sched = NULL;
        TEST_FAIL_MESSAGE("the gate holder waited for the domain lock");
    }
    velo_thread_join(&holder);
    velo_thread_join(&writer);
    velo_worker_attach(g_sched);
    atomic_flag_clear_explicit(&g_lo_other->domain_lock, memory_order_release);
    velo_ptrie_destroy(g_lo_other);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_lo_failures));
    TEST_ASSERT_TRUE(velo_ptrie_contains(g_lo_trie, 41));
    TEST_ASSERT_EQUAL_UINT64(7, velo_ptrie_find(g_lo_trie, 42, 0));
    velo_ptrie_attempt_destroy(g_lo_attempt);
    velo_ptrie_destroy(g_lo_trie);
}

/* A bare-thread write's update callback runs under the trie's own-domain
 * lock: its write is refused and its pending and reclaim answer 0 at once,
 * where they waited on the lock the write itself holds. */
static velo_ptrie_t *g_cb_trie;
static velo_ptrie_t *g_cb_other;
static atomic_int g_cb_done;
static atomic_int g_cb_failures;

static bool
calling_callback(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)ctx;
    int fails = 0;
    fails += velo_ptrie_insert(g_cb_trie, 9, 9) != -1;
    fails += velo_ptrie_insert(g_cb_other, 9, 9) != -1;
    fails += velo_ptrie_pending(g_cb_trie) != 0;
    fails += velo_ptrie_reclaim(g_cb_trie) != 0;
    fails += velo_ptrie_reclaim(g_cb_other) != 0;
    fails += velo_ptrie_pending(g_cb_other) != 0;
    atomic_fetch_add(&g_cb_failures, fails);
    *out = present ? old + 1 : 1;
    return true;
}

static void *
bare_update_body(void *arg)
{
    (void)arg;
    int rc = velo_ptrie_update(g_cb_trie, 5, calling_callback, NULL);
    atomic_fetch_add(&g_cb_failures, rc != 1);
    atomic_store(&g_cb_done, 1);
    return NULL;
}

void
test_bare_update_callback_never_waits_for_a_lock(void)
{
    g_cb_trie = velo_ptrie_create();
    g_cb_other = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(g_cb_trie);
    TEST_ASSERT_NOT_NULL(g_cb_other);
    atomic_store(&g_cb_done, 0);
    atomic_store(&g_cb_failures, 0);
    /* This thread takes the other trie's lock and keeps it. */
    TEST_ASSERT_FALSE(atomic_flag_test_and_set_explicit(
        &g_cb_other->domain_lock, memory_order_acquire));
    velo_thread_t t;
    velo_thread_spawn(&t, bare_update_body, NULL);
    double until = velo_get_monotonic_time() + 60.0;
    while (!atomic_load(&g_cb_done) && velo_get_monotonic_time() < until) {
        velo_thread_yield();
    }
    if (!atomic_load(&g_cb_done)) {
        TEST_FAIL_MESSAGE("the update callback waited for the domain lock");
    }
    velo_thread_join(&t);
    atomic_flag_clear_explicit(&g_cb_other->domain_lock, memory_order_release);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_cb_failures));
    TEST_ASSERT_EQUAL_UINT64(1, velo_ptrie_find(g_cb_trie, 5, 0));
    TEST_ASSERT_FALSE(velo_ptrie_contains(g_cb_trie, 9));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(g_cb_other));
    velo_ptrie_destroy(g_cb_other);
    velo_ptrie_destroy(g_cb_trie);
}

/* ---- keyed tries ---- */

/* Key words 7 and 1007 name one key; every key shares one path. */
static uint64_t
hash_const(void *ctx, uint64_t key)
{
    (void)ctx;
    (void)key;
    return 3;
}

static bool
eq_mod_1000(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a % 1000 == b % 1000;
}

static velo_ptrie_t *
keyed_trie(void)
{
    velo_ptrie_key_ops_t ops = {hash_const, eq_mod_1000, NULL, NULL};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    return trie;
}

/* A key read ABSENT is checked by equality inside the bucket, not by the
 * bucket's identity: another key's insert into the same bucket rebases; the
 * same key's (through an equal word) is a phantom. */
void
test_keyed_absent_read_is_checked_by_key_equality(void)
{
    velo_ptrie_t *trie = keyed_trie();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 7, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 9, 90)); /* collides */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 8, 80));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(80, velo_ptrie_find(trie, 8, 0));
    TEST_ASSERT_EQUAL_UINT64(90, velo_ptrie_find(trie, 9, 0));
    TEST_ASSERT_FALSE(gate_set(trie));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 7, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1007, 70)); /* same */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 6, 60));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 6));
    TEST_ASSERT_EQUAL_UINT64(70, velo_ptrie_find(trie, 7, 0));
    TEST_ASSERT_EQUAL_size_t(4, velo_ptrie_count(trie));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* A present read conflicts when its own key's value changes, not when a
 * colliding key's does; the attempt's own writes go through equal words. */
void
test_keyed_present_read_and_own_writes(void)
{
    velo_ptrie_t *trie = keyed_trie();
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 2, 20));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(10, velo_ptrie_attempt_find(a, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 2, 21)); /* collides */
    /* Its own write, read back through an equal word, is not a read. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 3, 30));
    TEST_ASSERT_EQUAL_UINT64(30, velo_ptrie_attempt_find(a, 1003, 0));
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_remove(a, 1001));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 1, 0));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 1));
    TEST_ASSERT_EQUAL_UINT64(21, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(30, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_size_t(2, velo_ptrie_count(trie));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(21, velo_ptrie_attempt_find(a, 2, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1002, 22)); /* same */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 2, 99));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(22, velo_ptrie_find(trie, 2, 0));
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* Refcounted key objects: the trie holds one reference per stored key, a
 * commit takes those its write set stores, a lost commit gives them back,
 * and a removal's goes after a grace period. */
typedef struct {
    int refs;
    uint64_t id;
} rkey_t;

static uint64_t
rkey(uint64_t id)
{
    rkey_t *k = malloc(sizeof(*k));
    TEST_ASSERT_NOT_NULL(k);
    k->refs = 1;
    k->id = id;
    return (uint64_t)(uintptr_t)k;
}

static rkey_t *
rk(uint64_t key)
{
    return (rkey_t *)(uintptr_t)key;
}

static void
rkey_retain(void *ctx, uint64_t key)
{
    (void)ctx;
    rk(key)->refs++;
}

static void
rkey_unref(rkey_t *k)
{
    TEST_ASSERT_TRUE(k->refs > 0);
    if (--k->refs == 0) {
        free(k);
    }
}

static void
rkey_release(void *ctx, uint64_t key)
{
    (void)ctx;
    rkey_unref(rk(key));
}

static uint64_t
rkey_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    return rk(key)->id % 2; /* two buckets */
}

static bool
rkey_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return rk(a)->id == rk(b)->id;
}

static void
drain_scheduler(void)
{
    /* A trie retires into the scheduler's GC domain. */
    velo_qsbr_domain_t *limbo = velo_scheduler_gc_domain();
    while (velo_qsbr_pending(limbo) > 0) {
        (void)velo_qsbr_reclaim_quiescent(
            limbo, (unsigned)g_sched->header.task_id, VELO_QSBR_RECLAIM_BATCH);
    }
}

void
test_keyed_attempt_key_references_balance(void)
{
    velo_ptrie_key_ops_t ops = {rkey_hash, rkey_eq, rkey_retain, rkey_release};
    velo_ptrie_t *trie =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    TEST_ASSERT_NOT_NULL(trie);
    uint64_t k[6];
    for (uint64_t i = 0; i < 6; i++) {
        k[i] = rkey(i);
    }
    for (uint64_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k[i], i));
    }
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);

    /* A lost commit holds nothing: its new keys' references come back. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, k[0], 99));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k[0], 50)); /* outside */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k[3], 3));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k[4], 4));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_INT(1, rk(k[3])->refs);
    TEST_ASSERT_EQUAL_INT(1, rk(k[4])->refs);

    /* The re-run (the gate holder) commits two inserts and a removal. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k[3], 3));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k[4], 4));
    uint64_t probe = rkey(1);
    TEST_ASSERT_EQUAL_INT(1, velo_ptrie_attempt_remove(a, probe));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    rkey_unref(rk(probe));
    TEST_ASSERT_EQUAL_INT(2, rk(k[3])->refs);
    TEST_ASSERT_EQUAL_INT(2, rk(k[4])->refs);
    TEST_ASSERT_EQUAL_INT(2, rk(k[1])->refs); /* until the grace period */
    drain_scheduler();
    TEST_ASSERT_EQUAL_INT(1, rk(k[1])->refs);
    TEST_ASSERT_EQUAL_size_t(4, velo_ptrie_count(trie));

    /* A lost CAS that REBASES gives its held references back too, so the
     * rebuilt commit holds exactly one per new key. */
    uint64_t k6 = rkey(6);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_UINT64(2, velo_ptrie_attempt_find(a, k[2], 99));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k[5], 5)); /* outside */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, k6, 6));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_INT(2, rk(k6)->refs);
    TEST_ASSERT_EQUAL_INT(2, rk(k[5])->refs);
    TEST_ASSERT_EQUAL_size_t(6, velo_ptrie_count(trie));

    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
    for (uint64_t i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL_INT(1, rk(k[i])->refs);
        rkey_unref(rk(k[i]));
    }
    TEST_ASSERT_EQUAL_INT(1, rk(k6)->refs);
    rkey_unref(rk(k6));
}

/* Deferred appends (DEC-68-31): an attempt's appends read nothing, so an
 * outside append between its snapshot and its commit is no conflict; they
 * land side by side after the last key of the root the commit publishes
 * on, behind the outside one, and a keyed read beside them still
 * validates. */
void
test_attempt_appends_land_at_the_commit_root_end(void)
{
#if VELO_PTRIE_KB
    TEST_IGNORE_MESSAGE("a K-bucket study build refuses the dense ops");
#endif
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 100, NULL));
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_append(a, 7));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_append(a, 8));
    TEST_ASSERT_EQUAL_UINT64(100, velo_ptrie_attempt_find(a, 0, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 200, NULL)); /* outside */
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_UINT64(100, velo_ptrie_find(trie, 0, 0));
    TEST_ASSERT_EQUAL_UINT64(200, velo_ptrie_find(trie, 1, 0));
    TEST_ASSERT_EQUAL_UINT64(7, velo_ptrie_find(trie, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(8, velo_ptrie_find(trie, 3, 0));
    TEST_ASSERT_EQUAL_size_t(4, velo_ptrie_count(trie));
    /* An append is not read back (it has no index before the commit), and
     * a read past the end is an absent read, validated: an outside append
     * makes it a phantom, so the block re-runs, under the gate. */
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_append(a, 9));
    TEST_ASSERT_EQUAL_UINT64(0, velo_ptrie_attempt_find(a, 4, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_append(trie, 300, NULL)); /* outside */
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_CONFLICT, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_EQUAL_size_t(5, velo_ptrie_count(trie));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_TRUE(gate_set(trie));
    TEST_ASSERT_EQUAL_UINT64(300, velo_ptrie_attempt_find(a, 4, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_append(a, 9));
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_TRUE(gate_free(trie));
    TEST_ASSERT_EQUAL_UINT64(9, velo_ptrie_find(trie, 5, 0));
    TEST_ASSERT_EQUAL_size_t(6, velo_ptrie_count(trie));
    velo_ptrie_attempt_destroy(a);
    /* A closed attempt refuses it. */
    velo_ptrie_t *other = velo_ptrie_create();
    velo_ptrie_attempt_t *b = velo_ptrie_attempt_create(other);
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_append(b, 1));
    velo_ptrie_attempt_destroy(b);
    velo_ptrie_destroy(other);
    velo_ptrie_destroy(trie);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_absent_read_catches_a_phantom);
    RUN_TEST(test_changed_value_conflicts);
    RUN_TEST(test_disjoint_commit_rebases);
    RUN_TEST(test_own_write_is_not_a_read);
    RUN_TEST(test_attempt_remove);
    RUN_TEST(test_attempt_discard);
    RUN_TEST(test_gate_holder_abort_releases_the_gate);
    RUN_TEST(test_read_only_and_set_attempts);
    RUN_TEST(test_many_writes_in_one_attempt);
    RUN_TEST(test_bare_thread_attempt_holds_the_domain_lock);
    RUN_TEST(test_a_thread_holds_one_trie);
    RUN_TEST(test_single_op_waits_out_the_gate);
    RUN_TEST(test_keyed_absent_read_is_checked_by_key_equality);
    RUN_TEST(test_keyed_present_read_and_own_writes);
    RUN_TEST(test_keyed_attempt_key_references_balance);
    RUN_TEST(test_attempt_appends_land_at_the_commit_root_end);
    /* Last: a deadlock leaves its threads stuck (on a leaked scheduler). */
    RUN_TEST(test_bare_update_callback_never_waits_for_a_lock);
    RUN_TEST(test_gate_holder_never_waits_for_the_domain_lock);
    return UNITY_END();
}
