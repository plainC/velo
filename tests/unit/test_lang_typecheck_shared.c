/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_shared.c
 * @brief The checker's `shared Dict` / `shared Set` rules (gitea #68 S1, S2)
 *        and the transaction block's (S3), cases in
 *        tests/lang_cases/typecheck/shared.velo and shared_txn.velo; the
 *        bulk ops' (#1064 L3a) in shared_bulk.velo, the snapshot reads'
 *        (L3c) in shared_snapshot.velo; the served Dict's (#1189 S1) in
 *        served.velo.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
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

/* Every S1 operation types, through a handle that is never `mut`. */
void
test_tc_shared_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_ok"));
}

/* The `shared` qualifier (DEC-68-24, DEC-68-29): every type position and
 * both construction forms type; `shared` stays an ordinary name; `shared` on
 * a T outside the qualifier's table names the table; a shared value is a
 * DISTINCT type, assignable neither to nor from its plain form; and the old
 * names are refused with the new spelling. */
void
test_tc_shared_qualifier(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "shared_qualifier_positions_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "shared_contextual_names_ok"));
    /* A generic clone's parameter spelling must read back as the argument
     * type (a spelling that dropped `shared` is a type error here). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "shared_generic_clone_spelling_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "shared_old_name_user_type_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_setdefault_ok"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_int_rejected",
         "`shared` qualifies Dict, Set and List for now, not int"},
        {"shared_struct_rejected",
         "`shared` qualifies Dict, Set and List for now, not P"},
        {"shared_to_plain_rejected",
         "cannot assign shared Dict[int, int] to 'p' of type Dict[int, int]"},
        {"shared_from_plain_rejected",
         "cannot assign Dict[int, int] to 'd' of type shared Dict[int, int]; "
         "copy one in with `shared Dict[int, int](d)`"},
        {"shared_param_from_plain_rejected",
         "expects shared Set[int], got Set[int]"},
        {"shared_nonempty_literal_rejected",
         "cannot assign Dict[int, int] to 'd' of type shared Dict[int, int]; "
         "copy one in with `shared Dict[int, int](d)`"},
        {"shared_set_from_plain_rejected",
         "cannot assign Set[int] to 'd' of type shared Set[int]; a shared Set "
         "is not copied from a Set yet"},
        {"shared_dotted_rejected",
         "`shared` does not qualify a module-qualified type"},
        {"shared_copy_type_mismatch_rejected",
         "shared Dict[int, int](d) copies a Dict[int, int], got Dict[str, "
         "int]"},
        {"shared_set_copy_rejected", "shared Set[int]() takes no arguments"},
        {"shared_old_annotation_rejected",
         "`SharedDict` was renamed: `shared` is a type qualifier, write "
         "`shared Dict[K, V]`"},
        {"shared_old_ctor_rejected",
         "`SharedSet()` was renamed: `shared` is a type qualifier, write "
         "`shared Set[T]()`"},
        {"shared_old_of_rejected",
         "`SharedDict.of(d)` was renamed: `shared` is a type qualifier, "
         "write `shared Dict[K, V](d)`"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* The case @p name is a PARSE error whose diagnostic holds @p want. */
static void
assert_parser_case_rejected(const char *name, const char *want)
{
    char *src = velo_case("typecheck", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                      velo_parse(&toks, &prog, &diag), name);
    TEST_ASSERT_NULL_MESSAGE(prog, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want), diag.error_msg);
    velo_token_list_destroy(&toks);
    free(src);
}

/* The `served` qualifier in the parser: contextual as `shared` is, written
 * once, never beside `shared`, and called when it stands in an expression. */
void
test_tc_served_qualifier_parse(void)
{
    assert_parser_case_rejected("served_type_qualifier_twice",
                                "`served` written twice");
    assert_parser_case_rejected("served_shared_qualifiers_rejected",
                                "`shared` and `served` exclude each other");
    assert_parser_case_rejected("served_type_qualifier_not_called",
                                "a `served` type in an expression constructs "
                                "one: `served Dict[...]()`");
}

