/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file mathlang.h
 * @brief The `math` module's rows that cannot call libm directly.
 *
 * C's `lgamma` stores the sign of gamma(x) in the process-global `signgam`, so
 * two threads calling it race; the `math` rows promise to touch nothing, and
 * an auto-parallel comprehension may call them from several schedulers at
 * once. Both backends call the function here (the VM through its registry
 * row's `fn`, the emitted C directly), which keeps no global.
 */
#ifndef VELO_LANG_MATHLANG_H
#define VELO_LANG_MATHLANG_H

/**
 * @brief The natural logarithm of |gamma(x)| for @p x: libm's `lgamma`
 *        without its write to `signgam`, so safe from several threads at once.
 */
double velo_mathlang_lgamma(double x);

#endif /* VELO_LANG_MATHLANG_H */
