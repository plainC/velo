/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_tensor_binary.c
 * @brief The binary rows of the tensor surface census (gitea #1892) on both
 *        backends: `**` (float tensors), `//`, `%` and the methods maximum /
 *        minimum. tests/lang_cases/codegen/99_tensor_binary.velo by hand and
 *        99_tensor_binary_goldens.velo against the binary64 references
 *        tools/tensor_binary_goldens.py writes; the U16 storage format
 *        (184_u16_storage.velo).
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
test_binary_goldens(void)
{
    static const char *const cases[] = {
        "tb_golden_pow_f64",       "tb_golden_pow_f32",
        "tb_golden_floordiv_f64",  "tb_golden_floordiv_f32",
        "tb_golden_mod_f64",       "tb_golden_mod_f32",
        "tb_golden_maximum_f64",   "tb_golden_maximum_f32",
        "tb_golden_minimum_f64",   "tb_golden_minimum_f32",
        "tb_golden_maximum_zeros", "tb_golden_minimum_zeros",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_codegen_out(cases[i], "0\n");
    }
}

/* The rows by hand: the scalar agreement, exact values, scalar operands,
 * broadcasting, the half and narrow formats, the empty tensor, a mixed chain
 * and views. */
void
test_binary_rows(void)
{
    assert_codegen_out("tb_match_scalar", "0\n");
    assert_codegen_out("tb_exact_values", "1024 3 64 1 -0.5\n"
                                          "-4 -4 -4 -4 10\n"
                                          "1 -1 0.5 -0.5 True\n"
                                          "-4 -4 3 3\n"
                                          "1 -1 -1 1\n");
    assert_codegen_out("tb_scalar_operands", "2.25 4 16 81\n"
                                             "2 3 -2\n"
                                             "0 -1 1 5\n"
                                             "1.5 0 1 1\n"
                                             "2 4 0 -2\n"
                                             "-3 2 3 2 93\n"
                                             "6 6 6 -5\n");
    assert_codegen_out("tb_broadcast_shapes", "1 4 27 4 25 216\n"
                                              "0 1 0 1\n"
                                              "0 0 1 0\n"
                                              "2 3 5 6\n"
                                              "1 3 1 3\n");
    assert_codegen_out("tb_half_and_narrow_formats",
                       "3.375 1 1 2\n"
                       "3.375 1 1 2\n"
                       "-128 14 0 2\n"
                       "-9223372036854775808 0\n");
    assert_codegen_out("tb_empty", "0 0 0 0\n0 0 0 0\n");
    assert_codegen_out("tb_chain_unfused", "0\n");
    assert_codegen_out("tb_view_operands", "1 4 46656\n5 0\n");
    assert_codegen_out("tb_operand_order", "pick 1\nbump 8\nbump 2\npick 3\n"
                                           "pick 4\nbump 5\n8 9 0 4\n");
}

/* A fused chain over I8 / I16 / I32 / U8 wraps every intermediate to its
 * format, so `relu()` reads what the unfused chain's stored step holds: each
 * row is the fused three elements, then the unfused three
 * (99_fused_narrow_int.velo). */
void
test_binary_fused_narrow_int_relu(void)
{
    assert_codegen_out("fused_narrow_int_relu",
                       "0 56 12 0 56 12\n"
                       "0 25536 12 0 25536 12\n"
                       "0 294967296 12 0 294967296 12\n"
                       "32 32 40 32 32 40\n"
                       "59 1 2 59 1 2\n");
}

/* A zero divisor is the scalar operator's fault, with the scalar's wording
 * (`//` is "division by zero", `%` is "modulo by zero"), at the statement. */
void
test_binary_zero_divisor_faults(void)
{
    assert_fault_position_msg("tb_div_zero_float_faults", "r = a // b",
                              "division by zero");
    assert_fault_position_msg("tb_div_zero_int_faults", "r = a // 0",
                              "division by zero");
    assert_fault_position_msg("tb_mod_zero_float_faults", "r = a % 0.0",
                              "modulo by zero");
    assert_fault_position_msg("tb_mod_zero_int_faults", "r = a % b",
                              "modulo by zero");
    assert_fault_position_msg("tb_mod_zero_scalar_left_faults", "r = 7 % b",
                              "modulo by zero");
}

/* The armed numerical guard faults a non-finite result the kernel stores,
 * a propagated nan included. */
void
test_binary_armed_guard(void)
{
    assert_fault_position_msg("tb_pow_overflow_faults_when_armed",
                              "r = t ** 400.0",
                              "Inf stored into an Array element");
    assert_fault_position_msg("tb_maximum_nan_faults_when_armed",
                              "r = t.maximum(1.0)",
                              "NaN stored into an Array element");
}

/* The U16 storage format (184_u16_storage.velo): a store wraps modulo 2^16
 * and a read zero-extends at every spelling, its byte image, elementwise
 * arithmetic fused and stored step by step, a struct of a rank-3 U16 tensor
 * across a call, a spawn, a channel and a sum, and the block contexts. */
void
test_binary_u16_storage(void)
{
    assert_codegen_out("u16_store_and_read", "40000 65535 0 65535 4464 7 6\n"
                                             "175541\n"
                                             "0 50000 50000\n"
                                             "65535 65536 65535\n"
                                             "2 3 4 60000 60000\n"
                                             "60000 1\n"
                                             "2 65535 4464\n"
                                             "175541\n");
    assert_codegen_out("u16_bytes", "409cffff0000\n"
                                    "3 40000 65535 1\n"
                                    "-25536 -1 0\n"
                                    "0000010200ff0000\n");
    assert_codegen_out("u16_arithmetic_wraps", "4464 33 12 4464 33 12\n"
                                               "15536 1 2\n"
                                               "15536 1 2 15536 1 2\n"
                                               "17920 272 35\n"
                                               "61000 1016 1005\n"
                                               "60000 17 7\n");
    assert_codegen_out("u16_crossings", "65535 40000\n"
                                        "105535\n"
                                        "40000 1\n"
                                        "16 8\n");
    assert_codegen_out("u16_block_contexts", "60000\n"
                                             "4464\n"
                                             "28928\n"
                                             "1\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_binary_goldens);
    RUN_TEST(test_binary_rows);
    RUN_TEST(test_binary_fused_narrow_int_relu);
    RUN_TEST(test_binary_zero_divisor_faults);
    RUN_TEST(test_binary_armed_guard);
    RUN_TEST(test_binary_u16_storage);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
