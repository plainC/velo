/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_fib_yield_resume.c
 * @brief Integration test: iterative Fibonacci via the yield-resume API.
 *
 * Drives a stackless coroutine task through the real engine + scheduler
 * pipeline. The task computes Fib(n) one addition per scheduler entry,
 * preserving its a/b accumulator pair in the task struct across yields.
 *
 * Demonstrates the full yield-resume contract under the real scheduler:
 * - VELO_TASK_ENTRY_2(self, READY, YIELD): the scheduler re-queues a
 *   yielded task without resetting sched_state, so re-entries arrive in
 *   the YIELD state, not READY.
 * - VELO_TASK_YIELD_RESUME defines the resume label once; looping back to
 *   the same point uses plain VELO_TASK_YIELD, since user_state already
 *   holds the resume state.
 */

#include <stdint.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* ========================================================================== */
/* Fibonacci task                                                             */
/* ========================================================================== */

/* Fib(93) overflows uint64_t; reject anything above Fib(92). */
#define FIB_MAX_N 92

typedef struct {
    velo_task_header_t header;
    uint32_t n;         /* Input: which Fibonacci number to compute */
    uint64_t a, b;      /* Accumulator pair, preserved across yields */
    uint32_t iteration; /* Index of the value currently held in b */
    uint32_t steps;     /* Number of separate FIB_STEP entries observed */
    uint64_t result;    /* Output: Fib(n) */
} fib_task_t;

VELO_TASK_STATES_2(FIB_INIT, FIB_STEP);

static velo_task_status_t
fib_task_run(velo_task_header_t *self)
{
    fib_task_t *task = VELO_CONTAINER_OF(self, fib_task_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_2(self, FIB_INIT, FIB_STEP);

FIB_INIT_label:
    if (task->n > FIB_MAX_N) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_INVALID_ARGUMENT,
                             "Fib(n) overflows uint64_t");
        VELO_TASK_FAIL(self);
    }

    /* F(0)=0, F(1)=1; b holds F(iteration) */
    task->a = 0;
    task->b = 1;
    task->iteration = 1;

    if (task->n == 0) {
        task->result = 0;
        VELO_TASK_SUCCEED(self);
    }
    if (task->n == 1) {
        task->result = 1;
        VELO_TASK_SUCCEED(self);
    }

    VELO_TASK_YIELD_RESUME(self, FIB_STEP);

    /* FIB_STEP_label lives inside the yield above; the dispatcher jumps
     * here on every re-entry while user_state == FIB_STEP. One addition
     * per scheduler entry. */
    {
        uint64_t next = task->a + task->b;
        task->a = task->b;
        task->b = next;
    }
    task->iteration++;
    task->steps++;

    if (task->iteration < task->n) {
        /* Loop back to FIB_STEP_label: user_state is already FIB_STEP,
         * so a plain yield suffices (and avoids a duplicate label). */
        VELO_TASK_YIELD(self);
    }

    task->result = task->b;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness: run one fib task through the real engine + scheduler              */
/* ========================================================================== */

/* Runs Fib(n) to completion through velo_engine_run. Returns the task so
 * callers can inspect result/steps/sched_state; caller must free() it.
 * The scheduler itself calls velo_task_destroy on completion (which does
 * not free the memory), mirroring test_scheduler_system.c. */
static fib_task_t *
run_fib_task(uint32_t n)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    scheduler->quantum_ticks = 4;

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    scheduler->global_sync_mutex = mutex;
    scheduler->global_work_cond = cond;

    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    fib_task_t *task = (fib_task_t *)calloc(1, sizeof(fib_task_t));
    TEST_ASSERT_NOT_NULL(task);

    velo_task_header_init(&task->header, 3, fib_task_run);
    task->n = n;

    /* header_init leaves sched_state at INIT; the entry dispatcher only
     * accepts READY (first run) or YIELD (re-entries). */
    task->header.sched_state = VELO_TASK_STATUS_READY;

    velo_scheduler_queue_task(scheduler, &task->header);
    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);

    return task;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

void
test_fib_0_completes_in_init_state(void)
{
    fib_task_t *task = run_fib_task(0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT64(0, task->result);
    TEST_ASSERT_EQUAL_UINT32(0, task->steps);

    free(task);
}

void
test_fib_1_completes_in_init_state(void)
{
    fib_task_t *task = run_fib_task(1);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT64(1, task->result);
    TEST_ASSERT_EQUAL_UINT32(0, task->steps);

    free(task);
}

void
test_fib_10_yields_once_per_step(void)
{
    fib_task_t *task = run_fib_task(10);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT64(55, task->result);

    /* 9 additions, each in its own scheduler entry: proves the task was
     * resumed at FIB_STEP_label across 9 separate yields. */
    TEST_ASSERT_EQUAL_UINT32(9, task->steps);

    free(task);
}

void
test_fib_30_state_survives_many_yields(void)
{
    fib_task_t *task = run_fib_task(30);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT64(832040, task->result);
    TEST_ASSERT_EQUAL_UINT32(29, task->steps);

    free(task);
}

void
test_fib_92_largest_uint64_fib(void)
{
    fib_task_t *task = run_fib_task(92);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_UINT64(7540113804746346429ULL, task->result);

    free(task);
}

void
test_fib_oversized_input_fails_validation(void)
{
    fib_task_t *task = run_fib_task(93);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, task->header.sched_state);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_task_exception(&task->header)->error_code);

    free(task);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fib_0_completes_in_init_state);
    RUN_TEST(test_fib_1_completes_in_init_state);
    RUN_TEST(test_fib_10_yields_once_per_step);
    RUN_TEST(test_fib_30_state_survives_many_yields);
    RUN_TEST(test_fib_92_largest_uint64_fib);
    RUN_TEST(test_fib_oversized_input_fails_validation);
    return UNITY_END();
}
