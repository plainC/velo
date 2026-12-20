/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_operators_dunders.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * operators, dunder dispatch, hashing and numeric literals.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/operators_dunders.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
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

/* Multi-target loops: arity + immutability + destructurability errors. */

/* `/` gained a struct arm (gitea issue #5 slice 1); a struct WITHOUT the
 * dunder must still be rejected, and by the numeric rule. */
void
test_truediv_requires_the_dunder(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "truediv_without_dunder_rejected",
                                            "division requires numbers"));
}

/* hash(): a hashable scalar/str is accepted; float and a struct are rejected
 * (float breaks the hash/eq contract; a struct hashes via its own __hash__).
 * The __hash__ interface shape (self-only, returns int) is enforced. */
void
test_tc_hash(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "hash_scalar_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "hash_str_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "hash_float_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "hash_struct_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "hash_method_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "hash_method_bad_return"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "hash_method_bad_arity"));
}

void
test_tc_chained_comparison(void)
{
    /* A chained ordering comparison is a bool. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "chained_comparison_1"));
    /* Mixed int/float operands are fine (both numbers). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "chained_comparison_2"));
    /* A non-number operand in the chain is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "chained_comparison_3"));
    /* The chain's result is a bool, not an int. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "chained_comparison_4"));
}

void
test_tc_in_operator(void)
{
    /* `x in c` / `x not in c` types as bool for str/list/dict/set. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "in_operator_ok"));
    /* The right operand must be a container. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_in_non_container"));
    /* The left operand must match the element/key type (str vs list[int]). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_in_type_mismatch"));
    /* contains() is retired — the free call is rejected in favour of `in`. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_contains_retired"));
}

void
test_tc_operators_ok(void)
{
    /* ** and // follow the arithmetic rule (int⊗int -> int, float widens); %
     * and the bitwise/shift ops are int -> int; ~ is int -> int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "operators_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "operators_ok_2"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "operators_ok_3"));
}

void
test_tc_error_bitwise_needs_int(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_bitwise_needs_int_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_bitwise_needs_int_2"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_bitwise_needs_int_3"));
}

/* Type-check @p len bytes of @p src with the recording checker (a buffer that
 * may hold a raw NUL, so no strlen) and return the code, copying the first
 * error's message into @p msg. */
static velo_error_code_t
tc_bytes_msg(const char *src, size_t len, char *msg, size_t msg_cap)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(src, len, &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
    snprintf(msg, msg_cap, "%s", diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return rc;
}

/* gitea #536 / #533 S1: the checker's compile-time verdict on an
 * `int("…")` / `float("…")` LITERAL is the runtime's own parse (cgstr.h), so
 * a literal holding a RAW NUL byte after the digits is rejected at compile
 * time, exactly as the runtime rejects the same bytes (a str escape cannot
 * spell a NUL, which is why this pin feeds the lexer a raw byte: the
 * lang-case corpus cannot hold it). The control row proves the same buffer
 * shape checks clean without the NUL. */
static void
test_tc_conv_literal_raw_nul(void)
{
    static const char int_nul[] = "\"\"\"m\"\"\"\n"
                                  "task main() -> int:\n"
                                  "    \"\"\"d\"\"\"\n"
                                  "    return int(\"1\0"
                                  "x\")\n";
    static const char float_nul[] = "\"\"\"m\"\"\"\n"
                                    "task main() -> float:\n"
                                    "    \"\"\"d\"\"\"\n"
                                    "    return float(\"1.5\0"
                                    "\")\n";
    static const char int_ok[] = "\"\"\"m\"\"\"\n"
                                 "task main() -> int:\n"
                                 "    \"\"\"d\"\"\"\n"
                                 "    return int(\"12\")\n";
    char msg[512];
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_bytes_msg(int_nul, sizeof int_nul - 1, msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "can never parse"), msg);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_bytes_msg(float_nul, sizeof float_nul - 1, msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "can never parse"), msg);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_bytes_msg(int_ok, sizeof int_ok - 1, msg, sizeof msg));
}

