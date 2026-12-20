/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_crossings_spawn.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * spawn arguments, task-boundary crossings and captured locals.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/crossings_spawn.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/loader.h" /* velo_lang_loaded_t */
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

/* gitea #567 S4 (docs/function-values-design.md §3.4): a function value
 * crosses a task boundary by COPYING its captures, and a Socket / File / Chan
 * / Future / TlsConn (or a struct holding one) has no copy -- so a lambda may
 * not capture such a value, refused at the capture (lambda_capture_crosses_ok)
 * since a crossing site sees only the signature. PLANT: drop the IDENT arm's
 * call and every row but the last passes the check. No Future row: a future
 * has no spellable type (`Future[T]` is not an annotation) and no expression
 * reads one but `await`, a statement -- a lambda cannot capture one today;
 * the reach walk names it so the rule needs no edit when it can. */
void
test_tc_lambda_capture_task_bound(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"lambda_capture_chan_refused",
         "a lambda cannot capture 'ch' (Chan[int])"},
        {"lambda_capture_socket_refused",
         "a lambda cannot capture 's' (Socket)"},
        {"lambda_capture_file_refused", "a lambda cannot capture 'fh' (File)"},
        {"lambda_capture_struct_chan_refused",
         "a lambda cannot capture 'b' (Box)"},
        /* a generic implementor behind a protocol, instantiated with a
         * channel: settled after the fixpoint, over the recorded instances */
        {"lambda_capture_generic_protocol_may_hold_chan_refused",
         "an instance of it holds"},
        /* gitea #707: the held concrete type is walked; a rebinding or a
         * loop that changes it falls back to the declared protocol */
        {"lambda_capture_concrete_protocol_chan_refused",
         "a lambda cannot capture 's' (Sized): a function value crosses"},
        {"lambda_capture_concrete_protocol_rebound_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_loop_rebound_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_join_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_while_cond_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_while_cond_if_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_continue_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_break_refused",
         "an instance of it holds"},
        {"lambda_capture_concrete_protocol_defer_refused",
         "an instance of it holds"},
        /* the E7 cell at any depth: a function value NESTED in a channel
         * element (a struct field, a List element) is refused statically
         * (the VM's new FUNC deep copy would otherwise run the send) */
        {"chan_elem_struct_fn_field_refused",
         "it holds a function value, which does not cross a channel"},
        {"chan_elem_list_of_fn_refused",
         "it holds a function value, which does not cross a channel"},
        /* gitea #1832: only a bare PURE function value crosses */
        {"chan_mutating_function_value_refused",
         "only a pure function value is carried on a channel"},
        {"chan_parking_function_value_refused",
         "only a pure function value is carried on a channel"},
        /* a generic implementor / variant instantiated with a function type:
         * settled after the fixpoint over the recorded instances */
        {"chan_elem_generic_protocol_fn_refused",
         "it holds a function value, which does not cross a channel"},
        {"chan_elem_generic_variant_fn_refused",
         "it holds a function value, which does not cross a channel"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[r].name, rows[r].want),
            rows[r].name);
    }
    /* a lambda body has no open Domain (gitea #546 G7): the checker refuses
     * it, so the VM compiler's spawn belt stays dead */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        tc_case_types_msg("typecheck",
                          "lambda_spawn_inside_enclosing_domain_refused",
                          "spawn is only allowed inside a Domain block"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "lambda_beside_chan_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "chan_pure_function_value_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "chan_elem_generic_protocol_int_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "lambda_capture_concrete_protocol_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "lambda_capture_concrete_protocol_rebound_ok"));
}

/* #58: the Domain-NAME rule lives in the CHECKER (the one pass both
 * backends run), so `spawn ... inside e` / `e.cancel()` / naming a shadowed
 * OUTER Domain are the same NAME error on both paths. Acceptance already
 * agreed (the codegen gate's blanket decline, #60 4c); what the checker
 * home buys is the REAL error on both, from one rule copy. Same code and
 * message as the VM compiler's arms — both now defence-in-depth. */
