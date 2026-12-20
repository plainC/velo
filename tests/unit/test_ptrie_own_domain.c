/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ptrie_own_domain.c
 * @brief A trie's own QSBR domain: created by its first writer without a
 *        scheduler, emptied of its record array by a draining reclaim.
 *
 * Compiles ptrie.c in with a failing PT_DOMAIN_CREATE seam, so the field the
 * domain lives in and the creation's failure are both observable: a trie
 * only scheduler writers touch never creates one, a bare-thread writer's
 * domain holds no record array once velo_ptrie_reclaim drains it, and a
 * failed creation fails that write (not velo_ptrie_create).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "unity.h"

static size_t g_domain_creates;
static size_t g_domain_destroys;
/* Fail the next domain creation. */
static bool g_fail_domain;
/* A racing writer: the next creation first publishes this domain into the
 * trie, as a writer that won the race would have. */
static velo_ptrie_t *g_race_trie;
static velo_qsbr_domain_t *g_race_winner;

static velo_qsbr_domain_t *counting_domain_create(void);

static void
counting_domain_destroy(velo_qsbr_domain_t *domain)
{
    g_domain_destroys++;
    velo_qsbr_domain_destroy(domain);
}

#define PT_DOMAIN_CREATE counting_domain_create
#define PT_DOMAIN_DESTROY counting_domain_destroy
/* The unity include is the point: the seam and the trie's fields are this
 * translation unit's to observe. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

static velo_qsbr_domain_t *
counting_domain_create(void)
{
    if (g_fail_domain) {
        g_fail_domain = false;
        return NULL;
    }
    if (g_race_trie != NULL) {
        atomic_store_explicit(&g_race_trie->domain, g_race_winner,
                              memory_order_release);
        g_race_trie = NULL;
    }
    velo_qsbr_domain_t *domain = velo_qsbr_domain_create();
    if (domain) {
        g_domain_creates++;
    }
    return domain;
}

void
setUp(void)
{
    g_domain_creates = 0;
    g_domain_destroys = 0;
    g_fail_domain = false;
    g_race_trie = NULL;
    g_race_winner = NULL;
}

void
tearDown(void)
{
}

static velo_qsbr_domain_t *
own_domain(velo_ptrie_t *trie)
{
    return atomic_load_explicit(&trie->domain, memory_order_acquire);
}

/* No participant is online, so every reclaim frees a whole batch. */
static void
drain(velo_ptrie_t *trie)
{
    for (unsigned i = 0; i < 1000 && velo_ptrie_pending(trie) > 0; i++) {
        (void)velo_ptrie_reclaim(trie);
    }
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(trie));
}

/* Creating a trie allocates no domain; its first bare-thread write does. */
void
test_create_allocates_no_domain(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    TEST_ASSERT_NULL(own_domain(trie));
    TEST_ASSERT_EQUAL_size_t(0, g_domain_creates);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 7, 1));
    TEST_ASSERT_NOT_NULL(own_domain(trie));
    TEST_ASSERT_EQUAL_size_t(1, g_domain_creates);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 8, 2));
    TEST_ASSERT_EQUAL_size_t(1, g_domain_creates);
    velo_ptrie_destroy(trie);
}

/* Many small tries written on a bare thread: once a reclaim drains each, its
 * domain holds no record array, and the next write grows one again. */
void
test_bare_thread_trie_holds_no_records_after_reclaim(void)
{
    enum { TRIES = 32, KEYS = 7 };
    velo_ptrie_t *tries[TRIES];
    for (unsigned t = 0; t < TRIES; t++) {
        tries[t] = velo_ptrie_create();
        TEST_ASSERT_NOT_NULL(tries[t]);
        for (unsigned round = 0; round < 3; round++) {
            for (uint64_t k = 0; k < KEYS; k++) {
                TEST_ASSERT_EQUAL_INT(
                    0, velo_ptrie_insert(tries[t], k * 131, k + round));
            }
        }
        velo_qsbr_domain_t *own = own_domain(tries[t]);
        TEST_ASSERT_NOT_NULL(own);
        TEST_ASSERT_TRUE(velo_ptrie_pending(tries[t]) > 0);
        TEST_ASSERT_TRUE(velo_qsbr_capacity(own) > 0);
        drain(tries[t]);
        TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(own));
    }
    for (unsigned t = 0; t < TRIES; t++) {
        velo_qsbr_domain_t *own = own_domain(tries[t]);
        TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(own));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(tries[t], 0, 99));
        TEST_ASSERT_TRUE(velo_ptrie_pending(tries[t]) > 0);
        TEST_ASSERT_TRUE(velo_qsbr_capacity(own) > 0);
        uintptr_t v = 0;
        TEST_ASSERT_TRUE(velo_ptrie_lookup(tries[t], 0, &v));
        TEST_ASSERT_EQUAL_UINT64(99, v);
        velo_ptrie_destroy(tries[t]);
    }
}