/* AUGMENTED ASSIGNMENT THROUGH THE DUNDERS (X2 census DG1): `a += b` on
 * a struct defining __add__ desugars to the same dispatch `a = a + b`
 * gets — the sugar no longer refuses what the compiler already does.
 * IDENT targets only (field/element targets keep the numeric rule). */
static void
test_aug_assign_dispatches_dunder(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "aug_assign_dunder_dispatch"));
}

/* A dunder whose return cannot assign back to the target is a targeted
 * error naming the dunder, the return, and the target. */
static void
test_aug_assign_dunder_bad_return(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "aug_assign_dunder_bad_return",
                          "'__add__' returns int, which cannot assign back"));
}

/* A struct target WITHOUT the dunder keeps the numeric rejection, now
 * with the hint naming the dunder option. */
static void
test_aug_assign_no_dunder_keeps_hinted_rejection(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "aug_assign_no_dunder_hint",
                          "or a struct target defining __add__"));
}

/* THE IDENT-ONLY FENCE, pinned (review finding 3): a FIELD target
 * (`h.v += b`) keeps the numeric rule even when the struct defines the
 * dunder — the receiver-clone re-evaluation argument for field/element
 * targets is its own slice. If that slice lands, this case moves to the
 * accepting group rather than being deleted. */
static void
test_aug_assign_field_target_keeps_numeric_rule(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "aug_assign_field_target_keeps_numeric",
                          "augmented assignment requires numbers"));
}

/* gitea #565: the five new augmented operators take the SAME rules as the
 * plain operators, per store kind: the result must fit an annotated slot
 * (`/` is always a float, so `/=` never fits an int slot; a float result of
 * `*=` `//=` `**=` or an int result into a bool slot is refused with the plain
 * store's message), `%=` takes integers only (the plain `%`'s message), the
 * dunder hint names the operator's own dunder, and every legal shape checks. */
static void
test_aug_assign_new_operators(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"aug_mul_float_into_int_local",
         "cannot assign float to 'x' of type int"},
        {"aug_div_into_int_local", "cannot assign float to 'x' of type int"},
        {"aug_mul_int_into_bool_local",
         "cannot assign int to 'x' of type bool"},
        {"aug_floordiv_float_into_int_field",
         "cannot assign float to a field of type int"},
        {"aug_pow_float_into_int_list", "cannot assign float to a list of int"},
        {"aug_div_into_int_dict",
         "cannot assign float to a dict of int values"},
        {"aug_div_into_int_array",
         "cannot store float into Array[I64] (its elements widen to int)"},
        {"aug_mod_float_operand", "cannot assign float to 'x' of type int"},
        {"aug_pow_no_dunder_hint", "or a struct target defining __pow__"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "aug_new_ops_ok"));
}

/* gitea #1087: the bitwise compounds `|= &= ^= <<= >>=` take the plain
 * operator's rule on every store kind: integers only (the plain operator's
 * message), the int result never fits a bool slot, and the `@flags` sugar
 * (`g |= Fl.B` is `g = g | Fl.B`) is IDENT-only and never a shift. */
static void
test_aug_assign_bitwise_operators(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"aug_bitor_float_operand",
         "'bitwise operator' requires integer operands, got int and float"},
        {"aug_shl_float_target",
         "'bitwise operator' requires integer operands, got float and int"},
        {"aug_bitxor_float_field",
         "'bitwise operator' requires integer operands, got float and int"},
        {"aug_bitand_float_list",
         "'bitwise operator' requires integer operands, got float and int"},
        {"aug_shr_float_shared",
         "'bitwise operator' requires integer operands, got float and int"},
        {"aug_bitor_str_target", "augmented assignment requires numbers"},
        {"aug_bitor_flags_field", "augmented assignment requires numbers"},
        {"aug_shl_flags_local", "augmented assignment requires numbers"},
        {"aug_shl_struct_local", "augmented assignment requires numbers"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* A struct target with `__add__` gets no invented bitwise dunder hint. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "aug_bitor_struct_local",
                                  "augmented assignment requires numbers",
                                  "or a struct target defining"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "aug_bit_ops_ok"));
    /* Two bools stay a bool under `&= |= ^=`, an annotated or an inferred
     * local alike. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "aug_bitor_keeps_bool_local"));
}

/* gitea #1064 S3, naming.md R109: the Set algebra's static rules. An
 * operator takes two Sets of one element type (a List operand names the
 * method that takes it), a method a Set or a List of the element type, an
 * in-place form a mutable target, and the internal `*_update` names and the
 * free form are no program's to call; a user task of the same name keeps
 * its meaning. */