void
test_typecheck_domain_names(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "domain_name_spawn_unknown",
                          "spawn refers to an unknown domain 'e'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "domain_name_cancel_unknown",
                          "cancel refers to an unknown domain 'e'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "domain_name_outer_shadowed",
                          "spawn refers to an unknown domain 'outer'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        tc_case_types_msg("typecheck", "domain_name_spawn_outside",
                          "spawn is only allowed inside a Domain block"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "domain_name_cancel_outside",
                                            "unbound name 'd'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "domain_name_legal_shapes"));
}

/* gitea #285: a spawn's target must be a plain, statically-resolvable named
 * task — every shape the VM's SPAWN arm (fn_lookup/coro_lookup on a bare
 * IDENT) and the native gate's spawn_target_decl would otherwise refuse (or,
 * for a shadowed IDENT, silently mis-resolve) is now a compile-time error
 * from the one checker both backends share, instead of a late VM failure
 * paired with a silent native decline. The plain dotted CALL (outside
 * `spawn`) stays accepted — only the spawn form of that shape is new. */
void
test_typecheck_spawn_target_named_task(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "spawn_target_protocol_method_rejected",
                          "spawn needs a named task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "spawn_target_struct_method_rejected",
                          "spawn needs a named task"));
    /* A dotted-module callee needs a real cross-file import resolved (a bare
     * parse leaves `import math` an unresolved IMPORT node), so these use
     * the LOADER-backed helpers, like math_inf_nan_ok above. gitea #279
     * widened the checker to ADMIT this shape when it resolves to an
     * ordinary task — see test_typecheck_spawn_target_dotted_module below
     * for the full accept/reject matrix that widening needs (alias, private,
     * unknown, `@extern`); this function keeps only the method/function-
     * value shapes #285 rejected, which #279 leaves untouched. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "spawn_target_function_value_rejected",
                          "cannot spawn 'other': a local value shadows the "
                          "task name here"));
    /* The review-fixed sibling: sig_lookup runs BEFORE sym_find, so a local
     * with no same-named task at all gets the truthful "unknown task"
     * message rather than the shadow wording (which would falsely imply a
     * task named 'h' exists somewhere to be shadowed). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "spawn_target_local_no_task_rejected",
                          "unknown task 'h'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_target_dotted_module_accepted"));
}

/* gitea #279: the checker-level accept/reject matrix for a MODULE-DOTTED
 * spawn target, widening #285's blanket dotted rejection above. #285's
 * `spawn_target_module_dotted_rejected` case is GONE from this file (its
 * checker-error assertion would now be false) — it lives on, repurposed, as
 * spawn_target_dotted_task_accepted's positive control in the previous
 * function; this function pins the cases #279 actually adds: an ordinary
 * dotted task is admitted, an ALIASED import resolves identically, and a
 * dotted target that is private / unknown / an `@extern` still stays
 * rejected (each with its OWN distinguishable message, since a caller
 * fixing one must not be misled by another's wording). */
void
test_typecheck_spawn_target_dotted_module(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_target_dotted_task_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "spawn_target_dotted_alias_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "spawn_target_dotted_extern_rejected",
                           "not an '@extern'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_loaded_msg("typecheck", "spawn_target_dotted_private_rejected",
                           "'_floor' is private to module 'math'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_loaded_msg("typecheck", "spawn_target_dotted_unknown_rejected",
                           "unknown task 'math.nonexistent_task_xyz'"));
}

/* Same scope boundary: a suspending construct (here, `with Domain()`) inside
 * an enum method body is refused — gen_body_reject_parks's identical rule,
 * reused for the receiver-kind case. */
static void
test_tc_enum_method_spawn_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_enum_method_spawn_rejected",
                                            "cannot open a Domain"));
}

