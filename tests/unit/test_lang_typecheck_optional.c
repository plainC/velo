/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_optional.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the optional type `T | None` (docs/optional-design.md).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/optional.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/loader.h" /* velo_lang_loaded_free */
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A case that must fail to PARSE, with @p want in the message. */
static void
parse_fails(const char *name, const char *want)
{
    char *src = velo_case("typecheck", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want), diag.error_msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* A struct, sum or protocol is already nullable: `P | None` is `P`. */
void
test_tc_optional_reference_identity(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_reference_identity_ok"));
}

/* A scalar payload is admitted; a None test or a store proves it. */
void
test_tc_optional_scalar_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_scalar_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_defer_tests_itself_ok"));
    /* str() of a `List | None` is the text print writes (gitea #1303). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_str_conv_container_ok"));
}

/* Every other payload is refused by name until it lowers. */
void
test_tc_optional_payloads_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "optional_chan_param_rejected",
                          "`Chan[int] | None` is not supported yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "optional_hetero_tuple_rejected",
                          "positions must all have one type"));
}

/* A pointer payload (str, bytes, a container, a uniform tuple) is
 * admitted, and an empty literal takes its element type through it. */
void
test_tc_optional_niche_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_niche_ok"));
}

/* A comprehension filter that proves `v is not None` narrows `v` in the
 * element; one that does not leaves it optional. */
void
test_tc_optional_comprehension_filter(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "comprehension_filter_narrows_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "comprehension_filter_does_not_prove_rejected",
            "arithmetic requires numbers, got int | None and int"));
}

/* One spelling: `Optional[T]`, `Nullable[T]` (and its retired module) and
 * `None | T` name `T | None`; an error set
 * and a sum declaration never name None. */
void
test_tc_optional_spelling(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "optional_spelled_optional_rejected",
                          "velo spells an optional `T | None`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "optional_spelled_nullable_rejected",
                          "not `Nullable[T]`"));
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_case_load("typecheck",
                                         "optional_nullable_import_rejected",
                                         &loaded, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "there is no `nullable` module: velo spells an "
                         "optional `T | None`"),
        diag.msg);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "optional_errset_none_rejected",
                                            "an error set cannot name None"));
    parse_fails("optional_none_first_rejected", "not `None | T`");
    parse_fails("optional_sum_variant_rejected", "`None` is not a sum variant");
    parse_fails("optional_sum_alias_rejected", "`None` is not a sum variant");
}

/* The macro `ast` module sees `| None` (`Type.nullable`) both ways. */
void
test_tc_optional_macro_nullable(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "optional_macro_reflects_nullable",
                           "`File | None` is not supported yet"));
}

/* An unproved read is no T: each use names the type, the hint where one
 * applies, and a loop that stores None un-proves its head. */
void
test_tc_optional_unproved_reads(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_unproved_arith_rejected",
         "'x' is an optional here: test `x is not None` first"},
        {"optional_and_proof_scoped", "got int | None and int"},
        {"optional_cond_arm_proof_scoped", "got int | None and int"},
        {"optional_no_else_join_unproves", "got int | None and int"},
        {"optional_wrong_polarity_rejected", "got int | None and int"},
        {"optional_or_true_edge_rejected", "got int | None and int"},
        {"optional_defer_site_proof_rejected", "got int | None and int"},
        {"optional_unproved_to_plain_rejected",
         "cannot assign int | None to 'y' of type int"},
        {"optional_truthiness_rejected", "(e.g. x is not None)"},
        {"optional_loop_unproves", "got int | None and int"},
        {"optional_mixed_eq_rejected",
         "'==' is not defined for int | None and float"},
        {"str_container_errunion_rejected",
         "str() cannot take List[int ! ValueError]"},
        {"optional_container_eq_rejected",
         "compares `List[int] | None` only with None for now"},
        {"optional_none_call_eq_rejected",
         "with a value that is always None; write `is None`"},
        {"optional_niche_len_rejected",
         "len() cannot take str | None; 's' is an optional here"},
        {"optional_niche_concat_rejected",
         "'+' cannot mix str | None and str; 's' is an optional here"},
        {"optional_niche_index_rejected",
         "got List[int] | None; 'xs' is an optional here"},
        {"optional_niche_method_rejected",
         "got List[int] | None; 'xs' is an optional here"},
        {"optional_niche_unpack_rejected",
         "got Tuple[int, int] | None; an optional must be"},
        {"optional_niche_iter_rejected",
         "got List[int] | None; an optional must be"},
        {"optional_augassign_rejected",
         "the target is an optional: test it, then write `x = x + "},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* Every position an optional does not lower in yet is refused by name. */
