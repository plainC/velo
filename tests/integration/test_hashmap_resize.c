/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_hashmap_resize.c
 * @brief Integration test: incremental hash map resize as a background task.
 *
 * Drives velo_hashmap_t through a real scheduler and asserts the defining
 * property of the map: when the load factor is breached the grow is NOT done
 * inline — it is handed to an embedded coroutine worker that the scheduler
 * migrates one bounded slice at a time (yield / resume). The test checks that:
 *
 *  - the map reports is_resizing == true immediately after the triggering
 *    insert, before the scheduler has run (the rehash is deferred);
 *  - every key is findable while the migration is still pending, proving reads
 *    consult both the stable and the moving table;
 *  - running the scheduler finishes the migration across multiple slices and
 *    leaves every key intact in a larger table;
 *  - a map with no scheduler falls back to a synchronous, in-place resize.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/hashmap.h"
#include "velo/scheduler.h"

#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                    */
/* ========================================================================== */

/* Create a single-threaded scheduler with no cross-core sync channel, so
 * velo_scheduler_run can drive the resize worker without an engine or threads.
 * velo_scheduler_create leaves the cross-core sync handles uninitialised, so
 * null them here (queue_task dereferences them when set) — this harness drives
 * the scheduler directly, with no engine or sibling cores. */
static velo_scheduler_t *
make_scheduler(uint32_t quantum)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    scheduler->global_sync_mutex = NULL;
    scheduler->global_work_cond = NULL;
    scheduler->quantum_ticks = quantum;
    return scheduler;
}

/* Distinct non-NULL value handle derived from an integer id. */
static void *
value_for(size_t id)
{
    return (void *)(uintptr_t)(id + 1);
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
/* Tests                                                                      */
/* ========================================================================== */

/* The grow is queued, not performed inline; the scheduler then drains it in
 * several slices while every key stays reachable. */
void
test_resize_runs_in_background_steps(void)
{
    /* quantum 1 => one worker entry per scheduler slice, so slice count is
     * observable. */
    velo_scheduler_t *scheduler = make_scheduler(1);
    velo_hashmap_t *map = velo_hashmap_create(scheduler);
    TEST_ASSERT_NOT_NULL(map);
    velo_hashmap_set_migrate_budget(map, 2);

    /* Initial capacity 8, load trigger at 75% => the 7th insert (live_count
     * hits 6 at the start of that insert) kicks off the grow. */
    const size_t n = 7;
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, key, value_for(i)));
    }

    /* The rehash has been deferred to the background worker, not done inline.
     */
    TEST_ASSERT_TRUE(velo_hashmap_is_resizing(map));
    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));

    /* All keys are reachable mid-migration: the early ones still in the stable
     * table, the last one already written into the moving table. */
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }

    /* Drive the scheduler: the worker migrates two slots per slice until done.
     */
    velo_scheduler_run(scheduler);

    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));
    TEST_ASSERT_EQUAL_size_t(16, map->stable.size); /* grew 8 -> 16 */
    TEST_ASSERT_EQUAL_size_t(0, map->moving.size);  /* moving table retired */

    /* More than one slice proves the rehash was genuinely incremental. */
    TEST_ASSERT_GREATER_THAN_UINT32(1, map->resize_task.slices);

    /* Every key survived the migration with its value intact. */
    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }

    velo_hashmap_destroy(map);
    velo_scheduler_destroy(scheduler);
}

/* Repeatedly draining the scheduler exercises many back-to-back resizes,
 * re-initialising the embedded worker each time. All entries must survive. */
void
test_many_inserts_survive_repeated_resizes(void)
{
    velo_scheduler_t *scheduler = make_scheduler(4);
    velo_hashmap_t *map = velo_hashmap_create(scheduler);
    TEST_ASSERT_NOT_NULL(map);
    velo_hashmap_set_migrate_budget(map, 3);

    const size_t n = 200;
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%zu", i);
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, key, value_for(i)));
        /* Let any pending background resize complete before the next insert. */
        velo_scheduler_run(scheduler);
    }

    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));
    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }

    velo_hashmap_destroy(map);
    velo_scheduler_destroy(scheduler);
}

/* A map without a scheduler grows synchronously and in full at the moment the
 * load factor is breached. */
void
test_null_scheduler_resizes_synchronously(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);
    TEST_ASSERT_NOT_NULL(map);

    const size_t n = 7;
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, key, value_for(i)));
    }

    /* No background worker exists, so the grow finished inline. */
    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));
    TEST_ASSERT_EQUAL_size_t(16, map->stable.size);
    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }

    velo_hashmap_destroy(map);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_resize_runs_in_background_steps);
    RUN_TEST(test_many_inserts_survive_repeated_resizes);
    RUN_TEST(test_null_scheduler_resizes_synchronously);
    return UNITY_END();
}
