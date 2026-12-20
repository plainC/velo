/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_pysmall.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * the small Python-compatibility operators and statements (gitea #1272 and
 * kin).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/pysmall.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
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

/* Float `%` (and `%=`) type as float; an int slot cannot take it. */
void
test_tc_float_mod(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "float_mod_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "float_mod_int_slot_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "float_mod_str_rejected",
                                            "'%' requires numbers"));
}

/* An enum value's `.name` / `.value` are read-only, and a method of the same
 * name wins; a @flags enum does not order (gitea #1277). */
void
test_tc_enum_name_value(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_name_assign_rejected",
                                            "cannot assign to '.name'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_value_augassign_rejected",
                                            "cannot assign to '.value'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_name_method_wins",
                                            "field access requires a struct"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_value_member_wins",
                                            "field access requires a struct"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_flags_order_rejected",
                                            "ordering comparison requires"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "enum_flags_sorted_rejected",
                          "sorted() cannot order a List[Perm]"));
}

/* `@property` (gitea #1277): only on a struct method taking only self, no
 * field of the same name, read without a call, never assigned; and
 * `@staticmethod`: called on the type, on no generic struct, not a property.
 */
void
test_tc_property(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"property_field_clash_rejected", "is both a field and a '@property'"},
        {"property_param_rejected",
         "'@property' method 'area' takes only self"},
        {"property_call_rejected", "read it without a call"},
        {"property_assign_rejected", "a '@property' is read-only"},
        {"property_on_task_rejected",
         "it belongs above the struct method it decorates"},
        {"staticmethod_instance_call_rejected",
         "is a '@staticmethod' of 'P': call it on the type"},
        {"staticmethod_generic_rejected", "of generic struct 'P' is not"},
        {"staticmethod_property_rejected",
         "cannot be both '@property' and '@staticmethod'"},
        {"staticmethod_on_task_rejected",
         "it belongs above the struct method it decorates"},
        {"staticmethod_name_clash_rejected",
         "is both a '@staticmethod' and another member of 'P'"},
        {"staticmethod_arg_named_as_written", "of 'P.make' expects int"},
        {"staticmethod_derived_name_rejected",
         "is both a '@staticmethod' and another member of 'P'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_loaded_msg("typecheck", "staticmethod_private_call_rejected",
                           "'_floor' is private to module 'math'"));
}

/* A builtin row that takes raw state (VELO_NAT_ARG_DECLARED, zlib's) binds
 * only inside its own standard module, so a user declaration is refused even
 * with the row's own argument kinds. */
void
test_tc_declared_row_home(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "zlib_row_outside_module_rejected",
                          "the builtin 'info' is bound only inside the "
                          "standard module 'zlib'"));
}

/* A `_` struct field is private to its struct's module (gitea #2123): a user
 * module reaches a standard module's private field by no door, each refused
 * by the first check. */
void
test_tc_private_fields(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"priv_field_path_ctor_rejected",
         "cannot construct Path positionally here: its field '_raw'"},
        {"priv_field_session_kwctor_rejected",
         "field '_id' of Session is private to its module"},
        {"priv_field_session_read_rejected",
         "field '_id' of Session is private to its module"},
        {"priv_field_pattern_rejected",
         "field '_raw' of Path is private to its module"},
        {"priv_field_meta_rejected",
         "field '_id' of Session is private to its module"},
        {"priv_method_stdlib_rejected",
         "method '_slice' of GzipReader is private to its module"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_NAME,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
}

/* `x in range(...)` takes an int; a tuple literal reads as its elements. */
void
test_tc_in_range_tuple(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "in_range_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "in_range_float_rejected",
                          "'in range(...)' needs ints, got float"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "in_range_shadowed_rejected",
                          "a task named 'range' is declared"));
}

/* Tuples order lexicographically; the operands must be pure, the shapes alike.
 */
void
test_tc_tuple_order(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "tuple_order_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_order_call_rejected",
                                            "to a name first"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_order_arity_rejected",
                          "needs the same number of elements"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "tuple_order_too_long_rejected",
                                            "limited to 4 elements"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tuple_order_struct_elem_rejected",
                          "needs numbers, strings, chars, bytes or tuples"));
}

/* Two lists order only with one element type that orders itself; a passing
 * comparison becomes a prelude call, so a prelude-less check refuses it
 * loudly (the passing shapes are tests/lang_cases/codegen/91_list_ordering).
 */
