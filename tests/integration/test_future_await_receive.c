/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_future_await_receive.c
 * @brief Integration test: the future-OR-message park,
 *        velo_future_await_receive (what a `select` with a recv arm parks on).
 *
 * The park sits in up to THREE places at once: the future-waiter registry
 * (an entry marked as a receive park, counted in future_receive_waiters), the
 * timer heap (when bounded) and the mailbox-parked list (BLOCKED_RECEIVE).
 * Every wake source must take the task out of ALL of them and keep the count
 * exact, or a later resolve re-queues a task that is already running. One
 * case per source (a message, the resolve, the timer, TERMINATE, teardown),
 * the ps report (one row), an already-resolved future and the light-task
 * degradation. Dispatched for real (velo_scheduler_as_coroutine_run): the
 * mailbox-parked link happens in the dispatch loop's BLOCKED_RECEIVE arm.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/future.h"
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/utils/task_list.h"

#include "unity.h"

static velo_future_t *g_future;
static uint32_t g_timeout_ms;
static velo_task_status_t g_park_status;
/* The scheduler of the case running, so tearDown can still free it after a
 * failed assertion jumped past the case's own teardown. */
static velo_scheduler_t *g_sched;

static velo_task_status_t
parker_run(velo_task_header_t *self)
{
    g_park_status = velo_future_await_receive(self, g_future, g_timeout_ms);
    return g_park_status;
}

typedef struct {
    velo_scheduler_t *sched;
    velo_messaging_task_header_t *task; /* the runtime owns it after park */
    int id;
} fixture_t;

/* Build a scheduler bound to this thread and dispatch a MESSAGING task into
 * the park. The creation reference is handed to the runtime, as a spawned
 * task's would be, so teardown's releases are what free it. */
static void
fixture_park(fixture_t *f, uint32_t timeout_ms)
{
    velo_scheduler_reset_ids();
    g_future = velo_future_create();
    TEST_ASSERT_NOT_NULL(g_future);
    g_timeout_ms = timeout_ms;
    f->sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(f->sched);
    g_sched = f->sched;
    velo_worker_attach(f->sched);

    f->task = calloc(1, sizeof(*f->task));
    TEST_ASSERT_NOT_NULL(f->task);
    velo_messaging_task_header_init(f->task, 'r', parker_run);
    f->id = velo_task_registration_acquire(&f->task->base);
    TEST_ASSERT_TRUE(f->id > 0);
    f->task->base.task_id =
        VELO_TASK_MAKE_ID(f->id, (uint32_t)f->sched->header.task_id);
    f->task->base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(f->sched, &f->task->base);
    velo_task_release(&f->task->base);

    velo_scheduler_as_coroutine_run(&f->sched->header);

    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                                  g_park_status,
                                  "a messaging task must park BLOCKED_RECEIVE");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED_RECEIVE,
                          f->task->base.sched_state);
    TEST_ASSERT_EQUAL_INT(1, f->sched->future_waiter_count);
    TEST_ASSERT_EQUAL_INT(1, f->sched->future_receive_waiters);
    TEST_ASSERT_EQUAL_UINT32(
        1, (uint32_t)velo_task_list_count(&f->sched->mbox_parked));
}

/* Every wake leaves the same end state: READY, in NO park source, the count
 * back at zero. */
static void
assert_woken_cleanly(const fixture_t *f)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, f->task->base.sched_state);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, f->sched->future_waiter_count,
        "the future half of the park survived the wake");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, f->sched->future_receive_waiters,
                                  "future_receive_waiters drifted");
    TEST_ASSERT_EQUAL_INT(0, f->sched->timer_count);
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&f->sched->mbox_parked));
}

static void
fixture_teardown(fixture_t *f)
{
    velo_worker_detach(f->sched);
    velo_scheduler_destroy(f->sched);
    g_sched = NULL;
    velo_future_release(g_future);
    g_future = NULL;
}

void
setUp(void)
{
}

void
tearDown(void)
{
    if (g_sched != NULL) {
        fixture_t f = {.sched = g_sched};
        fixture_teardown(&f);
    }
    velo_future_release(g_future); /* NULL-safe: a case that failed early */
    g_future = NULL;
}

/* A MESSAGE wins: velo_task_wake_on_message must cancel the future waiter
 * (and the timer). Without the cancel the entry stays registered and the
 * later resolve re-queues a running task. */
static void
test_message_wake_cancels_the_future_and_timer(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    TEST_ASSERT_TRUE(velo_task_send(0, f.id, 0, "x", 1));
    assert_woken_cleanly(&f);
    int v = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill(g_future, &v, sizeof v));
    assert_woken_cleanly(&f);
    fixture_teardown(&f);
}

/* The RESOLVE wins: the wake cancels the timer and leaves BLOCKED_RECEIVE,
 * so a late message is a no-op wake. */
