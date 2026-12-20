/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_hashmap.c
 * @brief Unit tests for velo_hashmap_t data-structure behaviour.
 *
 * These tests drive the map with a NULL scheduler, so every grow is performed
 * synchronously and in full at insert time. That isolates the container logic
 * — hashing, chaining, lookup across the stable/moving split, counting, and
 * the synchronous resize path — from the scheduler. The background coroutine
 * resize is covered separately in tests/integration/test_hashmap_resize.c.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/collections/hashmap.h"

#include "unity.h"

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
/* Lifecycle and empty-state                                                  */
/* ========================================================================== */

void
test_new_map_is_empty(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);
    TEST_ASSERT_NOT_NULL(map);

    TEST_ASSERT_EQUAL_size_t(0, velo_hashmap_count(map));
    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));
    TEST_ASSERT_NULL(velo_hashmap_find(map, "absent"));

    velo_hashmap_destroy(map);
}

void
test_destroy_null_is_noop(void)
{
    velo_hashmap_destroy(NULL); /* must not crash */
}

/* ========================================================================== */
/* Basic insert / find                                                        */
/* ========================================================================== */

void
test_insert_then_find_single(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    TEST_ASSERT_TRUE(velo_hashmap_insert(map, "alpha", value_for(1)));
    TEST_ASSERT_EQUAL_size_t(1, velo_hashmap_count(map));
    TEST_ASSERT_EQUAL_PTR(value_for(1), velo_hashmap_find(map, "alpha"));
    TEST_ASSERT_NULL(velo_hashmap_find(map, "beta"));

    velo_hashmap_destroy(map);
}

void
test_insert_several_distinct_keys(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    const char *keys[] = {"one", "two", "three", "four", "five"};
    const size_t n = sizeof(keys) / sizeof(keys[0]);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, keys[i], value_for(i)));
    }

    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, keys[i]));
    }

    velo_hashmap_destroy(map);
}

void
test_a_null_value_is_stored_and_counted(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    TEST_ASSERT_TRUE(velo_hashmap_insert(map, "nil", NULL));
    /* find returns NULL both for a stored NULL value and for an absent key;
     * the count is what distinguishes "present" here. */
    TEST_ASSERT_EQUAL_size_t(1, velo_hashmap_count(map));
    TEST_ASSERT_NULL(velo_hashmap_find(map, "nil"));

    velo_hashmap_destroy(map);
}

/* ========================================================================== */
/* Key shadowing (prepend without de-duplication)                            */
/* ========================================================================== */

void
test_duplicate_key_shadows_previous_value(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    TEST_ASSERT_TRUE(velo_hashmap_insert(map, "dup", value_for(10)));
    TEST_ASSERT_TRUE(velo_hashmap_insert(map, "dup", value_for(20)));

    /* The reference design prepends, so the most recent write wins on lookup
     * while both nodes remain live (count reflects two entries). */
    TEST_ASSERT_EQUAL_PTR(value_for(20), velo_hashmap_find(map, "dup"));
    TEST_ASSERT_EQUAL_size_t(2, velo_hashmap_count(map));

    velo_hashmap_destroy(map);
}

/* ========================================================================== */
/* NULL-argument guards */
/* ========================================================================== */

void
test_null_arguments_are_safe(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    TEST_ASSERT_FALSE(velo_hashmap_insert(NULL, "k", value_for(1)));
    TEST_ASSERT_FALSE(velo_hashmap_insert(map, NULL, value_for(1)));
    TEST_ASSERT_NULL(velo_hashmap_find(NULL, "k"));
    TEST_ASSERT_NULL(velo_hashmap_find(map, NULL));
    TEST_ASSERT_EQUAL_size_t(0, velo_hashmap_count(NULL));
    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(NULL));
    velo_hashmap_set_migrate_budget(NULL, 4); /* must not crash */

    TEST_ASSERT_EQUAL_size_t(0, velo_hashmap_count(map));

    velo_hashmap_destroy(map);
}

/* ========================================================================== */
/* Synchronous resize (NULL scheduler)                                        */
/* ========================================================================== */

void
test_synchronous_resize_grows_and_preserves_entries(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    /* Initial capacity 8, 75% load => the 7th insert triggers a grow. Insert
     * past that so a resize is guaranteed to have happened. */
    const size_t n = 10;
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, key, value_for(i)));
        /* Without a scheduler the grow completes inline, so the map is never
         * left in the resizing state between calls. */
        TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));
    }

    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "key%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }

    velo_hashmap_destroy(map);
}

void
test_many_inserts_survive_multiple_growths(void)
{
    velo_hashmap_t *map = velo_hashmap_create(NULL);

    const size_t n = 500;
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%zu", i);
        TEST_ASSERT_TRUE(velo_hashmap_insert(map, key, value_for(i)));
    }

    TEST_ASSERT_EQUAL_size_t(n, velo_hashmap_count(map));
    TEST_ASSERT_FALSE(velo_hashmap_is_resizing(map));

    /* Every key resolves to its value... */
    for (size_t i = 0; i < n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%zu", i);
        TEST_ASSERT_EQUAL_PTR(value_for(i), velo_hashmap_find(map, key));
    }
    /* ...and keys never inserted are absent. */
    TEST_ASSERT_NULL(velo_hashmap_find(map, "k500"));
    TEST_ASSERT_NULL(velo_hashmap_find(map, "missing"));

    velo_hashmap_destroy(map);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_new_map_is_empty);
    RUN_TEST(test_destroy_null_is_noop);
    RUN_TEST(test_insert_then_find_single);
    RUN_TEST(test_insert_several_distinct_keys);
    RUN_TEST(test_a_null_value_is_stored_and_counted);
    RUN_TEST(test_duplicate_key_shadows_previous_value);
    RUN_TEST(test_null_arguments_are_safe);
    RUN_TEST(test_synchronous_resize_grows_and_preserves_entries);
    RUN_TEST(test_many_inserts_survive_multiple_growths);
    return UNITY_END();
}