static void
test_set_algebra_rules(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"set_alg_op_list_operand",
         "'|=' takes a Set on both sides, got List[int]; the method update() "
         "also takes a List"},
        {"set_alg_op_scalar_operand",
         "'|' takes a Set on both sides, got Set[int] and int (build one with "
         "a comprehension: {v for v in ...})"},
        {"set_alg_op_elem_mismatch",
         "'-' takes two Sets of one element type, got Set[int] and Set[str]"},
        {"set_alg_aug_immutable", "cannot mutate 's': it is immutable"},
        {"set_alg_method_range",
         "update() takes a Set or a List of int, got range (build one with a "
         "comprehension: [v for v in ...])"},
        {"set_alg_method_list_mismatch",
         "union() takes a Set or a List of int, got List[str]"},
        {"set_alg_internal_name",
         "Set[int] has no method 'intersection_update'"},
        {"set_alg_free_call",
         "'union' is a method; call it as <set>.union(...)"},
        {"set_alg_frozen_const", "cannot mutate the const 'BASE'"},
        {"set_alg_free_internal_name",
         "'intersection_update' is not a builtin; write the in-place "
         "operator"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "set_alg_ok"));
}

/* gitea #1064 S3, naming.md R109: the Dict merge's static rules. `|` and `|=`
 * take two Dicts of one key and value type (a List operand names update(),
 * which takes it); `&` `-` `^` are not Dict operators; update() takes a Dict
 * or a List of exactly Tuple[K, V]; an in-place form needs a mutable target;
 * `union` is no Dict method; a user task named `update` keeps its meaning. A
 * literal right operand is checked against the left side's type (#1092). */
static void
test_dict_merge_rules(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"dict_merge_op_and",
         "'&' is not defined for Dict; '|' merges two Dicts (the right side "
         "wins)"},
        {"dict_merge_aug_minus",
         "'-=' is not defined for Dict; '|=' merges two Dicts (the right side "
         "wins)"},
        {"dict_merge_op_list_operand",
         "'|' takes a Dict on both sides, got List[Tuple[str, int]]; the "
         "method update() also takes a List of (key, value) tuples"},
        {"dict_merge_op_set_operand",
         "'|=' takes a Dict on both sides, got Dict[int, int] and Set[int] "
         "(build one with a comprehension: {k: v for ...})"},
        {"dict_merge_set_dict_operand",
         "'|' takes a Set on both sides, got Set[int] and Dict[int, int]"},
        {"dict_merge_op_type_mismatch",
         "'|' takes two Dicts of one key and value type, got Dict[str, int] "
         "and Dict[str, str]"},
        {"dict_merge_literal_operand_wrong_variant",
         "value 0 of this literal is str, which is not a Shape"},
        {"dict_merge_variant_dict_operand",
         "'|' takes two Dicts of one key and value type, got Dict[str, Shape] "
         "and Dict[str, Circle]"},
        {"dict_setdefault_immutable", "cannot mutate 'c': it is immutable"},
        {"dict_setdefault_default_mismatch",
         "setdefault() default expects int, got str"},
        {"dict_setdefault_key_mismatch",
         "setdefault() key expects str, got int"},
        {"dict_setdefault_arity",
         "setdefault() takes a key and a default value"},
        {"dict_merge_method_range",
         "update() takes a Dict[int, int] or a List of Tuple[int, int], got "
         "range (build one with a comprehension: [(k, v) for ...])"},
        {"dict_merge_method_non_pairs",
         "update() takes a Dict[str, int] or a List of Tuple[str, int], got "
         "List[str]"},
        {"dict_merge_method_pair_mismatch",
         "update() takes a Dict[str, int] or a List of Tuple[str, int], got "
         "List[Tuple[str, str]]"},
        {"dict_merge_method_union", "Dict[str, int] has no method 'union'"},
        {"dict_merge_aug_immutable", "cannot mutate 'a': it is immutable"},
        {"dict_merge_frozen_const", "cannot mutate the const 'BASE'"},
        {"dict_merge_new_shares_local", "it holds immutable 'a'"},
        {"dict_merge_new_shares_param", "it holds immutable parameter 'a'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "dict_merge_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "dict_merge_literal_operand_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "dict_setdefault_ok"));
}

