/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_generics_inference.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * generics, return-type inference, closures and function types.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/generics_inference.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/type.h" /* velo_lang_type_eq semantics test */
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

/* @derive[hash] + the eq/hash matched-pair rule: derive-both or write-both is
 * accepted; mixing a derived half with a hand-written half is rejected (both
 * directions); a float / by-reference field is not hashable. */
void
test_tc_derive_hash(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "derive_hash_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "derive_hash_alone_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "derive_hash_both_handwritten_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "derive_hash_mix_eq_derived"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "derive_hash_mix_hash_derived"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "derive_hash_float_field"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "derive_hash_struct_field"));
}

void
test_tc_generics(void)
{
    /* A generic struct: Box[int]'s `value: T` field reads as int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_1"));
    /* A generic task infers T from the argument and substitutes the return. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_2"));
    /* Pair[K, V] with two params. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_3"));
    /* Nested: Box[List[int]]'s field is a List[int]. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_4"));
    /* A generic task with a generic-struct parameter unifies through it. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_5"));
    /* The instantiated field type is precise: a Box[int].value is not a str. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_6"));
    /* The generic return is precise: first([int]) is not a str. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_7"));
    /* Type args on a non-generic struct are rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_8"));
    /* Wrong type-argument count is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_9"));
    /* A generic struct's methods use T: a Box[int].get() returns int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_10"));
    /* Instances with different type arguments are invariant: a Box[int] is not
     * assignable to a Box[str] slot. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_11"));
    /* A recursive generic struct (a typed linked list) terminates via None. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_12"));
    /* More than two struct type parameters is rejected at the declaration. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_13"));
    /* A type-parameter name shadowing a built-in type is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_14"));
    /* A repeated type var must bind consistently: `second[T](a:T,b:T)` rejects
     * `second(node, 7)` (T=Node from a; b:int mismatches) — an int returned as
     * a Node would be unsound (the runtime tag used to mask it). Same for a
     * generic `*args: T`. A consistent call is accepted. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_15"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_16"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_17"));
    /* A type parameter that appears only in the return type (make[T]() ->
     * List[T]) or in no parameter/field at all (an unused struct [T]) cannot be
     * inferred from a call's arguments — rejected at the declaration. A type
     * var that DOES appear in a parameter/field type is accepted. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_25"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_26"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_27"));
    /* A struct type var used only in a METHOD parameter (never a field) is not
     * inferable at construction, so it is rejected too — methods (decl->b) are
     * deliberately not scanned. It runs in the interpreters but fail-to-emits
     * in codegen, so rejecting it keeps the three backends in agreement. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_28"));
    /* A generic calling another generic with its own type var (inner's T binds
     * to the caller's U) USED to be rejected: the abstract check could not name
     * the instantiation, so the backends had nothing to specialize from.
     * MONOMORPHIZATION removes the problem rather than the program — inside the
     * clone `outer__str`, `u` is a str, so `inner(u, v)` is an ordinary
     * concrete call and instantiates `inner__str`. It now compiles, and runs.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_29"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_30"));
    /* A generic struct's method called on a generic-TYPED receiver (Box[U]
     * inside use[U]) used to be rejected for the same reason as the
     * cross-generic call: nothing named the instantiation. Monomorphization
     * dissolves it — inside `use__int` the receiver IS a Box[int], so the
     * method call is concrete. (A struct used at TWO instantiations still hits
     * the single-instantiation limit below; that is a separate restriction.) A
     * self-method call within the struct is the identity and was always fine.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_31"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_32"));
    /* A generic task used as a first-class value has no concrete instantiation
     * to specialize -> rejected; a non-generic task-as-value is fine. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_33",
                          "generic task 'same' cannot be used as a value"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_34"));
    /* An UNINSTANTIATED generic is still rejected: nothing calls it, so there
     * is nothing to clone, and a body full of `T` cannot be lowered.
     *
     * But 17 distinct instantiations is no longer an error. That cap meant
     * "more than the monomorphizing BACKENDS can specialize" — and the backends
     * no longer specialize anything: the checker hands them concrete tasks.
     * What bounds cloning now is a generic that recurses at an ever-BIGGER type
     * (checked by depth, below), not a program that legitimately uses one at
     * many types. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_35"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_36"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_37"));
    /* The instantiation count is by NATIVE ctype, not velo type (as the
     * backends specialize): 17 velo-distinct nested-list types all lower to the
     * one native list, so they are a single specialization and are accepted
     * despite exceeding what was once a 16-entry backend specialization cap
     * (no cap anywhere is 16 now; the front end clones tasks per inst). A
     * generic reached only through a nested var-bearing binding (inner(xs)
     * where xs: List[U]) seeds no concrete specialization and is rejected,
     * matching codegen's non-transitive collection. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_38"));
    /* A generic reached through a NESTED var-bearing binding (inner(xs) where
     * xs: List[U]) used to seed no specialization, so it was rejected. Inside
     * the clone `outer__int`, xs is a list[int] — concrete — so it instantiates
     * `inner__List_int` like any other call. Both of these now compile and run;
     * the concrete-call-elsewhere variant no longer needs a rule of its own. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_39"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_40"));
    /* A container `==`/`!=` is a STRUCTURAL compare now (#29 S3), so
     * `List[int] == List[int]` type-checks (see test_tc_container_eq for the
     * full surface). A cross-class pair (int vs str) still has no meaningful
     * equality and is rejected, keeping the backends in lockstep. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "equality_container_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "equality_cross_class_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "equality_comparable_accepted"));
    /* Two operands of the SAME comparability class must additionally be the
     * SAME nominal type when both are enums or both are structs: a cross-enum
     * `==` compares by ordinal (a footgun) and a cross-struct `==` is always
     * identity- false, so both are rejected — while the same-enum / same-struct
     * compares (and enum-vs-number, struct-vs-None) stay accepted. Rejecting
     * keeps the backends in lockstep (both reject rather than one boxing). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "equality_cross_enum_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "equality_cross_struct_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "equality_same_enum_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "equality_same_struct_accepted"));
    /* An enum compares ONLY to the same enum — enum vs a plain number leaks the
     * ordinal (a type confusion the C backend only boxed), so it is rejected;
     * int(e) is the sanctioned read (int == int, accepted). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "equality_enum_int_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "equality_enum_int_conv_accepted"));
    /* A cross-SUM `==` (two disjoint sum types) is the same always-false
     * reference-identity confusion as cross-struct — rejected — while the same
     * sum type, and a struct vs its member sum (a cross-kind pair), stay
     * comparable. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "equality_cross_sum_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "equality_same_sum_accepted"));
    /* min()/max() over a MIXED int+float have an ambiguous result type (the VM
     * returns the original int value; the native backend can't carry a
     * sometimes-int result) — rejected, so both backends agree rather than
     * boxing. Same-typed numeric args (all int / all float) stay accepted. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "min_mixed_int_float_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "max_mixed_int_float_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "min_max_same_type_accepted"));
    /* A generic body's operator is checked per concrete instantiation, in the
     * CLONE (monomorphization; there is no deferred re-validation pass): a
     * `cmp[T]: a == b` instantiated at List[int] now type-checks as the
     * structural container `==` (#29 S3), just like the direct `list == list`,
     * and a scalar/str instantiation is accepted too. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "equality_generic_container_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "equality_generic_scalar_accepted"));
    /* Ordering and augmented assignment reject the same way: `a < b` / `a += b`
     * in a generic body fail in a List[int] clone (neither is defined for a
     * container) and pass in a scalar one. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "ordering_generic_container_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "augassign_generic_container_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "augassign_generic_scalar_accepted"));
    /* A generic struct METHOD body's operator is checked the same way, in the
     * struct's clone: `Box[T]: def less: self.value < other.value` is rejected
     * at Box[List[int]] (a container has no ordering) and accepted at
     * Box[int]. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "method_generic_container_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "method_generic_scalar_accepted"));
    /* Front-end monomorphization of generic structs WITH methods: two
     * instantiations clone into two concrete structs (Box__int, Box__str),
     * so the old single-instantiation restriction is gone. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "method_generic_multi_inst"));
    /* …and most of the remaining shapes that cannot be monomorphized are
     * clear errors: a bare `Box` annotation (no single clone to mean), a sum
     * variant naming one (the name leaves the program), a method that
     * re-instantiates its own struct at a strictly bigger type (never
     * converges), and a METHODLESS generic holding a methodful one at its own
     * type parameter (no concrete tuple to rewrite). An uninstantiated
     * generic-with-methods is no longer one of them (gitea #39 follow-up,
     * typecheck.c's dead-generic-struct drop): nothing specializes it, so
     * nothing is emitted from it either — it is DROPPED, not rejected (with
     * a NOTE here, since `Box` is referenced nowhere else in the case; see
     * test_tc_dead_generic_struct_with_methods_dropped for the note
     * assertion, and the case's own updated doc comment for why). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "method_generic_unused_dropped"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "method_generic_bare_annotation_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "method_generic_sum_variant_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "method_generic_poly_recursion_rejected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "method_generic_open_field_rejected"));
    /* The fixpoint crosses freely: a generic task constructing a generic
     * struct at its T, whose method calls another generic task. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "method_generic_cross_task"));
    /* Two instantiations that differ ONLY inside a function type's signature
     * were refused while a recorded descriptor kept no sig; it does since
     * #567 S2, and desc_type_same compares it (gitea #619), so they are two
     * clones (run on both backends: fv_generic_function_params). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "method_generic_fn_sig_two_clones"));
    /* Monomorphization identity is STRUCTURAL through struct arguments: a
     * generic task at Box[int] and Box[str] is TWO clones (the shared
     * type_same is deliberately argument-blind for structs, under which the
     * two used to collapse onto one clone and the second call mis-typed). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "generics_task_struct_args"));
    /* The SHARP polymorphic-recursion discriminator (the growth chain): a
     * MUTUAL runaway (f growing through g, which the depth backstop caught
     * only 30 clones later) fails fast and names the decl that grows — while
     * a deliberate, @if-bounded single growth step stays legal, which the
     * old "fail on the first bigger re-instantiation" idea would have
     * rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "polyrec_mutual_rejected",
                                            "growth steps"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "polyrec_guarded_growth_accepted"));
    /* Widening through a repeated var, first-binding-wins (no join): T=float
     * from arg0 accepts an int arg1 (widens); T=int from arg0 rejects a float
     * arg1. Pins the now-load-bearing semantics. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_18"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_19"));
    /* A bare type var is opaque (the interpreters don't monomorphize): a
     * concrete value can't satisfy a caller-chosen T (a `-> T` returning an int
     * — would deref as the caller's struct type), and a T-value can't flow into
     * a concrete struct slot. Both would SEGV in a tagless de-boxed value. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_20"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_21"));
    /* A generic function-typed param `(T) -> T` (gitea #619, #567 S5 F5):
     * unification walks the signature, so a task value binds T through it
     * and a lambda argument is checked after the other arguments bind its
     * params (the lambda's BODY then binds a return-only var, map1's U).
     * Each clone's parameter is concrete; both backends run the clone. A
     * lambda whose params no other argument fixes is refused by name, and a
     * binding from the signature is held against a later argument. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "generics_22"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "generics_fn_param_task_value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "generics_fn_param_binds_return"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_fn_param_lambda_unbound",
                          "cannot infer the type of lambda parameter 't': "
                          "its type depends on a type parameter of 'twice' "
                          "that no other argument fixes"));
    /* The review's shapes (blocker 1): an unbound var must never reach a
     * lambda parameter as `any` -- nested in the parameter's own type
     * (`(List[T]) -> T`), or through a container literal argument
     * (`List[(T) -> T]`), where the deferral does not reach and
     * check_lambda_impl refuses it. And a generic struct FIELD over a
     * function of T is accepted (gitea #668: it was refused at its declaration
     * while native could not substitute through a field's signature). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_fn_param_lambda_nested_var",
                          "cannot infer the type of lambda parameter 'xs': "
                          "its type depends on a type parameter of 'f'"));
    /* gitea #667 / #831: a lambda inside a container literal waits until
     * the other arguments bind its parameter; one nothing binds is refused. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generics_fn_param_lambda_in_list"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_fn_param_lambda_in_list_unbound",
                          "cannot infer the type of lambda parameter 'v': "
                          "its expected type any still holds a generic's "
                          "unbound type parameter"));
    /* gitea #831 THE RULE at a generic construction: bind from the expected
     * type, else from another argument (a lambda's return included), else
     * refuse with an annotation hint (#823's aliasing repro). Each accepted
     * row has a mis-typed twin proving the INFERRED binding. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_unresolved_ctor_unbound",
                          "cannot infer type parameter 'T' of 'Only' from "
                          "this construction: no argument fixes it -- "
                          "annotate the binding"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generics_unresolved_ctor_expected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_unresolved_ctor_expected_typed",
                          "cannot assign List[int] to 'x' of type "
                          "List[str]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generics_unresolved_nested_expected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_unresolved_nested_expected_typed",
                          "cannot assign List[int] to 'x' of type "
                          "List[str]"));
    /* The stamp audit's one exemption (a Debug abort otherwise). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generics_unresolved_len_print_literals"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_unresolved_ctor_two_lambdas_unbound",
                          "cannot infer the type of lambda parameter 'x': "
                          "its type depends on a type parameter of 'Tr' "
                          "that no other argument fixes"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "generics_unresolved_ctor_two_lambdas_bound"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_unresolved_ctor_two_lambdas_typed",
                          "'+' cannot mix int and str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_struct_func_field_nested_mismatch",
                          "field 'fs' of 'Box' expects List[(str) -> int], "
                          "got List[(int) -> int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "generics_struct_func_field_nested_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generics_fn_param_lambda_generic_struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_struct_func_field_unbound",
                          "field 'fs' of 'Only' is a function type over a "
                          "type parameter that no argument binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_struct_func_field_unbound_outer",
                          "field 'i' of 'Outer' is a function type over a "
                          "type parameter that no argument binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_struct_func_field_unbound_direct",
                          "field 'i' of 'Outer' is a function type over a "
                          "type parameter that no argument binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "generics_struct_func_field_unbound_list_of_struct",
                          "field 'xs' of 'Outer' is a function type over a "
                          "type parameter that no argument binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "generics_struct_func_field_recursive_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_struct_func_field_mismatch",
                          "field 'f' of 'Box' expects (float) -> float, got "
                          "(int) -> int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "generics_struct_func_field_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generics_fn_param_mismatch",
                          "argument 'x' of 'apply' expects str, got int"));
    /* A container-element var is invariant: `List[T]` can't alias into a
     * `List[int]` slot inside a generic body (would read a str elem as int).
     * And a generic struct's repeated var binds consistently: `Same[T]` with
     * `a,b: T` rejects `Same(node, 7)` (T=Node from a; the int b mismatches) —
     * the struct-ctor analog of generics_15. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_23"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "generics_24"));
}

void
test_tc_defaults(void)
{
    /* Optional parameters: the default fills an omitted argument; keyword args
     * bind by name in any order. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "defaults_1"));
    /* A default must be assignable to its parameter type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_2"));
    /* A required parameter cannot follow an optional one. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_3"));
    /* A missing required argument is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_4"));
    /* An unknown keyword argument is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_5"));
    /* A parameter given both positionally and by keyword is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_6"));
    /* A positional argument after a keyword argument is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_7"));
    /* A keyword argument's value is type-checked against its parameter. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_8"));
    /* Keyword arguments are not allowed for a native builtin. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "defaults_9"));
    /* A method takes a defaulted parameter (gitea #2072). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "defaults_10"));
}

/* The refusals of a defaulted method parameter (gitea #2072), each by its
 * message (method_defaults.velo). */
void
test_tc_method_default_refusals(void)
{
    static const char *const rows[][2] = {
        {"method_default_dunder",
         "dunder '__eq__' cannot take a default: the language calls it with "
         "its fixed parameters"},
        {"method_default_self", "'self' cannot have a default"},
        {"method_default_required_after",
         "required parameter 'b' cannot follow an optional one"},
        {"method_default_wrong_type",
         "default for parameter 'a' is str, not int"},
        {"method_default_reads_self", "unbound name 'self'"},
        {"method_default_unknown_keyword", "unexpected keyword argument 'b'"},
        {"method_default_missing_required",
         "missing argument for parameter 'a'"},
        {"method_default_keyword_only_positional",
         "too many positional arguments (expected 0)"},
        {"method_default_keyword_mismatch",
         "argument 2 of 'f' expects str, got int"},
        {"method_protocol_default",
         "protocol method 'f': parameter 'a' cannot have a default (a call "
         "through a protocol passes every argument)"},
        {"method_protocol_omits", "method 'f' expects 1 argument(s), got 0"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        /* The message is the assertion; the code is TYPE or NAME. */
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            tc_case_types_msg("typecheck", rows[i][0], rows[i][1]), rows[i][0]);
    }
}

void
test_tc_kwonly_params(void)
{
    /* Keyword-only params (after a bare `*`) passed by keyword type-check. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "kwonly_params_1"));
    /* Passing a keyword-only param positionally is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "kwonly_params_2"));
    /* A missing required keyword-only argument is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "kwonly_params_3"));
    /* A keyword-only param with a default may be omitted. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "kwonly_params_4"));
    /* A REQUIRED keyword-only param may follow an OPTIONAL positional param
     * (the positional-ordering rule doesn't apply to keyword-only params). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "kwonly_params_5"));
    /* A keyword-only arg's type is still checked. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "kwonly_params_6"));
    /* All params keyword-only (a leading bare `*`, so n_pos == 0). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "kwonly_params_7"));
    /* ...and calling such a task positionally is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "kwonly_params_8"));
}

void
test_tc_varargs(void)
{
    /* *args + **kwargs accept any number of extra positional/keyword args, and
     * inside the body are a List / Dict. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "varargs_1"));
    /* An extra positional's type must match the *args element type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_2"));
    /* An extra keyword's value type must match the **kwargs value type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_3"));
    /* Extra positional args without a *args parameter are rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_4"));
    /* An ordinary parameter cannot follow *args or **kwargs. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_5"));
    /* *args cannot have a default. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_6"));
    /* *args / **kwargs are not supported for methods. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_7"));
    /* An UNANNOTATED `*args` (no element type) is rejected — an untyped
     * variadic is the TY_ANY residue the static language no longer allows. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_8"));
    /* Likewise an unannotated `**kwargs` (no value type). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "varargs_9"));
}

void
test_tc_closures(void)
{
    /* A lambda assigned to a concrete function type infers its params; calling
     * it yields the return type (assignable into a typed slot). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "closures_1"));
    /* A lambda's params come only from an expected function type. A bare
     * `f = lambda x: …` has no type source -> rejected. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "closures_lambda_no_annotation"));
    /* `Func` is RESERVED-ONLY (gitea #621, DEC-567-5): every annotation
     * position refuses it by name with the rename hint -- a local, a
     * parameter, a return, nested inside a container / function type --
     * including #621's own wrong answer (a `Func` holding an (int) -> int
     * read into a float slot printed 0.5 on the VM). */
    static const char *const func_reserved[] = {
        "closures_lambda_opaque_func",
        "func_reserved_param",
        "func_reserved_return",
        "func_reserved_nested",
        "func_reserved_float_read",
        "closures_launder_struct_rejected",
        "closures_launder_scalar_func_reserved"};
    for (size_t i = 0; i < sizeof func_reserved / sizeof func_reserved[0];
         i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", func_reserved[i],
                              "`Func` is reserved, not a type: name the "
                              "function's signature, e.g. `(int) -> int`"),
            func_reserved[i]);
    }
    /* An expected function type's RETURN flows into the lambda body (gitea
     * #622): a nested lambda infers its params from it; it never converts the
     * inner body, so a float-bodied inner lambda is still the mismatch. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "closures_nested_lambda_expected"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "closures_nested_lambda_wrong_inner_return",
                          "cannot assign (int) -> (int) -> float to 'outer'"));
    /* A DECLARATION WITHOUT A VALUE is not an assignment (gitea #658): every
     * kind of local (a function value, a struct, a List, a scalar) is
     * unassigned until a binding on every path; `n += 1` reads n (it asked
     * no read guard, so #272's own shape slipped through it too). */
    static const char *const unset_rows[] = {
        "unset_decl_func_read",       "unset_decl_struct_read",
        "unset_decl_list_read",       "unset_decl_scalar_read",
        "unset_decl_aug_assign",      "unset_decl_one_branch",
        "unset_decl_loop_only",       "unset_decl_redeclared_func",
        "unset_decl_redeclared_list", "unset_decl_redeclared_scalar"};
    for (size_t i = 0; i < sizeof unset_rows / sizeof unset_rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", unset_rows[i],
                              "may be used before it is assigned: it is "
                              "declared without a value and not assigned on "
                              "every path"),
            unset_rows[i]);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "unset_decl_every_path"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "maybe_unassigned_aug_assign",
                          "'n' may be used before it is assigned: it is "
                          "assigned on only some of the paths"));
    /* `o.f(x)` on a function-typed field resolves FIELD-BEFORE-METHOD (gitea
     * #620, DEC-567-7): a call through the field's value, checked against
     * its signature. A function-typed field beside a method of the same name
     * is refused at the call (either reading would change some program's
     * answer); a NON-function field leaves a same-named method alone. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "field_call_function_field"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "field_call_field_and_method_same_name",
                          "Op has both a function-typed field and a method "
                          "named 'f'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "field_call_plain_field_keeps_method"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "field_call_arity",
                          "function expects 1 argument(s), got 2"));
    /* Reassigning an already-typed function local flows its type into the RHS,
     * so a fresh lambda infers its params (no annotation needed on the
     * reassign).
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "closures_lambda_reassign_typed"));
    /* A lambda with more params than a signature can record (17 > 16) can never
     * have its param types recovered -> rejected, not degraded to opaque Func.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "closures_lambda_too_many_params"));
    /* A function-typed param + a task name passed as a value. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "closures_2"));
    /* Returning a closure from a task. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "closures_3"));
    /* Calling a non-function local is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "closures_4"));
    /* Calling a non-callable literal is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "closures_5"));
    /* The two opaque-`Func` laundering rows (closures_launder_*) are
     * re-expected above: the escape hatch they probed is unwritable. */
}

