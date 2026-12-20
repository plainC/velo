/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_periodic.c
 * @brief Integration tests for the periodic-task helper (#15 Phase 3).
 *
 * Drives a single owner scheduler directly (queue, run a slice to arm, then
 * fire the timer) so the tick loop is exercised deterministically without real
 * sleeping: a periodic task ticks until its callback returns false, and
 * terminating one cancels its pending timer (no tick runs).
 */

#include <stdint.h>

#include "velo/periodic.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

#define FAR_FUTURE_NS (10ull * 1000ull * 1000ull * 1000ull) /* 10 s */

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* Fire whatever timer is pending and run the next slice. */
static void
advance(velo_scheduler_t *owner)
{
    velo_scheduler_timer_drain(owner, velo_clock_now_ns() + FAR_FUTURE_NS);
    velo_scheduler_as_coroutine_run(&owner->header);
}

/* ========================================================================== */
/* A counter callback that stops after a fixed number of ticks                */
/* ========================================================================== */

typedef struct {
    int count;
    int stop_after;
} counter_ctx_t;

static bool
counter_tick(velo_periodic_t *self)
{
    counter_ctx_t *ctx = (counter_ctx_t *)self->user_data;
    ctx->count++;
    return ctx->count < ctx->stop_after; /* false once we hit the target */
}

void
test_periodic_ticks_then_stops(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    counter_ctx_t ctx = {.count = 0, .stop_after = 3};
    velo_periodic_t ticker;
    velo_periodic_init(&ticker, 20, counter_tick, &ctx);
    velo_scheduler_queue_task(owner, &ticker.header); /* queue while INIT */

    /* First slice arms the timer (no tick yet). */
    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));
    TEST_ASSERT_EQUAL_INT(0, ctx.count);

    /* Each fired deadline runs exactly one tick and re-arms — until the third
     * tick's callback returns false, completing the task. */
    advance(owner); /* tick 1 */
    TEST_ASSERT_EQUAL_INT(1, ctx.count);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    advance(owner); /* tick 2 */
    TEST_ASSERT_EQUAL_INT(2, ctx.count);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    advance(owner); /* tick 3 -> stop */
    TEST_ASSERT_EQUAL_INT(3, ctx.count);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner)); /* no re-arm */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ticker.header.sched_state);

    velo_scheduler_destroy(owner);
}

/* ========================================================================== */
/* Terminating a periodic task cancels its pending timer (no tick runs)       */
/* ========================================================================== */

static bool
never_tick(velo_periodic_t *self)
{
    counter_ctx_t *ctx = (counter_ctx_t *)self->user_data;
    ctx->count++;
    return true;
}

void
test_periodic_terminate_cancels_timer(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    counter_ctx_t ctx = {.count = 0, .stop_after = 0};
    velo_periodic_t ticker;
    velo_periodic_init(&ticker, 50, never_tick, &ctx);
    int id = velo_task_register(&ticker.header);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(owner, &ticker.header);

    velo_scheduler_as_coroutine_run(&owner->header); /* arms the timer */
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* Terminate: the parked sleep timer must be cancelled, and the next slice
     * runs the terminate path rather than a tick. */
    TEST_ASSERT_TRUE(velo_task_signal(id, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_EQUAL_INT(0, ctx.count); /* never ticked */
    /* The task ran its terminate path and left the ready queue (the scheduler
     * dispatched the SUCCESS return); nothing is pending. */
    TEST_ASSERT_FALSE(velo_scheduler_has_tasks(owner));
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_task_unregister(id);
    velo_scheduler_destroy(owner);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_periodic_ticks_then_stops);
    RUN_TEST(test_periodic_terminate_cancels_timer);
    return UNITY_END();
}
