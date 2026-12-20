/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_refinements.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * refinement types and struct invariants.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/refinements.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h" /* the joint no user-facing message may carry */
#include "velo/lang/parser.h"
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
test_tc_list_element_types_invariant(void)
{
    /* Lists are mutable, so element types are invariant: a float-element
     * literal is a List[float]; an int-element literal is NOT (write float
     * literals). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "list_element_types_invariant_1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "list_element_types_invariant_2"));
    /* An unannotated task returning two different (invariant) container types —
     * List[int] on one branch, List[float] on another — is ambiguous: the
     * inferred return type is now propagated (no `any`), so the mismatched
     * branch is a type error. Annotate it, or return one type.
     *
     * gitea #595: the two no longer join at all (int/float do not widen under
     * a container — List[int] is not a List[float]), so the return fold is a
     * genuine disagreement and the RECORDING checker (what both backends
     * run) names it; before, they joined to List[float] and Pass 2 caught
     * the int-list return against that. */
    TEST_ASSERT_TRUE(tc_case_types_msg(
        "typecheck", "mixed_return_rejected",
        "cannot infer a single static return type for task 'pick'"));
}

/* gitea #774: the binding rule for a sum-typed local. An ANNOTATED one keeps
 * its declared type, so a non-variant is refused; an INFERRED one takes the
 * value's own type at each plain `=` (accepted, and its Circle field
 * readable); a rebinding on one path only meets the sum at the join with no
 * single type. Messages asserted, since several rules reject here. These
 * rows were already the checker's behaviour: they DOCUMENT the rule the #774
 * binding stamp encodes; the stamp's teeth are the kinds-lane and codegen
 * rows (test_codegen_retype_sum). */
void
test_typecheck_retype_sum(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "retype_sum_annotated_refuses_int",
                          "cannot assign int to 's' of type Shape"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "retype_sum_inferred_rebinds"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "retype_sum_one_arm_join",
                                            "'w' has no single type here"));
}

/* gitea #44 slice 1: `type X = B where <pred>` — the surface and the checker.
 *
 * A refinement is a NOMINAL newtype over a base that is ERASED at runtime: it
 * keeps its base's representation AND its base's type kind, so neither backend
 * has an arm for it. Everything that makes it a distinct type therefore lives
 * here, which is why these are checker cases rather than parity ones.
 *
 * Each rejection asserts its MESSAGE, not just the code: five different rules
 * reject in this area and a code-only assertion would let any of them mask a
 * regression in the others. */
