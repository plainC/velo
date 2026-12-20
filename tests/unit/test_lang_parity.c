/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_parity.c
 * @brief VM golden-value regression over the `parity` corpus.
 *
 * Each case runs on the VM and its result is checked against a stored golden
 * — the exact result code, and on success the scalar value. The cross-backend
 * differential is VM-vs-codegen (test_lang_codegen).
 *
 * The corpus is the set of programs the VM runs to a scalar result. VM-only
 * behaviours live in test_lang_vm.c; nothing here relies on a second
 * interpreter.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h" /* velo_lang_codegen_c */
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h" /* velo_lang_typecheck: the desugar splice */
#include "velo/lang/value.h"
#include "velo/lang/vm.h"   /* velo_lang_run_vm (bytecode VM) */
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */
#include "velo/tz.h"        /* velo_tz_source (DEC-TZWIN-1 case choice) */

#include "test_helpers.h"   /* velo_open_memstream */
#include "test_velo_case.h" /* velo_case: load a case from tests/lang_cases */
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

/* A stored golden result: the VM's result code, and on success the scalar kind
 * + value. Each is the expected output for its case. */
typedef struct {
    const char *name;
    velo_error_code_t rc;
    velo_lang_value_kind_t
        kind; /* the success result kind (unused if rc != 0) */
    union {
        int64_t i;
        double f;
        bool b;
    } as;
} pgold_t;

