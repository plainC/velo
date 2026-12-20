/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file opencl.h
 * @brief The `gpu.opencl` stdlib module's C header: <CL/cl.h> with its 1.2
 *        API, and the two notification callbacks the module never passes
 *        fixed to NULL.
 *
 * clCreateContext and clBuildProgram take a notification FUNCTION POINTER,
 * spelled inline in <CL/cl.h> with no typedef. An `@extern` handle must name
 * a C OBJECT-pointer type (the handle guard in codegen_struct.c), and ISO C
 * forbids passing an object pointer where a function pointer is expected
 * (-pedantic-errors), so the module declares that slot as a `void *` it
 * always passes None to, and the C backend's direct call goes through these
 * macros, which drop it for a NULL. The VM binds the real symbols and passes
 * the same NULL through libffi. A parenthesised `(clCreateContext)(...)`
 * names the real function, so the macros do not recurse.
 *
 * Header-only: velo's own build never includes it (it needs <CL/cl.h>); a
 * program that imports `gpu.opencl` does, through the module's
 * `@extern[header="velo/opencl.h"]` rows. Never include it beside code that
 * passes a real callback to either call.
 */
#ifndef VELO_OPENCL_H
#define VELO_OPENCL_H

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 300
#endif
/* clCreateCommandQueue, the 1.2 call every ICD keeps (wine's has no 2.0
 * clCreateCommandQueueWithProperties), without its deprecation warning. */
#ifndef CL_USE_DEPRECATED_OPENCL_1_2_APIS
#define CL_USE_DEPRECATED_OPENCL_1_2_APIS
#endif
#include <CL/cl.h>
#include <stddef.h>

#define clCreateContext(properties, num_devices, devices, pfn_notify,          \
                        user_data, errcode_ret)                                \
    (clCreateContext)((properties), (num_devices), (devices), NULL,            \
                      (user_data), (errcode_ret))

#define clBuildProgram(program, num_devices, device_list, options, pfn_notify, \
                       user_data)                                              \
    (clBuildProgram)((program), (num_devices), (device_list), (options), NULL, \
                     (user_data))

#endif /* VELO_OPENCL_H */