void
test_tc_spawn_move_in_rerunning_expression_rejected(void)
{
    /* gitea #759/#760/#762 (DEC-743-4, #743 S3): a handle-moving spawn in a
     * comprehension element/filter, a while condition, a match guard or a
     * select timeout is checked by the FLOW rule now (the loop heads and the
     * guard gate): the second pass / the later arm reads a moved handle.
     * The DEC-743-4 hotfix refusal ("would be moved ... can run more than
     * once") is retired. */
    static const char *const rejected[] = {
        "spawn_move_in_comprehension_element_rejected",
        "spawn_move_in_comprehension_filter_rejected",
        "spawn_move_in_while_condition_rejected",
        "spawn_move_in_match_guard_then_use_rejected",
        "spawn_move_in_select_timeout_rejected",
        "while_cond_move_close_after_loop_rejected",
        "match_guard_two_moves_rejected",
        "match_guard_live_arm_before_move_then_use_rejected",
        "match_guard_move_then_nomatch_use_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "'g' was moved into a spawned task at line"));
    }
    /* Non-moving spawns, a guard that only reads, a move that is revived
     * before the next test (w1), and ONE guard's move with no later use
     * (the hotfix refused it) are accepted. */
    static const char *const ok[] = {
        "spawn_nonmoving_in_comprehension_ok",
        "spawn_nonmoving_in_while_condition_ok",
        "spawn_nonmoving_in_match_guard_ok",
        "while_cond_move_body_revive_ok",
        "match_guard_single_move_ok",
        "match_refine_guard_single_move_ok",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", ok[i]));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "spawn_move_in_for_body_still_rejected",
                          "'g' was moved into a spawned task at line"));
}

/* gitea #431: an unnamed container element escapes through nesting and an
 * inferred return. Each rejection is the SAME rule as `x = set()` (#409), read
 * off the recorded type instead of the literal's shape. */
void
test_tc_unnamed_container_escapes(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_set_in_tuple_return_rejected",
                          "an empty set in the value the task 'pair' returns"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_dict_return_rejected",
                          "the dict task 'fresh' returns - annotate its "
                          "return type (e.g. `-> Dict[str, int]`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_list_return_rejected",
                          "the list task 'fresh' returns - annotate its "
                          "return type (e.g. `-> List[int]`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_list_return_method_rejected",
                          "the list method 'fresh' returns"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_set_in_list_binding_rejected",
                          "an empty set inside this value has no element "
                          "type - annotate `xs`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "unnamed_dict_in_tuple_binding_rejected",
                          "an empty dict inside this value has no element "
                          "type - annotate `t`"));
    /* The hint names the container kind. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unnamed_set_binding_names_set",
                                            "(e.g. `x: Set[int] = set()`)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "unnamed_dict_binding_names_dict",
                                            "(e.g. `x: Dict[str, int] = {}`)"));
    /* Controls: every element type named, or a join that IS typable. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "unnamed_nested_annotated_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "set_join_with_bare_set_ok"));
}

/* gitea #487: a spawned task's RESULT may not carry a Chan -- a type error at
 * the spawn edge on both backends (the VM's run-time 1304 stays as a backstop).
 * Each rejection cites the channel-lifetime rule; the controls pin what stays
 * legal (a sync call's channel result; a channel ARGUMENT to a spawn). */
void
test_tc_spawn_result_carrying_chan_rejected(void)
{
    static const char *const rejected[] = {
        "chan_result_spawn_direct_rejected",
        "chan_result_spawn_struct_rejected",
        "chan_result_spawn_tuple_rejected",
        "chan_result_spawn_nested_rejected",
        "chan_result_spawn_fallible_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i],
                              "a spawned task cannot return "));
    }
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "chan_result_spawn_direct_rejected",
                                            "docs/channel-lifetime.md"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "chan_result_sync_call_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "chan_arg_spawn_int_result_ok"));
}

/* gitea #713 (#546 G4, DEC-546-2 (a)): every crossing REFUSE cell of the
 * result edge and the channel element is a CHECKER error, at any depth (one
 * reach walk over the crossing table's member column), each naming its
 * shape -- the programs used to fault on every VM run. The result edge is
 * refused at the `await` / select capture (where the value crosses), a future
 * at the spawn. The controls pin what stays legal: a sync call, an unread
 * (bare / never-awaited) File result, a moved File argument, a moved Socket
 * result, the
 * range / None SHARE cells (gitea #714), a copied function value, enum /
 * range members of a channel element, a generic body's type parameter, and a
 * protocol whose (open) implementor set holds a channel somewhere. */
