/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_timer_sleep.c
 * @brief Integration test: a task parks on velo_task_sleep_ms and the engine
 * wakes it from its tick loop after the deadline.
 *
 * Drives real tasks through the engine + scheduler, proving:
 *  - the engine does NOT treat a timer-blocked-but-otherwise-empty scheduler as
 *    idle and exit — it stays alive and sleeps until the deadline;
 *  - a due timer re-queues the parked task, which resumes past its sleep;
 *  - multiple timers fire in deadline order;
 *  - the engine exits cleanly once nothing is pending;
 *  - under virtual time the clock jumps to each deadline instead of sleeping,
 *    exactly, and an extern job in flight holds it still (gitea #13 S5).
 */

#include <stdint.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/extern_pool.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"

#include "unity.h"

/* ========================================================================== */
/* Sleeper task: record when it parks and when it wakes */
/* ========================================================================== */

VELO_TASK_STATES_2(SLEEP_START, SLEEP_WOKE);

typedef struct {
    velo_task_header_t header;
    uint32_t ms;      /* how long to sleep */
    uint64_t t_start; /* monotonic ns just before parking */
    uint64_t t_woke;  /* monotonic ns just after resuming */
    int resumed;      /* set once woken past the sleep */
} sleeper_t;

static velo_task_status_t
sleeper_run(velo_task_header_t *self)
{
    sleeper_t *task = VELO_CONTAINER_OF(self, sleeper_t, header);

    /* On wake, the timer drain re-queues us with sched_state == READY. */
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, SLEEP_START, SLEEP_WOKE);

SLEEP_START_label:
    task->t_start = velo_clock_now_ns();
    self->user_state = SLEEP_WOKE;
    return velo_task_sleep_ms(self, task->ms);

SLEEP_WOKE_label:
    task->t_woke = velo_clock_now_ns();
    task->resumed = 1;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

/* Run up to `n` sleeper tasks to completion on a single scheduler. Tasks are
 * caller-owned; fields are readable after return. */
static void
run_sleepers(sleeper_t **tasks, int n)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);

    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    for (int i = 0; i < n; i++) {
        velo_task_header_init(&tasks[i]->header, 30, sleeper_run);
        tasks[i]->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(scheduler, &tasks[i]->header);
    }

    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    /* A failed assert longjmps past a case's own switch-off. */
    velo_clock_set_virtual(false);
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

/* The sleeper is the only task: the engine must stay alive while it is parked
 * on the timer (not exit IDLE the moment it blocks), then wake it after the
 * deadline. */
void
test_sleep_wakes_after_deadline(void)
{
    sleeper_t *task = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    TEST_ASSERT_NOT_NULL(task);
    task->ms = 40;

    sleeper_t *list[1] = {task};
    run_sleepers(list, 1);

    TEST_ASSERT_EQUAL_INT(1, task->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    /* Slept at least ~most of the 40 ms (allow slack for coarse wakeups). */
    TEST_ASSERT_TRUE(task->t_woke - task->t_start >= 30ull * 1000000ull);

    free(task);
}

/* A zero-ms sleep is a one-tick park: it wakes on the next tick and completes.
 */
void
test_sleep_zero_ms_completes(void)
{
    sleeper_t *task = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    TEST_ASSERT_NOT_NULL(task);
    task->ms = 0;

    sleeper_t *list[1] = {task};
    run_sleepers(list, 1);

    TEST_ASSERT_EQUAL_INT(1, task->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);

    free(task);
}

/* Two timers with different deadlines both fire, and the shorter one wakes
 * first — proving the heap drains in deadline order. */
void
test_two_sleepers_wake_in_deadline_order(void)
{
    sleeper_t *shorts = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    sleeper_t *longs = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    TEST_ASSERT_NOT_NULL(shorts);
    TEST_ASSERT_NOT_NULL(longs);
    shorts->ms = 20;
    longs->ms = 80;

    /* Queue the longer sleeper first to prove ordering is by deadline, not
     * insertion. */
    sleeper_t *list[2] = {longs, shorts};
    run_sleepers(list, 2);

    TEST_ASSERT_EQUAL_INT(1, shorts->resumed);
    TEST_ASSERT_EQUAL_INT(1, longs->resumed);
    TEST_ASSERT_TRUE(shorts->t_woke <= longs->t_woke);

    free(shorts);
    free(longs);
}

/* Virtual time: a 30 s and a 1 s sleep both wake at their EXACT virtual
 * deadlines, in order, and the run costs no real time to speak of. */
void
test_virtual_time_jumps_to_each_deadline(void)
{
    sleeper_t *shorts = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    sleeper_t *longs = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    TEST_ASSERT_NOT_NULL(shorts);
    TEST_ASSERT_NOT_NULL(longs);
    shorts->ms = 1000;
    longs->ms = 30000;

    velo_clock_set_virtual(true);
    uint64_t host0 = velo_clock_host_ns();
    sleeper_t *list[2] = {longs, shorts};
    run_sleepers(list, 2);
    uint64_t host_ns = velo_clock_host_ns() - host0;
    velo_clock_set_virtual(false);

    TEST_ASSERT_EQUAL_INT(1, shorts->resumed);
    TEST_ASSERT_EQUAL_INT(1, longs->resumed);
    TEST_ASSERT_EQUAL_UINT64(VELO_CLOCK_VIRTUAL_START_NS, longs->t_start);
    TEST_ASSERT_EQUAL_UINT64(1000ull * 1000000ull,
                             shorts->t_woke - shorts->t_start);
    TEST_ASSERT_EQUAL_UINT64(30000ull * 1000000ull,
                             longs->t_woke - longs->t_start);
    /* 30 s of virtual sleeping; 10 s of real time is slack for a sanitizer
     * build on a loaded box, never a 30 s run. */
    TEST_ASSERT_TRUE(host_ns < 10000ull * 1000000ull);

    free(shorts);
    free(longs);
}

static void *
end_job_later(void *arg)
{
    (void)arg;
    velo_thread_sleep_ns(100ull * 1000000ull);
    velo_extern_job_end();
    return NULL;
}

/* An extern job in flight holds the virtual clock: the engine polls it in
 * real time instead of jumping past it, then jumps once it has ended. */
void
test_virtual_time_holds_while_a_job_is_in_flight(void)
{
    sleeper_t *task = (sleeper_t *)calloc(1, sizeof(sleeper_t));
    TEST_ASSERT_NOT_NULL(task);
    task->ms = 20000;

    velo_clock_set_virtual(true);
    velo_extern_job_begin();
    velo_thread_t ender;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&ender, end_job_later, NULL));
    uint64_t host0 = velo_clock_host_ns();
    sleeper_t *list[1] = {task};
    run_sleepers(list, 1);
    uint64_t host_ns = velo_clock_host_ns() - host0;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&ender));
    velo_clock_set_virtual(false);

    TEST_ASSERT_EQUAL_INT(1, task->resumed);
    TEST_ASSERT_EQUAL_UINT64(20000ull * 1000000ull,
                             task->t_woke - task->t_start);
    /* The wake waited for the job's end, 100 ms of real time. */
    TEST_ASSERT_TRUE(host_ns >= 80ull * 1000000ull);

    free(task);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sleep_wakes_after_deadline);
    RUN_TEST(test_sleep_zero_ms_completes);
    RUN_TEST(test_two_sleepers_wake_in_deadline_order);
    RUN_TEST(test_virtual_time_jumps_to_each_deadline);
    RUN_TEST(test_virtual_time_holds_while_a_job_is_in_flight);
    return UNITY_END();
}
