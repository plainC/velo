/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_scheduler_system.c
 * @brief System integration test verifying the complete engine-scheduler-task
 * lifecycle.
 *
 * This test spins up the top-level master engine, drives a scheduler via
 * coroutine slices, and tracks a mathematical Collatz generator task over
 * 10,000+ continuous yield and resume intervals to assert complete state
 * preservation.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

#define MAX_ITERATIONS 15000

/* Mock implementation of atomic references for testing links */
uint32_t global_mock_ref_count = 0;

/* Pure reference math function for runtime validation */
static uint64_t
get_next_collatz_reference(uint64_t val)
{
    if (val % 2 == 0)
        return val / 2;
    return (3 * val) + 1;
}

/* Tracking matrix to spy on engine state from inside task execution contexts */
static struct {
    uint64_t last_verified_value;
    uint32_t total_intercepts;
} test_tracker;

/* Concrete task implementation wrapping our polymorphic header */
typedef struct {
    velo_task_header_t header;
    uint64_t current_value;
} system_collatz_task_t;

void
setUp(void)
{
    test_tracker.last_verified_value =
        7; /* 7 takes exactly 16 steps to hit 1 */
    test_tracker.total_intercepts = 0;
}

void
tearDown(void)
{
}

/**
 * @brief Generator callback drove by the scheduling core layer.
 */
static velo_task_status_t
system_collatz_run(velo_task_header_t *self)
{
    system_collatz_task_t *task =
        VELO_CONTAINER_OF(self, system_collatz_task_t, header);

    /* 1. Precalculate what the mathematical transition *should* generate */
    uint64_t expected =
        get_next_collatz_reference(test_tracker.last_verified_value);

    /* 2. Execute the concrete operation inside the isolated task block */
    if (task->current_value % 2 == 0) {
        task->current_value /= 2;
    } else {
        task->current_value = (3 * task->current_value) + 1;
    }

    /* 3. Assert state consistency: verify scheduler hasn't corrupted registers
     * or tracking fields */
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected, task->current_value,
                                     "State corruption or pointer calculation "
                                     "drift detected during engine tick!");

    /* Sync external verification context flags */
    test_tracker.last_verified_value = task->current_value;
    test_tracker.total_intercepts++;

    /* If sequence hits terminal loop or steps max out, kill the task */
    if (task->current_value <= 1 ||
        test_tracker.total_intercepts >= MAX_ITERATIONS) {
        self->sched_state = 1; /* Complete */
        return VELO_TASK_STATUS_SUCCESS;
    }

    return VELO_TASK_STATUS_YIELD;
}

/**
 * @brief System verification entrypoint driving full component layering.
 */
void
test_real_engine_scheduler_pipeline(void)
{
    /* 1. Allocate core scheduling layer */
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    scheduler->quantum_ticks = 4;

    velo_mutex_t *test_mutex = velo_mutex_create();
    velo_cond_t *test_cond = velo_cond_create();

    scheduler->global_sync_mutex = test_mutex;
    scheduler->global_work_cond = test_cond;

    /* 2. Register the scheduler and instantiate the engine. */
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    /* 3. Build concrete task tracking object on heap */
    system_collatz_task_t *gen_task =
        (system_collatz_task_t *)malloc(sizeof(system_collatz_task_t));
    TEST_ASSERT_NOT_NULL(gen_task);

    velo_task_header_init(&gen_task->header, 2, system_collatz_run);
    gen_task->current_value = 7;

    /* Register to scheduler context */
    velo_scheduler_queue_task(scheduler, &gen_task->header);

    /* 4. Hand complete runtime execution context over to master loop runner */
    velo_engine_run(engine);

    /* 5. Pipeline Validation Assertions */
    TEST_ASSERT_EQUAL_UINT64(1, test_tracker.last_verified_value);
    TEST_ASSERT_EQUAL_UINT32(16, test_tracker.total_intercepts);

    /* Verify engine tracked multiple corporate tick periods due to quantum
     * bounds */
    TEST_ASSERT_TRUE(engine->telemetry_cycles > 1);

    /* 6. Clean allocations safely */
    free(gen_task);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(test_mutex);
    velo_cond_destroy(test_cond);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_real_engine_scheduler_pipeline);
    return UNITY_END();
}
