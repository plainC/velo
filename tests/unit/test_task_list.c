/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_list.c
 * @brief Unit tests for the task-specific circular intrusive list.
 *
 * task_list.h is header-only; no source file inclusion is needed.
 * Tests use stack-allocated velo_task_header_t nodes (fields not relevant
 * to list linkage are left zeroed).
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/utils/task_list.h"

#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                    */
/* ========================================================================== */

static velo_task_header_t g_sentinel;
static velo_task_header_t g_t1, g_t2, g_t3;

void
setUp(void)
{
    memset(&g_sentinel, 0, sizeof(g_sentinel));
    memset(&g_t1, 0, sizeof(g_t1));
    memset(&g_t2, 0, sizeof(g_t2));
    memset(&g_t3, 0, sizeof(g_t3));
    velo_task_list_init(&g_sentinel);
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* init / empty                                                               */
/* ========================================================================== */

void
test_init_is_empty(void)
{
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

void
test_init_sentinel_self_links(void)
{
    TEST_ASSERT_EQUAL_PTR(&g_sentinel, g_sentinel.next);
    TEST_ASSERT_EQUAL_PTR(&g_sentinel, g_sentinel.prev);
}

void
test_count_zero_when_empty(void)
{
    TEST_ASSERT_EQUAL_size_t(0, velo_task_list_count(&g_sentinel));
}

/* ========================================================================== */
/* add_tail / empty / count                                                   */
/* ========================================================================== */

void
test_add_tail_not_empty(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    TEST_ASSERT_FALSE(velo_task_list_empty(&g_sentinel));
}

void
test_add_tail_count_one(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    TEST_ASSERT_EQUAL_size_t(1, velo_task_list_count(&g_sentinel));
}

void
test_add_tail_fifo_order(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    /* Front is the first task added */
    TEST_ASSERT_EQUAL_PTR(&g_t1, g_sentinel.next);
    /* Back is the last task added */
    TEST_ASSERT_EQUAL_PTR(&g_t3, g_sentinel.prev);
    TEST_ASSERT_EQUAL_size_t(3, velo_task_list_count(&g_sentinel));
}

/* ========================================================================== */
/* pop_front                                                                  */
/* ========================================================================== */

void
test_pop_front_empty_returns_null(void)
{
    TEST_ASSERT_NULL(velo_task_list_pop_front(&g_sentinel));
}

void
test_pop_front_returns_first(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_header_t *got = velo_task_list_pop_front(&g_sentinel);
    TEST_ASSERT_EQUAL_PTR(&g_t1, got);
}

void
test_pop_front_isolates_task(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_header_t *got = velo_task_list_pop_front(&g_sentinel);
    TEST_ASSERT_NULL(got->next);
    TEST_ASSERT_NULL(got->prev);
}

void
test_pop_front_single_leaves_empty(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_pop_front(&g_sentinel);
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

void
test_pop_front_fifo_sequence(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    TEST_ASSERT_EQUAL_PTR(&g_t1, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_EQUAL_PTR(&g_t2, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_EQUAL_PTR(&g_t3, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

/* ========================================================================== */
/* pop_back                                                                   */
/* ========================================================================== */

void
test_pop_back_empty_returns_null(void)
{
    TEST_ASSERT_NULL(velo_task_list_pop_back(&g_sentinel));
}

void
test_pop_back_returns_last(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_header_t *got = velo_task_list_pop_back(&g_sentinel);
    TEST_ASSERT_EQUAL_PTR(&g_t2, got);
}

void
test_pop_back_isolates_task(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_header_t *got = velo_task_list_pop_back(&g_sentinel);
    TEST_ASSERT_NULL(got->next);
    TEST_ASSERT_NULL(got->prev);
}

void
test_pop_back_leaves_front_intact(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_list_pop_back(&g_sentinel);
    TEST_ASSERT_EQUAL_PTR(&g_t1, g_sentinel.next);
    TEST_ASSERT_EQUAL_size_t(1, velo_task_list_count(&g_sentinel));
}

/* ========================================================================== */
/* has_multiple                                                               */
/* ========================================================================== */

void
test_has_multiple_false_when_empty(void)
{
    TEST_ASSERT_FALSE(velo_task_list_has_multiple(&g_sentinel));
}

void
test_has_multiple_false_when_one(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    TEST_ASSERT_FALSE(velo_task_list_has_multiple(&g_sentinel));
}

void
test_has_multiple_true_when_two(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    TEST_ASSERT_TRUE(velo_task_list_has_multiple(&g_sentinel));
}

/* ========================================================================== */
/* del                                                                        */
/* ========================================================================== */

void
test_del_middle_task_relinks_neighbours(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    velo_task_list_del(&g_t2);

    TEST_ASSERT_EQUAL_size_t(2, velo_task_list_count(&g_sentinel));
    /* t1 must now link directly to t3 */
    TEST_ASSERT_EQUAL_PTR(&g_t3, g_t1.next);
    TEST_ASSERT_EQUAL_PTR(&g_t1, g_t3.prev);
}

void
test_del_isolates_task(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_list_del(&g_t1);
    TEST_ASSERT_NULL(g_t1.next);
    TEST_ASSERT_NULL(g_t1.prev);
}

void
test_del_head_task(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_list_del(&g_t1);

    TEST_ASSERT_EQUAL_PTR(&g_t2, g_sentinel.next);
    TEST_ASSERT_EQUAL_size_t(1, velo_task_list_count(&g_sentinel));
}

void
test_del_tail_task(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);

    velo_task_list_del(&g_t2);

    TEST_ASSERT_EQUAL_PTR(&g_t1, g_sentinel.prev);
    TEST_ASSERT_EQUAL_size_t(1, velo_task_list_count(&g_sentinel));
}

void
test_del_only_task_leaves_empty(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_del(&g_t1);
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

/* ========================================================================== */
/* for_each_safe                                                              */
/* ========================================================================== */

void
test_for_each_safe_visits_all(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    int count = 0;
    velo_task_header_t *pos, *n;
    velo_task_list_for_each_safe(pos, n, &g_sentinel)
    {
        count++;
    }

    TEST_ASSERT_EQUAL_INT(3, count);
}

void
test_for_each_safe_allows_del(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_tail(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    velo_task_header_t *pos, *n;
    velo_task_list_for_each_safe(pos, n, &g_sentinel)
    {
        velo_task_list_del(pos);
    }

    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

void
test_for_each_safe_empty_list(void)
{
    int count = 0;
    velo_task_header_t *pos, *n;
    velo_task_list_for_each_safe(pos, n, &g_sentinel)
    {
        count++;
    }
    TEST_ASSERT_EQUAL_INT(0, count);
}

/* ========================================================================== */
/* add_head                                                                   */
/* ========================================================================== */

void
test_add_head_is_next_pop_front(void)
{
    velo_task_list_add_tail(&g_sentinel, &g_t1);
    velo_task_list_add_head(&g_sentinel, &g_t2);
    velo_task_list_add_tail(&g_sentinel, &g_t3);

    TEST_ASSERT_EQUAL_PTR(&g_t2, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_EQUAL_PTR(&g_t1, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_EQUAL_PTR(&g_t3, velo_task_list_pop_front(&g_sentinel));
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

void
test_add_head_on_empty_links_both_ways(void)
{
    velo_task_list_add_head(&g_sentinel, &g_t1);
    TEST_ASSERT_EQUAL_PTR(&g_t1, g_sentinel.next);
    TEST_ASSERT_EQUAL_PTR(&g_t1, g_sentinel.prev);
    TEST_ASSERT_EQUAL_PTR(&g_sentinel, g_t1.next);
    TEST_ASSERT_EQUAL_PTR(&g_sentinel, g_t1.prev);
    TEST_ASSERT_EQUAL_PTR(&g_t1, velo_task_list_pop_back(&g_sentinel));
    TEST_ASSERT_TRUE(velo_task_list_empty(&g_sentinel));
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_is_empty);
    RUN_TEST(test_init_sentinel_self_links);
    RUN_TEST(test_count_zero_when_empty);

    RUN_TEST(test_add_tail_not_empty);
    RUN_TEST(test_add_tail_count_one);
    RUN_TEST(test_add_tail_fifo_order);
    RUN_TEST(test_add_head_is_next_pop_front);
    RUN_TEST(test_add_head_on_empty_links_both_ways);

    RUN_TEST(test_pop_front_empty_returns_null);
    RUN_TEST(test_pop_front_returns_first);
    RUN_TEST(test_pop_front_isolates_task);
    RUN_TEST(test_pop_front_single_leaves_empty);
    RUN_TEST(test_pop_front_fifo_sequence);

    RUN_TEST(test_pop_back_empty_returns_null);
    RUN_TEST(test_pop_back_returns_last);
    RUN_TEST(test_pop_back_isolates_task);
    RUN_TEST(test_pop_back_leaves_front_intact);

    RUN_TEST(test_has_multiple_false_when_empty);
    RUN_TEST(test_has_multiple_false_when_one);
    RUN_TEST(test_has_multiple_true_when_two);

    RUN_TEST(test_del_middle_task_relinks_neighbours);
    RUN_TEST(test_del_isolates_task);
    RUN_TEST(test_del_head_task);
    RUN_TEST(test_del_tail_task);
    RUN_TEST(test_del_only_task_leaves_empty);

    RUN_TEST(test_for_each_safe_visits_all);
    RUN_TEST(test_for_each_safe_allows_del);
    RUN_TEST(test_for_each_safe_empty_list);

    return UNITY_END();
}