void
test_typecheck_refinement(void)
{
    /* OUT is free: a refined value passes to an int slot, does arithmetic and
     * prints. If this ever fails, erasure has stopped being free. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "refine_widens_out"));

    /* ...and IN is refused, everywhere a value can arrive. The three sites are
     * separate cases because they are three different checks. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_refuses_in",
                          "cannot assign int to 'p' of type Pos"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_field_refuses_in",
                          "field 'p' of 'S' expects Pos, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_return_refuses_in",
                          "returning int from a task declared to return Pos"));

    /* NOMINAL, not structural: same base, different decls, different types.
     * The needle names both, so a rule that merely asked "is it refined?"
     * would fail here. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "refine_is_nominal",
                                            "expects Pos, got Neg"));

    /* Arithmetic ERASES: `Pos + Pos` is an int and does not satisfy a Pos. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_arith_yields_base",
                          "cannot assign int to 'q' of type Pos"));

    /* CONTAINERS. The one-directional rule sees only the TOP-LEVEL type, so
     * every parameterised type was a way in until type_invariant_eq learned
     * about `refine`: the initialiser below was accepted holding -2, and a
     * whole List[int] could be aliased in — while `append` was refused, so the
     * guarantee held only where it was hardest to bypass. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_container_element_refuses_in",
                          "to 'xs' of type List[Pos]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_container_alias_refuses_in",
                          "cannot assign List[int] to 'zs' of type List[Pos]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_container_is_invariant",
                          "expects List[int], got List[Pos]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_dict_refuses_in",
                                            "of type Dict[str, Pos]"));

    /* MIXED literals go through element INFERENCE, a different door from the
     * compare above — and the all-int cases cannot see it, because they join to
     * List[int] and are caught by the other rule. type_join returned whichever
     * side came FIRST, so `[p, -5]` inferred List[Pos] (and `xs[1]` read -5
     * back out as a Pos) while `[-5, p]` was refused: order-dependent, which is
     * the tell. Set and dict reach the join by their own call sites. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_mixed_list_literal",
                          "cannot assign List[int] to 'xs' of type List[Pos]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_mixed_set_literal",
                                            "of type Set[Pos]"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_mixed_dict_literal",
                                            "of type Dict[str, Pos]"));
    /* ...and the join still KEEPS the refinement when both sides agree — the
     * fix must not close the door by breaking the feature. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "refine_uniform_list_literal"));

    /* THE PREDICATE, three rules that fail differently. */
    /* VELO_ERROR_LANG_NAME, not _TYPE: an unbound name in the predicate is
     * caught by ordinary expression checking, which is the point — the
     * predicate is CHECKED like any expression, not merely shape-validated. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "refine_predicate_unbound",
                                            "unbound name 'nonsense_name'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_predicate_calls",
                          "a refinement predicate must be a compile-time "
                          "constant expression"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_predicate_not_bool",
                          "a refinement predicate must be a bool"));
    /* ...including a call smuggled in through a task that SHADOWS a builtin
     * conversion name. Telling `int(self)` the task from `int(self)` the
     * conversion needs the signature table, so this pins the pass's ORDERING
     * (after Pass 1) as much as the rule — it compiled when the loop ran
     * earlier. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_predicate_shadowed_call",
                          "a refinement predicate must be a compile-time "
                          "constant expression"));

    /* `where` is NOT reserved: the context-sensitive parse is what allows it to
     * stay a live identifier, and this is the only thing that would fail if
     * someone added it to the lexer's keyword table. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "where_is_still_an_identifier"));

    /* Refining a refinement is rejected AT THE DECLARATION — the case uses
     * `Even` nowhere, so a use-site-only check passes it (measured, before
     * this was moved to the declaration pass). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "refine_of_refine",
                                            "which is itself a refinement"));
    /* A cycle must terminate rather than recurse forever. It DID segfault the
     * compiler before the re-entry guard existed; with the guard removed today
     * the depth cap backstops it and this fails cleanly on the MESSAGE instead
     * ("refinement types nest too deeply here"). Two layers on purpose: the
     * guard names the fault, the cap bounds the stack. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "refine_cycle",
                                            "is defined in terms of itself"));
    /* ...including a cycle the base's SPELLING cannot reveal: a name test sees
     * "List" and recurses through the element. This is the shape that decided
     * termination must be by RE-ENTRY, not by inspecting the base. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_cycle_through_container",
                                            "is defined in terms of itself"));
}

/* gitea #44 slice 2: `case <Type> as <name>:` — the form that makes a
 * refinement INHABITABLE.
 *
 * It is a CAPTURE whose binding type is narrowed, plus the refinement's
 * predicate conjoined onto the arm's guard. So what belongs here is only what
 * the CHECKER decides; that the predicate actually runs, and in the right
 * order, is pinned by the codegen-parity cases, which execute.
 *
 * Every rejection asserts its MESSAGE for the reason slice 1's do: several
 * rules reject in this area, and a code-only assertion lets any of them mask
 * the others. */
void
test_typecheck_refinement_pattern(void)
{
    /* THE POINT OF THE SLICE: the bound name satisfies a refined slot, which
     * a plain int (refine_refuses_in) cannot. Before this, a task taking a Pos
     * was uncallable and the type had no inhabitants. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_pat_binds_at_the_refinement"));
    /* ...and it narrows ONLY the new name. That asymmetry is the soundness
     * argument: the refinement rides a VALUE, not a flow fact about the
     * subject, so nothing can invalidate it and no control-flow analysis is
     * needed. A version that narrowed the subject too would pass the case
     * above and fail this one. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_narrows_only_the_binding",
                          "argument 'p' of 'want' expects Pos, got int"));

    /* The type named must BE a refinement, or a struct variant of a sum
     * subject (the variant pattern, test_lang_typecheck_variant_patterns.c):
     * a struct over a struct subject has nothing to test, and a sum is not a
     * variant. Two cases, because a sum resolves down a different lookup
     * from a struct. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_needs_a_refinement",
                          "'S' is a struct: `S as <name>` tests a variant of "
                          "a sum or protocol subject, and this one is S"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_sum_is_not_a_refinement",
                          "'AB' is not a refinement type"));
    /* An unknown name gets the ORDINARY annotation diagnostic, because the
     * type is resolved by the ordinary annotation path rather than a second
     * spelling of it. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_pat_unknown_type",
                                            "unknown type 'Nope'"));

    /* The subject must widen to the BASE — a str tested against a refinement
     * of int is a mistake, not an arm that merely never matches. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_pat_subject_must_widen_to_the_base",
                          "the subject must already be int (got str)"));
    /* ...and the direction of that test is load-bearing: a subject that is
     * ITSELF refined widens to the base and may be re-tested, which the
     * opposite direction would have refused. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_pat_refined_subject_may_be_retested"));

    /* The OUTER-SHADOW shape, which the match's own snapshot/merge already
     * handles — NOT a pin for the arm-scoping fix. Stated plainly because it
     * reads like one: with `unrefine_arm_bindings` neutered this case still
     * passes (measured), since the name existed at entry and the merge puts
     * its type back. The pins with teeth are the two FRESH-name cases below. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_pat_narrowing_does_not_escape_the_arm",
                          "argument 'p' of 'want' expects Pos, got int"));

    /* REVIEW BLOCKER 1: the subject's KIND must already be the base's.
     * `assignable` alone also admits the implicit int->float widening, whose
     * other half is mark_widen — unmarked, the VM kept an INT tag while the C
     * backend declared a `double`, and `tools/parity.sh` reported DIVERGE
     * (native took the arm, the VM fell through). Pinned here because the
     * fix is a checker rule; the divergence it prevents is the costliest
     * defect class in this project. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_pat_no_implicit_numeric_widening",
                          "the subject must already be float (got int)"));

    /* REVIEW BLOCKER 2: the narrowing must not OUTLIVE its arm. A capture goes
     * into the flat scope and survives the match — harmless when the escaped
     * type is the subject's, a soundness hole when the type IS the proof.
     * `want(p)` was handed -5 as a `Pos`, on BOTH backends alike.
     *
     * gitea #272 (definite assignment) now catches this program EARLIER and
     * for a MORE FUNDAMENTAL reason than the original pin: the `case Pos as
     * p:` arm RETURNS, so it never reaches the join at all (stmt_diverts),
     * and the only arm that DOES reach it (`case _:`) never binds `p` —
     * so `p` is not merged in from either arm and reads as plain "unbound"
     * at the `want(p)` call, rather than surviving (unrefined, at its base
     * type) to fail the type check the original pin measured. Both are
     * correct rejections of the same unsound program; #272 is simply first
     * now. The review-blocker rationale above (a narrowing must not outlive
     * its arm) is unchanged and still true — it is just no longer the
     * diagnostic THIS program happens to hit first. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "refine_pat_binding_does_not_escape",
                          "unbound name 'p'"));
    /* ...and the arm need not even be TRIED, which is what rules out any fix
     * that reasons about which arm ran. Here NEITHER arm diverges (`case 5:`
     * and `case Pos as p:` both just print), so `p` — bound on only ONE of
     * the two live arms — is the ordinary gitea #272 shape: it survives into
     * scope (unlike the sibling case above, where the ONLY binding arm
     * diverged) but is flagged maybe_unassigned, so the diagnostic is the
     * definite-assignment one rather than the original type mismatch. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_untried_arm_does_not_bind",
                          "'p' may be used before it is assigned"));

    /* REVIEW BLOCKER 3: a refinement pattern is a GUARD as far as the fallible
     * coverage rule is concerned, and the rule must ask the PATTERN — the
     * splice mutates the guard, so reading `arm->b` answered differently on a
     * first and a second check of one AST. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_error_arm_does_not_cover",
                          "'TooBig' has no UNCONDITIONAL arm"));

    /* A const may be shadowed by an `as` binding, as an ordinary local may
     * shadow one: the bare-capture rejection exists because a bare name is
     * MISREADABLE as a comparison, and `as LIMIT` is not. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "refine_pat_may_shadow_a_const"));

    /* REVIEW-2 BLOCKER: substitution is UNHYGIENIC, so a bound name the
     * predicate also READS would capture it. A const folds before the clone;
     * an enum type name does not, so `Color.RED` becomes `<binding>.RED` and
     * the arm tests something else. MEASURED on the struct-base spelling this
     * case carried before slice 4a rejected it: it was TAKEN for a value the
     * predicate rejects, and renaming the binding fixed it — soundness turning
     * on a choice of identifier, silently, with both backends agreeing. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_binding_must_not_capture",
                          "shadows 'Color', which NotRed's predicate reads"));
    /* ...and the SILENT half, which slice 4a's rewrite of the case above would
     * otherwise have dropped: over an enum base a neutered hygiene rule fails
     * with an unrelated type error, so that case pins the MESSAGE but not the
     * wrong ANSWER. Here the predicate is legal under 4a (self only tests the
     * reference) and the substitution turns a FALSE `Color.RED == Color.BLUE`
     * into a TRUE `p.RED == p.BLUE` — measured with hygiene neutered: the arm
     * was taken and returned 7. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_pat_capture_silently_changes_the_predicate",
                          "shadows 'Color', which NonNull's predicate reads"));
    /* ...and the rule does not over-reject: the SAME predicate reading the
     * same enum, under a name that collides with nothing. Its ANSWER is
     * asserted in test_lang_codegen — acceptance alone would not show which
     * predicate ran. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_pat_predicate_may_read_an_enum"));

    /* REVIEW-2 SHOULD-FIX: an OUTER refined name survives a shadowing arm.
     * Stripping the refinement unconditionally made this a hard compile error
     * on correct code — `sym_find` is flat, so the arm's binding and the outer
     * parameter are ONE symbol. The refine arm must be LAST or a later arm's
     * sym_restore hides the bug, which is exactly why
     * refine_pat_narrowing_does_not_escape_the_arm (trailing `case _:`) cannot
     * see it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_pat_outer_refined_name_survives"));

    /* THE CHECK IS A MUTATING PASS, so every rule it runs has to survive being
     * run again. Both answers are pinned — an accepted program and a rejected
     * one — because a drift in either direction is the same defect. */
    assert_check_is_idempotent("typecheck",
                               "refine_pat_binds_at_the_refinement");
    assert_check_is_idempotent("typecheck",
                               "refine_pat_error_arm_does_not_cover");
    assert_check_is_idempotent("codegen", "refine_pat_nested_in_a_struct");

    /* The splice must not launder a non-bool user guard past the guard check.
     * The MESSAGE is the assertion here, not just the code: checked after the
     * splice instead of before it, this reported "an 'and'/'or' operand must
     * be a bool" — about an `and` that appears in no source file. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_pat_user_guard_must_be_bool",
                          "a match guard must be a bool"));
}

/* gitea #44 slice 3: `<Refine>.of(v)` — the CONSTRUCTOR, typed
 * `<Refine> ! RefineError`.
 *
 * Slice 2's pattern can only narrow a value that is being MATCHED. This is the
 * form for one that is not, and the only one whose failure can be PROPAGATED
 * (`Pos.of(n) !`) rather than branched on.
 *
 * It is a call of a task the checker synthesizes, whose body is slice 2's
 * narrowing form — so the predicate is tested by the ONE mechanism that
 * already exists, and no backend learns that `.of` is a thing. What is pinned
 * here is the checker's half: the type of the result, and the diagnostics that
 * must name `Pos.of` rather than the minted lexeme behind it. The ANSWERS live
 * in test_lang_codegen, where the constructor actually runs. */
void
test_typecheck_refinement_of(void)
{
    /* THE POINT: the ok half is the REFINEMENT. A constructor returning the
     * BASE would compile, run, and be useless — every case below would still
     * pass except this one. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_of_binds_at_the_refinement"));
    /* The candidate is a base value, as `self` is inside the predicate, so a
     * value that is ALREADY refined may be re-tested — it widens. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_of_candidate_may_already_be_refined"));
    /* SLICE 4a: a by-reference base's predicate may not read a FIELD, because
     * the refined binding and the source are ONE object and the source's type
     * carries no predicate. Slices 1-3 accepted this and it was unsound —
     * measured: `p.x = -5` after the refinement handed -5 to `want(g: Good)`.
     * The MESSAGE is the assertion: it must name the field and say what to do
     * instead, since the fix is to move the constraint, not to delete it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_struct_base_may_not_read_a_field",
                          "'Good' refines P, which is carried by REFERENCE"));
    /* REVIEW BLOCKER: and the rule has to be stated POSITIVELY, or a
     * conversion walks straight past it — `str(self)` dispatches `__str__`,
     * which reads fields, with no attribute on `self` written anywhere. The
     * same escape worked (-5 reached a task taking a `Good`), and a `print`
     * inside that `__str__` ran during a match arm's test, breaching the
     * "may not call" restriction by the back door. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_struct_base_may_not_reach_through_str",
                          "'Good' refines P, which is carried by REFERENCE"));
    /* REVIEW-2 BLOCKER: the gate is BY-VALUE-ness, not "is it a struct". A
     * container has the identical escape without naming a field — `7 in self`
     * says plenty, and `xs[0] = 1` after the check produced a `HasSeven` with
     * no 7 (measured). The belief that a container's predicate could say
     * nothing came from ONE probe whose real complaint was an empty literal's
     * element type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_container_base_may_not_read",
                          "'HasSeven' refines List[int], which is carried by "
                          "REFERENCE"));
    /* ...and it does not over-reject the immutable-and-by-value case: a tuple
     * of scalars cannot be written through at all (`t[0] = 9` is refused), so
     * comparing one is sound. A tuple HOLDING a list is not, and the test
     * recurses to say so. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_tuple_of_values_may_compare"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_tuple_holding_a_list_may_not",
                          "carried by REFERENCE"));

    /* ...and the sliver that IS sound stays: `self != None` reads the
     * REFERENCE, which the binding carries by value. Its ANSWERS are asserted
     * in test_lang_codegen (a None candidate takes the error arm; a refined
     * binding survives the source being rebound to None) — accepting is only
     * half of it. Named HERE as well as there because this file is the
     * typecheck group's IMPLICIT coverer, harvested whole: a registration that
     * has to share a line with its group name is one clang-format reflow away
     * from silently un-registering the case, which is what cases_registered
     * caught on this diff. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "refine_none_is_answered"));

    /* ARITY and ARGUMENT are checked at the `.of` site, not left to the
     * rewritten call: the rewritten call's message would name the MINTED
     * lexeme (`Pos___I___of0`), which appears in no source file and cannot be
     * spelled. The MESSAGE is the assertion here for exactly that reason. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_of_wrong_arity",
                          "'Pos.of' takes exactly one argument, got 2"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_of_wrong_base_type",
                                            "'Pos.of' expects int, got str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "refine_of_unknown_member",
                                            "has no 'make'"));

    /* A type name is not addressable in expression position, so an unapplied
     * `Pos.of` used to report "unbound name 'Pos'" — true, and silent about
     * the one thing the name can do there. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_of_is_not_a_value",
                          "is a refinement type, not a value"));

    /* REVIEW-2: ...and neither is it callable. `Pos(5)` is the first thing a
     * reader reaches for once they know `Pos` is a type, and it reported
     * "unknown function 'Pos'". (The dotted twins `m.Pos(5)` and `m.Pos.x`
     * carry the same guidance; they need a module, so they are exercised by
     * hand rather than by a single-source case.) */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_type_is_not_callable",
                          "'Pos' is a refinement type, not a function — "
                          "construct one with 'Pos.of(v)'"));

    /* The union must be handled: the result is not a Pos until an arm (or `!`)
     * has taken the ok half. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_of_result_is_a_union",
                          "cannot assign Pos ! RefineError to 'p' of type "
                          "Pos"));

    /* `RefineError` is the third ambient builtin error struct — but the name
     * is claimed by the CALL, not by the mere presence of a refinement.
     *
     * REVIEW-2: reserving it at the mint meant renaming one LOCAL VARIABLE
     * flipped a compiling program into a rejected one, because the scope-blind
     * pre-scan minted a constructor for a `.of` that was really a method on a
     * local, and resolving that constructor's signature reserved the name. So
     * the conflict is reported where the user asked for the thing that needs
     * it, and a program that constructs nothing keeps the name. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_of_reserves_the_error_name",
                          "'Pos.of' returns 'Pos ! RefineError', but this "
                          "program declares a struct named 'RefineError'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_error_name_is_free_without_a_call"));

    /* A LOCAL SHADOWS THE TYPE NAME, here as everywhere else — the arm makes
     * the same sym_find test the module-call and enum-member arms make. The
     * pre-scan that mints constructors has no scope and mints a dead one for
     * this program; that costs an unused task, never a wrong answer. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "refine_of_local_shadows_the_type"));

    /* REVIEW: A REFINEMENT CANNOT SHARE ITS NAME with a struct or a task. The
     * collision was unrejected before this slice and cost two different
     * defects: one name meaning two things (the annotation resolving to the
     * struct, `Pos.of` to the refinement), and a REGRESSION where the new
     * "not a value" arm claimed `Pos.__name__` from the reflection arm. Both
     * are the same missing rule, so both are fixed at the declaration. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_name_collides_with_a_struct",
                          "'Pos' is already declared as a struct; a "
                          "refinement type cannot share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_name_collides_with_a_task",
                          "'Pos' is already declared as a task; a refinement "
                          "type cannot share its name"));

    /* REVIEW: the candidate WIDENS, unlike a pattern's subject — a call
     * converts, a pattern tests. Accepted here; the answer (which is what
     * shows the widen was marked rather than silently dropped) is asserted in
     * test_lang_codegen. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "refine_of_widens_the_candidate"));

    /* THE MINTED BODY'S OWN BINDINGS CANNOT CAPTURE. Slice 2 rejects a bound
     * name the predicate reads, so a constructor binding a plain `p` rejects
     * this legal program — measured, by planting the plain names: "the name
     * bound by `as` shadows 'p', which NotRed's predicate reads", reported
     * against a declaration whose source contains no `as` at all. The
     * `___I___` joint cannot be lexed, so no predicate can name the binding. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "refine_of_bindings_cannot_capture"));

    /* THE CHECK IS A MUTATING PASS — this slice both APPENDS a declaration
     * (the constructor) and REWRITES a callee in place, so running it twice on
     * one AST is the shape most likely to double either. */
    assert_check_is_idempotent("typecheck",
                               "refine_of_binds_at_the_refinement");
    assert_check_is_idempotent("codegen", "refine_of_two_call_sites");
}

