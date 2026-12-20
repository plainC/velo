/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_coop_tick.c
 * @brief The cooperative-loop yield rule (velo/lang/coop_tick.h) on an
 *        injected clock: the tick ceiling, the time budget, the stride that
 *        doubles under the check interval and halves over it, and a state
 *        that starts again in a new slice.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/lang/coop_tick.h"

#include "unity.h"

#define SLICE 1000000000ull /* an arbitrary slice start, ns */
#define US 1000ull
#define MS 1000000ull

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Back-edges, each taking @p per_ns, until the rule says yield; the clock
 * advances from @p *now. */
static int64_t
run_until_yield(velo_coop_tick_t *s, uint64_t slice, uint64_t *now,
                uint64_t per_ns, int64_t cap)
{
    for (int64_t n = 1; n <= cap; n++) {
        *now += per_ns;
        if (--s->left <= 0 && velo_coop_tick_check(s, slice, *now)) {
            return n;
        }
    }
    return -1;
}

/* A cheap body yields at exactly the tick ceiling, reading the clock about
 * log2(ceiling) times. */
static void
test_cheap_body_yields_at_the_tick_ceiling(void)
{
    velo_coop_tick_t s = VELO_COOP_TICK_INIT;
    uint64_t now = SLICE;
    int64_t checks = 0;
    int64_t n = 0;
    for (n = 1; n <= (int64_t)10 * VELO_CONFIG_COOP_TICKS; n++) {
        now += 10; /* 10 ns a back-edge */
        if (--s.left <= 0) {
            checks++;
            if (velo_coop_tick_check(&s, SLICE, now)) {
                break;
            }
        }
    }
    TEST_ASSERT_EQUAL_INT64(VELO_CONFIG_COOP_TICKS, n);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(12, checks);
}

/* A heavy body (3 ms a back-edge) is checked at every back-edge and yields
 * once the slice has run the time budget. */
static void
test_heavy_body_yields_on_time(void)
{
    velo_coop_tick_t s = VELO_COOP_TICK_INIT;
    uint64_t now = SLICE;
    int64_t n = run_until_yield(&s, SLICE, &now, 3 * MS, 1000);
    TEST_ASSERT_EQUAL_INT64(4, n); /* 12 ms >= the 10 ms budget */
    TEST_ASSERT_TRUE(now - SLICE >= VELO_CONFIG_COOP_BUDGET_NS);
}

/* The stride doubles while a stride takes under half the check interval and
 * halves while it takes over twice it. */
static void
test_stride_adapts_to_the_body(void)
{
    velo_coop_tick_t s = VELO_COOP_TICK_INIT;
    uint64_t now = SLICE;
    /* 100 us a back-edge: 1, 2, 4 back-edges are each under 0.5 ms */
    for (int i = 0; i < 3; i++) {
        int64_t stride = s.left;
        now += (uint64_t)stride * 100 * US;
        s.left = 0;
        TEST_ASSERT_FALSE(velo_coop_tick_check(&s, SLICE, now));
        TEST_ASSERT_EQUAL_INT64(stride * 2, s.left);
    }
    /* 8 back-edges now take 0.8 ms: between the bounds, kept */
    now += (uint64_t)s.left * 100 * US;
    s.left = 0;
    TEST_ASSERT_FALSE(velo_coop_tick_check(&s, SLICE, now));
    TEST_ASSERT_EQUAL_INT64(8, s.left);
    /* the body turns heavy: 8 back-edges take 4 ms, so the stride halves */
    now += 4 * MS;
    s.left = 0;
    TEST_ASSERT_FALSE(velo_coop_tick_check(&s, SLICE, now));
    TEST_ASSERT_EQUAL_INT64(4, s.left);
}

/* A state checked in a later slice starts again: its ticks and its clock are
 * that slice's, so the earlier slice's time does not make it yield. */
static void
test_a_new_slice_starts_the_state_again(void)
{
    velo_coop_tick_t s = VELO_COOP_TICK_INIT;
    uint64_t now = SLICE;
    (void)run_until_yield(&s, SLICE, &now, 3 * MS, 2); /* 6 ms, no yield */
    uint64_t slice2 = now + 50 * MS;
    now = slice2 + 1 * MS;
    s.left = 0;
    TEST_ASSERT_FALSE(velo_coop_tick_check(&s, slice2, now));
    TEST_ASSERT_EQUAL_UINT64(slice2, s.t0_ns);
}

/* Off a scheduler (slice start 0) the first check starts the clock. */
static void
test_off_a_scheduler_the_first_check_starts_the_clock(void)
{
    velo_coop_tick_t s = VELO_COOP_TICK_INIT;
    uint64_t now = 5 * SLICE;
    int64_t n = run_until_yield(&s, 0, &now, 3 * MS, 1000);
    TEST_ASSERT_EQUAL_INT64(5, n); /* the clock starts at the first check */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cheap_body_yields_at_the_tick_ceiling);
    RUN_TEST(test_heavy_body_yields_on_time);
    RUN_TEST(test_stride_adapts_to_the_body);
    RUN_TEST(test_a_new_slice_starts_the_state_again);
    RUN_TEST(test_off_a_scheduler_the_first_check_starts_the_clock);
    return UNITY_END();
}
