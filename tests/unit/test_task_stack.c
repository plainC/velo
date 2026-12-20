/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_stack.c
 * @brief Unit tests for the VELO_MULTI_STACK_* macro family.
 *
 * Tests cover empty-state diagnostics, interleaved push ordering, size and
 * remaining counters, peek fallbacks, pop cursor movement, clear reset,
 * overflow boundary protection, and underflow guard.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/macros.h"
#include "velo/task.h"
#include "velo/types.h"

#include "unity.h"

/* ========================================================================== */
/* Test task type                                                             */
/* ========================================================================== */

typedef struct {
    int container_type;
    int depth;
} mock_data_t;

typedef struct {
    struct velo_task_header header;
    uintptr_t *state_base;
    uintptr_t *state_top;
    uintptr_t *state_max;
    mock_data_t *data_base;
    mock_data_t *data_top;
    mock_data_t *data_max;
} mock_task_t;

/* ========================================================================== */
/* Simulation helpers — macros with `return` must live in their own fns     */
/* ========================================================================== */

static velo_task_status_t
push_interleaved(mock_task_t *task)
{
    uintptr_t s1 = 444, s2 = 555;
    mock_data_t d1 = {.container_type = 1, .depth = 10};
    mock_data_t d2 = {.container_type = 2, .depth = 20};
    VELO_MULTI_STACK_PUSH(task, state, s1);
    VELO_MULTI_STACK_PUSH(task, data, d1);
    VELO_MULTI_STACK_PUSH(task, state, s2);
    VELO_MULTI_STACK_PUSH(task, data, d2);
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
push_state_overflow(mock_task_t *task)
{
    uintptr_t dummy = 99;
    for (int i = 0; i < 4; i++) {
        VELO_MULTI_STACK_PUSH(task, state, dummy);
    }
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
pop_data_once(mock_task_t *task)
{
    VELO_MULTI_STACK_POP(task, data);
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* setUp / tearDown                                                           */
/* ========================================================================== */

#define STACK_CAP 3

static mock_task_t g_task;
static uintptr_t *g_state_mem;
static mock_data_t *g_data_mem;

void
setUp(void)
{
    g_state_mem = malloc(sizeof(uintptr_t) * STACK_CAP);
    g_data_mem = malloc(sizeof(mock_data_t) * STACK_CAP);
    memset(&g_task, 0, sizeof(g_task));
    g_task.state_base = g_state_mem;
    g_task.state_top = g_state_mem;
    g_task.state_max = g_state_mem + STACK_CAP;
    g_task.data_base = g_data_mem;
    g_task.data_top = g_data_mem;
    g_task.data_max = g_data_mem + STACK_CAP;
}

void
tearDown(void)
{
    free(g_state_mem);
    free(g_data_mem);
    g_state_mem = NULL;
    g_data_mem = NULL;
}

/* ========================================================================== */
/* Empty state                                                                */
/* ========================================================================== */

void
test_empty_state_is_empty(void)
{
    TEST_ASSERT_TRUE(VELO_MULTI_STACK_IS_EMPTY(&g_task, state));
    TEST_ASSERT_TRUE(VELO_MULTI_STACK_IS_EMPTY(&g_task, data));
}

void
test_empty_state_not_full(void)
{
    TEST_ASSERT_FALSE(VELO_MULTI_STACK_FULL(&g_task, state));
}

void
test_empty_state_size_zero(void)
{
    TEST_ASSERT_EQUAL_size_t(0, VELO_MULTI_STACK_SIZE(&g_task, state));
}

void
test_empty_state_capacity(void)
{
    TEST_ASSERT_EQUAL_size_t(STACK_CAP,
                             VELO_MULTI_STACK_CAPACITY(&g_task, state));
}

void
test_empty_state_remaining(void)
{
    TEST_ASSERT_EQUAL_size_t(STACK_CAP,
                             VELO_MULTI_STACK_REMAINING(&g_task, state));
}

void
test_peek_val_empty_returns_fallback(void)
{
    TEST_ASSERT_EQUAL_UINT(123, VELO_MULTI_STACK_PEEK_VAL(&g_task, state, 123));
}

void
test_peek_ptr_empty_returns_null(void)
{
    TEST_ASSERT_NULL(VELO_MULTI_STACK_PEEK_PTR(&g_task, data, NULL));
}

/* ========================================================================== */
/* Push (interleaved)                                                         */
/* ========================================================================== */

void
test_push_interleaved_returns_success(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, push_interleaved(&g_task));
}

void
test_push_interleaved_not_empty(void)
{
    push_interleaved(&g_task);
    TEST_ASSERT_FALSE(VELO_MULTI_STACK_IS_EMPTY(&g_task, state));
    TEST_ASSERT_FALSE(VELO_MULTI_STACK_IS_EMPTY(&g_task, data));
}

void
test_push_interleaved_size(void)
{
    push_interleaved(&g_task);
    TEST_ASSERT_EQUAL_size_t(2, VELO_MULTI_STACK_SIZE(&g_task, state));
    TEST_ASSERT_EQUAL_size_t(2, VELO_MULTI_STACK_SIZE(&g_task, data));
}

void
test_push_interleaved_remaining(void)
{
    push_interleaved(&g_task);
    TEST_ASSERT_EQUAL_size_t(1, VELO_MULTI_STACK_REMAINING(&g_task, state));
    TEST_ASSERT_EQUAL_size_t(1, VELO_MULTI_STACK_REMAINING(&g_task, data));
}

void
test_peek_val_state_top(void)
{
    push_interleaved(&g_task);
    uintptr_t top = VELO_MULTI_STACK_PEEK_VAL(&g_task, state, 0);
    TEST_ASSERT_EQUAL_UINT(555, top);
}

void
test_peek_val_data_top(void)
{
    push_interleaved(&g_task);
    mock_data_t top =
        VELO_MULTI_STACK_PEEK_VAL(&g_task, data, ((mock_data_t){0}));
    TEST_ASSERT_EQUAL_INT(20, top.depth);
    TEST_ASSERT_EQUAL_INT(2, top.container_type);
}

/* ========================================================================== */
/* Pop                                                                        */
/* ========================================================================== */

void
test_pop_returns_success(void)
{
    push_interleaved(&g_task);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, pop_data_once(&g_task));
}

void
test_pop_decrements_size(void)
{
    push_interleaved(&g_task);
    pop_data_once(&g_task);
    TEST_ASSERT_EQUAL_size_t(1, VELO_MULTI_STACK_SIZE(&g_task, data));
    TEST_ASSERT_EQUAL_size_t(2, VELO_MULTI_STACK_REMAINING(&g_task, data));
}

void
test_pop_exposes_lower_frame(void)
{
    push_interleaved(&g_task);
    pop_data_once(&g_task);
    mock_data_t lower =
        VELO_MULTI_STACK_PEEK_VAL(&g_task, data, ((mock_data_t){0}));
    TEST_ASSERT_EQUAL_INT(10, lower.depth);
    TEST_ASSERT_EQUAL_INT(1, lower.container_type);
}

/* ========================================================================== */
/* Clear                                                                      */
/* ========================================================================== */

void
test_clear_resets_empty(void)
{
    push_interleaved(&g_task);
    VELO_MULTI_STACK_CLEAR(&g_task, state);
    TEST_ASSERT_TRUE(VELO_MULTI_STACK_IS_EMPTY(&g_task, state));
}

void
test_clear_resets_size(void)
{
    push_interleaved(&g_task);
    VELO_MULTI_STACK_CLEAR(&g_task, state);
    TEST_ASSERT_EQUAL_size_t(0, VELO_MULTI_STACK_SIZE(&g_task, state));
}

void
test_clear_resets_remaining(void)
{
    push_interleaved(&g_task);
    VELO_MULTI_STACK_CLEAR(&g_task, state);
    TEST_ASSERT_EQUAL_size_t(STACK_CAP,
                             VELO_MULTI_STACK_REMAINING(&g_task, state));
}

/* ========================================================================== */
/* Overflow                                                                   */
/* ========================================================================== */

void
test_overflow_returns_failure(void)
{
    /* Cap is 3; pushing 4 items triggers the boundary guard on the 4th */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          push_state_overflow(&g_task));
}