void
test_tc_list_order_refusals(void)
{
    static const char *const elem_rows[] = {
        "list_order_mixed_elem_rejected",
        "list_order_struct_no_lt_rejected",
        "list_order_dict_elem_rejected",
        "list_order_struct_lt_other_type_rejected",
    };
    for (size_t i = 0; i < sizeof elem_rows / sizeof elem_rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", elem_rows[i],
                              "ordering comparison of lists needs one "
                              "element type that orders"));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "list_order_list_vs_tuple_rejected",
                          "two lists, two values of one enum"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "list_order_unknown_elem_rejected",
                          "two lists of unknown element type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "list_order_needs_prelude",
                                            "needs the prelude"));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "list_order_const_rejected",
                           "ordering two lists is a call into the prelude"),
        "list_order_const_rejected");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "const_call_list_cmp_lookalike",
                          "must be a compile-time constant expression ("),
        "const_call_list_cmp_lookalike");
}

/* zip, any/all and min/max over a list: what the checker refuses before
 * rewriting the call onto a prelude helper, and a prelude-less check refuses
 * loudly (the passing shapes are tests/lang_cases/codegen/94_prelude_builtins).
 */
void
test_tc_prelude_builtin_refusals(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"zip_one_list_rejected", "zip() takes two or three lists"},
        {"zip_keyword_rejected", "zip() takes no keyword arguments"},
        {"zip_non_list_rejected", "zip() argument 2 must be a list"},
        {"min_max_unknown_keyword_rejected",
         "min() got an unexpected keyword argument 'foo'"},
        {"min_max_keyword_twice_rejected",
         "max() got keyword argument 'default' twice"},
        {"min_max_key_two_args_rejected",
         "min() with key= or default= takes one list"},
        {"min_max_elem_rejected", "min() needs a list whose elements order"},
        {"min_max_key_result_rejected",
         "max()'s key must return a value that orders"},
        {"min_max_default_type_rejected",
         "min()'s default must be int, got str"},
        {"min_max_key_param_rejected", "min()'s key must take one int"},
        {"min_max_needs_prelude", "min() needs the prelude"},
        {"zip_needs_prelude", "zip() needs the prelude"},
        {"any_all_non_bool_rejected",
         "all() takes a List[bool], got List[int]"},
        {"any_all_needs_prelude", "any() needs the prelude"},
        {"any_all_arity_rejected", "any() takes one List[bool]"},
        {"dict_items_args_rejected", "items() takes no arguments"},
        {"dict_items_free_call_rejected",
         "'items' is a method; call it as <dict>.items(...)"},
        {"dict_keys_free_call_rejected",
         "'keys' is a method; call it as <dict>.keys(...)"},
        {"dict_values_free_call_rejected",
         "'values' is a method; call it as <dict>.values(...)"},
        {"dict_get_free_call_rejected",
         "'get' is a method; call it as <dict>.get(...)"},
        {"dict_get_one_free_call_rejected",
         "'get' is a method; call it as <dict>.get(...)"},
        {"generic_dict_key_float_rejected", "a dict key must be int, str"},
        {"generic_dict_key_unhashable_rejected",
         "needs both __eq__ and __hash__"},
        {"dict_items_needs_prelude", "items() needs the prelude"},
        {"dict_items_on_list_rejected", "has no method 'items'"},
        {"partition_empty_separator_rejected",
         "partition()'s separator must not be empty"},
        {"partition_non_str_rejected", "partition() takes a str separator"},
        {"partition_arity_rejected", "rpartition() takes one str separator"},
        {"affix_tuple_non_str_rejected",
         "startswith() takes a str or a tuple of str, got Tuple[str, int]"},
        {"affix_int_rejected", "endswith() cannot take int"},
        {"partition_needs_prelude", "partition() needs the prelude"},
        {"affix_tuple_needs_prelude", "startswith() needs the prelude"},
        {"sort_key_non_orderable_rejected",
         "sort()'s key must return a value that orders"},
        {"sort_key_needs_prelude", "sort() needs the prelude"},
        {"sort_key_immutable_rejected", "it is immutable"},
        {"sort_key_reverse_int_rejected", "sort()'s reverse must be a bool"},
        {"sorted_non_orderable_rejected",
         "sorted() cannot order a List[Dict[int, int]]"},
        {"sorted_set_rejected", "sorted() requires a list, got Set[int]"},
        {"sorted_positional_reverse_rejected",
         "sorted() takes only the keyword arguments key= and reverse="},
        {"sorted_no_list_rejected", "sorted() takes a list, then only"},
        {"sorted_reverse_int_rejected", "sorted()'s reverse must be a bool"},
        {"sorted_key_param_rejected", "method call requires a struct"},
        {"sorted_needs_prelude", "sorted() needs the prelude"},
        /* the refused call's result holds an untyped tuple position, which
         * print's handle check read through a NULL */
        {"generic_tuple_yield_bad_arg_printed",
         "argument 'a' of 'z' expects List[A], got int"},
        /* an empty literal binds nothing: refused at the generic call, so no
         * later check sees an untyped tuple position */
        {"min_max_untyped_tuple_elem_rejected",
         "cannot infer type parameter 'A' of 'zl'"},
        {"min_max_key_untyped_tuple_rejected",
         "cannot infer type parameter 'A' of 'zt'"},
        {"untyped_tuple_str_rejected",
         "cannot infer type parameter 'A' of 'zl'"},
        {"untyped_tuple_order_rejected",
         "cannot infer type parameter 'A' of 'zt'"},
        {"untyped_tuple_dict_update_rejected",
         "cannot infer type parameter 'A' of 'zl'"},
        {"generic_empty_literal_arg_rejected",
         "cannot infer type parameter 'A' of 'zt'"},
        {"generic_variadic_unbound_rejected",
         "cannot infer type parameter 'T' of 'f'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
}