static const pgold_t GOLDENS[] = {
    {"error_unknown_function", VELO_ERROR_LANG_NAME, VELO_LANG_NONE, {0}},
    {"fx_pfor_pure_and_local_ok", VELO_SUCCESS, VELO_LANG_INT, {.i = 3}},
    {"struct_construct_and_read", VELO_SUCCESS, VELO_LANG_INT, {.i = 7}},
    {"ackermann", 0, VELO_LANG_INT, {.i = 61}},
    {"pass_statement", 0, VELO_LANG_INT, {.i = 18}},
    {"augassign_typed", 0, VELO_LANG_INT, {.i = 35}},
    {"await_chained", 0, VELO_LANG_INT, {.i = 20}},
    {"await_future", 0, VELO_LANG_INT, {.i = 60}},
    {"base_prefixed_literals_1", 0, VELO_LANG_INT, {.i = 280}},
    {"base_prefixed_literals_2", 0, VELO_LANG_INT, {.i = 114415}},
    {"base_prefixed_literals_3", 0, VELO_LANG_INT, {.i = -1}},
    {"base_prefixed_literals_4", 1305, 0, {0}},
    {"binary_trees", 0, VELO_LANG_INT, {.i = 63}},
    {"bitwise_1", 0, VELO_LANG_INT, {.i = 31}},
    {"bitwise_2", 0, VELO_LANG_INT, {.i = 6}},
    {"bitwise_3", 0, VELO_LANG_INT, {.i = 25}},
    {"bitwise_4", 0, VELO_LANG_INT, {.i = -6}},
    {"bitwise_5", 0, VELO_LANG_INT, {.i = 3}},
    {"bool_float_mix", 0, VELO_LANG_INT, {.i = 6}},
    {"bool_is_int_1", 0, VELO_LANG_INT, {.i = 2}},
    {"bool_is_int_2", 0, VELO_LANG_INT, {.i = 11}},
    {"bool_is_int_3", 0, VELO_LANG_BOOL, {.b = 1}},
    {"bool_is_int_4", 0, VELO_LANG_INT, {.i = 0}},
    {"bool_is_int_5", 0, VELO_LANG_FLOAT, {.f = 0x1p+0}},
    {"bool_is_int_6", 0, VELO_LANG_INT, {.i = 1}},
    {"bool_is_int_7", 0, VELO_LANG_INT, {.i = 20}},
    {"bool_mid_reused", 0, VELO_LANG_INT, {.i = 5}},
    {"sum_mid_reread", 0, VELO_LANG_INT, {.i = 111}},
    {"boolean_operators_1", 0, VELO_LANG_BOOL, {.b = 1}},
    {"boolean_operators_2", 0, VELO_LANG_BOOL, {.b = 1}},
    {"boolean_operators_3", 0, VELO_LANG_BOOL, {.b = 1}},
    {"boolean_operators_4", 0, VELO_LANG_BOOL, {.b = 0}},
    {"boolean_operators_5", 0, VELO_LANG_BOOL, {.b = 1}},
    {"boundary", 0, VELO_LANG_INT, {.i = 1}},
    {"break_continue_1", 0, VELO_LANG_INT, {.i = 10}},
    {"break_continue_2", 0, VELO_LANG_INT, {.i = 20}},
    {"break_continue_3", 0, VELO_LANG_INT, {.i = 7}},
    {"break_continue_4", 0, VELO_LANG_INT, {.i = 6}},
    {"bubble_sort", 1305, 0, {0}},
    {"calls_1", 0, VELO_LANG_INT, {.i = 7}},
    {"calls_2", 0, VELO_LANG_INT, {.i = 32}},
    {"calls_3", 0, VELO_LANG_INT, {.i = 14}},
    {"closures_1", 0, VELO_LANG_INT, {.i = 15}},
    {"closures_2", 0, VELO_LANG_INT, {.i = 123}},
    {"closures_3", 0, VELO_LANG_INT, {.i = 67}},
    {"closures_4", 0, VELO_LANG_INT, {.i = 1}},
    {"closures_5", 0, VELO_LANG_INT, {.i = 16}},
    {"closures_6", 0, VELO_LANG_INT, {.i = 30}},
    {"closures_7", 0, VELO_LANG_INT, {.i = 306}},
    {"comparison_bool_1", 0, VELO_LANG_BOOL, {.b = 1}},
    {"comparison_bool_2", 0, VELO_LANG_BOOL, {.b = 1}},
    {"comprehension_1", 0, VELO_LANG_INT, {.i = 30}},
    {"comprehension_2", 0, VELO_LANG_INT, {.i = 20}},
    {"comprehension_3", 0, VELO_LANG_INT, {.i = 7}},
    {"comprehension_4", 0, VELO_LANG_INT, {.i = 3}},
    {"comprehension_5", 0, VELO_LANG_INT, {.i = 13}},
    {"comprehension_6", 0, VELO_LANG_INT, {.i = 6}},
    {"const_conv_1", 0, VELO_LANG_INT, {.i = 2}},
    {"const_expr_1", 0, VELO_LANG_INT, {.i = -1}},
    {"conversions_1", 0, VELO_LANG_INT, {.i = 46}},
    {"conversions_2", 0, VELO_LANG_FLOAT, {.f = 0x1.6p+2}},
    {"conversions_3", 0, VELO_LANG_INT, {.i = 11}},
    {"crlf_triple_string", 0, VELO_LANG_INT, {.i = 5}},
    {"defaults_1", 0, VELO_LANG_INT, {.i = 220}},
    {"defaults_2", 0, VELO_LANG_INT, {.i = 38}},
    {"defaults_3", 0, VELO_LANG_INT, {.i = 2}},
    {"defaults_4", 0, VELO_LANG_INT, {.i = 11}},
    {"defaults_5", 0, VELO_LANG_INT, {.i = 105}},
    {"descending", 0, VELO_LANG_INT, {.i = 1}},
    {"dict_1", 0, VELO_LANG_INT, {.i = 32}},
    {"dict_2", 1305, 0, {0}},
    {"dict_3", 1305, 0, {0}},
    {"dict_4", 0, VELO_LANG_INT, {.i = 1}},
    {"domain_spawn_join", 0, VELO_LANG_INT, {.i = 42}},
    {"enum_1", 0, VELO_LANG_INT, {.i = 2}},
    {"enum_2", 0, VELO_LANG_INT, {.i = 7}},
    {"enum_3", 0, VELO_LANG_INT, {.i = 1}},
    {"error_await_failed_child", 1305, 0, {0}},
    {"error_bitwise_non_int", 1305, 0, {0}},
    {"error_call_arity", 1305, 0, {0}},
    /* int("nope") is a COMPILE error since literal decidability (the
     * fallible-conversions arc): the parse of a string LITERAL is decided
     * by the checker, so the old runtime-fault outcome (1304) moved to a
     * type error. The RUNTIME-str parse failure is pinned as a ValueError
     * VALUE by the vm/codegen conversion pins. */
    {"error_convert_bad_string", 1305, 0, {0}},
    {"error_division_by_zero", 1304, 0, {0}},
    /* HISTORY RESTORED: this was an error case, then value-truthiness made
     * it pass (the {.i = 2} era) — the misfit-#5 removal makes it an error
     * again, now with the suggested-predicate message. */
    {"error_non_bool_condition", 1305, 0, {0}},
    {"error_return_a_list", 1305, 0, {0}}, /* non-nullable compound main: now a
                                              compile-time (checker) error */
    {"error_select_timeout_out_of_range", 1304, 0, {0}},
    {"error_string_plus_int", 1305, 0, {0}},
    {"error_struct_field_type", 1305, 0, {0}},
    {"error_type_mismatch", 1305, 0, {0}},
    {"error_unbound_name", 1303, 0, {0}},
    {"fall_off_end_is_none", 0, VELO_LANG_NONE, {0}},
    {"select_return_in_arm", 0, VELO_LANG_INT, {.i = 1}},
    {"with_return_closes", 0, VELO_LANG_INT, {.i = 716}},
    {"floor_modulo_1", 0, VELO_LANG_INT, {.i = 2}},
    {"floor_modulo_2", 0, VELO_LANG_INT, {.i = -2}},
    {"floor_modulo_3", 0, VELO_LANG_INT, {.i = INT64_MIN}},
    {"floor_modulo_4", 0, VELO_LANG_INT, {.i = 0}},
    {"for_in_1", 0, VELO_LANG_INT, {.i = 10}},
    {"for_in_2", 0, VELO_LANG_INT, {.i = 180}},
    {"fstring_interpolation_1", 0, VELO_LANG_INT, {.i = 19}},
    {"fstring_interpolation_2", 0, VELO_LANG_INT, {.i = 8}},
    {"format_spec_basic", 0, VELO_LANG_INT, {.i = 1111}},
    {"format_builtin_direct", 0, VELO_LANG_INT, {.i = 111}},
    {"format_bad_spec", VELO_ERROR_LANG_RUNTIME, VELO_LANG_NONE, {0}},
    {"format_scanner_quote_aware", 0, VELO_LANG_INT, {.i = 11}},
    {"format_spec_radix", 0, VELO_LANG_INT, {.i = 1111111}},
    {"format_spec_zeropad_fill", 0, VELO_LANG_INT, {.i = 1111}},
    {"fstring_self_doc", 0, VELO_LANG_INT, {.i = 111}},
    {"format_bad_radix_type", VELO_ERROR_LANG_RUNTIME, VELO_LANG_NONE, {0}},
    {"generic_eq", 0, VELO_LANG_INT, {.i = 1}},
    {"generic_method", 0, VELO_LANG_INT, {.i = 1}},
    {"generic_method_recursive", 0, VELO_LANG_INT, {.i = 3}},
    {"generic_multi_inst", 0, VELO_LANG_INT, {.i = 11}},
    {"generic_pair_method", 0, VELO_LANG_INT, {.i = 11}},
    {"generic_recursive", 0, VELO_LANG_INT, {.i = 4}},
    {"generic_task_multi", 0, VELO_LANG_INT, {.i = 101}},
    {"generics_1", 0, VELO_LANG_INT, {.i = 15}},
    {"generics_2", 0, VELO_LANG_INT, {.i = 42}},
    {"if_elif_else_1", 0, VELO_LANG_INT, {.i = 1}},
    {"if_elif_else_2", 0, VELO_LANG_INT, {.i = 0}},
    {"in_range", 0, VELO_LANG_INT, {.i = 1}},
    {"int_exact_compare", 0, VELO_LANG_INT, {.i = 2}},
    {"iteration_1", 0, VELO_LANG_INT, {.i = 3}},
    {"iteration_2", 0, VELO_LANG_INT, {.i = 60}},
    {"iteration_3", 0, VELO_LANG_INT, {.i = 6}},
    {"iteration_4", 0, VELO_LANG_INT, {.i = 3}},
    {"iteration_5", 0, VELO_LANG_INT, {.i = 2}},
    {"key_kind_bool_norm", 0, VELO_LANG_INT, {.i = 22}},
    {"kwonly_params_1", 0, VELO_LANG_INT, {.i = 9}},
    {"kwonly_params_2", 0, VELO_LANG_INT, {.i = 120}},
    {"let_and_compound_assign", 0, VELO_LANG_INT, {.i = 3}},
    {"list_index_and_len_1", 0, VELO_LANG_INT, {.i = 20}},
    {"list_index_and_len_2", 0, VELO_LANG_INT, {.i = 4}},
    {"list_index_and_len_3", 0, VELO_LANG_INT, {.i = 0}},
    {"list_mutation_1", 1305, 0, {0}},
    {"list_mutation_2", 1305, 0, {0}},
    {"list_mutation_3", 1305, 0, {0}},
    {"list_mutation_4", 1305, 0, {0}},
    {"match_1", 0, VELO_LANG_INT, {.i = 67}},
    /* int_min from the `limits` module: -INT64_MAX - 1 (a decimal literal
     * cannot spell it; -0x8000000000000000 can). Written the same way here so
     * the golden itself has no UB. */
    {"limits_int_min", 0, VELO_LANG_INT, {.i = -9223372036854775807LL - 1}},
    {"literal_range_edges", 0, VELO_LANG_INT, {.i = 55}},
    {"literal_long_float", 0, VELO_LANG_INT, {.i = 3}},
    {"match_10", 0, VELO_LANG_INT, {.i = 432}},
    {"match_11", 0, VELO_LANG_INT, {.i = 1057}},
    {"match_lit_none", 0, VELO_LANG_INT, {.i = 100}},
    {"match_2", 0, VELO_LANG_INT, {.i = 29}},
    {"match_3", 0, VELO_LANG_INT, {.i = 7}},
    {"match_4", 0, VELO_LANG_INT, {.i = 5}},
    {"match_5", 0, VELO_LANG_INT, {.i = 2}},
    {"match_6", 0, VELO_LANG_INT, {.i = 34}},
    {"match_7", 0, VELO_LANG_INT, {.i = 441}},
    {"match_8", 0, VELO_LANG_INT, {.i = 0}},
    {"match_9", 0, VELO_LANG_INT, {.i = 42}},
    {"container_eq_vm", 0, VELO_LANG_INT, {.i = 111}},
    {"in_list_nonint", 0, VELO_LANG_INT, {.i = 11}},
    {"math_inf_nan", 0, VELO_LANG_INT, {.i = 2}},
    {"random_reproducible", 0, VELO_LANG_INT, {.i = 30338}},
    {"random_float", 0, VELO_LANG_FLOAT, {.f = 0x1.7bae644c5fd6dp-1}},
    {"bits_unsigned_ops", 0, VELO_LANG_INT, {.i = 121}},
    {"regex_search", 0, VELO_LANG_INT, {.i = 101010}},
    {"regex_captures", 0, VELO_LANG_INT, {.i = 11102632}},
    {"regex_search_captures", 0, VELO_LANG_INT, {.i = 113020232}},
    {"regex_search_span", 0, VELO_LANG_INT, {.i = 1111111111111LL}},
    {"datetime_calendar", 0, VELO_LANG_INT, {.i = 7110722088}},
    {"datetime_tz", 0, VELO_LANG_INT, {.i = 1111111111}},
    {"datetime_micros", 0, VELO_LANG_INT, {.i = 1111111111}},
    {"datetime_duration", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_operators", 0, VELO_LANG_INT, {.i = 111111}},
    {"datetime_now", 0, VELO_LANG_INT, {.i = 11}},
    {"datetime_monotonic", 0, VELO_LANG_INT, {.i = 11}},
    {"datetime_zones", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_tznames", 0, VELO_LANG_INT, {.i = 1111111111111}},
    {"datetime_tznames_icu", 0, VELO_LANG_INT, {.i = 1111111111111}},
    {"datetime_future_dst", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_future_dst_icu", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_zone_dst", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_zone_dst_icu", 0, VELO_LANG_INT, {.i = 11111111}},
    {"datetime_to_zone", 0, VELO_LANG_INT, {.i = 11111111}},
    {"secrets_properties", 0, VELO_LANG_INT, {.i = 1}},
    {"native_string_ordering", 0, VELO_LANG_INT, {.i = 1101111}},
    {"char_ops", 0, VELO_LANG_INT, {.i = 42123311111LL}},
    {"str_case_ascii_tables", 0, VELO_LANG_INT, {.i = 1111}},
    {"char_literals", 0, VELO_LANG_INT, {.i = 650421111LL}},
    {"char_backslash", 0, VELO_LANG_INT, {.i = 101092}},
    {"string_backslash_literals", 0, VELO_LANG_INT, {.i = 321}},
    {"char_list", 0, VELO_LANG_INT, {.i = 1612917610LL}},
    {"sort_generic", 0, VELO_LANG_INT, {.i = 111891}},
    {"argparse_basic", 0, VELO_LANG_INT, {.i = 1172}},
    {"argparse_errors", 0, VELO_LANG_INT, {.i = 11110}},
    {"argparse_help", 0, VELO_LANG_INT, {.i = 110211}},
    {"argparse_specs", 0, VELO_LANG_INT, {.i = 1110011}},
    {"argparse_short_given_and_omitted", 0, VELO_LANG_INT, {.i = 9911}},
    {"argparse_positional_via_rest", 0, VELO_LANG_INT, {.i = 10411}},
    {"argparse_leading_dash_refusal", 0, VELO_LANG_INT, {.i = 1110}},
    {"argparse_help_byte_identical", 0, VELO_LANG_INT, {.i = 1}},
    {"struct_ordering", 0, VELO_LANG_INT, {.i = 101111}},
    {"operator_dunders", 0, VELO_LANG_INT, {.i = 4302264}},
    {"struct_generic_sort", 0, VELO_LANG_INT, {.i = 1002}},
    {"generic_tuple_var_index_rejected", 1305, 0, {0}},
    {"generic_tuple_for_rejected", 1305, 0, {0}},
    {"generic_list_literal_rejected", 1305, 0, {0}},
    {"generic_nested_invariant_rejected", 1305, 0, {0}},
    {"generic_tuple_uniform_index", 0, VELO_LANG_INT, {.i = 31}},
    {"sum_to_protocol_variant_lacks_method_rejected", 1305, 0, {0}},
    {"generic_fixpoint_arg_gained_rejected", 1305, 0, {0}},
    {"generic_ternary_rejected", 1305, 0, {0}},
    {"fn_tuple_mut_position_var_index_rejected", 1305, 0, {0}},
    {"errunion_literal_join_rejected", 1305, 0, {0}},
    {"chan_literal_join_rejected", 1305, 0, {0}},
    {"fn_literal_join_rejected", 1305, 0, {0}},
    {"fx_lambda_parks_rejected", 1305, 0, {0}},
    {"fx_lambda_mutates_field_rejected", 1305, 0, {0}},
    {"fx_lambda_passes_mutating_closure_rejected", 1305, 0, {0}},
    {"fx_typename_settled", 0, VELO_LANG_INT, {.i = 15}},
    {"native_rstring", 0, VELO_LANG_INT, {.i = 426}},
    {"math_natives_1", 0, VELO_LANG_FLOAT, {.f = 0x1.3504f333f9de6p+1}},
    {"math_natives_2", 0, VELO_LANG_INT, {.i = 1000}},
    {"math_natives_3", 0, VELO_LANG_INT, {.i = 17}},
    {"math_natives_4", 0, VELO_LANG_INT, {.i = 1024}},
    {"math_natives_5", 0, VELO_LANG_INT, {.i = 1}},
    {"methods_1", 0, VELO_LANG_INT, {.i = 12}},
    {"methods_2", 0, VELO_LANG_INT, {.i = 25}},
    {"methods_3", 0, VELO_LANG_INT, {.i = 14}},
    {"mixed_eq_python", 0, VELO_LANG_INT, {.i = 7}},
    {"mixed_int_float_mid_float", 0, VELO_LANG_INT, {.i = 9}},
    {"mixed_int_float_mid_int", 0, VELO_LANG_INT, {.i = 42}},
    {"nested_generics_1", 0, VELO_LANG_INT, {.i = 10}},
    {"nested_generics_2", 0, VELO_LANG_INT, {.i = 3}},
    {"nested_generics_3", 1305, 0, {0}},
    {"nqueens", 1305, 0, {0}},
    {"main_returns_struct_rejected", 1305, 0, {0}}, /* a struct main cannot
                                                       escape: both backends
                                                       reject at the checker */
    {"sync_call_moving_socket_param_rejected", 1305, 0, {0}},
    {"out_of_range", 0, VELO_LANG_INT, {.i = 0}},
    {"power_and_floordiv_1", 0, VELO_LANG_INT, {.i = 512}},
    {"power_and_floordiv_2", 0, VELO_LANG_INT, {.i = -4}},
    {"power_and_floordiv_3", 0, VELO_LANG_FLOAT, {.f = 0x1p-1}},
    {"power_and_floordiv_4", 0, VELO_LANG_INT, {.i = -4}},
    {"power_and_floordiv_5", 0, VELO_LANG_FLOAT, {.f = 0x1.8p+1}},
    {"protocol", 0, VELO_LANG_INT, {.i = 29}},
    {"protocol_ref_eq_truthy", 0, VELO_LANG_INT, {.i = 1010}},
    {"range_1", 0, VELO_LANG_INT, {.i = 45}},
    {"range_2", 0, VELO_LANG_INT, {.i = 57}},
    {"range_3", 0, VELO_LANG_INT, {.i = 74}},
    {"range_4", 0, VELO_LANG_INT, {.i = 10}},
    {"recursive_struct_list_1", 0, VELO_LANG_INT, {.i = 60}},
    {"recursive_struct_list_2", 1305, 0, {0}},
    {"recursive_struct_tree", 0, VELO_LANG_INT, {.i = 4}},
    {"return_from_inside_loop", 0, VELO_LANG_INT, {.i = 10}},
    {"scalar_arithmetic_1", 0, VELO_LANG_INT, {.i = 10}},
    {"scalar_arithmetic_2", 0, VELO_LANG_INT, {.i = 14}},
    {"scalar_arithmetic_3", 0, VELO_LANG_INT, {.i = -1}},
    {"select_first_case", 0, VELO_LANG_INT, {.i = 1}},
    {"select_timeout_arm_not_taken", 0, VELO_LANG_INT, {.i = 7}},
    {"set_1", 0, VELO_LANG_INT, {.i = 3}},
    {"set_2", 1305, 0, {0}},
    {"set_3", 1305, 0, {0}},
    {"set_4", 0, VELO_LANG_INT, {.i = 2}},
    {"set_5", 0, VELO_LANG_INT, {.i = 7}},
    {"short_circuit", 0, VELO_LANG_INT, {.i = 0}},
    {"str_builtin", 0, VELO_LANG_INT, {.i = 17}},
    {"slicing", 0, VELO_LANG_INT, {.i = 11111111111111LL}},
    {"slicing_step", 0, VELO_LANG_INT, {.i = 111111111}},
    {"slicing_step_zero_fault", VELO_ERROR_LANG_RUNTIME, 0, {0}},
    {"slicing_step_zero_fault_str", VELO_ERROR_LANG_RUNTIME, 0, {0}},
    {"dict_views", 0, VELO_LANG_INT, {.i = 21119011}},
    {"str_method_faults", 1304, 0, {0}},
    {"str_method_ok", 0, VELO_LANG_INT, {.i = 0}},
    {"str_method_suspends", VELO_ERROR_LANG_TYPE, 0, {0}},
    {"string_all_escapes", 0, VELO_LANG_INT, {.i = 8}},
    {"string_concat_compare_len", 0, VELO_LANG_INT, {.i = 12}},
    {"string_escapes", 0, VELO_LANG_INT, {.i = 5}},
    {"string_functions_1", 0, VELO_LANG_INT, {.i = 91}},
    {"string_functions_2", 0, VELO_LANG_INT, {.i = 107}},
    {"string_functions_3", 0, VELO_LANG_INT, {.i = 7}},
    {"string_functions_4", 0, VELO_LANG_BOOL, {.b = 1}},
    {"string_functions_5", 0, VELO_LANG_INT, {.i = 64}},
    {"string_functions_6", 0, VELO_LANG_INT, {.i = 68}},
    {"struct_identity_eq", 0, VELO_LANG_INT, {.i = 101}},
    {"struct_mutation", 1305, 0, {0}},
    {"struct_passed_to_function", 0, VELO_LANG_INT, {.i = 42}},
    {"struct_returning_augmented_base", 1305, 0, {0}},
    {"struct_truthy", 0, VELO_LANG_INT, {.i = 1}},
    {"sum_dispatch", 0, VELO_LANG_INT, {.i = 29}},
    {"match_tuple_sums_total", 0, VELO_LANG_INT, {.i = 212982848}},
    {"sum_ref_eq_truthy", 0, VELO_LANG_INT, {.i = 1010}},
    {"task_reflection", 0, VELO_LANG_INT, {.i = 22}},
    {"three_comparisons", 0, VELO_LANG_INT, {.i = 100}},
    {"top_level_sleep", 0, VELO_LANG_INT, {.i = 42}},
    {"triple_quoted_string", 0, VELO_LANG_INT, {.i = 5}},
    {"true_division_float", 0, VELO_LANG_FLOAT, {.f = 0x1.cp+1}},
    {"truthiness_1", 0, VELO_LANG_INT, {.i = 29}},
    {"truthiness_2", 0, VELO_LANG_INT, {.i = 8122}},
    {"truthiness_3", 0, VELO_LANG_INT, {.i = 7}},
    {"truthiness_4", 0, VELO_LANG_INT, {.i = 1}},
    {"truthiness_5", 0, VELO_LANG_INT, {.i = 5}},
    {"truthiness_containers", 0, VELO_LANG_INT, {.i = 127}},
    {"tuple_1", 0, VELO_LANG_INT, {.i = 73}},
    {"tuple_2", 0, VELO_LANG_INT, {.i = 8}},
    {"typed_float_arithmetic", 1303, 0, {0}},
    {"varargs_1", 0, VELO_LANG_INT, {.i = 17}},
    {"varargs_2", 0, VELO_LANG_INT, {.i = 15}},
    {"varargs_3", 0, VELO_LANG_INT, {.i = 133}},
    {"while", 0, VELO_LANG_INT, {.i = 120}},
    {"widen_container", 1303, 0, {0}},
    {"widen_inferred_return", 1303, 0, {0}},
    {"widen_let_return", 0, VELO_LANG_FLOAT, {.f = 0x1.8p+1}},
    {"widen_param_arg", 1303, 0, {0}},
    {"widen_struct_field", 0, VELO_LANG_FLOAT, {.f = 0x1.8p+1}},
};

static const pgold_t *
find_golden(const char *name)
{
    for (size_t i = 0; i < sizeof GOLDENS / sizeof GOLDENS[0]; i++) {
        if (strcmp(GOLDENS[i].name, name) == 0) {
            return &GOLDENS[i];
        }
    }
    return NULL;
}

/* Run @p prog's @p task on the VM and assert it matches the golden @p g: same
 * result code, and on success the same scalar value. Each run creates a
 * scheduler, so reset the id space to stay bounded. */
static void
assert_vm_prog(const velo_ast_node_t *prog, const char *task, const pgold_t *g)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t vm = velo_lang_cell_none();
    velo_error_code_t rc = velo_lang_run_vm(prog, task, &vm, NULL, NULL);

    TEST_ASSERT_EQUAL_INT_MESSAGE(g->rc, rc, g->name);
    if (g->rc == VELO_SUCCESS) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(g->kind, vm.tag, g->name);
        switch (vm.tag) {
        case VELO_LANG_INT:
            TEST_ASSERT_EQUAL_INT64(g->as.i, vm.as.i);
            break;
        case VELO_LANG_FLOAT:
            /* Unity double support is off in this build; the same double
             * arithmetic runs, so a float compare still detects a divergence.
             */
            TEST_ASSERT_EQUAL_FLOAT((float)g->as.f, (float)vm.as.f);
            break;
        case VELO_LANG_BOOL:
            TEST_ASSERT_EQUAL_INT(g->as.b, vm.as.b);
            break;
        case VELO_LANG_NONE:
            break;
        default:
            TEST_FAIL_MESSAGE("unexpected result kind");
            break;
        }
    }
}

/* @ref assert_vm_prog for a complete @p src, parsed directly. A case that
 * IMPORTS cannot come this way — see the loader-backed parity_case_loaded. */
static void
assert_vm_src(const char *src, const char *task, const pgold_t *g)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    assert_vm_prog(prog, task, g);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* An inline INT golden (all terse file-I/O / exception cases return an
 * int). The compound literal lives for the enclosing statement. */
#define GEXP_INT(v)                                                            \
    (&(pgold_t){"inline", VELO_SUCCESS, VELO_LANG_INT, {.i = (v)}})

/* Run an inline (terse) program against an inline golden @p g. Prepends the
 * now-mandatory module docstring so the inline corpus stays terse. */
static void
assert_parity(const char *src0, const char *task, const pgold_t *g)
{
    char *src = malloc(strlen(src0) + 12);
    TEST_ASSERT_NOT_NULL(src);
    sprintf(src, "\"\"\"m\"\"\"\n%s", src0);
    assert_vm_src(src, task, g);
    free(src);
}

/* Load a case from tests/lang_cases/<group>.velo and assert its VM result
 * matches the stored golden for @p name. */
static void
parity_case(const char *group, const char *name, const char *task)
{
    const pgold_t *g = find_golden(name);
    TEST_ASSERT_NOT_NULL_MESSAGE(g, name);
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    assert_vm_src(src, task, g);
    free(src);
}

/* @ref parity_case for a case holding a `parallel for`: the desugar rewrites
 * the tree at check time, and the VM takes a const program, so the program is
 * checked first (the driver does the same). */
static void
parity_case_checked(const char *group, const char *name, const char *task)
{
    const pgold_t *g = find_golden(name);
    TEST_ASSERT_NOT_NULL_MESSAGE(g, name);
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_lang_typecheck(prog, NULL),
                                  name);
    assert_vm_prog(prog, task, g);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* @ref parity_case for a case BOTH backends refuse at the shared checker:
 * the VM against its golden, and the C backend with the same code and a
 * message carrying @p want. */
static void
parity_case_refused(const char *group, const char *name, const char *want)
{
    parity_case(group, name, "main");
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *c_out = NULL;
    size_t c_len = 0;
    FILE *cap = velo_open_memstream(&c_out, &c_len);
    TEST_ASSERT_NOT_NULL_MESSAGE(cap, name);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cap, &diag);
    fclose(cap);
    free(c_out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* @ref parity_case for a case that IMPORTS: load it through the real loader
 * rather than parsing it, so an import resolves.
 *
 * The VM reaches an @extern binding through libffi, so on a build without it
 * (-DVELO_EXTERN=OFF, or no libffi found) there is no such module to run and
 * the case is skipped — the golden is unchanged, it simply cannot be produced
 * here. The C backend needs no libffi, so test_lang_codegen still covers these.
 */
static void
parity_case_loaded(const char *group, const char *name, const char *task)
{
#if defined(VELO_LANG_HAVE_FFI)
    const pgold_t *g = find_golden(name);
    TEST_ASSERT_NOT_NULL_MESSAGE(g, name);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load(group, name, &loaded, &diag), diag.msg);
    assert_vm_prog(loaded.merged, task, g);
    velo_lang_loaded_free(&loaded);
#else
    (void)group;
    (void)name;
    (void)task;
    TEST_IGNORE_MESSAGE("no libffi: the VM cannot call an @extern module's C");
#endif
}

/* @ref parity_case_loaded for a case that imports a PURE-velo module (`limits`
 * — no @extern, no FFI): it runs on every build config, so it is never FFI-
 * gated. The loader is what resolves the import either way. */
static void
parity_case_loaded_pure(const char *group, const char *name, const char *task)
{
    const pgold_t *g = find_golden(name);
    TEST_ASSERT_NOT_NULL_MESSAGE(g, name);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load(group, name, &loaded, &diag), diag.msg);
    assert_vm_prog(loaded.merged, task, g);
    velo_lang_loaded_free(&loaded);
}

