/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_thread.c
 * @brief Unit tests for the portable OS-thread abstraction.
 *
 * Covers the spawn/join round-trip, NULL-argument rejection, that
 * velo_thread_sleep_ns actually waits (a request never collapses into an
 * instant return), and that a sub-millisecond nap stays sub-millisecond on
 * every platform (gitea #477: Windows used to round it up to Sleep(1)).
 */

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/core/thread.h"

#include "test_helpers.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Thread body: publish a known value into the atomic pointed to by arg. */
static void *
set_flag(void *arg)
{
    atomic_store((atomic_int *)arg, 42);
    return NULL;
}

void
test_spawn_join_runs_the_thread(void)
{
    atomic_int flag = 0;
    velo_thread_t thread;

    TEST_ASSERT_EQUAL_INT(0,
                          velo_thread_spawn(&thread, set_flag, (void *)&flag));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&thread));
    /* join() synchronizes-with the thread exit, so the store is visible here.
     */
    TEST_ASSERT_EQUAL_INT(42, atomic_load(&flag));
}

/* Dirties @p left bytes of stack, a page a frame. */
static int
touch_stack(size_t left)
{
    volatile char page[4096];
    page[0] = 1;
    page[sizeof(page) - 1] = 1;
    if (left <= sizeof(page)) {
        return page[0];
    }
    return touch_stack(left - sizeof(page)) + page[sizeof(page) - 1] - 1;
}

/* More than any default stack in the tree: Linux's 8 MiB, the 16 MiB every
 * Windows executable is linked with. */
#define SIZED_THREAD_TOUCH_BYTES ((size_t)20 * 1024 * 1024)

static void *
touch_sized(void *arg)
{
    atomic_store((atomic_int *)arg, touch_stack(SIZED_THREAD_TOUCH_BYTES));
    return NULL;
}

void
test_spawn_sized_gives_the_stack_asked_for(void)
{
    atomic_int flag = 0;
    velo_thread_t thread;

    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn_sized(&thread, touch_sized, (void *)&flag,
                                   2 * SIZED_THREAD_TOUCH_BYTES));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&thread));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&flag));
}

void
test_spawn_sized_zero_takes_the_default(void)
{
    atomic_int flag = 0;
    velo_thread_t thread;

    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn_sized(&thread, set_flag, (void *)&flag, 0));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&thread));
    TEST_ASSERT_EQUAL_INT(42, atomic_load(&flag));
}

void
test_spawn_rejects_null_args(void)
{
    velo_thread_t thread;

    TEST_ASSERT_TRUE(velo_thread_spawn(NULL, set_flag, NULL) != 0);
    TEST_ASSERT_TRUE(velo_thread_spawn(&thread, NULL, NULL) != 0);
}

void
test_join_rejects_null(void)
{
    TEST_ASSERT_TRUE(velo_thread_join(NULL) != 0);
}

void
test_sleep_ns_waits_at_least_requested(void)
{
    /* velo_get_monotonic_time (test_helpers.h) is the cross-platform clock
     * wrapper (QPC on Windows, clock_gettime on POSIX) — so this timed bound
     * runs on MSVC too, not just POSIX/MinGW. */
    double start = velo_get_monotonic_time();
    velo_thread_sleep_ns(5000000); /* 5 ms */
    double end = velo_get_monotonic_time();

    /* Loose lower bound: the point is that a sub-second nap did not return
     * instantly (which would mean it collapsed to a 0 ms busy-spin). */
    TEST_ASSERT_TRUE((end - start) >= 0.001); /* >= 1 ms */
}

static int
cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

void
test_sleep_ns_sub_ms_nap_stays_sub_ms(void)
{
    /* gitea #477: the engine's work-stealing backoff naps 10 us between
     * steal sweeps. Windows' Sleep() takes whole milliseconds, so the nap
     * used to round up to Sleep(1) (>= 1 ms, ~15.6 ms at the default tick)
     * and every cross-core park/wake paid it: cores_chan_race under wine took
     * 17 s against 0.2 s on Linux. The seam now waits a short nap out on the
     * performance counter (thread.c). The THIRD-FASTEST of 31 naps is judged,
     * not the median and not the sum: a loaded box (wine at load took a median
     * of 2 ms) preempts most naps, but the old rounding holds the naps at
     * ~1 ms (under wine with thread.c reverted: median 1060 us), so a few
     * early Sleep() returns cannot pass three of them under 0.75 ms. A loaded
     * box need only grant three unpreempted naps out of 31. */
    enum { NAPS = 31 };
    double took[NAPS];
    for (int i = 0; i < NAPS; i++) {
        double start = velo_get_monotonic_time();
        velo_thread_sleep_ns(10000); /* 10 us, the engine's backoff nap */
        took[i] = velo_get_monotonic_time() - start;
    }
    qsort(took, NAPS, sizeof(took[0]), cmp_double);
    char msg[96];
    (void)snprintf(msg, sizeof(msg), "third-fastest 10 us nap took %.1f us",
                   took[2] * 1e6);
    TEST_ASSERT_TRUE_MESSAGE(took[2] < 0.00075, msg);
    /* ...and the shortest still waited (half the request: clock slack). */
    TEST_ASSERT_TRUE(took[0] >= 0.000005);
}

/* Thread body: nap on a spawned thread, then publish. Both arms: the short
 * spin and the timer one (on Windows this creates the thread's cached timer,
 * which the spawn trampoline closes on exit). */
static void *
nap_then_set_flag(void *arg)
{
    velo_thread_sleep_ns(10000);
    velo_thread_sleep_ns(500000);
    atomic_store((atomic_int *)arg, 7);
    return NULL;
}

void
test_sleep_ns_on_a_spawned_thread(void)
{
    atomic_int flag = 0;
    velo_thread_t thread;

    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&thread, nap_then_set_flag, (void *)&flag));
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&thread));
    TEST_ASSERT_EQUAL_INT(7, atomic_load(&flag));
}

void
test_yield_does_not_crash(void)
{
    velo_thread_yield();
    TEST_PASS();
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_spawn_join_runs_the_thread);
    RUN_TEST(test_spawn_sized_gives_the_stack_asked_for);
    RUN_TEST(test_spawn_sized_zero_takes_the_default);
    RUN_TEST(test_spawn_rejects_null_args);
    RUN_TEST(test_join_rejects_null);
    RUN_TEST(test_sleep_ns_waits_at_least_requested);
    RUN_TEST(test_sleep_ns_sub_ms_nap_stays_sub_ms);
    RUN_TEST(test_sleep_ns_on_a_spawned_thread);
    RUN_TEST(test_yield_does_not_crash);

    return UNITY_END();
}
