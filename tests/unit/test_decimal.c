/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_decimal.c
 * @brief velo/decimal.h: the grammar every VELO_* count is read with.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/decimal.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

void
test_digits_parse(void)
{
    static const char *const text[] = {"0", "7", "007", "4096", "4294967295"};
    static const uint32_t want[] = {0, 7, 7, 4096, UINT32_MAX};
    for (size_t i = 0; i < sizeof text / sizeof text[0]; i++) {
        uint32_t v = 99;
        TEST_ASSERT_TRUE_MESSAGE(velo_parse_decimal(text[i], &v), text[i]);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(want[i], v, text[i]);
    }
}

void
test_anything_else_is_malformed_and_leaves_the_output(void)
{
    static const char *const bad[] = {"",   "-", "-1",  "+1",   " 1",  "1 ",
                                      "1x", "x", "1.5", "0x10", "\t1", "1\n"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        uint32_t v = 7;
        TEST_ASSERT_FALSE_MESSAGE(velo_parse_decimal(bad[i], &v), bad[i]);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(7, v, bad[i]);
    }
    uint32_t v = 7;
    TEST_ASSERT_FALSE(velo_parse_decimal(NULL, &v));
}

void
test_a_huge_value_saturates_instead_of_wrapping(void)
{
    uint32_t v = 0;
    TEST_ASSERT_TRUE(velo_parse_decimal("4294967296", &v));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, v);
    TEST_ASSERT_TRUE(velo_parse_decimal("18446744073709551617", &v));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, v);
    TEST_ASSERT_TRUE(
        velo_parse_decimal("99999999999999999999999999999999999999", &v));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, v);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_digits_parse);
    RUN_TEST(test_anything_else_is_malformed_and_leaves_the_output);
    RUN_TEST(test_a_huge_value_saturates_instead_of_wrapping);
    return UNITY_END();
}