void
test_tc_function_types(void)
{
    /* A typed function param `(int) -> int`; the arg lambda's param infers int,
     * and the call yields the return type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_1"));
    /* An argument type flowing into a lambda is enforced: passing a str where
     * the function param needs int is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_2"));
    /* A lambda assigned to an annotated function type infers its params + the
     * return type is checked (returning int where str is declared -> error). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_3"));
    /* Function-type assignability is structural: (int)->int is not a
     * (str)->int.
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_4"));
    /* Function types are INVARIANT (gitea #643): a (float)->int does NOT
     * fit an (int)->int slot. The call through the slot passes the int
     * without a conversion, and the VM read its bits as a float (measured on
     * the return twin: 1.5e-323) -- the textbook contravariant rule assumes a
     * free widening, and int -> float is not one. Message names both. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "function_types_5",
                                            "cannot assign (float) -> int to "
                                            "'f' of type (int) -> int"));
    /* ...nor the reverse: a (int)->int cannot fill a (float)->int slot (it
     * would be handed a float it cannot accept). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_6"));
    /* The return is invariant too: the program that printed 1.5e-323. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "function_types_ret_widen_rejected",
                          "cannot assign (int) -> int to 'f' of type "
                          "(int) -> float"));
    /* ...across every kind, not only int/float: struct -> sum. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck",
                      "function_types_ret_struct_to_sum_rejected"));
    /* The #567 S2 slot-rule decline cases, now checker rejections: a
     * sum-returning slot, an (int) -> float slot, an (int) -> float task
     * parameter, and a struct / enum / protocol METHOD parameter. */
    static const char *const widen[][2] = {
        {"function_types_widen_return_sum",
         "cannot assign (int) -> A to 'g' of type (int) -> S"},
        {"function_types_widen_int_float",
         "cannot assign (int) -> int to 'g' of type (int) -> float"},
        {"function_types_widen_argument",
         "expects (int) -> float, got (int) -> int"},
        {"function_types_widen_method_argument",
         "expects (int) -> float, got (int) -> int"},
        {"function_types_widen_enum_method_argument",
         "expects (int) -> float, got (int) -> int"},
        {"function_types_widen_protocol_method_argument",
         "expects (int) -> float, got (int) -> int"},
    };
    for (size_t i = 0; i < sizeof widen / sizeof widen[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", widen[i][0], widen[i][1]),
            widen[i][0]);
    }
    /* The widening spelled as an adapter lambda is accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "function_types_adapter_ok"));
    /* A lambda parameter DEFAULT takes the declared type as its expected
     * type (gitea #666); a body of the wrong type is still the default's
     * error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "function_types_lambda_param_default"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "function_types_lambda_param_default_mismatch",
                          "default for parameter 'g' is (int) -> int, not "
                          "(int) -> str"));
    /* Contextual lambda return typing (gitea #654): a LAMBDA adopts the
     * expected return its body is assignable to; a named function value
     * stays invariant (#643), and a narrowing is still a mismatch. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "function_types_lambda_adopts_return"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "function_types_lambda_adopted_value_stays_invariant",
            "cannot assign (int) -> int to 'g' of type (int) -> float"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "function_types_lambda_narrowing_rejected",
                          "cannot assign (int) -> float to 'g' of type "
                          "(int) -> int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "function_types_lambda_generic_default_no_adopt",
                          "argument 'g' of 'ap' expects (int) -> float, got "
                          "(int) -> int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "function_types_lambda_void_body_no_adopt",
                          "cannot assign (int) -> None to 'f' of type "
                          "(int) -> AB"));
    /* A curried return type + calling through it yields int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_7"));
    /* A zero-arg function type () -> int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_8"));
    /* A wrong-arity call through a typed function value is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_9"));
    /* A task passed by name to a typed function param (task-as-value sig). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_10"));
    /* A lambda inside a LIST literal infers from the expected element type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_11"));
    /* A lambda inside a DICT value infers from the expected value type. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_12"));
    /* A list element whose inferred function type mismatches the declared
     * element type is rejected (a lambda returning int in a List[(int)->str]).
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_13"));
    /* A lambda passed inside a list argument to a typed function param infers.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_14"));
    /* Container function elements are INVARIANT: a List[(int)->int] is not a
     * List[(float)->int] (the element param type differs). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "function_types_15"));
    /* The expected type threads through nested containers to inner lambdas. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "function_types_16"));
}

void
test_tc_nested_generics(void)
{
    /* List[List[int]]: the inner type is tracked, so grid[0] is List[int]. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "nested_generics_1"));
    /* Nested invariance: grid[0] is List[int], not assignable to List[float].
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "nested_generics_2"));
    /* Dict[str, List[int]]: the value type is a list, indexable. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "nested_generics_3"));
    /* A wrong-typed value for the nested dict value is rejected (a list of str
     * is not a list of int). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "nested_generics_4"));
    /* A list of structs may be annotated and iterated. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "nested_generics_5"));
}

/* gitea #39 follow-up (macro-hardening: typecheck.c's dead-generic-struct
 * drop) — a generic struct that DEFINES METHODS and is never used at a
 * concrete instantiation is now DROPPED, not rejected, closing the gap that
 * forced a macro splicing a stdlib generic's name as `ast` DATA (the
 * `query_as` shape; see codegen.velo's `macro_dead_generic_never_
 * instantiated` case for that side) into a dummy-instantiation workaround.
 * Two halves, both load-bearing:
 *
 *   - SOUNDNESS is unaffected: a generic that IS instantiated somewhere still
 *     gets its method bodies checked, per clone, exactly as before — a
 *     deliberately ill-typed method in an INSTANTIATED `Box[int]` still
 *     errors. (`generics_35` right above already pins the sibling rule for a
 *     generic TASK is UNCHANGED — this fix touches only the STRUCT rule.)
 *   - The NUDGE survives where it can be told apart cleanly:
 *     `generic_mentioned_outside` (typecheck.c) still raises a NOTE for the
 *     genuinely-orphaned case — an import with no other mention anywhere in
 *     the program — while a name referenced some other way (a macro's
 *     spliced-data reference) is dropped silently. */
void
test_tc_dead_generic_struct_with_methods_dropped(void)
{
    /* Still checked when instantiated: the ill-typed method body errors,
     * naming the SAME message a non-generic task's return mismatch would. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "generic_struct_with_methods_instantiated_bad_method_still_checked",
            "returning str from a task declared to return int"));

    /* Genuinely orphaned (`Box` is declared and never mentioned again
     * anywhere else in the case — test_tc_generics's own use of this case
     * pins the VELO_SUCCESS half) still nudges: exactly one NOTE. */
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_diags("typecheck",
                                        "method_generic_unused_dropped", &diags,
                                        NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, "Box"),
                                 diags.items[0].msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, "dropped"),
                                 diags.items[0].msg);
    velo_lang_diag_list_destroy(&diags);
}