void
test_overflow_sets_error_code(void)
{
    push_state_overflow(&g_task);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_STACK_OVERFLOW,
                          velo_task_exception(&g_task.header)->error_code);
}

void
test_overflow_stack_full_flag(void)
{
    push_state_overflow(&g_task);
    TEST_ASSERT_TRUE(VELO_MULTI_STACK_FULL(&g_task, state));
    TEST_ASSERT_EQUAL_size_t(0, VELO_MULTI_STACK_REMAINING(&g_task, state));
}

/* ========================================================================== */
/* Underflow                                                                  */
/* ========================================================================== */

void
test_underflow_returns_failure(void)
{
    /* data stack is empty from setUp; popping triggers the guard */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, pop_data_once(&g_task));
}

void
test_underflow_sets_error_code(void)
{
    pop_data_once(&g_task);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_STACK_UNDERFLOW,
                          velo_task_exception(&g_task.header)->error_code);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_empty_state_is_empty);
    RUN_TEST(test_empty_state_not_full);
    RUN_TEST(test_empty_state_size_zero);
    RUN_TEST(test_empty_state_capacity);
    RUN_TEST(test_empty_state_remaining);
    RUN_TEST(test_peek_val_empty_returns_fallback);
    RUN_TEST(test_peek_ptr_empty_returns_null);

    RUN_TEST(test_push_interleaved_returns_success);
    RUN_TEST(test_push_interleaved_not_empty);
    RUN_TEST(test_push_interleaved_size);
    RUN_TEST(test_push_interleaved_remaining);
    RUN_TEST(test_peek_val_state_top);
    RUN_TEST(test_peek_val_data_top);

    RUN_TEST(test_pop_returns_success);
    RUN_TEST(test_pop_decrements_size);
    RUN_TEST(test_pop_exposes_lower_frame);

    RUN_TEST(test_clear_resets_empty);
    RUN_TEST(test_clear_resets_size);
    RUN_TEST(test_clear_resets_remaining);

    RUN_TEST(test_overflow_returns_failure);
    RUN_TEST(test_overflow_sets_error_code);
    RUN_TEST(test_overflow_stack_full_flag);

    RUN_TEST(test_underflow_returns_failure);
    RUN_TEST(test_underflow_sets_error_code);

    return UNITY_END();
}