/* `served Dict[K, V]` (gitea #1189 S1): every op types through a handle
 * that is never `mut`; it is a DISTINCT type (R104's rules; the qualifier's
 * own rows are just above), and since every op parks, each place a wait
 * is refused refuses one (a defer or errdefer body, so no cleanup can run an
 * op after the run's stop sweep has ended the owner; a generator; a dunder;
 * a shared transaction). */
void
test_tc_served(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "served_ok"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"served_set_rejected", "`served` qualifies Dict for now, not Set"},
        {"served_from_plain_rejected",
         "cannot assign Dict[int, int] to 'd' of type served Dict[int, int]; "
         "copy one in with `served Dict[int, int](d)`"},
        {"served_to_plain_rejected",
         "cannot assign served Dict[int, int] to 'p' of type Dict[int, int]"},
        {"served_to_shared_rejected",
         "cannot assign served Dict[int, int] to 'p' of type shared "
         "Dict[int, int]"},
        {"served_key_type_rejected", "served Dict key expects int, got str"},
        {"served_container_value_rejected",
         "a container cannot be a served Dict value (List[int])"},
        {"served_aug_str_rejected",
         "an augmented assignment on a served Dict needs int or float "
         "values, not str"},
        {"served_default_rejected",
         "a served Dict[int, int] cannot be a default value"},
        {"served_print_rejected",
         "printing served Dict[int, int] is not supported yet"},
        {"served_iteration_rejected",
         "served Dict.keys() is not supported yet (it needs iteration)"},
        {"served_chan_element_rejected",
         "served Dict[int, int] is not supported as a channel element"},
        {"served_lambda_capture_rejected",
         "a lambda cannot capture 'd' (served Dict[int, int])"},
        {"served_defer_rejected",
         "a defer body cannot wait (a served Dict operation)"},
        {"served_errdefer_rejected",
         "a defer body cannot wait (a served Dict operation)"},
        {"served_generator_rejected",
         "a generator body cannot suspend (a served Dict operation)"},
        {"served_dunder_rejected",
         "'__str__' cannot suspend (a served Dict operation)"},
        {"served_unpack_rejected",
         "cannot unpack served Dict[int, int]: it has no order to unpack"},
        {"served_transaction_rejected",
         "a transaction body may run more than once (a served Dict "
         "operation)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* `d[k] = d[k] + 1` outside a block is accepted with the §2.3 warning. */
void
test_tc_shared_two_ops_warns(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "shared_two_ops_warns", &diags, NULL));
    /* the index, the `get` and the `len` reads warn; a plain store does not
     */
    TEST_ASSERT_EQUAL_size_t(3, diags.count);
    for (size_t i = 0; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING,
                              diags.items[i].severity);
        TEST_ASSERT_EQUAL_STRING("two operations on a shared collection; use "
                                 "+= or a transaction",
                                 diags.items[i].msg);
        TEST_ASSERT_EQUAL_UINT32(6 + i, diags.items[i].line);
    }
    velo_lang_diag_list_destroy(&diags);
}

/* The served Dict's one-statement read-modify-write warns as a shared one
 * does; a plain store and `+=` do not. */
void
test_tc_served_two_ops_warns(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "served_two_ops_warns", &diags, NULL));
    static const uint32_t want_line[4] = {6, 7, 8, 11};
    TEST_ASSERT_EQUAL_size_t(4, diags.count);
    for (size_t i = 0; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING,
                              diags.items[i].severity);
        TEST_ASSERT_EQUAL_STRING("two operations on a served collection; a "
                                 "counter is one `d[k] += n`",
                                 diags.items[i].msg);
        TEST_ASSERT_EQUAL_UINT32(want_line[i], diags.items[i].line);
    }
    velo_lang_diag_list_destroy(&diags);
}

/* A store whose value reaches a read of the same collection through a local
 * warns too (v = d[k]; d[k] = v + 1, also through a second local); a
 * reassigned local, another handle's read and a transaction body do not. */
