/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_list_extend.c
 * @brief `xs.extend(ys)` on a List, and a comprehension built ahead of the
 *        print() or comprehension element reading it, agree on both backends
 *        and print the absolute outputs below
 *        (tests/lang_cases/codegen/57_list_extend.velo, 137_comp_hoist.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* ys as of the call: a self-extend doubles, an empty one is a no-op, and a
 * loop over the list it extends visits the new elements (the list loop
 * re-reads the length each step). */
void
test_list_extend_semantics(void)
{
    assert_codegen_out("list_extend_semantics", "[1, 2, 3, 4]\n"
                                                "[1, 2, 3, 4, 1, 2, 3, 4]\n"
                                                "[]\n"
                                                "[7, 7, 7, 7]\n"
                                                "[1, 2, 10, 20, 100] 5\n"
                                                "[5, 5, 5, 5]\n");
}

/* Float bits, str, bool, struct (aliased, as Python's), sum, tuple and
 * nested-list elements. */
void
test_list_extend_elem_kinds(void)
{
    assert_codegen_out("list_extend_elem_kinds",
                       "[1.5, -0, 2.25, 1.5, -0, 2.25]\n"
                       "[\"a\", \"b\", \"c\", \"a\", \"b\", \"c\"]\n"
                       "[True, False]\n"
                       "4 9 2 9\n"
                       "c 1\nr 2 3\nc 4\nc 1\nr 2 3\nc 4\n"
                       "[[1, \"a\"], [2, \"b\"], [1, \"a\"], [2, \"b\"]]\n"
                       "[[1, 9], [1, 9]]\n");
}

/* The list, then the argument, in source order; an alias sees the extend,
 * and a later change to the argument does not. */
void
test_list_extend_order_and_alias(void)
{
    assert_codegen_out("list_extend_order_and_alias",
                       "[1, 2]\n[1, 2]\n[1, 2, 2]\n[1, 2, 2] [2, 3]\n");
}

/* A method, a generator, a parking task, a while, a match arm, a Domain, a
 * spawned child extending with a list it was handed, a comprehension's
 * result and a defer body. */
void
test_list_extend_block_contexts(void)
{
    assert_codegen_out("list_extend_block_contexts",
                       "[1, 2, 3, 1, 2, 3]\n0\n2\n4\n[1, 2, 1, 2]\n"
                       "[0, 1, 2]\n[9, 8]\n[0, 0, 1, 1, 2, 2]\n"
                       "[0, 4, 5, 4, 5] [4, 5, 6]\n[0, 1, 2, 0, 1, 2]\n"
                       "[1, 2, 1, 2]\n");
}

/* gitea #1403: a comprehension as a print() argument (after literals and
 * locals, beside a set comprehension, several in one print) and inside
 * another comprehension's element (`len([...])`, `sum([...]) + 1`, a set
 * element, a tuple element), in a task body, if/else, while, for, a struct
 * method, a match arm, a generator body and a defer body; around a park, in
 * a Domain body and a select arm; in a `with <file>` body. A fault while
 * building one faults before the print. */
void
test_comp_hoist(void)
{
    assert_codegen_out(
        "comp_hoist_sync_contexts",
        "[1, 2, 3]\n[[1, 2], [2, 4], [3, 6]]\nk 7 [9, 10] and {1, 0}\n"
        "[1, 3, 10]\n{1, 2, 3}\n"
        "[[[0, 1]], [[0, 2], [1, 2]], [[0, 3], [1, 3], [2, 3]]]\n"
        "if [1, 2, 3]\nwhile [1, 2, 3]\nwhile [2, 3, 4]\nfor 1 [0]\n"
        "for 2 [0, 1]\nfor 3 [0, 1, 2]\nbag [10, 20, 30]\nmatch [1, 4, 9]\n"
        "gen [[1, 0]]\n1\ngen [[2, 0], [2, 1]]\n2\ndefer [0, 1, 2]\n");
    assert_codegen_out("comp_hoist_parking_contexts",
                       "before [2, 3]\nafter 2 [1, 2]\n2\ndomain [3, 6]\n"
                       "got 3 [4, 5]\nselect [4, 8]\n");
    (void)remove("comp_hoist_with_file.txt");
    assert_codegen_out("comp_hoist_with_file",
                       "file [1, 2]\nok [\"1\", \"2\"]\n");
    assert_fault_position_msg_after("comp_hoist_fault", "print(\"never\"",
                                    "start\n", "division by zero");
}

/* gitea #1677: the loop var of a comprehension built ahead (a print()
 * argument's, or one inside another comprehension's element) is typed by its
 * own iterable in a frame that outlives a park: a str var compiles, a float
 * var keeps its fraction (a filter `v > 2.0` read it truncated) and a struct
 * var reads its fields, in a task body, if/else, while, for, a match arm, a
 * defer body, a Domain body, a select arm, a with-file body, a generator and
 * an async method; and in a returned comprehension, a bulk call's source and
 * a print() that awaits beside it. */
void
test_comp_hoist_frame_vars(void)
{
    (void)remove("comp_hoist_frame_file.txt");
    assert_codegen_out(
        "comp_hoist_frame_vars",
        "body [2, 2] [\"a!\", \"bb!\"] [3, 5] [1, 2]\nelem [1, 1] [1, 1]\n"
        "if [2]\nwhile 0 [2]\nwhile 1 [2]\nfor 0 [\"a\", \"bb\"] [2]\n"
        "for 1 [\"a\", \"bb\"] [2]\nmatch [1.75, 2.75] [2]\n"
        "domain 3 [2] [\"p\", \"q\"]\nselect 4 [3, 5] [2]\n"
        "defer [2] [\"p\", \"q\"]\n1\ngot 1\ngen [2, 2]\ngot 2\n"
        "gen [2, 2]\nmethod [7, 7] [\"a?\", \"bb?\"]\n5\n"
        "file 2 [3, 5] [2] [\"p\", \"q\"]\n");
    (void)remove("comp_hoist_frame_file.txt");
    assert_codegen_out("comp_hoist_frame_vars_shapes",
                       "[2, 2]\nextend [2, 2]\nfirst [\"a!\", \"bb!\"] 3\n"
                       "second 4 [3, 5]\n");
}

/* The per-pass rewinds case @p name's emitted C holds: each is
 * `velo_arena_rewind(velo__arena, velo__cpm<n>);` with the element's store
 * (`velo_cglist_i64_append`) as the very next statement, so the target's
 * growth always lands after the rewind. */
static int
comp_rewinds_in(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    const char *needle = "velo_arena_rewind(velo__arena, velo__cpm";
    int n = 0;
    for (const char *p = strstr(text, needle); p != NULL;
         p = strstr(p + 1, needle)) {
        const char *q = strchr(p, ';');
        TEST_ASSERT_NOT_NULL(q);
        q++;
        while (*q == ' ' || *q == '\n') {
            q++;
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            0, strncmp(q, "velo_cglist_i64_append(", 23),
            "the element is stored right after the rewind");
        n++;
    }
    free(text);
    return n;
}

/* gitea #1674: a word element whose comprehensions are built ahead rewinds
 * them each pass (memory only: the output is the VM's): every block context
 * of comp_hoist_rewind, a float, bool and `in` element, three deep; none for
 * a str element, a user call, a str iterable, a str-building comprehension, a
 * set target, or an element that grows a list or set made before the pass
 * (its grown storage would be rewound); a fault in the element faults before
 * the print. */
void
test_comp_hoist_rewind(void)
{
    assert_codegen_out("comp_hoist_rewind",
                       "5000 1 14995\n[2, 2, 2, 2]\n[0.5, 1, 1.5]\n"
                       "[False, True, True]\n[1, 2, 3]\n"
                       "[False, False, True, False, True]\nif [4, 5, 6]\n"
                       "while [1, 2, 3]\nwhile [2, 3, 4]\nfor [0, 0, 0]\n"
                       "for [1, 1, 1]\nbag [4, 5]\ngen 2\ngen 3\n"
                       "match [1, 2, 3]\ndomain [1, 2, 3] 10\n"
                       "strs [3, 4, 5]\n");
    TEST_ASSERT_EQUAL_INT(16, comp_rewinds_in("comp_hoist_rewind"));
    assert_codegen_out("comp_hoist_no_rewind",
                       "[\"1\", \"2\", \"3\"]\n[2, 3, 4]\n[2, 2, 2]\n"
                       "[2, 2, 2]\n{1, 2, 3}\n19901 0 198 200 199 200 199\n");
    TEST_ASSERT_EQUAL_INT(0, comp_rewinds_in("comp_hoist_no_rewind"));
    assert_fault_position_msg_after("comp_hoist_rewind_fault",
                                    "print(\"never\"", "start\n",
                                    "division by zero");
    TEST_ASSERT_EQUAL_INT(1, comp_rewinds_in("comp_hoist_rewind_fault"));
}

/* gitea #1674: a comprehension after a call inside another comprehension's
 * element cannot be built ahead without running before the call (the
 * conservative ordering rule of cg_comp_hoists): the C backend declines it
 * and the VM's value stands. Its twin, the comprehension before the call,
 * lowers. */
void
test_comp_hoist_after_call_declines(void)
{
    assert_codegen_declines("comp_hoist_after_call_declines", 307);
    assert_codegen_value("comp_hoist_before_call", 307);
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
    RUN_TEST(test_list_extend_semantics);
    RUN_TEST(test_list_extend_elem_kinds);
    RUN_TEST(test_list_extend_order_and_alias);
    RUN_TEST(test_list_extend_block_contexts);
    RUN_TEST(test_comp_hoist);
    RUN_TEST(test_comp_hoist_frame_vars);
    RUN_TEST(test_comp_hoist_rewind);
    RUN_TEST(test_comp_hoist_after_call_declines);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