/* A walrus is refused wherever hoisting it would change what runs. */
void
test_tc_walrus_refusals(void)
{
    parse_fails("walrus_after_call_rejected",
                "something earlier in this statement");
    parse_fails("walrus_and_rhs_rejected", "the right of `and` / `or`");
    parse_fails("walrus_ternary_arm_rejected", "an `else` arm");
    parse_fails("walrus_lambda_rejected", "a lambda body");
    parse_fails("walrus_comprehension_rejected", "a comprehension");
    parse_fails("walrus_chain_rejected", "a comparison chain's later operand");
    parse_fails("walrus_elif_rejected", "an `elif` condition");
    parse_fails("walrus_while_else_rejected", "takes no `else:`");
    parse_fails("walrus_fstring_rejected", "inside an f-string hole");
    parse_fails("walrus_default_rejected", "can only bind inside a statement");
    parse_fails("walrus_then_arm_rejected", "the `then` arm of a conditional");
    parse_fails("walrus_guard_rejected", "a `case` guard");
    parse_fails("walrus_dunder_rejected",
                "something earlier in this statement");
    parse_fails("walrus_fstring_order_rejected",
                "something earlier in this statement");
    parse_fails("walrus_read_before_rejected", "is read earlier");
    parse_fails("walrus_store_target_rejected", "in an assignment target");
    parse_fails("walrus_store_target_value_reads_rejected",
                "in an assignment target");
    parse_fails("walrus_store_target_value_walrus_rejected",
                "in an assignment target");
    parse_fails("walrus_chain_target_rejected", "in an assignment target");
    parse_fails("walrus_unpack_target_rejected", "in an assignment target");
}

/* A parameter before a bare `/` takes no keyword. */
void
test_tc_positional_only(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "positional_only_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "positional_only_keyword_rejected",
                                            "is positional-only"));
}

/* Positional-only parameters: the tail-call pass leaves a keyword call for
 * the binder, a keyword named like one goes to `**kwargs`, defaults omit,
 * and a misplaced `/` is a parse error. */
void
test_tc_positional_only_more(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "posonly_tail_keyword_rejected",
                                            "is positional-only"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "posonly_kwargs_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "posonly_default_ok"));
    parse_fails("posonly_slash_first_rejected", "a bare '/' must follow");
    parse_fails("posonly_slash_twice_rejected", "a bare '/' must follow");
    parse_fails("posonly_slash_after_star_rejected", "a bare '/' must follow");
    parse_fails("posonly_slash_after_varargs_rejected", "cannot follow");
    parse_fails("spread_dstar_rejected", "dropped by design");
}

/* print's keywords: sep and end are str, each once, after the values. */
void
test_tc_print_keywords(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "print_kw_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "print_sep_int_rejected",
                                            "print(sep=) requires a str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "print_kw_twice_rejected",
                                            "'end' keyword twice"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "print_positional_after_kw_rejected",
                          "argument after a keyword"));
}