void
test_tc_rmw_via_local_warns(void)
{
    static const struct {
        const char *name;
        const char *want;
        uint32_t line[4];
        size_t count;
    } rows[] = {
        {"shared_rmw_via_local_warns",
         "two operations on a shared collection; use += or a transaction",
         {8, 11, 22},
         3},
        {"served_rmw_via_local_warns",
         "two operations on a served collection; a counter is one "
         "`d[k] += n`",
         {8, 11},
         2},
        /* a tuple target, a loop-carried store before its read, a branch
         * rebind; an unconditional rebind (line 24) still clears the taint */
        {"shared_rmw_misses_warn",
         "two operations on a shared collection; use += or a transaction",
         {7, 10, 17, 20},
         4},
    };
    for (size_t k = 0; k < sizeof rows / sizeof rows[0]; k++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            tc_case_diags("typecheck", rows[k].name, &diags, NULL));
        TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[k].count, diags.count,
                                         rows[k].name);
        for (size_t i = 0; i < diags.count; i++) {
            TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING,
                                  diags.items[i].severity);
            TEST_ASSERT_EQUAL_STRING(rows[k].want, diags.items[i].msg);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(rows[k].line[i],
                                             diags.items[i].line, rows[k].name);
        }
        velo_lang_diag_list_destroy(&diags);
    }
}

