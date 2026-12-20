/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_containers_structs_loops.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * containers, structs, tuples, loops and comprehensions.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/containers_structs_loops.velo, the shared helpers
 * in lang_typecheck_harness.c.
 */

#include <stdio.h>

#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

void
test_tc_return_type_none(void)
{
    /* An explicit `-> None` return type is accepted for a value-less body (it
     * matches the same None the checker infers for a returnless task). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict("task f() -> None:\n    \"\"\"d\"\"\"\n    print(1)\n"));
    /* Returning a value from a task declared `-> None` is a type error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_strict("task f() -> None:\n    \"\"\"d\"\"\"\n    return 5\n"));
}

void
test_tc_methods(void)
{
    /* A struct method reads self's fields + is called with obj.m(). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "methods_1"));
    /* Calling a method the struct doesn't have is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "methods_2"));
    /* A method argument is type-checked (self excluded). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "methods_3"));
    /* Wrong method arity is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "methods_4"));
    /* A method body is checked (a bad field access in it is rejected). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "methods_5"));
    /* (A method without a docstring is a note, not an error — see
     * test_tc_docstring_missing_is_a_note.) */
    /* A method must take self (a zero-parameter method is rejected). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "methods_7"));
    /* __str__ is the stringification interface: (self) -> str is well-formed.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "str_method_ok"));
    /* __str__ must return str, and take only self. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "str_method_bad_return"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "str_method_extra_param"));
}

void
test_tc_dict(void)
{
    /* Dict literal + get + set + len are well-typed. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "dict_1"));
    /* A float key type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "dict_2"));
    /* A key of the wrong type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "dict_3"));
    /* A value of the wrong type on assignment is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "dict_4"));
    /* A dict may now cross a spawn boundary (copy-on-write into the child). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "dict_5"));
}

void
test_tc_set(void)
{
    /* Set literal + set()/set(list) + add + contains + len are well-typed. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "set_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "set_2"));
    /* A float element type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "set_3"));
    /* add() of the wrong element type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "set_4"));
    /* A user task named `add` shadows the builtin (not treated as set add). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "set_5"));
    /* A set may now cross a spawn boundary (copy-on-write into the child). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "set_6"));
}

/* A heterogeneous literal with 3+ unjoinable elements is REJECTED at compile
 * time with the "no common type" error, not folded to an accepting type that
 * then segfaulted at runtime (a scalar's bits read as a container pointer). The
 * conflict the fold proves at element 2 must stay sticky through element 3 —
 * see join_literal_elem in typecheck_types_proto.c. Covers all three folding
 * shapes (list, dict value, set); a legitimate 3-element int/float join must
 * still compile.
 */
void
test_tc_hetero_literal_3plus(void)
{
    TEST_ASSERT_TRUE(tc_case_types_msg("typecheck", "hetero3_list_rejected",
                                       "no common type"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "hetero3_dict_value_rejected", "no common type"));
    TEST_ASSERT_TRUE(tc_case_types_msg("typecheck", "hetero3_set_rejected",
                                       "no common type"));
    /* Not over-rejected: int/float widen to float across all three. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "hetero3_int_float_ok"));
}

/* gitea #177 (conditional EXPRESSION `X if C else Y`, DEC-TERN-1/3): the
 * condition must be bool (no truthiness, same rule every other condition-
 * taking form uses), and the two arms are joined via type_join — an
 * unjoinable pair is a compile error naming both arms' types, never a box;
 * a joinable int/float pair widens exactly as a mixed-literal list would. */
void
test_tc_cond_expr(void)
{
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "cond_expr_nonbool_cond_rejected", "must be a bool"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "cond_expr_unjoinable_arms_rejected",
        "conditional expression's arms have incompatible types"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "cond_expr_int_float_widen_ok"));
    /* gitea #595: a container join whose typed elements share no type is
     * itself unjoinable (it used to erase to an element-less container the
     * VM rendered as `[<value>]`), and int/float do not widen under a
     * container (List[int] is not a List[float]). */
    TEST_ASSERT_TRUE(
        tc_case_types_msg("typecheck", "cond_expr_list_none_vs_int_rejected",
                          "'then' is List[None], 'else' is List[int]"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "cond_expr_dict_value_unjoinable_rejected",
        "'then' is Dict[int, None], 'else' is Dict[int, int]"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "nested_literal_none_vs_int_rejected", "no common type"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "nested_literal_int_float_rejected", "no common type"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "cond_expr_nested_int_float_rejected",
        "'then' is List[List[int]], 'else' is List[List[float]]"));
    /* gitea #672: an EXPECTED type reaches the arms -- two variants of a sum
     * (and a None arm) type as the sum in every expected-type position, an
     * arm outside it (or a struct expectation) keeps the join's error; and a
     * list's element type is an appended lambda's expected type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "cond_expr_expected_sum_ok"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "cond_expr_expected_arm_outside_sum_rejected",
        "'then' is Circle, 'else' is Tri"));
    TEST_ASSERT_TRUE(tc_case_types_msg("typecheck",
                                       "cond_expr_expected_struct_rejected",
                                       "'then' is Circle, 'else' is Square"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "append_lambda_infers_from_element_ok"));
    TEST_ASSERT_TRUE(
        tc_case_types_msg("typecheck", "append_lambda_wrong_return_rejected",
                          "cannot append (int) -> str to a list of (int) -> "
                          "int"));
    /* ...and a user METHOD call's argument, not only append's. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "method_arg_lambda_infers_from_param_ok"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "method_arg_lambda_wrong_return_rejected",
        "argument 1 of 'run' expects (int) -> int, got "
        "(int) -> str"));
    /* ...and a call through a function VALUE (gitea #1026). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "func_value_call_empty_literal_args_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "func_value_call_lambda_arg_infers_ok"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "func_value_call_lambda_wrong_return_rejected",
        "argument 1 expects (int) -> int, got (int) -> str"));
}

void
test_tc_char_return(void)
{
    /* gitea #597: a char task returning a char local is fine; the issue's
     * refusal was a trailing (dead) `return 0`, an int, which stays an
     * error -- unreachable returns are still checked. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "char_task_returns_char_local_ok"));
    TEST_ASSERT_TRUE(
        tc_case_types_msg("typecheck", "char_task_dead_int_return_rejected",
                          "returning int from a task declared to return "
                          "char"));
}

/* backlog #26 note (b): check_seq_literal's drive-from-annotation rule (the
 * one that lets `List[Shape] = [Square(3), None]` type-check for a
 * sum/protocol) now also fires for a CONCRETE struct annotation, so
 * `List[Node] = [Node(1), None]` accepts too — None has nothing to join with
 * Node's type, but it fits the slot fine. The drive must not paper over a
 * real mismatch: a non-None element naming an unrelated struct is still
 * rejected. And the extension must not touch the UNTYPED-GENERIC edge: a
 * bare `Box` (a methodless generic struct with no type argument given)
 * drives to nothing usable (its elem/key are the same NULL the checker uses
 * as an untyped wildcard everywhere), so `List[Box] = [Box(1), None]` stays
 * rejected by the ordinary join exactly as before this change — driving
 * from the untyped annotation would have let None through too
 * (assignable(None, <any struct>) is unconditional), silently accepting the
 * one case this slice must not yet admit. Planting an unconditional `return
 * true;` in struct_drive_ok flips this case to accepted (confirmed by
 * hand) — this is the pin that would catch that regression.
 *
 * Review finding: struct_drive_ok's OTHER branch — an already-INSTANTIATED
 * generic struct (`elem != NULL`, e.g. `Box[int]`) is just as concrete as a
 * non-generic struct and must drive too — had no positive pin at all.
 * Narrowing the predicate to `return !generic;` wrongly rejects
 * `List[Box[int]] = [Box(1), None]` ("no common type"); the two rows below
 * close that hole for both the methodless and the monomorphized (methodful,
 * front-end-cloned) generic shapes.
 *
 * ALL THREE positive rows go through tc_case_TYPES (the recording checker),
 * not the plain tc_case: reject_any_literal — the "no common type" check a
 * failed drive falls back to — is gated on `tc->types != NULL`
 * (typecheck_sig.c), which is set only when the caller asks for the recorded
 * types. Under tc_case's plain velo_lang_typecheck, that gate never fires,
 * so a positive row asserted through tc_case cannot actually observe a
 * regression to "silently swallowed as a heterogeneous/any-typed list" —
 * only the recording pass (velo_lang_typecheck_types, "the one every
 * execution backend runs") can. Caught by hand: with `return !generic;`
 * planted, tc_case still reported VELO_SUCCESS for these three rows (the
 * type conflict never surfaced), while tc_case_types correctly reported
 * VELO_ERROR_LANG_TYPE. */
void
test_tc_struct_list_none_element(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "struct_list_none_element_ok"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "struct_list_wrong_struct_rejected", "which is not a"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "struct_list_instantiated_generic_none_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "struct_list_monomorphized_generic_none_ok"));
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "struct_list_untyped_generic_edge_rejected",
        "no common type"));
}

