/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_tensor_conv.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the tensor conveniences of the surface census (gitea #1895): `abs`, the
 * `-1` extent of `reshape`, `flatten()` and `tolist()`.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/tensor_conv.velo, the shared helpers in
 * lang_typecheck_harness.c. The run-time answers are pinned by
 * test_lang_codegen_tensor_conv.c on both backends.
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

void
test_tc_conv_accepted(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "conv_ok"));
}

void
test_tc_conv_refused(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"conv_abs_takes_no_arguments", "abs() takes no arguments"},
        {"conv_abs_of_list_refused", "abs() cannot take"},
        {"conv_reshape_two_inferred", "reshape allows only one -1 extent"},
        {"conv_reshape_inferred_not_divisible", "reshape's -1 cannot make"},
        {"conv_reshape_inferred_run_time_source",
         "reshape's -1 needs a statically shaped source"},
        {"conv_reshape_inferred_run_time_other",
         "reshape's -1 needs every other extent constant"},
        {"conv_reshape_inferred_overflowing_extents",
         "reshape's -1 cannot make"},
        {"conv_flatten_run_time_source",
         "flatten() needs a statically shaped source"},
        {"conv_flatten_bracket_refused", "flatten() takes no bracket"},
        {"conv_tolist_rank2_refused", "tolist() needs a rank-1 tensor"},
        {"conv_tolist_takes_no_arguments", "tolist() takes no arguments"},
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
    RUN_TEST(test_tc_conv_accepted);
    RUN_TEST(test_tc_conv_refused);
    return UNITY_END();
}