/* ========================================================================== */
/* Success programs: results must match exactly                               */
/* ========================================================================== */

/* a parallel for that captures a pure closure runs (the VM; native: the
 * body-local lambda is a separate decline) */
void
test_parity_parallel_for_pure_capture(void)
{
    parity_case_checked("typecheck", "fx_pfor_pure_and_local_ok", "main");
}

void
test_parity_scalar_arithmetic(void)
{
    parity_case("parity", "scalar_arithmetic_1", NULL);
    parity_case("parity", "scalar_arithmetic_2", NULL);
    parity_case("parity", "scalar_arithmetic_3", NULL);
}

void
test_parity_int_exact_compare(void)
{
    /* De-boxed typed int `==`/`<` compare exact int64; the generic path must
     * agree (not round through double), so two int64 above
     * 2^53 that share a double still order/compare exactly -> returns 2. */
    parity_case("parity", "int_exact_compare", NULL);
}

void
test_parity_struct_identity_eq(void)
{
    /* Struct ==/!= is IDENTITY (same instance) in the VM: an alias
     * compares equal, two distinct constructions do not — even with equal
     * fields. Must return 101. */
    parity_case("parity", "struct_identity_eq", NULL);
    /* The entry `main` returning a struct is rejected at COMPILE TIME on both
     * backends (option i: main may only return int/float/bool/enum/None) — a
     * struct is a heap pointer that cannot escape the top-level task's freed
     * arena, even when the value is None. The checker owns the rule, so VM and
     * codegen agree on the same LANG_TYPE (1305) rejection. */
    parity_case("parity", "main_returns_struct_rejected", NULL);
    /* gitea #480: a sync call of a task that moves its Socket parameter into a
     * spawn is rejected by the shared checker, not a VM run-time failure. */
    parity_case("parity", "sync_call_moving_socket_param_rejected", NULL);
    /* De-boxed typed-float VM opcodes (both operands statically float): the VM
     * reads raw .as.f (float always FLOAT-tagged) while the result must
     * reproduce the golden across +,-,*,/,//,**,neg and all
     * six comparisons. Breaking a *_FLOAT handler diverges from the oracle. */
    parity_case("parity", "typed_float_arithmetic", NULL);
    /* De-box C: dict/set hashing + equality driven by the container's static
     * key_kind must reproduce the golden —
     * especially a Set[bool]/Dict[bool,int] whose keys normalise to 0/1 int at
     * the boundary. */
    parity_case("parity", "key_kind_bool_norm", NULL);
}

void
test_parity_widen(void)
{
    /* Eager int->float widening at native scalar float slots: the VM
     * converts an int bound into a float local / param / struct field / return
     * (matching the native backend). */
    parity_case("parity", "widen_let_return", NULL);
    parity_case("parity", "widen_param_arg", NULL);
    parity_case("parity", "widen_inferred_return", NULL);
    parity_case("parity", "widen_struct_field", NULL);
    /* Phase 2 de-box: int values widen into List[float]/Dict[_,float] slots on
     * every write path (literal, append, setitem) so the slot holds a float. */
    parity_case("parity", "widen_container", NULL);
}

void
test_parity_true_division_float(void)
{
    parity_case("parity", "true_division_float", NULL);
}

void
test_parity_comparison_bool(void)
{
    parity_case("parity", "comparison_bool_1", NULL);
    parity_case("parity", "comparison_bool_2", NULL);
}

void
test_parity_let_and_compound_assign(void)
{
    parity_case("parity", "let_and_compound_assign", NULL);
}

void
test_parity_fall_off_end_is_none(void)
{
    parity_case("parity", "fall_off_end_is_none", NULL);
}

