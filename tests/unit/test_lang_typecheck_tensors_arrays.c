/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_tensors_arrays.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * arrays, tensors, dtypes and symbolic dimensions.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/tensors_arrays.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/checkstats.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* CONST GENERICS — the checker's half (gitea #49 T1, docs/tensor-design.md).
 *
 * Every rejection asserts its MESSAGE, not just the code. Four different rules
 * refuse a badly-spelled generic argument list, and two of them are each
 * other's mirror (a type where a value belongs, a value where a type belongs);
 * a code-only assertion would let either mask the other, which is precisely
 * the discrimination these messages exist to make. */
void
test_typecheck_const_generics(void)
{
    /* ACCEPTED, first: an over-rejection here is as much a bug as an
     * under-rejection and is cheaper to miss. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "constgen_ok"));

    /* THE SCOPE DECISION, said in the diagnostic so a reader meets it rather
     * than a bare "unsupported". */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_struct_value_param",
                          "a struct may not take a const-generic value "
                          "parameter yet (DEC-49-T1-SPLIT: tasks only); see "
                          "docs/tensor-design.md"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_non_int_value_param",
                          "'int' is the only value-parameter type in v1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_bounded_type_param",
                          "bounded type parameters ('T: Shape') are not "
                          "supported yet: take the protocol as the parameter "
                          "type (`x: Shape`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_bounded_struct_type_param",
                          "bounded type parameters ('T: Shape') are not "
                          "supported yet"));

    /* THE FOLD. A value argument reaches the ONE constant evaluator, and a
     * runtime expression is refused by NAMING the parameter — the caller adds
     * that name because only the caller knows it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_non_constant_arg",
                          "the value argument for 'N' of 'f' must fold to a "
                          "compile-time int constant"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "constgen_float_arg",
                                            "must be an int, got float"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "constgen_str_arg",
                                            "must be an int, got str"));

    /* THE SPELLING RULES, both ways. The mixed case takes the WHOLE list
     * (a values-only list is refused, so admitting one later stays
     * compatible); a type-only generic takes NO list, because inference
     * remains its only mechanism in T1. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_arity_mismatch",
                          "'f' takes 2 generic arguments, got 1 — a "
                          "const-generic task takes its WHOLE '[…]' list, in "
                          "declaration order"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_missing_explicit_list",
                          "'f' declares the const-generic value parameter 'N', "
                          "and no argument's shape names it — spell the whole "
                          "generic argument list at the call ('f[…](…)')"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_bracket_on_type_only_generic",
                          "takes only TYPE parameters, and those are inferred "
                          "from the call's arguments"));

    /* THE TWO MIRRORS, each with its own message. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_type_where_value",
                          "'N' of 'f' is a const-generic VALUE parameter "
                          "('N: int'), so its argument is a constant int — "
                          "'int' is a type"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_value_where_type",
                          "'T' of 'f' is a TYPE parameter, so its argument is "
                          "a type"));

    /* THE RESERVED NAME — the hygiene half of the substitution. A clone gets
     * the folded literal spliced over every IDENT spelling `N`, which is sound
     * only while nothing re-binds it; both a `mut N` and a loop variable are
     * refused, and a `N` in a TYPE position gets the value-where-type message
     * rather than "unknown type". */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_rebinds_value_param_name",
                                            "the name is reserved — read it, "
                                            "never re-bind it (rename this "
                                            "one)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_loop_var_shadows_value_param",
                          "the name is reserved — read it, never re-bind it "
                          "(rename this one)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_value_param_as_type",
                                            "not a type"));

    /* THE CEILING, and the point of the row is the MESSAGE: the count cap is
     * the same one a type-generic hits, and reporting "more than 64 distinct
     * types" about a program that named ONE type and 65 values sends the
     * reader hunting for a generic that does not exist. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_recursion_ceiling",
                          "const-generic recursion in 'down' never stops: "
                          "over 64 instantiations — 'f[N]' calling 'f[N - 1]' "
                          "needs a base case (an '@if' on the value)"));

    /* T1's explicit list is CONCRETE-ONLY: a generic passing its own type
     * parameter on is refused rather than half-supported. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_arg_not_concrete",
                                            "must be a CONCRETE type"));

    /* A MULTI-ARGUMENT BRACKET that is not an instantiation. The parser now
     * accepts the shape (it must, for `f[8, 4]`), so the checker owns the
     * refusal — and it must refuse, because an INDEX reaching a backend with
     * arguments in `items` would have them silently ignored.
     *
     * BOTH EVALUATING POSITIONS, which is the whole reason the refusal is a
     * named predicate (reject_multi_arg_bracket). The expression arm had it;
     * the assignment TARGET arm did not, and everything under that arm reads
     * `target->b` alone — so `xs[0, nosuchname] = 5` MEASURED as `xs[0] = 5`
     * with the extra name never resolved, on both backends, with parity
     * calling the wrong program correct. The augmented and dict-target rows
     * reach the same arm two other ways. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_multi_arg_subscript",
                                            "a subscript takes ONE index"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_multi_arg_assign_target",
                                            "a subscript takes ONE index"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_multi_arg_aug_assign_target",
                          "a subscript takes ONE index"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "constgen_multi_arg_dict_target",
                                            "a subscript takes ONE index"));
    /* A PARAMETER DEFAULT is evaluated at the caller's site, which the clone's
     * substitution does not reach — so it is refused BY NAME rather than
     * surfacing as a bare "unbound name 'N'", which would contradict the rule
     * that a value parameter is readable in expressions. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "constgen_default_reads_value_param",
                          "a parameter default may not read 'N', the "
                          "const-generic value parameter of 'rep' (T1) — read "
                          "it in the body"));

    /* IDEMPOTENT. The resolver REWRITES the call's callee (retarget_calls
     * collapses the bracket onto the plain clone name), which is exactly the
     * shape whose second run can answer differently. */
    assert_check_is_idempotent("typecheck", "constgen_ok");
    assert_check_is_idempotent("typecheck", "constgen_type_where_value");
    assert_check_is_idempotent("typecheck", "constgen_arity_mismatch");
    /* NOT the recursion ceiling, and the reason is PRE-EXISTING rather than
     * const-generic: a check that fails INSIDE monomorphization leaves its
     * clones appended to the program, so a second check of the same tree sees
     * them as ordinary top-level tasks and reports something else. MEASURED at
     * 7fc2c9d1 on the existing type-generic runaway
     * ("polyrec_mutual_rejected"): run 1 says "keeps re-instantiating itself at
     * a strictly BIGGER type", run 2 says "has two instantiations that
     * specialize to the same name". The const-generic ceiling inherits exactly
     * that, and pinning it here would pin the pre-existing defect rather than
     * this slice. */
}