/* gitea #44 slice 4b: a STRUCT INVARIANT — a condition declared WITH the type
 * and checked at the type's check points.
 *
 * WHY IT EXISTS: slice 4a proved a refinement over a by-REFERENCE base is
 * unsound, because the refined binding and the source are one object and the
 * predicate is proved once. A struct invariant answers the same need soundly
 * by moving the condition ONTO the type, where every check point re-asks it.
 * This slice supplies the first check point (CONSTRUCTION) and FENCES the
 * rest: a field write is refused outright rather than left as a hole, and a
 * generic struct may not carry one at all.
 *
 * Every rejection asserts its MESSAGE for the reason slices 1-3's do: several
 * rules reject in this area, and a code-only assertion lets any of them mask
 * the others. */
void
test_typecheck_struct_invariant(void)
{
    /* THE SLICE: a runtime-argument construction is `T ! RefineError`, and the
     * ok half is the STRUCT — so a checked value is an ordinary one
     * afterwards, including in a slot that names the type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_construction_is_fallible"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "invariant_ok_half_is_the_struct"));

    /* LITERAL FOLDING, both ways. The TRUE case is an ACCEPTANCE pin with
     * teeth: it binds the construction to a plain `T` with no `!` and no
     * match, so a construction left fallible is a type error here. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_literal_true_pays_no_tax"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_literal_false_is_a_compile_error",
                          "this 'Range' violates its invariant"));

    /* THE DERIVED FORM clones the base's FIELDS and nothing else — velo has no
     * inheritance, so the two types stay nominally distinct. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_derived_clones_the_fields"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_derived_is_not_its_base",
                          "argument 'p' of 'want' expects Point, got "
                          "Quadrant1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_derived_from_an_invariant",
                          "which itself carries an invariant"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_derived_from_a_missing_struct",
                          "'Nope', which is not a declared struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_derived_from_a_non_struct",
                          "'Color', which is not a declared struct"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "invariant_derived_from_itself",
                                            "cannot derive from itself"));

    /* THE PREDICATE'S `self` RULE IS A WHITELIST — `self` only as the base of
     * a read naming one of this struct's OWN, VALUE-TYPED fields. Slice 4a
     * paid for the lesson that a soundness rule stated as forbidden shapes is
     * a list somebody gets past, and `str(self)` is the shape that got past
     * one: it reads every field by dispatching `__str__` with no `self.x`
     * written anywhere. Each refusal below asserts its OWN needle, so none can
     * stand in for another. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_reads_a_byref_field",
                          "may not read 'S.xs': that field is carried by "
                          "REFERENCE"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_reads_through_a_field",
                          "may read only 'S's OWN fields, not THROUGH one"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "invariant_indexes_into_self",
                                            "may not index into 'self'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_reads_self_as_a_whole",
                          "reads 'self' only through its own fields"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "invariant_names_a_missing_field",
                                            "'S' has no field 'nope'"));
    /* ...and the SHAPE rule (require_const_expr) still owns the call: this
     * predicate's `self` use is legitimate, so only the call is at fault. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_calls_user_code",
                          "a struct invariant must be a compile-time constant "
                          "expression"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_must_be_a_bool",
                          "a struct invariant must be a bool, got int"));

    /* A MISTYPED CONSTRUCTION BLAMES THE FIELD, and the FORBIDDEN half is the
     * assertion with teeth. Under the quiet return-inference pre-pass
     * `tc->failed` never latches, so the rewrite fired over a bad argument and
     * the real pass reported against the SYNTHESIZED task; the message named
     * `p0___I___arg` and `Range___I___new0`, neither of which the user can see
     * or spell. `___I___` is the needle because it is the joint every minted
     * name carries — a leak through any future mint fails here too. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck",
                                  "invariant_bad_argument_blames_the_field",
                                  "field 'lo' of 'Range' expects int, got str",
                                  VELO_MANGLE_JOINT_INTERNAL));

    /* MUTATION IS CHECKED (slice 4b-2, replacing 4b-1's fence). What belongs
     * HERE is only that the write is ACCEPTED, in every census shape: `=`,
     * `+=`, a nested owner, an element, and a method writing `self`. That it
     * FAULTS when it breaks the invariant is a runtime property — pinned on
     * both backends in test_lang_codegen and by error CODE in test_lang_vm.
     *
     * These are the 4b-1 fence's own cases, turned from rejections into
     * acceptances rather than deleted: the shapes the fence enumerated are
     * exactly the ones the check point now has to serve. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "invariant_mutation_is_allowed"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_augmented_mutation_is_allowed"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_nested_mutation_is_allowed"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_element_mutation_is_allowed"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_method_self_mutation_is_allowed"));

    /* THE ONE SHAPE THE CHECK POINT CANNOT SERVE. The spliced check re-reads
     * the target's base to reach the object that was written; with a CALL in
     * the base the re-read calls again, and a second call may hand back a
     * different object — so the check would silently test something the
     * program never wrote. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_mutation_through_a_call_base_refused",
                          "cannot assign to a field of 'S' through a call"));
    /* ...and the base does not have to LOOK like a call: check_expr rewrites a
     * dunder base in place (`bx[0]` -> `bx.__getitem__(0)`), so the fence has
     * to be asked AFTER it. tc_case_types_msg runs the checker ONCE, which is
     * this pin's teeth — a fence that only bites on the second pass fails
     * here, and that is exactly what the shipped position did. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_mutation_through_a_getitem_base_refused",
                          "cannot assign to a field of 'S' through a call"));

    /* ...and the `@extern` fence, for the same reason one level out: C owns
     * that struct's storage and changes it through no check point of ours. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "invariant_extern_struct_refused",
                                            "its storage belongs to C"));

    /* THE GENERICS FENCE, from both directions. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_generic_struct_refused",
                          "a generic struct may not carry an invariant yet"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "invariant_generic_base_refused",
                                            "'Box', which is generic"));

    /* COLLISIONS, every kind pair — slice 3's lesson is that the pair nobody
     * checked is the one that bites. Three of these are caught by a rule that
     * predates this slice (the duplicate declaration, the task/struct pair and
     * the refinement/struct pair each reach the name first), which is exactly
     * as good: the assertion is that the program is REJECTED and by a
     * diagnostic that names the collision, not that a particular rule owns it.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_name_collides_with_an_enum",
                          "'X' is already declared as an enum; a struct "
                          "carrying an invariant cannot share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_name_collides_with_a_const",
                          "'X' is already declared as a const; a struct "
                          "carrying an invariant cannot share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_name_collides_with_a_sum",
                          "'X' is already declared as a sum type; a struct "
                          "carrying an invariant cannot share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_name_collides_with_a_refinement",
                          "cannot share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_name_collides_with_a_task",
                          "cannot share its name"));
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_name_collides_with_a_struct"));

    /* ONE CONSTRUCTOR however many sites construct, and the `RefineError` name
     * claimed by the CONSTRUCTION rather than by the declaration — the same
     * rule, and the same measured reason, as the refinement constructor's. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "invariant_two_construction_sites"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "invariant_reserves_the_error_name",
                          "but this program declares a struct named "
                          "'RefineError'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck",
                "invariant_error_name_is_free_without_a_construction"));

    /* SLICE 4c: THE DERIVED PAIR'S COPY CONVERSIONS. Only the checker's part
     * belongs here — that the two spellings are accepted, that NEITHER is
     * implicit, and that the shapes which are not conversions keep their own
     * diagnostics. The values (and the copy semantics, which acceptance cannot
     * show) are pinned on both backends in test_lang_codegen. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_conversion_into_the_derivation"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "invariant_conversion_out_of_the_derivation"));
    /* EXPLICIT ONLY, both directions. Velo aliases everywhere, so a conversion
     * that fired on assignment would be the language's ONE silent copy. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_conversion_is_never_implicit_in",
                          "cannot assign Base to 'x' of type X"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_conversion_is_never_implicit_out",
                          "cannot assign X to 'b' of type Base"));
    /* The DIRECT form has no twin, so this spelling is not a conversion — and
     * it says so rather than reporting a missing argument. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_conversion_needs_the_derived_form",
                          "a copy conversion exists only for the DERIVED "
                          "form"));
    /* ...and the two shapes that must NOT get that hint: an honest miscount,
     * and an unrelated struct argument. Both keep the ordinary arity message,
     * which is what stops the conversion path swallowing every one-argument
     * construction. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_conversion_hint_does_not_hijack_arity",
                          "struct 'D' has 2 field(s), got 1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "invariant_conversion_unrelated_struct_argument",
                          "struct 'X' has 2 field(s), got 1"));
    /* ...and a miscount whose one argument IS a struct, which the row above
     * cannot see (its argument is an int, so it never reaches the guard). The
     * hint is good advice only when the two types look like a derived pair —
     * same fields, same names, same types — and telling THIS author to
     * redeclare a type when they forgot a field is worse than the arity
     * message it replaced. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "invariant_conversion_miscount_with_a_struct_argument",
            "struct 'D' has 2 field(s), got 1"));

    /* THE CHECK IS A MUTATING PASS — this slice APPENDS a declaration (the
     * constructor), CLONES a base's fields into a derived struct, and REWRITES
     * a callee in place, so running it twice on one AST is the shape most
     * likely to double any of the three. */
    /* ...and slice 4b-2 adds a third mutating rewrite: the mutation check is
     * SPLICED into the enclosing block, so a second check of the same tree
     * would put a second copy after the same assignment (and monomorphization,
     * which CLONES bodies, makes that the ordinary case rather than an exotic
     * one). Both a plain and an augmented write are covered — they take the
     * same splice, but only one of them would survive a guard keyed on the
     * operator. */
    assert_check_is_idempotent("typecheck", "invariant_mutation_is_allowed");
    assert_check_is_idempotent("typecheck",
                               "invariant_augmented_mutation_is_allowed");
    assert_check_is_idempotent("codegen",
                               "invariant_mutation_keeps_the_invariant");
    /* ...and slice 4c a fourth: the conversion rewrite, which retargets a
     * construction's callee to a minted task. */
    assert_check_is_idempotent("codegen", "invariant_conversion_round_trip");
    /* A FAILING program too, and this one is not decoration: the derived form
     * clones its base's fields, and an expansion that is idempotent only when
     * the previous check SUCCEEDED clones them again on the next run — turning
     * this case's "struct 'X' has 2 field(s), got 1" into "duplicate field
     * 'lo' in struct 'X'". Same code, different message; only the message
     * comparison above sees it. */
    assert_check_is_idempotent(
        "typecheck", "invariant_conversion_unrelated_struct_argument");
    assert_check_is_idempotent("typecheck", "invariant_two_construction_sites");
    assert_check_is_idempotent("typecheck",
                               "invariant_derived_clones_the_fields");
    assert_check_is_idempotent("codegen", "invariant_literal_true_stays_raw");
}

