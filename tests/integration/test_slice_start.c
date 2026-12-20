/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_slice_start.c
 * @brief velo_scheduler_slice_start_ns(): set around each run_fn, cleared
 *        after it.
 *
 * A cooperative loop measures its slice from this reading
 * (velo/lang/coop_tick.h); were it always 0, a loop would start its clock at
 * its first check and still yield, only later, so no language-level test can
 * tell. This one reads it from inside a task.
 */

#include <stdint.h>

#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

/* A task that records the slice start it sees and the clock, for two slices. */
typedef struct {
    velo_task_header_t header;
    uint64_t start[2];
    uint64_t now[2];
    int slices;
} probe_t;

static velo_task_status_t
probe_run(velo_task_header_t *self)
{
    probe_t *t = VELO_CONTAINER_OF(self, probe_t, header);
    t->start[t->slices] = velo_scheduler_slice_start_ns();
    t->now[t->slices] = velo_clock_host_ns();
    t->slices++;
    return t->slices < 2 ? VELO_TASK_STATUS_YIELD : VELO_TASK_STATUS_SUCCESS;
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

/* Each slice sees its own start, at or before the clock inside it, and the
 * thread reads 0 once no slice runs. */
void
test_slice_start_is_the_running_slice(void)
{
    TEST_ASSERT_EQUAL_UINT64(0, velo_scheduler_slice_start_ns());
    velo_scheduler_t *s = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(s);
    velo_worker_attach(s);
    velo_scheduler_set_quantum(s, 1); /* one task execution per slice */

    probe_t t = {0};
    velo_task_header_init(&t.header, 1, probe_run);
    velo_scheduler_queue_task(s, &t.header);
    velo_scheduler_as_coroutine_run(&s->header);
    velo_scheduler_as_coroutine_run(&s->header);

    TEST_ASSERT_EQUAL_INT(2, t.slices);
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT64(0, t.start[i]);
        TEST_ASSERT_TRUE(t.start[i] <= t.now[i]);
    }
    TEST_ASSERT_TRUE(t.start[1] > t.start[0]);
    TEST_ASSERT_EQUAL_UINT64(0, velo_scheduler_slice_start_ns());

    velo_scheduler_destroy(s);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_slice_start_is_the_running_slice);
    return UNITY_END();
}
