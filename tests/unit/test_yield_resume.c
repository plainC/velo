/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_yield_resume.c
 * @brief Unit tests for VELO_TASK_YIELD_RESUME and VELO_TASK_READY_ENTRY_*.
 *
 * Tests cover stackless coroutine resumption from yield points, state saving,
 * label dispatch, and multi-state task workflows using the velo_task_create
 * API.
 */

#include "velo/task.h"

#include "unity.h"

/* ========================================================================== */
/* Test state — counters for task progression tracking                        */
/* ========================================================================== */

static int g_step_count;
static int g_process_count;
static int g_validate_count;

/* ========================================================================== */
/* Task states — using paired VELO_TASK_STATES_N for consistency              */
/* ========================================================================== */

VELO_TASK_STATES_3(STEP_INIT, STEP_PROCESS, STEP_VALIDATE);

/* ========================================================================== */
/* Task run functions using yield-resume pattern                              */
/* ========================================================================== */

static velo_task_status_t
test_task_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    /* READY and YIELD both feed the user-state dispatcher: the scheduler
     * re-queues a yielded task with sched_state still YIELD (see the
     * yield-resume notes in task.h), so a re-entrant task needs both arms. */
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, STEP_INIT, STEP_PROCESS, STEP_VALIDATE);

STEP_INIT_label:
    g_step_count++;
    VELO_TASK_YIELD_RESUME(self, STEP_PROCESS);

    g_process_count++;
    VELO_TASK_YIELD_RESUME(self, STEP_VALIDATE);

    g_validate_count++;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Simple task with one state (example of VELO_TASK_STATES_1)                 */
/* ========================================================================== */

VELO_TASK_STATES_1(SIMPLE_INIT);

static velo_task_status_t
test_task_simple(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_1(self, SIMPLE_INIT);

SIMPLE_INIT_label:
    g_step_count++;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* setUp / tearDown                                                           */
/* ========================================================================== */

void
setUp(void)
{
    g_step_count = 0;
    g_process_count = 0;
    g_validate_count = 0;
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

void
test_yield_resume_first_entry(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    task->sched_state = VELO_TASK_STATUS_READY;
    velo_task_status_t status = task->run_fn(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(0, g_process_count);
    TEST_ASSERT_EQUAL_INT(0, g_validate_count);
    TEST_ASSERT_EQUAL_INT(STEP_PROCESS, task->user_state);

    velo_task_destroy(task);
}

void
test_yield_resume_second_entry(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    task->sched_state = VELO_TASK_STATUS_READY;
    velo_task_status_t status = task->run_fn(task);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);
    TEST_ASSERT_EQUAL_INT(STEP_PROCESS, task->user_state);
    TEST_ASSERT_EQUAL_INT(1, g_step_count);

    task->sched_state = VELO_TASK_STATUS_READY;
    status = task->run_fn(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(1, g_process_count);
    TEST_ASSERT_EQUAL_INT(0, g_validate_count);
    TEST_ASSERT_EQUAL_INT(STEP_VALIDATE, task->user_state);

    velo_task_destroy(task);
}

void
test_yield_resume_third_entry(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    task->sched_state = VELO_TASK_STATUS_READY;
    velo_task_status_t status = task->run_fn(task);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);

    task->sched_state = VELO_TASK_STATUS_READY;
    status = task->run_fn(task);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, status);

    task->sched_state = VELO_TASK_STATUS_READY;
    status = task->run_fn(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, status);
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(1, g_process_count);
    TEST_ASSERT_EQUAL_INT(1, g_validate_count);

    velo_task_destroy(task);
}

void
test_simple_ready_entry(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_simple);
    TEST_ASSERT_NOT_NULL(task);

    task->sched_state = VELO_TASK_STATUS_READY;
    velo_task_status_t status = task->run_fn(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, status);
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(0, g_process_count);
    TEST_ASSERT_EQUAL_INT(0, g_validate_count);

    velo_task_destroy(task);
}

void
test_yield_resume_saves_state_correctly(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    task->sched_state = VELO_TASK_STATUS_READY;
    task->run_fn(task);
    TEST_ASSERT_EQUAL_INT(STEP_PROCESS, task->user_state);

    task->sched_state = VELO_TASK_STATUS_READY;
    task->run_fn(task);
    TEST_ASSERT_EQUAL_INT(STEP_VALIDATE, task->user_state);

    velo_task_destroy(task);
}

