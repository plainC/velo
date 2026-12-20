/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_tensor_libm.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the libm rows of the tensor surface census (gitea #1890, #1891): tan, asin,
 * acos, atan, sinh, cosh, floor, ceil, trunc, rsqrt, square, sign, round, silu,
 * softplus.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/tensor_libm.velo, the shared helpers in
 * lang_typecheck_harness.c. The run-time answers are pinned by
 * test_lang_codegen_tensor_libm.c on both backends.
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
test_tc_libm_rows(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"tl_floor_int_dtype_refused", "'floor()' is not defined for"},
        {"tl_atan_int_dtype_refused", "'atan()' is not defined for"},
        {"tl_trunc_takes_no_arguments", "trunc() takes no arguments"},
        {"tl3_round_int_dtype_refused", "'round()' is not defined for"},
        {"tl3_sign_int_dtype_refused", "'sign()' is not defined for"},
        {"tl3_silu_takes_no_arguments", "silu() takes no arguments"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tl_rows_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tl_names_free"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tl3_names_free"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_libm_rows);
    return UNITY_END();
}
