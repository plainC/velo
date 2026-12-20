/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_tensor_nn.c
 * @brief The neural-network tensor kernels (gitea #956 K1, #1706) on both
 *        backends: tests/lang_cases/codegen/99_tensor_nn.velo by hand and
 *        99_tensor_nn_goldens.velo against the binary64 references
 *        tools/tensor_nn_goldens.py writes.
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
test_nn_goldens(void)
{
    static const char *const cases[] = {
        "nn_golden_erf_f64",
        "nn_golden_erf_f32",
        "nn_golden_gelu_f64",
        "nn_golden_gelu_f32",
        "nn_golden_gelu_tanh_f64",
        "nn_golden_gelu_tanh_f32",
        "nn_golden_softmax_rows_f64",
        "nn_golden_softmax_rows_f32",
        "nn_golden_softmax_cols_f64",
        "nn_golden_softmax_causal_f64",
        "nn_golden_softmax_special_f64",
        "nn_golden_layer_norm_bert_f64",
        "nn_golden_layer_norm_default_f32",
        "nn_golden_rms_norm_default_f64",
        "nn_golden_rms_norm_f32",
        "nn_golden_select_f64",
        "nn_golden_select_f32",
        "nn_golden_normalize_f64",
        "nn_golden_normalize_eps_f32",
        "nn_golden_matvec_f64",
        "nn_golden_matvec_f32",
        "nn_golden_sqrt_f64",
        "nn_golden_sqrt_f32",
        "nn_golden_log2_f64",
        "nn_golden_log2_f32",
        "nn_golden_log10_f64",
        "nn_golden_log10_f32",
        "nn_golden_log1p_f64",
        "nn_golden_log1p_f32",
        "nn_golden_expm1_f64",
        "nn_golden_expm1_f32",
        "nn_golden_exp2_f64",
        "nn_golden_exp2_f32",
        "nn_golden_sin_f64",
        "nn_golden_sin_f32",
        "nn_golden_cos_f64",
        "nn_golden_cos_f32",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_codegen_out(cases[i], "0\n");
    }
    assert_codegen_out("nn_golden_take_f64", "0 7\n");
    assert_codegen_out("nn_golden_take_f32", "0 7\n");
}

/* `erf()` and `gelu()`: the scalar agreement, fusion, views, the half
 * formats and the empty tensor. */
void
test_nn_erf_gelu(void)
{
    assert_codegen_out("nn_erf_gelu_match_scalar_math", "0\n");
    assert_codegen_out("nn_gelu_fused_chain", "0 0\n");
    assert_codegen_out("nn_gelu_views",
                       "-0.0455002635717392 2.995950222015381 "
                       "-0.15865525603294373 0.8427007794380188 "
                       "0.9999778866767883\n");
    assert_codegen_out("nn_erf_gelu_half_formats",
                       "0.5205078125 -0.9228515625 0.9951171875 0.345703125 "
                       "-0.132080078125 1.9541015625\n"
                       "0.51953125 -0.921875 0.99609375 0.345703125 "
                       "-0.1318359375 1.953125\n");
    assert_codegen_out("nn_gelu_empty", "0 0\n");
}

/* `gelu(approximate=...)`: "none" is the exact form, "tanh" GPT-2's, alone
 * and fused. */
void
test_nn_gelu_tanh(void)
{
    assert_codegen_out("nn_gelu_tanh_forms", "0\n");
}

/* `softmax`: the shapes and views, the causal mask, empty tensors, and the
 * two run-time faults, positioned on both backends. */
void
test_nn_softmax(void)
{
    assert_codegen_out("nn_softmax_shapes",
                       "0.09003057330846786 0.2447284758090973 "
                       "0.6652409434318542\n"
                       "0.01587623916566372 0.8668133616447449 "
                       "0.8668133616447449 0.11731042712926865 "
                       "0.8668133616447449\n");
    assert_codegen_out("nn_softmax_causal",
                       "1 0 0.2689414322376251 0.7310585975646973 0 "
                       "0.8668133616447449\n"
                       "0.3333333432674408 0.3333333432674408 0 0.25\n");
    assert_codegen_out("nn_softmax_empty", "0 2 2\n");
    assert_fault_position("nn_softmax_bad_axis_faults",
                          "p = s.softmax(axis=ax)");
    assert_fault_position("nn_softmax_causal_tall_faults",
                          "p = s.softmax(axis=1, causal=True)");
    assert_fault_position("nn_softmax_causal_axis0_faults",
                          "p = s.softmax(axis=ax, causal=True)");
    assert_codegen_out("nn_softmax_keyword_order",
                       "causal\naxis\naxis\ncausal\ncausal\naxis\naxis\n"
                       "0 0.5 0.5 2\n");
}

/* `layer_norm` / `rms_norm`: views as receiver and scale, empty tensors, and
 * a scale of the wrong run-time length, positioned on both backends. */
void
test_nn_norm(void)
{
    assert_codegen_out("nn_norm_shapes",
                       "-1.0805789232254028 3.1456210613250732 "
                       "3.1456258296966553 -0.8783100247383118 "
                       "-0.4391550123691559\n");
    assert_codegen_out("nn_norm_empty", "0 2\n");
    assert_fault_position("nn_norm_scale_length_faults", "p = x.rms_norm(g)");
    assert_codegen_out("nn_rms_norm_default_eps_formats",
                       "0.032012939453125 0.01129150390625 "
                       "1.6457493305206299\n");
    assert_codegen_out("nn_norm_operand_order",
                       "recv\ng\nb\neps\nrecv\ng\neps\n2 2\n");
}

/* `take(ids)`: shapes, formats, a view, run-time and empty ids, and the
 * two out-of-range faults, positioned on both backends. */
void
test_nn_take(void)
{
    assert_codegen_out("nn_take_shapes", "3.25 3.75 1.75 9 7 3.5 0 3\n");
    assert_fault_position_msg("nn_take_out_of_range_faults", "e = w.take(ids)",
                              "index out of range");
    assert_fault_position("nn_take_negative_out_of_range_faults",
                          "e = w.take(ids)");
}

/* `max()`, `argmax()`, `top_k(k)`, `normalize()`: ranks, views, integer
 * extremes, and the empty and out-of-range faults, positioned (with their
 * text) on both backends. */
void
test_nn_select(void)
{
    assert_codegen_out("nn_select_shapes",
                       "7 1 2 [2, 0]\n"
                       "9223372036854775807 1 [1, 0] 255 2\n"
                       "0.6000000238418579 0.800000011920929\n");
    assert_fault_position_msg("nn_max_empty_faults", "m = a.max()",
                              "max() or argmax() of an empty tensor");
    assert_fault_position("nn_argmax_empty_faults", "m = a.argmax()");
    assert_fault_position_msg(
        "nn_top_k_range_faults", "got = a.top_k(k)",
        "top_k(): k must be between 0 and the tensor's length");
    assert_fault_position_msg(
        "nn_top_k_negative_faults", "got = a.top_k(k)",
        "top_k(): k must be between 0 and the tensor's length");
}

/* `sqrt`, `log2`, `log10`, `log1p`, `expm1`, `exp2`, `sin` and `cos` (gitea
 * #1889): the scalar agreement, exact values, IEEE's domain answers, fusion,
 * views, the half formats and the empty tensor. */
void
test_nn_libm_rows(void)
{
    assert_codegen_out("nn_libm_match_scalar_math", "0\n");
    assert_codegen_out("nn_libm_exact_values",
                       "2 0 3 256 1\n0 0 0 1\nTrue True True\n");
    assert_codegen_out("nn_libm_domain_edges", "nan 0 inf nan -0\n"
                                               "nan -inf inf nan -inf\n"
                                               "-inf 0 inf nan\n"
                                               "True False False\n"
                                               "inf 0 inf -1\n");
    assert_codegen_out("nn_libm_fused_chain", "0 0 2.345207879911715\n");
    assert_codegen_out("nn_libm_views", "0 2.2360680103302 1 8 32\n");
    assert_codegen_out("nn_libm_half_formats",
                       "0.70703125 1.4140625 3 -1 1 3.169921875\n"
                       "0.70703125 1.4140625 3 -1 1 3.171875\n");
    assert_codegen_out("nn_libm_empty", "0 0 0 0\n");
}

/* The armed numerical guard faults a nan the kernel stores, at the call's
 * statement, on both backends. */
void
test_nn_libm_armed_guard(void)
{
    assert_fault_position_msg("nn_sqrt_negative_faults_when_armed",
                              "r = t.sqrt()",
                              "NaN stored into an Array element");
}

/* A rank-1 operand against a rank-2 one, numpy's rule: every operator,
 * both orders, an outer shape, views, run-time extents, and a run-time length
 * mismatch positioned on both backends. */
void
test_nn_bcast(void)
{
    assert_codegen_out("nn_bcast_rank1_onto_rank2",
                       "0.5 7.5 6 2.5 0.8333333134651184 2\n"
                       "102.5 0.5 15 5.5 3.5 7 2\n"
                       "9 4 3\n");
    assert_fault_position_msg("nn_bcast_length_faults", "y = x + b",
                              "tensor shapes disagree");
}

/* `[M, K] @ [K]`: both spellings, views, a strided vector, run-time and
 * empty extents, and a run-time inner mismatch positioned on both
 * backends. */
void
test_nn_matvec(void)
{
    assert_codegen_out("nn_matvec_shapes", "3 10 32 54 54 32.5 10 10 30 0 0\n");
    assert_fault_position_msg("nn_matvec_inner_faults", "y = m.matmul(v)",
                              "tensor shapes disagree");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_nn_goldens);
    RUN_TEST(test_nn_erf_gelu);
    RUN_TEST(test_nn_gelu_tanh);
    RUN_TEST(test_nn_softmax);
    RUN_TEST(test_nn_norm);
    RUN_TEST(test_nn_take);
    RUN_TEST(test_nn_select);
    RUN_TEST(test_nn_libm_rows);
    RUN_TEST(test_nn_libm_armed_guard);
    RUN_TEST(test_nn_bcast);
    RUN_TEST(test_nn_matvec);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