static void
test_tc_crossing_refuse_cells_checker_owned(void)
{
    /* A File RESULT moves out of a finishing task as a Socket does
     * (gitea #468): the top-level E5 / E6 File cells are MOVE, a File
     * NESTED in a result (below) is still refused. */
    static const char *const moved[] = {"g4_await_file_moves",
                                        "g4_await_fallible_file_moves",
                                        "g4_select_capture_file_moves"};
    for (size_t i = 0; i < sizeof moved / sizeof moved[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", moved[i]), moved[i]);
    }
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"g4_await_struct_file_rejected", "cannot await H: a File"},
        {"g4_await_list_struct_file_rejected", "cannot await List[S]: a File"},
        {"g4_await_tuple_file_rejected",
         "cannot await Tuple[int, File]: a File"},
        {"g4_await_sum_variant_file_rejected", "cannot await S: a File"},
        {"g4_await_struct_socket_rejected",
         "cannot await H: a Socket inside it has no move"},
        {"g4_spawn_result_inferred_future_rejected",
         "a spawned task cannot return future: a future belongs to the task "
         "that spawned it"},
        {"g4_await_generic_box_file_rejected",
         "cannot await Box[File]: a File"},
        {"g4_chan_elem_struct_file_rejected",
         "H is not supported as a channel element: it holds a File"},
        {"g4_chan_elem_dict_struct_socket_rejected",
         "Dict[str, H] is not supported as a channel element: it holds a "
         "Socket"},
        {"g4_chan_elem_tuple_struct_file_rejected",
         "H is not supported as a channel element: it holds a File"},
        {"g4_chan_elem_protocol_impl_func_rejected",
         "Shape is not supported as a channel element: it holds a function "
         "value"},
        {"g4_await_box_box_file_rejected",
         "cannot await Box[Box[File]]: a File"},
        {"g4_chan_elem_box_box_rejected",
         "Box[Box[H]] is not supported as a channel element: it holds a File"},
        {"g4_chan_elem_generic_range_rejected",
         "range is not supported as a channel element"},
        {"g4_chan_elem_generic_reply_range_rejected",
         "range is not supported as a channel element"},
        {"g4_chan_elem_generic_field_range_rejected",
         "range is not supported as a channel element"},
        {"g4_chan_elem_polyrec_rejected",
         "R[int] is not supported as a channel element: it holds a File"},
        {"g4_await_error_half_file_rejected", "cannot await int ! E: a File"},
        {"g4_spawn_error_half_chan_rejected",
         "a spawned task cannot return int ! E: it carries a channel"},
        {"g741_spawn_arg_struct_file_rejected",
         "a spawned task cannot take H as an argument: it holds a File"},
        {"g741_spawn_arg_nested_struct_file_rejected",
         "a spawned task cannot take W as an argument: it holds a File"},
        {"g741_spawn_arg_list_struct_file_rejected",
         "a spawned task cannot take List[H] as an argument: it holds a File"},
        {"g741_spawn_arg_tuple_struct_file_rejected",
         "a spawned task cannot take Tuple[int, H] as an argument: it holds "
         "a File"},
        {"g741_spawn_arg_struct_socket_rejected",
         "a spawned task cannot take Bag as an argument: it holds a Socket"},
        {"reach_depth_chan_elem_rejected",
         "W0 cannot be a channel element: it nests structs, sums or protocols "
         "deeper than the checker's walk bound"},
        {"reach_depth_spawn_result_rejected",
         "a spawned task cannot return W0: it nests structs, sums or "
         "protocols deeper than the checker's walk bound"},
        {"reach_depth_lambda_capture_rejected",
         "a lambda cannot capture 'x' (W0): it nests structs, sums or "
         "protocols deeper than the checker's walk bound"},
        {"g4_chan_elem_struct_func_rejected",
         "H is not supported as a channel element: it holds a function "
         "value, which does not cross a channel (gitea #567 DEC-567-4)"},
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i].name, rejected[i].want),
            rejected[i].name);
    }
    static const char *const ok[] = {
        "reach_depth_chan_elem_ok",
        "reach_depth_spawn_result_ok",
        "reach_depth_lambda_capture_ok",
        "g4_sync_call_struct_file_ok",
        "g4_unread_file_results_ok",
        "g4_spawn_arg_file_move_ok",
        "g741_spawn_arg_struct_chan_ok",
        "g4_spawn_result_sockets_ok",
        "g4_spawn_result_range_none_ok",
        "g4_spawn_result_struct_func_ok",
        "g4_chan_elem_nested_scalars_ok",
        "g4_generic_spawn_typevar_ok",
        "g4_chan_elem_protocol_open_implementor_ok",
        "g4_chan_elem_polyrec_divergent_ok",
        "g4_chan_elem_struct_chan_ok",
        "g4_chan_elem_list_chan_ok",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                      tc_case_types("typecheck", ok[i]), ok[i]);
    }
}