void
test_parity_dict(void)
{
    /* int keys: get + len. {1:10,2:20} -> 10+20+2 = 32. */
    parity_case("parity", "dict_1", "main");
    /* str keys: insert into an empty dict, update via +=, read back -> 7. */
    parity_case("parity", "dict_2", "main");
    /* overwrite an existing key -> 9; insert grows the count. */
    parity_case("parity", "dict_3", "main");
    /* A non-hashable key reaching a dict via an untyped slot is a runtime
     * error on both backends (the static Dict[K,V] key type is checked; this
     * guards the `dict`/`any` path). */
    parity_case("parity", "dict_4", "main");
}

void
test_parity_set(void)
{
    /* Literal dedups; len counts uniques. {1,2,2,3,1} -> 3. */
    parity_case("parity", "set_1", "main");
    /* add + contains: add \"b\", then it is a member -> 1. */
    parity_case("parity", "set_2", "main");
    /* set() empty + add dedups -> 2; set(list) dedups a list -> 2. */
    parity_case("parity", "set_3", "main");
    parity_case("parity", "set_4", "main");
    /* A user task named `add` shadows the set builtin on BOTH backends (the
     * precedence lives in three places — lock their agreement). */
    parity_case("parity", "set_5", "main");
}

void
test_parity_tuple(void)
{
    /* A tuple iterates, indexes, and measures like a list on both backends:
     * 10+20+30 + t[0] + len = 60 + 10 + 3 = 73. */
    parity_case("parity", "tuple_1", "main");
    /* A one-tuple (trailing comma) and negative index. */
    parity_case("parity", "tuple_2", "main");
}

void
test_parity_range(void)
{
    /* range(stop) and range(start, stop, step) iterate identically on both
     * backends: sum(range(10)) = 45; sum(range(2,20,3)) = 2+5+8+11+14+17 = 57.
     */
    parity_case("parity", "range_1", "main");
    parity_case("parity", "range_2", "main");
    /* index + len + a negative index. */
    parity_case("parity", "range_3", "main");
    /* LAZY: a near-int64-max range broken early completes instantly on both
     * backends (nothing is materialised) -> 0+1+2+3+4 = 10. */
    parity_case("parity", "range_4", "main");
}

void
test_parity_iteration(void)
{
    /* `for` over a string yields its characters (a 1-char string each); count
     * them -> 3. Both backends iterate identically. */
    parity_case("parity", "iteration_1", "main");
    /* `for` over a set yields its (insertion-ordered) elements -> 10+20+30. */
    parity_case("parity", "iteration_2", "main");
    /* `for` over a dict yields its keys; sum the values via d[k]. */
    parity_case("parity", "iteration_3", "main");
    /* A comprehension over a string (its characters). */
    parity_case("parity", "iteration_4", "main");
    /* A comprehension building a set from a dict's keys. */
    parity_case("parity", "iteration_5", "main");
}

void
test_parity_generics(void)
{
    /* Generics are erased at runtime (a Box[int] is just a struct; a generic
     * task compiles once), so both backends run them identically. Box(5).value
     * = 5 + first([10,20,30]) = 10 -> 15. */
    parity_case("parity", "generics_1", "main");
    /* A generic task threading a generic-struct argument (T inferred). */
    parity_case("parity", "generics_2", "main");
}

void
test_parity_defaults(void)
{
    /* Default parameter values: omit an optional argument and get its default;
     * both backends bind identically. add(1)=1+10+100, add(1,2)=1+2+100,
     * add(1,2,3)=6 -> 111 + 103 + 6 = 220. */
    parity_case("parity", "defaults_1", "main");
    /* Keyword arguments (any order) + mixed positional/keyword. add(1,c=5)=16,
     * add(c=5,a=1)=16, add(1,b=2,c=3)=6 -> 38. */
    parity_case("parity", "defaults_2", "main");
    /* A default value is a fresh evaluation per call (no shared-mutable-default
     * gotcha): each collect() gets its own []. collect(1)=1, collect(2)=1 -> 2.
     */
    parity_case("parity", "defaults_3", "main");
    /* A non-literal default (a call), evaluated at the call site. base()=7;
     * f(1)=1+7, f(1,2)=1+2 -> 8 + 3 = 11. */
    parity_case("parity", "defaults_4", "main");
    /* A spawned call binds defaults + keyword args like a regular call (both
     * backends). work(a=5) -> 5 + default 100 = 105. */
    parity_case("parity", "defaults_5", "main");
}

void
test_parity_varargs(void)
{
    /* `*args` collects extra positional arguments into a list; both backends
     * build + iterate it identically. s(1)=1, s(1,2,3)=6, s(10)=10 -> 17. */
    parity_case("parity", "varargs_1", "main");
    /* `**kwargs` collects extra keyword arguments into a dict (str keys).
     * k()=0, k(x=5, y=10)=15 -> 15. */
    parity_case("parity", "varargs_2", "main");
    /* Combined: an optional param, then *args, then **kwargs. c(1)=1+2=3,
     * c(1,5,9)=1+5+9=15, c(1,5,9,x=100)=1+5+9+100=115 -> 133. */
    parity_case("parity", "varargs_3", "main");
}