/* THE MUTATION CHECK IS POSITION-STAMPED FROM THE ASSIGNMENT (gitea #44
 * slice 4b-2).
 *
 * A STRUCTURAL pin, because nothing observable carries the position: a runtime
 * fault reports no line (measured — the index-out-of-range neighbour does not
 * either), and the spliced check is well-typed by construction, so no
 * diagnostic can ever be raised inside it. What the stamp actually buys is
 * that the native gate's decline trace names the user's line, which was
 * measured during development: with the gate arm missing, the decline read
 * `ok@9` — the line of the assignment, not of the struct declaration the
 * predicate was cloned from. Rather than leave that to memory, this walks the
 * checked AST and asserts it.
 *
 * Teeth: derive the spliced nodes from the struct declaration instead of the
 * statement and this fails with the declaration's line. */
void
test_typecheck_invariant_check_is_position_stamped(void)
{
    char *src = velo_case("typecheck", "invariant_mutation_is_allowed");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);

    /* `task reset(mut s: S)`: body[0] is `s.a = 1`, body[1] must be the
     * spliced check — at the assignment's own line. */
    const velo_ast_node_t *reset = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 5 &&
            memcmp(d->text, "reset", 5) == 0) {
            reset = d;
            break;
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(reset, "the case declares `reset`");
    TEST_ASSERT_NOT_NULL(reset->b);
    TEST_ASSERT_TRUE_MESSAGE(reset->b->items.count >= 2,
                             "the body should have grown by the splice");
    const velo_ast_node_t *assign = reset->b->items.items[0];
    const velo_ast_node_t *chk = reset->b->items.items[1];
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_AST_ASSIGN, assign->kind,
                                  "body[0] is the write");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_AST_IF, chk->kind,
                                  "body[1] is the spliced check");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(assign->line, chk->line,
                                     "the check carries the ASSIGNMENT's line");
    /* ...and so does what it holds — the condition and the fault call, which
     * are the nodes a decline trace or a diagnostic would actually name. */
    TEST_ASSERT_EQUAL_UINT32(assign->line, chk->a->line);
    TEST_ASSERT_EQUAL_UINT32(assign->line, chk->b->items.items[0]->line);

    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

