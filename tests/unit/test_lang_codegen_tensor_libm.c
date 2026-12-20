/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_tensor_libm.c
 * @brief The libm rows of the tensor surface census (gitea #1890, #1891) on
 * both backends: tests/lang_cases/codegen/99_tensor_libm.velo by hand and
 *        99_tensor_libm_goldens.velo against the binary64 references
 *        tools/tensor_libm_goldens.py writes.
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

/* Every generated golden case prints its count of elements out of
 * tolerance. */
void
test_libm_goldens(void)
{
    static const char *const cases[] = {
        "tl_golden_tan_f64",      "tl_golden_tan_f32",
        "tl_golden_asin_f64",     "tl_golden_asin_f32",
        "tl_golden_acos_f64",     "tl_golden_acos_f32",
        "tl_golden_atan_f64",     "tl_golden_atan_f32",
        "tl_golden_sinh_f64",     "tl_golden_sinh_f32",
        "tl_golden_cosh_f64",     "tl_golden_cosh_f32",
        "tl_golden_floor_f64",    "tl_golden_floor_f32",
        "tl_golden_ceil_f64",     "tl_golden_ceil_f32",
        "tl_golden_trunc_f64",    "tl_golden_trunc_f32",
        "tl_golden_rsqrt_f64",    "tl_golden_rsqrt_f32",
        "tl_golden_square_f64",   "tl_golden_square_f32",
        "tl_golden_sign_f64",     "tl_golden_sign_f32",
        "tl_golden_round_f64",    "tl_golden_round_f32",
        "tl_golden_silu_f64",     "tl_golden_silu_f32",
        "tl_golden_softplus_f64", "tl_golden_softplus_f32",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_codegen_out(cases[i], "0\n");
    }
}

/* The rows by hand: the scalar agreement, exact values, domain edges, fusion,
 * views, the half formats and the empty tensor. */
void
test_libm_rows(void)
{
    assert_codegen_out("tl_match_scalar_math", "0\n");
    assert_codegen_out("tl_exact_values", "-3 2 -1 0 3 -0\n"
                                          "-2 3 -0 1 3 -0\n"
                                          "-2 2 -0 0 3 -0\n"
                                          "0 0 0 0 1\n");
    assert_codegen_out("tl_domain_edges", "False False False False\n"
                                          "False False True True\n"
                                          "inf -inf inf inf inf\n"
                                          "inf -inf inf -inf\n");
    assert_codegen_out("tl_fused_chain", "0 0 3\n");
    assert_codegen_out("tl_views", "-3 2 -2 1 3\n");
    assert_codegen_out("tl_half_formats",
                       "0 1 -3 0.463623046875 0.98291015625 -1.1904296875\n"
                       "0 1 -3 0.462890625 0.984375 -1.1875\n");
    assert_codegen_out("tl_empty", "0 0 0 0\n");
    assert_codegen_out("tl3_match_scalar_math", "0\n");
    assert_codegen_out("tl3_exact_values", "0 2 2 4 -0 -2 -2 3\n"
                                           "-1 0 1 1 0\n"
                                           "9 0 16 0.0625 0\n"
                                           "0.5 2 0.2\n"
                                           "0 30 True\n");
    assert_codegen_out("tl3_domain_edges", "False inf 0 False False\n"
                                           "1 -1 False\n"
                                           "1 inf inf\n"
                                           "inf -inf False\n"
                                           "inf False False\n"
                                           "inf 0 False\n");
    assert_codegen_out("tl3_fused_chain", "0 0.8944271909999159 1\n");
    assert_codegen_out("tl3_views", "-2 2 -2 0.25 6.25\n");
    assert_codegen_out("tl3_half_formats",
                       "0 2 -2 0.311279296875 1.2265625 -0.189697265625\n"
                       "0 2 -2 0.97265625 1.703125 0.0791015625\n");
    assert_codegen_out("tl3_empty", "0 0 0 0 0 0\n");
}

/* The armed numerical guard faults a nan the kernel stores, at the call's
 * statement, on both backends. */
void
test_libm_armed_guard(void)
{
    assert_fault_position_msg("tl_asin_domain_faults_when_armed",
                              "r = t.asin()",
                              "NaN stored into an Array element");
    assert_fault_position_msg("tl3_rsqrt_negative_faults_when_armed",
                              "r = t.rsqrt()",
                              "NaN stored into an Array element");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_libm_goldens);
    RUN_TEST(test_libm_rows);
    RUN_TEST(test_libm_armed_guard);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