/* `//` and `**` dispatch __floordiv__/__pow__ (X2 census DG2): the two
 * operators reach the same default arm as + - *, so each was one table
 * row — the census's cheapest gap. Per-operator lookup only (the
 * re-aimed error_operator_dunder_floordiv case pins the negative). */
static void
test_operator_dunder_floordiv_pow(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "operator_dunder_floordiv_pow_ok"));
}

/* min/max over STRINGS (X2 census DG3a): all-str calls type as str and
 * order byte-lexicographically — the one velo_lang_str_cmp the VM's `<`
 * runs. A str/number mix rejects (same ambiguity as mixed numerics),
 * and an __lt__-ordered STRUCT stays rejected (DG3b's recorded design
 * step: the VM native cannot call back into a user method). */
static void
test_minmax_over_strings(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "minmax_str_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "minmax_str_number_mix_rejected",
                          "mix of str and numbers has no ordering"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "minmax_ordered_struct_still_rejected",
                          "min() cannot take P"));
}

/* DN3's TWO new dunders, and their refusals. The positives live in the codegen
 * suite (they must LOWER and agree); these are the arms that must stay shut,
 * and each says something different:
 *   - a struct with no __neg__ / __setitem__ is told which one to define;
 *   - an `@extern` struct is told NOTHING, because it cannot have methods;
 *   - a non-mut receiver hits the IMMUTABILITY rule first, before any dunder
 *     dispatch — __setitem__ mutates through self, so that ordering is the
 *     feature, not an accident;
 *   - `obj[i] += v` on a struct that HAS __setitem__ gets its own message,
 *     because telling that author to define one would send them to write a
 *     method they already wrote. */
static void
test_dn3_dunder_refusals(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "neg_dunder_missing_names_it",
                                            "or a struct defining __neg__"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "setitem_missing_names_it",
                          "or a struct defining __setitem__"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "setitem_needs_mut_receiver",
                                            "it is immutable"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "setitem_augmented_rejected",
                                            "backs plain `=` only"));
    /* The @extern arms are ABSENCES, so they need the discrimination form:
     * the refusal must still name the type and must NOT name a dunder. BOTH
     * hints get a row — the first cut pinned only the __neg__ one, and a
     * review plant deleting __setitem__'s struct_is_extern term left the suite
     * fully green. A guard term needs its OWN pin; a sibling's does not cover
     * it (the recurring guard-table-rows-need-own-pins finding). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "neg_dunder_extern_silent",
                                  "unary '-' requires a number, got TS",
                                  "defining __"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "setitem_extern_silent",
                                  "index assignment requires a list or dict, "
                                  "got TS",
                                  "defining __"));
}

/* min/max over CHARS (DN2), the str arm's twin: chars order by code point,
 * ALL arguments must be char (a mix has no ordering), and the call types as
 * CHAR so the result renders as a character. abs must stay char-free — it is
 * unary and numeric-only in meaning, and `max_argc > 1` is the single term
 * keeping both char and str out of it, so that exclusion gets its own row
 * rather than riding the str one. */
static void
test_minmax_over_chars(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "minmax_char_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "minmax_char_number_mix_rejected",
                          "mix of char and other types has no ordering"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "abs_char_still_rejected",
                                            "abs() cannot take char"));
}