/* Each shape not supported yet is refused, naming the feature. */
void
test_tc_shared_refusals(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_unannotated_rejected",
         "a shared Dict takes a key and a value type (shared Dict[K, V])"},
        {"shared_struct_key_rejected",
         "a shared collection's key must be int, enum, char, bool, str or "
         "bytes for now; a struct key is not supported yet"},
        {"shared_struct_key_no_dunders",
         "a struct set element ('P') needs both __eq__ and __hash__ so it can "
         "be compared by value"},
        {"shared_struct_value_rejected",
         "a struct value (P) is not supported yet"},
        {"shared_container_value_rejected",
         "a container cannot be a shared Dict value (List[int])"},
        {"shared_float_key_rejected", "a set element must be int, str"},
        {"shared_tuple_rejected",
         "`shared` qualifies Dict, Set and List for now, not Tuple"},
        {"shared_iterate_rejected",
         "iterating shared Dict[int, int] is not supported yet"},
        {"shared_keys_rejected",
         "shared Dict.keys() is not supported yet (it needs iteration)"},
        {"shared_method_rejected", "shared Dict has no method 'pop' (it has "
                                   "get, setdefault, update and copy)"},
        {"shared_setdefault_default_rejected",
         "setdefault() default expects int, got str"},
        {"shared_setdefault_arity_rejected",
         "setdefault() takes a key and a default value"},
        {"shared_print_rejected",
         "printing shared Dict[int, int] is not supported yet"},
        {"shared_aug_bool_rejected", "needs int or float values, not bool"},
        {"shared_aug_str_rejected", "needs int or float values, not str"},
        {"shared_aug_int_div_rejected",
         "cannot assign float to a shared Dict of int values"},
        {"shared_set_index_rejected", "a shared Set has no index"},
        {"shared_of_rejected",
         "a container cannot be a shared Dict value (List[int])"},
        {"shared_spawn_result_rejected",
         "a spawned task cannot return shared Dict[int, int]: it carries a "
         "shared collection"},
        {"shared_chan_elem_rejected", "is not supported as a channel element"},
        {"shared_default_rejected",
         "a shared Dict[int, int] cannot be a default value; mint one and "
         "pass it in"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* `shared List[T]` (S5): every operation types; each shape that would move
 * elements, read them all, or is not supported yet is refused by name. */
void
test_tc_shared_list(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_list_ok"));
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "shared_list_txn_ok", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count); /* one snapshot: no warning */
    velo_lang_diag_list_destroy(&diags);
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "shared_list_two_ops_warns", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING(
        "two operations on a shared collection; use a transaction",
        diags.items[0].msg);
    velo_lang_diag_list_destroy(&diags);
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_list_struct_rejected",
         "a struct element (P) is not supported yet"},
        {"shared_list_container_rejected",
         "a container cannot be a shared List element (List[int])"},
        {"shared_list_arity_rejected",
         "a shared List takes one element type (shared List[T])"},
        {"shared_list_insert_rejected",
         "a shared List has no insert(): inserting or removing in the middle "
         "would move every later element"},
        {"shared_list_remove_rejected", "a shared List has no remove()"},
        {"shared_list_extend_type_rejected",
         "cannot extend shared List[int] with List[str]"},
        {"shared_list_extend_set_rejected",
         "extend() takes a List, got Set[int] (build one with a "
         "comprehension: [v for v in ...])"},
        {"shared_list_extend_shared_rejected",
         "extend() from a shared List[int] is not supported yet (it reads "
         "every element)"},
        {"shared_list_extend_arity_rejected", "extend() takes one list"},
        {"shared_list_extend_free_rejected",
         "'extend' is a method; call it as <list>.extend(...)"},
        {"shared_list_unknown_method_rejected",
         "a shared List has no method 'sort' (it has append, extend, pop and "
         "copy)"},
        {"shared_list_pop_index_rejected",
         "a shared List's pop() takes no index"},
        {"shared_list_del_rejected", "cannot del from a shared List"},
        {"shared_list_txn_slice_rejected",
         "'slicing' reads every entry of the block's own shared collection: "
         "not supported inside its transaction block"},
        {"shared_list_txn_in_rejected",
         "'in' reads every entry of the block's own shared collection"},
        {"shared_list_txn_copy_other_rejected",
         "'copy()' reads another shared collection inside a transaction "
         "block"},
        {"shared_list_txn_iterate_rejected",
         "'iteration' reads every entry of the block's own shared "
         "collection"},
        {"shared_list_aug_str_rejected",
         "an augmented assignment on a shared List needs int or float "
         "elements, not str"},
        {"shared_list_aug_float_rejected",
         "cannot assign float to a shared List of int elements"},
        {"shared_list_aug_div_rejected",
         "cannot assign float to a shared List of int elements (`/` divides "
         "to a float; use `//=`)"},
        {"shared_list_aug_bitwise_float_rejected",
         "'bitwise operator' requires integer operands, got float and int"},
        {"shared_list_txn_negative_aug_rejected",
         "a negative index on a shared List inside its transaction block "
         "reads the length"},
        {"shared_list_append_type_rejected",
         "append() on a shared List[int] expects int, got str"},
        {"shared_list_index_type_rejected",
         "an index must be an integer, got str"},
        {"shared_list_assign_type_rejected",
         "cannot assign str to a shared List of int"},
        {"shared_list_from_list_rejected",
         "copy one in with `shared List[int](xs)`"},
        {"shared_list_copy_in_type_rejected",
         "shared List[int](xs) copies a List[int], got List[str]"},
        {"shared_list_copy_in_set_rejected",
         "shared List[int](xs) copies a List[int], got Set[int]"},
        {"shared_list_copy_in_shared_rejected",
         "shared List[int](xs) from a shared List[int] is not supported yet "
         "(it reads every element)"},
        {"shared_list_copy_in_arity_rejected",
         "shared List[int]() takes no argument, or one List to copy"},
        {"shared_list_txn_pop_rejected",
         "`pop` of a shared List inside its transaction block reads the "
         "length; pop before or after the block"},
        {"shared_list_txn_len_rejected",
         "`len` of a shared collection inside a transaction"},
        {"shared_list_txn_negative_read_rejected",
         "a negative index on a shared List inside its transaction block "
         "reads the length"},
        {"shared_list_txn_negative_store_rejected",
         "a negative index on a shared List inside its transaction block "
         "reads the length"},
        {"shared_list_txn_other_rejected",
         "a transaction commits one collection's root: this operation is on "
         "another shared collection"},
        {"shared_list_print_rejected",
         "printing shared List[int] is not supported yet"},
        {"shared_list_bulk_rejected",
         "a shared List[int] has no in-place operators; append() adds an "
         "element, extend() a List"},
        {"shared_list_spawn_result_rejected",
         "a spawned task cannot return shared List[int]: it carries a shared "
         "collection"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* The transaction block (S3): every accepted shape, and the two reads of
 * `d[k] = d[k] + 1` in a block raise no warning (one snapshot). */
void
test_tc_shared_txn_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_txn_ok"));
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_diags("typecheck",
                                        "shared_txn_two_ops_no_warning", &diags,
                                        NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* A body may re-run: one refusal per rule leaf (§4.2), DEC-68-10's one
 * collection, DEC-68-18's `len`, and the block's own shape. */
void
test_tc_shared_txn_refusals(void)
{
    static const char rerun[] = "a transaction body may run more than once";
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_txn_len_rejected",
         "`len` of a shared collection inside a transaction"},
        {"shared_txn_other_coll_rejected",
         "a transaction commits one collection's root: this operation is on "
         "another shared collection"},
        {"shared_txn_other_coll_in_rejected",
         "a transaction commits one collection's root"},
        {"shared_txn_nested_rejected", "a transaction inside a transaction"},
        {"shared_txn_not_shared_rejected",
         "transaction() is a shared Dict, Set or List method, got "
         "Dict[int, int]"},
        {"shared_txn_call_receiver_rejected",
         "a transaction opens a collection held in a name or a field"},
        {"shared_txn_method_call_rejected",
         "shared Dict.transaction() opens a block"},
        {"shared_txn_sleep_rejected", "(sleep) — it cannot wait or have a "
                                      "side effect"},
        {"shared_txn_coop_rejected", "(a coop loop)"},
        {"shared_txn_recv_rejected", "(recv)"},
        {"shared_txn_callee_sleeps_rejected", "(sleep via 'nap')"},
        {"shared_txn_print_rejected", "(print)"},
        {"shared_txn_callee_prints_rejected", "(print via 'say')"},
        {"shared_txn_file_rejected", "(write)"},
        {"shared_txn_send_rejected", "(send)"},
        {"shared_txn_extern_rejected", "(cx)"},
        {"shared_txn_mutating_fn_rejected", "(a function value that mutates)"},
        {"shared_txn_callee_shared_op_rejected",
         "(a shared-collection operation via 'put')"},
        {"shared_txn_spawn_rejected", "a transaction body cannot spawn a task"},
        {"shared_txn_domain_rejected",
         "a transaction body cannot open a Domain"},
        {"shared_txn_defer_rejected", "a transaction body cannot hold a defer"},
        {"shared_txn_errdefer_rejected",
         "a transaction body cannot hold an errdefer"},
        {"shared_txn_yield_rejected", "a transaction body cannot yield"},
        {"shared_txn_return_rejected",
         "a transaction body cannot return out of it"},
        {"shared_txn_break_rejected",
         "a transaction body cannot break out of it"},
        {"shared_txn_continue_rejected",
         "a transaction body cannot continue a loop outside it"},
        {"shared_txn_rebind_rejected",
         "it cannot assign 'total', declared before the block"},
        {"shared_txn_mutate_outer_rejected",
         "append() mutates 'xs', declared before the block"},
        {"shared_txn_mutate_self_rejected",
         "an augmented assignment mutates 'self'"},
        {"shared_txn_mutating_method_rejected",
         "it calls 'Ctr.inc', which mutates its receiver"},
        {"shared_txn_mutate_alias_rejected",
         "a `mut` local bound to a value that is not fresh"},
        {"shared_txn_mutate_alias_call_rejected",
         "a `mut` local bound to a value that is not fresh"},
        {"shared_txn_mutate_alias_method_index_one_rejected",
         "a `mut` local bound to a value that is not fresh"},
        {"shared_txn_mutate_alias_cond_rejected",
         "a `mut` local bound to a value that is not fresh"},
        {"shared_txn_recursive_rejected",
         "(a shared-collection operation via 'a')"},
        {"shared_txn_recursive_via_str_rejected",
         "(a shared-collection operation via 'W.__str__' -> 'a')"},
        {"shared_txn_cancel_rejected", "(cancel)"},
        {"shared_txn_sock_write_rejected", "(sock_write)"},
        {"shared_txn_dunder_nested_rejected",
         "(a shared-collection operation via 'View.__str__')"},
        {"shared_txn_dunder_str_prints_rejected", "(print via 'P.__str__')"},
        {"shared_txn_dunder_hash_prints_rejected", "(print via 'K.__hash__')"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* Every rule-1 / rule-3 / rule-2 refusal says why. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "shared_txn_print_rejected", rerun));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "shared_txn_rebind_rejected", rerun));
}

