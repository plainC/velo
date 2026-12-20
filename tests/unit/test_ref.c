/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ref.c
 * @brief Unit tests for the reference counting engine.
 *
 * Validates thread-safe reference increments, decrements, boundary conditions,
 * and internal state mutations of the core reference structure.
 */

#include <stdlib.h> /* malloc/free: ref.c no longer pulls it in (it frees nothing) */

#include "velo/core/ref.c" // Resolves via -Isrc (In-Source white-box test)
#include "velo/core/thread.h"

#include "test_helpers.h" // Resolves via -Itest
#include "unity.h"        // Unity framework macros

void
setUp(void)
{
}
void
tearDown(void)
{
}

/**
 * @brief Verify that a standard increment increases the counter by exactly one.
 *
 * Scenario: Initialize a mock reference counter with a baseline value of 1.
 * Expected: Calling velo_ref_inc triggers an atomic addition, bringing the
 *           count to 2.
 */
void
test_ref_inc(void)
{
    velo_ref_t mock = {.refcount = 1};
    velo_ref_inc(&mock);
    ASSERT_REF_COUNT(2, &mock);
}

/**
 * @brief Verify that a standard decrement decreases the counter by exactly one.
 *
 * Scenario: Initialize an object holding a reference count of 2.
 * Expected: Calling velo_ref_dec reduces the count safely to 1 and reports
 *           "not the last reference".
 */
void
test_ref_dec(void)
{
    velo_ref_t mock = {.refcount = 2};
    TEST_ASSERT_FALSE(velo_ref_dec(&mock));
    ASSERT_REF_COUNT(1, &mock);
}

void
test_ref_inc_multiple(void)
{
    velo_ref_t mock = {.refcount = 1};
    velo_ref_inc(&mock);
    velo_ref_inc(&mock);
    velo_ref_inc(&mock);
    ASSERT_REF_COUNT(4, &mock);
}

void
test_ref_dec_does_not_free_above_one(void)
{
    velo_ref_t mock = {.refcount = 3};
    TEST_ASSERT_FALSE(velo_ref_dec(&mock));
    TEST_ASSERT_FALSE(velo_ref_dec(&mock));
    ASSERT_REF_COUNT(1, &mock);
}

void
test_ref_dec_null_is_safe(void)
{
    /* NULL is a no-op AND "not the last reference" — a true here would send a
     * caller off to free memory that does not exist. */
    TEST_ASSERT_FALSE(velo_ref_dec(NULL));
}

void
test_ref_dec_to_zero_hands_memory_to_the_caller(void)
{
    /* THE CONTRACT FLIP, pinned in-binary: dec-to-zero FREES NOTHING — it
     * returns true and the caller owns the memory exclusively. The payload
     * read AFTER the final dec is the teeth: under the old
     * free-inside-ref.c behaviour it is a use-after-free, which ASan turns
     * into a hard failure (and the typed release paths this enables —
     * velo_task_release — could never exist, since ref.c cannot know about a
     * mailbox ring or task storage). */
    typedef struct {
        velo_ref_t refc;
        uint64_t payload;
    } host_t;
    host_t *obj = malloc(sizeof(host_t));
    TEST_ASSERT_NOT_NULL(obj);
    obj->payload = 0xDEADBEEF;
    atomic_store(&obj->refc.refcount, 1);
    TEST_ASSERT_TRUE(velo_ref_dec(&obj->refc));
    TEST_ASSERT_EQUAL_UINT64(0xDEADBEEF, obj->payload);
    free(obj); /* the caller's job now */
}

/* ========================================================================== */
/* Concurrent safety                                                          */
/* ========================================================================== */

#define CONCURRENT_ITERS 100000
static velo_ref_t g_shared_ref;

static void *
inc_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < CONCURRENT_ITERS; i++) {
        velo_ref_inc(&g_shared_ref);
    }
    return NULL;
}

void
test_ref_concurrent_increments_are_atomic(void)
{
    atomic_store(&g_shared_ref.refcount, 0);
    velo_thread_t t1, t2;
    velo_thread_spawn(&t1, inc_worker, NULL);
    velo_thread_spawn(&t2, inc_worker, NULL);
    velo_thread_join(&t1);
    velo_thread_join(&t2);
    ASSERT_REF_COUNT(2 * CONCURRENT_ITERS, &g_shared_ref);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

/* velo_ref_count: the read-only snapshot accessor. Its production use is the
 * scheduler's park assert ("a parked task must be held by something other than
 * the ready queue"), which cannot be pinned by a PASSING test — it aborts — so
 * the assert's evidence is a teeth-check and the accessor's evidence is here.
 */
void
test_ref_count_tracks_inc_and_dec(void)
{
    /* Initialised by designated initialiser, as this file's other cases do. */
    velo_ref_t ref = {.refcount = 1};
    TEST_ASSERT_EQUAL_UINT32(1, velo_ref_count(&ref));
    velo_ref_inc(&ref);
    TEST_ASSERT_EQUAL_UINT32(2, velo_ref_count(&ref));
    velo_ref_inc(&ref);
    TEST_ASSERT_EQUAL_UINT32(3, velo_ref_count(&ref));
    TEST_ASSERT_FALSE(velo_ref_dec(&ref));
    TEST_ASSERT_EQUAL_UINT32(2, velo_ref_count(&ref));
    /* Left at 2 on purpose: dropping to 0 hands the memory to the caller (see
     * test_ref_dec_to_zero_hands_memory_to_the_caller); this one is on the
     * stack, and a stack ref's "last reference" is the enclosing scope. */
}

/* NULL reads as 0 rather than faulting — the accessor family's convention, and
 * what lets a diagnostic print a count without a guard. */
void
test_ref_count_null_is_zero(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, velo_ref_count(NULL));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ref_inc);
    RUN_TEST(test_ref_dec);
    RUN_TEST(test_ref_inc_multiple);
    RUN_TEST(test_ref_dec_does_not_free_above_one);
    RUN_TEST(test_ref_dec_null_is_safe);
    RUN_TEST(test_ref_dec_to_zero_hands_memory_to_the_caller);
    RUN_TEST(test_ref_concurrent_increments_are_atomic);
    RUN_TEST(test_ref_count_tracks_inc_and_dec);
    RUN_TEST(test_ref_count_null_is_zero);
    return UNITY_END();
}