/* `%` dispatches __mod__ (X2 census DG4) — the explicit one-copy call
 * in the shared %-and-bitwise switch case (the `/` shape); the op guard
 * keeps the bitwise operators numeric-only, and the new guard-table row
 * carries its own per-direction set_priority pin (the DG2 lesson). */
static void
test_operator_dunder_mod(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "operator_dunder_mod_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "operator_dunder_mod_bitwise_never",
                          "'bitwise operator' requires integer operands"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_mod_no_set_priority",
                                            "'__mod__' dunder"));
    /* gitea #435: __neg__/__setitem__ joined the one dunder table, so the
     * table-keyed set_priority guard covers them; and the annotation-required
     * subset excludes them (unannotated stays accepted). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_neg_no_set_priority",
                                            "'__neg__' dunder"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "dunder_setitem_no_set_priority",
                                            "'__setitem__' dunder"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "dunder_neg_setitem_unannotated_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "dunder_neg_generic_needs_annotation",
                          "has no return annotation"));
}

/* gitea #430: a DECIMAL integer literal outside int64 is a compile error at
 * the literal's own position, naming the lexeme and the INT64_MIN spellings;
 * prefixed (hex/bin/oct) literals are bit patterns and stay legal. One checker,
 * so both backends reject the same programs. */