/* THE T2 DTYPE SPELLINGS RESERVE NOTHING (gitea #49 phase T2).
 *
 * `F32`, `BF16`, `I8` and the rest name storage formats, and T3 will recognise
 * them INSIDE an `Array[...]` / `Tensor[...]` bracket — contextually, the way
 * `where` is contextual (the #44 slice-1 precedent), never as global keywords.
 * A user struct, enum, field, method or local named `F32` must therefore keep
 * compiling, and the cheapest moment to pin that is BEFORE the bracket exists:
 * the day it lands, a lexer-level or scope-level shortcut turns this case red
 * instead of turning somebody's program red. */
void
test_typecheck_dtype_names_are_free_in_user_scope(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "dtype_names_free"));
}

/* ARRAY[T] / ARRAY[T, N] — the v1 surface (gitea #49 phase T3). */
void
test_typecheck_array_surface(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "array_ok"));
}

/* THE COMPILE-TIME HALF of the #44 DEC-4-FAULT-SEAM rule: a violation the
 * compiler can see is an error, and only a FIXED length plus a FOLDED index
 * makes it visible. The runtime half is pinned in test_lang_codegen's
 * fault-position suite, on both backends at once. */
void
test_typecheck_array_static_bounds(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_static_index_out_of_range",
                          "index 7 is out of range for Array[F32, 4]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "array_static_negative_index_out_of_range",
                          "index -5 is out of range for Array[F32, 4]"));
}

/* THE BRACKET's own diagnostics. Each names the spelling that would work,
 * because "Array takes 1..2 arguments" is an arity count and not advice. */
void
test_typecheck_array_bracket_diagnostics(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "array_bad_dtype",
                                            "'int' is not a storage format"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "array_bare",
                                            "an Array needs a storage format"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_dynamic_needs_length",
                          "a dynamic Array[F32] needs its length"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_fixed_takes_no_length",
                          "Array[F32, 4] already has its length"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_zero_length",
                          "an Array's length must be between 1 and 268435456"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_reserved_name",
                          "'Array' shadows a built-in type name"));
    /* The grammar widening that lets `Array[F32, 8]` parse admits a value in
     * EVERY type bracket; this is the checker refusing one where no name takes
     * it, which is the half that keeps `List[3]` an error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_value_where_a_type_belongs",
                          "expected a type here, not a value"));
}

/* ASSIGNABILITY BETWEEN TWO FIXED LENGTHS IS STRICT. The fixed length is what
 * makes a bounds violation a compile error; a coercion between two of them
 * throws that away silently, so it does not exist. (Fixed -> DYNAMIC is the
 * one relaxation, and it has its own suite below.) */
void
test_typecheck_array_assignability_is_strict(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_length_strict",
                          "cannot assign Array[F32, 4] to 'a' of type "
                          "Array[F32, 8]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_dynamic_is_not_fixed",
                          "cannot assign Array[F32] to 'a' of type "
                          "Array[F32, 4]"));
}

/* DEC-49-WIDEN: `Array[F32, 8]` FLOWS INTO `Array[F32]`, ONE WAY ONLY.
 *
 * The gitea #44 refinement argument, verbatim. A fixed-length block genuinely
 * IS a rank-1 block of run-time length, so the subset flows out freely and
 * nothing is lost but a compile-time fact; the way IN needs a check that does
 * not exist, because no run-time site can test a length and EARN the fixed
 * type. Refusing the reverse is the absence of a mechanism, not conservatism.
 *
 * FOUR REFUSALS RIDE WITH THE ONE ACCEPTANCE, and each is a different axis that
 * a "widening" could be mistaken to include: the reverse (the DEC's whole
 * point), the DTYPE (which would have to copy a block), the RANK (there is no
 * dynamically-shaped tensor above rank 1 to widen into), and an ELEMENT
 * position (invariant — the fence answers first today). The acceptance case is
 * the one with teeth for the arm itself; the four would pass at master too, and
 * are here so a later relaxation cannot take an axis nobody ruled on. */
void
test_typecheck_array_widens_to_dynamic(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_widens_to_dynamic"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_widen_reverse_param",
                          "argument 'a' of 'takes' expects Array[F32, 4], got "
                          "Array[F32]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_widen_dtype_is_exact",
                          "argument 'a' of 'takes' expects Array[F64], got "
                          "Array[F32, 4]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_widen_does_not_cross_rank",
                          "argument 'a' of 'takes' expects Array[I32], got "
                          "Tensor[I32, [2, 3]]"));
    /* gitea #111 C1b admitted a LIST ELEMENT, so this row flips: what it now
     * pins is that the widening rule itself still applies inside a container
     * — the case builds a `List[Array[F32]]` from sized blocks. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "array_widen_not_in_element_position"));
    /* T4b is UNCHANGED: a value that has already widened is dynamic, and a
     * dimension variable still refuses to take an extent from a run-time
     * length — the same message the directly-constructed dynamic argument
     * gets, from the same place. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_widen_binds_no_dimension",
                          "'sized' cannot infer dimension 'N' from argument "
                          "'a': its length is only known at run time"));
}

/* THE v1 FENCE, one case per position it refuses.
 *
 * These are CHECKER refusals rather than native gate declines, and the
 * distinction is the point: a decline would leave the VM happily running a
 * program the C backend cannot lower — this project's costliest defect class
 * wearing a "safe" label. Fencing the CONTAINER positions as well as the
 * crossing ones is what makes the crossing fence airtight without a
 * nested-type walk: `chan_elem_boundary_ok` admits a list or a struct without
 * looking inside it, by documented design.
 *
 * IT IS THE DIAGNOSTIC, NOT THE GUARANTEE. A whitelist of positions can only
 * refuse a listed one, and this one has lost seven: four wrappers (below) and
 * then every INFERRED container type, which reached a spawn and
 * heap-use-after-freed. `lang_value_deepcopy`'s ARRAY arm is what makes the
 * property true; these cases pin that the message names the position.
 *
 * ITERATION AND PRINT are fenced for their own reasons (an indexed iteration
 * protocol an Array's widened element does not fit; a whole-block render two
 * float formatters would have to agree on), and both messages carry the
 * one-line rewrite. */