/* divmod takes two numbers; a prelude-less check refuses it loudly (the
 * passing shapes are tests/lang_cases/codegen/94_prelude_builtins). */
void
test_tc_divmod(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "divmod_needs_prelude",
                                            "divmod() needs the prelude"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "divmod_shadow_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "divmod_str_rejected",
                                            "takes two numbers"));
}

/* round(x, nd): a float and an int digit count, a float. */
void
test_tc_round_nd(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "round_nd_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "round_nd_int_rejected",
                                            "round(x, nd) takes a float x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "round_nd_float_digits_rejected",
                                            "takes an int digit count"));
}

/* int(s, base): a str and an int base, always `int ! ValueError`. */
void
test_tc_int_base(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "int_base_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "int_base_int_rejected",
                                            "int(s, base) takes a str"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "int_base_float_rejected",
                                            "takes an int base"));
}

/* hex / oct / bin take an int only; `#` needs a radix type. */
void
test_tc_radix(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "radix_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "radix_float_rejected",
                                            "hex() takes an int, got float"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "radix_bytes_rejected",
                                            "a bytes uses <bytes>.hex()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "radix_flag_on_str_rejected",
                                            "the '#' flag needs type"));
}

/* A wrong arity, and a forward-inferred float, name hex() in the error. */
void
test_tc_radix_errors(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "radix_arity_rejected",
                                            "oct() takes exactly one int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "radix_forward_float_rejected",
                                            "hex() takes an int, got float"));
}

/* A macro's `Param.positional_only` reifies, round-trips and is a prefix. */
void
test_tc_macro_positional_only(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_posonly_reify",
                                             "positional-only"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_posonly_roundtrip",
                                             "positional-only"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_posonly_two", "'a'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_posonly_not_prefix",
                                             "positional_only=True"));
}

/* input(): a str prompt, at most one; a user task of the name wins. */
void
test_tc_input(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "input_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "input_user_task_wins"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "input_int_prompt_rejected",
                          "input() takes a str prompt, got int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "input_user_stdin_print_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "input_keyword_rejected",
                                            "input() takes at most one"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "input_two_args_rejected",
                                            "input() takes at most one"));
}

/* assert: a bool condition, a walrus-free message of any printable type. */
void
test_tc_assert(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "assert_any_message_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "assert_int_condition_rejected",
                          "an `assert` condition must be a bool"));
    char *src = velo_case("typecheck", "assert_walrus_message_rejected");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "an `assert` message"),
                                 diag.error_msg);
    velo_token_list_destroy(&toks);
    free(src);
}

/* exit(code=0): an int code, at most one. */
void
test_tc_exit(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "exit_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "exit_str_rejected",
                                            "exit() cannot take str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "exit_two_args_rejected",
                          "exit() takes 0..1 argument(s), got 2"));
}

/* A call's `*t` spreads a pure tuple; the rest is refused. */
void
test_tc_call_spread(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "spread_list_rejected",
                                            "`*` at a call spreads a tuple"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "spread_call_rejected",
                                            "bind the value to a name first"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "spread_arity_rejected",
                                            "too many positional arguments"));
    parse_fails("spread_outside_call_rejected", "expected");
}

/* Unary `+` takes a number; `is` takes only None on the right. */
void
test_tc_unary_plus_and_is(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "unary_plus_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unary_plus_str_rejected",
                          "unary '+' requires a number, got str"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "is_none_ok"));
    parse_fails("is_non_none_rejected", "'is' compares only with None");
}

/* Every comparison chains (Python); a link is checked like a lone
 * comparison, so its operand types must fit it. */
void
test_tc_chains(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chain_mixed_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chain_is_none_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chain_link_type_rejected",
                          "'==' is not defined for List[int] and bool"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "chain_shared_in_rejected",
                                            "inside a comparison chain"));
    parse_fails("walrus_chain_eq_rejected",
                "a comparison chain's later operand");
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chain_range_rejected",
                          "'in range(...)' in a comparison chain must be its "
                          "last comparison"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chain_range_step_rejected",
                          "takes only range(hi) or range(lo, hi), step 1"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chain_range_tail_float_rejected",
                          "'in range(...)' needs ints, got float"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "chain_range_tail_shadowed_rejected",
                          "a task named 'range' is declared"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chain_range_tail_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chain_middle_tuple_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "chain_middle_tuple_call_rejected",
                                            "got Tuple[int, int]"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chain_last_tuple_ok"));
}

