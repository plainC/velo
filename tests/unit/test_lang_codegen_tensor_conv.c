/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_tensor_conv.c
 * @brief The tensor conveniences of the surface census (gitea #1895) on both
 *        backends: `abs`, `reshape[-1]`, `flatten()` and `tolist()`, from
 *        tests/lang_cases/codegen/99_tensor_conv.velo.
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stddef.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* `abs`: the float and integer arms, fusion, views, the half formats, the
 * empty tensor, and the scalar `abs` left alone. */
void
test_conv_abs(void)
{
    assert_codegen_out("conv_abs_float",
                       "2.5 0 3 0.3333333333333333 1e+300 0\n");
    assert_codegen_out(
        "conv_abs_int",
        "5 7 -128 0\n"
        "-9223372036854775808 4 200 0 128 -9223372036854775808\n");
    assert_codegen_out("conv_abs_fused_chain", "2 9 4 3\n16 45 0\n");
    assert_codegen_out("conv_abs_int_chain_narrow", "56 56 200\n");
    assert_codegen_out("conv_tolist_in_fstring", "2 3 2.5 7\n");
    assert_codegen_out("conv_abs_views", "4 1 3 4 2\n");
    assert_codegen_out("conv_abs_half_formats", "1.5 0.0999755859375 2.5 3\n");
    assert_codegen_out("conv_abs_empty", "0 0\n");
    assert_codegen_out("conv_abs_scalar_unchanged", "7 2.5 3\n");
}

/* The armed numerical guard faults a nan `abs` stores, at its statement. */
void
test_conv_abs_armed_guard(void)
{
    assert_fault_position_msg("conv_abs_nan_faults_when_armed", "r = abs(n)",
                              "NaN stored into an Array element");
}

/* `reshape[-1]` and `flatten()`. */
void
test_conv_reshape_flatten(void)
{
    assert_codegen_out("conv_reshape_infer",
                       "6 7.5 2.5\n0 7.5 2.5 7.5\n7.5 2.5\n");
    assert_codegen_out("conv_flatten", "0 2 10 12 6\n0 10 1 12\n9 0.5 4\n");
    assert_codegen_out("conv_flatten_aliases_source", "4.5\n");
    assert_fault_position_msg(
        "conv_flatten_transposed_faults", "f = m.transpose().flatten()",
        "reshape needs a contiguous source (a transposed view is not one)");
}

/* `tolist()`. */
void
test_conv_tolist(void)
{
    assert_codegen_out("conv_tolist", "3 1.5 2.75 3 95 -5\n4 8 0\n");
    assert_codegen_out("conv_tolist_half_and_view", "2.5 -0.5 7 0 9 3\n");
    assert_codegen_out("conv_tolist_empty", "0\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_conv_abs);
    RUN_TEST(test_conv_abs_armed_guard);
    RUN_TEST(test_conv_reshape_flatten);
    RUN_TEST(test_conv_tolist);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