void
test_typecheck_array_v1_fences(void)
{
    static const char *const positions[] = {
        "array_fence_tuple_position",
        "a tuple position",
        "array_fence_chan_element",
        "a channel element",
    };
    for (size_t i = 0; i < sizeof positions / sizeof positions[0]; i += 2) {
        char want[160];
        (void)snprintf(want, sizeof want, "cannot be %s yet", positions[i + 1]);
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", positions[i], want));
    }
    /* SIX POSITIONS HAVE LEFT THE FENCE (gitea #111): a STRUCT FIELD, a
     * spawned task's PARAMETER and its RESULT (C1a), then a LIST ELEMENT, a
     * DICT VALUE and the OK HALF of a fallible `!` (C1b) — all cross by
     * ALIGNED DEEP COPY now, on both backends. They keep their case programs —
     * which are exactly the shapes that used to be refused — and assert the
     * opposite, so a fence accidentally re-grown over any of them is a failure
     * here rather than a silent loss of `struct Model` or of
     * `List[Array[F32]]` (docs/classifier-app-design.md §3 G1 / §1.1). The
     * COPY itself (and that it is a copy, not a share) is pinned where it can
     * be observed: the codegen-parity cases in test_lang_codegen.c mutate the
     * receiving side. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_struct_field"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_spawn_param"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_spawn_result"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_list_element"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "array_fence_dict_value"));
    /* ITER-ARRAY (gitea #78/#80, DEC-ITER-3) NARROWED this fence to rank>1:
     * a rank-1 Array now iterates (array_rank1_iterates below, and the
     * codegen-parity pins), so this case moved to a rank-2 Tensor to keep
     * pinning the part that stays fenced. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_not_iterable",
                          "is not iterable — iterating a rank>1 "
                          "Array/Tensor would yield row views"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "array_rank1_iterates"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_not_printable",
                          "cannot print an Array[F32, 4] directly"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "array_in_container_not_printable",
                                            "it holds an Array"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "array_in_dict_not_printable",
                                            "it holds an Array"));
}

/* THE FOUR POSITIONS THE FENCE MISSED ON ITS FIRST WRITING, each found by
 * probing rather than by argument, and each an actual crossing: measured
 * before the fix, `spawn` of a variadic task and of a generic-struct-at-Array
 * both RAN, handing a child a borrowed pointer into the parent's pool.
 *
 * They share one shape, and it is the lesson: the spawn fence reads the
 * callee's DECLARED parameter and return types, so any construct that WRAPS an
 * Array in something else — a variadic's list, a kwargs dict, a generic
 * struct's type argument, a fallible union's ok half — presents the wrapper to
 * that fence and passes. Each is closed where the wrapper is FORMED instead. */
void
test_typecheck_array_fence_wrapped_positions(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_fence_varargs_element",
                          "cannot be a variadic '*args' element yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_fence_kwargs_value",
                          "cannot be a variadic '**kwargs' value yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_fence_generic_type_argument",
                          "cannot be a generic struct's type argument yet"));
    /* gitea #756: the INFERRED arm (a constructor call, no annotation) leaked
     * a binding-scratch level on its refusal, so the Debug checker aborted on
     * its exit assert instead of reporting. Reaching the message at all is the
     * pin: the abort kills the harness. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_struct_at_tensor_refused",
                          "cannot be a generic struct's type argument yet"));
    /* gitea #763: a tuple element / key renders its real spelling, not the
     * kind_name() fallback `any`. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "set_element_tuple_spelling",
                          "a tuple set element ('Tuple[int, float]')"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "dict_key_tuple_spelling",
                          "a tuple dict key ('Tuple[int, float]')"));
    /* THE OK HALF LEFT THE FENCE (gitea #111 C1b) and its row is kept,
     * flipped — the same treatment the three C1a positions got. It was one of
     * the four WRAPPERS this function is about, and it is the one that turned
     * out to need the least: the union is a by-value struct holding ONE
     * pointer, so the whole widening is eu_cname_buf admitting the ctype plus
     * one velo_cgarray_copy inside the fulfill's `is_err` guard. The other
     * three wrappers stay refused above. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "array_fence_errunion_ok_half"));
    /* Not a crossing — a cross-PRODUCT. gitea #44 slice 4a settled that a
     * by-reference base's predicate may only test `self` against None, and an
     * Array is never None, so a refinement over one could carry no predicate
     * at all while minting the whole `T ! RefineError` construction surface. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_refine_base_refused",
                          "'ArrRef' refines Array[F32], which carries no "
                          "predicate a refinement could check"));
}

/* THE INFERRED-CONTAINER CLASS, and it is the one the fence's shape made
 * inevitable: every site listed above stands on an ANNOTATION or a declared
 * signature, so a container type built from EXPRESSIONS was never seen. All
 * four of these type-checked before the fix, presented a plain List/Tuple/Dict
 * to the spawn fence, crossed a task boundary, and heap-use-after-freed when
 * the child's pool released the block under the parent (measured under ASan).
 *
 * These pin the DIAGNOSTIC. What pins the property is `lang_value_deepcopy`'s
 * ARRAY arm, which refuses the copy itself — and which is unreachable exactly
 * while these cases pass, so it has no test of its own and says so in its own
 * comment. That is what a belt is. */