/* Return-type inference reaches a fixpoint, so an unannotated task's return
 * resolves regardless of definition order — forward references and mutual
 * recursion both work as long as some concrete return anchors the type. */
void
test_tc_return_inference_fixpoint(void)
{
    /* A call to an unannotated task defined AFTER its caller now resolves (the
     * pre-pass infers `helper`'s return before the caller's body is checked).
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict(
            "task main() -> int:\n    \"\"\"d\"\"\"\n    return helper(5)\n\n"
            "task helper(n: int):\n    \"\"\"d\"\"\"\n    return n * 2\n"));
    /* Mutual recursion with a concrete base in each task converges to a single
     * return type (each anchors bool; the other's call resolves next round). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict("task is_even(n: int):\n    \"\"\"d\"\"\"\n    if n == 0:\n"
                  "        return True\n    return is_odd(n - 1)\n\n"
                  "task is_odd(n: int):\n    \"\"\"d\"\"\"\n    if n == 0:\n"
                  "        return False\n    return is_even(n - 1)\n\n"
                  "task main() -> int:\n    \"\"\"d\"\"\"\n"
                  "    if is_even(10):\n        return 1\n    return 0\n"));
    /* Widening across a forward reference must be ORDER-INDEPENDENT: `f`
     * returns an int base and a forward call to `g` (float); the inferred
     * return must widen to float, not commit to the int base and then reject
     * the float. Both orderings must be accepted identically (the fixpoint
     * widens either way). */
    const char *fg =
        "task f(n: int):\n    \"\"\"d\"\"\"\n    if n == 0:\n"
        "        return 1\n    return g(n)\n\n"
        "task g(n: int):\n    \"\"\"d\"\"\"\n    return 2.5\n\n"
        "task main() -> float:\n    \"\"\"d\"\"\"\n    return f(0)\n";
    const char *gf =
        "task g(n: int):\n    \"\"\"d\"\"\"\n    return 2.5\n\n"
        "task f(n: int):\n    \"\"\"d\"\"\"\n    if n == 0:\n"
        "        return 1\n    return g(n)\n\n"
        "task main() -> float:\n    \"\"\"d\"\"\"\n    return f(0)\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_strict(fg));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_strict(gf));
    /* A generic task with an unannotated return infers a type variable (`T`);
     * the fixpoint must register TY_ANY -> T as a real change (a wildcard-based
     * equality would miss it and leave the signature unresolved, so the caller
     * would then fail the fully-static gate). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict(
            "task pick[T](x: T, y: T):\n    \"\"\"d\"\"\"\n    return x\n\n"
            "task main() -> int:\n    \"\"\"d\"\"\"\n    return pick(3, 4)\n"));
}

/* Futures carry the spawned task's return type, so `await`/select bindings are
 * statically typed (not TY_ANY). */
void
test_tc_future_typing(void)
{
    /* `await spawn work(...)` types to work's return (int), so it flows into an
     * int-annotated slot without a type error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict(
            "task work(n: int) -> int:\n    \"\"\"d\"\"\"\n    return n * 2\n\n"
            "task main() -> int:\n    \"\"\"d\"\"\"\n    r: int = 0\n"
            "    with Domain() as dm:\n"
            "        f = spawn work(21) inside dm\n"
            "        r = await f\n    return r\n"));
    /* The awaited int must not satisfy a str slot — the element type is real.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_strict(
            "task work(n: int) -> int:\n    \"\"\"d\"\"\"\n    return n * 2\n\n"
            "task main() -> int:\n    \"\"\"d\"\"\"\n    s: str = \"\"\n"
            "    with Domain() as dm:\n"
            "        f = spawn work(21) inside dm\n"
            "        s = await f\n    return 0\n"));
}

/* @derive synthesis must be IDEMPOTENT across two type-checks of ONE AST. The
 * entry points are self-sufficient by contract, so any caller may check one
 * tree twice — the VM-oracle-then-codegen parity path does. The injected
 * method survives a first check that fails for an UNRELATED reason, and the
 * duplicate-method guard used to blame it on the user ("it already declares
 * __str__ — remove one") instead of re-reporting the real error; that fake
 * masked a plain mutation error and cost a debugging detour. All three derive
 * targets share the mechanism, so all three are pinned: a valid program checks
 * clean TWICE, and a failing one reports the SAME error both times. */
void
test_tc_derive_recheck_is_idempotent(void)
{
    static const char *const heads[] = {
        "\"\"\"m\"\"\"\n"
        "@derive[str]\n"
        "struct P:\n"
        "    v: int\n",
        "\"\"\"m\"\"\"\n"
        "@derive[eq]\n"
        "struct P:\n"
        "    v: int\n",
        "\"\"\"m\"\"\"\n"
        "@derive[iter]\n"
        "struct P:\n"
        "    v: int\n"
        "    next: P\n",
    };
    static const char *const ok_tail = "task main() -> int:\n"
                                       "    \"\"\"d\"\"\"\n"
                                       "    return 0\n";
    /* The unrelated error, in a task BODY — checked after the struct pass, so
     * the derive injection has already happened when the first check fails. */
    static const char *const bad_tail = "task main() -> int:\n"
                                        "    \"\"\"d\"\"\"\n"
                                        "    x: int = \"hello\"\n"
                                        "    return x\n";
    for (size_t h = 0; h < sizeof heads / sizeof heads[0]; h++) {
        for (int bad = 0; bad < 2; bad++) {
            char src[512];
            (void)snprintf(src, sizeof src, "%s%s", heads[h],
                           bad ? bad_tail : ok_tail);
            velo_token_list_t toks;
            velo_ast_node_t *prog = NULL;
            TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                                  velo_lexer_run(src, strlen(src), &toks));
            TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

            velo_lang_eval_diag_t d1 = {0};
            velo_lang_eval_diag_t d2 = {0};
            velo_error_code_t rc1 = velo_lang_typecheck(prog, &d1);
            velo_error_code_t rc2 = velo_lang_typecheck(prog, &d2);
            if (bad) {
                TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc1);
                TEST_ASSERT_EQUAL_INT_MESSAGE(
                    VELO_ERROR_LANG_TYPE, rc2,
                    "the second check must fail like the first");
                TEST_ASSERT_NULL_MESSAGE(
                    strstr(d2.msg, "already declares"),
                    "the second check must not blame the injected method");
                TEST_ASSERT_EQUAL_STRING_MESSAGE(
                    d1.msg, d2.msg,
                    "both checks must report the SAME (real) error");
            } else {
                TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc1, d1.msg);
                TEST_ASSERT_EQUAL_INT_MESSAGE(
                    VELO_SUCCESS, rc2,
                    d2.msg); /* the fake fired here before the fix */
            }
            velo_ast_free(prog);
            velo_token_list_destroy(&toks);
        }
    }
}