/* `&` `|` `^` of two bools is a bool; with an int, the int. */
void
test_tc_bool_bitops(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "bool_bitops_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "bool_int_bitop_is_int",
                                            "cannot assign int"));
}

/* A comprehension's tuple targets (the parser's desugar) hold the element
 * to their count (gitea #1268). */
void
test_tc_comp_tuple_targets(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "comp_tuple_target_arity_rejected",
                          "cannot destructure Tuple[int, int, int] into 2 "
                          "comprehension targets"));
}

/* A destructuring or chained store into an invariant-carrying struct's
 * field is refused when another of its stores may re-point the owner, a
 * tuple longer than the targets is refused, and a destructured member keeps
 * what its literal held (gitea #1269). */
void
test_tc_unpack_stores(void)
{
    static const char *const moved[] = {
        "unpack_invariant_owner_rebound_rejected",
        "unpack_invariant_index_moved_rejected",
        "unpack_invariant_element_replaced_rejected",
    };
    for (size_t i = 0; i < sizeof moved / sizeof moved[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", moved[i],
                              "another store of this assignment may change "
                              "which value the field belongs to"),
            moved[i]);
    }
    static const char *const calls[] = {
        "unpack_invariant_dunder_store_rejected",
        "unpack_invariant_dunder_read_rejected",
    };
    for (size_t i = 0; i < sizeof calls / sizeof calls[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", calls[i],
                              "a later part of this assignment calls code"),
            calls[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_too_many_rejected",
                          "cannot unpack Tuple[int, int, int] into 2 targets "
                          "(too many values)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_too_many_named_rejected",
                          "cannot unpack Tuple[int, str, int] into 2 targets "
                          "(too many values)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_struct_fields_rejected",
                          "cannot unpack P3 into 2 targets (it has 3 "
                          "fields)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_member_holds_frozen_rejected",
                          "it holds immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_nested_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_name_shares_frozen_rejected",
                          "it shares immutable 't'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_after_store_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_deep_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_cond_member_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_index_member_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_star_last_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_star_rest_holds_frozen_rejected",
                          "it holds immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_star_nested_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_cond_nested_shares_frozen_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_cond_interior_frozen_rejected",
                          "it holds immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_cond_star_empty_arm_rejected",
                          "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unpack_cond_short_arm_rejected",
                                            "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_cond_short_arm_store_rejected",
                          "it holds immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unpack_star_long_literal_rejected",
                                            "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unpack_cond_star_nested_rejected",
                                            "it shares immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_nested_member_cond_deep_rejected",
                          "immutable 'zs'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_loop_paren_list_rejected",
                          "cannot destructure List[int] into 2 loop "
                          "variables"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_star_tuple_rejected",
                          "a starred target unpacks a List, got "
                          "Tuple[int, str, int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_star_str_rejected",
                          "a starred target unpacks a List, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_star_dict_rejected",
                          "cannot unpack Dict[str, int]: name what to "
                          "unpack, its .keys() or .items()"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_too_many_read_ahead_rejected",
                          "cannot unpack Tuple[int, int, int] into 2 "
                          "targets"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_star_set_rejected",
                          "cannot unpack Set[int]: a Set has no order"));
    /* gitea #1432: a Dict or Set right side, and a struct without
     * __len__. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_dict_rejected",
                          "cannot unpack Dict[int, int]: name what to "
                          "unpack, its .keys() or .items()"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unpack_dict_nested_rejected",
                                            "cannot unpack Dict[int, int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_set_rejected",
                          "cannot unpack Set[int]: a Set has no order to "
                          "unpack; build a List in the order you need"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unpack_struct_no_len_rejected",
                          "cannot unpack P: a struct is unpacked through "
                          "__len__ and __getitem__, and it has no __len__"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "unpack_read_ahead_shares_frozen_rejected",
                          "it shares immutable"));
}

/* Keyword construction of a struct (gitea #1302): what the rewrite into
 * field order refuses. */
