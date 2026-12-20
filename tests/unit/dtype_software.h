/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file dtype_software.h
 * @brief The portable F32 arm of `velo/lang/dtype.h`, under its own name.
 *
 * `dtype_software.c` includes the header with @c VELO_DTYPE_FORCE_SOFTWARE
 * defined, so in THAT translation unit the F32 conversions are
 * velo_dtype_pack_binary / velo_dtype_unpack_binary; these wrappers give the
 * test a name for them alongside the compiler-converted ones it gets normally.
 *
 * Without this the differential in `test_dtype` has nothing to compare, and the
 * software kernel — the SAME code F16 and BF16 run, only with different
 * (exp_bits, mant_bits) — would be pinned by hand-written vectors alone. The
 * hardware conversion is an independent, correctly-rounded oracle over as much
 * of the input space as we care to sweep; that is what it is here for.
 * `bitops_software.h` is the precedent for the whole arrangement.
 */
#ifndef VELO_TESTS_DTYPE_SOFTWARE_H
#define VELO_TESTS_DTYPE_SOFTWARE_H

#include <stdint.h>

uint32_t velo_dtype_sw_f32_from_f64(double v);
double velo_dtype_sw_f32_to_f64(uint32_t bits);

#endif /* VELO_TESTS_DTYPE_SOFTWARE_H */
