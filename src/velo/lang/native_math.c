/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_math.c
 * @brief The VM's `math` module rows: each calls the libm function its row
 *        names, the same one the emitted C calls directly, so the module runs
 *        on the VM in a build without libffi.
 */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/mathlang.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"

/* Argument @p i as a double, read by its STATIC kind: the rows are
 * VELO_NAT_ARG_NUMBER, so a declaration may type a parameter `int`, and the
 * emitted C converts that value the way this does. */
static double
math_arg(const velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
         size_t i)
{
    return velo_lang_native_arg_kind(ctx, i) == VELO_LT_INT ? (double)a[i].as.i
                                                            : a[i].as.f;
}

#define MATH_CALL_1(fn) fn(math_arg(ctx, a, 0))
#define MATH_CALL_2(fn) fn(math_arg(ctx, a, 0), math_arg(ctx, a, 1))
#define MATH_CALL_3(fn)                                                        \
    fn(math_arg(ctx, a, 0), math_arg(ctx, a, 1), math_arg(ctx, a, 2))

#define MATH_ROW_FN(fn, arity)                                                 \
    bool nat_math_##fn(velo_lang_native_ctx_t *ctx,                            \
                       const velo_lang_value_t *a, size_t n,                   \
                       velo_lang_value_t *out)                                 \
    {                                                                          \
        (void)n;                                                               \
        *out = velo_lang_float(MATH_CALL_##arity(fn));                         \
        return true;                                                           \
    }
VELO_NATIVE_MATH_ROWS(MATH_ROW_FN)
#undef MATH_ROW_FN

bool
nat_math_lgamma(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_float(velo_mathlang_lgamma(math_arg(ctx, a, 0)));
    return true;
}