void
test_tc_refine_lost_at_merge_is_the_base(void)
{
    /* gitea #733: sym_merge compared types with inst_type_same, which erases
     * the refinement, so a loop's entry Pos beat a back edge's plain int. */
    static const char *const rejected[] = {
        "refine_loop_continue_rebind_rejected",
        "refine_loop_fallthrough_rebind_rejected",
        "refine_loop_for_continue_rebind_rejected",
        "refine_if_join_unrefined_arm_rejected",
        "refine_if_join_single_arm_rebind_rejected",
        "refine_loop_break_rebind_rejected",
        "refine_loop_body_refines_entry_base_rejected",
        "refine_match_join_unrefined_arm_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "argument 'p' of 'want' expects Pos, got int"),
            rejected[r]);
    }
    static const char *const accepted[] = {
        "refine_loop_same_refinement_rebind_ok",
        "refine_if_join_same_refinement_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[i]), accepted[i]);
    }
}

void
test_tc_defer_retype_counts_a_refinement_change(void)
{
    /* gitea #734: fail_defer_retype compared types with inst_type_same, which
     * erases the refinement, so a rebind of a Pos a pending defer reads to a
     * plain int (or another refinement) went through. */
    static const char *const rejected[] = {
        "refine_defer_retype_rejected",
        "refine_defer_retype_in_if_rejected",
        "refine_errdefer_retype_rejected",
        "refine_defer_retype_other_refinement_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "cannot retype 'p' from Pos to "),
            rejected[r]);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "refine_defer_inner_rebind_rejected",
                          "inside the defer"),
        "refine_defer_inner_rebind_rejected");
    static const char *const accepted[] = {
        "refine_defer_widen_to_refined_ok",
        "refine_defer_same_refinement_rebind_ok",
        "refine_defer_unread_rebind_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[i]), accepted[i]);
    }
}

