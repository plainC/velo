/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_list_insert.c
 * @brief `xs.insert(i, v)` on a List agrees on both backends and prints the
 *        absolute outputs below (gitea #1033,
 *        tests/lang_cases/codegen/55_list_insert.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Front, middle, end, past the end, negative, far negative, an empty list. */
void
test_list_insert_positions(void)
{
    assert_codegen_out("list_insert_positions",
                       "[1, 10, 20, 30]\n"
                       "[1, 10, 2, 20, 30]\n"
                       "[1, 10, 2, 20, 30, 3]\n"
                       "[1, 10, 2, 20, 30, 3, 4]\n"
                       "[1, 10, 2, 20, 30, 3, 5, 4]\n"
                       "[6, 1, 10, 2, 20, 30, 3, 5, 4]\n"
                       "[7, 6, 1, 10, 2, 20, 30, 3, 5, 4]\n"
                       "[8]\n"
                       "[9, 8]\n"
                       "[9, 10, 8]\n");
}

/* Float bits, str, bool, struct and sum elements shift intact. */
void
test_list_insert_elem_kinds(void)
{
    assert_codegen_out("list_insert_elem_kinds",
                       "[3, 1.5, -0, 2.5]\n"
                       "[\"a\", \"b\", \"c\", \"x\", \"d\"]\n"
                       "[False, True]\n"
                       "3 1 2 3\n"
                       "r 2 3\n"
                       "c 4\n"
                       "c 1\n");
}

/* The list, index and value evaluate in source order; an alias sees it. */
void
test_list_insert_order_and_alias(void)
{
    assert_codegen_out("list_insert_order_and_alias",
                       "[1, 2]\n[0, 2, 0]\n[5, 0, 2, 0]\n");
}

/* A method, a generator, a parking task, a while, a match arm, a Domain. */
void
test_list_insert_block_contexts(void)
{
    assert_codegen_out("list_insert_block_contexts",
                       "[0, 1, 2]\n3\n2\n1\n0\n[1, 2, 3, 3]\n"
                       "[1, 2, 0]\n[8, 9]\n[2, 1, 0]\n");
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
    RUN_TEST(test_list_insert_positions);
    RUN_TEST(test_list_insert_elem_kinds);
    RUN_TEST(test_list_insert_order_and_alias);
    RUN_TEST(test_list_insert_block_contexts);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
