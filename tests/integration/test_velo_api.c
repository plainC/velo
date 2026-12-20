/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_velo_api.c
 * @brief Integration tests for the top-level velo_init / velo_shutdown API.
 */

#include "velo/engine.h"
#include "velo/utils/log.h"

#include "unity.h"

void
setUp(void)
{
    g_velo_log_stream = NULL;
    g_velo_running = 0;
}

void
tearDown(void)
{
    g_velo_running = 0;
    g_velo_log_stream = NULL;
}

void
test_init_sets_running_flag(void)
{
    velo_init();
    TEST_ASSERT_EQUAL_INT(1, g_velo_running);
    velo_shutdown();
}

void
test_shutdown_clears_running_flag(void)
{
    velo_init();
    velo_shutdown();
    TEST_ASSERT_EQUAL_INT(0, g_velo_running);
}

void
test_init_shutdown_cycle_is_repeatable(void)
{
    velo_init();
    velo_shutdown();
    TEST_ASSERT_EQUAL_INT(0, g_velo_running);
    velo_init();
    TEST_ASSERT_EQUAL_INT(1, g_velo_running);
    velo_shutdown();
    TEST_ASSERT_EQUAL_INT(0, g_velo_running);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_sets_running_flag);
    RUN_TEST(test_shutdown_clears_running_flag);
    RUN_TEST(test_init_shutdown_cycle_is_repeatable);
    return UNITY_END();
}
