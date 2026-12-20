/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_extern_pool.c
 * @brief Unit tests for the dedicated-scheduler free pool (scheduler-scale
 *        S4): LIFO order, exhaustion as -1 (never a fallback), the
 *        release guards (foreign id, double release), and the init/fini
 *        lifecycle the boot drives.
 */

#include "velo/extern_pool.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
    velo_extern_pool_fini(); /* idempotent; leaves each case clean */
}

/* The S7a dispatch primitive's REFUSAL arms (the load-bearing comment
 * in extern_pool.c — "every fallible step is behind us: mark, post, let
 * go" — means a FAILED dispatch marks NOTHING and strands NOTHING; the
 * review found exactly that claim unpinned). The success arm needs a
 * live scheduler thread and lives in the integration/system tiers. */
static void
nrt_probe_fn(void *arg)
{
    (void)arg;
}

void
test_dispatch_noreturn_refusals_mark_nothing(void)
{
    /* NULL fn refuses outright. */
    TEST_ASSERT_FALSE(velo_extern_pool_dispatch_noreturn(NULL, NULL, "x"));

    /* Uninitialised pool: refused, nothing marked. */
    TEST_ASSERT_FALSE(
        velo_extern_pool_dispatch_noreturn(nrt_probe_fn, NULL, "x"));

    /* An EMPTY initialised pool: refused, nothing marked, and the id
     * space untouched — an id later added must still be acquirable and
     * unmarked. */
    TEST_ASSERT_TRUE(velo_extern_pool_init(3, 0));
    TEST_ASSERT_FALSE(
        velo_extern_pool_dispatch_noreturn(nrt_probe_fn, NULL, "x"));
    velo_extern_pool_fini();

    /* A pool with an id but NO registered scheduler behind it (the unit
     * world registers none): the dispatch refuses at the registry probe
     * AND the acquired id is RELEASED back — still acquirable, still
     * not marked noreturn. This is the strand-nothing claim's teeth. */
    TEST_ASSERT_TRUE(velo_extern_pool_init(3, 1));
    TEST_ASSERT_FALSE(
        velo_extern_pool_dispatch_noreturn(nrt_probe_fn, NULL, "x"));
    TEST_ASSERT_EQUAL_UINT32(1, velo_extern_pool_idle_count());
    TEST_ASSERT_FALSE(velo_extern_pool_id_noreturn(3));
    TEST_ASSERT_EQUAL_INT(3, velo_extern_pool_acquire());
    velo_extern_pool_release(3);
}

/* Uninitialised pool: every acquire refuses, release is a no-op. */
void
test_uninitialised_pool_refuses(void)
{
    TEST_ASSERT_EQUAL_INT(-1, velo_extern_pool_acquire());
    velo_extern_pool_release(7); /* must not crash */
    TEST_ASSERT_EQUAL_UINT32(0, velo_extern_pool_idle_count());
}

/* An empty pool (--extern-schedulers unset) initialises and refuses. */
void
test_empty_pool_initialises_and_refuses(void)
{
    TEST_ASSERT_TRUE(velo_extern_pool_init(4, 0));
    TEST_ASSERT_EQUAL_UINT32(0, velo_extern_pool_idle_count());
    TEST_ASSERT_EQUAL_INT(-1, velo_extern_pool_acquire());
}

/* LIFO with the LOWEST dedicated id on top, exhaustion returns -1. */
void
test_acquire_is_lifo_lowest_first_and_exhausts(void)
{
    TEST_ASSERT_TRUE(velo_extern_pool_init(4, 3)); /* ids 4,5,6 */
    TEST_ASSERT_EQUAL_UINT32(3, velo_extern_pool_idle_count());
    TEST_ASSERT_EQUAL_INT(4, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(5, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(6, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(-1, velo_extern_pool_acquire()); /* exhausted */
    TEST_ASSERT_EQUAL_UINT32(0, velo_extern_pool_idle_count());

    /* Release out of acquisition order: the LAST returned is the next
     * acquired (the LIFO keeps the hottest scheduler first). */
    velo_extern_pool_release(4);
    velo_extern_pool_release(6);
    TEST_ASSERT_EQUAL_UINT32(2, velo_extern_pool_idle_count());
    TEST_ASSERT_EQUAL_INT(6, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(4, velo_extern_pool_acquire());
}

/* A foreign id and a double release must both be ignored — either would
 * put a duplicate on the stack and hand ONE dedicated scheduler to TWO
 * acquirers, the collision the pool exists to prevent. */
void
test_release_guards_foreign_and_double(void)
{
    TEST_ASSERT_TRUE(velo_extern_pool_init(4, 2)); /* ids 4,5 */
    velo_extern_pool_release(3);                   /* below the range */
    velo_extern_pool_release(6);                   /* above the range */
    velo_extern_pool_release(4); /* already idle: double release */
    TEST_ASSERT_EQUAL_UINT32(2, velo_extern_pool_idle_count());

    TEST_ASSERT_EQUAL_INT(4, velo_extern_pool_acquire());
    velo_extern_pool_release(4);
    velo_extern_pool_release(4); /* double release of a real acquisition */
    TEST_ASSERT_EQUAL_UINT32(2, velo_extern_pool_idle_count());
    TEST_ASSERT_EQUAL_INT(4, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(5, velo_extern_pool_acquire());
    TEST_ASSERT_EQUAL_INT(-1, velo_extern_pool_acquire());
}

/* Second init refuses while live; fini allows a fresh one. */
void
test_reinit_refused_until_fini(void)
{
    TEST_ASSERT_TRUE(velo_extern_pool_init(2, 1));
    TEST_ASSERT_FALSE(velo_extern_pool_init(8, 4));
    TEST_ASSERT_EQUAL_INT(2, velo_extern_pool_acquire());
    velo_extern_pool_fini();
    TEST_ASSERT_TRUE(velo_extern_pool_init(8, 1));
    TEST_ASSERT_EQUAL_INT(8, velo_extern_pool_acquire());
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_uninitialised_pool_refuses);
    RUN_TEST(test_dispatch_noreturn_refusals_mark_nothing);
    RUN_TEST(test_empty_pool_initialises_and_refuses);
    RUN_TEST(test_acquire_is_lifo_lowest_first_and_exhausts);
    RUN_TEST(test_release_guards_foreign_and_double);
    RUN_TEST(test_reinit_refused_until_fini);
    return UNITY_END();
}