/* velo_lang_type_value_count answers ARITY, and this pins the property the
 * whole accessor exists for: arity is INDEPENDENT OF REPRESENTATION.
 *
 * The bug it replaced asked `ctype_of_type(t) == CT_TUPLE` to mean "more than
 * one value". That coincides with arity for a HETEROGENEOUS tuple, which does
 * lower as the per-shape by-value struct — and diverges for a UNIFORM one,
 * which is runtime-identical to a list and lowers as CT_LIST_I64. So the
 * question "is this two values" answered ONE for `Tuple[int, int]`, and an
 * `@extern` returning an i32 beside an `Out[i32]` silently dropped its C
 * result.
 *
 * Both tuples below have nelems 2 and MUST both count 2. That they lower
 * differently is exactly what this test refuses to care about — which is why
 * it is built on hand-made descriptors rather than a program: nothing here can
 * accidentally consult a ctype. */
void
test_tc_type_value_count_ignores_representation(void)
{
    velo_lang_type_t i = {.kind = VELO_LT_INT};
    velo_lang_type_t st = {.kind = VELO_LT_STRING};

    /* HETEROGENEOUS: distinct positions, so `elem` stays NULL. Lowers as the
     * by-value velo_cgtup shape. */
    const velo_lang_type_t *het_pos[2] = {&i, &st};
    velo_lang_type_t het = {
        .kind = VELO_LT_TUPLE, .elems = het_pos, .nelems = 2};

    /* UNIFORM: the checker sets `elem` when every position agrees, and THIS is
     * the one that lowers as a list rather than a tuple. */
    const velo_lang_type_t *uni_pos[2] = {&i, &i};
    velo_lang_type_t uni = {
        .kind = VELO_LT_TUPLE, .elem = &i, .elems = uni_pos, .nelems = 2};

    TEST_ASSERT_EQUAL_UINT32(2, velo_lang_type_value_count(&het));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        2, velo_lang_type_value_count(&uni),
        "a uniform tuple carries its arity too — it merely lowers as a list");

    /* Arity is part of the type: a 1-tuple is not a scalar. */
    const velo_lang_type_t *one_pos[1] = {&i};
    velo_lang_type_t one = {
        .kind = VELO_LT_TUPLE, .elem = &i, .elems = one_pos, .nelems = 1};
    TEST_ASSERT_EQUAL_UINT32(1, velo_lang_type_value_count(&one));

    /* Everything else is one value; None and NULL are none. */
    velo_lang_type_t none = {.kind = VELO_LT_NONE};
    TEST_ASSERT_EQUAL_UINT32(1, velo_lang_type_value_count(&i));
    TEST_ASSERT_EQUAL_UINT32(1, velo_lang_type_value_count(&st));
    /* None is ONE value, not zero: `x = f()` on a `-> None` task binds a name
     * and `x == None` is true. Answering 0 encoded the checker's rule for
     * composing an `@extern` result tuple — one caller's rule under a general
     * name, which is the substitution this accessor exists to prevent. */
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, velo_lang_type_value_count(&none),
                                     "None binds a name");
    /* NULL is the UNKNOWN sentinel — no recorded type — and deliberately NOT
     * an arity. A caller that lets it fall through as "not more than one"
     * turned a decline into uncompilable C. */
    TEST_ASSERT_EQUAL_UINT32(0, velo_lang_type_value_count(NULL));

    /* A DEGRADED tuple (untyped: no positions) has nothing to count. */
    velo_lang_type_t degraded = {.kind = VELO_LT_TUPLE};
    TEST_ASSERT_EQUAL_UINT32(1, velo_lang_type_value_count(&degraded));
}

