/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_mathlang.c
 * @brief `velo/lang/mathlang.h`: math.lgamma keeps no global (gitea #2067).
 *
 * libm's `lgamma` stores the sign of gamma(x) in `signgam`, a race once an
 * auto-parallel comprehension calls it from several schedulers. ThreadSanitizer
 * cannot see that write (libm is not instrumented), so the pin is direct: the
 * runtime's lgamma leaves `signgam` as it found it.
 */

/* signgam is not ISO C: glibc declares it under _DEFAULT_SOURCE. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _DEFAULT_SOURCE
#endif

#include <math.h>

#include "velo/lang/mathlang.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Absolute values: lgamma(10) = ln(9!), lgamma(-0.5) = ln(2 sqrt(pi)). */
static void
test_lgamma_values(void)
{
    TEST_ASSERT_TRUE(fabs(velo_mathlang_lgamma(10.0) - 12.801827480081469) <
                     1e-12);
    TEST_ASSERT_TRUE(fabs(velo_mathlang_lgamma(-0.5) - 1.2655121234846454) <
                     1e-12);
    TEST_ASSERT_TRUE(fabs(velo_mathlang_lgamma(1.0)) < 1e-12);
}

#if !defined(_WIN32)
/* gamma(-0.5) is negative, so libm's lgamma would set signgam to -1. */
static void
test_lgamma_leaves_signgam(void)
{
    signgam = 7;
    (void)velo_mathlang_lgamma(-0.5);
    TEST_ASSERT_EQUAL_INT(7, signgam);
    (void)velo_mathlang_lgamma(2.5);
    TEST_ASSERT_EQUAL_INT(7, signgam);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lgamma_values);
#if !defined(_WIN32)
    RUN_TEST(test_lgamma_leaves_signgam);
#endif
    return UNITY_END();
}
