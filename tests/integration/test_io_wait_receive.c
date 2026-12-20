/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_io_wait_receive.c
 * @brief Integration test: the fd-OR-message park, velo__io_wait_receive
 *        (gitea #461 — what a `select` with a `readable` arm parks on).
 *
 * The park sits in up to THREE places at once: the IO registry (an entry
 * marked as a receive park, counted in io_receive_waiters), the timer heap
 * (when bounded) and the scheduler's mailbox-parked list (BLOCKED_RECEIVE).
 * Every wake source must take the task out of ALL of them, and the counter
 * must stay exact, or a later fd readiness re-queues a task that is already
 * running (measured: the queue_task park-list assert). One case per source —
 * a message, the fd, the timer, TERMINATE, teardown — plus the ps report
 * (one row, not two) and the light-task degradation.
 *
 * DISPATCHED FOR REAL (velo_scheduler_as_coroutine_run), not by calling the
 * run_fn: the mailbox-parked link happens in the dispatch loop's
 * BLOCKED_RECEIVE arm, so a hand-called run_fn would pin a task that is not
 * on the list (test_parked_task_teardown.c's receive-timeout case says the
 * same). No engine, no threads.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/ref.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"
#include "velo/utils/task_list.h"

#include "unity.h"

static int g_fds[2] = {-1, -1};
static uint32_t g_timeout_ms;
static velo_task_status_t g_park_status;

static velo_task_status_t
parker_run(velo_task_header_t *self)
{
    g_park_status =
        velo__io_wait_receive(self, g_fds[0], VELO_IO_READ, g_timeout_ms);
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
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(g_fds));
    g_timeout_ms = timeout_ms;
    f->sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(f->sched);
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
    TEST_ASSERT_EQUAL_INT(1, f->sched->io_waiter_count);
    TEST_ASSERT_EQUAL_INT(1, f->sched->io_receive_waiters);
    TEST_ASSERT_EQUAL_UINT32(
        1, (uint32_t)velo_task_list_count(&f->sched->mbox_parked));
}

/* Every wake leaves the same end state: READY, on a ready band, in NO park
 * source, the counter back at zero. */
static void
assert_woken_cleanly(const fixture_t *f)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_READY, f->task->base.sched_state);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, f->sched->io_waiter_count,
                                  "the fd half of the park survived the wake");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, f->sched->io_receive_waiters,
                                  "io_receive_waiters drifted");
    TEST_ASSERT_EQUAL_INT(0, f->sched->timer_count);
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&f->sched->mbox_parked));
}

static void
fixture_teardown(fixture_t *f)
{
    velo_worker_detach(f->sched);
    velo_scheduler_destroy(f->sched);
    velo_ipc_close(g_fds[0]);
    velo_ipc_close(g_fds[1]);
    g_fds[0] = -1;
    g_fds[1] = -1;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A MESSAGE wins: velo_task_wake_on_message must cancel the fd waiter (and
 * the timer). Without the cancel the fd entry stays registered and its later
 * readiness re-queues a running task. */
static void
test_message_wake_cancels_the_fd_and_timer(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    TEST_ASSERT_TRUE(velo_task_send(0, f.id, 0, "x", 1));
    assert_woken_cleanly(&f);
    /* The fd turning readable now must wake nobody. */
    char b = 1;
    uint32_t put = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(g_fds[1], &b, 1, &put));
    TEST_ASSERT_EQUAL_INT(0, velo_scheduler_io_poll(f.sched, 0));
    fixture_teardown(&f);
}

/* The FD wins: the poll cancels the timer and leaves BLOCKED_RECEIVE, so a
 * late message is a no-op wake. */
static void
test_fd_wake_cancels_the_timer_and_a_late_message_is_inert(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    char b = 1;
    uint32_t put = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(g_fds[1], &b, 1, &put));
    TEST_ASSERT_EQUAL_INT(1, velo_scheduler_io_poll(f.sched, 1000));
    assert_woken_cleanly(&f);
    TEST_ASSERT_TRUE(velo_task_send(0, f.id, 0, "x", 1));
    assert_woken_cleanly(&f);
    fixture_teardown(&f);
}

/* The TIMER wins: the drain cancels the fd waiter. */
static void
test_timer_wake_cancels_the_fd(void)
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
    TEST_ASSERT_EQUAL_INT(0, f.sched->io_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, f.sched->io_receive_waiters);
    TEST_ASSERT_EQUAL_INT(0, f.sched->timer_count);
    fixture_teardown(&f);
}

/* Teardown while PARKED in all three sources: the mailbox-parked list is
 * cleared before io_fini/timer_fini release (the last of which frees the
 * task) — a misordering is a use-after-free ASan reports. */
static void
test_teardown_while_parked(void)
{
    fixture_t f = {0};
    fixture_park(&f, 60000);
    TEST_ASSERT_EQUAL_INT(1, f.sched->timer_count);
    fixture_teardown(&f); /* frees the task; nothing may touch it after */
}

/* The ps report lists the task ONCE, as MAILBOX — it is on the mailbox list
 * AND in the io registry. */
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
    fixture_teardown(&f);
}

/* A LIGHT task has no mailbox: the park degrades to the plain fd wait — no
 * receive mark, no count, BLOCKED. */
static void
test_light_task_degrades_to_a_plain_fd_wait(void)
{
    velo_scheduler_reset_ids();
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(g_fds));
    g_timeout_ms = 0;
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched);
    velo_task_header_t *task = calloc(1, sizeof(*task));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(task, 'l', parker_run);
    task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, task);
    velo_task_release(task);
    velo_scheduler_as_coroutine_run(&sched->header);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED, g_park_status);
    TEST_ASSERT_EQUAL_INT(1, sched->io_waiter_count);
    TEST_ASSERT_EQUAL_INT(0, sched->io_receive_waiters);
    TEST_ASSERT_EQUAL_UINT32(
        0, (uint32_t)velo_task_list_count(&sched->mbox_parked));
    fixture_t f = {.sched = sched};
    fixture_teardown(&f);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_message_wake_cancels_the_fd_and_timer);
    RUN_TEST(test_fd_wake_cancels_the_timer_and_a_late_message_is_inert);
    RUN_TEST(test_timer_wake_cancels_the_fd);
    RUN_TEST(test_terminate_cancels_every_half);
    RUN_TEST(test_teardown_while_parked);
    RUN_TEST(test_report_lists_the_task_once);
    RUN_TEST(test_light_task_degrades_to_a_plain_fd_wait);
    return UNITY_END();
}
