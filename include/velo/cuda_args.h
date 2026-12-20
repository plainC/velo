/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cuda_args.h
 * @brief The `cuda` stdlib module's C helper: a block of argument cells.
 *
 * `cuLaunchKernel` takes its kernel arguments as `void **kernelParams`: an
 * array of POINTERS, each to one argument's value. `@extern` has no boundary
 * type for that, and the ruling is that it gets none: this helper builds the
 * array instead. It is plain memory -- it never calls the CUDA driver, links
 * nothing, and runs on a box with no GPU -- bound by `gpu/cuda.velo` through a
 * HOST-symbol `@extern` (no `lib=`), as `tls` binds velo/tls.h.
 *
 * A block holds @c count 8-byte CELLS (zeroed) and the pointer array over
 * them: `params()[i] == &cell[i]`, which is exactly what `cuLaunchKernel`
 * reads (it copies the argument values at launch, so the block may be
 * destroyed as soon as the launch call returns). A cell also serves as an
 * OUT slot the CUDA API writes through (`cuGetErrorString`'s
 * `const char **`): @ref velo_cuda_args_cell hands its address out and
 * @ref velo_cuda_args_cstr reads it back as a C string -- the DEC-CUDA-5
 * answer, with no `Out[str]` at the boundary.
 *
 * Indices are checked: a setter out of range changes nothing and answers 0,
 * a reader answers its zero ("" for a string), so a velo-side mistake is a
 * visible wrong answer, never a write outside the block.
 */
#ifndef VELO_CUDA_ARGS_H
#define VELO_CUDA_ARGS_H

#include <stdint.h>

/** The most cells one block holds (a kernel's argument count). */
#define VELO_CUDA_ARGS_MAX 64

/** An opaque argument block. */
typedef struct velo_cuda_args velo_cuda_args_t;

/**
 * @brief Allocate a block of @p count zeroed cells (1..VELO_CUDA_ARGS_MAX).
 * @return the block, or NULL (out of range, out of memory). The caller owns
 *         it and must @ref velo_cuda_args_destroy it.
 */
velo_cuda_args_t *velo_cuda_args_create(int64_t count);

/** @brief Free @p args. NULL-safe. */
void velo_cuda_args_destroy(velo_cuda_args_t *args);

/** @brief Cell @p i holds the 64-bit value @p v (a `CUdeviceptr`). 1 / 0. */
int velo_cuda_args_set_u64(velo_cuda_args_t *args, int64_t i, uint64_t v);

/** @brief Cell @p i holds the C `int` @p v. 1 / 0. */
int velo_cuda_args_set_i32(velo_cuda_args_t *args, int64_t i, int32_t v);

/** @brief Cell @p i holds the C `float` @p v. 1 / 0. */
int velo_cuda_args_set_f32(velo_cuda_args_t *args, int64_t i, float v);

/** @brief Cell @p i holds the C `double` @p v. 1 / 0. */
int velo_cuda_args_set_f64(velo_cuda_args_t *args, int64_t i, double v);

/**
 * @brief Cell @p i holds the POINTER @p p (an opaque handle velo already has,
 *        for a C function that takes the handle's ADDRESS --
 *        `nvrtcDestroyProgram(nvrtcProgram *)` reads it through
 *        @ref velo_cuda_args_cell). 1 / 0.
 */
int velo_cuda_args_set_ptr(velo_cuda_args_t *args, int64_t i, void *p);

/**
 * @brief Cell @p i read as a pointer a C function stored there (an array of
 *        handles `clGetPlatformIDs` / `clGetDeviceIDs` wrote over the
 *        cells from @ref velo_cuda_args_cell onward); NULL when out of
 *        range.
 */
void *velo_cuda_args_ptr(const velo_cuda_args_t *args, int64_t i);

/**
 * @brief The `void **` array for `cuLaunchKernel`'s kernelParams: element
 *        @c i points at cell @c i. NULL for a NULL block.
 */
void **velo_cuda_args_params(velo_cuda_args_t *args);

/**
 * @brief The ADDRESS of cell @p i, for a C function to write through (an
 *        out slot); NULL when out of range.
 */
void *velo_cuda_args_cell(velo_cuda_args_t *args, int64_t i);

/**
 * @brief Cell @p i read as a `const char *` a C function stored there; ""
 *        when the cell is out of range or holds NULL. Never NULL (the
 *        `@extern` `str` return copies it into velo's pool).
 *
 * The stored pointer's referent must still be alive at this read: CUDA's
 * error strings are static; a pointer INTO an argument (strtol's endptr)
 * lives as long as that argument does.
 */
const char *velo_cuda_args_cstr(const velo_cuda_args_t *args, int64_t i);

#endif /* VELO_CUDA_ARGS_H */