/* gitea #766: the E1 member column is asked of the INSTANTIATED parameter
 * type, so a generic `a: T` bound to a File-holding struct is refused at the
 * spawn line by a normal checker error -- in the recording checker AND in the
 * plain front-end-only one (it used to surface only when the monomorphized
 * clone was re-checked, as a "runtime error" from the VM driver). */
void
test_tc_generic_spawn_arg_member_refused(void)
{
    static const struct {
        const char *name;
        const char *want;
        unsigned line;
    } rows[] = {
        {"g766_spawn_arg_generic_param_file_rejected",
         "a spawned task cannot take H as an argument: it holds a File", 19},
        {"g766_spawn_arg_generic_list_param_socket_rejected",
         "a spawned task cannot take List[Bag] as an argument: it holds a "
         "Socket",
         14},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
        /* the plain (non-recording) checker: same error, same line */
        char *src = velo_case("typecheck", rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(src, rows[i].name);
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE,
                                      velo_lang_typecheck(prog, &diag),
                                      rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[i].want), diag.msg);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(rows[i].line, diag.line, rows[i].name);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
        free(src);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "g766_spawn_arg_generic_param_plain_ok"));
}

/* gitea #1984: `time.sleep(d)` checks as the timer park it lowers to. */
static void
test_tc_time_sleep(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded_types("typecheck", "time_sleep_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded_types("typecheck", "task_named_sleep_ok"));
    /* the removed statement is a parse error naming its replacement */
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              velo_case_load("typecheck",
                                             "error_sleep_statement_removed",
                                             &loaded, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "the `sleep <duration>` statement was removed: "
                         "`import time`, then `time.sleep(<duration>)`"),
        diag.msg);
    velo_lang_loaded_free(&loaded);
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"error_time_sleep_local_hides_module",
         "the local 'time' hides the module qualifier of `time.sleep(...)`"},
        {"error_time_sleep_size_literal",
         "sleep takes a duration, got the size 4KB"},
        {"error_time_sleep_str", "sleep requires a duration, got str"},
        {"error_time_sleep_in_a_generator", "a generator body cannot suspend"},
        {"error_sleep_unknown_function",
         "unknown function 'sleep': `import time`, then "
         "`time.sleep(<duration>)`"},
        {"error_time_sleep_two_args",
         "too many positional arguments (expected 1)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

/* gitea #1985: which `.cancel()` is a Domain's, and the refusals. */
static void
test_tc_domain_cancel(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"error_domain_cancel_ambiguous",
         "'d' names both an open Domain and a local here"},
        {"error_domain_cancel_as_value",
         "'d' names a Domain, which is not a value: `d.cancel()` is a "
         "statement of its own"},
        {"error_domain_cancel_outer",
         "cancel refers to an unknown domain 'outer'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* the removed statement is a parse error naming its replacement */
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              velo_case_load("typecheck",
                                             "error_cancel_statement_removed",
                                             &loaded, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "the `cancel <domain>` statement was removed: "
                         "write `d.cancel()`"),
        diag.msg);
    velo_lang_loaded_free(&loaded);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_lambda_capture_task_bound);
    RUN_TEST(test_tc_enum_method_spawn_rejected);
    RUN_TEST(test_tc_spawn_move_in_rerunning_expression_rejected);
    RUN_TEST(test_typecheck_domain_names);
    RUN_TEST(test_typecheck_spawn_target_named_task);
    RUN_TEST(test_typecheck_spawn_target_dotted_module);
    RUN_TEST(test_tc_generic_spawn_arg_member_refused);
    RUN_TEST(test_tc_unnamed_container_escapes);
    RUN_TEST(test_tc_spawn_result_carrying_chan_rejected);
    RUN_TEST(test_tc_crossing_refuse_cells_checker_owned);
    RUN_TEST(test_tc_time_sleep);
    RUN_TEST(test_tc_domain_cancel);
    return UNITY_END();
}
