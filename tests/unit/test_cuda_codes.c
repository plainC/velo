/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cuda_codes.c
 * @brief The `cuda` module's mirrored numbers and widths, pinned to the
 *        REAL <cuda.h> / <nvrtc.h> (gitea #426) -- test_sqlite3_codes.c's
 *        posture.
 *
 * `CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR` and friends are ENUM values,
 * with no symbol for `@extern` to bind, so src/velo/lang/stdlib/gpu/cuda.velo
 * re-declares them as consts; a copy that drifts would query the wrong
 * attribute and build PTX for the wrong architecture, silently. The module
 * also declares `CUdeviceptr` as a `u64` and the result types as `i32`, and
 * the helper's cells (velo/cuda_args.h) must hold a CUdeviceptr: each is a
 * compile-time fact checked here. Dropped where the toolkit is absent
 * (tests/unit/CMakeLists.txt), exactly where the module cannot run.
 */

#include <cuda.h>
#include <nvrtc.h>
#include <stdint.h>

#include "velo/cuda_args.h"

#include "unity.h"

/* --- the consts in gpu/cuda.velo ------------------------------------------ */
_Static_assert(CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR == 75,
               "gpu/cuda.velo: _attr_cc_major");
_Static_assert(CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR == 76,
               "gpu/cuda.velo: _attr_cc_minor");
/* Success is 0 for both libraries: the module tests `rc != 0`. */
_Static_assert(CUDA_SUCCESS == 0, "gpu/cuda.velo: CUDA_SUCCESS");
_Static_assert(NVRTC_SUCCESS == 0, "gpu/cuda.velo: NVRTC_SUCCESS");

/* --- the boundary widths ---------------------------------------------------
 * CUdeviceptr crosses as `u64` (an `Out[u64]`, the cuMemAlloc result) and
 * rides a helper cell for cuLaunchKernel; CUresult / nvrtcResult / CUdevice
 * cross as `i32`. */
_Static_assert(sizeof(CUdeviceptr) == sizeof(uint64_t),
               "gpu/cuda.velo: CUdeviceptr is a u64");
_Static_assert(sizeof(CUresult) == sizeof(int32_t),
               "gpu/cuda.velo: CUresult is an i32");
_Static_assert(sizeof(nvrtcResult) == sizeof(int32_t),
               "gpu/cuda.velo: nvrtcResult is an i32");
_Static_assert(sizeof(CUdevice) == sizeof(int32_t),
               "gpu/cuda.velo: CUdevice is an i32");

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A cell holds a CUdeviceptr exactly as cuLaunchKernel reads it. */
void
test_cuda_codes_cell_holds_a_device_pointer(void)
{
    velo_cuda_args_t *a = velo_cuda_args_create(1);
    TEST_ASSERT_NOT_NULL(a);
    CUdeviceptr want = (CUdeviceptr)0xFEDCBA9876543210ULL;
    TEST_ASSERT_EQUAL_INT(1, velo_cuda_args_set_u64(a, 0, (uint64_t)want));
    TEST_ASSERT_TRUE(*(const CUdeviceptr *)velo_cuda_args_params(a)[0] == want);
    velo_cuda_args_destroy(a);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cuda_codes_cell_holds_a_device_pointer);
    return UNITY_END();
}
