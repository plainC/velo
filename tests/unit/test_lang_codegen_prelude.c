/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_prelude.c
 * @brief The prelude's builtins (src/velo/lang/stdlib/prelude.velo): both
 *        backends agree and print the ABSOLUTE text below
 *        (tests/lang_cases/codegen/84_prelude.velo, 91_list_ordering.velo,
 *        94_prelude_builtins.velo, 106_prelude_iter.velo,
 *        111_tuple_uniform_positions.velo and
 *        112_range_resumable_negative.velo spell each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "unity.h"

#if VELO_CG_RUNS

/* enumerate needs no import: lazy under for-in (a break stops it), start= by
 * keyword and by position, and collected when bound. */
void
test_prelude_enumerate(void)
{
    assert_codegen_out("prelude_enumerate", "0 a\n1 b\n2 c\n10 a\n3 3 c\n");
}

/* A module's own `enumerate` shadows the prelude's; the dotted form reaches
 * the builtin. */
void
test_prelude_shadowed_by_own_task(void)
{
    assert_codegen_out("prelude_shadowed_by_own_task", "42\n0 x\n1 y\n");
}

/* `<` `<=` `>` `>=` on two lists (a checker rewrite onto the prelude's
 * private helpers): every scalar element kind, prefixes and the empty list. */
void
test_list_order_scalars(void)
{
    assert_codegen_out("list_order_scalars", "True True False False\n"
                                             "False True False True\n"
                                             "True False True True True\n"
                                             "False True True\n"
                                             "True True\n"
                                             "True\n"
                                             "True\n");
}

/* Nested lists recurse through the helper's monomorphization; a struct
 * element needs only __lt__; tuple elements order lexicographically. */
void
test_list_order_elements(void)
{
    assert_codegen_out("list_order_elements", "False True True True\n"
                                              "True False True True\n"
                                              "True False\n"
                                              "True False\n");
}

/* Left operand first, then right, for every operator and along a chain. */
void
test_list_order_eval_order(void)
{
    assert_codegen_out("list_order_eval_order",
                       "a\nb\nTrue\nc\nd\nFalse\ne\nf\nTrue\ng\nh\nFalse\n"
                       "i\nj\nk\nTrue\n");
}

/* A list comparison in every block context of both backends. */
void
test_list_order_block_contexts(void)
{
    assert_codegen_out("list_order_block_contexts", "elif\n"
                                                    "[2]\n"
                                                    "for [5]\n"
                                                    "True\n"
                                                    "match True\n"
                                                    "[[1], [2]]\n"
                                                    "True False\n"
                                                    "row [0]\n"
                                                    "row [1]\n"
                                                    "row [2]\n"
                                                    "ok 2\n"
                                                    "bad True\n"
                                                    "domain True\n"
                                                    "select True True\n"
                                                    "defer True\n");
}

/* A generic body compares per instantiation, and sort.sorted orders a list
 * of lists. */
void
test_list_order_generic(void)
{
    assert_codegen_out("list_order_generic",
                       "True False\n"
                       "[[], [1], [1, 2], [3]]\n"
                       "[[\"a\"], [\"a\", \"z\"], [\"b\", \"a\"]]\n");
}

/* reversed is lazy under for-in and collects when bound; any/all over bools,
 * the empty list included. */
void
test_prelude_reversed_any_all(void)
{
    assert_codegen_out("prelude_reversed_any_all",
                       "3\n2\n"
                       "[3, 2, 1, 0] [\"b\", \"a\"] 0\n"
                       "True False False\n"
                       "True False True\n");
}

/* zip of two and three lists (a checker rewrite onto the prelude's private
 * helpers): lazy, up to the shortest list, collected, struct elements. */
void
test_prelude_zip(void)
{
    assert_codegen_out("prelude_zip", "1 a\n2 b\n"
                                      "1 p 0.5\n2 q 1.5\n3 r 2.5\n"
                                      "2 b\n"
                                      "o 1\nu 3\n"
                                      "3\n4\n3\n"
                                      "0 0\n");
}

/* min/max over a list of every element kind that orders, first of equals
 * wins, key= and default=, and the numeric forms left to the builtin. */
void
test_prelude_min_max(void)
{
    assert_codegen_out("prelude_min_max", "1 5 -1 pear\n"
                                          "c b\"\\x02\"\n"
                                          "[1, \"b\"] [1, 3]\n"
                                          "b a\n"
                                          "fig apple\n"
                                          "a b\n"
                                          "-1 5\n"
                                          "7 5\n"
                                          "3 2.5 9 7\n");
}

/* Each argument once: the list, then key=, then default=; zip's lists left
 * to right. */
void
test_prelude_min_max_eval_order(void)
{
    assert_codegen_out("prelude_min_max_eval_order",
                       "xs\nkey\ndefault\n5\nys\nd\n5\n"
                       "1\n2\n3\n3\n15\n6\n");
}

/* min/max of an empty list faults inside the prelude, with Python's words,
 * reported at the CALLER's statement (a prelude body is frameless). */
void
test_prelude_min_max_empty_faults(void)
{
    assert_fault_position_msg_after("prelude_min_empty_faults", "print(min(e))",
                                    "before\n",
                                    "min() iterable argument is empty");
    assert_fault_position_msg(
        "prelude_max_key_empty_faults",
        "print(max(e, key=", "max() iterable argument is empty");
}

/* The nearest NON-prelude frame is the one named: a user task between main
 * and the prelude, and a user lambda the prelude itself calls (sort's key). */
void
test_prelude_fault_names_the_caller(void)
{
    assert_fault_position_msg_after("prelude_fault_names_user_frame",
                                    "return min(e)", "before\nhelper\n",
                                    "min() iterable argument is empty");
    assert_fault_position_msg_after("prelude_generator_fault_names_for",
                                    "for x in reversed(xs)", "before\n3\n",
                                    "index out of range");
    assert_fault_position_msg_after("prelude_sort_key_fault_names_sort",
                                    ".sort(key=", "before\n",
                                    "division by zero");
}

/* divmod in the block contexts, and its zero divisor (Python's floor rule). */
void
test_prelude_divmod(void)
{
    assert_codegen_out("prelude_divmod_contexts",
                       "i\ni\ni\n73\n[-3, -3] [1, 0, 1]\ndigit 5\ndigit 0\n"
                       "digit 3\n[-4, 3]\nm\narm 1\n"
                       "[0, 1] [7, 0] [1, 0] [0, 1] [2, 0]\n"
                       "first\nlate\n3\ng\n[3, 1]\nd\ndefer [2, 2]\n");
    assert_fault_position_msg_after("prelude_divmod_zero_faults",
                                    "pos_dm: Tuple[int, int] = divmod(7, z)",
                                    "before\n", "division by zero");
}

/* The builtins in every block context of both backends. */
void
test_prelude_builtins_block_contexts(void)
{
    assert_codegen_out("prelude_builtins_block_contexts", "elif\n"
                                                          "[2]\n"
                                                          "for 5\n"
                                                          "for 4\n"
                                                          "6\n"
                                                          "match 6 True\n"
                                                          "[4, 2]\n"
                                                          "4\n"
                                                          "pair 3\n"
                                                          "pair 4\n"
                                                          "pair 3\n"
                                                          "bad -1\n"
                                                          "ok 1\n"
                                                          "domain 2\n"
                                                          "select 5 6\n"
                                                          "defer [6, 2, 4]\n");
}

/* min and zip in generic bodies, checked per instantiation. */
void
test_prelude_builtins_generic(void)
{
    assert_codegen_out("prelude_builtins_generic", "2 a 9\n1 True\n");
}

/* A module's own zip / reversed / all and a local `any` win over the
 * builtins. */
void
test_prelude_builtins_shadowed(void)
{
    assert_codegen_out("prelude_builtins_shadowed", "42 hi! 2\n4 3\n2\n1\n");
}

/* iter(xs) and next(it): a match loop until StopIteration, an exhausted
 * iterator staying exhausted, `!` in a fallible task, struct/str/empty lists,
 * an annotated binding, and an element appended before the end. */
void
test_prelude_iter_next(void)
{
    assert_codegen_out("prelude_iter_next", "3\n1\n2\ndone 0 0\n45\nshort\n"
                                            "p 1\nempty\n78 still done\n");
}

/* next() in a generator, in a method on a field, after an await and a sleep,
 * and in nested blocks; iter() of a generator call collects it first. */
void
test_prelude_iter_contexts(void)
{
    assert_codegen_out("prelude_iter_contexts",
                       "pair 3\npair 7\npair 5\nmade 0\nmade 1\nfirst 0\n"
                       "a b <end> 2\n"
                       "after await 10 10\nloop 20\nafter sleep 1 30\n");
}

/* A module's own next / iter shadow the builtin and the prelude's; after
 * `import prelude`, prelude.iter still reaches the prelude's. */
void
test_prelude_iter_shadowed(void)
{
    assert_codegen_out("prelude_iter_shadowed", "42 3\n");
    assert_codegen_out("prelude_iter_qualified", "2 5\n");
}

/* enumerate / zip over a list of pairs: the mixed tuple holding a same-typed
 * one they yield (gitea #1341). */
void
test_tuple_uniform_position_enumerate(void)
{
    assert_codegen_out("tuple_uniform_position_enumerate",
                       "25\n10 2\n11 12\n12 30\n"
                       "[[0, [1, 2]], [1, [3, 4]], [2, [5, 6]]] 6\n"
                       "a 3\nb 7\nc 11\n");
}

/* The shape as a literal, ==, a param / return / struct field / method, a
 * List / Dict element, and a List / Dict of pairs in a position. */
void
test_tuple_uniform_position_shapes(void)
{
    assert_codegen_out("tuple_uniform_position_shapes",
                       "[5, [9, 6]] [9, 6] 14\nTrue False\n[1, [7]] 7\n4\n"
                       "[3, [4, 6]] 12\n[\"e\", [2, 9]] 7\n"
                       "[[5, [9, 6]], [3, [4, 6]]] 6\n9\n"
                       "[\"pts\", [[1, 2], [3, 4]]] 3 True\n9\n9\n");
}

/* The shape in a generator body, an async task, a parking loop, a Domain
 * body, a method and if / while / match arms, and across a spawn, an await
 * and a channel. */
void
test_tuple_uniform_position_contexts(void)
{
    assert_codegen_out("tuple_uniform_position_contexts",
                       "0 a0b0\n1 a1b1\ncoop 15\n[\"r7\", [2, 1]]\n1\n"
                       "0 0\n1 100\n2 200\n13\nif [5, 6]\nwhile 0 5\n"
                       "while 1 6\nmatch [2, [6, 5]]\n");
    assert_codegen_out("tuple_uniform_position_nested_crossings",
                       "[\"r\", [[4, 5]]]\n[\"c\", [[1, 2], [3, 4]]]\n");
}

/* A negative or run-time range step in a generator body pulled lazily
 * (literal, either run-time sign, a wide span of each, a method generator)
 * and once collected (gitea #1341). */
void
test_range_resumable_negative_gen(void)
{
    assert_codegen_out("range_resumable_negative_gen",
                       "odd 5\nodd 3\nodd 1\nodd -1\nodd -3\n"
                       "down 10\ndown 7\ndown 4\ndown 1\nup 0\nup 4\nup 8\n"
                       "wide run-time 9223372036854775807\nwide run-time 0\n"
                       "wide 9223372036854775807\nwide 0\n[10, 7, 4, 1]\n10\n");
}

/* The same in a parking loop, a coop loop, a Domain body and a method; a
 * run-time step is evaluated once. */
void
test_range_resumable_negative_async(void)
{
    assert_codegen_out("range_resumable_negative_async",
                       "parked 7531\ncoop 18\nstep -1\ndom 3\ndom 2\n"
                       "dom 1\nstep -4\npark 18\nmethod 9\n");
}

/* A zero run-time step faults at the loop on both backends, in a generator
 * and in a parking loop; a parking loop's faulting computed stop is blamed
 * on the loop too. */
void
test_range_resumable_faults(void)
{
    assert_fault_position_msg("range_resumable_zero_step_gen",
                              "for i in range(0, 5, s)",
                              "range() step must not be zero");
    assert_fault_position_msg("range_resumable_zero_step_park",
                              "for i in range(5, 0, z)",
                              "range() step must not be zero");
    assert_fault_position_msg("range_resumable_stop_fault_park",
                              "for i in range(0, xs[3])", "index out of range");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_prelude_enumerate);
    RUN_TEST(test_prelude_shadowed_by_own_task);
    RUN_TEST(test_list_order_scalars);
    RUN_TEST(test_list_order_elements);
    RUN_TEST(test_list_order_eval_order);
    RUN_TEST(test_list_order_block_contexts);
    RUN_TEST(test_list_order_generic);
    RUN_TEST(test_prelude_reversed_any_all);
    RUN_TEST(test_prelude_zip);
    RUN_TEST(test_prelude_min_max);
    RUN_TEST(test_prelude_min_max_eval_order);
    RUN_TEST(test_prelude_min_max_empty_faults);
    RUN_TEST(test_prelude_fault_names_the_caller);
    RUN_TEST(test_prelude_divmod);
    RUN_TEST(test_prelude_builtins_block_contexts);
    RUN_TEST(test_prelude_builtins_generic);
    RUN_TEST(test_prelude_builtins_shadowed);
    RUN_TEST(test_prelude_iter_next);
    RUN_TEST(test_prelude_iter_contexts);
    RUN_TEST(test_prelude_iter_shadowed);
    RUN_TEST(test_tuple_uniform_position_enumerate);
    RUN_TEST(test_tuple_uniform_position_shapes);
    RUN_TEST(test_tuple_uniform_position_contexts);
    RUN_TEST(test_range_resumable_negative_gen);
    RUN_TEST(test_range_resumable_negative_async);
    RUN_TEST(test_range_resumable_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