/* velo_lang_type_eq is the ONE definition of "are these the same type" shared
 * by both backends (the VM's monomorphization and any codegen consumer). Pin
 * its semantics on hand-built descriptors: equality is STRUCTURAL — two
 * distinct descriptor nodes of the same shape are equal (the provenance case
 * pointer comparison gets wrong) — nominal via the decl pointer, recursive
 * through elem/key, and NULL equals only NULL. */
void
test_tc_type_eq_is_structural(void)
{
    int decl_a = 0; /* stand-ins: only the POINTER identity matters */
    int decl_b = 0;
    const struct velo_ast_node *sa = (const struct velo_ast_node *)&decl_a;
    const struct velo_ast_node *sb = (const struct velo_ast_node *)&decl_b;

    velo_lang_type_t i1 = {.kind = VELO_LT_INT};
    velo_lang_type_t i2 = {.kind = VELO_LT_INT};
    velo_lang_type_t f1 = {.kind = VELO_LT_FLOAT};
    TEST_ASSERT_TRUE(velo_lang_type_eq(&i1, &i1)); /* pointer fast path */
    TEST_ASSERT_TRUE(velo_lang_type_eq(&i1, &i2)); /* distinct nodes, equal */
    TEST_ASSERT_FALSE(velo_lang_type_eq(&i1, &f1));
    TEST_ASSERT_TRUE(velo_lang_type_eq(NULL, NULL));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&i1, NULL));
    TEST_ASSERT_FALSE(velo_lang_type_eq(NULL, &i1));

    /* Nominal: same kind, different declarations. */
    velo_lang_type_t pa = {.kind = VELO_LT_STRUCT, .sdecl = sa};
    velo_lang_type_t pa2 = {.kind = VELO_LT_STRUCT, .sdecl = sa};
    velo_lang_type_t pb = {.kind = VELO_LT_STRUCT, .sdecl = sb};
    TEST_ASSERT_TRUE(velo_lang_type_eq(&pa, &pa2));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&pa, &pb));

    /* A FUNCTION type is its signature (gitea #567 S2): the parameter
     * vector and the return, position by position; arity is part of it, and
     * an opaque `Func` (no vector, no return) equals only another one. */
    velo_lang_type_t ti = {.kind = VELO_LT_INT};
    velo_lang_type_t tf = {.kind = VELO_LT_FLOAT};
    const velo_lang_type_t *pi1[1] = {&ti};
    const velo_lang_type_t *pi2[1] = {&ti};
    const velo_lang_type_t *pf1[1] = {&tf};
    const velo_lang_type_t *pii[2] = {&ti, &ti};
    velo_lang_type_t fn_ii = {
        .kind = VELO_LT_FUNC, .elem = &ti, .elems = pi1, .nelems = 1};
    velo_lang_type_t fn_ii2 = {
        .kind = VELO_LT_FUNC, .elem = &ti, .elems = pi2, .nelems = 1};
    velo_lang_type_t fn_fi = {
        .kind = VELO_LT_FUNC, .elem = &ti, .elems = pf1, .nelems = 1};
    velo_lang_type_t fn_if = {
        .kind = VELO_LT_FUNC, .elem = &tf, .elems = pi1, .nelems = 1};
    velo_lang_type_t fn_iii = {
        .kind = VELO_LT_FUNC, .elem = &ti, .elems = pii, .nelems = 2};
    velo_lang_type_t fn_opaque = {.kind = VELO_LT_FUNC};
    velo_lang_type_t fn_opaque2 = {.kind = VELO_LT_FUNC};
    TEST_ASSERT_TRUE(velo_lang_type_eq(&fn_ii, &fn_ii2));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&fn_ii, &fn_fi));  /* parameter */
    TEST_ASSERT_FALSE(velo_lang_type_eq(&fn_ii, &fn_if));  /* return */
    TEST_ASSERT_FALSE(velo_lang_type_eq(&fn_ii, &fn_iii)); /* arity */
    TEST_ASSERT_TRUE(velo_lang_type_eq(&fn_opaque, &fn_opaque2));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&fn_opaque, &fn_ii));

    /* Recursive: list[A] vs list[A] (distinct element nodes) vs list[B], and
     * an untyped (NULL) element differs from a typed one. */
    velo_lang_type_t la = {.kind = VELO_LT_LIST, .elem = &pa};
    velo_lang_type_t la2 = {.kind = VELO_LT_LIST, .elem = &pa2};
    velo_lang_type_t lb = {.kind = VELO_LT_LIST, .elem = &pb};
    velo_lang_type_t lnull = {.kind = VELO_LT_LIST};
    TEST_ASSERT_TRUE(velo_lang_type_eq(&la, &la2));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&la, &lb));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&la, &lnull));

    /* Dict key recurses independently of the value. */
    velo_lang_type_t dii = {.kind = VELO_LT_DICT, .elem = &i1, .key = &i2};
    velo_lang_type_t dii2 = {.kind = VELO_LT_DICT, .elem = &i2, .key = &i1};
    velo_lang_type_t dfi = {.kind = VELO_LT_DICT, .elem = &i1, .key = &f1};
    TEST_ASSERT_TRUE(velo_lang_type_eq(&dii, &dii2));
    TEST_ASSERT_FALSE(velo_lang_type_eq(&dii, &dfi));
}

