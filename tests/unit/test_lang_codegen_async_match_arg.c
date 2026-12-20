/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_async_match_arg.c
 * @brief A parking task that matches a sum argument it only copies out of,
 *        on both backends (gitea #1826;
 *        tests/lang_cases/codegen/159_async_match_sum_arg.velo).
 *
 * The first row compiles the case to C, runs it and compares it to the VM, and
 * its stdout is an ABSOLUTE expectation. The second pins the decline that
 * stays: a task that hands the matched variant back out. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A copied capture, a guard, an `as` alias read through fields, and a
 * forward into another task that matches. */
void
test_async_match_sum_arg(void)
{
    assert_codegen_out("async_match_sum_arg", "1 10 3 2 6 1\n");
}

/* The alias handed back out is a use beyond reads. */
void
test_async_match_sum_arg_alias_returned_declines(void)
{
    assert_codegen_declines("async_match_sum_arg_alias_returned_declines", 7);
}

/* A capture lives past its match: returning it after the match hands the
 * caller's object back out, which a deep copy would not share. */
void
test_async_match_sum_arg_alias_after_match_declines(void)
{
    assert_codegen_declines("async_match_sum_arg_alias_after_match_declines",
                            27);
    assert_codegen_declines(
        "async_match_sum_arg_bare_capture_after_match_declines", 1);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_async_match_sum_arg);
    RUN_TEST(test_async_match_sum_arg_alias_returned_declines);
    RUN_TEST(test_async_match_sum_arg_alias_after_match_declines);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