void
test_tc_optional_positions_refused(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_func_value_rejected",
         "a function value whose signature holds `int | None`"},
        {"optional_main_rejected", "a 'int | None' result cannot escape"},
        {"optional_lambda_capture_rejected",
         "a lambda cannot capture 'x' (int | None) yet"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* OS-3: a struct field takes an optional; a test of a field proves
 * nothing, a sub-pattern on one only captures, and each derive takes the
 * payloads it can render, compare or encode. gitea #1399: a conditional
 * whose arm stays `T | None` gives the statement form's hint, and a capture
 * owns only a fresh subject, at the top level
 * (tests/lang_cases/typecheck/optional_fields.velo). */
void
test_tc_optional_fields(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_field_unproved_rejected",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_param_not_narrowed",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`, or test "
         "it on a fresh immutable local"},
        {"optional_field_self_not_narrowed",
         "returning int | None from a task declared to return int"},
        {"optional_field_view_not_narrowed",
         "field 'a' is an optional: bind it (`v = q.a`) and test `v`"},
        {"optional_field_rebind_unproves",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_loop_rebind_unproves",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_yield_unproves",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_yield_member_unproves",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_defer_unproved",
         "field 'a' is an optional: bind it (`v = p.a`) and test `v`"},
        {"optional_field_pattern_rejected",
         "a pattern on `List[int] | None` is a literal or None outside an "
         "error arm"},
        {"optional_field_derive_str_enum_rejected",
         "field 'c' of type Color | None cannot be rendered"},
        {"optional_field_derive_eq_container_rejected",
         "field 'xs' of type List[int] | None has no equality"},
        {"optional_field_derive_json_char_rejected",
         "field 'c' of type char has no JSON form"},
        {"optional_field_conditional_param_rejected",
         "the 'then' arm is int | None; field 'a' is an optional: bind it "
         "(`v = p.a`) and test `v`, or test it on a fresh immutable local"},
        {"optional_field_capture_name_subject_rejected",
         "the 'then' arm is int | None; field 'a' is an optional: bind it "
         "(`v = q.a`) and test `v`"},
        {"optional_field_capture_nested_rejected",
         "the 'then' arm is int | None; field 'a' is an optional: bind it "
         "(`v = q.a`) and test `v`"},
        {"optional_field_conditional_call_arm_rejected",
         "a conditional expression's arms have incompatible types: 'then' is "
         "int | None, 'else' is int"},
        {"optional_field_capture_alias_rejected",
         "cannot mutate 'm': it shares match capture 'e' (line 13); bind a "
         "`.copy()`"},
        {"optional_field_capture_mut_arg_rejected",
         "cannot pass 'e' to `mut` parameter 'p' of 'bump': 'e' is a match "
         "capture (line 17); pass a `.copy()`"},
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_field_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_field_path_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_field_capture_propagated_ok"));
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* OS-3c: a generic `T | None` bound to a payload no optional takes is
 * refused where it is bound (tests/lang_cases/typecheck/optional_generic.velo).
 */
void
test_tc_optional_generic_bindings(void)
{
    static const struct {
        const char *name;
        const char *want;
        uint32_t line; /* the binding's line, never the generic's own */
    } rows[] = {
        {"optional_generic_bind_none_rejected",
         "generic task 'pick' cannot be instantiated with 'T' = None (its "
         "`T | None`): `None | None` is not a type",
         10},
        {"optional_generic_bind_chan_rejected",
         "with 'T' = Chan[int] (its `T | None`): `Chan[int] | None` is not "
         "supported yet",
         11},
        {"optional_generic_struct_ctor_rejected",
         "generic struct 'Slot' cannot be instantiated with 'T' = Chan[int] "
         "(its field 'v')",
         9},
        {"optional_generic_struct_annotation_rejected",
         "generic struct 'Slot' cannot be instantiated with 'T' = Chan[int] "
         "(its field 'v')",
         10},
        {"optional_errunion_main_rejected",
         "a 'int | None' result cannot escape the top-level task", 6},
        {"optional_generic_var_in_struct_arg_rejected",
         "`Box[T | None]` is not supported yet", 8},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_diags("typecheck", rows[i].name, &diags, NULL),
            rows[i].name);
        TEST_ASSERT_TRUE_MESSAGE(diags.count >= 1, rows[i].name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(rows[i].line, diags.items[0].line,
                                         rows[i].name);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* OS-4a: a List element, a Dict value and a tuple position take an
 * optional (a `str | None` and an int-like one a Set element and Dict key
 * too, 3h), `d.get(k)`
 * answers one, and every position that still does not
 * take one is refused by name
 * (tests/lang_cases/typecheck/optional_containers.velo). */
void
test_tc_optional_containers(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_float_dict_key_rejected",
         "a dict key must be int, str, bytes, bool, enum, char, a tuple of "
         "them, `T | None` over one of them, or a struct with __eq__ and "
         "__hash__, not float | None"},
        {"optional_float_key_rejected",
         "a set element must be int, str, bytes, bool, enum, char, a tuple "
         "of them, `T | None` over one of them, or a struct with __eq__ and "
         "__hash__, not float | None"},
        {"optional_tuple_container_rejected",
         "`Tuple[List[int | None], int]` is not supported yet"},
        {"optional_element_unproved_rejected",
         "got int | None and int; an optional must be tested"},
        {"optional_get_unproved_rejected",
         "'v' is an optional here: test `v is not None` first"},
        {"optional_get_payload_rejected",
         "get() without a default answers an optional: `Chan[int] | None` "
         "is not supported yet"},
        {"optional_get_arity_rejected",
         "get() takes a dict, a key, and an optional default value"},
        {"optional_list_eq_rejected",
         "'==' is not defined for List[List[int] | None] and "
         "List[List[int] | None]"},
        {"optional_list_in_rejected",
         "'in' on a list of List[int] | None is not supported yet"},
        {"optional_list_sum_rejected",
         "sum() adds int or float elements, got int | None: a None element "
         "has no sum; filter the Nones out first"},
        {"optional_list_join_rejected",
         "join() joins a List[str], got List[str | None]: a None element has "
         "no text; filter the Nones out first"},
        {"optional_in_literal_inferred_task_rejected",
         "the elements of this literal have no common type"},
        {"optional_in_literal_inferred_method_rejected",
         "the elements of this literal have no common type"},
        {"optional_in_chain_rejected",
         "'in' tests a bool against this List[bool], but the left operand is "
         "List[bool]"},
        {"optional_in_literal_generic_task_rejected",
         "the elements of this literal have no common type"},
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_containers_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_str_keys_ok"));
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* OS-4b: a channel element and a request channel's reply take an
 * optional; a recv delivers one to test, and what no channel carries stays
 * refused (tests/lang_cases/typecheck/optional_channels.velo). */
void
test_tc_optional_channels(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_chan_recv_unproved_rejected",
         "'v' is an optional here: test `v is not None` first"},
        {"optional_chan_send_payload_rejected",
         "cannot send str on a channel of int | None"},
        {"optional_chan_set_elem_rejected",
         "a set element must be int, str, bytes, bool, enum, char, a tuple "
         "of them, `T | None` over one of them, or a struct with __eq__ and "
         "__hash__, not float | None"},
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_channels_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "optional_chan_enum_char_ok"));
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* OS-5: a match over an optional -- what each arm binds, `case None:`
 * beside a complete payload set is total, and what stays refused
 * (tests/lang_cases/typecheck/optional_match.velo). */
void
test_tc_optional_match(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"optional_match_missing_none_rejected",
         "task 'name' can reach the end of its body without returning"},
        {"optional_match_capture_unproved_rejected",
         "'n' is an optional here: test `n is not None` first"},
        {"optional_match_guarded_none_rejected",
         "'n' is an optional here: test `n is not None` first"},
        {"optional_match_guard_narrowing_ends_with_arm_rejected",
         "field 'n' is an optional"},
        /* the advice follows the subject's root: an immutable name,
         * a `mut` name, a call at any depth, an owned capture */
        {"match_capture_mutation_rejected",
         "cannot mutate match capture 'e': bind a copy (`mut c = "
         "e.copy()`)"},
        {"match_capture_mut_subject_rejected",
         "cannot mutate match capture 'e': bind a copy (`mut c = "
         "e.copy()`); or mutate the `mut` subject"},
        {"match_capture_sum_variant_mut_subject_rejected",
         "cannot mutate match capture 'a': bind a copy (`mut c = "
         "a.copy()`); or assign a rebuilt variant to the `mut` subject"},
        {"match_capture_owned_mutation_rejected",
         "cannot call `mut self` method 'bump' on match capture 'r': bind a "
         "copy (`mut c = r.copy()`); or bind the call to a `mut` local "
         "first"},
        {"match_capture_nested_call_rejected",
         "cannot mutate match capture 'inner': bind a copy (`mut c = "
         "inner.copy()`); or bind the call to a `mut` local first"},
        {"match_capture_of_capture_rejected",
         "cannot mutate match capture 'p': bind a copy (`mut c = "
         "p.copy()`)"},
        /* the copy leads, so the length cap cuts only the optional tail */
        {"match_capture_long_names_rejected",
         "cannot call `mut self` method 'incrementing_the_counter' on match "
         "capture 'record_from_db': bind a copy (`mut c = "
         "record_from_db.copy()`)"},
        {"match_capture_rebinds_mut_local_view_rejected",
         "cannot mutate 'x': it shares immutable parameter 'b'"},
        {"match_capture_rebinds_mut_local_guard_rejected",
         "field 'n' is an optional: bind it (`v = e.n`) and test `v`"},
        {"optional_match_guard_view_capture_rejected",
         "field 'n' is an optional: bind it (`v = e.n`) and test `v`"},
        {"optional_match_or_none_rejected",
         "`None` cannot be one alternative of an or-pattern over "
         "`Tuple[int, int] | None`"},
        {"optional_match_payload_kind_rejected",
         "a sequence pattern matches a list or tuple, not int"},
        {"optional_match_errunion_ok_rejected",
         "a pattern on the `int | None` ok value of `int | None ! Bad` is a "
         "literal or None after every error's arm"},
        {"optional_match_or_none_infer_rejected",
         "cannot infer a single static return type for task 'f'"},
        {"optional_value_error_arm_rejected",
         "a pattern on `int | None` is a literal or None outside an error "
         "arm"},
        {"optional_value_or_alt_rejected",
         "a pattern on `int | None` is a literal or None outside an error "
         "arm and an or-pattern"},
        {"optional_value_tuple_or_alt_rejected",
         "a pattern on `int | None` is a literal or None outside an error "
         "arm and an or-pattern"},
        {"optional_value_kind_rejected",
         "a str literal pattern can never match a `int | None` value"},
        {"optional_value_container_payload_rejected",
         "a pattern on `List[int] | None` is a literal or None outside"},
    };
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "optional_match_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_match_guard_narrows_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "optional_match_guard_owned_capture_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "match_capture_rebinds_mut_local_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "match_capture_rebinds_mut_local_view_ok"));
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_optional_match);
    RUN_TEST(test_tc_optional_containers);
    RUN_TEST(test_tc_optional_channels);
    RUN_TEST(test_tc_optional_fields);
    RUN_TEST(test_tc_optional_generic_bindings);
    RUN_TEST(test_tc_optional_reference_identity);
    RUN_TEST(test_tc_optional_scalar_ok);
    RUN_TEST(test_tc_optional_unproved_reads);
    RUN_TEST(test_tc_optional_positions_refused);
    RUN_TEST(test_tc_optional_payloads_refused);
    RUN_TEST(test_tc_optional_niche_ok);
    RUN_TEST(test_tc_optional_comprehension_filter);
    RUN_TEST(test_tc_optional_spelling);
    RUN_TEST(test_tc_optional_macro_nullable);
    return UNITY_END();
}
