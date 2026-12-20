/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_match.c
 * @brief `match` pattern lowering on both backends
 *        (tests/lang_cases/codegen/53_match_none_cell.velo,
 *        54_match_failed_binds.velo, 118_match_error_or.velo,
 *        119_generic_struct_explicit.velo, 127_match_list_nested.velo,
 *        136_domain_print_await.velo, 138_match_or_dead_none.velo,
 *        148_match_variant_as.velo, 153_match_literal_class_mismatch.velo,
 *        162_match_sum_total.velo;
 *        an or of mixed tuples at a List element, gitea #1632, and of
 *        same-typed tuples, gitea #1643), and a print() that awaits in a
 *        Domain body, a match arm's among them (gitea #1421), and an
 *        or-pattern mixing a dead `None` alternative with live ones (gitea
 *        #1674).
 *
 * Each row pins the VM's value ABSOLUTELY and either compares the native run
 * to it or proves the C backend's gate declines the shape. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* gitea #1038: `case None:` over a sum or protocol subject (a two-slot cell)
 * compares the narrowed object on the VM, at the top, as an or-pattern
 * alternative, at a struct field, tuple position, list element or mapping
 * value, and over a generic subject bound to a sum. The C
 * backend lowers it at the top of an arm and as an or-alternative (struct, sum,
 * protocol and generic subjects, guarded and parking arms) and at a struct
 * field, tuple position, list element and mapping value, and a struct
 * pattern at a sum- or protocol-valued field. */
void
test_match_none_cell_subject(void)
{
    assert_codegen_value("match_none_sum_subject", 1234);
    assert_codegen_value("match_none_protocol_subject", 17);
    assert_codegen_value("match_none_nested_positions", 12345678);
    assert_codegen_value("match_struct_pattern_at_cell_field", 786543);
    assert_codegen_value("match_struct_pattern_at_cell_field_tagged_root",
                         901007);
    assert_codegen_value("match_none_native_positions", 17264579);
    assert_codegen_value("match_none_native_positions_park", 321000);
    assert_codegen_value("match_none_native_cells", 7003910321LL);
    assert_codegen_value("match_none_generic_subject", 1212);
    assert_codegen_value("match_none_or_struct_alt", 243211);
    assert_codegen_value("match_none_guard_and_park", 321);
    assert_codegen_value("match_none_generator_and_concrete_guard", 7210);
}

/* gitea #1037: an arm whose pattern fails part-way binds none of its names
 * (struct, nested struct, list, tuple and mapping patterns, plain and
 * parking, and or-pattern alternatives), and a guard failing after a full match
 * leaves them bound. */
void
test_match_failed_arm_binds_nothing(void)
{
    assert_codegen_out("match_failed_arm_binds_nothing",
                       "9\n9\n9\n9\n9\n95\n12\n7\nnine\n5\n");
    assert_codegen_out("match_failed_or_alternative_binds_nothing",
                       "9\n5\n9\n5\n");
    assert_codegen_out("match_failed_guard_keeps_binds", "35\n");
}

/* gitea #1483: an arm ending in `fault(msg)` leaves the join, so a name
 * assigned in the other arms is definitely assigned after an if/elif/else
 * chain and after a match. 6 + 20 + 100 + 5 + 3. */
void
test_fault_arm_definite_assign(void)
{
    assert_codegen_value("fault_arm_definite_assign", 134);
}

/* gitea #2115: a match whose subject faults leaves at the subject, through
 * its fault edge (the armed defer runs), and no arm runs, in a sync task, over
 * a `T | None` subject, in an async task (its subject in the run and in the
 * goto machine, an arm parking) and in a generator. Natively the
 * arms ran on the zeroed subject and the ok arm's str read segfaulted. */
void
test_fault_match_subject_leaves(void)
{
    assert_fault_position_msg_after("fault_match_subject_leaves",
                                    "fault(\"pick: zero\")", "2\n",
                                    "pick: zero");
    assert_fault_position_msg_after("fault_match_subject_optional",
                                    "fault(\"find: zero\")", "2\n",
                                    "find: zero");
    assert_fault_position_msg_after("fault_match_subject_defer",
                                    "fault(\"pick: zero\")", "deferred\n",
                                    "pick: zero");
    assert_fault_position_msg_after("fault_match_subject_async",
                                    "fault(\"pick: zero\")", "3\n",
                                    "pick: zero");
    assert_fault_position_msg_after("fault_match_subject_goto_machine",
                                    "fault(\"pick: zero\")", "2\n",
                                    "pick: zero");
    assert_fault_position_msg_after("fault_match_subject_generator",
                                    "fault(\"pick: zero\")", "ok arm\n2\n",
                                    "pick: zero");
}

/* DEC-1039-1: an or of error variants over a fallible subject binds the
 * matched variant's fields, in every block context. */
void
test_match_error_or(void)
{
    assert_codegen_out("match_error_or",
                       "ok 0\nab 1 a\nab 2 b\nc 3\nok 0\nguarded 7\n"
                       "err parked b 2\nc parked 3\n101 101 3 40\ndom b\n"
                       "0abc\n");
}

/* gitea #1556: `Box[int](3)` / `Recorder[int, str]([], [])` resolve as the
 * annotated `b: Box[int] = Box(3)` does, for a methodless and a methodful
 * generic, with an argument-less empty list bound by the spelled type. */
void
test_generic_struct_explicit_ctor(void)
{
    assert_codegen_out("generic_struct_explicit_ctor", "13\nfours\n");
    assert_codegen_out("generic_struct_explicit_ctor_cloned", "3\n");
}

/* gitea #1278 (row c): a nested sequence pattern under a List subject --
 * same-typed and mixed tuple elements, List elements, a struct and a sum at a
 * mixed tuple's position, an or of nested sequences, a List-typed position
 * of a tuple subject -- in every block context. */
void
test_match_list_nested(void)
{
    assert_codegen_out("match_list_nested_shapes",
                       "zeros 2 3\nbig 36 3\ntwo 4 3\nthree 7 5\nother\n"
                       "one-a\nsingle 5 xy\nz 5 w\nother\nhit\n"
                       "miss 2.5 False\nlx 9\nother\nthree 6\nempty 8\n"
                       "deep s 4\nshallow 9\nother\naxis 3 4\npt 6\nother\n"
                       "sq 2 a\ncirc 3 b\nother\nor 7 8\nor 6 9\nplain 8\n"
                       "five 42\none 3 4\nany 5\n");
    assert_codegen_out("match_list_nested_contexts",
                       "nested other 0 3\nnested 1 1 4\nparked 5 5\n24 10\n"
                       "dom x 4 y\nab g1a ab \n");
}

/* gitea #1632: an or of mixed-tuple sequences directly at a List element, and
 * at a homogeneous tuple subject's position, in every block context. */
void
test_match_list_elem_or_tuples(void)
{
    assert_codegen_out("match_list_elem_or_tuples",
                       "one-or-two a\none-or-two b\nother\npair 9 d\n"
                       "pair 8 e\nother\nmid q\nother\nab\ncd\nother\n");
    assert_codegen_out("match_list_elem_or_tuples_contexts",
                       "t:a\nloop b 0 0\nt:?\nloop other\ndeep 5 u\n"
                       "deep 7 v\ndeep2 8 w\ndeep other\nparked p\ndom b\n"
                       "gen other\ngen other\ngen g\ngen other\n"
                       "defer arm a\ndeferred\n");
}

/* gitea #1643: an or of same-typed-tuple sequences directly at a List
 * element, and at a same-typed tuple subject's position, in every block
 * context. */
void
test_match_list_elem_or_same_tuples(void)
{
    assert_codegen_out("match_list_elem_or_same_tuples",
                       "one-or-two 10\none-or-two 20\nother\npair 7 8\n"
                       "pair 6 5\nother\nmid 11\nmid 12\nother\nname x\n"
                       "name y\nname other\nfloat 0.25\nfloat 0.75\n"
                       "float other\npairs 2 3\npairs 5 6\npairs other\n");
    assert_codegen_out("match_list_elem_or_same_tuples_contexts",
                       "t:10\nloop 20 0 0\nt:?\nloop other\nparked 40\n"
                       "dom 20\ngen other\ngen other\ngen 70\ngen other\n"
                       "defer arm 10\ndeferred\n");
}

/* gitea #1421: a print() whose arguments await a future, in a Domain body:
 * one await, several awaits beside literals and locals (a struct-argument
 * and a float child), a sum of two awaits, an if branch, both arms of a match
 * over an optional, a coop loop, a nested Domain and a select arm. Then a
 * `case None:` arm over a subject the checker narrowed to int (or str): it
 * never matches, in a Domain body and in a plain match. */
void
test_domain_print_await(void)
{
    assert_codegen_out("domain_print_await_contexts",
                       "14\nmixed 3 5 + 2.5 True\n6\nif 6\nsome 3 10\n"
                       "none 12\ncoop 0 0\ncoop 1 2\nnested 16 18\n"
                       "select 20 22\n");
    assert_codegen_out("domain_print_await_narrowed_none",
                       "k 3 10\nplain 3\nstr s\n");
}

/* gitea #1674: `case None | 3:` over a subject the checker narrowed to int
 * (float, bool, str, an enum) drops the dead `None` and tests the live
 * alternatives: in a task body, a for/if, a while, a struct method, a
 * generator, a defer body, a guarded arm, a Domain body around a park and a
 * select arm; over an un-narrowed optional the `None` stays live. */
void
test_match_or_dead_none(void)
{
    assert_codegen_out("match_or_dead_none_contexts",
                       "task 3\nfor-if one\nfor-if two\nwhile 0\nwhile 1\n"
                       "bool\nstr b\nenum S\nthree other\ngen 10\nbody\n"
                       "defer\nguard\ndomain 10\nselect 14\n"
                       "live hit hit miss hit hit miss\n");
}

/* A literal pattern of the other comparability class than its subject never
 * matches, as on the VM: `case 5:` over a str, `case "a":` over an int, float,
 * enum, struct field or tuple position, alone or in an or-pattern beside a live
 * alternative, in a task, after a park and in a generator. */
void
test_match_literal_class_mismatch(void)
{
    assert_codegen_out("match_literal_class_mismatch",
                       "3 4 5 2 3 2 2\n3 4 3 4 1 2\n3 3 2 3\n2 12\n2\n");
}

/* gitea #1779: `case V as v:` over a sum subject binds the SAME object at the
 * variant's type (identity, a write through it visible in the tree), guarded,
 * nested at a field, a tuple position and a variant's field, in a method, a
 * parking arm, a lambda, a generator and a Domain body, a dispatch with no
 * wildcard, and a generic body's clones
 * (148_match_variant_as.velo). */
void
test_match_variant_as(void)
{
    assert_codegen_out("match_variant_as_identity",
                       "node 2 True\nleaf x\nsmall 0\nnone\nnode 2 True\n"
                       "99 2 True\n");
    assert_codegen_out("match_variant_as_nested",
                       "box 1 7 True\nbox leaf 2 l\nbox none\n"
                       "pair 7 1 True\npair other 2\nbelow 1 7 True\n");
    assert_codegen_out("match_variant_as_contexts",
                       "method 5\npark 14\nleaf abc\nlambda 15\ngen 5\n"
                       "domain 5\n");
    assert_codegen_out("match_variant_as_dispatch", "12 12 -1\n");
    assert_codegen_out("match_variant_as_generic", "3 -1 5\n");
    assert_codegen_out("match_variant_as_fallible",
                       "one -3 #Bad\nok 8\nbad -2\nworse zero\nok 5\n7 14\n");
    assert_codegen_out("match_fallible_optional_narrows",
                       "120\nbad -1\nnone\nn3 2\nbad -1\nnone\n4\n");
    assert_codegen_out("match_fallible_optional_rebound_name", "5\nxy\n");
    assert_codegen_out("match_variant_as_protocol",
                       "3 6 9\nTrue\n1 5\nparked 5\n");
}

/* A sum match with an unguarded arm per variant and an unguarded
 * `case None:` is total: a function returns through each arm, and a local
 * every arm assigns is assigned after it (162_match_sum_total.velo). */
void
test_match_sum_total(void)
{
    assert_codegen_out("match_sum_total_returns", "9 3 some 18 3\n"
                                                  "2 5 some 20 7\n"
                                                  "-1 0 none -1 -2\n");
    assert_codegen_out("match_sum_total_assigns", "on 4\noff idle\nunknown\n");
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
    RUN_TEST(test_match_none_cell_subject);
    RUN_TEST(test_match_failed_arm_binds_nothing);
    RUN_TEST(test_fault_arm_definite_assign);
    RUN_TEST(test_fault_match_subject_leaves);
    RUN_TEST(test_match_error_or);
    RUN_TEST(test_generic_struct_explicit_ctor);
    RUN_TEST(test_match_list_nested);
    RUN_TEST(test_match_list_elem_or_tuples);
    RUN_TEST(test_match_list_elem_or_same_tuples);
    RUN_TEST(test_domain_print_await);
    RUN_TEST(test_match_or_dead_none);
    RUN_TEST(test_match_literal_class_mismatch);
    RUN_TEST(test_match_variant_as);
    RUN_TEST(test_match_sum_total);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
