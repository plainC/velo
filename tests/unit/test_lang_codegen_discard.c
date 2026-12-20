/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_discard.c
 * @brief The explicit discard `_ = e` on both backends (gitea #1453,
 *        tests/lang_cases/codegen/99_discard.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. A discard drops the error half as quietly as the ok half:
 * control resumes after each. One of the test_lang_codegen_* binaries: the
 * shared harness is lang_codegen_harness.c.
 */

#include <stdio.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The sync block contexts: a task body, if/elif/else, while, for, a match
 * arm, a defer body, a struct method, a destructuring target, over None,
 * int, str and generator results. */
void
test_discard_block_contexts(void)
{
    assert_codegen_out("discard_block_contexts",
                       "note 1\nnote -1\nnote -3\nnote 0\nnote -1\nnote 8\n"
                       "note -6\n24\n");
}

/* The parking contexts: parking callees, a generator body, park-bearing
 * if/match/while, a coop loop, a Domain body and a select arm. */
void
test_discard_parking_contexts(void)
{
    assert_codegen_out("discard_parking_contexts", "2\n3\n6\n-7\n6\ndone\n");
}

/* A `with <file>` body, and a discarded failed `open`. */
void
test_discard_with_file(void)
{
    assert_codegen_out("discard_with_file", "ok\n");
    (void)remove("discard_with_file.txt");
}

/* `_ = spawn` of a fallible task drops its value and its failure in every
 * sync and parking context, on both backends (gitea #1456); a read twin
 * still sees the failure. */
void
test_discard_spawn(void)
{
    assert_codegen_out("discard_spawn", "neg\n10\nneg\n3\ndone\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_discard_block_contexts);
    RUN_TEST(test_discard_parking_contexts);
    RUN_TEST(test_discard_with_file);
    RUN_TEST(test_discard_spawn);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