void
test_typecheck_array_fence_inferred_containers(void)
{
    /* THREE OF THE FOUR NOW PASS (gitea #111 C1b): a list literal, a dict
     * literal and a comprehension all build a LIST-element / DICT-value type,
     * and those two positions cross by per-element deep copy now. The rows are
     * kept and flipped, which is what makes them still worth running — an
     * INFERRED container type is the class this function exists for, so a
     * regression that re-fenced the annotated form while leaving the inferred
     * one open (or the reverse) fails here. The TUPLE literal stays refused:
     * a tuple position is still fenced. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_list_literal"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "array_fence_tuple_literal",
                                            "cannot be a tuple position yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_dict_literal"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "array_fence_comprehension"));
}

/* `Tensor[T, [dims]]` (gitea #49 phase T4) — the REJECTIONS. The working
 * surface is codegen.velo's tensor_* parity cases, which compile and RUN it on
 * both backends; a case that only type-checks proves nothing about a view. */
void
test_typecheck_tensor(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_ok"));
    /* THE STATIC HALF OF DEC-4-FAULT-SEAM, which is the whole reason T4
     * refuses a run-time shape: both shapes fold, so an element-count
     * disagreement is a compile error and can never be a fault. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_reshape_count_mismatch",
                          "reshape must preserve the element count"));
    /* THE RANK IS PART OF THE TYPE. Too MANY indices is a compile error in
     * both evaluating positions; too FEW is one only in the ASSIGNMENT TARGET,
     * since gitea #119 made a partial index a rank-reducing VIEW in the read
     * position (`tensor_index_rank_mismatch`, the case that pinned the old
     * read refusal, is retired with it). The target is where T1's
     * multi-argument refusal was originally missing and where a rank test
     * would be missed the same way, so it keeps its own case. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_index_rank_too_many",
                                            "has rank 2, so it takes 2 "
                                            "indices, got 3"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_assign_rank_mismatch",
                                            "has rank 2, so it takes 2 "
                                            "indices, got 1"));
    /* Per AXIS, not against the element total: axis 1 of a [2, 3] holds 3, and
     * 9 is out of range there even though the block holds 6. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_static_index_out_of_range",
                          "index 9 is out of range for axis 1 of"));
    /* A LOCAL IS NOT AN EXTENT, and the message says what one may be. T4b made
     * this discriminating: before it, every non-constant extent got one
     * blanket refusal naming the unshipped phase; now an unbound name, a TYPE
     * parameter, a value parameter out of the signature and a genuinely
     * non-constant expression are told apart. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_dynamic_shape_refused",
                          "'n' is not a constant, so it cannot be a Tensor "
                          "extent; a dimension variable must be a "
                          "const-generic value parameter of the enclosing "
                          "task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_extent_bool_refused",
                          "extents must be constant int expressions"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_extent_bool_bitop_refused",
                          "extents must be constant int expressions"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_extent_bool_bitop_or_refused",
                          "extents must be constant int expressions"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "array_extent_int_bitop_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_dynamic_needs_extents",
                          "needs one run-time extent per `_` axis"));
    /* THE TWO SPELLINGS DO NOT BLEED: a length is the Array form and a shape
     * list is the Tensor form, and each refusal names the other. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_shape_is_not_a_length",
                          "a Tensor's shape is a bracketed list"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_array_takes_a_length",
                          "an Array takes a LENGTH, not a shape list"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_rank_too_high",
                          "a Tensor's rank must be between 1 and 8, got 9"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_zero_extent",
                          "a Tensor's extent must be between 1 and"));
    /* Every slice bound folds too, so its range check is static as well. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_out_of_range",
                          "is not a non-empty range inside axis 0 of"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_empty_range",
                          "is not a non-empty range inside axis 0 of"));
    /* The OPTIONAL third bracket arg, a step (gitea #65 S2, DEC-65-2/3/4):
     * zero and negative are both clean compile errors (never a fault, never a
     * silently-wrong reversed view), and so is a non-constant step — the
     * static result shape needs it at compile time. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_step_zero",
                          "a tensor slice step may not be zero"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_step_negative",
                          "a negative tensor slice step is not yet supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_step_non_const",
                          "slice's step must be a constant int expression"));
    /* A step near INT64_MAX would make the ceil-division shape computation
     * and the stride multiplication it feeds both signed-overflow UB (found
     * in review) — bounded the same way `reshape` bounds an extent. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_step_too_large",
                          "a tensor slice step must be at most"));
    /* gitea #112 LIFTED reshape's static-source fence: a dynamic source's
     * element count is checked at RUN time (velo_lang_array_reshape /
     * velo_cgarray_reshape), so this now type-checks. `slice` keeps the rule,
     * because its result extent is folded at compile time — the two are
     * pinned together so a later widening cannot quietly take one for the
     * other. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tensor_reshape_dynamic_source"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_slice_dynamic_source",
                          "slice needs a statically shaped source"));
    /* gitea #119 (classifier C6) — the run-time ROW RANGE's own two
     * refusals, each naming the spelling that does work. The feature's third
     * refusal — a partial index is a READ only — is
     * `tensor_assign_rank_mismatch` above, which already owned that rule. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_row_range_needs_both_bounds",
                          "a Tensor row range needs both bounds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_row_range_takes_no_step",
                          "a Tensor row range takes no step"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_no_such_method",
                                            "has no method 'squeeze'"));
    /* The extents ride the ONE compile-time bracket; a call argument would be
     * a second place for a shape to live. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_view_takes_no_call_args",
                                            "takes no call arguments"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_transpose_takes_no_bracket",
                                            "transpose() takes no bracket"));
    /* ELEMENTWISE ARITHMETIC AND THE THREE KERNELS (gitea #49 T5). Every
     * agreement here is a COMPILE error, because every extent is a
     * compile-time fact — the one exception, two DYNAMIC `Array[T]` lengths,
     * is the DEC-4-FAULT-SEAM half and is pinned as a runtime fault in
     * test_lang_codegen.c instead. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_op_shape_mismatch",
                                            "disagree on axis 1"));
    /* SINGLETON-AXIS BROADCASTING (gitea #174, DEC-T-BCAST) widened that
     * rule by exactly one case — an extent of 1 stretches — and the message
     * now names it, so a program that writes the wrong shape is told what
     * the two ways out are. The second case is the guard on the widening:
     * stretching on ONE axis does not excuse a disagreement on another, and
     * the axis named is the REFUSED one. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_op_shape_mismatch",
                                            "or an extent of 1 to broadcast"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "tensor_bcast_one_axis_stretch_other_refused",
                          "disagree on axis 1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_rank_mismatch",
                          "needs the same rank on both sides"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_dtype_mismatch",
                          "needs one storage format on both sides"));
    /* `/` LANDED (gitea #116) and is FLOAT-DTYPE ONLY — DEC-T-DIV-2. The two
     * cases are the tensor-tensor and the tensor-scalar spelling of the same
     * refusal, because the dtype rule is one predicate read by both arms and
     * a second copy could admit on one path what the first refuses on the
     * other. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_integer_division",
                          "'/' is not defined for Tensor[I32, [2, 3]]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_integer_division_scalar",
                          "'/' is not defined for Tensor[I32, [2, 3]]"));
    /* A FLOAT SCALAR INTO AN INTEGER TENSOR is refused rather than truncated;
     * the reverse (an int scalar into a float tensor) converts exactly and is
     * pinned as a value in test_lang_codegen.c. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_op_scalar_float_into_int",
                                            "needs an int, got float"));
    /* THE OPERATOR SET IS TESTED BEFORE THE OPERAND KINDS, so an unsupported
     * operator names the set — the message a program can act on. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_shift_refused",
                          "only '+', '-', '*', '/', '//', '%' and '**' are "
                          "defined for tensors"));
    /* Broadcasting admits a NUMBER, not anything: the pair-level refusal
     * survives, now naming both admissible shapes. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_op_scalar_non_number",
                          "needs a tensor or a number on both sides"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_matmul_inner_mismatch",
                                            "inner dimensions must agree"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_matmul_rank",
                          "matmul() takes a rank-2 receiver"));
    /* matmul MANUFACTURES a shape, so it owes the element-count bound a
     * written shape is held to. Before this it compiled and deferred to a
     * runtime fault the two backends reported with DIFFERENT error codes. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "tensor_matmul_result_exceeds_the_element_cap",
                          "would hold more than"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_sum_takes_no_arguments",
                                            "sum() takes no arguments"));
    /* `mean()` AND THE AXIS REDUCTIONS `sum(axis=)`/`mean(axis=)` (gitea
     * #118, classifier slice C5). `mean()` widens sum()'s own bare-call
     * arity rule and gains the float-class refusal every transcendental
     * already has; the axis form is a NEW rank-2 -> rank-1 result, told
     * apart from a stray positional (still refused, above) by requiring
     * exactly one keyword named 'axis'. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_mean_takes_no_arguments",
                                            "mean() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_mean_int_dtype_refused",
                                            "'mean()' is not defined for"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_mean_axis_int_dtype_refused",
                          "'mean(axis=)' is not defined for"));
    /* A LITERAL out-of-range axis is a COMPILE error (never a runtime
     * fault) — the compiler can see the value, so it says so at the type,
     * the same posture every other constant-shape rule in this file
     * takes. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_axis_literal_out_of_range",
                                            "axis must be 0 or 1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_axis_on_rank1_refused",
                                            "not defined on a rank-1 tensor"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tensor_axis_non_int_refused",
                                            "axis= must be an int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_axis_unknown_keyword_refused",
                          "sum() takes no arguments, or exactly one "
                          "'axis=' keyword argument"));
    /* ACCEPTED: a rank-2 receiver's axis reduction is a new rank-1 tensor of
     * the OTHER axis's extent, on both storage classes for sum() and the
     * float-only one for mean(). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_sum_axis_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_mean_axis_ok"));
    /* THE FOUR TRANSCENDENTAL KERNELS (gitea #117, classifier slice C4) —
     * exact mirrors of relu()/sum()'s own rows just above. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_unaryfn_exp_takes_no_arguments",
                          "exp() takes no arguments"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "tensor_unaryfn_sigmoid_int_dtype_refused",
                          "'sigmoid()' is not defined for"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_unaryfn_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tensor_kernel_names_free_unaryfn"));
    /* THE KERNEL NAMES RESERVE NOTHING — the whole argument for making them
     * methods, and the T4 review's lesson replayed: the arm keys on the
     * RECEIVER's type, so a struct field, a top-level task and a local all
     * keep the names. A method arm that keyed on the NAME first would fail
     * this. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "tensor_kernel_names_free"));
    /* `matmul_accel` — THE DELEGATED SPELLING (T6-3, DEC-T6-2(b)). One
     * operation under two names, differing in nothing a TYPE can see: it is
     * accepted where `matmul` is accepted, produces the same manufactured
     * shape, unifies the same symbolic dimensions, and is refused by every one
     * of the same rules. These are the TWINS of the rows just above, and they
     * exist because "the two spellings share one arm" is a claim about the
     * source until a paired sweep measures it — a second arm could drift on
     * any of the five rules below and nothing else in the suite would see it.
     * Each message is asserted with the NEW name in it, so a twin that
     * silently resolved to plain `matmul` fails here rather than passing. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_matmul_accel_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tensor_matmul_accel_symbolic_dims"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_matmul_accel_inner_mismatch",
                          "matmul_accel()'s inner dimensions must agree"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_matmul_accel_rank",
                          "matmul_accel() takes a rank-2 receiver"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_matmul_accel_dtype_mismatch",
                          "matmul_accel() needs one storage format"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_matmul_accel_arity",
                          "matmul_accel() takes exactly one tensor"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "tensor_matmul_accel_result_exceeds_the_element_cap",
                          "matmul_accel() of "));
    /* THE T3 FENCE COVERS A TENSOR FOR FREE, because it is keyed on the KIND
     * and the two spellings are one kind. These two rows are what makes that
     * claim measured rather than asserted — in BOTH directions now. */
    /* ...and it releases them for free by the same rule: gitea #111 admitted
     * a spawned Array PARAMETER (C1a) and a LIST ELEMENT (C1b), so a Tensor is
     * admitted at both with no second decision anywhere. Both rows are kept,
     * flipped. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "tensor_fence_list_element"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "tensor_fence_spawn_param"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tensor_reserved_name",
                          "'Tensor' shadows a built-in type name"));
    /* R12 survives the SECOND bracket: the dtype spellings still reserve
     * nothing in user scope. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tensor_dtype_names_still_free"));
    /* AND NEITHER DO THE VIEW NAMES. `r.slice[0](3)` — a struct field named
     * `slice` holding function values, reached with a bracket and called — is
     * exactly the `x.name[…](…)` shape the bracketed-view arm reads. It
     * compiled at master, stopped compiling when that arm keyed on the NAME
     * instead of the receiver's TYPE, and compiles again. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tensor_view_names_free"));
}

/* THE DEVICE TAG — `device=host` and the refusal beside it (gitea #49 T6-1,
 * naming.md R14, DEC-T6-6 / DEC-T6-8).
 *
 * DEC-T6-8 was ruled (a) NARROWLY: a type slot with exactly one legal value is
 * only worth shipping if the refusal it adds is a message a user can actually
 * receive and a test can pin. These rows ARE that condition — every one of
 * them asserts its message, and the acceptance row asserts the identity the
 * rest of the slice rests on. */
void
test_typecheck_device_tag(void)
{
    /* AN OMITTED DEVICE IS `host`. Not "assignable to" — the SAME descriptor,
     * pinned across an assignment and a call in both directions, on both
     * bracket spellings. This is the row a reverted slice fails. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "device_host_is_the_default"));
    /* THE MESSAGE NAMES THE GAP, not the name: a device backend is future
     * work, and `cuda` is not a typo. Asserted whole (minus the offending
     * name) because that phrasing IS the deliverable — the plan's "a clean
     * compile error naming the gap, not a stub that silently runs on the
     * CPU". */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "device_non_host_is_refused",
                          "'cuda' is not an available device: `host` is the "
                          "only one today, and device backends are future "
                          "work"));
    /* An UNRECOGNISED name takes the same message on purpose — one gap, one
     * description; a second message keyed on "did we know the word" would
     * have to keep a list of devices velo cannot run. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "device_unknown_name_is_refused",
                          "'gpu' is not an available device"));
    /* The CONSTRUCTOR spelling reaches the same splitter as the annotation,
     * and the two arrive as different node shapes — TYPE nodes under an
     * annotation, expressions under an INDEX — so it gets its own row. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "device_on_a_constructor_is_refused",
                          "'metal' is not an available device"));
    /* R14 ruled a KWARG, so T3/T4's `count > 2` refusal stays exactly as it
     * was and the kwarg never counts toward it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "device_positional_is_still_refused",
                          "a Tensor takes a storage format and a shape list"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "device_unknown_keyword_is_refused",
                          "'dtype' is not a Tensor bracket keyword"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "array_unknown_keyword_is_refused",
                          "'dtype' is not an Array bracket keyword"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "device_keyword_comes_last",
                                            "a Tensor's `device=` comes last"));
    /* A device is a NAME. `device=<expr>` would be the run-time device
     * SELECTION the design refuses outright — it needs a dynamic tag, i.e.
     * the boxing the epic forbids. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "device_value_must_be_a_bare_name",
                                            "a device is a bare name"));
    /* The grammar widening admits `name = value` in EVERY bracket past
     * position 0; this is the checker refusing one where no name takes it,
     * the half that keeps the surface from growing a second meaning. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "device_keyword_outside_the_tensor_bracket",
                          "a subscript takes ONE index"));
    /* THE DEVICE VOCABULARY RESERVES NOTHING — R12's rule for the dtype
     * spellings inherited whole (R14), and shaped after the case that pins
     * it: a struct, a method, a task and a parameter named after devices,
     * beside a real tagged tensor. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "device_names_free"));
}

/* SYMBOLIC DIMENSIONS — the checker's half (gitea #49 T4b / #50 N1,
 * docs/tensor-design.md).
 *
 * EVERY ROW ASSERTS ITS MESSAGE, and here that is not a style preference: five
 * different rules refuse a name in a shape position, and they exist precisely
 * to be told apart. Before T4b all five produced ONE blanket "extents must be
 * constant int expressions", so a code-only assertion would have passed
 * against the very sentence this slice replaced. The agreement message is the
 * headline the phase was designed around, so it is asserted whole. */
void
test_typecheck_symbolic_dimensions(void)
{
    /* THE HEADLINE: one dimension variable, two arguments, two extents. The
     * variable, both values and both parameter names are in the message —
     * asserted as a full sentence, because a substring like "dimension 'K'"
     * would pass on a message that named the wrong extents. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_agreement_mismatch",
                          "dimension 'K' of 'mm' is 4 in argument 'a' "
                          "(Tensor[F32, [M, K]]) but 3 in argument 'b' "
                          "(Tensor[F32, [K, N]]) — one dimension variable "
                          "names one extent"));
    /* The bracket and the shapes are two sources of one fact. Neither wins
     * silently — a compiler that picked one would make `matmul[2, 5, 5](a, b)`
     * compile into a clone the arguments do not fit. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_explicit_conflicts_with_shapes",
                          "'mm' is instantiated at 'K' = 5, but the argument "
                          "shapes say 4"));
    /* INFERENCE IS PER VARIABLE; the bracket stays ALL-OR-NOTHING. A value
     * parameter no shape mentions still needs the whole list, and the message
     * names the one that could not be inferred. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_uninferable_value_param",
                          "'pad' declares the const-generic value parameter "
                          "'EXTRA', and no argument's shape names it"));
    /* T1's arity rule is untouched: inference made the bracket OPTIONAL, not
     * PARTIAL. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_partial_bracket_refused",
                          "'mm' takes 3 generic arguments, got 1"));
    /* THE FOUR REFUSALS THAT USED TO BE ONE SENTENCE. Each names what the
     * offending spelling actually is, which is the difference between a
     * message a reader can act on and one they have to decode. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_type_param_as_dimension",
                          "'T' is a TYPE parameter, so it cannot be a "
                          "dimension; a dimension variable is a const-generic "
                          "VALUE parameter — declare it 'T: int'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_unknown_name_as_dimension",
                          "'Q' is not a constant, so it cannot be a Tensor "
                          "extent; a dimension variable must be a "
                          "const-generic value parameter of the enclosing "
                          "task"));
    /* WHERE THE FEATURE LIVES: the signature. In a BODY the same `N` is an
     * ordinary const int per clone, so both shape spellings simply fold — and
     * this row pins that they AGREE about it. At 2d9efb9e they did not:
     * `Tensor[F32, [N, 2]]` compiled in a body and `Array[F32, N]` was refused
     * ("'N' is a const-generic value parameter of 'f' (an int), not a type"),
     * because the rank-1 extent parses as a bare TYPE node and T1's
     * reserved-name whitelist refused it. One type, two rules; T4b makes it
     * one. An ACCEPTING row, so an over-rejection here fails. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "symdim_body_value_param_is_a_constant"));
    /* A struct takes no value parameter at all (DEC-49-T1-SPLIT), so a name in
     * a field's shape is simply not a constant. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_in_struct_field",
                          "'M' is not a constant, so it cannot be a Tensor "
                          "extent"));
    /* A DYNAMIC array has no extent to infer from, and it gets its own
     * message: pointing at the bracket would be wrong, because a fixed
     * parameter does not accept a dynamic argument under any spelling. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_dynamic_argument",
                          "'f' cannot infer dimension 'N' from argument 'a': "
                          "its length is only known at run time"));
    /* THE ENCODING COLLISION. A dimension variable IS a reserved negative
     * extent, and `-2` is a length a program can write — so the range check
     * keys on PROVENANCE (did shape_extent MINT this?) and never on the number.
     * Keying on the number, which is what shipped to review, read a user's bad
     * length as a dimension: it skipped these refusals, and the third row's
     * NON-GENERIC parameter then looked symbolic to assignable's dimension
     * clause and accepted an argument of any length, before aborting both
     * backends' belts. All three assert master's exact wording, because the
     * whole point is that nothing about these programs changed. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_reserved_negative_length",
                          "an Array's length must be between 1 and 268435456, "
                          "got -2"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_reserved_negative_extent_tensor",
                          "a Tensor's extent must be between 1 and 268435456, "
                          "got -2"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_reserved_negative_in_signature",
                          "an Array's length must be between 1 and 268435456, "
                          "got -5"));
    /* Item 0 of the bracket is the STORAGE FORMAT, so the whitelist hole stops
     * short of it and T1's value-where-type message survives. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "symdim_dtype_slot_keeps_its_message",
                          "'N' is a const-generic value parameter of 'f' (an "
                          "int), not a type"));
    /* THE COMPATIBILITY CLAIM, MEASURED. Every T1 explicit spelling still
     * compiles, at tasks with no shaped parameter at all — which is where a
     * widening that accidentally routed T1's calls through the new resolver
     * would show. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "symdim_t1_spellings_unchanged"));
}

/* gitea #738: inst_type_same compared an Array/Tensor by nothing (no sdecl,
 * elem or key), so sym_merge never poisoned a name two paths leave at different
 * dtypes / ranks / extents. PLANT: drop the TY_ARRAY arm of inst_type_same
 * (typecheck_sig_inst.c) and every rejected row is accepted; the ok row guards
 * the other direction (identical tensor types must still join). */
void
test_tc_tensor_rebind_at_merge_poisons(void)
{
    static const char *const rejected[] = {
        "tensor_dtype_rebind_if_join_rejected",
        "tensor_shape_rebind_loop_rejected",
        "tensor_rank_rebind_if_join_rejected",
        "tensor_nested_dtype_rebind_if_join_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "has no single type here"),
            rejected[r]);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        tc_case_types("typecheck", "tensor_same_type_rebind_if_join_ok"),
        "tensor_same_type_rebind_if_join_ok");
}

/* DEC-TM-15 (gitea #120, classifier C10): the literal-count check is gone,
 * but a literal `n` is still one more `Expr` -- when it disagrees with a
 * STATIC tensor's shape, the ORDINARY checker's own reshape agreement
 * fires, unchanged from before TM-S1 and un-worded by `elementwise`
 * itself. */
static void
test_tc_elementwise_literal_count_mismatch_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_elementwise_literal_count_mismatch",
                           "reshape must preserve the element count"));
}