static void
test_resolve_cancels_the_timer_and_a_late_message_is_inert(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    int v = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill(g_future, &v, sizeof v));
    assert_woken_cleanly(&f);
    TEST_ASSERT_EQUAL_INT(0, f.task->base.timed_out);
    TEST_ASSERT_TRUE(velo_task_send(0, f.id, 0, "x", 1));
    assert_woken_cleanly(&f);
    fixture_teardown(&f);
}

/* The TIMER wins: the drain cancels the future waiter and sets timed_out. */
static void
test_timer_wake_cancels_the_future(void)
{
    fixture_t f = {0};
    fixture_park(&f, 1);
    velo_scheduler_timer_drain(f.sched, UINT64_MAX);
    assert_woken_cleanly(&f);
    TEST_ASSERT_EQUAL_INT(1, f.task->base.timed_out);
    fixture_teardown(&f);
}

/* TERMINATE while parked: the cancel set (velo_task_apply_signal) drops all
 * three halves. */
static void
test_terminate_cancels_every_half(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    TEST_ASSERT_TRUE(velo_task_signal(f.id, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_TERMINATING,
                          f.task->base.sched_state);
    TEST_ASSERT_EQUAL_INT(0, f.sched->future_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, f.sched->future_receive_waiters);
    TEST_ASSERT_EQUAL_INT(0, f.sched->timer_count);
    fixture_teardown(&f);
}

/* Teardown while PARKED in all three sources: the mailbox-parked list is
 * cleared before future_fini/timer_fini release (the last of which frees the
 * task); a misordering is a use-after-free ASan reports. */
static void
test_teardown_while_parked(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    TEST_ASSERT_EQUAL_INT(1, f.sched->timer_count);
    fixture_teardown(&f); /* frees the task; nothing may touch it after */
}

/* The ps report and the parked counts list the task ONCE, as MAILBOX: it is
 * on the mailbox list AND in the future registry. */
static void
test_report_lists_the_task_once(void)
{
    fixture_t f = {0};
    fixture_park(&f, 0);
    velo_task_report_t rows[8];
    size_t truncated = 0;
    size_t n = velo_scheduler_collect_report(f.sched, rows, 8, &truncated);
    TEST_ASSERT_EQUAL_size_t(1, n);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_REPORT_MAILBOX, rows[0].state);
    /* the deadlock census counts it once too, as a mailbox park */
    uint32_t mbox = 0;
    uint32_t fut = 0;
    velo_scheduler_parked_counts(f.sched, &mbox, &fut);
    TEST_ASSERT_EQUAL_UINT32(1, mbox);
    TEST_ASSERT_EQUAL_UINT32(0, fut);
    fixture_teardown(&f);
}

/* An already-resolved future parks nowhere: the task is re-queued at once. */
static void
test_resolved_future_requeues_at_once(void)
{
    velo_scheduler_reset_ids();
    g_future = velo_future_create();
    TEST_ASSERT_NOT_NULL(g_future);
    int v = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill(g_future, &v, sizeof v));
    g_timeout_ms = 60000;
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    g_sched = sched;
    velo_worker_attach(sched);
    velo_messaging_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_messaging_task_header_init(task, 'r', parker_run);
    TEST_ASSERT_EQUAL_INT(
        VELO_TASK_STATUS_BLOCKED,
        velo_future_await_receive(&task->base, g_future, g_timeout_ms));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, task->base.sched_state);
    TEST_ASSERT_EQUAL_INT(0, sched->future_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, sched->timer_count);
    velo_task_release(&task->base);
    fixture_t f = {.sched = sched};
    fixture_teardown(&f);
}

/* A LIGHT task has no mailbox: the park degrades to the plain future wait:
 * no receive mark, no count, BLOCKED. */
static void
test_light_task_degrades_to_a_plain_future_wait(void)
{
    velo_scheduler_reset_ids();
    g_future = velo_future_create();
    TEST_ASSERT_NOT_NULL(g_future);
    g_timeout_ms = 0;
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    g_sched = sched;
    velo_worker_attach(sched);
    velo_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(task, 'l', parker_run);
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, task);
    velo_task_release(task);
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED, g_park_status);
    TEST_ASSERT_EQUAL_INT(1, sched->future_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, sched->future_receive_waiters);
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&sched->mbox_parked));
    fixture_t f = {.sched = sched};
    fixture_teardown(&f);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_message_wake_cancels_the_future_and_timer);
    RUN_TEST(test_resolve_cancels_the_timer_and_a_late_message_is_inert);
    RUN_TEST(test_timer_wake_cancels_the_future);
    RUN_TEST(test_terminate_cancels_every_half);
    RUN_TEST(test_teardown_while_parked);
    RUN_TEST(test_report_lists_the_task_once);
    RUN_TEST(test_resolved_future_requeues_at_once);
    RUN_TEST(test_light_task_degrades_to_a_plain_future_wait);
    return UNITY_END();
}
