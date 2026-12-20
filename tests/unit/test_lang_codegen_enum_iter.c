/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_enum_iter.c
 * @brief `for m in E` over an enum, and a statement-position call of a
 *        `-> None` enum method, agree on both backends and print the absolute
 *        outputs below (tests/lang_cases/codegen/59_enum_iter.velo,
 *        134_enum_void_method.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Declaration order; an alias (a repeated value) once; a @flags enum's
 * single-bit members only (no composite, no zero); len(E) counts the same;
 * a comprehension, a match on the member, and the members' OR is all(). */
void
test_enum_iter_members(void)
{
    assert_codegen_out("enum_iter_members",
                       "0\n"
                       "5\n"
                       "6\n"
                       "1\n"
                       "2\n"
                       "1\n"
                       "2\n"
                       "4\n"
                       "3 2 3\n"
                       "[Color.RED, Color.GREEN, Color.BLUE]\n"
                       "[10, 40]\n"
                       "1\n"
                       "True\n");
}

/* A method, a generator (through a bound comprehension), a parking loop, a
 * Domain body spawning per member, a while bound and a lambda. */
void
test_enum_iter_block_contexts(void)
{
    assert_codegen_out("enum_iter_block_contexts",
                       "6\n0\n2\n4\n6\n6\n[100, 101, 102, 103]\n4\n4\n");
}

/* An imported enum, by module name and by its own name. */
void
test_enum_iter_imported(void)
{
    assert_codegen_loaded_pure_out("enum_iter_imported",
                                   "0\n1\n2\n3\n0\n1\n2\n3\n4\n");
}

/* A local or a const named like the enum is what `for`, a comprehension and
 * `len` read: 7+8+9 + 3*1000 + 900, and 4+5+6 + 3*1000 + 600. */
void
test_enum_iter_shadowed(void)
{
    assert_codegen_value("enum_iter_local_shadows", 3924);
    assert_codegen_value("enum_iter_const_shadows", 3615);
}

/* `for d in Dir: yield` straight in a generator (0+1 + 1+1), and a
 * yield-bearing `for` over a list literal: 3+13+23 + 4+14+24 + 7+17+27. */
void
test_enum_iter_generator(void)
{
    assert_codegen_value("enum_iter_generator", 3);
    assert_codegen_value("generator_for_list_literal", 132);
    assert_fault_position_msg("generator_for_literal_fault",
                              "for x in [10 // k", "division by zero");
}

/* gitea #1440: a `-> None` enum method called as a statement, on a literal
 * receiver, a local, `self` and a struct field, with arguments, in a task
 * body, if/elif, while, for, a struct method, an error-match arm, a match
 * arm, a generator body and a defer body; then around parks, in a coop for,
 * a Domain body and a select arm; then in a `with <file>` body. */
void
test_enum_void_method(void)
{
    assert_codegen_out("enum_void_method_sync_contexts",
                       "color 1\ncolor 2\nt 20\ncolor 3\ncolor 3\n"
                       "elif 4\nwhile 0\nwhile 2\ncolor 1\ncolor 3\n"
                       "color 3\nerr -1\nmatch 6\ncolor 1\nsum 1\n"
                       "defer 14\n");
    assert_codegen_out("enum_void_method_parking_contexts",
                       "color 2\ncolor 2\ncolor 1\ncolor 1\n6\ncolor 2\n"
                       "color 1\n6\ncolor 2\n8\ndone\n");
    (void)remove("enum_void_method_with_file.txt");
    assert_codegen_out("enum_void_method_with_file", "color 1\ncolor 1\nok\n");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_enum_iter_members);
    RUN_TEST(test_enum_iter_block_contexts);
    RUN_TEST(test_enum_iter_imported);
    RUN_TEST(test_enum_iter_shadowed);
    RUN_TEST(test_enum_iter_generator);
    RUN_TEST(test_enum_void_method);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