/* ========================================================================== */
/* velo_task_drive — the core no-scheduler driver over the same tasks         */
/* ========================================================================== */

static velo_task_status_t
test_task_fail(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    g_step_count++;
    VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC, "deliberate");
    VELO_TASK_FAIL(self);

terminate:
    return VELO_TASK_STATUS_FAILURE;
}

static velo_task_status_t
test_task_block(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    /* The realistic shape: sched_state marked BLOCKED, and the task is
     * later destroyed while still marked so. (Raw status: the bare-park
     * macro was removed with the publish-then-park class — this test
     * exercises the STATUS the runtime primitives return.) */
    self->sched_state = VELO_TASK_STATUS_BLOCKED;
    return VELO_TASK_STATUS_BLOCKED;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* A task with a genuinely ONE-TIME READY arm and a distinct YIELD arm — the
 * shape shell.c / shell_client.c / nursery_job.c use in production. This is
 * the case that separates "drive == scheduler re-entry semantics" from a
 * driver that rewrites sched_state per entry (which would re-run the READY
 * arm forever). */
static int g_ready_arm_count;
static int g_yield_arm_count;

static velo_task_status_t
test_task_one_time_ready(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
    g_ready_arm_count++;
    VELO_TASK_YIELD(self);

YIELD:
    g_yield_arm_count++;
    if (g_yield_arm_count < 4) {
        VELO_TASK_YIELD(self);
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_drive_runs_to_success(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, velo_task_drive(task, 0));
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(1, g_process_count);
    TEST_ASSERT_EQUAL_INT(1, g_validate_count);

    velo_task_destroy(task);
}

void
test_drive_propagates_failure(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_fail);
    TEST_ASSERT_NOT_NULL(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, velo_task_drive(task, 0));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_GENERIC,
                          velo_task_exception(task)->error_code);

    velo_task_destroy(task);
}

void
test_drive_budget_exhaustion_is_resumable(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_run);
    TEST_ASSERT_NOT_NULL(task);

    /* The 3-state task needs 3 entries; a 2-step budget stops mid-flight. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, velo_task_drive(task, 2));
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(1, g_process_count);
    TEST_ASSERT_EQUAL_INT(0, g_validate_count);

    /* A later drive resumes where the budget ran out and completes. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, velo_task_drive(task, 0));
    TEST_ASSERT_EQUAL_INT(1, g_step_count);
    TEST_ASSERT_EQUAL_INT(1, g_validate_count);

    velo_task_destroy(task);
}

void
test_drive_refuses_blocked_task(void)
{
    velo_task_header_t *task = velo_task_create(0, test_task_block);
    TEST_ASSERT_NOT_NULL(task);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, velo_task_drive(task, 0));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_BLOCKED,
                          velo_task_exception(task)->error_code);

    velo_task_destroy(task);
}

void
test_drive_rejects_null(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, velo_task_drive(NULL, 0));
}

void
test_drive_runs_one_time_ready_arm_once(void)
{
    g_ready_arm_count = 0;
    g_yield_arm_count = 0;
    velo_task_header_t *task = velo_task_create(0, test_task_one_time_ready);
    TEST_ASSERT_NOT_NULL(task);

    /* Bounded budget: a driver that rewrote sched_state per entry would spin
     * in the READY arm — the bound turns that regression into a clean FAIL
     * (YIELD returned, ready_arm == 100) instead of a hang. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, velo_task_drive(task, 100));
    TEST_ASSERT_EQUAL_INT(1, g_ready_arm_count);
    TEST_ASSERT_EQUAL_INT(4, g_yield_arm_count);

    velo_task_destroy(task);
}

/* ========================================================================== */
/* Main entry point (Unity framework)                                         */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_yield_resume_first_entry);
    RUN_TEST(test_yield_resume_second_entry);
    RUN_TEST(test_yield_resume_third_entry);
    RUN_TEST(test_simple_ready_entry);
    RUN_TEST(test_yield_resume_saves_state_correctly);
    RUN_TEST(test_drive_runs_to_success);
    RUN_TEST(test_drive_propagates_failure);
    RUN_TEST(test_drive_budget_exhaustion_is_resumable);
    RUN_TEST(test_drive_refuses_blocked_task);
    RUN_TEST(test_drive_rejects_null);
    RUN_TEST(test_drive_runs_one_time_ready_arm_once);
    return UNITY_END();
}