static void
test_tc_int_literal_out_of_range(void)
{
    static const char hint[] =
        " is out of range for int (64-bit); INT64_MIN is spelled "
        "-9223372036854775807 - 1 or -0x8000000000000000";
    static const struct {
        const char *name;
        const char *lexeme;
        int line;
        int col;
    } rows[] = {
        {"int_lit_over_max", "9223372036854775808", 4, 9},
        /* The sign is a separate unary minus: the diagnostic sits on the
         * DIGITS (col 10), and the decimal INT64_MIN spelling is the error
         * the hint exists for. */
        {"int_lit_neg_decimal_min", "9223372036854775808", 4, 10},
        {"int_lit_twenty_digits", "99999999999999999999", 4, 9},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char want[160];
        snprintf(want, sizeof want, "integer literal %s%s", rows[i].lexeme,
                 hint);
        velo_lang_loaded_t loaded = {0};
        velo_error_code_t rc =
            velo_case_load("typecheck", rows[i].name, &loaded, NULL);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, rows[i].name);
        velo_lang_eval_diag_t diag = {0};
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, rows[i].name);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want, diag.msg, rows[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(rows[i].line, diag.line, rows[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(rows[i].col, diag.col, rows[i].name);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
    /* A prefixed literal wider than 64 bits: no INT64_MIN hint. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_defer_wait_case("int_lit_hex_over_64_bits",
                           "integer literal 0x1FFFFFFFFFFFFFFFF does not fit "
                           "in 64 bits",
                           4));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("int_lit_max_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("int_lit_hex_bit_patterns_ok", NULL, 0));
}

/* gitea #440: a duration literal whose millisecond value overflows int64 (the
 * digit run, or `s` scaled * 1000) and a float literal that overflows double
 * are compile errors at the literal; the in-range extremes (and an underflow
 * to 0) stay legal. The max accepted / min rejected pair of each unit is
 * pinned by dur_float_edges_ok vs the dur_*_over rows. */
static void
test_tc_duration_float_literal_range(void)
{
    static const struct {
        const char *name;
        const char *want;
        int col;
    } rows[] = {
        {"dur_s_over", "duration literal 9223372036854776s is out of range", 9},
        {"dur_ms_over",
         "duration literal 9223372036854775808ms is out of range", 9},
        {"dur_us_over",
         "duration literal 9223372036854775808us is out of range", 9},
        {"dur_ns_over",
         "duration literal 9223372036854775808ns is out of range", 9},
        {"dur_twenty_digits",
         "duration literal 99999999999999999999ms is out of range", 9},
        {"dur_s_int64_max",
         "duration literal 9223372036854775807s is out of range", 9},
        {"float_over", "float literal 1e400 is out of range for float (64-bit)",
         9},
        {"float_point_over",
         "float literal 1.5e400 is out of range for float (64-bit)", 9},
        /* The sign is a separate unary minus: the caret sits on the digits. */
        {"float_neg_over",
         "float literal 1e400 is out of range for float (64-bit)", 10},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_lang_loaded_t loaded = {0};
        velo_error_code_t rc =
            velo_case_load("typecheck", rows[i].name, &loaded, NULL);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, rows[i].name);
        velo_lang_eval_diag_t diag = {0};
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[i].want), diag.msg);
        TEST_ASSERT_EQUAL_INT_MESSAGE(4, diag.line, rows[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(rows[i].col, diag.col, rows[i].name);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("dur_float_edges_ok", NULL, 0));
}

/* First node of @p kind under @p n (depth-first over a/b/c/items). */
static velo_ast_node_t *
tc_find_kind(velo_ast_node_t *n, velo_ast_kind_t kind)
{
    if (n == NULL) {
        return NULL;
    }
    if (n->kind == kind) {
        return n;
    }
    velo_ast_node_t *kids[3] = {n->a, n->b, n->c};
    for (size_t i = 0; i < 3; i++) {
        velo_ast_node_t *r = tc_find_kind(kids[i], kind);
        if (r != NULL) {
            return r;
        }
    }
    for (size_t i = 0; i < n->items.count; i++) {
        velo_ast_node_t *r = tc_find_kind(n->items.items[i], kind);
        if (r != NULL) {
            return r;
        }
    }
    return NULL;
}

/* gitea #440 review: a FLOAT/DURATION node whose text is not a lexeme shape
 * (only a macro can build one) is "malformed", decided by SHAPE -- never
 * "out of range". The lexer cannot produce these, so the text of a parsed
 * literal is patched to a static string (node text is borrowed). */
static void
test_tc_malformed_numeric_literal(void)
{
    static const struct {
        const char *base; /* case holding the literal to patch */
        velo_ast_kind_t kind;
        const char *text;
        const char *want;
    } rows[] = {
        {"dur_float_edges_ok", VELO_AST_DURATION, "5m",
         "duration literal 5m is malformed"},
        {"dur_float_edges_ok", VELO_AST_DURATION, "5sms",
         "duration literal 5sms is malformed"},
        {"dur_float_edges_ok", VELO_AST_DURATION, "ss5",
         "duration literal ss5 is malformed"},
        {"dur_float_edges_ok", VELO_AST_DURATION, "5mn",
         "duration literal 5mn is malformed"},
        {"dur_float_edges_ok", VELO_AST_DURATION, "", "is malformed"},
        {"float_over", VELO_AST_FLOAT, "1.2.3",
         "float literal 1.2.3 is malformed"},
        {"float_over", VELO_AST_FLOAT, "1e", "float literal 1e is malformed"},
        {"float_over", VELO_AST_FLOAT, "e-", "float literal e- is malformed"},
        {"float_over", VELO_AST_FLOAT, "+-", "float literal +- is malformed"},
        {"float_over", VELO_AST_FLOAT, "nan", "float literal nan is malformed"},
        {"float_over", VELO_AST_FLOAT, "0x1p3",
         "float literal 0x1p3 is malformed"},
        {"float_over", VELO_AST_FLOAT, "", "is malformed"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_lang_loaded_t loaded = {0};
        velo_error_code_t rc =
            velo_case_load("typecheck", rows[i].base, &loaded, NULL);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, rows[i].text);
        velo_ast_node_t *lit = tc_find_kind(loaded.merged, rows[i].kind);
        TEST_ASSERT_NOT_NULL_MESSAGE(lit, rows[i].text);
        lit->text = rows[i].text;
        lit->text_len = (uint32_t)strlen(rows[i].text);
        velo_lang_eval_diag_t diag = {0};
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, rows[i].text);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[i].want), diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
}

/* The parking iterator protocol (gitea #24, PT-S3a): a `for` over a
 * `__next__` struct is accepted, its desugar is stable across re-checks, and
 * each refusal of docs/periodic-tasks-design.md section 4.4 names its rule. */
static void
test_tc_next_iter(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "next_iter_ok"));
    assert_check_is_idempotent("typecheck", "next_iter_ok");
    struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"next_iter_else_never_ends",
         "this for never ends (its __next__ returns no None), so its else "
         "clause could never run"},
        {"next_iter_immutable_name",
         "cannot mutate 'it': it is immutable (declare it `mut`)"},
        {"next_iter_immutable_element",
         "cannot mutate 'xs': it is immutable (declare it `mut`)"},
        {"next_iter_rebind_name",
         "cannot rebind 'it' inside the for that advances it; loop over "
         "another name"},
        {"next_iter_fallible",
         "__next__ cannot fail: return T or T | None and handle the error "
         "inside, or yield a sum"},
        {"next_iter_returns_none",
         "__next__ must return an element: `-> T` never ends, `-> T | None` "
         "ends on None"},
        {"next_iter_comprehension",
         "a comprehension cannot iterate 'Ones': its __next__ may park; "
         "write a for loop"},
        {"next_iter_generator",
         "a generator body cannot suspend (recv via 'Feed.__next__')"},
        {"next_iter_defer",
         "a defer body cannot wait (recv via 'Feed.__next__')"},
        {"next_iter_loop_var_write",
         "cannot change the loop variable 'o' inside the loop"},
        {"next_iter_not_mut_self",
         "__next__ takes only 'mut self': it advances its receiver"},
        {"next_iter_extra_param",
         "__next__ takes only 'mut self': it advances its receiver"},
        {"next_iter_unannotated",
         "__next__ must declare its return type: `-> T` never ends, "
         "`-> T | None` ends on None"},
        {"next_iter_with_iter",
         "a struct cannot define both __iter__ and __next__"},
        {"next_iter_elem_admits_none",
         "'Box.__next__' yields int | None, which admits None, so a None "
         "cannot also end the loop; wrap the element in a struct"},
        {"next_iter_shadowed_name",
         "the loop variable 'o' hides the iterator the loop advances; name "
         "it differently"},
        {"next_iter_parallel", "a parallel for needs a sized iterable"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[r].name, rows[r].want),
            rows[r].name);
    }
    /* The body is checked as the `for`, then re-checked as its `while`: its
     * notes are given once. */
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "next_iter_note_once", &diags, NULL));
    size_t notes = 0;
    for (size_t i = 0; i < diags.count; i++) {
        notes += diags.items[i].severity == VELO_LANG_SEVERITY_NOTE &&
                 strstr(diags.items[i].msg, "comparison is discarded") != NULL;
    }
    TEST_ASSERT_EQUAL_size_t(1, notes);
    velo_lang_diag_list_destroy(&diags);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_chained_comparison);
    RUN_TEST(test_tc_in_operator);
    RUN_TEST(test_tc_operators_ok);
    RUN_TEST(test_tc_error_bitwise_needs_int);
    RUN_TEST(test_tc_conv_literal_raw_nul);
    RUN_TEST(test_tc_hash);
    RUN_TEST(test_truediv_requires_the_dunder);
    RUN_TEST(test_aug_assign_dispatches_dunder);
    RUN_TEST(test_aug_assign_dunder_bad_return);
    RUN_TEST(test_aug_assign_no_dunder_keeps_hinted_rejection);
    RUN_TEST(test_aug_assign_field_target_keeps_numeric_rule);
    RUN_TEST(test_aug_assign_new_operators);
    RUN_TEST(test_aug_assign_bitwise_operators);
    RUN_TEST(test_set_algebra_rules);
    RUN_TEST(test_dict_merge_rules);
    RUN_TEST(test_operator_dunder_floordiv_pow);
    RUN_TEST(test_minmax_over_strings);
    RUN_TEST(test_minmax_over_chars);
    RUN_TEST(test_dn3_dunder_refusals);
    RUN_TEST(test_operator_dunder_mod);
    RUN_TEST(test_tc_int_literal_out_of_range);
    RUN_TEST(test_tc_duration_float_literal_range);
    RUN_TEST(test_tc_malformed_numeric_literal);
    RUN_TEST(test_tc_next_iter);
    return UNITY_END();
}
