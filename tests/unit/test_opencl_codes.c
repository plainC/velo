/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_opencl_codes.c
 * @brief The `gpu.opencl` module's mirrored numbers and widths, pinned to the
 *        REAL <CL/cl.h> (gitea #1698) -- test_cuda_codes.c's posture.
 *
 * The CL_* values are MACROS, with no symbol for `@extern` to bind, so
 * src/velo/lang/stdlib/gpu/opencl.velo re-declares them as consts (and names
 * the error codes in `_code_name`); a copy that drifts would query the wrong
 * thing or misname an error, silently. The module also declares every
 * cl_int as an `i32`, every cl_uint / cl_bool as a `u32` and every size_t /
 * cl_bitfield as a `u64`, and stores a `cl_mem` and handle arrays in the
 * helper's cells (velo/cuda_args.h): each is a compile-time fact checked
 * here. Including velo/opencl.h also compiles its two macros. Dropped where
 * the headers are absent (tests/unit/CMakeLists.txt).
 */

#include <stddef.h>
#include <stdint.h>

#include "velo/cuda_args.h"
#include "velo/opencl.h"

#include "unity.h"

/* --- the consts in gpu/opencl.velo --------------------------------------- */
_Static_assert(CL_DEVICE_TYPE_GPU == 4, "gpu/opencl.velo: _device_type_gpu");
_Static_assert((CL_DEVICE_TYPE_CPU | CL_DEVICE_TYPE_ACCELERATOR) == 10,
               "gpu/opencl.velo: _device_type_other");
_Static_assert(CL_DEVICE_TYPE_CUSTOM == 16,
               "gpu/opencl.velo: _device_type_custom");
_Static_assert(CL_DEVICE_NAME == 4139, "gpu/opencl.velo: _device_name");
_Static_assert(CL_PLATFORM_NAME == 2306, "gpu/opencl.velo: _platform_name");
_Static_assert(CL_PROGRAM_BUILD_LOG == 4483,
               "gpu/opencl.velo: _program_build_log");
_Static_assert(CL_MEM_READ_WRITE == 1, "gpu/opencl.velo: _mem_read_write");
_Static_assert(CL_TRUE == 1, "gpu/opencl.velo: _true");
_Static_assert(CL_SUCCESS == 0, "gpu/opencl.velo: success is 0");

/* --- the names in _code_name ---------------------------------------------- */
_Static_assert(CL_DEVICE_NOT_FOUND == -1, "_code_name");
_Static_assert(CL_DEVICE_NOT_AVAILABLE == -2, "_code_name");
_Static_assert(CL_COMPILER_NOT_AVAILABLE == -3, "_code_name");
_Static_assert(CL_MEM_OBJECT_ALLOCATION_FAILURE == -4, "_code_name");
_Static_assert(CL_OUT_OF_RESOURCES == -5, "_code_name");
_Static_assert(CL_OUT_OF_HOST_MEMORY == -6, "_code_name");
_Static_assert(CL_BUILD_PROGRAM_FAILURE == -11, "_code_name");
_Static_assert(CL_INVALID_VALUE == -30, "_code_name");
_Static_assert(CL_INVALID_DEVICE == -33, "_code_name");
_Static_assert(CL_INVALID_CONTEXT == -34, "_code_name");
_Static_assert(CL_INVALID_COMMAND_QUEUE == -36, "_code_name");
_Static_assert(CL_INVALID_MEM_OBJECT == -38, "_code_name");
_Static_assert(CL_INVALID_PROGRAM == -44, "_code_name");
_Static_assert(CL_INVALID_PROGRAM_EXECUTABLE == -45, "_code_name");
_Static_assert(CL_INVALID_KERNEL_NAME == -46, "_code_name");
_Static_assert(CL_INVALID_KERNEL == -48, "_code_name");
_Static_assert(CL_INVALID_ARG_INDEX == -49, "_code_name");
_Static_assert(CL_INVALID_ARG_VALUE == -50, "_code_name");
_Static_assert(CL_INVALID_ARG_SIZE == -51, "_code_name");
_Static_assert(CL_INVALID_KERNEL_ARGS == -52, "_code_name");
_Static_assert(CL_INVALID_WORK_DIMENSION == -53, "_code_name");
_Static_assert(CL_INVALID_WORK_GROUP_SIZE == -54, "_code_name");
_Static_assert(CL_INVALID_WORK_ITEM_SIZE == -55, "_code_name");
_Static_assert(CL_INVALID_BUFFER_SIZE == -61, "_code_name");
/* CL_PLATFORM_NOT_FOUND_KHR lives in cl_ext.h, which <CL/cl.h> does not
 * pull in: the value is the ICD extension's, fixed by its specification. */

/* --- the boundary widths -------------------------------------------------- */
_Static_assert(sizeof(cl_int) == sizeof(int32_t), "cl_int is an i32");
_Static_assert(sizeof(cl_uint) == sizeof(uint32_t), "cl_uint is a u32");
_Static_assert(sizeof(cl_bool) == sizeof(uint32_t), "cl_bool is a u32");
_Static_assert(sizeof(size_t) == sizeof(uint64_t), "size_t is a u64");
_Static_assert(sizeof(cl_device_type) == sizeof(uint64_t),
               "cl_device_type is a u64");
_Static_assert(sizeof(cl_mem_flags) == sizeof(uint64_t),
               "cl_mem_flags is a u64");
_Static_assert(sizeof(cl_device_info) == sizeof(uint32_t),
               "cl_device_info is a u32");
_Static_assert(sizeof(cl_platform_info) == sizeof(uint32_t),
               "cl_platform_info is a u32");
_Static_assert(sizeof(cl_program_build_info) == sizeof(uint32_t),
               "cl_program_build_info is a u32");
/* launch's clSetKernelArg sizes: 8 for a buffer, 4 for an int or float. */
_Static_assert(sizeof(cl_mem) == 8, "gpu/opencl.velo: a buffer arg's size");
_Static_assert(sizeof(cl_int) == 4, "gpu/opencl.velo: an i32 arg's size");
_Static_assert(sizeof(cl_float) == 4, "gpu/opencl.velo: an f32 arg's size");
/* A cell holds a handle; a run of cells is a handle array. */
_Static_assert(sizeof(cl_mem) == sizeof(void *), "cl_mem fits a cell");
_Static_assert(sizeof(cl_platform_id) == sizeof(void *),
               "cl_platform_id fits a cell");
_Static_assert(sizeof(cl_device_id) == sizeof(void *),
               "cl_device_id fits a cell");

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A cell holds a cl_mem exactly as clSetKernelArg reads it (size 8, the
 * value's address), and a size_t for the ND-range. */
void
test_opencl_codes_cell_holds_a_mem_and_a_size(void)
{
    velo_cuda_args_t *a = velo_cuda_args_create(2);
    TEST_ASSERT_NOT_NULL(a);
    cl_mem want = (cl_mem)(uintptr_t)0x1234560;
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_ptr(a, 0, (void *)want));
    TEST_ASSERT_TRUE(*(const cl_mem *)velo_cuda_args_cell(a, 0) == want);
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_u64(a, 1, 1048576));
    TEST_ASSERT_EQUAL_UINT64(1048576,
                             *(const size_t *)velo_cuda_args_cell(a, 1));
    velo_cuda_args_destroy(a);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_opencl_codes_cell_holds_a_mem_and_a_size);
    return UNITY_END();
}