void
test_tc_chan(void)
{
    /* Chan[int] + send(int) + recv -> int are well-typed. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_1"));
    /* A by-reference element type (str) is accepted: it crosses the task
     * boundary in a transferable region. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_2"));
    /* send() of the wrong element type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "chan_3"));
    /* send()/recv() require a channel. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "chan_4"));
    /* A bare (untyped) channel is rejected at the send, so it cannot smuggle a
     * pool object across a task boundary without naming its element type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chan_5",
                          "a channel needs a concrete element type"));
    /* A channel MAY cross a spawn boundary (unlike a struct/list). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_6"));
    /* An unannotated channel (element `any`) is rejected: send() needs a
     * concrete element so the untagged 64-bit slot round-trips. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chan_7",
                          "a channel needs a concrete element type"));
    /* ...and recv() likewise requires a concrete element type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "chan_8"));
    /* The boundary predicate still bites: a Socket is a single-owner handle, so
     * it cannot be a channel element however the channel is annotated. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_case("typecheck", "chan_9"));
    /* A struct element is accepted (deep-copied into the region). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_10"));
    /* A channel element is SHARED (gitea #1451), at any depth of a deep-
     * copied element too; a request channel's payload is not counted, so a
     * channel there or inside it is refused. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_11"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_12"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "chan_13"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chan_19",
                          "a request channel's request or reply cannot be "
                          "or hold a channel"));
    /* An element type that can reach a channel of itself is refused: no
     * counted reference cycle can form (DEC-1451-3). chan_14 also pins the
     * checker's re-entry guard: resolving S's field `Chan[S]` while walking
     * S asked the same question again, without end. */
    static const struct {
        const char *name;
        const char *want;
    } cycles[] = {
        {"chan_14", "S cannot be a channel element: a value of it can hold a "
                    "Chan[S], so a channel could hold itself and never be "
                    "freed"},
        {"chan_15", "B cannot be a channel element: a value of it can hold a "
                    "Chan[B]"},
        {"chan_16", "M cannot be a channel element: a value of it can hold a "
                    "Chan[M]"},
        {"chan_17", "S cannot be a channel element: a value of it can hold "
                    "a Chan[S]"},
    };
    for (size_t i = 0; i < sizeof cycles / sizeof cycles[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", cycles[i].name, cycles[i].want),
            cycles[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_18"));
    /* A long chain of Chan-linked structs is checked once per annotation
     * (it grew about 4x per level when each walk re-checked every Chan it
     * resolved), and its closed twin is still refused. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_20"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chan_21",
                          "cannot be a channel element: a value of it can "
                          "hold a Chan["));
    /* A generic struct's `Chan[T]` field is checked per instance (gitea
     * #1493): at an annotation, at a constructor's inferred instance through
     * a nested generic, and for a cycle closed through an instance. */
    static const struct {
        const char *name;
        const char *want;
    } instances[] = {
        {"chan_22", "W[Socket] field 'ch' holds a Chan[Socket]: Socket is not "
                    "supported as a channel element"},
        {"chan_23", "V[Socket] field 'ch' holds a Chan[Socket]: Socket is not "
                    "supported as a channel element"},
        {"chan_24", "G[H] field 'c' holds a Chan[H]: H cannot be a channel "
                    "element: a value of it can hold a Chan[H]"},
    };
    for (size_t i = 0; i < sizeof instances / sizeof instances[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE,
                                      tc_case_types_msg("typecheck",
                                                        instances[i].name,
                                                        instances[i].want),
                                      instances[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chan_25"));
}

void
test_tc_tuple(void)
{
    /* Tuple literal + iterate + index + len are well-typed (no `mut` needed —
     * a tuple is immutable). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "tuple_1"));
    /* A tuple is immutable: element assignment is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "tuple_2"));
    /* append() requires a list, not a tuple. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "tuple_3"));
    /* A tuple is distinct from a list — not assignable to a List slot. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "tuple_4"));
    /* Element types are invariant: a Tuple[str] is not a Tuple[int]. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "tuple_5"));
    /* tuple_6 sends on an UNANNOTATED Chan() and dies on "a channel needs a
     * concrete element type" — it never reached the element-admission fence
     * (found by review when the fence lifted); kept as the untyped-chan
     * error it actually pins. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_6",
                          "a channel needs a concrete element type"));
}

void
test_tc_for_destructure(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "tuple_unpack_arity",
                                            "cannot destructure"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "for_kv_three_targets",
                                            "exactly two loop variables"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "for_kv_value_immutable",
                                            "cannot change the loop variable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "for_kv_not_destructurable",
                                            "cannot destructure"));
    /* The REWRITE path keeps the rule too (it once silently lost it — the
     * check must run before the mint retargets the loop var). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "for_seq_value_immutable",
                                            "cannot change the loop variable"));
    /* gitea #392: a refinement pattern `T as x` rebinds the loop var too. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "for_var_refine_rebind_rejected",
                                            "cannot change the loop variable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "for_var_refine_other_name_ok"));
}

/* The channel fence, post-lift: a tuple element crosses PER POSITION. */
void
test_tc_tuple_chan(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tuple_chan_ok"));
    /* A single-owner handle does not become crossable inside a tuple. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_chan_handle_rejected",
                          "not supported as a channel element"));
}

/* The heterogeneous product type (fixed arity, per-position static types). */
void
test_tc_tuple_hetero(void)
{
    /* Literal, constant index (incl. negative), per-position match binding,
     * same-type ==, all statically typed — no `any` anywhere. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tuple_hetero_ok"));
    /* A variable index has no static position on a heterogeneous tuple. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_hetero_var_index",
                                            "needs a constant index"));
    /* Iteration needs one element type; a heterogeneous tuple has none. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "tuple_hetero_iter",
                                            "is heterogeneous"));
    /* Arity is part of the type: tuple[int, int] cannot hold a 3-tuple. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_arity_mismatch",
                          "cannot assign Tuple[int, int, int]"));
    /* A constant index is bounds-checked at compile time. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_index_out_of_range",
                                            "tuple index 2 is out of range"));
    /* There is no zero-tuple. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_empty_literal", "no zero-tuple"));
    /* A sequence pattern longer than the tuple's arity can never match. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_seq_pattern_arity",
                                            "can never match"));
}

void
test_tc_range(void)
{
    /* range() in a for-loop (element is int), plus index + len — well-typed. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "range_1"));
    /* range() wants 1..3 args. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "range_2"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "range_3"));
    /* range() arguments must be integers. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "range_4"));
    /* A range is immutable: element assignment is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "range_5"));
    /* A range (a runtime pool object) cannot be a channel's element. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "range_6",
                          "range is not supported as a channel element"));
}

void
test_tc_break_continue(void)
{
    /* break / continue inside a loop are well-typed (for AND while). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "break_continue_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "break_continue_2"));
    /* Nested: break in the inner loop is still inside a loop. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "break_continue_3"));
    /* break / continue OUTSIDE any loop is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "break_continue_4"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "break_continue_5"));
    /* After a loop ends, break is out of scope again. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "break_continue_6"));
}

/* Named loops (gitea #63, slice 1): the checker ACCEPTS a named target
 * (resolving it against a name-tagged loop stack, replacing the old bare
 * loop_depth counter) even though both backends still decline LOWERING one
 * — see test_lang_codegen.c's and test_lang_vm.c's own #63 pins for that
 * half. */
void
test_tc_named_loops(void)
{
    /* Accept shapes: for+as, while+as, coop for+as, and a multi-target
     * for+as all check exactly like their unlabeled twins. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "named_loop_for_as_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "named_loop_while_as_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "named_loop_coop_for_as_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "named_loop_multitarget_for_as_ok"));
    /* The fixed-depth stack's overflow boundary (the review's Should-fix):
     * 33 nested loops must produce the clean too-deep diagnostic, never
     * memory corruption -- and this pin fails if the cap or its message
     * drifts. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "named_loop_depth_overflow",
                                            "loops nested too deeply"));
    /* DEC-63-6: a duplicate label among ENCLOSING loops is a compile error,
     * not innermost-wins shadowing. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "named_loop_dup_label",
                          "label 'outer' is already used by an enclosing "
                          "loop"));
    /* DEC-63-6: an unresolvable label is a compile error, resolved the same
     * way `d.cancel()` resolves its Domain name. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "named_loop_unknown_label",
                                            "'nope' is not an enclosing loop"));
    /* Labels are never values: using one as an expression is an ordinary
     * unbound-name error, not a special-cased one. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case("typecheck", "named_loop_label_not_value"));
    /* A label mints no symbol-table entry, so it never collides with a real
     * variable of the same name (the dtype_names_free-style pin). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "named_loop_label_coexists_with_var"));
    /* DEC-63-2(c): the defer-escape rule generalizes to "the named target's
     * own depth must be strictly greater than defer_loop_depth" — illegal
     * when the name resolves to the loop the defer body is itself running
     * inside (the same circularity break_in_defer bans, unlabeled), legal
     * when it resolves to a loop the defer body opens ITSELF. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "named_break_escapes_defer",
                          "'break outer' inside a defer body: a defer runs "
                          "AT an exit, so it cannot introduce one"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "named_break_in_defer_own_loop_ok"));
}

/* gitea #79 slice 1 + slice 2a: the `parallel for` checker rules — the
 * mutation rule (DEC-79-2), the synchronous-body fence (DEC-79-14), the
 * break/continue-out ban (DEC-79-11), all now on the RESULT-BINDING surface
 * slice 2a requires (L-DEC-2/L-DEC-3, docs/parallel-for.md §10.1): a sized
 * iterable, a bare-expression tail that fills each result slot, and an
 * Array[T] result (annotated or inferred). Backends still decline the
 * construct, so tc_case (checker-only) is where the substantive behaviour is
 * pinned; the accept cases return VELO_SUCCESS precisely because the backend
 * is never reached here. See docs/parallel-for.md. */
void
test_tc_parallel_for(void)
{
    /* The mutation rule: writing OUTER state is rejected in the user's own
     * words — every syntactic form of the write. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_outer_scalar_mut",
                          "in a parallel for you can only mutate what you "
                          "create inside the loop; 'total' is declared "
                          "outside it"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_outer_augmented",
                          "you can only mutate what you create inside the "
                          "loop"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_outer_index",
                          "you can only mutate what you create inside the "
                          "loop"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_outer_append",
                          "you can only mutate what you create inside the "
                          "loop"));
    /* a `mut` alias of an outer list launders the write: refused at the
     * binding, on both checker entry points. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "parallel_for_outer_alias_mut"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "parallel_for_outer_alias_mut",
                                            "would alias it"));
    /* ...through an element, a dict `get`, a tuple, a conditional arm and a
     * later rebinding too; a scalar element and a copy are no alias. */
    static const char *const k_alias_rows[] = {
        "parallel_for_outer_alias_element",
        "parallel_for_outer_alias_dict_get",
        "parallel_for_outer_alias_tuple",
        "parallel_for_outer_alias_conditional",
        "parallel_for_outer_alias_rebind",
        "parallel_for_outer_alias_call",
        "parallel_for_outer_alias_for_var",
        "parallel_for_outer_alias_list_literal",
        "parallel_for_outer_alias_get_optional",
        "parallel_for_outer_alias_lambda",
    };
    for (size_t i = 0; i < sizeof k_alias_rows / sizeof k_alias_rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                              tc_case("typecheck", k_alias_rows[i]));
        TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                              tc_case_types_msg("typecheck", k_alias_rows[i],
                                                "declared outside it"));
    }
    /* the caller's advice still ends the message */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "parallel_for_outer_alias_tuple",
                                            "deepcopy"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "parallel_for_outer_alias_read_only_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "parallel_for_outer_alias_scalar_element_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "parallel_for_outer_alias_scalar_element_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "parallel_for_outer_struct_read_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "parallel_for_inner_copy_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "parallel_for_inner_copy_ok"));
    /* one task per iteration past the registry: a constant count is
     * refused at compile time; a chunked loop of the same count is not */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_per_iteration_past_registry",
                          "parallel for over 70000 iterations: a Chan, shared "
                          "or TLS capture needs a task per iteration, at most "
                          "65534; split the range"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "parallel_for_chunked_past_registry_ok"));
    /* ...but mutating a loop-LOCAL binding, and READING outer state, are both
     * fine (the rule forbids writes to shared state, nothing else). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "parallel_for_inner_mut_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "parallel_for_read_outer_ok"));

    /* The synchronous-body fence (DEC-79-14): a parking/spawning construct in
     * the body is rejected so each child stays a plain sync kernel. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_sleep_body",
                          "'sleep' is not allowed in a parallel for body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_spawn_body",
                          "'with Domain()' is not allowed in a parallel for "
                          "body"));

    /* The break/continue-out ban (DEC-79-11): a jump resolving to the parallel
     * loop is rejected... */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_break_out",
                          "'break' cannot leave a parallel for"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_continue_out",
                          "'continue' cannot leave a parallel for"));
    /* ...and so is a `return`, in a task returning None too. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_return_out",
                          "'return' cannot leave a parallel for"));
    /* ...and so are `fail` and a postfix `!`: the body is its own task, so
     * an error could only be lost with its slot (gitea #1744). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_fail_out",
                          "'fail' cannot leave a parallel for"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "parallel_for_bang_out",
                                            "'!' cannot leave a parallel for"));
    /* A `!` in the iterable runs in the enclosing task: accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "parallel_for_bang_in_iterable_ok"));
    /* ...but a break targeting a NESTED PLAIN loop is fine (the ban keys on
     * the resolved target, not on being textually inside a parallel body). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "parallel_for_nested_break_ok"));

    /* gitea #79 slice 2a (L-DEC-3): a `parallel while` has no iterable at
     * all, so a result binding over one can never satisfy the sized-iterable
     * requirement — every such binding is rejected structurally, superseding
     * slice 1's parallel_while_outer_mut (the mutation rule it pinned through
     * `parallel while` is no longer reachable there; parallel_for_outer_*
     * above still pin it through the construct that CAN produce a result). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_while_no_sized_iterable",
                          "a parallel while has no sized iterable to "
                          "pre-allocate a result from"));

    /* Regression (review Should-fix): a loop-LOCAL mutation stays accepted
     * even when a legal outer re-type forces the divergent back-edge re-check
     * — the re-check must reuse pass-1's parallel boundary, not recompute a
     * higher one from the merged symbol table. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "parallel_for_diverged_local_ok"));

    /* ---- slice 2a: the RESULT-BINDING surface itself ------------------- */

    /* L-DEC-2: the bare (result-less) form slice 1 parsed is now rejected by
     * the checker — the parser still accepts the shape. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_bare_rejected",
                          "a parallel for must produce a result"));

    /* L-DEC-3: the iterable must be SIZED (range / list / array / tuple) so
     * the result can be pre-allocated — a Set is not in that list. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_unsized_iterable_rejected",
                          "a parallel for needs a sized iterable"));

    /* The body's tail must be a bare value expression: neither "no tail at
     * all" nor a multi-path (if/match) tail is accepted in this slice. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_no_tail_rejected",
                          "a parallel for body must end in a value "
                          "expression that fills each slot"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_if_tail_rejected",
                          "if/match tails are not yet supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_match_tail_rejected",
                          "if/match tails are not yet supported"));

    /* The result type: an ANNOTATED Array[T] (with a widening tail type) and
     * an UNANNOTATED (inferred) one are both accepted; any non-Array
     * annotation is rejected. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "parallel_for_result_type_annotated_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "parallel_for_result_type_inferred_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_non_array_annotation_rejected",
                          "a parallel for produces an Array[T]"));

    /* ---- gitea #79 N-D slice: a Tensor[T, […]] result, tail = one ROW --- */

    /* A rank-2 result whose tail yields the matching trailing row shape
     * type-checks; a rank-3 result, a row count that disagrees with `range`
     * and more than 14 captures are refused (the desugar lowers none). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "parallel_for_nd_row_shape_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "parallel_for_nd_rank3_result_rejected",
                          "fills a Tensor of rank 2 at most"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_nd_count_mismatch_rejected",
                          "fills one row per iteration, but"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_capture_overflow_15_rejected",
                          "captures more than 14 outer variables"));
    /* A capture of a kind a parallel for cannot lower (no backend would run
     * the loop) is refused at the loop, naming the variable and its type. */
    static const struct {
        const char *name;
        const char *want;
    } caps[] = {
        {"parallel_for_capture_char_rejected", "captures 'c' of type char"},
        {"parallel_for_capture_enum_rejected", "captures 'c' of type Color"},
        {"parallel_for_capture_optional_rejected",
         "captures 'k' of type int | None"},
        {"parallel_for_capture_bytes_rejected", "captures 'b' of type bytes"},
        {"parallel_for_capture_tensor_rejected",
         "captures 't' of type Tensor[F32, [2, 3]]"},
    };
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", caps[i].name, caps[i].want),
            caps[i].name);
    }
    /* A row shape or dtype that disagrees with the declared result's trailing
     * dims is a clear type error, not a silent decline. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_nd_row_shape_mismatch_rejected",
                          "which cannot fill"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "parallel_for_nd_row_dtype_mismatch_rejected",
                          "which cannot fill"));
}

void
test_tc_comprehension(void)
{
    /* A list comprehension's element type flows to the result: [x*x for x in
     * range] is List[int], assignable to a List[int] slot. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "comprehension_1"));
    /* The filter is truthiness (any type). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "comprehension_2"));
    /* Set + dict comprehensions type to Set[T] / Dict[K,V]. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "comprehension_3"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "comprehension_4"));
    /* The bound variable is typed from the element type: iterating a
     * List[Point] binds a Point, so a field access resolves. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "comprehension_5"));
    /* The result type is real: a List[int] comprehension is not a List[str]. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "comprehension_6"));
    /* Iterating a non-iterable is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "comprehension_7"));
    /* A non-scalar set element is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "comprehension_8"));
}

/* Lazy-generators slice 1: `yield e` is a checked AST node (no longer a
 * parse-time append desugar) — its value checks against the declared
 * `-> yields T`; a bare return is exhaustion (legal); and a generator body
 * cannot suspend (sleep / coop / recv / spawn / await / select / Domain),
 * because an instance is a consumer-driven sub-machine nothing could ever
 * resume. */
void
test_tc_generator_yields(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_yield_type_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "gen_yield_type_mismatch"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_bare_return_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "gen_park_sleep"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "gen_park_coop"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "gen_park_recv"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "gen_park_domain"));
    /* A file `with` desugars to a BLOCK (LET + try/finally) in the parser
     * and never reaches the walk's WITH arm — synchronous, stays legal. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_with_file_ok"));
    /* Generator ARGUMENTS are SHARED with the caller (the instance ALIASES
     * the consumer's pools, so both backends mutate the caller's value
     * identically — the slice-2 borrow rules were lifted with the aliasing
     * rework). Every former rejection shape now simply RUNS; the shared
     * semantics are pinned by the gen_shared_* parity cases. These cases
     * pin that the shapes CHECK cleanly. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_mut_append"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_method_call"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_field_store"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_read_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_pass_to_call"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_method_param_mutation"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_pass_kwarg"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_read_through_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_param_field_escape"));
    /* Of the remaining rejected constructs: the SPAWN arm is reachable
     * (`spawn h() inside d` with a non-domain `d` reaches the walk before
     * the domain check), but HEAD rejected the same program too — a case
     * asserting only the error code would have no teeth, so it pins
     * nothing. The AWAIT and SELECT arms are unreachable outright (both
     * need a real future operand, which needs a spawn the walk catches
     * first, and a future is not annotatable) — defense in depth against
     * future surface growth. */
}

/* set[Struct] admission (slice 2): allowed iff the struct has both __eq__ and
 * __hash__ (so the set can dedup by value); missing either is rejected. */
void
test_tc_struct_set(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "set_struct_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "set_struct_needs_eq_hash"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "set_struct_only_eq"));
    /* gitea #89: the same rejection, but for a STRUCT FIELD rather than a
     * local — proves the ordering fix didn't just always admit a struct
     * field, only one that will actually be hashable. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "set_struct_field_needs_eq_hash"));
}

void
test_tc_iteration(void)
{
    /* Iterating a string binds a str character. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "iteration_1"));
    /* Iterating a set binds its element type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "iteration_2"));
    /* Iterating a dict binds its key type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "iteration_3"));
    /* The bound element type is precise: a set-of-int element is not a str. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "iteration_4"));
    /* Iterating a non-iterable (an int) is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "iteration_5"));
    /* A comprehension over a string. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "iteration_6"));
}

void
test_tc_print(void)
{
    /* print() is variadic and accepts any value. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "print_1"));
    /* No arguments is fine. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "print_2"));
    /* print returns None: using its result as an int is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "print_3"));
}

void
test_tc_calls_and_returns_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "calls_and_returns_ok"));
}

void
test_tc_inferred_local_is_retypable(void)
{
    /* A bare `x = e` infers x; reassigning it at another type re-infers rather
     * than conflicting (here true division re-types x from int to float). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "inferred_local_is_retypable_1"));
    /* The same name bound at different types in mutually-exclusive branches. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "inferred_local_is_retypable_2"));
}

void
test_tc_annotated_local_is_fixed(void)
{
    /* An annotated local keeps its declared type — a float cannot be stored. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "annotated_local_is_fixed"));
}

/* ---- list element types ------------------------------------------------- */

void
test_tc_list_element_types_ok(void)
{
    /* A homogeneous literal matches its annotation; indexing yields the element
     * type. A bare `list` (element-untyped) is rejected — every container
     * annotation must name its element type so all backends stay static. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "list_element_types_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "list_bare_rejected"));
    /* The N2 tombstones (naming freeze R2), one message pin per container —
     * the review neutered all four arms and the suite stayed green, so the
     * MESSAGE is the deliverable (the error code alone cannot tell the
     * tombstone from the bare-untyped rule). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "list_lowercase_renamed",
                                            "was renamed"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dict_lowercase_renamed",
                                            "was renamed"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "set_lowercase_renamed", "was renamed"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_lowercase_renamed",
                                            "was renamed"));
    /* The I14 dunder-table repair, both directions: a LIVE dunder
     * (__contains__) refuses set_priority; a method merely NAMED like a
     * former phantom (__in__) is ordinary and may. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_contains_no_set_priority",
                                            "'__contains__' dunder"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_getitem_no_set_priority",
                                            "'__getitem__' dunder"));
    /* DG2's guard-table extension, pinned the same way: the review
     * removed just these two rows and the whole suite stayed green while
     * set_priority() in the dunders silently compiled. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_floordiv_no_set_priority",
                                            "'__floordiv__' dunder"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_pow_no_set_priority",
                                            "'__pow__' dunder"));
    /* LOADED, not bare: the case imports velo.TaskPriority, and the bare
     * helper runs no module graph (the recorded FFI-gated-helper lesson's
     * sibling). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck",
                       "ordinary_method_named_like_phantom_dunder"));
    /* A bare `x = []` / `x = {}` (a NEW binding from an empty literal) has no
     * inferable element type — it needs an annotation; the annotated form is
     * fine. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "empty_list_needs_annotation"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "empty_dict_needs_annotation"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "empty_container_mut_needs_annotation"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "empty_container_annotated_ok"));
    /* gitea #797 (DEC-753-1 (b)): iterating an UNCONSTRAINED empty literal is
     * refused like `xs = []` is; a constrained one stays legal. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_for_in_empty_list",
                          "an empty list needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_for_in_empty_dict",
                          "an empty dict needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_for_in_empty_set_call",
                          "an empty set needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_list_comp_over_empty_list",
                          "an empty list needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_dict_comp_over_empty_list",
                          "an empty list needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "empty_iter_set_comp_over_empty_set_call",
                          "an empty set needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_dict_comp_over_empty_dict",
                          "an empty dict needs a type annotation: it has no "
                          "element to bind the loop variable to"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_repro_use_binder",
                          "an empty list needs a type annotation"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_repro_str_binder",
                          "an empty list needs a type annotation"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_iter_repro_print_comp",
                          "an empty list needs a type annotation"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "empty_iter_slice_of_empty",
                                            "needs a type annotation"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "empty_iter_keys_of_empty",
                                            "needs a type annotation"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "empty_iter_constrained_ok"));
    /* gitea #409: `set()` is the empty set literal's twin. A new unannotated
     * binding, or an unannotated return, leaves Set[<none>] to reach a struct
     * add and fault at run time; both are compile errors naming the fix. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "empty_set_call_needs_annotation",
                                            "an empty set needs a type "
                                            "annotation (e.g. `x: Set[int] "
                                            "= set()`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "empty_set_call_mut_needs_annotation",
                          "an empty set needs a type "
                          "annotation (e.g. `x: Set[int] = set()`)"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "empty_set_call_annotated_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "empty_set_call_shadowed_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "set_return_unannotated_rejected",
            "cannot infer the element type of the set task 'fresh' returns - "
            "annotate its return type (e.g. `-> Set[int]`)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "set_return_generic_name_unmangled",
                              "set task 'g[int]' returns", "___G___"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "set_return_annotated_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "set_return_method_unannotated_rejected",
            "cannot infer the element type of the set method 'fresh' returns"));
}

void
test_tc_list_mutation_ok(void)
{
    /* Index assignment + append; a store may widen an int into a float slot. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "list_mutation_ok_1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck",
                "list_mutation_ok_2")); /* int widens into float slot
                                         */
    /* Immutable by default: each in-place mutation through a non-`mut` binding
     * is rejected — append, index-assign, add, and field-set. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "list_mutation_ok_3"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "list_mutation_ok_4"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "list_mutation_ok_5"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "list_mutation_ok_6"));
}

void
test_tc_error_list_mutation_type(void)
{
    /* Storing/appending a float into a List[int] is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_list_mutation_type_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_list_mutation_type_2"));
    /* append onto a non-list. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_list_mutation_type_3"));
}

void
test_tc_for_var_takes_element_type(void)
{
    /* The loop variable is the list's element type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "for_var_takes_element_type"));
}

void
test_tc_error_list_bad_arity(void)
{
    /* A list takes a single element type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_list_bad_arity"));
}

void
test_tc_error_mixed_literal_vs_annotation(void)
{
    /* [1, 2.0] infers list[float]; not assignable to a List[int]. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_mixed_literal_vs_annotation"));
}

/* ---- structs ------------------------------------------------------------ */

void
test_tc_struct_ok(void)
{
    /* Construction, field read/write, a struct parameter, a struct field. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "struct_ok_1"));
    /* int construction arg widens to a float field. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "struct_ok_2"));
}

void
test_tc_recursive_struct_ok(void)
{
    /* Self-referential and mutually-recursive struct types resolve, and None is
     * assignable to a struct field/param/return/local (nullable references). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "recursive_struct_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "recursive_struct_ok_2"));
}

void
test_tc_error_non_none_bad_field_still_rejected(void)
{
    /* Nullability only admits None — a wrong concrete type is still an error.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck",
                "error_non_none_bad_field_still_rejected")); /* int into a Node
                                                                field */
}

void
test_tc_struct_field_and_nested(void)
{
    /* A struct field whose type is another struct; nominal field types flow. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "struct_field_and_nested"));
}

void
test_tc_error_struct_bad_field_type(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_struct_bad_field_type"));
}

void
test_tc_error_struct_arity(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_struct_arity"));
}

void
test_tc_error_struct_task_name_collision(void)
{
    /* A task and a struct cannot share a name — `Foo(...)` would be ambiguous
     * and the backends disagreed on the winner, so the checker rejects it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("struct Foo:\n    x: int\n\n"
           "task Foo() -> int:\n    \"\"\"d\"\"\"\n    return 1\n\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 2\n"));
}

void
test_tc_error_type_shadows_builtin(void)
{
    /* A struct/enum/protocol/sum cannot be named like a built-in type: `x:
     * List` would be ambiguous between the builtin and the declaration (the
     * annotation resolved to the builtin, the constructor to the struct). The
     * names are reserved, as they already are for type parameters. `File`
     * covers a name the reserve list was missing before it was completed. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("struct List:\n    x: int\n\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("enum File:\n    A\n    B\n\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n"));
}

void
test_tc_error_unknown_field(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_unknown_field"));
}

void
test_tc_error_field_access_non_struct(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_field_access_non_struct"));
}

void
test_tc_field_through_list_element(void)
{
    /* With nested/recursive element types, a list-of-struct element IS
     * resolvable: `xs[0].x` type-checks (xs inferred List[P]). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "field_through_list_element_1"));
    /* But an absent field on the element struct is still rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "field_through_list_element_2"));
}

void
test_tc_error_duplicate_field(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_duplicate_field"));
}

void
test_tc_error_struct_field_write_type(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_struct_field_write_type"));
}

void
test_tc_struct_crosses_task_boundary(void)
{
    /* A struct may now be a spawn argument — it is copy-on-written into the
     * child (roadmap #3). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "struct_crosses_task_boundary_1"));
    /* And a nested list of structs (the whole graph is deep-copied). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "struct_crosses_task_boundary_2"));
    /* None to a struct param still crosses (it carries no pooled reference). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "struct_crosses_task_boundary_3"));
}

void
test_tc_container_eq(void)
{
    /* `==`/`!=` between two containers of the same comparable type is a
     * structural compare yielding bool (list/set/dict of scalars). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "container_eq_ok"));
    /* Different container types (list[int] vs list[str]) don't compare. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_container_eq_mismatch"));
    /* A container of structs would need the element's own __eq__ (a later
     * slice), so it is rejected rather than compared by identity. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_struct_container_eq"));
}

/* `for m in E`: the enum's name in iterable position is its members' list;
 * a local of that name wins, and only an enum's name iterates. */
void
test_tc_enum_iter(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_enum_iter_member",
                                            "requires a list"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "error_enum_iter_struct_name",
                                            "unbound name 'P'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_enum_iter_flags_no_single_bit",
                          "enum 'Empty' has no member to iterate"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_enum_iter_elem_type",
                                            "got int and Color"));
}

void
test_tc_container_methods(void)
{
    /* append/add are methods now (#29 S4): the free spelling is retired, and
     * an unknown method on a list is a distinct "has no method" error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_append_free"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_list_no_method"));
    /* insert(i, v) is a list method with Python's clamping, so none of its
     * misuses is a runtime fault: each is a type error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_insert_free",
                          "'insert' is a method; call it as <list>.insert"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_insert_index_type",
                                            "insert()'s index must be an int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_insert_elem_type",
                          "cannot insert str into a list of int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_insert_set",
                                            "has no method 'insert'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_insert_immutable",
                                            "cannot mutate"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_insert_arity",
                          "insert() takes an index and a value"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "dunder_ro_insert",
                                            "dunder '__len__' is read-only"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_d7_insert_param_rejected",
                          "cannot store 'x' into the caller's 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_d1_defer_body_insert_rejected",
                          "cannot mutate 'm': it shares immutable 'ys'"));
    /* extend(ys) takes a List of the receiver's own element type; any other
     * iterable is spelled through a comprehension. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_extend_free",
                          "'extend' is a method; call it as <list>.extend"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_extend_elem_type",
                                            "cannot extend List[int] with "
                                            "List[str]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_extend_int_into_float",
                                            "cannot extend List[float] with "
                                            "List[int]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_extend_set_arg",
                                            "extend() takes a List, got "
                                            "Set[int] (build one with a "
                                            "comprehension"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_extend_range_arg",
                                            "extend() takes a List, got "
                                            "range"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "extend_comprehension_arg"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_extend_set_receiver",
                                            "has no method 'extend'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_extend_immutable",
                                            "cannot mutate"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_extend_const",
                                            "cannot mutate the const 'XS'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_extend_arity",
                                            "extend() takes one list"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "dunder_ro_extend",
                                            "dunder '__len__' is read-only: "
                                            "extend() mutates 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_d7_extend_param_rejected",
                          "cannot store 'x' into the caller's 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "frozen_d7_extend_scalar_param_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_extend_holds_immutable",
                          "cannot mutate a member of 'm': it holds "
                          "immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_d1_defer_body_extend_rejected",
                          "cannot mutate 'm': it shares immutable 'ys'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "frozen_d7_defer_body_extend_rejected",
                          "cannot store 'z' into the caller's 'self': it "
                          "shares immutable parameter 'x'"));
    /* sum(it[, start]): int or float elements of a List, Set or range; the
     * result is the plain element type and start must fit it. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sum_str",
                                            "sum() cannot add str elements: "
                                            "use ''.join(xs)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sum_bool",
                                            "sum() adds int or float "
                                            "elements, got bool"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sum_dict",
                                            "sum() takes a List, a Set or a "
                                            "range, got Dict[int, int]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sum_tuple",
                                            "sum() takes a List, a Set or a "
                                            "range, got Tuple[int, int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sum_float_start_is_float",
                          "cannot assign float to 'x' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sum_unknown_kwarg",
                          "sum() takes an iterable and an optional start"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sum_start_twice",
                          "sum() takes an iterable and an optional start"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sum_start_str",
                          "sum()'s start must be an int or a float, got "
                          "str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_sum_start_bool",
                          "sum()'s start must be an int or a float, got "
                          "bool"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "sum_start_typing"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_sum_arity",
                                            "sum() takes an iterable and an "
                                            "optional start"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_sum_result_type",
                                            "cannot assign float to 'x' of "
                                            "type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "sum_refined_elements_plain_result"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "sum_user_task_shadows"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "sum_generic_body"));
}

/* gitea #66, DEC-66-1/2/4: constant-index positional projection on a struct
 * — the ONE gap named tuples were declined in favor of closing. `p[i]` for a
 * struct with no `__getitem__` is the field read `p.f(i)`; a struct WITH
 * `__getitem__` (dunder_protocol_ok, getitem_dunder_infer_ok above) keeps
 * dispatching through it. The read-only rule (DEC-66-3, `p[0] = v` stays an
 * error) is already pinned by test_dn3_dunder_refusals's
 * setitem_missing_names_it — untouched by this arm, since it lives in
 * check_assign_target, not the INDEX expression arm. */
void
test_tc_struct_index_projection(void)
{
    /* A VARIABLE index has no static position: field access resolves to an
     * index at compile time, and a uniform tuple's fallback (every position
     * has the same type, so a variable index is fine) has no struct
     * equivalent — a struct has no such uniform fallback to fall back to. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_index_var_rejected",
                          "needs a constant index or a field name"));
    /* A constant index is bounds-checked against the DECLARED field count. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_index_out_of_range",
                          "is out of range for Point (2 fields)"));
    /* An opaque @extern handle has no velo-declared field list. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_index_extern_rejected",
                          "indexing requires an Array, list, tuple, range, "
                          "string, bytes, or dict"));
    /* A SUM-typed base is not itself a struct; match the variant out first. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_index_sum_rejected",
                          "indexing requires an Array, list, tuple, range, "
                          "string, bytes, or dict"));
    /* Review finding: a struct's declared FIELD COUNT has no cap the way a
     * tuple's arity does (TC_MAX_TUPLE_ARITY, 16) — the for-loop unpack
     * mint builds one target assign per position through a fixed 16-entry
     * table, so a struct with more than 16 fields must be refused before
     * that mint runs, rather than reading past the table's end. Confirmed
     * under ASan (a global-buffer-overflow read before this check existed);
     * the boundary that must still work (exactly 16 fields) is pinned as
     * struct_index_ok_16 in test_lang_codegen.c. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "struct_index_for_unpack_over_arity_cap_rejected",
                          "cannot be for-loop destructured"));
}

void
test_tc_slice(void)
{
    /* `s[a:b]` is a str and `xs[a:b]` a list of the same element type — the
     * result types flow. A third `:step` segment (gitea #65 slice 1) types
     * the same way, including a NON-literal step. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "slice_ok"));
    /* A slice bound must be an integer; only strings/lists slice (not a dict);
     * a slice is read-only, not an assignment target. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_slice_bound_type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_slice_dict"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_slice_assign"));
    /* The slice step must be an integer too. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_slice_step_type"));
    /* A LITERAL zero step is a compile error (DEC-65-3) — the compiler can
     * see a literal, unlike range()'s fault-only equivalent. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_slice_step_zero"));
}

void
test_tc_dict_views(void)
{
    /* keys()/values() -> list[K]/list[V], get(k, default) -> V; the result
     * types flow into annotated bindings. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "dict_views_ok"));
    /* A dict has only keys/values/get; keys() takes no args; get()'s key and
     * default must match the dict's K and V. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_dict_no_method"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_dict_keys_args"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_dict_get_key_type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_dict_get_default_type"));
}

void
test_tc_len_on_non_list(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "len_on_non_list"));
}

/* `{}` parses as an empty DICT (an empty set has no spelling of its own), so
 * a Set[T] expectation DISAMBIGUATES it — the checker rewrites the node into
 * an empty SET literal, the way `[]` already takes its element type from the
 * annotation. Every expected-type path participates: an annotated let, a
 * reassignment, a return. What must NOT change: an unannotated `{}` is still
 * the empty-container error, and a NON-empty dict against a Set[T] is still a
 * type error. */
void
test_tc_empty_set_literal_from_annotation(void)
{
    /* Accepted: the annotation drives `{}` to set[T]. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut s: Set[int] = {}\n"
                             "    s.add(3)\n"
                             "    return len(s)\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut s: Set[str] = {}\n"
                             "    s.add(\"a\")\n"
                             "    return len(s)\n"));
    /* A reassignment and a return flow the expected type the same way. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut s: Set[int] = {}\n"
                             "    s.add(1)\n"
                             "    s = {}\n"
                             "    return len(s)\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task mk() -> Set[int]:\n    \"\"\"d\"\"\"\n"
                             "    return {}\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    s: Set[int] = mk()\n"
                             "    return len(s)\n"));
    /* A call ARGUMENT, a struct FIELD assignment, and a dict ELEMENT
     * assignment flow the expected type too — the last two go through the
     * ASSIGN arms, not check_expr_expected's callers above, and were caught
     * missing in review (`[]` worked there, `{}` did not). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task take(s: Set[int]) -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    return len(s)\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return take({})\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("struct Bag:\n"
                             "    items: Set[int]\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut b: Bag = Bag({1})\n"
                             "    b.items = {}\n"
                             "    return len(b.items)\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut d: Dict[str, Set[int]] = {}\n"
                             "    d[\"a\"] = {}\n"
                             "    return len(d)\n"));
    /* Unchanged: no annotation is still the empty-container error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut s = {}\n"
                             "    return 0\n"));
    /* Unchanged: a NON-empty dict is not disambiguated — still a type error.
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut s: Set[int] = {1: 2}\n"
                             "    return 0\n"));
    /* Unchanged: a Dict annotation keeps `{}` a dict. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    mut d: Dict[str, int] = {}\n"
                             "    d[\"a\"] = 1\n"
                             "    return len(d)\n"));
}

/* Dict keys are unified with the SET-ELEMENT rule through the one
 * hashable_key_ok predicate: enum/char keys admitted (int-valued in the
 * slot), a STRUCT key with the __eq__/__hash__ matched pair admitted (the
 * struct-key slice), one without rejected, float still out — the messages
 * pin WHICH rule rejected. */
static void
test_typecheck_dict_key_set_rule(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "dict_enum_char_keys_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "dict_struct_key_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dict_struct_key_needs_eq_hash",
                                            "needs both __eq__ and __hash__"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "dict_2", "a dict key must be"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "dict_protocol_key_refused",
                          "a protocol value cannot be a dict key: '==' on a "
                          "protocol is identity"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "set_protocol_element_refused",
                          "a protocol value cannot be a set element: '==' on "
                          "a protocol is identity; key by an int or str id it "
                          "exposes, or a struct with __eq__ and __hash__"));
}

/* gitea #1834: a tuple of keys keys a Set and a Dict; a position that is no
 * key is refused by name (tests/lang_cases/typecheck/tuple_keys.velo). */
static void
test_typecheck_tuple_keys(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"tuple_key_float_refused",
         "a tuple set element ('Tuple[int, float]') must hold only int, str, "
         "bytes, bool, enum, char or a tuple of them; position 1 is float"},
        {"tuple_key_struct_refused",
         "a tuple dict key ('Tuple[P, int]') must hold only int, str, bytes, "
         "bool, enum, char or a tuple of them; position 0 is P"},
        {"tuple_key_optional_refused",
         "a tuple set element ('Tuple[int, int | None]') must hold only int, "
         "str, bytes, bool, enum, char or a tuple of them; position 1 is "
         "int | None"},
        {"tuple_key_nested_list_refused",
         "position 1 is Tuple[str, List[int]]"},
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tuple_keys_ok"));
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* gitea #1862: `P | None` IS `P`, but a None struct has no __hash__. A
 * `P | None` key annotation and a literal None inserted into a struct-keyed
 * container are refused (the VM segfaulted, native faulted); a present value
 * and a List of `P | None` stay accepted. */
static void
test_typecheck_struct_key_none_refused(void)
{
    static const char k_none_elem[] =
        "None cannot be a Set element of type P: a None struct has no "
        "__hash__";
    static const char k_none_key[] =
        "None cannot be a Dict key of type P: a None struct has no __hash__";
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_set_optional_elem_refused",
                          "a set element cannot be 'P | None': a None struct "
                          "has no __hash__; use 'P' and insert only a "
                          "present value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_dict_optional_key_refused",
                          "a dict key cannot be 'P | None': a None struct has "
                          "no __hash__; use 'P' and insert only a present "
                          "value"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_set_add_none_refused",
                                            k_none_elem));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_dict_store_none_key_refused",
                          k_none_key));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_dict_setdefault_none_refused",
                          k_none_key));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_set_comprehension_none_refused",
                          k_none_elem));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "struct_key_present_ok"));
}