/* TM-S1 §4.1: `inputs` and `names` must be the same length. */
static void
test_tc_elementwise_names_length_mismatch_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "error_elementwise_names_length_mismatch",
            "elementwise: inputs has 2 tensor(s) but names has 1 "
            "placeholder(s)"));
}

/* TM-S1 §4.1/DEC-TM-2(a): `out` being tensor-typed is enforced by the
 * ORDINARY checker against the reified `out.reshape[n]()` splice, not by
 * a macro-specific check -- the design doc's "what the checker enforces
 * for free". */
static void
test_tc_elementwise_out_not_tensor_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_elementwise_out_not_tensor",
                                             "field access requires a struct"));
}

/* TM-S1 §4.1: a multi-axis subscript in the body reflects as `ast.Opaque`
 * and is refused by `_elementwise_subst`'s own arm. */
static void
test_tc_elementwise_opaque_body_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "error_elementwise_opaque_body_multi_index",
            "elementwise: the body contains an unsupported expression "
            "shape"));
}

/* TM-S1 §4.1: `names` must be pairwise distinct. */
static void
test_tc_elementwise_duplicate_placeholder_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "error_elementwise_duplicate_placeholder",
            "elementwise: placeholder name 'x' is used more than once"));
}

/* TM-S1 DEC-TM-3's mandatory teeth property, pinned as an ordinary program:
 * a body naming a placeholder-shaped identifier that is NOT declared in
 * `names` is left untouched by `_elementwise_subst` and surfaces as an
 * ordinary UNBOUND NAME at the splice site -- a compile error, never a
 * wrong number. This is the SAME diagnostic class `tools/teeth_run.sh`
 * reaches when `_elementwise_subst`'s own substitution is reverted (every
 * placeholder then goes unmatched, and the checker reports the first one
 * it reaches by this identical message). */
