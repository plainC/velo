/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_module_dynamic.c
 * @brief Unit tests for dynamic module loading (velo_module_load_file/_dir +
 *        velo_module_unload_all).
 *
 * POSIX-only. The build compiles modules/hello/hello.c into a loadable .so
 * (VELO_TEST_PLUGIN_PATH) whose velo_* references resolve against this test
 * executable (linked with ENABLE_EXPORTS), and a second .so with no
 * velo_module_entry (VELO_TEST_NO_ENTRY_PATH) to exercise the skip path. The
 * key property mirrors the static test: a task minted through a dlopen'd
 * factory is owned and driven by the CALLER's nursery/scheduler.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/mailbox.h"
#include "velo/module.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* The owner task is registered as a nursery owner but never queued/dispatched.
 */
static velo_task_status_t
owner_noop_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_BLOCKED;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    velo_module_reset();
}

void
tearDown(void)
{
    velo_module_unload_all();
}

void
test_load_file_registers_and_makes(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_load_file(VELO_TEST_PLUGIN_PATH));
    TEST_ASSERT_EQUAL_size_t(1, velo_module_count());
    const velo_module_manifest_t *m = velo_module_find("hello");
    TEST_ASSERT_NOT_NULL(m);
    TEST_ASSERT_EQUAL_STRING("hello", m->name);

    velo_task_header_t *t = velo_module_make("hello", "tick", NULL);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_NOT_NULL(t->run_fn);
    velo_task_destroy(t); /* not queued: drop the creation reference */
}

void
test_load_file_missing_returns_negative(void)
{
    TEST_ASSERT_NOT_EQUAL(
        0, velo_module_load_file(VELO_TEST_PLUGIN_DIR "/does-not-exist.so"));
    TEST_ASSERT_EQUAL_size_t(0, velo_module_count());
}

void
test_load_file_without_entry_skipped(void)
{
    /* A valid .so lacking velo_module_entry is skipped, not registered. */
    TEST_ASSERT_NOT_EQUAL(0, velo_module_load_file(VELO_TEST_NO_ENTRY_PATH));
    TEST_ASSERT_EQUAL_size_t(0, velo_module_count());
}

void
test_load_file_duplicate_skipped(void)
{
    TEST_ASSERT_EQUAL_INT(0, velo_module_load_file(VELO_TEST_PLUGIN_PATH));
    TEST_ASSERT_NOT_EQUAL(0, velo_module_load_file(VELO_TEST_PLUGIN_PATH));
    TEST_ASSERT_EQUAL_size_t(1, velo_module_count());
}

void
test_load_dir_scans_and_finds(void)
{
    int loaded = velo_module_load_dir(VELO_TEST_PLUGIN_DIR);
    /* The directory holds the hello plugin (loads) and the no-entry .so
     * (skipped), so at least one loads and "hello" is registered. */
    TEST_ASSERT_GREATER_OR_EQUAL_INT(1, loaded);
    TEST_ASSERT_NOT_NULL(velo_module_find("hello"));
}

void
test_dynamic_task_is_owned_by_caller(void)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_worker_attach(sched); /* sets the id velo__nursery_spawn queues on */

    TEST_ASSERT_EQUAL_INT(0, velo_module_load_file(VELO_TEST_PLUGIN_PATH));

    velo_messaging_task_header_t owner;
    velo_messaging_task_header_init(&owner, 0x6F /* 'o' */, owner_noop_run);
    velo_nursery_t nursery;
    velo_nursery_init(&nursery, &owner.base);

    /* Mint a task from the dlopen'd factory under the caller's nursery. */
    TEST_ASSERT_EQUAL_INT(0,
                          velo_module_spawn(&nursery, "hello", "tick", NULL));
    TEST_ASSERT_EQUAL_INT(1, nursery.outstanding);

    /* The caller's scheduler drives it to completion; the caller's nursery
     * (not the module) owns it, so it drains here. */
    velo_scheduler_run(sched);
    velo_nursery_drain(&nursery, &owner.base, NULL, NULL);
    TEST_ASSERT_EQUAL_INT(0, nursery.outstanding);

    velo_nursery_fini(&nursery);
    velo_task_mailbox_destroy(&owner.mailbox);
    velo_scheduler_destroy(sched);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_load_file_registers_and_makes);
    RUN_TEST(test_load_file_missing_returns_negative);
    RUN_TEST(test_load_file_without_entry_skipped);
    RUN_TEST(test_load_file_duplicate_skipped);
    RUN_TEST(test_load_dir_scans_and_finds);
    RUN_TEST(test_dynamic_task_is_owned_by_caller);

    return UNITY_END();
}