void
test_tc_kwctor_refusals(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "kwctor_conversion_out_rejected",
                                            "field 'lo'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "kwctor_conversion_in_rejected",
                                            "field 'lo'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "kwctor_read_after_effect_rejected",
                          "would run in field order, not as written"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "kwctor_unknown_field_rejected",
                                            "struct 'P' has no field 'w'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "kwctor_twice_rejected",
                          "multiple values for field 'x' of struct 'P'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "kwctor_missing_rejected",
                                            "struct 'P' needs field 'x'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "kwctor_positional_after_rejected",
            "a positional argument cannot follow a keyword argument"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "kwctor_skip_call_default_rejected",
                          "keyword construction of 'D' cannot skip field 'y'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "kwctor_effect_order_rejected",
                          "would run in field order, not as written"));
}

/* A genexp-born argument is admitted only where the call resolves to the
 * builtin consumer, never a user binding of its name (gitea #1268). */
void
test_tc_genexp_resolved_consumer(void)
{
    static const char *const cases[] = {
        "genexp_user_sum_rejected", "genexp_local_shadow_rejected",
        "genexp_struct_join_rejected", "genexp_multi_for_user_sum_rejected"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", cases[i],
                              "an argument only of the builtin sum"));
    }
}

/* A comprehension over a user generator whose element or filter runs user
 * code or prints is refused: the effects would not interleave as Python's
 * (gitea #1397). */
void
test_tc_comp_over_generator_effects(void)
{
    static const char *const cases[] = {"comp_generator_task_elem_rejected",
                                        "comp_generator_print_filter_rejected",
                                        "comp_generator_method_rejected",
                                        "comp_generator_method_source_rejected",
                                        "comp_generator_iter_dunder_rejected",
                                        "comp_generator_mutator_rejected",
                                        "comp_generator_set_rejected",
                                        "comp_generator_mut_arg_rejected"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", cases[i],
                              "Python runs them between the generator's"));
    }
}

/* iter(xs) and next(it): what the checker refuses (the passing shapes are
 * tests/lang_cases/codegen/106_prelude_iter.velo). Through the loader: iter
 * is a prelude task. */
void
test_tc_prelude_iter_refusals(void)
{
    static const struct {
        const char *name;
        const char *msg;
    } rows[] = {
        {"iter_str_rejected", "iter() takes a List, got str (iter of a str"},
        {"iter_dict_rejected", "iter() takes a List, got Dict[str, int]"},
        {"next_default_rejected", "next(it, default) is not supported"},
        {"next_arity_rejected", "next() takes one iterator"},
        {"next_non_iterator_rejected",
         "next() takes the ListIter of iter(xs) (a list's iterator), got "
         "List[int]"},
        {"next_immutable_rejected", "it is immutable (declare it `mut`)"},
        {"next_unhandled_rejected",
         "print() cannot take int ! StopIteration; handle the error first"},
        {"stop_iteration_user_struct_rejected",
         "'StopIteration' is a builtin error type"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].msg),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_float_mod);
    RUN_TEST(test_tc_unary_plus_and_is);
    RUN_TEST(test_tc_tuple_order);
    RUN_TEST(test_tc_list_order_refusals);
    RUN_TEST(test_tc_prelude_builtin_refusals);
    RUN_TEST(test_tc_prelude_iter_refusals);
    RUN_TEST(test_tc_walrus_refusals);
    RUN_TEST(test_tc_positional_only);
    RUN_TEST(test_tc_call_spread);
    RUN_TEST(test_tc_int_base);
    RUN_TEST(test_tc_radix);
    RUN_TEST(test_tc_radix_errors);
    RUN_TEST(test_tc_macro_positional_only);
    RUN_TEST(test_tc_input);
    RUN_TEST(test_tc_assert);
    RUN_TEST(test_tc_exit);
    RUN_TEST(test_tc_round_nd);
    RUN_TEST(test_tc_divmod);
    RUN_TEST(test_tc_print_keywords);
    RUN_TEST(test_tc_positional_only_more);
    RUN_TEST(test_tc_in_range_tuple);
    RUN_TEST(test_tc_private_fields);
    RUN_TEST(test_tc_declared_row_home);
    RUN_TEST(test_tc_chains);
    RUN_TEST(test_tc_bool_bitops);
    RUN_TEST(test_tc_comp_tuple_targets);
    RUN_TEST(test_tc_kwctor_refusals);
    RUN_TEST(test_tc_unpack_stores);
    RUN_TEST(test_tc_genexp_resolved_consumer);
    RUN_TEST(test_tc_comp_over_generator_effects);
    RUN_TEST(test_tc_enum_name_value);
    RUN_TEST(test_tc_property);
    return UNITY_END();
}