/* A trie written only on a scheduler the thread owns retires into that
 * scheduler's limbo and never creates a domain of its own. */
void
test_scheduler_writer_never_creates_a_domain(void)
{
    velo_scheduler_reset_ids();
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    TEST_ASSERT_NOT_NULL(velo_scheduler_gc_domain());

    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    for (unsigned round = 0; round < 3; round++) {
        for (uint64_t k = 0; k < 100; k++) {
            TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, k * 977, round));
        }
    }
    for (uint64_t k = 0; k < 50; k++) {
        TEST_ASSERT_EQUAL_INT(1, velo_ptrie_remove(trie, k * 977));
    }
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    int rc;
    do {
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
        TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 3, 33));
        rc = velo_ptrie_attempt_commit(a);
    } while (rc == VELO_PTRIE_CONFLICT);
    TEST_ASSERT_EQUAL_INT(VELO_PTRIE_COMMITTED, rc);
    velo_ptrie_attempt_destroy(a);
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_reclaim(trie));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_pending(trie));

    TEST_ASSERT_NULL(own_domain(trie));
    TEST_ASSERT_EQUAL_size_t(0, g_domain_creates);
    velo_ptrie_destroy(trie);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
}

/* A failed domain creation fails the bare-thread write that needed it, and
 * leaves the trie as it was; the next write creates the domain. */
void
test_failed_domain_creation_fails_the_write(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);

    g_fail_domain = true;
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_insert(trie, 5, 50));
    TEST_ASSERT_NULL(own_domain(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 5));
    TEST_ASSERT_EQUAL_size_t(0, velo_ptrie_count(trie));

    g_fail_domain = true;
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_begin(a));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_attempt_insert(a, 6, 60));
    TEST_ASSERT_EQUAL_INT(-1, velo_ptrie_attempt_commit(a));
    TEST_ASSERT_NULL(own_domain(trie));
    TEST_ASSERT_FALSE(velo_ptrie_contains(trie, 6));

    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 5, 51));
    TEST_ASSERT_NOT_NULL(own_domain(trie));
    uintptr_t v = 0;
    TEST_ASSERT_TRUE(velo_ptrie_lookup(trie, 5, &v));
    TEST_ASSERT_EQUAL_UINT64(51, v);
    velo_ptrie_attempt_destroy(a);
    velo_ptrie_destroy(trie);
}

/* Two bare-thread writers race the first write: the one whose publish loses
 * destroys its spare domain and retires into the winner's. */
void
test_a_writer_that_loses_the_race_takes_the_winners_domain(void)
{
    velo_ptrie_t *trie = velo_ptrie_create();
    TEST_ASSERT_NOT_NULL(trie);
    velo_qsbr_domain_t *winner = velo_qsbr_domain_create();
    TEST_ASSERT_NOT_NULL(winner);
    g_race_trie = trie;
    g_race_winner = winner;
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 10));
    TEST_ASSERT_EQUAL_INT(0, velo_ptrie_insert(trie, 1, 11));
    TEST_ASSERT_TRUE(own_domain(trie) == winner);
    TEST_ASSERT_EQUAL_size_t(1, g_domain_creates);
    TEST_ASSERT_EQUAL_size_t(1, g_domain_destroys);
    TEST_ASSERT_TRUE(velo_qsbr_pending(winner) > 0);
    uintptr_t v = 0;
    TEST_ASSERT_TRUE(velo_ptrie_lookup(trie, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(11, v);
    velo_ptrie_destroy(trie); /* destroys the winner */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_create_allocates_no_domain);
    RUN_TEST(test_bare_thread_trie_holds_no_records_after_reclaim);
    RUN_TEST(test_scheduler_writer_never_creates_a_domain);
    RUN_TEST(test_failed_domain_creation_fails_the_write);
    RUN_TEST(test_a_writer_that_loses_the_race_takes_the_winners_domain);
    return UNITY_END();
}