static void
test_tc_elementwise_undeclared_placeholder_rejected(void)
{
    /* An unbound name is VELO_ERROR_LANG_NAME, not _TYPE -- distinct from
     * every other elementwise refusal above, which are all MacroErrors
     * (_TYPE) raised by the macro's own checks before any splice happens. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_loaded_msg("typecheck",
                           "error_elementwise_undeclared_placeholder",
                           "unbound name 'zi'"));
}

/* The bytes <-> Array conversions (gitea #1709): the surface they accept
 * and each refusal's wording. */
static void
test_typecheck_bytesconv(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "bytesconv_surface_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "bytesconv_read_into_immutable_rejected",
                           "cannot pass 'a' to `mut` parameter 'a' of "
                           "'read_into'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "bytesconv_read_into_not_array_rejected",
                           "read_into() reads into an Array or a Tensor, got "
                           "List[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "bytesconv_from_le_bytes_str_rejected",
                          "from_le_bytes() takes bytes, got str (convert "
                          "with `.encode()`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "bytesconv_from_le_bytes_fixed_length_rejected",
                          "from_le_bytes() makes an Array of run-time length: "
                          "name only its storage format"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "bytesconv_array_unknown_static_rejected",
                          "Array has no static method 'from_bytes'; its one "
                          "is `Array[F32].from_le_bytes(b)`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "bytesconv_to_le_bytes_args_rejected",
                          "to_le_bytes() takes no arguments"));
}