void
test_parity_file(void)
{
    /* RUNS ON WINDOWS TOO, and it has to: this is the only pin the file
     * builtins have, and while its body was `#if !defined(_WIN32)` it printed
     * PASS there while asserting nothing — which is how `print(…, file=f)`
     * stayed broken on Windows for as long as it did. A RELATIVE path in the
     * CWD (Windows has no /tmp; a hardcoded POSIX absolute path is ENOENT
     * there) written with stdio, removed at the end. */
    const char *path = "velo_parity_file.tmp";
    const char *content = "one\ntwo\nthree\n"; /* 14 bytes, 3 lines */
    /* Unity longjmps out of a failing assertion, so the remove() at the end is
     * skipped on failure — clear any leftover here instead, and the test is
     * self-healing rather than leaving the build dir dirty for the next run. */
    (void)remove(path);
    FILE *seed = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(seed);
    TEST_ASSERT_EQUAL_size_t(strlen(content),
                             fwrite(content, 1, strlen(content), seed));
    TEST_ASSERT_EQUAL_INT(0, fclose(seed));

    char src[1024];
    snprintf(src, sizeof src,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match open(\"%s\"):\n"
             "        case IoError(p, c):\n            return 0 - c\n"
             "        case f:\n            s = read(f)\n            close(f)\n"
             "            return len(s)\n",
             path); /* both -> 14 */
    assert_parity(src, "main", GEXP_INT(14));
    snprintf(src, sizeof src,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match open(\"%s\"):\n"
             "        case IoError(p, c):\n            return 0 - c\n"
             "        case f:\n            return len(lines(f))\n",
             path); /* both -> 3 */
    assert_parity(src, "main", GEXP_INT(3));
    /* readline reads the first line with its newline ("one\n" = 4). */
    snprintf(src, sizeof src,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match open(\"%s\"):\n"
             "        case IoError(p, c):\n            return 0 - c\n"
             "        case f:\n            return len(readline(f))\n",
             path); /* both -> 4 */
    assert_parity(src, "main", GEXP_INT(4));
    /* File OUTPUT: write with print(…, file=f), then read it back. Both
     * backends write "a\nbb\n" (5 bytes) and read the same. (Each backend
     * overwrites the file and reads it, so the count is deterministic.) */
    snprintf(src, sizeof src,
             "task run(p: str) -> int ! IoError:\n    \"\"\"d\"\"\"\n"
             "    w: File = open(p, \"w\") !\n"
             "    print(\"a\", file=w)\n    print(\"bb\", file=w)\n"
             "    close(w)\n"
             "    r: File = open(p) !\n    return len(read(r))\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match run(\"%s\"):\n"
             "        case IoError(q, c):\n            return 0 - c\n"
             "        case n:\n            return n\n",
             path); /* both -> 5 */
    assert_parity(src, "main", GEXP_INT(5));
    /* write(f, s): raw write (no newline) returning the byte count; the file
     * holds "abcde" (5 bytes), and the sum of the two writes is 3+2=5. */
    snprintf(src, sizeof src,
             "task run(p: str) -> int ! IoError:\n    \"\"\"d\"\"\"\n"
             "    w: File = open(p, \"w\") !\n"
             "    n = write(w, \"abc\") + write(w, \"de\")\n"
             "    close(w)\n"
             "    r: File = open(p) !\n    return len(read(r)) + n - 5\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match run(\"%s\"):\n"
             "        case IoError(q, c):\n            return 0 - c\n"
             "        case n:\n            return n\n",
             path); /* both -> 5 (len 5 + n 5 - 5) */
    assert_parity(src, "main", GEXP_INT(5));
    /* `with open(...) as f:` auto-closes the file at block exit (flushing the
     * writes), so the read-back sees them. Both backends: "hello" (5). */
    snprintf(src, sizeof src,
             "task run(p: str) -> int ! IoError:\n    \"\"\"d\"\"\"\n"
             "    with open(p, \"w\") ! as w:\n"
             "        write(w, \"hello\")\n"
             "    with open(p) ! as r:\n"
             "        s: str = read(r)\n"
             "    return len(s)\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match run(\"%s\"):\n"
             "        case IoError(q, c):\n            return 0 - c\n"
             "        case n:\n            return n\n",
             path); /* both -> 5 */
    assert_parity(src, "main", GEXP_INT(5));
    /* Auto-close fires on an early `return` inside the block too: the write is
     * flushed before the function returns, so a re-open reads it back (7). */
    snprintf(src, sizeof src,
             "task w(p: str) -> int ! IoError:\n    \"\"\"d\"\"\"\n"
             "    with open(p, \"w\") ! as f:\n"
             "        write(f, \"flushed\")\n        return 1\n"
             "    return 0\n"
             "task rd(p: str) -> int ! IoError:\n    \"\"\"d\"\"\"\n"
             "    with open(p) ! as r:\n        s: str = read(r)\n"
             "    return len(s)\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    match w(\"%s\"):\n"
             "        case IoError(q, c):\n            return 0 - c\n"
             "        case x:\n            pass\n"
             "    match rd(\"%s\"):\n"
             "        case IoError(q, c):\n            return 0 - c\n"
             "        case n:\n            return n\n",
             path, path); /* both -> 7 */
    assert_parity(src, "main", GEXP_INT(7));
    (void)remove(path);
}

void
test_parity_chained_comparison(void)
{
    /* `low < value <= high` chains: in range, boundary, out of range, a
     * descending chain, a 3-comparison chain, short-circuit, and the
     * ==-stays-left-associative boundary. Source: lang_cases/chain.velo. */
    parity_case("chain", "in_range", "main");
    parity_case("chain", "boundary", "main");
    parity_case("chain", "out_of_range", "main");
    parity_case("chain", "descending", "main");
    parity_case("chain", "three_comparisons", "main");
    parity_case("chain", "short_circuit", "main");
    parity_case("chain", "mixed_eq_python", "main");
    parity_case("chain", "mixed_int_float_mid_int", "main");
    parity_case("chain", "mixed_int_float_mid_float", "main");
    parity_case("chain", "bool_mid_reused", "main");
    parity_case("chain", "sum_mid_reread", "main");
    parity_case("chain", "bool_float_mix", "main");
}

void
test_parity_kwonly_params(void)
{
    /* Keyword-only params (after a bare `*`) must be passed by keyword; both
     * backends bind them the same way. */
    parity_case("parity", "kwonly_params_1", "main"); /* 1 + 2*4 = 9 */
    /* A keyword-only param with a default, omitted at the call. */
    parity_case("parity", "kwonly_params_2", "main"); /* 15 + 105 = 120 */
}

void
test_parity_closures(void)
{
    /* A lambda that captures an enclosing variable by value. */
    parity_case("parity", "closures_1", "main"); /* 15 */
    /* A closure returned from a task (make_adder) + called by the caller. */
    parity_case("parity", "closures_2", "main"); /* 110 + 13 = 123 */
    /* A higher-order task taking an (int) -> int param + a task passed as a
     * value (its `Func` annotation was spelled out when `Func` became
     * reserved, gitea #621; the row flipped from 1305 to 67). */
    parity_case("parity", "closures_3", "main"); /* 42 + 25 = 67 */
    /* Capture-by-value: reassigning the captured variable after creation does
     * not change the closure's snapshot. */
    parity_case("parity", "closures_4", "main"); /* 1 (snapshot at creation) */
    /* An immediately-invoked lambda + a lambda calling a captured lambda. */
    parity_case("parity", "closures_5", "main"); /* inc(5)=6 + 10 = 16 */
    /* A nested lambda captures through: the inner sees the outer's param x AND
     * the outer scope's a. The outer's expected return types the inner
     * lambda's `y` (gitea #622; the row flipped from 1305 to 30). */
    parity_case("parity", "closures_6", "main"); /* 5 + 15 + 10 = 30 */
    /* A lambda whose body is a comprehension: the loop var is bound (not a
     * capture); base is captured. */
    parity_case("parity", "closures_7", "main"); /* 101 + 102 + 103 = 306 */
}

void
test_parity_match(void)
{
    /* Literal + or + guard + capture arms, tried in order (both backends). A
     * helper classifies; main sums: 0->10, 2->20 (1|2|3), 500->30 (guard),
     * 7->7 (capture) = 67. */
    parity_case("parity", "match_1", "main");
    /* Struct destructuring dispatches on the runtime type + binds fields:
     * Circle(3)->9, Rect(4,5)->20 = 29. */
    parity_case("parity", "match_2", "main");
    /* Nested struct patterns bind deep fields; a `_` ignores a field. */
    parity_case("parity", "match_3", "main");
    /* An unmatched subject falls through (no-op) -> the prior value survives.
     */
    parity_case("parity", "match_4", "main");
    /* String + None literal patterns. */
    parity_case("parity", "match_5", "main");
    /* Sequence patterns match a list by shape + destructure; both backends
     * agree. []→0, [5]→5, [2,3]→5, [2,3,4]→24 -> 34. */
    parity_case("parity", "match_6", "main");
    /* Mapping patterns match a dict containing keys (subset) + destructure.
     * {x:10,y:20}→30, {x:7}→7, {status:404}→404 (literal value) -> 441. */
    parity_case("parity", "match_7", "main");
    /* An empty mapping `{}` still requires a dict (not any value) — both
     * backends reject a non-dict subject (reached via an any-typed param). */
    parity_case("parity", "match_8", "main");
    /* Enum-value patterns (E.M, a distinct parse path) and a negative-number
     * literal. sgn(-1)=10, sgn(5)=30, kind(Sign.POS)=2 -> 42. */
    parity_case("parity", "match_9", "main");
    /* A TYPE-MISMATCHED literal pattern: `case 5:` (int) against a str subject
     * never matches (Python-style), and must NOT be de-boxed to a typed EQ that
     * would deref an int as a string pointer — it stays on the generic EQ while
     * the same-kind `case "a"`/`case "bb"` use the typed EQ_STR. "a"->2,
     * "bb"->3, "z"->4 -> 2 + 30 + 400 = 432. */
    parity_case("parity", "match_10", "main");
    /* NESTED literal field patterns: `Pt(0, y)` de-boxes the field-0 test to a
     * typed EQ_INT (the recorded scrutinee = the field type), while `Pt("z",
     * y)` — a str literal against the int field — stays on the generic EQ and
     * must not crash. locate(Pt(0,7))=1007, locate(Pt(3,4))=5 -> 1007 + 50 =
     * 1057. */
    parity_case("parity", "match_11", "main");
    parity_case("parity", "match_lit_none", "main");
}

void
test_parity_comprehension(void)
{
    /* List comprehension over a range: sum of x*x for x in 0..4 = 30. */
    parity_case("parity", "comprehension_1", "main");
    /* With a filter: sum of the evens in 0..9 = 20. */
    parity_case("parity", "comprehension_2", "main");
    /* Over an existing list (element expr uses the bound var). */
    parity_case("parity", "comprehension_3", "main");
    /* Set comprehension dedups: {x % 3 for x in 0..9} has 3 elements. */
    parity_case("parity", "comprehension_4", "main");
    /* Dict comprehension: {x: x*x for x in 0..3}; d[3]=9 + len 4 = 13. */
    parity_case("parity", "comprehension_5", "main");
    /* Nested: a comprehension whose element is itself a comprehension (a
     * list-of-lists); total length across rows of length 0,1,2,3 = 6. */
    parity_case("parity", "comprehension_6", "main");
}

void
test_parity_truthiness(void)
{
    /* TRUTHINESS IS REMOVED (misfit #5): these cases keep their historical
     * names but now pin the EXPLICIT-PREDICATE forms every old truthiness
     * idiom migrated to — int/list/str emptiness tests (_1), the default
     * idiom as mut+if (_2, 8080+42), the gate idiom (_3, 7), bool `not`
     * with the old values (_4), an int countdown with `!= 0` (_5), and the
     * container/float predicates summing 127 (_containers) — at parity on
     * both backends. */
    parity_case("parity", "truthiness_1", "main");
    parity_case("parity", "truthiness_2", "main");
    parity_case("parity", "truthiness_3", "main");
    parity_case("parity", "truthiness_4", "main");
    parity_case("parity", "truthiness_5", "main");
    parity_case("parity", "truthiness_containers", "main");
}

/* The return-THROUGH-with edge pin (the removal's survivor): the desugared
 * close is the only finally left, inlined at compile-time exit edges. */
void
test_parity_with_return_closes(void)
{
    parity_case("parity", "with_return_closes", "main");
    (void)remove("velo_wrc.tmp"); /* the case writes it into the CWD */
}

void
test_parity_break_continue(void)
{
    /* break exits the loop early: sum 0..99 but stop at 5 -> 0+1+2+3+4 = 10. */
    parity_case("parity", "break_continue_1", "main");
    /* continue skips the rest of the body: sum the evens in 0..9 -> 20. */
    parity_case("parity", "break_continue_2", "main");
    /* break in a while. */
    parity_case("parity", "break_continue_3", "main");
    /* Nested loops: break exits only the inner loop. inner sums 0+1 (break at "
     * j==2) each of 3 outer passes = 3, plus i (0+1+2) = 3 -> 6. */
    parity_case("parity", "break_continue_4", "main");
    /* break/continue run an intervening `finally` on the way out (both
     * backends): finally adds 100 each pass; break at i==2 -> 0+100 +1+100
     * +100 = 301. */
}

void
test_parity_nested_generics(void)
{
    /* A generic body that OPERATES on a var value (a == b) exercises runtime
     * monomorphization (the var resolves to int), and must reproduce the
     * golden. */
    parity_case("parity", "generic_eq", "main");
    parity_case("parity", "generic_method", "main");
    parity_case("parity", "struct_truthy", "main");
    parity_case("parity", "generic_multi_inst", "main");
    parity_case("parity", "generic_recursive", "main");
    parity_case("parity", "generic_method_recursive", "main");
    parity_case("parity", "generic_pair_method", "main");
    /* A generic task at 2+ distinct concrete instantiations is compiled into
     * one tag-free specialization per instantiation in the VM; a plain call and
     * a spawn each route to the specialization matching their argument types
     * (int -> EQ_INT eq -> 100; str -> EQ_STR neq -> 1; total 101). */
    parity_case("parity", "generic_task_multi", "main");
    /* Typed compound-assign: int +=/-= (ADD_INT/SUB_INT), float += int (mixed
     * -> I2F + ADD_FLOAT), float -= float, and a struct-field float +=/-= all
     * de-box to typed opcodes; the result 35 pins them. */
    parity_case("parity", "augassign_typed", "main");
    /* List[Point]: iterate a list of structs, reading each element's fields. */
    parity_case("parity", "nested_generics_1", "main");
    /* List[List[int]]: index the outer then the inner list. */
    parity_case("parity", "nested_generics_2", "main");
    /* Dict[str, List[int]]: a list-valued map. */
    parity_case("parity", "nested_generics_3", "main");
}

void
test_parity_enum(void)
{
    /* Auto-numbered members; `Color.BLUE` folds to 2; enum == enum. */
    parity_case("parity", "enum_1", "main");
    /* Explicit values + passed as an argument + compared. */
    parity_case("parity", "enum_2", "main");
    /* An enum crosses a normal call as a return value (it's an int at runtime).
     */
    parity_case("parity", "enum_3", "main");
}

void
test_parity_list_index_and_len(void)
{
    parity_case("parity", "list_index_and_len_1", NULL);
    parity_case("parity", "list_index_and_len_2", NULL);
    parity_case("parity", "list_index_and_len_3", NULL);
}

void
test_parity_for_in(void)
{
    parity_case("parity", "for_in_1", NULL);
    /* nested */
    parity_case("parity", "for_in_2", NULL);
}

void
test_parity_return_from_inside_loop(void)
{
    parity_case("parity", "return_from_inside_loop", "main");
}

void
test_parity_calls(void)
{
    parity_case("parity", "calls_1", "main");
    /* nested calls in one expression */
    parity_case("parity", "calls_2", "main");
    /* a call inside a loop */
    parity_case("parity", "calls_3", "main");
}

void
test_parity_top_level_sleep(void)
{
    /* Both park on a real timer at the entry top level and resume. */
    parity_case("parity", "top_level_sleep", NULL);
}

void
test_parity_domain_spawn_join(void)
{
    /* Both spawn children into a nursery and join. */
    parity_case("parity", "domain_spawn_join", "main");
}

void
test_parity_methods(void)
{
    /* A method call reads self's fields. Circle(3).area() + 3 = 12. */
    parity_case("parity", "methods_1", "main");
    /* Polymorphism: two structs with the same method name dispatch on the
     * concrete type. Sq(3).area() + Rect(4,4).area() = 9 + 16 = 25. */
    parity_case("parity", "methods_2", "main");
    /* A method taking an argument (self is implicit). Adder(10).add(4) = 14. */
    parity_case("parity", "methods_3", "main");
}

void
test_parity_protocol(void)
{
    /* A protocol-typed parameter accepts any struct that structurally satisfies
     * it; the method call dispatches on the concrete type. describe(Sq(3)) +
     * describe(Rect(4,5)) = 9 + 20 = 29. */
    parity_case("parity", "protocol", "main");
    /* A protocol-typed reference compares by identity and tests truthy by
     * non-None, tag-free (same result as the tag path). */
    parity_case("parity", "protocol_ref_eq_truthy", "main");
    /* A sum-typed reference (a variant struct at runtime) de-boxes the same
     * way — identity `==` + non-None truthiness — now that a sum projects to
     * VELO_LT_SUM instead of `any`. */
    parity_case("parity", "sum_ref_eq_truthy", "main");
}

void
test_parity_crlf_triple_string(void)
{
    /* A raw CRLF inside a triple-quoted string (a Windows checkout) normalizes
     * to LF, so its length is portable: "ab\r\ncd" (real CRLF) -> "ab\ncd" (5),
     * not 6. Both backends unescape identically. Regression for the reflection
     * example printing 32 instead of 31 on a CRLF checkout. */
    parity_case("parity", "crlf_triple_string", "main");
}

void
test_parity_task_reflection(void)
{
    /* `<taskname>.__flags__/.__doc__/.__name__` reflection (dunders) must fold
     * to the same values on both backends. sorter uses with-Domain/spawn -> 3.
     */
    parity_case("parity", "task_reflection", "main");
}

void
test_parity_triple_quoted_string(void)
{
    /* A multi-line triple-quoted string value (real newline preserved). */
    parity_case("parity", "triple_quoted_string", "main");
}

void
test_parity_recursive_struct_list(void)
{
    /* A self-referential struct terminated by None (nullable struct refs):
     * build a linked list and sum it recursively — both backends. */
    parity_case("parity", "recursive_struct_list_1", "main");
    /* Build the list by mutating `next` fields, then traverse with a while. */
    parity_case("parity", "recursive_struct_list_2", "main");
}

void
test_parity_recursive_struct_tree(void)
{
    /* A binary tree of structs (two self-references), counted recursively. */
    parity_case("parity", "recursive_struct_tree", "main");
}

void
test_parity_struct_construct_and_read(void)
{
    /* Positional construction + field reads, on both backends. */
    parity_case("parity", "struct_construct_and_read", "main");
}

void
test_parity_struct_mutation(void)
{
    /* Field assignment (plain + augmented) mutates the struct in place. */
    parity_case("parity", "struct_mutation", "main");
}

void
test_parity_struct_passed_to_function(void)
{
    /* A struct passed to a called task (same run — not a task boundary). */
    parity_case("parity", "struct_passed_to_function", "main");
}

void
test_parity_struct_returning_augmented_base(void)
{
    /* `bump(p).x += 100` — a side-effecting base of an augmented field assign.
     * Both backends must evaluate the base exactly once (the VM DUPs the struct
     * rather than recompiling the base), so they agree on the result. */
    parity_case("parity", "struct_returning_augmented_base", "main");
}

void
test_parity_error_struct_field_type(void)
{
    /* A wrong-typed construction argument errors on both backends. */
    parity_case("parity", "error_struct_field_type", "main");
}

void
test_parity_string_concat_compare_len(void)
{
    /* Literals, `+` concatenation, `==` comparison, and len() — on both
     * backends. (A string result would dangle past the pool, so return an int.)
     */
    parity_case("parity", "string_concat_compare_len", "main");
}

void
test_parity_string_escapes(void)
{
    /* \\t and \\n are single characters, so the length is 5 (a, tab, b, nl, c).
     */
    parity_case("parity", "string_escapes", "main");
}

void
test_parity_string_all_escapes(void)
{
    /* Exercise the whole unescape table on both backends via the concrete byte
     * length: `\\` `\"` `\r` are one char each, and `\z` (unknown) yields `z`.
     * "a\\b\"c\rz\z" -> a \ b " c CR z z = 8 bytes; `!=` a different string. */
    parity_case("parity", "string_all_escapes", "main");
}

void
test_parity_error_string_plus_int(void)
{
    /* `+` cannot mix a string and a number — both backends reject. */
    parity_case("parity", "error_string_plus_int", "main");
}

void
test_parity_await_future(void)
{
    /* Bind each spawn to a future, await both, combine: 20 + 40 = 60. */
    parity_case("parity", "await_future", "main");
}

void
test_parity_await_chained(void)
{
    /* await genuinely parks: the child runs only once the parent yields, so the
     * future is pending at the await. Feed one awaited result into the next
     * spawn's argument — a small dataflow chain. (No child `sleep`: that path
     * is covered by the dataflow example.) */
    parity_case("parity", "await_chained", "main");
}

void
test_parity_error_await_failed_child(void)
{
    /* A child whose body errors (division by zero) fails its future; the
     * awaiter surfaces that error. Both backends must agree on the failure. */
    parity_case("parity", "error_await_failed_child", "main");
}

void
test_parity_select_first_case(void)
{
    /* select over futures: children complete without sleeping, so the poll is
     * deterministic — the first case in source order whose future is ready
     * wins. (A `timeout`-fires path needs slow children, which only the VM
     * runs; it lives in test_lang_vm.c.) Both backends must pick case `a`. */
    parity_case("parity", "select_first_case", "main");
}

void
test_parity_select_timeout_arm_not_taken(void)
{
    /* A `timeout` arm is present but a case is ready immediately, so the
     * timeout never fires — deterministic on both backends (result 7). */
    parity_case("parity", "select_timeout_arm_not_taken", "main");
}

void
test_parity_select_return_in_arm(void)
{
    /* GRADUATED from error row 1304 by the joint lift: a `return` inside a
     * select arm now compiles and escapes with the Domain join on both
     * backends (the codegen suite's native_select_arm_return pins the join
     * ORDER; this row pins the VM/compiler agreement on the value). */
    parity_case("parity", "select_return_in_arm", "main");
}

void
test_parity_error_select_timeout_out_of_range(void)
{
    /* A timeout duration past 2^32-1 ms errors during arming (before any case
     * is polled) on both backends. */
    parity_case("parity", "error_select_timeout_out_of_range", "main");
}

/* ========================================================================== */
/* Control flow: if / elif / else, while, and/or/not, Ackermann              */
/* ========================================================================== */

void
test_parity_if_elif_else(void)
{
    parity_case("parity", "if_elif_else_1", "main");
    /* and the n == 0 / n < 0 arms */
    parity_case("parity", "if_elif_else_2", "main");
}

void
test_parity_while(void)
{
    /* iterative factorial */
    parity_case("parity", "while", NULL);
}

void
test_parity_boolean_operators(void)
{
    parity_case("parity", "boolean_operators_1", NULL);
    parity_case("parity", "boolean_operators_2", NULL);
    parity_case("parity", "boolean_operators_3", NULL);
    /* short-circuit: the div-by-zero RHS must not be evaluated either way */
    parity_case("parity", "boolean_operators_4", NULL);
    parity_case("parity", "boolean_operators_5", NULL);
}

void
test_parity_ackermann(void)
{
    /* ack(3,3)=61 keeps the parity corpus fast. Much deeper Ackermann is
     * exercised VM-side in test_lang_vm — its growable stacks go past a fixed
     * C-stack depth cap, so those aren't parity cases. */
    parity_case("parity", "ackermann", "main");
}

void
test_parity_error_non_bool_condition(void)
{
    /* Both reject a non-bool condition (the shared type checker now flags it as
     * VELO_ERROR_LANG_TYPE before either backend runs). */
    parity_case("parity", "error_non_bool_condition", NULL);
}

/* ========================================================================== */
/* Error programs: the failure code must match exactly                        */
/* ========================================================================== */

void
test_parity_error_division_by_zero(void)
{
    parity_case("parity", "error_division_by_zero", NULL);
}

void
test_parity_error_unbound_name(void)
{
    parity_case("parity", "error_unbound_name", NULL);
}

void
test_parity_string_functions(void)
{
    /* Native string builtins + indexing on both backends (fold to an int since
     * a string result can't be returned). */
    parity_case("parity", "string_functions_1", "main");
    parity_case("parity", "string_functions_2", "main");
    parity_case("parity", "string_functions_3", "main");
    parity_case("parity", "string_functions_4", "main");
    parity_case("parity", "string_functions_5", "main"); /* 65 + (-1) */
    /* chr accepts a float arg (truncates via as_double, no union misread); a
     * shrinking replace (new shorter than old) computes the length correctly.
     */
    parity_case("parity", "string_functions_6", "main");
}

void
test_parity_conversions(void)
{
    /* str()/int()/float() across the scalar kinds + string parsing, on both
     * backends. (str/float results can't be returned, so fold to an int.) */
    parity_case("parity", "conversions_1", "main");
    parity_case("parity", "conversions_2", "main");
    parity_case("parity", "conversions_3", "main");
}

/* Kept apart from the module cases below so these still run on a build with no
 * libffi: abs/min/max are the builtins that did NOT move, and need no bridge.
 */
void
test_parity_math_natives(void)
{
    parity_case("parity", "math_natives_3", "main");
    /* Variadic min/max cap at the shared arg limit; over it, both
     * backends reject at the shared checker (not one erroring and one running).
     */
    parity_case("parity", "math_natives_5", "main");
}

void
test_parity_math_module(void)
{
    /* libm is the `math` MODULE, reached over its `@native` registry rows, so
     * these import and must go through the loader (no libffi needed). Mix
     * float-returning (sqrt/sin) and int-returning (math's floor wrapper). */
    parity_case_loaded_pure("parity", "math_natives_1", "main");
    parity_case_loaded_pure("parity", "math_natives_2", "main");
    parity_case_loaded_pure("parity", "math_natives_4", "main");
    /* The `regex` module: `@native` rows over velo/lang/regexlang.h, so no
     * libffi either. Golden 1010. */
    parity_case_loaded_pure("parity", "regex_search", "main");
    /* Anchored capture extraction: group() (a str-returning row) + a
     * velo-side groups() loop building list[str]. Golden 11102632. */
    parity_case_loaded_pure("parity", "regex_captures", "main");
    /* Unanchored (leftmost) capture extraction: search_group/search_groups. The
     * offset scan seeds each position so ^/\b keep true meaning. Golden
     * 113020232. */
    parity_case_loaded_pure("parity", "regex_search_captures", "main");
    /* search_span: the byte span of a group of the leftmost match, one row
     * per end. Golden 1111111111111. */
    parity_case_loaded_pure("parity", "regex_search_span", "main");
}

/* DEC-TZWIN-1: the case to run for a named-zone ABBREVIATION check. On the
 * ICU arm (velo_tz_source() == "icu": real Windows, no TZif tree) ICU has no
 * "BST"/"IST"/"LMT"/"AEST"/"AEDT", so tz.c writes the IANA numeric form; the
 * `_icu` twin asserts exactly that, and every offset, exactly as the TZif case.
 * Chosen at RUN time, not by platform: wine reads the host's TZif tree. */
static const char *
tz_names_case(const char *tzif_case, const char *icu_case)
{
    return strcmp(velo_tz_source(), "icu") == 0 ? icu_case : tzif_case;
}

void
test_parity_datetime(void)
{
    /* The calendar core is PURE velo (civil-from-days over //), so it is
     * FFI-FREE and runs on every config — like limits/random/bits. Golden
     * 110722088 (fromtimestamp/isoformat/timestamp/weekday over fixed epochs).
     */
    parity_case_loaded_pure("parity", "datetime_calendar", "main");
    /* Fixed-offset time zones (at_offset/utcoffset/astimezone/is_aware) — pure
     * velo, so FFI-free and parity-tested value-for-value. Golden 1111111111.
     */
    parity_case_loaded_pure("parity", "datetime_tz", "main");
    /* Microsecond resolution (fromtimestamp_us/at_offset_us/timestamp_us + the
     * .ffffff isoformat field) — pure velo, parity-tested. Golden 1111111111.
     */
    parity_case_loaded_pure("parity", "datetime_micros", "main");
    /* Duration arithmetic (add/sub/diff in ms, bridging duration literals) —
     * pure velo, parity-tested value-for-value. Golden 11111111. */
    parity_case_loaded_pure("parity", "datetime_duration", "main");
    /* `dt + duration` / `dt - duration`: the DateTime __add__/__sub__ dunders
     * are sugar for add()/sub() (a duration is a whole-ms int), so the operator
     * equals the method. Pure velo, parity-tested. Golden 111111. */
    parity_case_loaded_pure("parity", "datetime_operators", "main");
    /* now() binds the real-time clock through an @native row, so it needs no
     * libffi. The clock value is non-deterministic; the pinned golden 11 is
     * a deterministic property (epoch round-trip exact + year sane). */
    parity_case_loaded_pure("parity", "datetime_now", "main");
    /* monotonic_ns() (gitea #413): @native, so NOT FFI-gated. Property pin
     * (never backwards, advances over a sleep) -> 11. */
    parity_case_loaded_pure("parity", "datetime_monotonic", "main");
    /* Named IANA zones via the OS zoneinfo @native rows (velo_tz_offset reads
     * TZif, or Windows' system ICU); both backends read the same DB, so
     * value-for-value parity and it matches `date`. Golden 11111111 on EVERY
     * source — offsets carry no DEC-TZWIN-1 twin (needs a system tzdata or
     * icu.dll). */
    parity_case_loaded_pure("parity", "datetime_zones", "main");
    /* Zone abbreviations (tzname()) from the OS zoneinfo designations —
     * value-for-value and matching `date` %Z. Golden
     * 1111111111 (named EDT/EST/…, and "" for naive/fixed/unknown). */
    parity_case_loaded_pure(
        "parity", tz_names_case("datetime_tznames", "datetime_tznames_icu"),
        "main");
    /* Far-future (2050) dates beyond the TZif table -> the POSIX-TZ footer rule
     * (incl. southern-hemisphere DST). value-for-value
     * and matching `date`. Golden 11111111. */
    parity_case_loaded_pure(
        "parity",
        tz_names_case("datetime_future_dst", "datetime_future_dst_icu"),
        "main");
    /* `dt + duration` on a named-zone value re-resolves its DST offset/abbr for
     * the new instant (the value carries its IANA zone) — spring-forward,
     * fall-back, southern-hemisphere, a zone-carrying round trip, and a frozen
     * fixed-offset value. value-for-value and matching
     * `date`. Golden 11111111. */
    parity_case_loaded_pure(
        "parity", tz_names_case("datetime_zone_dst", "datetime_zone_dst_icu"),
        "main");
    /* to_zone() re-renders an instant in a named zone (the method form of
     * in_zone), carrying the zone so the result DST-tracks — read from a naive
     * and a fixed-offset source. value-for-value and
     * matching `date`. Golden 11111111. */
    parity_case_loaded_pure("parity", "datetime_to_zone", "main");
}

void
test_parity_secrets(void)
{
    /* The `secrets` CSPRNG draws OS entropy through its `@native` row, so it
     * runs without libffi but is non-deterministic. The pinned golden 1 is a
     * deterministic PROPERTY (every draw in range, both bounds of
     * randbelow(10) appear over 500 draws — the unbiased mask/reject loop —
     * and raw draws are not a counter), so both backends agree though their
     * actual draws differ. */
    parity_case_loaded_pure("parity", "secrets_properties", "main");
}

void
test_parity_string_ordering_and_sort(void)
{
    /* Byte-lexicographic string ordering `< <= > >=` — a new typed op on both
     * backends (VM vm_str_cmp / codegen velo_cgstr_cmp, ordered identically).
     */
    parity_case("parity", "native_string_ordering", "main");
    /* The `char` type: char()/int(char)/str(char) + code-point comparison, on
     * both backends (char is int-represented; str(char) UTF-8-encodes via the
     * shared codec). FFI-free. */
    parity_case("parity", "char_ops", "main");
    parity_case("parity", "str_case_ascii_tables", "main");
    parity_case("parity", "char_literals", "main");
    parity_case("parity", "char_backslash", "main");
    parity_case("parity", "string_backslash_literals", "main");
    parity_case("parity", "char_list", "main");
    /* The pure-velo `sort` module: a generic stable merge sort. FFI-free, so it
     * runs on every config; one `sorted[T]` covers list[int] and list[str]. */
    parity_case_loaded_pure("parity", "sort_generic", "main");
    /* The pure-velo `argparse` module: FFI-free, so the _pure variant on every
     * config. Both backends must agree on the whole surface — option forms,
     * the `--` terminator, digit parsing, and every rejection. */
    parity_case_loaded_pure("parity", "argparse_basic", "main");
    parity_case_loaded_pure("parity", "argparse_errors", "main");
    parity_case_loaded_pure("parity", "argparse_help", "main");
    parity_case_loaded_pure("parity", "argparse_specs", "main");
    /* gitea #187 (DEC-CLS-7), the argparse v2 hybrid: bare option names, an
     * optional trailing `short`, and `parser()` replacing `make`. The four
     * cases above were RETARGETED onto the new call shape with their golden
     * values UNCHANGED (the underlying behaviour did not move); these four
     * are NEW, pinning what the migration itself could get wrong. */
    parity_case_loaded_pure("parity", "argparse_short_given_and_omitted",
                            "main");
    parity_case_loaded_pure("parity", "argparse_positional_via_rest", "main");
    parity_case_loaded_pure("parity", "argparse_leading_dash_refusal", "main");
    parity_case_loaded_pure("parity", "argparse_help_byte_identical", "main");
    /* The `__lt__`/`__le__` ORDERING dunder protocol: `< <= > >=` on a struct
     * dispatch to it (with `>`/`>=` reflecting), lowered as a struct method
     * call on both backends. */
    parity_case("parity", "struct_ordering", "main");
    /* The `__add__`/`__sub__`/`__mul__` ARITHMETIC dunder protocol: `+`/`-`/`*`
     * on a struct dispatch to it (LEFT operand only, no reflected __radd__),
     * lowered as a struct method call on both backends. The dunder's signature
     * fixes the operand/result types, so `Vec2 * int -> Vec2` works. */
    parity_case("parity", "operator_dunders", "main");
    /* A LOCAL generic sort over a struct with `__lt__`: pins STABILITY (equal-
     * key items keep order) — VM-only, since a list[struct] declines native
     * codegen. (The stdlib sort over a caller's struct is a cross-module
     * follow-up.) */
    parity_case("parity", "struct_generic_sort", "main");
    /* gitea #895: two instantiations of one generic are two types in every
     * checker door (a tuple's uniform element, a literal join, a nested
     * invariant position); one instantiation stays uniform. */
    parity_case("parity", "generic_tuple_var_index_rejected", "main");
    parity_case("parity", "generic_tuple_for_rejected", "main");
    parity_case("parity", "generic_list_literal_rejected", "main");
    parity_case("parity", "generic_nested_invariant_rejected", "main");
    parity_case("parity", "generic_tuple_uniform_index", "main");
    /* gitea #944: a sum converts to a protocol only when every variant
     * satisfies it. */
    parity_case("parity", "sum_to_protocol_variant_lacks_method_rejected",
                "main");
    parity_case("parity", "generic_fixpoint_arg_gained_rejected", "main");
    parity_case("parity", "generic_ternary_rejected", "main");
    parity_case("parity", "fn_tuple_mut_position_var_index_rejected", "main");
    parity_case("parity", "errunion_literal_join_rejected", "main");
    parity_case("parity", "chan_literal_join_rejected", "main");
    parity_case("parity", "fn_literal_join_rejected", "main");
    /* Function effects (docs/function-effects-design.md): an effectful
     * lambda does not fit a pure slot; gitea #920's closure is refused at
     * the store into the field its implicit __str__ calls. */
    parity_case_refused(
        "parity", "fx_lambda_parks_rejected",
        "cannot assign (int) parks -> int to 'f' of type (int) -> int");
    parity_case_refused(
        "parity", "fx_lambda_mutates_field_rejected",
        "field 'f' of 'S' expects (int) -> int, got (int) mutates -> int");
    parity_case_refused(
        "parity", "fx_lambda_passes_mutating_closure_rejected",
        "cannot assign (int) mutates -> int to 'f' of type (int) -> int");
    /* A compile-time fold reads the SETTLED effects (the settling copies run
     * before the check that folds). */
    parity_case("parity", "fx_typename_settled", "main");
}

void
test_parity_const_expr(void)
{
    /* A const's value is a constant EXPRESSION, folded into each use as a
     * cloned subtree and lowered by the ordinary emitters — so the two backends
     * must agree on it. const_expr_1 mixes arithmetic and a
     * const-references-const. */
    parity_case("parity", "const_expr_1", "main");
    /* The payoff: int_min from the pure-velo `limits` module. -INT64_MAX - 1 is
     * the value no literal can spell, and both backends compute the SAME
     * INT64_MIN from the expression. Pure velo, so it runs without libffi. */
    parity_case_loaded_pure("parity", "limits_int_min", "main");
    /* A type-conversion builtin over a constant is itself constant:
     * `float("inf")` / `float("nan")` are the only way to spell the IEEE
     * non-finite doubles. INF>1e300 is 1 and nan != nan is 1 -> 2. Self-
     * contained, so both backends agree on strtod's answer. */
    /* `in` on a List[str]/List[float] runs on the VM (by value); the C backend
     * declines these element types (its list_i64 scan is int64-only) and the
     * program falls to the VM, so this is a VM-only parity case. */
    parity_case("parity", "in_list_nonint", "main");
    /* Dict / tuple / nested-list `==` run on the VM (value_equal); the C
     * backend only lowers int64-slot List/Set equality, so these decline and
     * fall to the VM. VM-only parity case. */
    parity_case("parity", "container_eq_vm", "main");
    parity_case("parity", "const_conv_1", "main");
    /* And through the `math` module: math.inf / math.nan. It imports `math`
     * (whose @extern bindings need libffi to CALL) but only uses inf/nan, which
     * are float("inf")/float("nan") — no bridge — so it runs FFI-free. */
    parity_case_loaded_pure("parity", "math_inf_nan", "main");
    /* The pure-velo `random` module (SplitMix64): a seeded generator's draws
     * must match value-for-value across the two backends. It is FFI-free — velo
     * over signed-64-bit wrapping arithmetic — so it runs on every config. The
     * int case folds next()/randint(); random_float pins the float draw exactly
     * (a hex-float golden), which the int fold cannot constrain. */
    parity_case_loaded_pure("parity", "random_reproducible", "main");
    parity_case_loaded_pure("parity", "random_float", "main");
    /* The `bits` module (unsigned shift/compare/rotate) on its own: pure velo,
     * FFI-free, every config. random imports it, so the random cases above also
     * exercise the stdlib-imports-stdlib chain. */
    parity_case_loaded_pure("parity", "bits_unsigned_ops", "main");
}

void
test_parity_power_and_floordiv(void)
{
    /* ** (int power, right-assoc; float base for a negative exponent) and //
     * (floor division), on both backends. */
    parity_case("parity", "power_and_floordiv_1", "main");
    parity_case("parity", "power_and_floordiv_2", "main");
    parity_case("parity", "power_and_floordiv_3", "main");
    parity_case("parity", "power_and_floordiv_4", "main");
    parity_case("parity", "power_and_floordiv_5", "main");
}

void
test_parity_floor_modulo(void)
{
    /* `%` follows the sign of the divisor (Python), on both backends. */
    parity_case("parity", "floor_modulo_1", "main");
    parity_case("parity", "floor_modulo_2", "main");
    /* INT64_MIN // -1 and % -1 must wrap (a defined result), not raise SIGFPE.
     */
    parity_case("parity", "floor_modulo_3", "main");
    parity_case("parity", "floor_modulo_4", "main");
}

void
test_parity_list_mutation(void)
{
    /* Index assignment (plain, augmented, negative) + append, on both backends.
     */
    parity_case("parity", "list_mutation_1", "main");
    parity_case("parity", "list_mutation_2", "main");
    /* A mutation is visible through an alias (shared reference, Python-like).
     */
    parity_case("parity", "list_mutation_3", "main");
    /* An out-of-range index store errors identically. */
    parity_case("parity", "list_mutation_4", "main");
}

void
test_parity_bubble_sort(void)
{
    /* An in-place bubble sort exercises nested loops + index read/write + swaps
     * on both backends — the shape of the bubblesort benchmark. */
    parity_case("parity", "bubble_sort", "main");
}

void
test_parity_nqueens(void)
{
    /* N-Queens backtracking (recursion + a shared mutable board) — the shape of
     * the nqueens benchmark, small enough for a unit test. 6-queens has 4
     * solutions; both backends must agree. */
    parity_case("parity", "nqueens", "main");
}

void
test_parity_binary_trees(void)
{
    /* Binary trees built from a recursive `struct Node` (None = leaf) — the
     * binary_trees benchmark shape. depth 5 -> 2**6 - 1 == 63 nodes. */
    parity_case("parity", "binary_trees", "main");
}

void
test_parity_sum_dispatch(void)
{
    /* A sum-typed parameter accepts either variant struct, and `match`
     * dispatches on the concrete type identically on both backends:
     * area(Circle(3)) + area(Rect(4, 5)) == 9 + 20 == 29. */
    parity_case("parity", "sum_dispatch", "main");
    /* gitea #1995: a match over a tuple of sums whose arms cover every
     * combination, None included, is total; all nine pairs reach their arm. */
    parity_case("parity", "match_tuple_sums_total", "main");
}

void
test_parity_str_method(void)
{
    /* `__str__` renders a struct in `print`, recursing through a list; both
     * interpreters must produce the same result. */
    parity_case("parity", "str_method_ok", "main");
    /* A fault inside `__str__` (division by zero) aborts the print identically
     * on both backends. */
    parity_case("parity", "str_method_faults", "main");
    /* `__str__` may not suspend: a `sleep` inside it is a TYPE error on both
     * backends (gitea #472, tc_check_dunder_waits) — it was a runtime fault
     * on the VM and uncompilable C natively. */
    parity_case("parity", "str_method_suspends", "main");
    /* str(struct) stringifies through `__str__` / the opaque `#<Name>` form,
     * and a null (None) ref renders "None" — 8 + 5 + 4 == 17 on both backends.
     */
    parity_case("parity", "str_builtin", "main");
    /* `s[a:b]` (substring) / `xs[a:b]` (a new list) with full Python semantics
     * (omitted bounds, negative indices, clamping-never-faults). Both backends
     * share velo_lang_slice_bounds, so it is value-for-value. 11111111111. */
    parity_case("parity", "slicing", "main");
    /* A third `:step` segment (gitea #65 slice 1): xs[::2], the reversal
     * xs[::-1], explicit bounds with a positive/negative step, the same over
     * a string (including EXPLICIT bounds and a step together), an empty
     * result, and a step larger than the range. Both backends share the
     * extended velo_lang_slice_bounds/_count. 111111111. */
    parity_case("parity", "slicing_step", "main");
    /* A DYNAMIC (non-literal) zero step is a runtime fault on a LIST,
     * mirroring range()'s own zero-step check; a literal zero is a compile
     * error instead (pinned in test_lang_typecheck.c). */
    parity_case("parity", "slicing_step_zero_fault", "main");
    /* The STRING twin: velo_cgstr_slice_step's zero-step arm is a SEPARATE
     * early return from the list one, so it needs its own pin. */
    parity_case("parity", "slicing_step_zero_fault_str", "main");
    /* Dict view methods keys()/values() (insertion order) and get(k, default);
     * str- and int-keyed, int- and str-valued. Both dicts are insertion-ordered
     * on both backends, so value-for-value. 21119011. */
    parity_case("parity", "dict_views", "main");
}

void
test_parity_base_prefixed_literals(void)
{
    /* Hex/binary/octal literals parse to the same int on both backends. */
    parity_case("parity", "base_prefixed_literals_1", "main");
    parity_case("parity", "base_prefixed_literals_2", "main");
    /* A full-width hex bit pattern wraps into int64 (0xFF..FF == -1) — same on
     * both backends. */
    parity_case("parity", "base_prefixed_literals_3", "main");
    /* A decimal literal that exceeds int64 is a parse error on both backends
     * (no bignum), where a prefixed literal would wrap. */
    parity_case("parity", "base_prefixed_literals_4", "main");
}

void
test_parity_bitwise(void)
{
    /* & ^ | << >> ~ with Python precedence (& tighter than ^ tighter than |).
     */
    parity_case("parity", "bitwise_1", "main");
    parity_case("parity", "bitwise_2", "main");
    parity_case("parity", "bitwise_3", "main");
    parity_case("parity", "bitwise_4", "main");
    /* Precedence: 1 | 2 ^ 3 & 4 == 1 | (2 ^ (3 & 4)). */
    parity_case("parity", "bitwise_5", "main");
}

void
test_parity_error_bitwise_non_int(void)
{
    /* Bitwise on a float is a type error on both backends. */
    parity_case("parity", "error_bitwise_non_int", "main");
}

void
test_parity_error_convert_bad_string(void)
{
    /* A non-numeric string fails int() identically on both backends. */
    parity_case("parity", "error_convert_bad_string", "main");
}

void
test_parity_fstring_interpolation(void)
{
    /* Full-expression holes + literal braces desugar to the same concat AST, so
     * both backends agree. */
    parity_case("parity", "fstring_interpolation_1", "main");
    /* A hole calling a task. */
    parity_case("parity", "fstring_interpolation_2", "main");
    /* Raw strings: escapes are verbatim on both backends (the decoder takes the
     * raw path on the `r"` prefix, same lexeme in the VM and the emitted C). */
    parity_case("parity", "native_rstring", "main");
}

void
test_parity_format_spec(void)
{
    /* format specifiers (gitea #64 slice 1): the VM's nat_format and the C
     * backend's three velo_cg_format_* wrappers both call the ONE shared
     * formatlang.c core, so a spec cannot be rendered two different ways —
     * this pins the FORMATTED OUTPUT itself, not just "both backends agree
     * on SOME answer". */
    parity_case("parity", "format_spec_basic", "main");
    /* format() is also a plain callable builtin, not only reachable through
     * an f-string hole. */
    parity_case("parity", "format_builtin_direct", "main");
    /* A runtime type-vs-value mismatch (a non-literal spec, so it cannot be
     * caught earlier) faults identically on both backends — format() is
     * `-> str` with no error union, so this is node_has_fallible's
     * VELO_AST_CALL_BUILTIN_FORMAT arm, pinned rather than only hand-checked.
     */
    parity_case("parity", "format_bad_spec", "main");
    /* The hole scanner's quote-skip (DEC-64-5's other half, alongside the
     * bracket-nesting pin above): a ':' or '}' inside a quoted char literal
     * must not be mistaken for the hole's own syntax. */
    parity_case("parity", "format_scanner_quote_aware", "main");
    /* Slice 2 (gitea #64): the rest of the type set ('e'/'g' float,
     * 'x'/'X'/'o'/'b' int radix), the '0' zero-pad shortcut + `[fill]align`,
     * self-documenting `{x=}`, and the clean error for a float paired with
     * an int-radix type — see test_lang_codegen.c's native_format_spec_*
     * siblings for the cross-backend half of each of these. */
    parity_case("parity", "format_spec_radix", "main");
    parity_case("parity", "format_spec_zeropad_fill", "main");
    parity_case("parity", "fstring_self_doc", "main");
    parity_case("parity", "format_bad_radix_type", "main");
}

void
test_parity_error_unknown_function(void)
{
    parity_case("parity", "error_unknown_function", NULL);
}

void
test_parity_bool_is_int(void)
{
    /* Python bool-is-int on both backends: bool coerces to 0/1 in arithmetic,
     * comparison, bitwise, unary, and as a native argument. */
    parity_case("parity", "bool_is_int_1", "main");
    parity_case("parity", "bool_is_int_2", "main");
    parity_case("parity", "bool_is_int_3", "main");
    parity_case("parity", "bool_is_int_4", "main");
    /* 5 passes a bool where a native wants a NUMBER (abs's VELO_NAT_ARG_NUMBER
     * takes it as 0/1, and same-num keeps it int, which the declared `-> float`
     * then widens). It used to say sqrt(true), but the native table's arg rule
     * is more permissive than the language's own assignability, which widens
     * int->float and nothing else: now that math is velo code, math.sqrt is an
     * ordinary task and `sqrt(true)` is a type error (see
     * error_math_bool_arg). Keeping this on a native is the point — it is the
     * native rule that is under test. */
    parity_case("parity", "bool_is_int_5", "main");
    /* Compound assignment reaches the arith helper directly (not eval_binary),
     * so `x += true` must also treat the bool as int and stay int — `x % 2`
     * would error if x had become a float. */
    parity_case("parity", "bool_is_int_6", "main");
    /* A bool list index is its int value (xs[True] == xs[1]) on both backends.
     */
    parity_case("parity", "bool_is_int_7", "main");
}

/* `pass` does nothing, on both backends — and it is what makes a bare literal
 * statement unambiguously dead (the language has no empty block, so before this
 * a placeholder had to be a no-op literal, which the dead-statement lint now
 * flags). Runs the loop both ways: 0+1+3+4 = 8, then the while adds 10. */
void
test_parity_pass_statement(void)
{
    parity_case("parity", "pass_statement", "main");
}

void
test_parity_error_type_mismatch(void)
{
    /* None is not a number (unlike bool) — arithmetic on it errors on both. */
    parity_case("parity", "error_type_mismatch", NULL);
}

void
test_parity_error_call_arity(void)
{
    parity_case("parity", "error_call_arity", "main");
}

void
test_parity_error_return_a_list(void)
{
    parity_case("parity", "error_return_a_list", NULL);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_parity_parallel_for_pure_capture);
    RUN_TEST(test_parity_scalar_arithmetic);
    RUN_TEST(test_parity_int_exact_compare);
    RUN_TEST(test_parity_struct_identity_eq);
    RUN_TEST(test_parity_widen);
    RUN_TEST(test_parity_true_division_float);
    RUN_TEST(test_parity_comparison_bool);
    RUN_TEST(test_parity_let_and_compound_assign);
    RUN_TEST(test_parity_fall_off_end_is_none);
    RUN_TEST(test_parity_list_index_and_len);
    RUN_TEST(test_parity_dict);
    RUN_TEST(test_parity_set);
    RUN_TEST(test_parity_enum);
    RUN_TEST(test_parity_nested_generics);
    RUN_TEST(test_parity_tuple);
    RUN_TEST(test_parity_range);
    RUN_TEST(test_parity_break_continue);
    RUN_TEST(test_parity_with_return_closes);
    RUN_TEST(test_parity_truthiness);
    RUN_TEST(test_parity_comprehension);
    RUN_TEST(test_parity_iteration);
    RUN_TEST(test_parity_generics);
    RUN_TEST(test_parity_defaults);
    RUN_TEST(test_parity_varargs);
    RUN_TEST(test_parity_file);
    RUN_TEST(test_parity_chained_comparison);
    RUN_TEST(test_parity_kwonly_params);
    RUN_TEST(test_parity_closures);
    RUN_TEST(test_parity_match);
    RUN_TEST(test_parity_for_in);
    RUN_TEST(test_parity_return_from_inside_loop);
    RUN_TEST(test_parity_calls);
    RUN_TEST(test_parity_top_level_sleep);
    RUN_TEST(test_parity_domain_spawn_join);
    RUN_TEST(test_parity_methods);
    RUN_TEST(test_parity_protocol);
    RUN_TEST(test_parity_crlf_triple_string);
    RUN_TEST(test_parity_task_reflection);
    RUN_TEST(test_parity_triple_quoted_string);
    RUN_TEST(test_parity_recursive_struct_list);
    RUN_TEST(test_parity_recursive_struct_tree);
    RUN_TEST(test_parity_struct_construct_and_read);
    RUN_TEST(test_parity_struct_mutation);
    RUN_TEST(test_parity_struct_passed_to_function);
    RUN_TEST(test_parity_struct_returning_augmented_base);
    RUN_TEST(test_parity_error_struct_field_type);
    RUN_TEST(test_parity_string_concat_compare_len);
    RUN_TEST(test_parity_string_escapes);
    RUN_TEST(test_parity_string_all_escapes);
    RUN_TEST(test_parity_error_string_plus_int);
    RUN_TEST(test_parity_string_functions);
    RUN_TEST(test_parity_conversions);
    RUN_TEST(test_parity_math_natives);
    RUN_TEST(test_parity_math_module);
    RUN_TEST(test_parity_datetime);
    RUN_TEST(test_parity_secrets);
    RUN_TEST(test_parity_string_ordering_and_sort);
    RUN_TEST(test_parity_const_expr);
    RUN_TEST(test_parity_power_and_floordiv);
    RUN_TEST(test_parity_floor_modulo);
    RUN_TEST(test_parity_list_mutation);
    RUN_TEST(test_parity_bubble_sort);
    RUN_TEST(test_parity_nqueens);
    RUN_TEST(test_parity_binary_trees);
    RUN_TEST(test_parity_sum_dispatch);
    RUN_TEST(test_parity_str_method);
    RUN_TEST(test_parity_base_prefixed_literals);
    RUN_TEST(test_parity_bitwise);
    RUN_TEST(test_parity_error_bitwise_non_int);
    RUN_TEST(test_parity_error_convert_bad_string);
    RUN_TEST(test_parity_fstring_interpolation);
    RUN_TEST(test_parity_format_spec);
    RUN_TEST(test_parity_await_future);
    RUN_TEST(test_parity_await_chained);
    RUN_TEST(test_parity_error_await_failed_child);
    RUN_TEST(test_parity_select_first_case);
    RUN_TEST(test_parity_select_timeout_arm_not_taken);
    RUN_TEST(test_parity_select_return_in_arm);
    RUN_TEST(test_parity_error_select_timeout_out_of_range);

    RUN_TEST(test_parity_if_elif_else);
    RUN_TEST(test_parity_while);
    RUN_TEST(test_parity_boolean_operators);
    RUN_TEST(test_parity_ackermann);
    RUN_TEST(test_parity_error_non_bool_condition);

    RUN_TEST(test_parity_error_division_by_zero);
    RUN_TEST(test_parity_error_unbound_name);
    RUN_TEST(test_parity_error_unknown_function);
    RUN_TEST(test_parity_bool_is_int);
    RUN_TEST(test_parity_pass_statement);
    RUN_TEST(test_parity_error_type_mismatch);
    RUN_TEST(test_parity_error_call_arity);
    RUN_TEST(test_parity_error_return_a_list);

    return UNITY_END();
}
