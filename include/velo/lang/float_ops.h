/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file float_ops.h
 * @brief Float semantics shared by BOTH backends: the float -> int conversion
 * (`int(x)`, `round(x)`), float `/`, `//` and `**`.
 *
 * The leaf twin of int_ops.h (only `<math.h>`, `<stdint.h>`): the ONE
 * definition of each edge rule, included by its CONSUMERS -- the VM's builtin
 * table (native.c), its conversion core (string.c), the dispatch loop (vm.c)
 * and the C backend's codegen runtime (cgrt.h) -- never by value.h, so
 * `<math.h>` stays out of a widely included header.
 *
 * Why a header and not two raw casts: `(int64_t)x` is C UNDEFINED for NaN,
 * +-inf and |x| >= 2^63 (`-fsanitize=float-cast-overflow` fires on it), so the
 * answer was x86's integer indefinite (INT64_MIN) on one box and the
 * optimiser's on another. DEC-548-2 (docs/numeric-convergence-design.md §6):
 * such an `int()`/`round()` FAULTS, with the one fixed row
 * VELO_LANG_FAULT_FLOAT_TO_INT (faultmsg.h). The helpers here report `ok`;
 * the fault itself stays where each backend's fault infrastructure is
 * (nat_int / nat_round in native.c, velo_cgf2i / velo_cgfround in cgrt.h),
 * the shape velo_lang_ifloordiv / velo_cgfloordiv_i already take for the
 * zero-divisor fault.
 */
#ifndef VELO_LANG_FLOAT_OPS_H
#define VELO_LANG_FLOAT_OPS_H

#include <math.h> /* floor, pow, rint */
#include <stdint.h>

/** The exact range of doubles whose truncation fits an int64: `-2^63 <= x <
 *  2^63`. Both bounds are exactly representable; the upper one is exclusive
 *  because `(double)INT64_MAX` already rounds UP to 2^63, so
 *  `int(float(INT64_MAX))` is out of range while `int(float(INT64_MIN))` is
 *  in. A NaN fails both compares, so it needs no own test. */
static inline int
velo_lang_f2i_fits(double x)
{
    return x >= -0x1p63 && x < 0x1p63;
}

/** `int(x)` of a float: truncate toward zero when @p x fits (sets `*ok` to
 *  1), else leave `*out` untouched and set `*ok` to 0 -- the caller faults
 *  with VELO_LANG_FAULT_FLOAT_TO_INT. `-0.0` fits and yields 0. */
static inline int64_t
velo_lang_f2i(double x, int *ok)
{
    if (!velo_lang_f2i_fits(x)) {
        *ok = 0;
        return 0;
    }
    *ok = 1;
    return (int64_t)x;
}

/** `round(x)`: round half to even (C's `rint` under the default rounding
 *  mode, Python 3's rule) and then the same fit test as velo_lang_f2i (every
 *  double past 2^52 is already integral, so rint cannot carry an in-range
 *  value out of range or back in). */
static inline int64_t
velo_lang_fround(double x, int *ok)
{
    return velo_lang_f2i(rint(x), ok);
}

/** Float `/`: a zero divisor (`0.0` and `-0.0` alike) sets `*ok` to 0 (the
 *  caller faults "division by zero", never inf), else IEEE division. */
static inline double
velo_lang_fdiv(double a, double b, int *ok)
{
    if (b == 0.0) {
        *ok = 0;
        return 0.0;
    }
    *ok = 1;
    return a / b;
}

/** Float `//`: the same zero rule, then `floor(a / b)` (Python's float floor
 *  division; nan/inf operands flow through IEEE unchanged). */
static inline double
velo_lang_ffloordiv(double a, double b, int *ok)
{
    if (b == 0.0) {
        *ok = 0;
        return 0.0;
    }
    *ok = 1;
    return floor(a / b);
}

/** Float `%`: Python's modulo, the result takes the divisor's sign
 *  (`-7.5 % 2` is 0.5, `7.5 % -2` is -0.5, an exact multiple is a zero
 *  signed like the divisor). A zero divisor sets `*ok` to 0 (the caller
 *  faults "modulo by zero"); nan/inf operands flow through `fmod`. */
static inline double
velo_lang_fmod(double a, double b, int *ok)
{
    if (b == 0.0) {
        *ok = 0;
        return 0.0;
    }
    *ok = 1;
    double r = fmod(a, b);
    if (r == 0.0) {
        return copysign(0.0, b);
    }
    if ((b < 0.0) != (r < 0.0)) {
        r += b;
    }
    return r;
}

/** Float `**`: libm's `pow`, never a fault -- `0.0 ** -1.0` is inf and
 *  `(-8.0) ** 0.5` is nan on both backends. One place to pin the libm
 *  edges. */
static inline double
velo_lang_fpow(double a, double b)
{
    return pow(a, b);
}

/**
 * @brief `round(x, nd)` on a float: @p x rounded to @p nd decimal digits
 *        (negative: to a multiple of 10**-nd), half to even, on the EXACT
 *        binary value as Python does (`round(2.675, 2)` is 2.67, because the
 *        double is just under 2.675). Non-finite @p x, and an @p nd beyond
 *        what a double carries, answer @p x. Never faults.
 *
 * A non-negative @p nd formats with `%.*f` (glibc and the CRT round that
 * exactly) and reads the text back; a negative one rounds half to even at
 * the 10**-nd place (scaling by the exact power of ten below 2^53, on the
 * exact decimal digits above). A result too large for a double is not
 * diagnosed: DBL_MAX stays DBL_MAX.
 */
double velo_lang_fround_nd(double x, int64_t nd);

#endif /* VELO_LANG_FLOAT_OPS_H */
