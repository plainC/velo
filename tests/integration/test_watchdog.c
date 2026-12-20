/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_watchdog.c
 * @brief Integration tests for the cooperative slice-overrun watchdog
 * (#16 Phase 3).
 *
 * The scheduler flags a task whose slice (one run_fn call) runs longer than
 * VELO_CONFIG_SLICE_BUDGET_NS: it bumps the task's saturating `overruns`
 * counter and logs a warning. Detection only — the runtime cannot preempt the
 * task. The overrunning test deliberately sleeps past the (default 50 ms)
 * budget in a single slice; a well-behaved task accrues no overruns.
 */

#include "velo/config.h"
#include "velo/core/thread.h"
#include "velo/extern_pool.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

typedef struct {
    velo_task_header_t header;
    uint64_t slice_ns; /* wall time to burn in the single slice */
} hog_t;

static velo_task_status_t
hog_run(velo_task_header_t *self)
{
    hog_t *t = VELO_CONTAINER_OF(self, hog_t, header);
    velo_thread_sleep_ns(t->slice_ns);
    return VELO_TASK_STATUS_SUCCESS;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* A slice that runs past the budget is flagged with an overrun. */
void
test_overrun_is_flagged(void)
{
    /* Skip if the watchdog is compiled out. */
    if (VELO_CONFIG_SLICE_BUDGET_NS == 0) {
        TEST_IGNORE_MESSAGE(
            "watchdog disabled (VELO_CONFIG_SLICE_BUDGET_NS=0)");
    }

    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    hog_t t;
    velo_task_header_init(&t.header, 1, hog_run);
    /* Comfortably over the budget so timing jitter cannot mask the overrun. */
    t.slice_ns = VELO_CONFIG_SLICE_BUDGET_NS + 20000000ull; /* +20 ms */
    TEST_ASSERT_EQUAL_UINT32(0, t.header.overruns);

    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_UINT32(1, t.header.overruns);

    velo_scheduler_destroy(s);
}

/* The overrun count SATURATES at its ceiling; it must not wrap.
 *
 * The field is 3 bits (Q1b slice 2 narrowed it 6 -> 3 to fund the header's
 * immutable-unit split). Nothing pinned saturation before, and that was not
 * academic: the narrowing shipped with the writer still comparing against the
 * OLD 63, so `7 < 63` was always true and the 8th overrun wrapped to 0 — with
 * the whole 122-case suite green. Two documented contracts were broken by it
 * (ps/proc reporting a count that resets every 8, and the power-of-two log
 * throttle re-arming at 0/1/2/4 forever instead of decaying).
 *
 * Starts AT the ceiling rather than looping 8 slices: one over-budget slice is
 * enough to show the difference between saturating and wrapping, and costs one
 * 20 ms slice instead of eight. */
void
test_overrun_saturates(void)
{
    if (VELO_CONFIG_SLICE_BUDGET_NS == 0) {
        TEST_IGNORE_MESSAGE(
            "watchdog disabled (VELO_CONFIG_SLICE_BUDGET_NS=0)");
    }

    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    hog_t t;
    velo_task_header_init(&t.header, 1, hog_run);
    t.slice_ns = VELO_CONFIG_SLICE_BUDGET_NS + 20000000ull; /* +20 ms */
    t.header.overruns = VELO_TASK_OVERRUNS_MAX;             /* already capped */

    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_OVERRUNS_MAX, t.header.overruns);

    velo_scheduler_destroy(s);
}

/* A task that returns promptly is never flagged. */
void
test_fast_task_not_flagged(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    hog_t t;
    velo_task_header_init(&t.header, 1, hog_run);
    t.slice_ns = 0; /* returns immediately */

    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_UINT32(0, t.header.overruns);

    velo_scheduler_destroy(s);
}

/* R4: a DEDICATED scheduler (in the extern tier's id range) is exempt —
 * the budget does not apply where blocking is the declared purpose — and
 * the id range must be EXACT: the neighbouring id still counts. The two
 * halves discriminate an inverted conjunct (everything silenced) AND an
 * off-by-one in the range test (review: the other cases run with the
 * pool uninitialised, so neither bug is visible to them).
 * velo_extern_pool_fini() must run before the case returns — the pool is
 * process-global static state shared with any later case. */
void
test_dedicated_scheduler_exempt(void)
{
    if (VELO_CONFIG_SLICE_BUDGET_NS == 0) {
        TEST_IGNORE_MESSAGE(
            "watchdog disabled (VELO_CONFIG_SLICE_BUDGET_NS=0)");
    }

    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    /* Scheduler 0 IS dedicated: the overrun is suppressed. */
    TEST_ASSERT_TRUE(velo_extern_pool_init(0, 1));
    hog_t t;
    velo_task_header_init(&t.header, 1, hog_run);
    t.slice_ns = VELO_CONFIG_SLICE_BUDGET_NS + 20000000ull; /* +20 ms */
    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);
    TEST_ASSERT_EQUAL_UINT32(0, t.header.overruns);
    velo_extern_pool_fini();

    /* Scheduler 0 is NOT dedicated (range starts at 1): it still counts. */
    TEST_ASSERT_TRUE(velo_extern_pool_init(1, 1));
    velo_task_header_init(&t.header, 1, hog_run);
    t.slice_ns = VELO_CONFIG_SLICE_BUDGET_NS + 20000000ull;
    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);
    TEST_ASSERT_EQUAL_UINT32(1, t.header.overruns);
    velo_extern_pool_fini();

    velo_scheduler_destroy(s);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_overrun_is_flagged);
    RUN_TEST(test_fast_task_not_flagged);
    /* LAST (review): a Unity assert longjmps past velo_scheduler_destroy,
     * and the next velo_scheduler_create then trips the g_velo_schedulers[]
     * assert and aborts before the failing line is flushed. */
    RUN_TEST(test_overrun_saturates);
    RUN_TEST(test_dedicated_scheduler_exempt);
    return UNITY_END();
}