/* Struct field defaults mirror parameter defaults: a valid default fills an
 * omitted trailing constructor argument; a default must be assignable to its
 * field type (message-pinned); and a default-less field cannot follow a
 * defaulted one. */
static void
test_tc_struct_field_defaults(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "struct_default_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_bad_type",
                                            "default for field"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types("typecheck", "struct_default_gap"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_lambda",
                                            "cannot hold a lambda"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_lambda_nested",
                                            "cannot hold a lambda"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_generic_list",
                                            "over a type parameter"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_generic_set",
                                            "over a type parameter"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "struct_default_generic_dict",
                                            "over a type parameter"));
}

/* Build a program instantiating a METHODLESS generic struct at @p n distinct
 * types (n wrapper structs W1..Wn, each a Box[Wk] use — or Box[list[Wk]] when
 * @p erased, a shape whose instantiations all erase to ONE native
 * specialization) and type-check it (recording entry). When @p want_msg is
 * non-NULL the diagnostic must contain it — WHICH rule rejected matters. */
static velo_error_code_t
tc_methodless_generic_insts(int n, bool erased, const char *want_msg)
{
    size_t cap = 32768;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t off = 0;
    off += (size_t)snprintf(src + off, cap - off,
                            "\"\"\"m\"\"\"\n"
                            "struct Box[T]:\n    value: T\n\n");
    for (int k = 1; k <= n; k++) {
        TEST_ASSERT_TRUE(off < cap - 256);
        off += (size_t)snprintf(src + off, cap - off,
                                "struct W%d:\n    v: int\n\n", k);
    }
    off += (size_t)snprintf(src + off, cap - off,
                            "task main() -> int:\n    \"\"\"e\"\"\"\n"
                            "    acc: int = 0\n");
    for (int k = 1; k <= n; k++) {
        TEST_ASSERT_TRUE(off < cap - 256);
        if (erased) {
            off += (size_t)snprintf(src + off, cap - off,
                                    "    b%d: Box[List[W%d]] = Box([W%d(%d)])\n"
                                    "    acc = acc + len(b%d.value)\n",
                                    k, k, k, k, k);
        } else {
            off += (size_t)snprintf(src + off, cap - off,
                                    "    b%d: Box[W%d] = Box(W%d(%d))\n"
                                    "    acc = acc + b%d.value.v\n",
                                    k, k, k, k, k);
        }
    }
    off += (size_t)snprintf(src + off, cap - off, "    return acc\n");
    TEST_ASSERT_TRUE(off < cap);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
    if (want_msg != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want_msg), diag.msg);
    }
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* A METHODLESS generic struct is not front-end cloned — the backends
 * monomorphize it themselves — so its distinct-instantiation count is capped
 * at what their specialization tables hold (TC_MAX_TASK_INSTS ==
 * VELO_CG_MAX_INSTS, both 64). At the cap: accepted (and the codegen parity
 * case native_generic_struct_17_insts proves past-16 lowers). Over it:
 * rejected by the checker, where before this the program type-checked and the
 * C backend then failed to emit — a backend divergence. The count is
 * STRUCTURAL, a documented conservative over-approximation of codegen's
 * erasure-aware identity: 65 instantiations that all erase to ONE native
 * specialization (Box[list[Wk]]) are rejected too, pinned here so the
 * conservatism stays a decision rather than drifting into a surprise. */
