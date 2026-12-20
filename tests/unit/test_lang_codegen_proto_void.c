/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_proto_void.c
 * @brief A protocol method that parks and returns None, called as a
 *        statement, on both backends (gitea #74, SUP-S1;
 *        tests/lang_cases/codegen/166_protocol_void_dispatch.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation. One of the test_lang_codegen_* binaries:
 * the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A failed assert_codegen_args longjmps out before it clears the argument
 * line, which points into the failed test's stack: setUp must clear it for
 * the next test. */
void
test_setup_clears_a_dangling_argument_line(void)
{
    char *words[] = {"a", "b"};
    g_cg_argv = words;
    g_cg_argc = 2;
    setUp();
    TEST_ASSERT_NULL(g_cg_argv);
    TEST_ASSERT_EQUAL_INT(0, g_cg_argc);
}

/* Every block context; `tick` before `after` proves the caller parked. */
void
test_proto_void_dispatch_contexts(void)
{
    assert_codegen_out("proto_void_dispatch_contexts",
                       "tick\nafter\nr 1\nquiet 5\nquiet 5\ntick\nsel 1\n"
                       "quiet 5\ngo 2\ntotal 10\n");
}

/* Children of two kinds restarted on a fault read as a value. */
void
test_proto_void_dispatch_restart(void)
{
    assert_codegen_out("proto_void_dispatch_restart",
                       "ok\nfault 0: index out of range\n"
                       "fault 1: index out of range\nok\ngot 1\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_setup_clears_a_dangling_argument_line);
    RUN_TEST(test_proto_void_dispatch_contexts);
    RUN_TEST(test_proto_void_dispatch_restart);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
