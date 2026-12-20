/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* lgamma_r is POSIX-reentrant but not ISO C: glibc declares it under
 * _DEFAULT_SOURCE, Apple's <math.h> only under _REENTRANT. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _DEFAULT_SOURCE
#endif
#if defined(__APPLE__) && !defined(_REENTRANT)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _REENTRANT
#endif

#include "velo/lang/mathlang.h"

#include <math.h>

#if defined(__MINGW32__)
#include <stdatomic.h>

/* MinGW-w64's lgamma writes `signgam` and it has no lgamma_r, so its calls
 * take turns. */
static atomic_flag g_lgamma_busy = ATOMIC_FLAG_INIT;
#endif

double
velo_mathlang_lgamma(double x)
{
#if defined(__MINGW32__)
    while (atomic_flag_test_and_set_explicit(&g_lgamma_busy,
                                             memory_order_acquire)) {
    }
    double r = lgamma(x);
    atomic_flag_clear_explicit(&g_lgamma_busy, memory_order_release);
    return r;
#elif defined(_WIN32)
    /* The UCRT's lgamma keeps no signgam: it is reentrant as it stands. */
    return lgamma(x);
#else
    int sign;
    return lgamma_r(x, &sign);
#endif
}
