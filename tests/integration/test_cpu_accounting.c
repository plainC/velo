/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cpu_accounting.c
 * @brief Integration tests for per-task CPU-time accounting (#16 Phase 2).
 *
 * The scheduler charges each slice's wall time (one run_fn call) to the running
 * task's velo_task_header_t.cpu_ns. These tests drive a scheduler directly with
 * tasks that consume a known amount of wall time (nanosleep) and assert the
 * accounting accrues, and accumulates across multiple slices.
 */

#include "velo/core/thread.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

#define MS_NS(ms) ((uint64_t)(ms) * 1000000ull)

/* A task that burns ~`work_ms` of wall time each slice, yielding `yields` times
 * before completing. */
typedef struct {
    velo_task_header_t header;
    uint32_t work_ms;
    int yields_left;
} burner_t;

static velo_task_status_t
burner_run(velo_task_header_t *self)
{
    burner_t *t = VELO_CONTAINER_OF(self, burner_t, header);
    velo_thread_sleep_ns(MS_NS(t->work_ms));
    if (t->yields_left > 0) {
        t->yields_left--;
        return VELO_TASK_STATUS_YIELD;
    }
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

/* A single slice charges roughly its wall time to the task. */
void
test_cpu_time_accrues(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);

    burner_t t;
    velo_task_header_init(&t.header, 1, burner_run);
    t.work_ms = 10;
    t.yields_left = 0;
    TEST_ASSERT_EQUAL_UINT64(0, t.header.cpu_ns);

    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);

    /* Slept ~10 ms; allow generous slack but it must be clearly nonzero. */
    TEST_ASSERT_TRUE(t.header.cpu_ns >= MS_NS(5));

    velo_scheduler_destroy(s);
}

/* CPU time accumulates monotonically across the task's slices. */
void
test_cpu_time_accumulates_across_slices(void)
{
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);
    velo_scheduler_set_quantum(s, 1); /* one task execution per slice */

    burner_t t;
    velo_task_header_init(&t.header, 1, burner_run);
    t.work_ms = 5;
    t.yields_left = 2; /* runs 3 slices total: yield, yield, succeed */
    velo_scheduler_queue_task(s, &t.header);

    velo_scheduler_as_coroutine_run(&s->header); /* slice 1 */
    uint64_t after_1 = t.header.cpu_ns;
    TEST_ASSERT_TRUE(after_1 >= MS_NS(2));

    velo_scheduler_as_coroutine_run(&s->header); /* slice 2 */
    uint64_t after_2 = t.header.cpu_ns;
    TEST_ASSERT_TRUE(after_2 > after_1); /* grew */

    velo_scheduler_as_coroutine_run(&s->header); /* slice 3 -> SUCCESS */
    uint64_t after_3 = t.header.cpu_ns;
    TEST_ASSERT_TRUE(after_3 > after_2);
    TEST_ASSERT_TRUE(after_3 >= MS_NS(8)); /* ~3 * 5 ms of work */

    velo_scheduler_destroy(s);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cpu_time_accrues);
    RUN_TEST(test_cpu_time_accumulates_across_slices);
    return UNITY_END();
}