/* The bulk ops on a shared receiver with a plain source (gitea #1064 L3a,
 * tests/lang_cases/typecheck/shared_bulk.velo) type through handles that are
 * never `mut`, buffered in a block too. */
void
test_tc_shared_bulk_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_bulk_ok"));
}

/* `^=` has no one-commit form; `&=` and every whole-collection read are
 * refused on a block's root; `d = d | o` names the in-place form; each
 * refusal says why. */
void
test_tc_shared_bulk_refusals(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_bulk_reassign_rejected",
         "cannot assign Dict[int, int] to 'd' of type shared Dict[int, int]; "
         "'|=' updates it in one commit"},
        {"shared_bulk_reassign_set_rejected",
         "cannot assign Set[int] to 's' of type shared Set[int]; '-=' updates "
         "it in one commit"},
        {"shared_bulk_reassign_method_rejected",
         "'|=' updates it in one commit"},
        {"shared_bulk_symdiff_rejected",
         "'^=' is not defined for a shared Set (it has no one-commit form)"},
        {"shared_bulk_dict_minus_rejected", "'-=' is not defined for Dict"},
        {"shared_bulk_wrong_source_rejected",
         "update() on shared Set[int] takes a Set[int] or a List of int, got "
         "Dict[int, int]"},
        {"shared_bulk_elem_mismatch_rejected",
         "update() on shared Set[int] takes a Set[int] or a List of int, got "
         "List[str]"},
        {"shared_bulk_txn_intersect_rejected",
         "'&=' on shared Set[int] in its transaction block reads every key: "
         "not supported yet"},
        {"shared_bulk_txn_symdiff_rejected",
         "'^=' is not defined for a shared Set"},
        {"shared_bulk_txn_new_rejected",
         "'-' reads every entry of the block's own shared collection"},
        {"shared_bulk_txn_other_root_rejected",
         "this operation is on another shared collection"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* The forms that read a whole shared operand from one snapshot (gitea #1064
 * L3c, tests/lang_cases/typecheck/shared_snapshot.velo) type as their plain
 * twins, through handles that are never `mut`. */
void
test_tc_shared_snapshot_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "shared_snapshot_ok"));
}

