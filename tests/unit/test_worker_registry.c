/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_worker_registry.c
 * @brief Tests that destroying a scheduler clears its g_velo_schedulers[] slot.
 *
 * Regression for a heap-use-after-free that surfaced in test_shell under ASan:
 * across multiple engine lifecycles in one process, velo_scheduler_destroy left
 * a freed pointer in the registry, which velo_engine_request_global_shutdown
 * (anchored at g_velo_schedulers[0]) then dereferenced.
 */

#include <stdint.h>

#include "velo/engine.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"
#include "velo/velo.h"

#include "unity.h"

void
setUp(void)
{
    velo_init(); /* reset the global shutdown-request flag between cases */
}

void
tearDown(void)
{
}

void
test_attach_then_destroy_clears_slot(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    uint32_t id = (uint32_t)scheduler->header.task_id;

    velo_worker_attach(scheduler);
    TEST_ASSERT_EQUAL_PTR(scheduler, g_velo_schedulers[id]);

    velo_scheduler_destroy(scheduler);
    TEST_ASSERT_NULL(
        g_velo_schedulers[id]); /* no dangling pointer left behind */
}

void
test_global_shutdown_after_destroy_is_safe(void)
{
    /* Mimic test_shell: a full lifecycle is torn down, then a later shutdown
     * request must not dereference the freed scheduler. With the registry slot
     * cleared on destroy, the anchor lookup sees NULL and is a no-op. */
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);
    velo_scheduler_destroy(scheduler);

    velo_engine_request_global_shutdown(); /* must not use-after-free */

    /* That set the process-wide shutdown flag; clear it so it cannot bleed into
     * any test appended after this one (each case's setUp also clears it). */
    velo_init();
    TEST_PASS();
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_attach_then_destroy_clears_slot);
    RUN_TEST(test_global_shutdown_after_destroy_is_safe);
    return UNITY_END();
}
