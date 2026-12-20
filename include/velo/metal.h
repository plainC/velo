/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file metal.h
 * @brief The `gpu.metal` stdlib module's C shim over Apple's Metal.
 *
 * Metal has no C API (it is Objective-C), so these plain C calls wrap the
 * part of it a compute kernel needs: a device and its command queue, a kernel
 * compiled from Metal Shading Language SOURCE at run time
 * (`newLibraryWithSource:`) into a compute pipeline, shared-storage buffers
 * (Apple silicon's unified memory: the CPU and the GPU read the same bytes, so
 * there is no device copy), and a dispatch that encodes the arguments, runs and
 * waits. `gpu/metal.velo` binds them through a HOST-symbol `@extern` (no
 * `lib=`), as `gpu/cuda.velo` binds velo/cuda_args.h.
 *
 * On macOS the shim is `src/velo/lib/metal.m`, linked with
 * `-framework Metal -framework Foundation` (`velo --link-libs` prints them);
 * everywhere else `src/velo/lib/metal_stub.c` defines the same symbols with no
 * device: @ref velo_metal_device_count answers 0 and every constructor NULL,
 * so a program skips cleanly on Linux, wine and MSVC.
 *
 * ERRORS live on the device: a call that fails records a source, a code and a
 * message there (read by the three `velo_metal_device_error_*` calls) and
 * answers NULL or 0. Every object keeps the device it was made on, which must
 * outlive it. A device and everything made on it belong to one thread at a
 * time (the module's rule: one task).
 */
#ifndef VELO_METAL_H
#define VELO_METAL_H

#include <stdint.h>

/** An error's source: Metal itself reported an `NSError`. */
#define VELO_METAL_SOURCE_METAL 0
/** An error's source: the shim's own check (codes below). */
#define VELO_METAL_SOURCE_VELO 1

/** A VELO-source code: an argument out of range. */
#define VELO_METAL_ERR_INVALID_VALUE 1
/** A VELO-source code: an allocation failed. */
#define VELO_METAL_ERR_OUT_OF_MEMORY 2
/** A VELO-source code: no kernel function of that name in the source. */
#define VELO_METAL_ERR_NOT_FOUND 3

/** The highest buffer-table index a dispatch argument may take (Metal: 31). */
#define VELO_METAL_MAX_ARG_INDEX 30

/** An opened Metal device with its command queue. */
typedef struct velo_metal_device velo_metal_device_t;
/** A compiled kernel: a compute pipeline state. */
typedef struct velo_metal_kernel velo_metal_kernel_t;
/** A shared-storage buffer. */
typedef struct velo_metal_buffer velo_metal_buffer_t;
/** One dispatch being encoded: a command buffer and its compute encoder. */
typedef struct velo_metal_dispatch velo_metal_dispatch_t;

/** @brief How many Metal devices this process sees; 0 off macOS. */
int64_t velo_metal_device_count(void);

/**
 * @brief Open device @p ordinal, an index into `MTLCopyAllDevices()`, and a
 *        command queue on it.
 * @return the device, or NULL (no such device, off macOS, out of memory). The
 *         caller owns it and must @ref velo_metal_device_destroy it.
 */
velo_metal_device_t *velo_metal_device_create(int64_t ordinal);

/** @brief Release @p dev and its queue. NULL-safe. */
void velo_metal_device_destroy(velo_metal_device_t *dev);

/** @brief The device's name ("Apple M6"); "" for NULL. Owned by @p dev. */
const char *velo_metal_device_name(const velo_metal_device_t *dev);

/** @brief The last failure's source (VELO_METAL_SOURCE_*). */
int64_t velo_metal_device_error_source(const velo_metal_device_t *dev);

/** @brief The last failure's code (the NSError code, or VELO_METAL_ERR_*). */
int64_t velo_metal_device_error_code(const velo_metal_device_t *dev);

/**
 * @brief The last failure's message, naming the call that failed; for a
 *        kernel that does not compile it carries the compiler's log. ""
 *        when nothing failed. Owned by @p dev, valid until its next failure.
 */
const char *velo_metal_device_error(const velo_metal_device_t *dev);

/**
 * @brief Compile Metal Shading Language @p source and build a compute
 *        pipeline for its kernel function @p name.
 * @return the kernel, or NULL (the error is on @p dev). Release with
 *         @ref velo_metal_kernel_destroy.
 */
velo_metal_kernel_t *velo_metal_kernel_create(velo_metal_device_t *dev,
                                              const char *source,
                                              const char *name);

/** @brief Release @p kernel. NULL-safe. */
void velo_metal_kernel_destroy(velo_metal_kernel_t *kernel);

/** @brief The most threads one threadgroup of @p kernel may hold; 0 for NULL.
 */
int64_t velo_metal_kernel_max_threads(const velo_metal_kernel_t *kernel);

/**
 * @brief A shared-storage buffer of @p bytes (at least 1) on @p dev.
 * @return the buffer, or NULL (the error is on @p dev). Release with
 *         @ref velo_metal_buffer_destroy.
 */
velo_metal_buffer_t *velo_metal_buffer_create(velo_metal_device_t *dev,
                                              int64_t bytes);

/** @brief Release @p buf. NULL-safe. */
void velo_metal_buffer_destroy(velo_metal_buffer_t *buf);

/**
 * @brief Copy @p bytes from host memory @p src into the start of @p buf.
 * @return 1, or 0 when @p bytes is negative or over the buffer's size (the
 *         error is on the buffer's device).
 */
int velo_metal_buffer_write(velo_metal_buffer_t *buf, const void *src,
                            int64_t bytes);

/**
 * @brief Copy the first @p bytes of @p buf into host memory @p dst. Read
 *        after the dispatch that wrote it has run (@ref velo_metal_dispatch_run
 *        waits).
 * @return 1, or 0 as for @ref velo_metal_buffer_write.
 */
int velo_metal_buffer_read(const velo_metal_buffer_t *buf, void *dst,
                           int64_t bytes);

/**
 * @brief Begin a dispatch of @p kernel: a command buffer on its device's
 *        queue and a compute encoder holding the pipeline.
 * @return the dispatch, or NULL (the error is on the kernel's device). Release
 *         with @ref velo_metal_dispatch_destroy, run or not.
 */
velo_metal_dispatch_t *velo_metal_dispatch_create(velo_metal_kernel_t *kernel);

/** @brief Kernel argument `[[buffer(index)]]` is @p buf. 1 / 0. */
int velo_metal_dispatch_set_buffer(velo_metal_dispatch_t *dispatch,
                                   int64_t index, velo_metal_buffer_t *buf);

/** @brief Kernel argument `[[buffer(index)]]` is the `int` @p v. 1 / 0. */
int velo_metal_dispatch_set_i32(velo_metal_dispatch_t *dispatch, int64_t index,
                                int32_t v);

/** @brief Kernel argument `[[buffer(index)]]` is the `float` @p v. 1 / 0. */
int velo_metal_dispatch_set_f32(velo_metal_dispatch_t *dispatch, int64_t index,
                                float v);

/**
 * @brief Dispatch @p groups threadgroups of @p threads threads (a 1-D grid),
 *        commit, and WAIT until the GPU has finished. A dispatch runs once.
 * @return 1, or 0 (an argument out of range, a second run, or the command
 *         buffer's own error; the error is on the kernel's device).
 */
int velo_metal_dispatch_run(velo_metal_dispatch_t *dispatch, int64_t groups,
                            int64_t threads);

/** @brief Release @p dispatch (ending its encoding if it never ran). NULL-safe.
 */
void velo_metal_dispatch_destroy(velo_metal_dispatch_t *dispatch);

#endif /* VELO_METAL_H */