static void
test_typecheck_methodless_generic_inst_cap(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_methodless_generic_insts(64, false, NULL));
    /* Two instantiations differing only inside a function type's signature:
     * the desc_type_same reject is a CLONE-repointing constraint and a
     * methodless generic is never cloned -> accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "generic_methodless_func_sig_insts"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_methodless_generic_insts(
            65, false, "instantiated at more than 64 distinct types"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_methodless_generic_insts(
            65, true, "instantiated at more than 64 distinct types"));
}

/* METHOD RETURN INFERENCE (the fixpoint epic): an unannotated method's
 * return type is inferred through the same Pass 1.5 fixpoint as a task's —
 * forward method references, cross-method chains and str returns included.
 * Runs the RECORDING checker: the fully-static ANY gate that used to
 * reject these fires only there. */
static void
test_method_return_inference(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "method_ret_inferred"));
}

/* A recursive unannotated method's self-call resolves via the fixpoint's
 * provisional pass (the old carve-out rejected exactly this). */
static void
test_method_return_inference_recursive(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "method_ret_recursive_inferred"));
}

/* SLICE FENCE, pinned IN BOTH DECLARATION ORDERS: a GENERIC struct's
 * methods are checked per clone during monomorphization — after Pass 1.5,
 * once, with no fixpoint — so they keep requiring a return annotation,
 * and the rejection must not depend on which method is written first (a
 * leaky clone widen made caller-after-callee ACCEPT while
 * caller-before-callee errored — the review's reproduction; the fence in
 * check_method closes it). Message-asserted so an unrelated type error
 * cannot masquerade as the fence. If a later slice (queue F2) lifts
 * this, move BOTH cases to the accepting group rather than deleting. */
static void
test_generic_method_still_requires_annotation(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "method_ret_generic_still_annotates",
                          "of generic struct 'Box' has no return annotation"));
}

static void
test_generic_method_annotation_rule_is_order_independent(void)
{
    /* Fires on the CLONE's own self-call mid-monomorphization; decl_name
     * must render the programmer's spelling, never the mangled symbol. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "method_ret_generic_order_reversed",
                          "of generic struct 'Box[int]' has no return "
                          "annotation"));
}

/* A DERIVED TASK'S NAME IS SIZED FROM THE DECLARATION'S, so a long one is not
 * an allocation failure.
 *
 * derived_task_lex built `<decl>___I___<role><mod>` in a fixed `char[256]`,
 * and its overflow arm returned NULL — which every caller reports as "out of
 * memory". Measured before the fix: a 301-character `@derive[name]` enum
 * failed with `error: out of memory`, a message about the machine for a
 * program that is merely verbose. There is no identifier-length cap in the
 * lexer, so this is reachable source, not a hypothetical.
 *
 * The enum family is the one exercised because it was the one that failed;
 * the buffer it proves belongs to the shared helper, so the refinement
 * constructor rides the same fix. */
void
test_derived_task_name_survives_a_long_declaration(void)
{
    enum { NAME_LEN = 301 };
    static char name[NAME_LEN + 1];
    memset(name, 'E', NAME_LEN);
    name[NAME_LEN] = '\0';
    char *src = malloc(NAME_LEN * 2 + 512);
    TEST_ASSERT_NOT_NULL(src);
    /* `@derive[name]` is what mints the hidden task; str(v) is what resolves
     * it, so both halves of the name run through the helper. */
    sprintf(src,
            "@derive[name]\n"
            "enum %s:\n"
            "    RED\n"
            "    GREEN\n"
            "\n"
            "task main() -> int:\n"
            "    \"\"\"d\"\"\"\n"
            "    v: %s = %s.GREEN\n"
            "    return len(str(v))\n",
            name, name, name);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
    free(src);
}

/* DEC-68-3: `@derive[str]`/`@derive[name]` and a hand-written `__str__`
 * method both claim the same rendering slot — reject the combination naming
 * the conflict, mirroring synthesize_str_method's struct-side rule. */
static void
test_tc_enum_derive_str_and_explicit_str_conflict(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_enum_derive_str_and_explicit_str_conflict",
                          "it already declares __str__"));
}

/* gitea #644: a function type inside generic brackets. Resolution was already
 * right (#567 S3); the DIAGNOSTIC was not -- tn()'s single rotating ring let a
 * second nested render recycle the first argument's buffer, so a declared
 * `Dict[str, (int) -> float]` printed as the rhs's element type (`int`), the
 * "silently resolves to int" the issue saw. Both halves are pinned. */
