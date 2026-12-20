/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_limits.c
 * @brief The language's fixed limits (velo/lang/lang_limits.h) are checker
 * errors at the source position: a program AT each limit is accepted and one
 * past it refused with the limit named (gitea #1875).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/limits.velo.
 */

#include <stddef.h>

#include "lang_typecheck_harness.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Each limit accepts a program exactly at it. */
void
test_tc_limits_accepted_at_the_limit(void)
{
    static const char *const rows[] = {
        "limit_select_arms_32_ok",   "limit_defers_32_ok",
        "limit_defers_scoped_32_ok", "limit_defers_32_txn_ok",
        "limit_method_params_32_ok", "limit_lambda_captures_32_ok",
        "limit_task_params_16_ok",
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", rows[i]), rows[i]);
    }
}

/* One past each limit is refused with a message naming it. */
void
test_tc_limits_refused_past_the_limit(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"limit_select_arms_33_rejected", "a select takes at most 32 arms"},
        {"limit_defers_33_rejected",
         "at most 32 defer blocks may be armed at once in one body"},
        {"limit_defers_scoped_33_rejected",
         "at most 32 defer blocks may be armed at once in one body"},
        {"limit_method_params_33_rejected",
         "method 'm' has too many parameters (at most 32)"},
        {"limit_lambda_captures_33_rejected",
         "a lambda captures at most 32 variables"},
        {"limit_task_params_17_rejected", "task 'f' has too many parameters"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_limits_accepted_at_the_limit);
    RUN_TEST(test_tc_limits_refused_past_the_limit);
    return UNITY_END();
}