void
test_tc_refine_nested_lost_at_merge_poisons(void)
{
    /* gitea #735: sym_merge ignored a refinement INSIDE a container, tuple or
     * signature, so the entry's List[Pos] beat a back edge's List[int]. A
     * nested difference has no sound join, so the name is poisoned. */
    static const char *const rejected[] = {
        "refine_nested_list_elem_rebind_rejected",
        "refine_nested_dict_value_rebind_rejected",
        "refine_nested_tuple_position_rebind_rejected",
        "refine_nested_list_of_list_rebind_rejected",
        "refine_nested_if_join_rebind_rejected",
        "refine_nested_other_refinement_poisons_rejected",
        "refine_nested_plain_to_refined_rejected",
        "refine_nested_func_param_rebind_rejected",
        "refine_nested_generic_arg_if_join_rejected",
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
        tc_case_types("typecheck", "refine_nested_same_refinement_rebind_ok"),
        "refine_nested_same_refinement_rebind_ok");
}

/* An augmented assignment on a refined slot computes a plain base number the
 * refinement was never checked against, so it is refused exactly like the
 * plain store `p = p op v`; a plain int slot is unaffected. */
void
test_tc_refine_aug_assign_is_refused(void)
{
    static const char *const rejected[] = {
        "refine_aug_local_add_rejected",      "refine_aug_local_sub_rejected",
        "refine_aug_local_mul_rejected",      "refine_aug_local_div_rejected",
        "refine_aug_local_floordiv_rejected", "refine_aug_local_mod_rejected",
        "refine_aug_local_pow_rejected",      "refine_aug_field_rejected",
        "refine_aug_element_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r], "cannot assign"),
            rejected[r]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "refine_aug_plain_int_ok"));
}

