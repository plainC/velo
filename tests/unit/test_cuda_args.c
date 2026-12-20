/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cuda_args.c
 * @brief The `cuda` module's argument-cell helper (velo/cuda_args.h, gitea
 *        #426 DEC-CUDA-1 / DEC-CUDA-5) -- no GPU needed: it is plain memory.
 *
 * What cuLaunchKernel reads is `params[i]` dereferenced as the kernel's i-th
 * parameter type, so the pins read the block back EXACTLY that way.
 */

#include <stdint.h>
#include <string.h>

#include "velo/cuda_args.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* params[i] points at cell i, and each setter's value reads back through it
 * at the kernel parameter's own C type. */
void
test_cuda_args_params_point_at_cells(void)
{
    velo_cuda_args_t *a = velo_cuda_args_create(4);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(1,
                          velo_cuda_args_set_u64(a, 0, 0x8000000000000123ULL));
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_i32(a, 1, -42));
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_f32(a, 2, 1.5f));
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_f64(a, 3, -0.25));
    void **p = velo_cuda_args_params(a);
    TEST_ASSERT_NOT_NULL(p);
    for (int64_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_PTR(velo_cuda_args_cell(a, i), p[i]);
    }
    TEST_ASSERT_TRUE(*(const uint64_t *)p[0] == 0x8000000000000123ULL);
    TEST_ASSERT_EQUAL_INT32(-42, *(const int32_t *)p[1]);
    TEST_ASSERT_TRUE(*(const float *)p[2] == 1.5f);
    TEST_ASSERT_TRUE(*(const double *)p[3] == -0.25);
    velo_cuda_args_destroy(a);
}

/* A cell is an out slot: a C function stores a `const char *` through it
 * and velo_cuda_args_cstr reads it back; a NULL store reads as "". */
void
test_cuda_args_cell_is_a_cstr_out(void)
{
    velo_cuda_args_t *a = velo_cuda_args_create(1);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_STRING("", velo_cuda_args_cstr(a, 0));
    const char **slot = (const char **)velo_cuda_args_cell(a, 0);
    *slot = "an error";
    TEST_ASSERT_EQUAL_STRING("an error", velo_cuda_args_cstr(a, 0));
    *slot = NULL;
    TEST_ASSERT_EQUAL_STRING("", velo_cuda_args_cstr(a, 0));
    int handle = 7;
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_ptr(a, 0, &handle));
    TEST_ASSERT_EQUAL_PTR(&handle, *(void **)velo_cuda_args_cell(a, 0));
    velo_cuda_args_destroy(a);
}

/* The cells from cell(0) onward are a C array of pointers: a function that
 * fills `void *out[n]` there (clGetPlatformIDs) is read back by
 * velo_cuda_args_ptr, element i in cell i. */
void
test_cuda_args_cells_are_a_pointer_array(void)
{
    velo_cuda_args_t *a = velo_cuda_args_create(3);
    TEST_ASSERT_NOT_NULL(a);
    int h[3] = {0, 0, 0};
    void **arr = (void **)velo_cuda_args_cell(a, 0);
    for (int i = 0; i < 3; i++) {
        arr[i] = &h[i];
    }
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_PTR(&h[i], velo_cuda_args_ptr(a, i));
    }
    TEST_ASSERT_NULL(velo_cuda_args_ptr(a, 3));
    TEST_ASSERT_NULL(velo_cuda_args_ptr(NULL, 0));
    velo_cuda_args_destroy(a);
}

/* Out of range changes nothing: create refuses, setters answer 0, readers
 * answer their zero; destroy is NULL-safe. */
void
test_cuda_args_bounds(void)
{
    TEST_ASSERT_NULL(velo_cuda_args_create(0));
    TEST_ASSERT_NULL(velo_cuda_args_create(-1));
    TEST_ASSERT_NULL(velo_cuda_args_create(VELO_CUDA_ARGS_MAX + 1));
    velo_cuda_args_t *a = velo_cuda_args_create(2);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_INT(0, velo_cuda_args_set_u64(a, 2, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_cuda_args_set_i32(a, -1, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_cuda_args_set_f32(NULL, 0, 1.0f));
    TEST_ASSERT_NULL(velo_cuda_args_cell(a, 2));
    TEST_ASSERT_EQUAL_STRING("", velo_cuda_args_cstr(a, 5));
    TEST_ASSERT_NULL(velo_cuda_args_params(NULL));
    velo_cuda_args_destroy(a);
    velo_cuda_args_destroy(NULL);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cuda_args_params_point_at_cells);
    RUN_TEST(test_cuda_args_cell_is_a_cstr_out);
    RUN_TEST(test_cuda_args_cells_are_a_pointer_array);
    RUN_TEST(test_cuda_args_bounds);
    return UNITY_END();
}
