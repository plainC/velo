/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_tensor_nn.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the neural-network tensor kernels (gitea #956 K1, #1706): erf, gelu and
 * its approximate= keyword, softmax, layer_norm, rms_norm, take, max, argmax,
 * top_k, normalize.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/tensor_nn.velo, the shared helpers in
 * lang_typecheck_harness.c. The run-time answers are pinned by
 * test_lang_codegen_tensor_nn.c on both backends.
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

/* `erf()` and `gelu()`: the shape of exp/log/sigmoid/tanh. */
void
test_tc_erf_gelu(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_gelu_int_dtype_refused", "'gelu()' is not defined for"},
        {"nn_erf_takes_no_arguments", "erf() takes no arguments"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_erf_gelu_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_kernel_names_free"));
}

/* `gelu`'s `approximate=` keyword: a string literal, "none" or "tanh". */
void
test_tc_gelu_approximate(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_gelu_approximate_bad_string",
         "approximate= is the string literal \"none\" or \"tanh\""},
        {"nn_gelu_approximate_not_literal",
         "approximate= is the string literal \"none\" or \"tanh\""},
        {"nn_gelu_positional_refused",
         "gelu() takes no arguments, or one 'approximate=' keyword"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_gelu_approximate_ok"));
}

/* `softmax`: rank 1 bare, rank 2 with `axis=`, `causal=` on rows only. */
void
test_tc_softmax(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_softmax_int_dtype_refused", "'softmax()' is not defined for"},
        {"nn_softmax_rank2_needs_axis", "needs 'axis='"},
        {"nn_softmax_axis_out_of_range",
         "axis must be 0 or 1 for a rank-2 tensor, got 2"},
        {"nn_softmax_positional_refused",
         "softmax() takes keyword arguments only"},
        {"nn_softmax_unknown_keyword", "softmax() has no keyword 'dim'"},
        {"nn_softmax_keyword_twice", "softmax() got 'axis=' twice"},
        {"nn_softmax_causal_rank1_refused",
         "causal= masks a rank-2 score matrix"},
        {"nn_softmax_causal_axis0_refused", "it needs axis=1"},
        {"nn_softmax_causal_not_bool", "causal= must be a bool, got int"},
        {"nn_softmax_causal_tall_refused",
         "a causal softmax needs no more rows than columns"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_softmax_ok"));
}

/* `layer_norm(g, b[, eps=])` / `rms_norm(g[, eps=])`. */
void
test_tc_norm(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_norm_int_dtype_refused", "'rms_norm()' is not defined for"},
        {"nn_layer_norm_needs_shift",
         "layer_norm() takes the scale and the shift"},
        {"nn_norm_scale_wrong_length",
         "rms_norm()'s scale has 2 elements, the last axis of"},
        {"nn_norm_scale_wrong_dtype",
         "rms_norm()'s scale must be a rank-1 tensor of"},
        {"nn_norm_eps_not_float", "eps= must be a float, got int"},
        {"nn_norm_unknown_keyword",
         "layer_norm()'s only keyword is one 'eps='"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_norm_ok"));
}

/* `take(ids)`: a List[int], any storage format. */
void
test_tc_take(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_take_ids_not_ints",
                          "take()'s ids must be a List[int], got List[float]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_take_needs_one_list",
                          "take() takes one List[int] of ids"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_take_ok"));
}

/* `max()`, `argmax()`, `top_k(k)`, `normalize([eps=])`. */
void
test_tc_select(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_top_k_rank2_refused", "top_k() ranks a rank-1 tensor"},
        {"nn_top_k_count_not_int", "top_k()'s count must be an int"},
        {"nn_max_takes_no_arguments", "max() takes no arguments"},
        {"nn_normalize_int_refused", "'normalize()' is not defined for"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_select_ok"));
}

/* The libm rows (gitea #1889) have the same shape. */
void
test_tc_libm_rows(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"nn_sqrt_int_dtype_refused", "'sqrt()' is not defined for"},
        {"nn_cos_int_dtype_refused", "'cos()' is not defined for"},
        {"nn_log1p_takes_no_arguments", "log1p() takes no arguments"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_libm_rows_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_libm_names_free"));
}

/* A rank-1 operand against a rank-2 one: numpy's rule for that pair. */
void
test_tc_bcast(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_bcast_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_bcast_last_axis_mismatch",
                          "Tensor[F32, [2, 3]] and Array[F32, 4] disagree on "
                          "axis 1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_bcast_rank3_refused",
                          "or a rank-1 tensor against a rank-2 one"));
}

/* The matrix-vector product: `[M, K] @ [K]` is `[M]`. */
void
test_tc_matvec(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "nn_matvec_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_matvec_inner_mismatch",
                          "matmul()'s inner dimensions must agree"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "nn_matvec_rank1_receiver",
                          "matmul() takes a rank-2 receiver"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_erf_gelu);
    RUN_TEST(test_tc_gelu_approximate);
    RUN_TEST(test_tc_softmax);
    RUN_TEST(test_tc_norm);
    RUN_TEST(test_tc_take);
    RUN_TEST(test_tc_select);
    RUN_TEST(test_tc_libm_rows);
    RUN_TEST(test_tc_bcast);
    RUN_TEST(test_tc_matvec);
    return UNITY_END();
}
