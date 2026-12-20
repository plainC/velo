/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_autograd_rows.c
 * @brief The `@grad` VJP rows of the tensor surface census (gitea #1896) on
 *        both backends: `erf`, `gelu`, `mean`, `sum(axis=)`, `mean(axis=)` and
 *        the libm rows, from tests/lang_cases/codegen/99_autograd_rows.velo.
 *
 * Each case differentiates a loss and compares the gradient with a central
 * finite difference or a closed form, and returns 1 on success: the VM and the
 * compiled C must both answer 1. One of the test_lang_codegen_* binaries: the
 * shared harness is lang_codegen_harness.c.
 */

#include <stddef.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_autograd_rows(void)
{
    assert_codegen_loaded_pure("grad_erf_fd");
    assert_case_vm_int("grad_erf_fd", 1);
    assert_codegen_loaded_pure("grad_gelu_fd");
    assert_case_vm_int("grad_gelu_fd", 1);
    assert_codegen_loaded_pure("grad_sqrt_fd");
    assert_case_vm_int("grad_sqrt_fd", 1);
    assert_codegen_loaded_pure("grad_log2_fd");
    assert_case_vm_int("grad_log2_fd", 1);
    assert_codegen_loaded_pure("grad_log10_fd");
    assert_case_vm_int("grad_log10_fd", 1);
    assert_codegen_loaded_pure("grad_log1p_fd");
    assert_case_vm_int("grad_log1p_fd", 1);
    assert_codegen_loaded_pure("grad_expm1_fd");
    assert_case_vm_int("grad_expm1_fd", 1);
    assert_codegen_loaded_pure("grad_exp2_fd");
    assert_case_vm_int("grad_exp2_fd", 1);
    assert_codegen_loaded_pure("grad_sin_fd");
    assert_case_vm_int("grad_sin_fd", 1);
    assert_codegen_loaded_pure("grad_cos_fd");
    assert_case_vm_int("grad_cos_fd", 1);
    assert_codegen_loaded_pure("grad_mean_fd");
    assert_case_vm_int("grad_mean_fd", 1);
    assert_codegen_loaded_pure("grad_mean_rank2_fd");
    assert_case_vm_int("grad_mean_rank2_fd", 1);
    assert_codegen_loaded_pure("grad_sum_axis0_fd");
    assert_case_vm_int("grad_sum_axis0_fd", 1);
    assert_codegen_loaded_pure("grad_sum_axis1_fd");
    assert_case_vm_int("grad_sum_axis1_fd", 1);
    assert_codegen_loaded_pure("grad_mean_axis_fd");
    assert_case_vm_int("grad_mean_axis_fd", 1);
    assert_codegen_loaded_pure("grad_mean_dynamic_extent_fd");
    assert_case_vm_int("grad_mean_dynamic_extent_fd", 1);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_autograd_rows);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