/* gitea #750: a generic struct's clone keeps its refinement argument, so a
 * method returning T returns the refinement, and the refinement is still
 * enforced at the boundary in both directions. */
void
test_tc_refine_generic_struct_keeps_refinement(void)
{
    /* The re-check of the cloned program is where an erased clone (get()
     * returning a plain int) was refused; one check alone accepted it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "refine_generic_struct_get_is_refined_ok"));
    assert_check_is_idempotent("typecheck",
                               "refine_generic_struct_get_is_refined_ok");
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_generic_struct_ctor_violation_rejected",
                          "cannot assign Box[int] to 'a' of type Box[Pos]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "refine_generic_struct_plain_get_rejected",
                          "expects Pos, got int"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_list_element_types_invariant);
    RUN_TEST(test_tc_refine_lost_at_merge_is_the_base);
    RUN_TEST(test_tc_defer_retype_counts_a_refinement_change);
    RUN_TEST(test_tc_refine_nested_lost_at_merge_poisons);
    RUN_TEST(test_typecheck_retype_sum);
    RUN_TEST(test_typecheck_refinement);
    RUN_TEST(test_typecheck_refinement_pattern);
    RUN_TEST(test_typecheck_refinement_of);
    RUN_TEST(test_typecheck_struct_invariant);
    RUN_TEST(test_typecheck_invariant_check_is_position_stamped);
    RUN_TEST(test_tc_refine_aug_assign_is_refused);
    RUN_TEST(test_tc_refine_generic_struct_keeps_refinement);
    return UNITY_END();
}