void
test_tc_function_type_in_generic_brackets(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "fn_type_arg_dict_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "fn_type_arg_dict_result_not_int",
                          "cannot assign float to 'n' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "fn_type_arg_tuple_result_not_int",
                          "cannot assign float to 'n' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "fn_type_arg_dict_mismatch_named",
            "cannot assign Dict[str, (int) -> str] to 'd' of type "
            "Dict[str, (int) -> float]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "fn_type_arg_tuple_mismatch_named",
            "cannot assign Tuple[(int) -> str, int] to 't' of type "
            "Tuple[(int) -> float, int]"));
}

/* gitea #975: a binding with no annotation spelling (an untyped Chan(), an
 * empty literal, a future) is refused AT THE CALL, not as an annotation error
 * inside the generic; typed handles still pass. PLANT: drop the call-site
 * loop in check_task_sig_call -> the generic's own annotation error. */
void
test_tc_generic_untyped_or_unspellable_arg_refused_at_call(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rejected[] = {
        {"generic_untyped_chan_arg_refused",
         "generic task 'idty' would bind 'T' to Chan[any]"},
        {"generic_empty_list_arg_refused", "would bind 'T' to List[any]"},
        {"generic_future_arg_refused",
         "cannot be instantiated with 'T' = future"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].msg),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "generic_typed_handles_ok"));
}

/* gitea #985: a generic struct is never instantiated at an error union (no
 * clone could spell one), which the C backend spelled with a placeholder and
 * emitted C that did not compile; refused at the construction, as a generic
 * task's call is, naming the rule of the stored-result model (gitea #1643). */
void
test_tc_generic_struct_errunion_arg_refused(void)
{
    static const char *const refused[] = {
        "generic_struct_errunion_arg_refused",
        "generic_struct_errunion_beside_struct_x_refused",
        "generic_struct_errunion_list_arg_refused",
        "generic_struct_errunion_func_arg_refused",
        "generic_struct_errunion_arg_refused_in_inferred_task",
    };
    for (size_t r = 0; r < sizeof refused / sizeof refused[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", refused[r],
                              "generic struct 'Box' cannot be instantiated "
                              "with 'T' = "),
            refused[r]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg_without(
                "typecheck", refused[r],
                ": a type parameter cannot hold an error union",
                "return type only"),
            refused[r]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_struct_errunion_arg_refused",
                          "generic struct 'Box' cannot be instantiated with "
                          "'T' = int ! E: a type parameter cannot hold an "
                          "error union"));
}

/* gitea #1005: a generic method's `W[T] ! E` substitutes its ok half, so the
 * `!`-unwrapped value is W[int]. Run through the RECORDING checker: in a
 * Debug build its stamp audit asserts that no recorded stamp holds a type
 * variable, which the unused shape tripped. */
void
test_tc_generic_method_errunion_ok_half(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generic_method_errunion_ok_half_unused"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "generic_method_errunion_ok_half_field"));
}

/* The error of a failure inside a generic's clone lands on the use in user
 * code that instantiated it (@p call_line), and a note naming @p note_text
 * keeps the body's own position (@p note_line). */
static void
assert_clone_failure_at(const char *name, uint32_t call_line,
                        uint32_t note_line, const char *note_text)
{
    velo_lang_diag_list_t diags = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_diags("typecheck", name, &diags));
    int errors = 0;
    bool error_at_call = false;
    bool note_at_body = false;
    for (size_t i = 0; i < diags.count; i++) {
        const velo_lang_diag_t *d = &diags.items[i];
        if (d->severity == VELO_LANG_SEVERITY_ERROR) {
            errors++;
            error_at_call =
                d->line == call_line && strstr(d->msg, "dict key") != NULL;
        } else if (d->severity == VELO_LANG_SEVERITY_NOTE) {
            note_at_body =
                d->line == note_line && strstr(d->msg, note_text) != NULL;
        }
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, errors, name);
    TEST_ASSERT_TRUE_MESSAGE(error_at_call, name);
    TEST_ASSERT_TRUE_MESSAGE(note_at_body, name);
    velo_lang_diag_list_destroy(&diags);
}

void
test_tc_generic_clone_failure_at_call(void)
{
    assert_clone_failure_at("generic_clone_failure_at_call", 10, 4,
                            "in generic task 'n'");
    assert_clone_failure_at("generic_clone_failure_nested_at_outer_call", 14, 4,
                            "in generic task 'n'");
}

/* The same for a generic struct's METHOD or FIELD clone: the constructor that
 * instantiated it, or the outermost call when a generic task did; and for a
 * task clone instantiated inside a struct method clone. */
void
test_tc_generic_method_clone_failure_at_call(void)
{
    assert_clone_failure_at("generic_method_clone_failure_at_call", 14, 8,
                            "in method 'count' of generic struct 'Box'");
    assert_clone_failure_at("generic_method_clone_failure_nested_at_outer_call",
                            19, 8, "in method 'count' of generic struct 'Box'");
    assert_clone_failure_at("generic_struct_field_clone_failure_at_outer_call",
                            18, 4, "in generic struct 'Box'");
    assert_clone_failure_at("generic_task_clone_failure_through_struct_at_ctor",
                            18, 4, "in generic task 'bad'");
}

/* gitea #1556: a generic struct constructed with its type arguments spelled
 * resolves as the annotated spelling does, and refuses what that refuses. */
void
test_tc_generic_struct_explicit_ctor(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_struct_explicit_ctor_mismatch",
                          "cannot construct Box[float] from these arguments: "
                          "they make a Box[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "generic_struct_explicit_ctor_arity",
                          "generic struct 'Pair' takes 2 type arguments, "
                          "got 1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "generic_struct_explicit_ctor_local_shadow"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_generics);
    RUN_TEST(test_tc_defaults);
    RUN_TEST(test_tc_kwonly_params);
    RUN_TEST(test_tc_varargs);
    RUN_TEST(test_tc_method_default_refusals);
    RUN_TEST(test_tc_closures);
    RUN_TEST(test_tc_function_types);
    RUN_TEST(test_tc_nested_generics);
    RUN_TEST(test_tc_dead_generic_struct_with_methods_dropped);
    RUN_TEST(test_tc_return_inference_fixpoint);
    RUN_TEST(test_tc_future_typing);
    RUN_TEST(test_tc_type_eq_is_structural);
    RUN_TEST(test_tc_type_value_count_ignores_representation);
    RUN_TEST(test_tc_derive_recheck_is_idempotent);
    RUN_TEST(test_tc_enum_derive_str_and_explicit_str_conflict);
    RUN_TEST(test_tc_struct_field_defaults);
    RUN_TEST(test_tc_derive_hash);
    RUN_TEST(test_typecheck_methodless_generic_inst_cap);
    RUN_TEST(test_method_return_inference);
    RUN_TEST(test_method_return_inference_recursive);
    RUN_TEST(test_generic_method_still_requires_annotation);
    RUN_TEST(test_generic_method_annotation_rule_is_order_independent);
    RUN_TEST(test_derived_task_name_survives_a_long_declaration);
    RUN_TEST(test_tc_function_type_in_generic_brackets);
    RUN_TEST(test_tc_generic_untyped_or_unspellable_arg_refused_at_call);
    RUN_TEST(test_tc_generic_struct_errunion_arg_refused);
    RUN_TEST(test_tc_generic_method_errunion_ok_half);
    RUN_TEST(test_tc_generic_clone_failure_at_call);
    RUN_TEST(test_tc_generic_struct_explicit_ctor);
    RUN_TEST(test_tc_generic_method_clone_failure_at_call);
    return UNITY_END();
}
