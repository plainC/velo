/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file dtype_software.c
 * @brief Compiles `velo/lang/dtype.h` with its F32 fast arm switched off,
 *        exporting the portable conversions under `velo_dtype_sw_*` names.
 */

/* BEFORE the include, and the only reason this file is its own translation
 * unit: the macro selects the software arm here, while the test's own TU gets
 * the compiler's conversion. */
#define VELO_DTYPE_FORCE_SOFTWARE 1

#include "dtype_software.h"

#include <stdint.h>

#include "velo/lang/dtype.h"

/* THE DIFFERENTIAL GOES VACUOUS IF THIS TU EVER SEES THE FAST ARM. The FORCE
 * macro above bites only while `velo/lang/dtype.h` has not already been pulled
 * in by something else — an include guard would swallow the re-include and both
 * wrappers below would forward to the compiler's conversion, so the test would
 * compare it against itself and pass forever. Nothing else enforces the include
 * order; this does. (bitops_software.c carries the same guard for the same
 * reason, after the same reasoning.) */
#if !defined(VELO_DTYPE_SOFTWARE_F32)
#error "the fast F32 arm reached this TU: the differential would be vacuous"
#endif

uint32_t
velo_dtype_sw_f32_from_f64(double v)
{
    return velo_dtype_f32_from_f64(v);
}

double
velo_dtype_sw_f32_to_f64(uint32_t bits)
{
    return velo_dtype_f32_to_f64(bits);
}