/* An Array's row range is a view, as mutable as its base (gitea #1721):
 * accepted on a `mut` Array, refused through every mutation door on an
 * immutable one. */
static void
test_typecheck_array_view_mutability(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded_types("typecheck", "array_view_mut_ok"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"array_view_mut_arg_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'fill2': it "
         "shares immutable 'a'"},
        {"array_view_read_into_rejected",
         "cannot pass argument 3 to `mut` parameter 'a' of 'read_into': it "
         "shares immutable 'a'"},
        {"array_view_store_rejected",
         "cannot mutate 'a': it is immutable (declare it `mut`)"},
        {"array_view_mut_binding_rejected",
         "cannot mutate 'b': it shares immutable 'a'"},
        {"array_view_param_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'fill2': it "
         "shares immutable parameter 'xs'"},
        {"array_view_borrowing_return_rejected",
         "cannot mutate 'v': it shares immutable 'a'"},
        {"array_view_immutable_self_rejected",
         "cannot pass argument 1 to `mut` parameter 'xs' of 'fill2': it "
         "shares the immutable `self` of 'poke'"},
        {"array_view_parallel_for_rejected",
         "in a parallel for you can only mutate what you create inside the "
         "loop; 'a' is declared outside it"},
        {"array_view_rebound_store_rejected",
         "declare `mut a`, or bind a `.copy()`"},
        {"array_view_dunder_store_rejected", "is read-only"},
        {"array_view_defer_rejected", "declare `mut a`, or bind a `.copy()`"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* A check that keeps no types still records, and clears every earlier
 * stamp first: after a recording check's arena is freed, a second check of
 * the same tree must not read a stamp into it (gitea #1747; ASan sees the
 * read: the row-range rule reads the base's recorded type). */
static void
test_typecheck_stale_stamps_cleared(void)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("typecheck", "array_view_mut_ok", &loaded, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types); /* every stamp now points at freed memory */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck(loaded.merged, NULL));
    /* ... and the no-types entry judges a row range as the recording one. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded("typecheck", "array_view_mut_arg_rejected"));
    velo_lang_loaded_free(&loaded);
}

/* An Array comprehension's refusals (gitea #2041 AP1,
 * docs/auto-parallel-design.md section 6): the buffer is sized before the
 * first element, so a filter, an unsized or generator iterable and several
 * loop variables are refused, and only an annotated binding builds one. */
static void
test_typecheck_array_comprehension_refusals(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"array_comp_filter_refused",
         "an Array comprehension cannot filter with `if`"},
        {"array_comp_unsized_refused",
         "an Array comprehension needs a sized iterable"},
        {"array_comp_tuple_targets_refused",
         "an Array comprehension takes one loop variable"},
        {"array_comp_not_bound_refused",
         "a comprehension builds an Array only as the value of a binding"},
        {"array_comp_generator_refused",
         "an Array comprehension cannot iterate a generator"},
        {"array_comp_tensor_rank2_refused",
         "an Array comprehension fills a rank-1 host Array"},
        {"array_comp_generator_method_refused",
         "an Array comprehension cannot iterate a generator"},
        {"array_comp_device_refused",
         "a comprehension builds an Array only as the value of a binding"},
        {"array_comp_fixed_length_mismatch_refused",
         "makes 4 element(s); its target holds 3"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
}

/* How many checks have run their body pass so far (the checkstats count). */
static unsigned long long
checks_run(void)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    (void)velo_checkstats_dump(f);
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    static const char want[] = "VELO_CHECK_STATS phase=bodies ";
    char line[256];
    unsigned long long n = 0;
    unsigned long long ns = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, want, sizeof want - 1) == 0) {
            TEST_ASSERT_EQUAL_INT(
                2, sscanf(line + sizeof want - 1, "n=%llu ns=%llu", &n, &ns));
            break;
        }
    }
    fclose(f);
    return n;
}

