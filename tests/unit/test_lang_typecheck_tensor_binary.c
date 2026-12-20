/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_tensor_binary.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the binary rows of the tensor surface census (gitea #1892): `**`, `//`,
 * `%`, maximum and minimum; and the U16 storage format (u16_storage.velo).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/tensor_binary.velo, the shared helpers in
 * lang_typecheck_harness.c. The run-time answers are pinned by
 * test_lang_codegen_tensor_binary.c on both backends.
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
test_tc_binary_rows(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"tb_pow_integer_refused", "'**' is defined for float tensors only"},
        {"tb_pow_integer_scalar_refused",
         "'**' is defined for float tensors only"},
        {"tb_pow_tensor_exponent_refused", "'**' takes the tensor as its base"},
        {"tb_floordiv_float_into_int_refused", "needs an int, got float"},
        {"tb_mod_formats_must_agree", "needs one storage format"},
        {"tb_bitwise_still_refused",
         "only '+', '-', '*', '/', '//', '%' and '**' are defined for "
         "tensors"},
        {"tb_maximum_takes_one_operand",
         "maximum() takes one tensor or number"},
        {"tb_maximum_formats_must_agree", "needs one storage format"},
        {"tb_maximum_float_into_int_refused", "needs an int, got float"},
        {"tb_maximum_non_number_refused",
         "needs a tensor or a number on both sides"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tb_rows_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tb_names_free"));
}

/* The U16 storage format (u16_storage.velo): its elements read as `int`,
 * U32 stays reserved and the refusal lists U16, a float store is refused,
 * and the name is contextual. */
void
test_tc_u16_storage(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "u16_reads_as_int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "u16_u32_is_not_a_format",
                          "'U32' is not a storage format; an Array's element "
                          "format is one of F64, F32, F16, BF16, I64, I32, "
                          "I16, I8, U8, U16"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "u16_float_store_refused",
                          "cannot store float into Array[U16]"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "u16_name_is_contextual"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_binary_rows);
    RUN_TEST(test_tc_u16_storage);
    return UNITY_END();
}
