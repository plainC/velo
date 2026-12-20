/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_pipe_write.c
 * @brief A File `write` bound, returned or nested under the pipe latch, on
 *        both backends (gitea #1838;
 *        tests/lang_cases/codegen/160_pipe_write_bound_returned.velo).
 *
 * The row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation. One of the test_lang_codegen_* binaries:
 * the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Each write fills the pipe past its buffer against a reader, so it parks. */
void
test_pipe_write_bound_and_returned(void)
{
    assert_codegen_out("pipe_write_bound_and_returned",
                       "300000 300000\n200000 200000\n200001 200000\n");
}

/* A write to an existing name parks before the store on the VM, so a defer
 * of a cancelled writer, or of one whose reader went away, reads the old
 * value on both backends. */
void
test_pipe_write_assign_parks_before_store(void)
{
    assert_codegen_out("pipe_write_assign_cancel", "-1\n");
    assert_codegen_out("pipe_write_assign_epipe", "reader 10\n-1\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_pipe_write_bound_and_returned);
    RUN_TEST(test_pipe_write_assign_parks_before_store);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