/* The throwaway check that judges the parallel sites runs only for a
 * candidate: an Array binding, or a List comprehension whose element calls a
 * task, bound to no List of str (gitea #2058: a call-free one made every
 * program pay a second check). */
static void
test_par_candidates_take_a_copy_only_when_they_can_fill(void)
{
    static const struct {
        const char *name;
        unsigned long long checks;
    } rows[] = {
        {"par_candidate_call_free_list", 1},
        {"par_candidate_task_call_list", 2},
        {"par_candidate_str_list", 1},
        {"par_candidate_array_binding", 2},
    };
    /* Recording on, as velo_checkstats_init does for VELO_CHECK_STATS=1. */
    atomic_store_explicit(&velo_checkstats_on_, true, memory_order_relaxed);
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        unsigned long long before = checks_run();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case("typecheck", rows[i].name), rows[i].name);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(rows[i].checks, checks_run() - before,
                                         rows[i].name);
    }
    atomic_store_explicit(&velo_checkstats_on_, false, memory_order_relaxed);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_typecheck_bytesconv);
    RUN_TEST(test_typecheck_array_view_mutability);
    RUN_TEST(test_typecheck_stale_stamps_cleared);
    RUN_TEST(test_tc_tensor_rebind_at_merge_poisons);
    RUN_TEST(test_typecheck_dtype_names_are_free_in_user_scope);
    RUN_TEST(test_typecheck_array_surface);
    RUN_TEST(test_typecheck_array_static_bounds);
    RUN_TEST(test_typecheck_array_bracket_diagnostics);
    RUN_TEST(test_typecheck_array_assignability_is_strict);
    RUN_TEST(test_typecheck_array_widens_to_dynamic);
    RUN_TEST(test_typecheck_array_v1_fences);
    RUN_TEST(test_typecheck_array_fence_wrapped_positions);
    RUN_TEST(test_typecheck_array_fence_inferred_containers);
    RUN_TEST(test_typecheck_tensor);
    RUN_TEST(test_typecheck_device_tag);
    RUN_TEST(test_typecheck_symbolic_dimensions);
    RUN_TEST(test_typecheck_const_generics);
    RUN_TEST(test_tc_elementwise_literal_count_mismatch_rejected);
    RUN_TEST(test_tc_elementwise_names_length_mismatch_rejected);
    RUN_TEST(test_tc_elementwise_out_not_tensor_rejected);
    RUN_TEST(test_tc_elementwise_opaque_body_rejected);
    RUN_TEST(test_tc_elementwise_duplicate_placeholder_rejected);
    RUN_TEST(test_tc_elementwise_undeclared_placeholder_rejected);
    RUN_TEST(test_typecheck_array_comprehension_refusals);
    RUN_TEST(test_par_candidates_take_a_copy_only_when_they_can_fill);
    return UNITY_END();
}