/* Inside a transaction block a whole-collection read is refused: of the
 * block's own root (B10, as `len`) and of another collection (DEC-68-23),
 * directly or through a call. */
void
test_tc_shared_snapshot_refusals(void)
{
    static const char *const own = "reads every entry of the block's own "
                                   "shared collection: not supported inside "
                                   "its transaction block";
    static const char *const other = "reads another shared collection inside "
                                     "a transaction block";
    /* Automatic, not static: `own` / `other` are not constant expressions in
     * ISO C (MSVC refuses them as initializers of a static aggregate). */
    const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"shared_snapshot_txn_copy_rejected", own},
        {"shared_snapshot_txn_subset_rejected", own},
        {"shared_snapshot_txn_update_self_rejected", own},
        {"shared_snapshot_txn_other_rejected", other},
        {"shared_snapshot_txn_other_source_rejected", other},
        {"shared_snapshot_txn_other_copy_rejected", other},
        {"shared_snapshot_txn_callee_rejected",
         "a shared-collection operation via 'snap'"},
        {"shared_snapshot_copy_args_rejected", "copy() takes no arguments"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* Each names its op and the way out. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "shared_snapshot_txn_subset_rejected",
                          "'issubset()' reads"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "shared_snapshot_txn_other_rejected",
                          "copy it before the block"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_shared_ok);
    RUN_TEST(test_tc_shared_qualifier);
    RUN_TEST(test_tc_served_qualifier_parse);
    RUN_TEST(test_tc_served);
    RUN_TEST(test_tc_shared_two_ops_warns);
    RUN_TEST(test_tc_shared_refusals);
    RUN_TEST(test_tc_shared_list);
    RUN_TEST(test_tc_shared_txn_ok);
    RUN_TEST(test_tc_served_two_ops_warns);
    RUN_TEST(test_tc_rmw_via_local_warns);
    RUN_TEST(test_tc_shared_txn_refusals);
    RUN_TEST(test_tc_shared_bulk_ok);
    RUN_TEST(test_tc_shared_bulk_refusals);
    RUN_TEST(test_tc_shared_snapshot_ok);
    RUN_TEST(test_tc_shared_snapshot_refusals);
    return UNITY_END();
}