/* Chan(cap)'s checker surface (review S7 — B1/B2 both lived here untested):
 * the two admitted spellings, and every rejected shape with the ceiling. */
static void
test_typecheck_chan_cap(void)
{
    struct {
        const char *body;
        bool ok;
    } rows[] = {
        {"    ch: Chan[int] = Chan(2)\n", true},
        {"    ch: Chan[int] = Chan(cap=2)\n", true},
        {"    ch: Chan[int] = Chan(0)\n", false},
        {"    ch: Chan[int] = Chan(-1)\n", false},
        {"    n: int = 2\n    ch: Chan[int] = Chan(n + 1)\n", true},
        {"    ch: Chan[int] = Chan(len(\"a\"))\n", true},
        {"    ch: Chan[int] = Chan(1.5)\n", false},
        {"    ch: Chan[int] = Chan(True)\n", false},
        {"    ch: Chan[int] = Chan(\"a\")\n", false},
        {"    ch: Chan[int] = Chan(2, 3)\n", false},
        {"    ch: Chan[int] = Chan(bogus=2)\n", false},
        {"    ch: Chan[int] = Chan(9999999999999)\n", false},
        {"    ch: Chan[int] = Chan(2147483647)\n", true},
        {"    ch: Chan[int] = Chan(2147483648)\n", false},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        char src[256];
        int n = snprintf(src, sizeof src,
                         "\"\"\"m\"\"\"\n"
                         "task main() -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "%s"
                         "    send(ch, 1)\n"
                         "    return len(ch)\n",
                         rows[r].body);
        TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof src);
        velo_error_code_t rc = tc_src(src);
        if (rows[r].ok) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, rows[r].body);
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc, rows[r].body);
        }
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_return_type_none);
    RUN_TEST(test_tc_methods);
    RUN_TEST(test_tc_dict);
    RUN_TEST(test_tc_set);
    RUN_TEST(test_tc_hetero_literal_3plus);
    RUN_TEST(test_tc_cond_expr);
    RUN_TEST(test_tc_char_return);
    RUN_TEST(test_tc_struct_list_none_element);
    RUN_TEST(test_tc_chan);
    RUN_TEST(test_tc_tuple);
    RUN_TEST(test_tc_tuple_hetero);
    RUN_TEST(test_tc_tuple_chan);
    RUN_TEST(test_tc_for_destructure);
    RUN_TEST(test_tc_range);
    RUN_TEST(test_tc_comprehension);
    RUN_TEST(test_tc_iteration);
    RUN_TEST(test_tc_print);
    RUN_TEST(test_tc_break_continue);
    RUN_TEST(test_tc_named_loops);
    RUN_TEST(test_tc_parallel_for);
    RUN_TEST(test_tc_calls_and_returns_ok);
    RUN_TEST(test_tc_inferred_local_is_retypable);
    RUN_TEST(test_tc_annotated_local_is_fixed);
    RUN_TEST(test_tc_list_element_types_ok);
    RUN_TEST(test_tc_list_mutation_ok);
    RUN_TEST(test_tc_error_list_mutation_type);
    RUN_TEST(test_tc_for_var_takes_element_type);
    RUN_TEST(test_tc_error_list_bad_arity);
    RUN_TEST(test_tc_error_mixed_literal_vs_annotation);
    RUN_TEST(test_tc_struct_ok);
    RUN_TEST(test_tc_recursive_struct_ok);
    RUN_TEST(test_tc_error_non_none_bad_field_still_rejected);
    RUN_TEST(test_tc_struct_field_and_nested);
    RUN_TEST(test_tc_error_struct_bad_field_type);
    RUN_TEST(test_tc_error_struct_arity);
    RUN_TEST(test_tc_error_struct_task_name_collision);
    RUN_TEST(test_tc_error_type_shadows_builtin);
    RUN_TEST(test_tc_error_unknown_field);
    RUN_TEST(test_tc_error_field_access_non_struct);
    RUN_TEST(test_tc_field_through_list_element);
    RUN_TEST(test_tc_error_duplicate_field);
    RUN_TEST(test_tc_error_struct_field_write_type);
    RUN_TEST(test_tc_struct_crosses_task_boundary);
    RUN_TEST(test_tc_container_eq);
    RUN_TEST(test_tc_container_methods);
    RUN_TEST(test_tc_enum_iter);
    RUN_TEST(test_tc_struct_index_projection);
    RUN_TEST(test_tc_slice);
    RUN_TEST(test_tc_dict_views);
    RUN_TEST(test_tc_len_on_non_list);
    RUN_TEST(test_tc_empty_set_literal_from_annotation);
    RUN_TEST(test_tc_struct_set);
    RUN_TEST(test_tc_generator_yields);
    RUN_TEST(test_typecheck_dict_key_set_rule);
    RUN_TEST(test_typecheck_struct_key_none_refused);
    RUN_TEST(test_typecheck_tuple_keys);
    RUN_TEST(test_typecheck_chan_cap);
    return UNITY_END();
}
