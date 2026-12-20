/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The scoped-pool escape predicate's clause table (gitea #228 S1,
 * docs/scoped-pools-design.md §3 and §5.2): one row per clause, each a case in
 * tests/lang_cases/escape.velo (or, for the must-not-rewind corpus that also
 * runs on both backends, tests/lang_cases/codegen/) whose loop LABELLED
 * `scope` is asked for its verdict, asserting the FIRST escape's rule id.
 *
 * Plus the pieces the rows cannot reach: the kind-level copy-class table, the
 * shared interprocedural discipline (velo_lang_escape_callee_visit), the
 * reason table, the predicate's argument validation and the
 * `--why-not-rewind` trace text. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* velo_lang_cell_none */
#include "velo/lang/vm.h"    /* velo_lang_run_vm (the string-pool pin) */
#include "velo/memstats.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "test_helpers.h" /* velo_open_memstream */
#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The loop labelled `scope` under @p n, or NULL. */
static const velo_ast_node_t *
find_scope(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return NULL;
    }
    if ((n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) &&
        n->label != NULL && n->label_len == 5 &&
        memcmp(n->label, "scope", 5) == 0) {
        return n;
    }
    const velo_ast_node_t *r = find_scope(n->a);
    if (r == NULL) {
        r = find_scope(n->b);
    }
    if (r == NULL) {
        r = find_scope(n->c);
    }
    for (size_t i = 0; r == NULL && i < n->items.count; i++) {
        r = find_scope(n->items.items[i]);
    }
    return r;
}

/* The declaration (task or method) whose body holds the `scope` loop. */
static const velo_ast_node_t *
find_scope_decl(const velo_ast_node_t *prog, const velo_ast_node_t **loop)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL) {
            *loop = find_scope(d->b);
            if (*loop != NULL) {
                return d;
            }
        }
        if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (m->kind == VELO_AST_TASK_DECL && m->b != NULL) {
                    *loop = find_scope(m->b);
                    if (*loop != NULL) {
                        return m;
                    }
                }
            }
        }
    }
    *loop = NULL;
    return NULL;
}

/* Ask the predicate about case @p name's `scope` loop and assert the first
 * escape's rule id is @p expect ("none" = eligible). */
static void
row(const char *group, const char *name, velo_lang_scope_kind_t kind,
    const char *expect)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load(group, name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    if (rc != VELO_SUCCESS) {
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        char msg[600];
        snprintf(msg, sizeof msg, "%s: %s", name, diag.msg);
        TEST_FAIL_MESSAGE(msg);
    }
    const velo_ast_node_t *loop = NULL;
    const velo_ast_node_t *decl = find_scope_decl(loaded.merged, &loop);
    velo_lang_escape_why_t why;
    velo_lang_scope_carries_t carries = {.count = 0};
    bool escapes =
        decl != NULL && velo_lang_scope_value_escapes_carrying(
                            loaded.merged, decl, loop, kind, &why, &carries);
    /* the answer with carries == NULL (a caller that copies nothing) never
     * admits a scope that carries */
    bool plain_escapes =
        decl != NULL && velo_lang_scope_value_escapes_carrying(
                            loaded.merged, decl, loop, kind, NULL, NULL);
    /* ... except beside a carried FIELD (MM v3 S4): the plain walk keeps
     * the field's value long-lived, so a read of it is no pass value there
     * and the names it would carry need no carry either */
    uint32_t names = 0;
    for (uint32_t k = 0; k < carries.count; k++) {
        names += carries.at[k].field == NULL;
    }
    bool fields = carries.count > names;
    bool plain_ok = escapes  ? plain_escapes
                    : fields ? true
                             : plain_escapes == (names > 0);
    const char *got = decl == NULL ? "<no scope loop>"
                                   : velo_lang_escape_reason_id(why.reason);
    bool want = strcmp(expect, "none") != 0;
    bool node_ok = !escapes || why.node != NULL;
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, name);
    TEST_ASSERT_EQUAL_MESSAGE(want, escapes, name);
    TEST_ASSERT_TRUE_MESSAGE(node_ok, name);
    TEST_ASSERT_TRUE_MESSAGE(plain_ok, name);
}

static void
it(const char *name, const char *expect)
{
    row("escape", name, VELO_LANG_SCOPE_ITERATION, expect);
}

/* ------------------------------------------------- eligible (§3.6) --- */

static void
test_escape_measured_shapes_are_eligible(void)
{
    /* The four measured programs of §1.1 (§3.6's walk-through says each is
     * eligible): spawn+await (word and str results), select, the generator
     * instance, the plain string loop. */
    it("esc_ok_spawn_await_int", "none");
    it("esc_ok_spawn_await_str", "none");
    it("esc_ok_select_await", "none");
    row("escape", "esc_ok_gen_instance", VELO_LANG_SCOPE_INSTANCE, "none");
    it("esc_ok_gen_outer_iteration", "none");
    it("esc_ok_str_loop", "none");
    it("esc_ok_fresh_struct_call_dunder", "none"); /* gitea #947 */
    it("esc_dunder_on_returned_param", "outer-receiver");
}

static void
test_escape_word_stores_admitted(void)
{
    /* DEC-SP-6 (b): a word into an existing struct field / list index. */
    it("esc_ok_word_field_store", "none");
    it("esc_ok_word_index_store", "none");
}

static void
test_escape_private_values_admitted(void)
{
    it("esc_ok_private_container", "none");
    it("esc_ok_private_set", "none");
    it("esc_ok_private_receiver", "none");
    it("esc_ok_callee_reads", "none");
    it("esc_ok_defer_inside", "none");
    it("esc_ok_read_under_if", "none");
    it("esc_ok_materialised_loop_var", "none");
}

static void
test_escape_copying_crossings_admitted(void)
{
    it("esc_ok_spawn_copies_struct", "none");
    it("esc_ok_send_copies_str", "none");
}

/* --------------------------------------------- suspension clauses --- */

static void
test_escape_suspension_clauses(void)
{
    it("esc_yield_in_scope", "yield-in-scope"); /* B3 */
    it("esc_lazy_pull", "lazy-pull");           /* ITERATION over a pull */
    row("escape", "esc_lazy_pull", VELO_LANG_SCOPE_INSTANCE, "none");
    /* B4/B7 were declined by the parks-with-pending-child clause until
     * gitea #228 S2 moved the VM's child-result copy to the await
     * (DEC-SP-10 (a)): a finishing child no longer writes the parent's
     * pools, so these are ELIGIBLE now. */
    it("esc_pending_child_b4", "none"); /* B4 */
    it("esc_pending_child_b7", "none"); /* B7 */
    /* What the clause left behind: consuming a future the pass did not
     * mint (the VM caches the first await's copy in the cell). */
    it("esc_await_outer_future", "await-outer-future");
    it("esc_select_outer_future", "await-outer-future");
    it("esc_await_listed_future", "await-outer-future");
}

/* ------------------------------------------------- retaining sinks --- */

static void
test_escape_exit_sinks(void)
{
    /* a frame-ending edge rewinds no loop (velo_lang_exit_rewinds_loops):
     * the value it carries out of the pass is the enclosing scope's to
     * judge (MM v3 §2.4) */
    it("esc_return", "none");
    it("esc_fail", "none");
    it("esc_propagate", "none");
    it("esc_return_inner_nested", "none");
    it("esc_break_outer_and_return", "none");
    it("esc_call_loop_returns_list", "none");
    it("esc_call_loop_returns_str", "none");
    row("escape", "esc_instance_fail", VELO_LANG_SCOPE_INSTANCE, "fail");
}

static void
test_escape_tls_and_extern_handles(void)
{
    /* a timed tls call binds its base operands; an opaque `@extern` handle
     * is no shared argument (velo_lang_type_is_extern_handle) */
    it("esc_tls_timed_loops", "none");
    it("esc_tls_untimed_read", "none");
    it("esc_extern_handle_word_args", "none");
    it("esc_extern_handle_fresh_arg", "extern-arg");
    it("esc_tls_dotted_timed_handshake", "none");
}

static void
test_escape_binding_sinks(void)
{
    /* a str carried across the rewind (gitea #1062); the plain predicate
     * still refuses it (row's plain_ok) */
    it("esc_outer_binding", "none");
    it("esc_b1_split_element", "none");  /* B1; carried, #1062 */
    it("esc_loop_carried", "none");      /* carried, #1062 */
    it("esc_read_after_loop", "none");   /* carried, #1062 */
    it("esc_defer_before_loop", "none"); /* carried, #1062 */
    it("esc_b10_str_iteration", "none"); /* carried, #1062 */ /* B10 */
    it("esc_capture_outer", "none"); /* carried, #1062 */
    /* The await reads the PREVIOUS pass's future before this pass writes
     * it: since S2 the await-outer-future clause names it first. */
    it("esc_future_next_pass", "await-outer-future");
}

static void
test_escape_mutation_sinks(void)
{
    /* A store into a plain local of a region root keeps its value in the
     * task's long-lived region (MM v3 S2, escape_region.c): admitted. */
    it("esc_append_outer", "none");
    it("esc_scalar_append_outer", "none"); /* the growth goes long-lived */
    it("esc_str_field_store", "none");
    it("esc_str_index_store", "none");           /* a str element (W3) */
    it("esc_ll_index_nested", "outer-mutation"); /* a List element */
    /* MM v4 T0: a shrinking mutator stores nothing (gitea #1526) */
    it("esc_shrink_outer", "none");
    it("esc_shrink_any_receiver", "none");
    it("esc_shrink_result_stored", "outer-mutation");
    it("esc_shrink_dunder_outer", "outer-receiver");
    /* MM v4 T1: an outer struct, sum or protocol value is stored as is */
    it("esc_keep_outer_struct", "none");
    it("esc_keep_outer_sum", "none");
    /* MM v4 T2: a constructor at the store is built long-lived */
    it("esc_keep_fresh_ctor", "none");
    it("esc_built_nested", "none");
    it("esc_built_list_default", "outer-mutation");
    it("esc_built_fresh_list_arg", "outer-mutation");
    it("esc_built_nullable_str", "none");
    it("esc_built_fresh_tuple_arg", "outer-mutation");
    it("esc_built_in_helper", "none"); /* a per-call region (C2) */
    it("esc_keep_fresh_named", "dict-set-store");
    it("esc_keep_optional_elem", "outer-mutation");
    it("esc_keep_tuple_elem", "outer-mutation");
    /* MM v4 slice C: a callee's store through a `mut` parameter keeps into
     * the region its caller names */
    it("esc_dest_root_local", "none");
    it("esc_dest_forward", "none");
    it("esc_dest_own_root", "none");
    it("esc_dest_struct", "none"); /* a record (slice C2) */
    it("esc_dest_shared_outer", "none");
    it("esc_dest_shared_fresh", "outer-mutation");
    it("esc_dest_built_fresh_list", "outer-mutation");
    it("esc_dest_sum_cell", "none");
    it("esc_dest_rebound", "outer-mutation");
    it("esc_dest_cycle_other", "callee-cycle");
    it("esc_dest_method", "none"); /* a direct method call, #1756 S2 */
    /* MM v3 W4a: str accumulators append in the long-lived region */
    it("esc_ll_acc_append", "none");
    it("esc_ll_acc_chain", "none");
    it("esc_ll_acc_reset", "outer-binding");
    it("esc_ll_acc_set_in_outer_loop", "outer-binding");
    it("esc_ll_acc_param", "outer-binding");
    /* gitea #1300: appends onto a field, an element, a dict value */
    it("esc_ll_field_append", "none");
    it("esc_ll_elem_append", "none");
    /* gitea #1373: `.deepcopy()` reads its receiver, answers a fresh value */
    it("esc_deepcopy_outer", "none");
    it("esc_deepcopy_inner_mutation", "outer-mutation");
    /* `.copy()` reads its receiver too; neither copy runs user code */
    it("esc_copy_outer", "none");
    it("esc_copy_inner_mutation", "outer-mutation");
    it("esc_copy_struct_outer", "none");
    it("esc_copy_struct_member_growth", "outer-mutation");
    it("esc_copy_dunder_outer", "none");
    it("esc_deepcopy_dunder_outer", "none");
    it("esc_copy_dunder_compare_outer", "outer-receiver");
    /* `Array[fmt].from_le_bytes(b)` copies: a value minted in the pass */
    it("esc_from_le_bytes_outer", "none");
    it("esc_from_le_bytes_kept", "outer-binding");
    it("esc_b8_maybe_outer", "outer-mutation"); /* B8: `x` bound in the pass */
    it("esc_b5_dict_store", "none");
    it("esc_b5_dict_word_key", "none");
    it("esc_b5_set_add", "none");
    /* ... and refused where the long-lived region would not outlive the
     * container or would outlive a caller's rewinds. */
    it("esc_ll_param_append", "none"); /* a `mut` parameter: per call (W2) */
    it("esc_ll_param_dict_field", "none");
    it("esc_ll_param_root", "outer-mutation"); /* a region root's */
    it("esc_ll_param_caller_pass", "none");    /* the caller's own region */
    it("esc_ll_helper_dict", "none");     /* a called task: per call (W1) */
    it("esc_ll_func_value_root", "none"); /* a function value: per call */
    it("esc_ll_call_parks", "none");      /* a parking callee (#1756 S3) */
    it("esc_ll_call_method", "none");     /* a method: per call (#1756 S1) */
    it("esc_ll_bound_in_outer_loop", "dict-set-store");
    it("esc_ll_nested_value", "dict-set-store"); /* a List value */
    it("esc_ll_field_of_field", "none");         /* a field path, #1756 S2 */
    it("esc_ll_spawned_root", "none");
    it("esc_ll_placed_values", "none");
    /* MM v3 S4: carried fields, and where a field is not carried. */
    it("esc_carry_field", "none");
    it("esc_carry_field_aliased", "none"); /* a W1 store, not carried */
    /* not carried, so in a called task (W1) the store is long-lived:
     * ll_row below pins each one in ll_stores */
    it("esc_carry_field_method", "none");
    it("esc_carry_field_method_alias", "none");
    it("esc_carry_field_accumulator", "none");
    it("esc_carry_field_lambda", "func-value-call");
    it("esc_carry_field_second_name", "none");
    it("esc_carry_field_held", "none");
    it("esc_carry_field_sinks", "none");
    it("esc_ok_shared_dict_store", "none");
    it("esc_shared_index_read_outer", "none"); /* carried, #1062 */
}

static void
test_escape_call_sinks(void)
{
    /* B2 (gitea #1062): a method on an outer receiver is walked with `self`
     * OUTER, where the mutation rules judge it; a direct call names `self`'s
     * destination, so its append keeps there (#1756 S2). */
    it("esc_b2_outer_method", "none");
    it("esc_ok_outer_method_reads", "none");
    it("esc_b8_private_receiver_mutates", "outer-mutation");
    it("esc_implicit_dunder", "outer-receiver"); /* B12 */
    it("esc_ok_unrelated_dunder", "none");
    it("esc_dunder_through_field", "outer-receiver");
    it("esc_dunder_through_sum", "outer-receiver");
    it("esc_dunder_through_enum_field", "outer-receiver");
    it("esc_ok_sum_no_dunder", "none");
    /* `__iter__` is no implicit dunder (escape/dunders.velo). */
    it("esc_ok_iter_dunder_only", "none");
    /* gitea #1062: a dispatch walks every target; a cycle into a frame the
     * walk is in, with classes it covers, is admitted. */
    it("esc_dispatch", "none");
    it("esc_dispatch_target_mutates", "outer-mutation");
    it("esc_ok_dispatch_recursive", "none");
    it("esc_ok_cycle_wider", "none");
    /* gitea #1223: a call back into the scope's own task is a callee frame,
     * whose own stores into what it was handed are judged as outer, unless
     * the pass names their region (a destination, MM v4 slice C). */
    it("esc_ok_cycle_into_scope_task", "none");
    it("esc_cycle_into_scope_task_outer", "none");
    it("esc_cycle_into_scope_task_alias", "outer-mutation");
    it("esc_ok_mutual_into_scope_task", "none");
    it("esc_self_call_returns_param", "outer-binding");
    it("esc_returned_param_binds_outer", "outer-binding");
    /* gitea #1223 (b), (c): a recursive group widening its classes is
     * walked to a fixpoint, capped; DEEP mode's return class too. */
    it("esc_ok_cycle_widens_tree", "none");
    it("esc_ok_cycle_rounds_within_cap", "none");
    it("esc_cycle_round_cap", "callee-cycle");
    it("esc_cycle_widen_late_refusal", "extern-arg");
    it("esc_ok_deep_recursive_build", "none");
    it("esc_ok_precedence_parser", "none");
    it("esc_ok_deep_mutual_build", "none");
    it("esc_ok_mutual_recursion", "none");
    it("esc_mutual_recursion_outer", "none"); /* a destination, slice C */
    it("esc_ok_len_chan_of_struct", "none");
    it("esc_ok_socket_io", "none");
    it("esc_ok_bytes_from_list", "none");
    /* gitea #1062: DEEP mode, and CARRIED bindings. */
    it("esc_ok_deep_field_append", "none");
    it("esc_deep_store_breaks", "outer-mutation");
    it("esc_ok_deep_return", "none");
    it("esc_deep_return_param", "outer-mutation");
    it("esc_ok_deep_default", "none");
    it("esc_ok_carried_str", "none");
    it("esc_carried_list", "outer-binding");
    it("esc_carried_param", "outer-binding");
    /* refused with carries (spawn-shares) and without (outer-binding): the
     * rule that refused the carry is the one reported */
    it("esc_carried_spawn_arg", "spawn-shares");
    it("esc_carried_extern_arg", "extern-arg");
    it("esc_carried_in_generator", "outer-binding");
    /* gitea #1786: a CARRIED FUTURE; read before its pass writes it, or
     * with a result no carry keeps, it stays an outer binding. A declaring
     * `=` gives its value's type to the carry. */
    it("esc_carried_future", "none");
    it("esc_carried_future_read_first", "await-outer-future");
    it("esc_carried_future_list_result", "outer-binding");
    it("esc_carried_declared_str", "none");
    it("esc_accumulator_not_carried", "none"); /* long-lived appends, W4a */
    /* a transaction body re-runs on a conflict: its instance is not carried */
    row("escape", "esc_instance_accumulator_in_transaction",
        VELO_LANG_SCOPE_INSTANCE, "outer-binding");
    it("esc_deep_vararg_interior", "outer-mutation");
    it("esc_deep_dunder_interior", "outer-mutation");
    it("esc_deep_append_breaks", "outer-mutation");
    it("esc_deep_index_store_breaks", "outer-mutation");
    it("esc_deep_dict_store_breaks", "outer-mutation");
    it("esc_deep_extend_assign_breaks", "outer-mutation");
    it("esc_func_value_call", "func-value-call");
    /* DEC-SP-9 (b), gitea #968: an outer mutable argument is walked in the
     * callee frame, where the mutation rules judge it. */
    it("esc_shared_arg", "none");
    it("esc_ok_callee_word_store_outer", "none");
    it("esc_callee_fresh_store_outer", "none"); /* a destination, slice C */
    it("esc_callee_append_outer", "none");      /* a destination, slice C */
    it("esc_callee_alias_append_outer", "outer-mutation");
    it("esc_extern_outer_mutable_arg", "shared-arg"); /* unchanged */
    /* a registry row writes numbers into an outer Array (DEC-SP-6's word
     * store), so zlib's `next` loop rewinds each slice; the program's own
     * store of the slice is still refused */
    it("esc_native_outer_array", "none");
    it("esc_native_outer_array_store", "outer-mutation");
    it("esc_ok_callee_recursive", "none");
    it("esc_callee_extern_leak", "extern-arg"); /* B13 */
    it("esc_extern_arg", "extern-arg");
    it("esc_ok_extern_borrows", "none"); /* borrows=True, gitea #968 */
    it("esc_retaining_builtin", "retaining-builtin");
}

static void
test_escape_crossing_sinks(void)
{
    it("esc_spawn_shares_str", "spawn-shares");
    it("esc_spawn_shares_range", "spawn-shares");
}

static void
test_escape_handle_and_parallel_declines(void)
{
    /* DEC-SP-5 (a) for a channel or closure; (c) for a File or Socket: a
     * pool handle lives in the task's handle pool, which no rewind touches */
    it("esc_mints_file", "none");
    it("esc_pool_handle_open_fresh_path", "none");
    it("esc_pool_handle_pipe_writer", "none");
    it("esc_pool_handle_spawn_moves", "none");
    it("esc_pool_handle_connect_fresh_host", "none");
    it("esc_pool_handle_fresh_str_beside", "retaining-builtin");
    /* stdlib `@extern`s proved to keep no argument (borrows=True) */
    it("esc_extern_borrows_stdlib", "none");
    it("esc_mints_chan", "mints-handle");
    it("esc_mints_closure", "mints-handle");
    it("esc_mints_closure_via_callee", "mints-handle");
    it("esc_parallel_loop", "parallel-loop");
}

/* ---------------------------------- the must-not-rewind corpus (§5.3) --- */

/* Each of these also runs on BOTH backends as an ordinary codegen-parity
 * case (test_lang_codegen.c); here they pin the predicate's reason. */
static void
cg(const char *name, const char *expect)
{
    row("codegen", name, VELO_LANG_SCOPE_ITERATION, expect);
}

static void
test_escape_scope_rewind_declines_corpus(void)
{
    cg("scope_rewind_declines_append_read_after",
       "none");                                        /* long-lived, MM v3 */
    cg("scope_rewind_carried_if_written", "none");     /* carried, #1062 */
    cg("scope_rewind_carried_last_binding", "none");   /* carried, #1062 */
    cg("scope_rewind_carried_split_element", "none");  /* carried, #1062 */
    cg("scope_rewind_declines_method_append", "none"); /* #1756 S2 */
    cg("scope_rewind_declines_dict_key", "none");      /* long-lived, MM v3 */
    cg("scope_rewind_declines_scalar_append", "none"); /* long-lived, MM v3 */
    cg("scope_rewind_carried_defer_before_loop", "none"); /* carried, #1062 */
    cg("scope_rewind_declines_shared_str_spawn", "spawn-shares");
    cg("scope_rewind_pending_child", "none"); /* eligible since S2 */
    cg("scope_rewind_declines_maybe_outer", "outer-mutation");
    cg("scope_rewind_declines_gen_yield_loop", "yield-in-scope"); /* S4 */
    cg("scope_rewind_carried_gen_loop", "none"); /* carried, #1232 */
    cg("scope_rewind_declines_gen_yield_carry", "yield-in-scope");
    cg("scope_rewind_shared_stores", "none"); /* copying stores, #1083 */
    cg("scope_rewind_shared_read_pass_local", "none");
    cg("scope_rewind_carried_shared_read_outer", "none"); /* carried, #1062 */
    cg("scope_rewind_callee_word_stores", "none");   /* DEC-SP-9 (b), #968 */
    cg("scope_rewind_outer_receiver_words", "none"); /* #1062 */
    cg("scope_rewind_protocol_dispatch", "none");
    cg("scope_rewind_recursive_callee", "none");
    cg("scope_rewind_chan_len", "none");
    cg("scope_rewind_carried_edges", "none");
    cg("scope_rewind_carried_bytes", "none");
    cg("scope_rewind_carried_async", "none");
    cg("scope_rewind_carried_str_index", "none");
    cg("scope_rewind_carried_str_index_shapes", "none");
    cg("scope_rewind_carried_shared_list_index", "none");
    cg("scope_rewind_deep_fields", "none");
    cg("scope_rewind_declines_deep_reach", "outer-mutation");
}

/* gitea #228 S4: the generator-INSTANCE corpus (codegen.velo's
 * scope_rewind_instance_* cases, each also a parity case run under ASan);
 * the `scope` label sits on the lazy `for`. */
static void
ci(const char *name, const char *expect)
{
    row("codegen", name, VELO_LANG_SCOPE_INSTANCE, expect);
}

static void
test_escape_scope_rewind_instance_corpus(void)
{
    ci("scope_rewind_instance_edges", "none");
    ci("scope_rewind_instance_stateful", "none");
    ci("scope_rewind_instance_return", "none");
    ci("scope_rewind_instance_nested", "none");
    ci("scope_rewind_instance_label_edges", "none");
    /* carried across the instance's end, #1232 step 2 */
    ci("scope_rewind_instance_carry_retained_yield", "none");
    ci("scope_rewind_instance_carry_abandoned", "none");
    ci("scope_rewind_instance_carry_nested", "none");
    ci("scope_rewind_instance_declines_outer_append", "outer-mutation");
    ci("scope_rewind_instance_declines_outer_method", "outer-mutation");
    ci("scope_rewind_instance_fallible", "none");
    ci("scope_rewind_instance_fallible_labels", "none");
    ci("scope_rewind_instance_fallible_async", "none");
    ci("scope_rewind_instance_declines_propagate_body", "propagate");
    ci("scope_rewind_instance_declines_fallible_nested", "propagate");
    /* gitea #1232 step 2 (107_gen_instance_carry.velo) */
    ci("scope_rewind_instance_carry_accumulator", "none");
    ci("scope_rewind_instance_carry_edges", "none");
    ci("scope_rewind_instance_carry_return", "none");
    ci("scope_rewind_instance_carry_fallible", "none");
    ci("scope_rewind_instance_carry_async", "none");
    ci("scope_rewind_instance_carry_gen_consumer", "none");
    ci("scope_rewind_instance_carry_field", "none");
    ci("scope_rewind_instance_carry_body_declared", "none");
    ci("scope_rewind_instance_carry_body_declared_async", "none");
    ci("scope_rewind_instance_carry_open_tail", "none");
    ci("scope_rewind_instance_carry_nested_labels", "none");
    ci("scope_rewind_instance_carry_outer_edges_async", "none");
    ci("scope_rewind_instance_declines_carry_accumulator", "outer-binding");
}

/* --------------------------------------------- the copy-class table --- */

static void
test_escape_cross_class_table(void)
{
    velo_lang_type_t t;
    struct {
        velo_lang_type_kind_t kind;
        velo_lang_cross_class_t spawn;
        velo_lang_cross_class_t chan;
    } rows[] = {
        {VELO_LT_INT, VELO_LANG_CROSS_WORD, VELO_LANG_CROSS_WORD},
        {VELO_LT_FLOAT, VELO_LANG_CROSS_WORD, VELO_LANG_CROSS_WORD},
        {VELO_LT_BOOL, VELO_LANG_CROSS_WORD, VELO_LANG_CROSS_WORD},
        {VELO_LT_ENUM, VELO_LANG_CROSS_WORD, VELO_LANG_CROSS_WORD},
        {VELO_LT_CHAR, VELO_LANG_CROSS_WORD, VELO_LANG_CROSS_WORD},
        /* a spawn SHARES a str on both backends; a send copies it on both */
        {VELO_LT_STRING, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_BYTES, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_LIST, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_TUPLE, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_SET, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_DICT, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_STRUCT, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_SUM, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_PROTOCOL, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_ARRAY, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_SHARED},
        /* the VM shares a range; handles are shared or moved */
        {VELO_LT_RANGE, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_CHAN, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_FILE, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_SOCKET, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        /* a function value is COPIED by its captures on a spawn (gitea #567
         * S4, the FUNC row) and on a send (a bare pure one: the checker
         * limits the element, chan_elem_ok) */
        {VELO_LT_FUNC, VELO_LANG_CROSS_COPIED, VELO_LANG_CROSS_COPIED},
        {VELO_LT_FUTURE, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_ERRUNION, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_ANY, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
        {VELO_LT_VAR, VELO_LANG_CROSS_SHARED, VELO_LANG_CROSS_SHARED},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        memset(&t, 0, sizeof t);
        t.kind = rows[i].kind;
        char msg[64];
        snprintf(msg, sizeof msg, "kind %d", (int)rows[i].kind);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            rows[i].spawn,
            velo_lang_cross_class_of(VELO_LANG_CROSS_SPAWN_ARG, &t), msg);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            rows[i].chan,
            velo_lang_cross_class_of(VELO_LANG_CROSS_CHAN_ELEM, &t), msg);
    }
    /* An `@extern` handle struct is a bare C pointer: shared on both. */
    velo_ast_node_t handle_decl;
    memset(&handle_decl, 0, sizeof handle_decl);
    handle_decl.kind = VELO_AST_STRUCT_DECL;
    handle_decl.flag = true;
    memset(&t, 0, sizeof t);
    t.kind = VELO_LT_STRUCT;
    t.sdecl = &handle_decl;
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_CROSS_SHARED,
        velo_lang_cross_class_of(VELO_LANG_CROSS_SPAWN_ARG, &t));
    /* No type: the conservative answer. */
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_CROSS_SHARED,
        velo_lang_cross_class_of(VELO_LANG_CROSS_SPAWN_ARG, NULL));
}

/* ------------------------------------- the interprocedural discipline --- */

static int g_body_calls;
static int g_body_nseen;

static bool
fake_body(void *ctx, const velo_ast_node_t *callee,
          const velo_ast_node_t **seen, int nseen)
{
    g_body_calls++;
    g_body_nseen = nseen;
    TEST_ASSERT_EQUAL_PTR(callee, seen[nseen - 1]);
    return *(bool *)ctx;
}

static void
test_escape_callee_visit_discipline(void)
{
    velo_ast_node_t body;
    memset(&body, 0, sizeof body);
    body.kind = VELO_AST_BLOCK;
    velo_ast_node_t callee;
    memset(&callee, 0, sizeof callee);
    callee.kind = VELO_AST_TASK_DECL;
    callee.b = &body;
    velo_ast_node_t other;
    memset(&other, 0, sizeof other);
    other.kind = VELO_AST_TASK_DECL;
    other.b = &body;
    const velo_ast_node_t *seen[VELO_LANG_ESCAPE_MAX_DEPTH + 1];
    for (int i = 0; i <= VELO_LANG_ESCAPE_MAX_DEPTH; i++) {
        seen[i] = &other;
    }
    bool answer = true;
    bool escapes = false;

    g_body_calls = 0;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CALLEE_UNRESOLVED,
                          velo_lang_escape_callee_visit(
                              NULL, seen, 0, fake_body, &answer, &escapes));
    /* body-less and not @native: an @extern */
    callee.b = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CALLEE_EXTERN,
                          velo_lang_escape_callee_visit(
                              &callee, seen, 0, fake_body, &answer, &escapes));
    callee.b = &body;
    /* on the path: a cycle */
    seen[0] = &callee;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CALLEE_CYCLE,
                          velo_lang_escape_callee_visit(
                              &callee, seen, 1, fake_body, &answer, &escapes));
    seen[0] = &other;
    /* the depth cap */
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_CALLEE_DEPTH,
        velo_lang_escape_callee_visit(&callee, seen, VELO_LANG_ESCAPE_MAX_DEPTH,
                                      fake_body, &answer, &escapes));
    TEST_ASSERT_EQUAL_INT(0, g_body_calls);
    /* walked: the path is extended by the callee, the answer passed back */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CALLEE_WALKED,
                          velo_lang_escape_callee_visit(
                              &callee, seen, 3, fake_body, &answer, &escapes));
    TEST_ASSERT_EQUAL_INT(1, g_body_calls);
    TEST_ASSERT_EQUAL_INT(4, g_body_nseen);
    TEST_ASSERT_TRUE(escapes);
    answer = false;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CALLEE_WALKED,
                          velo_lang_escape_callee_visit(
                              &callee, seen, 0, fake_body, &answer, &escapes));
    TEST_ASSERT_FALSE(escapes);
}

/* ----------------------------------------- reasons and validation --- */

static void
test_escape_reason_table_complete(void)
{
    for (int r = 0; r < (int)VELO_LANG_ESCAPE_REASON_COUNT; r++) {
        const char *id =
            velo_lang_escape_reason_id((velo_lang_escape_reason_t)r);
        const char *tx =
            velo_lang_escape_reason_text((velo_lang_escape_reason_t)r);
        TEST_ASSERT_NOT_NULL(id);
        TEST_ASSERT_NOT_NULL(tx);
        TEST_ASSERT_TRUE(strlen(id) > 0);
        TEST_ASSERT_TRUE(strlen(tx) > 0);
        for (int q = 0; q < r; q++) {
            TEST_ASSERT_TRUE_MESSAGE(
                strcmp(id, velo_lang_escape_reason_id(
                               (velo_lang_escape_reason_t)q)) != 0,
                "duplicate rule id");
        }
    }
    TEST_ASSERT_EQUAL_STRING(
        "unknown", velo_lang_escape_reason_id(VELO_LANG_ESCAPE_REASON_COUNT));
}

static void
test_escape_not_a_scope(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("escape", "esc_ok_str_loop", &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types));
    const velo_ast_node_t *loop = NULL;
    const velo_ast_node_t *decl = find_scope_decl(loaded.merged, &loop);
    velo_lang_escape_why_t why;
    /* an INSTANCE scope is a `for` statement; this loop is a `while` */
    bool e1 = velo_lang_scope_value_escapes_carrying(
        loaded.merged, decl, loop, VELO_LANG_SCOPE_INSTANCE, &why, NULL);
    velo_lang_escape_reason_t r1 = why.reason;
    /* a node that is not a loop of this declaration */
    bool e2 = velo_lang_scope_value_escapes_carrying(
        loaded.merged, decl, decl->b, VELO_LANG_SCOPE_ITERATION, &why, NULL);
    velo_lang_escape_reason_t r2 = why.reason;
    bool e3 = velo_lang_scope_value_escapes_carrying(
        loaded.merged, decl, NULL, VELO_LANG_SCOPE_ITERATION, NULL, NULL);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_TRUE(e1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_ESCAPE_NOT_A_SCOPE, r1);
    TEST_ASSERT_TRUE(e2);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_ESCAPE_NOT_A_SCOPE, r2);
    TEST_ASSERT_TRUE(e3);
}

/* ------------------------------------------------------- the trace --- */

static void
test_escape_trace_text(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("escape", "esc_ok_gen_instance", &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types));
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    size_t n = velo_lang_scope_trace(loaded.merged, 0, out);
    char buf[2048];
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, sizeof buf - 1, out);
    buf[got] = '\0';
    fclose(out);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_STRING(
        "call: main@11: eligible\n"
        "scope: main@15 while iteration: eligible\n"
        "scope: main@16 for iteration: escape: lazy-pull at main@16: an "
        "iteration over a lazy generator pull (the generator's state is "
        "minted by an earlier pass; see the instance scope)\n"
        "scope: main@16 for instance: eligible\n",
        buf);
}

/* Case @p name's `--why-not-rewind` trace, whole: @p expect. */
static void
trace_row(const char *name, const char *expect)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    (void)velo_lang_scope_trace(loaded.merged, 0, out);
    char buf[1024];
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, sizeof buf - 1, out);
    buf[got] = '\0';
    fclose(out);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, buf, name);
}

/* A loop the exit plan gives no scope (it mints nothing) is not reported
 * as a plain `eligible`: the trace and the plan agree. */
static void
test_escape_trace_mints_nothing(void)
{
    trace_row("esc_loop_mints_nothing_via_calls",
              "call: helper@4: eligible\n"
              "call: probe@9: eligible (mints nothing)\n"
              "scope: probe@13 while iteration: eligible (mints nothing: no "
              "scope)\n"
              "call: main@18: eligible (mints nothing)\n");
    trace_row("esc_loop_call_returns_str",
              "call: name@4: eligible (result copied)\n"
              "call: probe@8: eligible\n"
              "scope: probe@12 while iteration: eligible\n"
              "call: main@17: eligible (mints nothing)\n");
}

/* A carried binding's own trace line, after its scope's `eligible` row
 * (gitea #1062); a carried FIELD's names the field (MM v3 S4). */
static void
test_escape_trace_carry(void)
{
    trace_row("esc_ok_carried_str", "call: main@4: eligible\n"
                                    "scope: main@9 while iteration: eligible\n"
                                    "carry: main@9 while: buf\n");
    /* gitea #1515: `s[i]` mints a str, so the binding it reaches is carried */
    trace_row("esc_carried_str_index",
              "call: main@4: eligible\n"
              "scope: main@9 while iteration: eligible\n"
              "carry: main@9 while: q\n");
    trace_row("esc_carried_shared_list_index",
              "call: main@4: escape: unknown-callee at main@6: a call whose "
              "target the walk cannot resolve\n"
              "scope: main@9 while iteration: eligible\n"
              "carry: main@9 while: q\n");
    trace_row("esc_carried_future",
              "call: w@4: eligible (result copied)\n"
              "call: main@8: escape: outer-binding at main@14: a value "
              "minted in the scope is bound to a name that outlives the "
              "pass\n"
              "scope: main@13 while iteration: eligible\n"
              "carry: main@13 while: h\n");
    trace_row("esc_carried_declared_str",
              "call: main@4: escape: outer-binding at main@8: a value "
              "minted in the scope is bound to a name that outlives the "
              "pass\n"
              "scope: main@7 while iteration: eligible\n"
              "carry: main@7 while: s\n");
    trace_row("esc_carry_field", "call: probe@10: eligible\n"
                                 "scope: probe@14 while iteration: eligible\n"
                                 "carry: probe@14 while: st.line\n"
                                 "call: main@20: eligible (mints nothing)\n");
    trace_row("esc_carry_field_sinks",
              "call: main@10: eligible\n"
              "scope: main@16 while iteration: eligible\n"
              "carry: main@16 while: last\n"
              "carry: main@16 while: r.a\n"
              "carry: main@16 while: r.b\n");
}

/* ------------------------------------- the CALL scope (#1160) --- */

/* The task or method named `probe` in @p prog. */
static const velo_ast_node_t *
find_probe(const velo_ast_node_t *prog)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 5 &&
            memcmp(d->text, "probe", 5) == 0) {
            return d;
        }
        if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (m->kind == VELO_AST_TASK_DECL && m->text_len == 5 &&
                    memcmp(m->text, "probe", 5) == 0) {
                    return m;
                }
            }
        }
    }
    return NULL;
}

/* Case @p name's `probe` as a CALL scope: the first escape's rule id
 * (`none` when eligible), and what the exit plan makes of it: @p rewinds
 * (call_rewinds) and @p carries (call_carries). */
static void
call_row(const char *name, const char *expect, bool rewinds, bool carries)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = find_probe(loaded.merged);
    velo_lang_escape_why_t why;
    bool e = d != NULL && velo_lang_call_scope_escapes(loaded.merged, d, &why);
    const char *got =
        d == NULL ? "<no probe>" : velo_lang_escape_reason_id(why.reason);
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    bool got_rewinds = plan != NULL && plan->call_rewinds;
    bool got_carries = plan != NULL && plan->call_carries;
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, name);
    TEST_ASSERT_EQUAL_MESSAGE(strcmp(expect, "none") != 0, e, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_MESSAGE(rewinds, got_rewinds, name);
    TEST_ASSERT_EQUAL_MESSAGE(carries, got_carries, name);
}

/* Case @p name's `probe`: whether its exit plan gives its first loop an
 * ITERATION scope (the loop table's rewinds, which both backends read). */
static void
loop_row(const char *name, bool rewinds)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = find_probe(loaded.merged);
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    size_t n_loops = plan != NULL ? plan->n_loops : 0;
    bool got = n_loops > 0 && plan->loops[0].rewinds;
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_TRUE_MESSAGE(n_loops > 0, name);
    TEST_ASSERT_EQUAL_MESSAGE(rewinds, got, name);
}

/* Case @p name's task @p task: its exit plan's long-lived stores
 * (@p stores), the values of them built straight in the long-lived
 * region (@p placed, MM v3 S3) and whether that region is made per call
 * (@p per_call, MM v3 W1). */
static void
ll_row(const char *name, const char *task, size_t stores, size_t placed,
       bool per_call)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = NULL;
    for (size_t i = 0; i < loaded.merged->items.count && d == NULL; i++) {
        const velo_ast_node_t *t = loaded.merged->items.items[i];
        if (t->kind == VELO_AST_TASK_DECL && t->text_len == strlen(task) &&
            memcmp(t->text, task, t->text_len) == 0) {
            d = t;
        }
    }
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    size_t got_stores = plan != NULL ? plan->n_ll_stores : 0;
    size_t got_placed = plan != NULL ? plan->n_ll_placed : 0;
    bool got_per_call = plan != NULL && plan->ll_per_call;
    bool asks = true; /* the query answers the list, and no store node */
    for (size_t i = 0; i < got_placed; i++) {
        asks =
            asks && velo_lang_exit_plan_value_placed(plan, plan->ll_placed[i]);
    }
    for (size_t i = 0; i < got_stores; i++) {
        asks =
            asks && !velo_lang_exit_plan_value_placed(plan, plan->ll_stores[i]);
    }
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(stores, got_stores, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(placed, got_placed, name);
    TEST_ASSERT_EQUAL_MESSAGE(per_call, got_per_call, name);
    TEST_ASSERT_TRUE_MESSAGE(asks, name);
}

/* Case @p name's task @p task: its exit plan's destination parameters
 * (@p dests, MM v4 slice C), how many of its long-lived stores keep into a
 * destination (@p dest_stores), and how many calls name regions for a
 * callee's destinations (@p calls), the first of them naming @p src0 for
 * the callee's first destination parameter. */
static void
dest_row(const char *name, const char *task, unsigned dests, size_t dest_stores,
         size_t calls, int src0)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = NULL;
    for (size_t i = 0; i < loaded.merged->items.count && d == NULL; i++) {
        const velo_ast_node_t *t = loaded.merged->items.items[i];
        if (t->kind == VELO_AST_TASK_DECL && t->text_len == strlen(task) &&
            memcmp(t->text, task, t->text_len) == 0) {
            d = t;
        }
    }
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    unsigned got_dests = plan != NULL ? plan->ll_dest_params : 0;
    size_t got_stores = 0;
    for (size_t i = 0; plan != NULL && i < plan->n_ll_stores; i++) {
        bool to_dest = plan->ll_dests[i] >= 0;
        got_stores += to_dest ? 1u : 0u;
        /* the query answers the list */
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            plan->ll_dests[i],
            velo_lang_exit_plan_store_dest(plan, plan->ll_stores[i]), name);
    }
    size_t got_calls = plan != NULL ? plan->n_ll_calls : 0;
    int got_src0 = VELO_LANG_LL_SRC_NONE;
    if (got_calls > 0) {
        const velo_lang_ll_call_t *c = &plan->ll_calls[0];
        for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
            if (((c->dests >> j) & 1u) != 0) {
                got_src0 = c->src[j];
                break;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(
            velo_lang_exit_plan_ll_call(plan, c->call) == c, name);
    }
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(dests, got_dests, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(dest_stores, got_stores, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(calls, got_calls, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(src0, got_src0, name);
}

static void
test_escape_callee_destinations(void)
{
    /* the helper's store keeps into parameter 0's destination, wherever it
     * is; the root's pass names its own region */
    dest_row("esc_dest_root_local", "add", 1u, 1, 0, VELO_LANG_LL_SRC_NONE);
    dest_row("esc_dest_root_local", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    /* a chain forwards: each helper names its own destination 0 */
    dest_row("esc_dest_forward", "leaf", 3u, 2, 0, VELO_LANG_LL_SRC_NONE);
    dest_row("esc_dest_forward", "mid", 3u, 0, 1, 0);
    dest_row("esc_dest_forward", "walk", 3u, 0, 1, 0);
    /* outside a pass a root local names nothing */
    dest_row("esc_dest_forward", "main", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    /* a per-call task's root local in its pass: its own (per-call) region */
    dest_row("esc_dest_own_root", "fill", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    /* a record store is a destination store too (slice C2) */
    dest_row("esc_dest_struct", "add", 1u, 1, 0, VELO_LANG_LL_SRC_NONE);
    dest_row("esc_dest_struct", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    dest_row("esc_dest_sum_cell", "put", 1u, 1, 0, VELO_LANG_LL_SRC_NONE);
}

static void
test_escape_long_lived_placement(void)
{
    ll_row("esc_ll_placed_values", "main", 4, 2, false);  /* field carries */
    ll_row("esc_ll_spawned_root", "worker", 1, 0, false); /* an int value */
    /* MM v3 W1: a called task's region is made per call */
    ll_row("esc_ll_helper_dict", "count", 1, 0, true);
    ll_row("esc_ll_func_value_root", "count", 1, 0, true);
    ll_row("esc_ll_call_parks", "count", 1, 0, true);
    /* MM v3 W3: a str list element; the placed f-string */
    ll_row("esc_str_index_store", "main", 1, 1, false);
    ll_row("esc_ll_index_nested", "main", 0, 0, false);
    /* MM v3 W4a: an accumulator's append, every `+` of its spine placed */
    ll_row("esc_ll_acc_append", "main", 1, 1, false);
    ll_row("esc_ll_acc_chain", "main", 1, 2, false);
    ll_row("esc_ll_acc_reset", "main", 0, 0, false);
    ll_row("esc_ll_acc_param", "grow", 0, 0, false);
    /* gitea #1300: a field's, an element's and a dict value's appends */
    ll_row("esc_ll_field_append", "main", 1, 2, false);
    ll_row("esc_ll_elem_append", "main", 3, 5, false);
    /* MM v3 W2: a `mut` parameter receiver, only in a per-call region */
    ll_row("esc_ll_param_append", "fill", 1, 1, true);
    ll_row("esc_ll_param_dict_field", "fill", 2, 1, true);
    ll_row("esc_ll_param_root", "worker", 0, 0, false);
    ll_row("esc_ll_param_caller_pass", "main", 0, 0, false);
    /* an aliased struct's field is not carried: it is a long-lived store */
    ll_row("esc_carry_field_aliased", "probe", 1, 1, true);
    /* a confined method's read: carried (gitea #1798), nothing long-lived */
    ll_row("esc_carry_field_method", "probe", 0, 0, false);
    ll_row("esc_carry_field_method_alias", "probe", 1, 1, true);
    ll_row("esc_carry_field_accumulator", "probe", 1, 1, true);
    ll_row("esc_carry_field_second_name", "probe", 2, 2, true);
    ll_row("esc_carry_field_held", "probe", 1, 1, true);
    /* MM v3 S4: a carried field's stores are no long-lived stores; the
     * appends of its reads are (one placed). */
    ll_row("esc_carry_field_sinks", "main", 2, 1, false);
}

static void
test_escape_call_scopes(void)
{
    /* admitted: everything the call makes dies with it */
    call_row("esc_call_ok_word", "none", true, false);
    call_row("esc_call_ok_str_result", "none", true, true);
    call_row("esc_call_ok_param_rebind", "none", true, true);
    call_row("esc_call_ok_private_list", "none", true, false);
    /* eligible, but it mints nothing: no mark, no rewind */
    call_row("esc_call_mints_nothing", "none", false, false);
    call_row("esc_call_mints_nothing_via_calls", "none", false, false);
    /* a field read of any type and a match that tests, compares and
     * captures mint nothing; a str built in an arm or a guard, a
     * reflected name or an @extern view's str field still mints */
    call_row("esc_call_mints_nothing_fields", "none", false, false);
    call_row("esc_call_mints_nothing_match", "none", false, false);
    call_row("esc_call_mints_nothing_capture_fields", "none", false, false);
    call_row("esc_call_match_arm_mints", "none", true, false);
    call_row("esc_call_match_guard_mints", "none", true, false);
    call_row("esc_call_reflect_name_mints", "none", true, false);
    call_row("esc_call_view_field_mints", "none", true, false);
    /* the returned str as the call's one mint: no mark, no carry; one
     * made per pass, or beside another mint, keeps both */
    call_row("esc_call_result_index", "none", false, false);
    call_row("esc_call_result_local", "none", false, false);
    call_row("esc_call_result_concat", "none", false, false);
    call_row("esc_call_result_local_in_loop", "none", true, true);
    call_row("esc_call_result_and_other_mint", "none", true, true);
    call_row("esc_call_result_word_let", "none", false, false);
    /* a loop whose pass mints nothing, its user calls judged as the CALL
     * form judges them, gets no ITERATION scope; one that calls a task
     * returning a str, or runs in a task that parks, keeps it */
    loop_row("esc_loop_mints_nothing_via_calls", false);
    loop_row("esc_loop_mints_nothing_self_call", false);
    loop_row("esc_loop_call_returns_str", true);
    loop_row("esc_loop_in_parking_task", true);
    loop_row("esc_loop_in_coop_task", false);
    loop_row("esc_loop_holds_coop_loop", true);
    loop_row("esc_loop_holds_coop_while", true);
    /* word stores into containers made before the loop grow them, which
     * is kept either way: no scope and no long-lived store; a pass that
     * also makes a str keeps both */
    loop_row("esc_loop_word_stores", false);
    ll_row("esc_loop_word_stores", "probe", 0, 0, false);
    loop_row("esc_loop_dict_counting", false);
    ll_row("esc_loop_dict_counting", "probe", 0, 0, false);
    loop_row("esc_loop_word_store_mints_str", true);
    ll_row("esc_loop_word_store_mints_str", "probe", 1, 0, true);
    loop_row("esc_loop_str_growth_keeps_scope", true);
    ll_row("esc_loop_str_growth_keeps_scope", "probe", 2, 1, true);
    /* refused: a parameter (or the receiver) outlives the call */
    call_row("esc_call_param_append", "outer-mutation", false, false);
    call_row("esc_call_param_dict_store", "dict-set-store", false, false);
    call_row("esc_call_self_field", "outer-mutation", false, false);
    call_row("esc_call_via_callee", "outer-mutation", false, false);
    /* refused: a result that is not copied */
    call_row("esc_call_list_result", "return", false, false);
    call_row("esc_call_fallible", "return", false, false);
    /* a loop's frame-ending edge is no escape of the loop, but the CALL
     * scope around it still judges the result (MM v3 §2.4) */
    call_row("esc_call_loop_returns_list", "return", false, false);
    call_row("esc_call_loop_returns_str", "none", true, true);
    /* refused as any scope is */
    call_row("esc_call_closure", "mints-handle", false, false);
    /* recursion: covered by the call's own OUTER parameters, or not */
    call_row("esc_call_recursive", "none", true, false);
    call_row("esc_call_recursive_fresh_arg", "callee-cycle", false, false);
}

/* ---------------------- the S1 review's findings + the §9 pins --- */

static void
test_escape_defaults_are_walked(void)
{
    /* B14: parameter and field defaults are user code the caller runs */
    it("esc_b14_param_default_extern", "extern-arg");
    it("esc_b14_spawn_default_str", "spawn-shares");
    it("esc_b14_field_default_handle", "mints-handle");
}

static void
test_escape_pending_children_in_region(void)
{
    /* All four were parks-with-pending-child declines; S2's future-owned
     * result holder makes each ELIGIBLE (the loser / fire-and-forget cell
     * stays pending above the mark and owns its holder). */
    it("esc_print_file_parks", "none");
    it("esc_write_copies", "none");
    it("esc_fire_and_forget_spawn", "none");
    it("esc_select_loser", "none");
    it("esc_b7_method_frame", "none"); /* B7 method */
}

static void
test_escape_section9_pins(void)
{
    it("esc_set_comprehension_dunder", "outer-receiver"); /* B12 */
    it("esc_b9_refine_capture", "outer-binding");         /* B9 */
    it("esc_b11_struct0_gen_method", "lazy-pull");        /* B11 */
}

/* The top-level task of @p prog named @p name. */
static const velo_ast_node_t *
top_task(const velo_ast_node_t *prog, const char *name)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == strlen(name) &&
            memcmp(d->text, name, d->text_len) == 0) {
            return d;
        }
    }
    return NULL;
}

/* Case @p name's task @p task: how many of its long-lived stores give back
 * their value's call once they have copied it (the exit plan's
 * ll_value_scopes, gitea #1795), each answered by the query. */
static void
value_scope_row(const char *name, const char *task, size_t scopes)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = top_task(loaded.merged, task);
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    size_t got = plan != NULL ? plan->n_ll_value_scopes : 0;
    bool asks = true;
    for (size_t i = 0; i < got; i++) {
        asks = asks && velo_lang_exit_plan_store_rewinds_value(
                           plan, plan->ll_value_scopes[i]);
    }
    for (size_t i = 0; plan != NULL && i < plan->n_ll_stores; i++) {
        bool listed = false;
        for (size_t j = 0; j < got; j++) {
            listed = listed || plan->ll_value_scopes[j] == plan->ll_stores[i];
        }
        asks = asks && listed == velo_lang_exit_plan_store_rewinds_value(
                                     plan, plan->ll_stores[i]);
    }
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(scopes, got, name);
    TEST_ASSERT_TRUE_MESSAGE(asks, name);
}

/* Case @p name's task @p task as a CALL_RESULT scope: @p escapes. */
static void
call_result_row(const char *name, const char *task, bool escapes)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = top_task(loaded.merged, task);
    bool got =
        d == NULL || velo_lang_call_result_scope_escapes(loaded.merged, d);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, name);
    TEST_ASSERT_EQUAL_MESSAGE(escapes, got, name);
}

/* gitea #1795: a long-lived append of a call's `str` result gives the call
 * back once it has copied the result (escape/value_scopes.velo). */
static void
test_escape_value_scopes(void)
{
    value_scope_row("esc_value_scope_call", "fill", 1);
    /* `!` over the call; a Set add too */
    value_scope_row("esc_value_scope_fallible", "fill", 2);
    /* a fallible result is no CALL scope of its own, but is the caller's */
    call_result_row("esc_value_scope_fallible", "dec", false);
    /* the rewind frees only what lies above the mark */
    value_scope_row("esc_value_scope_param_result", "fill", 1);
    value_scope_row("esc_value_scope_arg_mints", "fill", 0);
    value_scope_row("esc_value_scope_callee_keeps", "fill", 0);
    call_result_row("esc_value_scope_callee_keeps", "note", true);
    value_scope_row("esc_value_scope_default_arg", "fill", 0);
    value_scope_row("esc_value_scope_parks", "fill", 0);
}

/* The VM's string pool peak so far (VELO_MEMSTATS's count_peak). */
static unsigned long
string_pool_peak(void)
{
    char *buf = NULL;
    size_t sz = 0;
    FILE *mem = velo_open_memstream(&buf, &sz);
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_TRUE(velo_memstats_dump(mem));
    velo_close_memstream(mem, &buf, &sz);
    TEST_ASSERT_NOT_NULL(buf);
    static const char key[] = "pool.string count_peak=";
    const char *at = strstr(buf, key);
    TEST_ASSERT_NOT_NULL(at);
    unsigned long peak = strtoul(at + sizeof key - 1, NULL, 10);
    free(buf);
    return peak;
}

/* Run case @p name's `main` on the VM; it answers 0 when its tokens read
 * back. */
static void
run_pool_case(const char *name)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_scheduler_reset_ids();
    velo_lang_cell_t out = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &out, NULL, NULL);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(0, out.as.i, name);
}

/* gitea #1795: the VM's string pool holds one string per kept token, not
 * the call's result and its copy both (40000): the loop does not rewind, so
 * only the value scope gives the result back, or, where the region is the
 * string pool itself, the store keeps the result without a copy. The peak
 * is the process's, so each run is judged as it adds to it. */
static void
test_escape_value_scope_string_pool(void)
{
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _putenv_s("VELO_MEMSTATS", "1"));
#else
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_MEMSTATS", "1", 1));
#endif
    velo_memstats_init();
    run_pool_case("esc_value_scope_pool");
    unsigned long peak = string_pool_peak();
    TEST_ASSERT_TRUE_MESSAGE(peak >= 20000 && peak < 21000, "value scope");
    run_pool_case("esc_value_scope_pool_unborrowed");
    peak = string_pool_peak();
    TEST_ASSERT_TRUE_MESSAGE(peak >= 20000 && peak < 21000,
                             "a region that is the string pool");
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _putenv_s("VELO_MEMSTATS", ""));
#else
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_MEMSTATS"));
#endif
}

/* Load and check case @p name of the escape group into @p loaded. */
static void
load_checked(const char *name, velo_lang_loaded_t *loaded,
             velo_lang_typeinfo_t **types)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, loaded, &diag), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded->merged, &diag, types),
        diag.msg);
}

/* The method @p name of struct @p sname among @p prog's items. */
static const velo_ast_node_t *
struct_method(const velo_ast_node_t *prog, const char *sname, const char *name)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || d->b == NULL ||
            d->text_len != strlen(sname) ||
            memcmp(d->text, sname, d->text_len) != 0) {
            continue;
        }
        for (size_t j = 0; j < d->b->items.count; j++) {
            const velo_ast_node_t *m = d->b->items.items[j];
            if (m->kind == VELO_AST_TASK_DECL && m->text_len == strlen(name) &&
                memcmp(m->text, name, m->text_len) == 0) {
                return m;
            }
        }
    }
    return NULL;
}

/* gitea #1756 S1: a method's per-call region. Its own loop keeps there
 * (a `mut` parameter too, and through a protocol: a dispatch calls the
 * method's own name); a dispatched call names no destination, so a method
 * storing into its receiver still refuses the caller's loop; a method that
 * sits in a protocol slot another implementation parks in has no region; a
 * method that parks has one (#1756 S3), as a generic struct's instance's
 * method does. */
static void
test_escape_method_regions(void)
{
    it("esc_method_loop_region", "none");
    it("esc_method_param_region", "none");
    it("esc_method_dispatched_loop", "none");
    it("esc_method_dispatch_store", "outer-mutation");
    it("esc_method_parks_region", "none");
    it("esc_method_async_slot_no_region", "outer-mutation");
    it("esc_method_async_slot_by_name", "outer-mutation");
    velo_lang_loaded_t a = {0};
    velo_lang_typeinfo_t *ta = NULL;
    load_checked("esc_method_regions", &a, &ta);
    const velo_ast_node_t *run = struct_method(a.merged, "Plain", "run");
    const velo_ast_node_t *wait = struct_method(a.merged, "Plain", "wait");
    /* the generic original is dropped after the check: its instance is a
     * concrete clone */
    const velo_ast_node_t *get =
        struct_method(a.merged, "Holder___G___int", "get");
    TEST_ASSERT_NOT_NULL(run);
    TEST_ASSERT_NOT_NULL(wait);
    TEST_ASSERT_NOT_NULL(get);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL,
                          velo_lang_task_ll_region(a.merged, run));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL,
                          velo_lang_task_ll_region(a.merged, wait));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL,
                          velo_lang_task_ll_region(a.merged, get));
    velo_lang_typeinfo_free(ta);
    velo_lang_loaded_free(&a);
}

/* gitea #1756 S2: `self` and field paths as destinations
 * (escape/receiver_destinations.velo). */
static void
test_escape_receiver_destinations(void)
{
    it("esc_recv_method_call", "none");
    it("esc_recv_field_path_call", "none");
    it("esc_recv_field_path_store", "none");
    it("esc_recv_self_forward", "none");
    it("esc_recv_dispatch_refuses", "outer-mutation");
    it("esc_recv_rebound_refuses", "outer-mutation");
    it("esc_recv_fresh_path_refuses", "outer-mutation");
    it("esc_recv_callee_local_refuses", "outer-mutation");
}

/* gitea #1798: a str field a confined method replaces is carried (a bytes
 * one too, gitea #2091), and the
 * call names no region for `self` unless the method keeps anything else
 * through it (escape/receiver_carry.velo). */
static void
test_escape_receiver_carry(void)
{
    it("esc_rcarry_feed", "none");
    it("esc_rcarry_mixed", "none");
    it("esc_rcarry_forward_path", "none");
    it("esc_rcarry_alias", "none");
    it("esc_rcarry_bytes_feed", "none");
    trace_row("esc_rcarry_bytes_feed",
              "call: Rd.feed@9: escape: outer-mutation at feed@12: a store "
              "into, or growth of, a list or struct not private to the "
              "scope\n"
              "call: main@17: eligible\n"
              "scope: main@20 for iteration: eligible\n"
              "carry: main@20 for: r.buf\n");
    trace_row("esc_rcarry_feed",
              "call: Rd.feed@8: escape: outer-mutation at feed@10: a store "
              "into, or growth of, a list or struct not private to the "
              "scope\n"
              "call: main@12: eligible\n"
              "scope: main@15 for iteration: eligible\n"
              "carry: main@15 for: r.buf\n");
    /* not confined: no carry line */
    trace_row("esc_rcarry_alias",
              "call: Rd.feed@8: escape: outer-mutation at feed@10: a store "
              "into, or growth of, a list or struct not private to the "
              "scope\n"
              "call: Rd.me@12: escape: return at me@12: a value minted in "
              "the scope is returned\n"
              "call: main@16: eligible\n"
              "scope: main@20 for iteration: eligible\n");
    dest_row("esc_rcarry_feed", "main", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    dest_row("esc_rcarry_mixed", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    dest_row("esc_rcarry_forward_path", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    dest_row("esc_rcarry_alias", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
}

/* Case @p name's `--why-not-rewind` trace into @p buf (@p cap bytes):
 * false when the case does not load or check, or the trace cannot be
 * read. */
static bool
trace_of(const char *name, char *buf, size_t cap)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (velo_case_load("escape", name, &loaded, &diag) != VELO_SUCCESS) {
        return false;
    }
    velo_lang_typeinfo_t *types = NULL;
    bool ok =
        velo_lang_typecheck_types(loaded.merged, &diag, &types) == VELO_SUCCESS;
    FILE *out = ok ? tmpfile() : NULL;
    size_t got = 0;
    if (out != NULL) {
        (void)velo_lang_scope_trace(loaded.merged, 0, out);
        ok = fseek(out, 0, SEEK_SET) == 0;
        got = ok ? fread(buf, 1, cap - 1, out) : 0;
        fclose(out);
    }
    buf[got] = '\0';
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return ok && out != NULL;
}

/* Does case @p name's `--why-not-rewind` trace carry a field of main's
 * loop (a `carry: main@` line)? */
static void
carry_row(const char *name, bool carried)
{
    char buf[2048];
    TEST_ASSERT_TRUE_MESSAGE(trace_of(name, buf, sizeof buf), name);
    TEST_ASSERT_EQUAL_MESSAGE(carried, strstr(buf, "carry: main@") != NULL,
                              name);
}

/* gitea #1854: a receiver bound to a FRESH FACTORY's result is carried as
 * one bound to a constructor is; a factory whose struct something else may
 * hold, or one the fixpoint cannot prove, is not
 * (docs/outer-mutation-rewind-design.md 7.6). */
static void
test_escape_receiver_carry_factory(void)
{
    static const char *const yes[] = {
        "esc_rcarry_factory",
        "esc_rcarry_factory_module",
        "esc_rcarry_factory_tail",
        "esc_rcarry_factory_generic",
    };
    static const char *const no[] = {
        "esc_rcarry_factory_kept",   "esc_rcarry_factory_captured",
        "esc_rcarry_factory_param",  "esc_rcarry_factory_field",
        "esc_rcarry_factory_either", "esc_rcarry_factory_recursive",
        "esc_rcarry_factory_mutual", "esc_rcarry_factory_parks",
    };
    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        it(yes[i], "none");
        carry_row(yes[i], true);
    }
    for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) {
        it(no[i], "none");
        carry_row(no[i], false);
        /* the feed's call still names the root's region */
        dest_row(no[i], "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    }
    dest_row("esc_rcarry_factory", "main", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    it("esc_rcarry_factory_in_pass", "outer-binding");
}

/* gitea #2074: a confined method may park (on a receive, or a socket read
 * through `self.m()`): its field is carried, and a parking callee takes no
 * destination, so the call names no region. A park that hands the receiver
 * to another task (a spawn, a send) leaves it unconfined: the scope refuses
 * (docs/outer-mutation-rewind-design.md 7.7). */
static void
test_escape_receiver_carry_parking(void)
{
    static const char *const yes[] = {"esc_rcarry_park_recv",
                                      "esc_rcarry_park_sock"};
    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        it(yes[i], "none");
        carry_row(yes[i], true);
        dest_row(yes[i], "main", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    }
    /* not confined: no carry, the store keeps into the loop's region
     * (gitea #2104) */
    it("esc_rcarry_park_spawn_self", "none");
    carry_row("esc_rcarry_park_spawn_self", false);
    it("esc_rcarry_park_send_self", "none");
    carry_row("esc_rcarry_park_send_self", false);
}

/* gitea #2074 part B: a free task the root is bound to as a parameter is
 * confined as a method is in `self`; the root bound to two parameters, a
 * parameter passed on as two arguments, one a lambda names, or one whose
 * name the callee binds again is not
 * (docs/outer-mutation-rewind-design.md 7.7). */
static void
test_escape_receiver_carry_free_task(void)
{
    static const char *const yes[] = {"esc_rcarry_free_task",
                                      "esc_rcarry_free_module"};
    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        it(yes[i], "none");
        carry_row(yes[i], true);
    }
    dest_row("esc_rcarry_free_task", "main", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    static const char *const no[] = {"esc_rcarry_free_twice",
                                     "esc_rcarry_free_passed_twice"};
    for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) {
        it(no[i], "none");
        carry_row(no[i], false);
        dest_row(no[i], "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    }
    it("esc_rcarry_free_lambda", "mints-handle");
    carry_row("esc_rcarry_free_lambda", false);
    /* a `for` variable or a match capture rebinding the parameter's name:
     * a store through it reaches another struct, whose field the loop does
     * not carry, so the loop refuses */
    static const char *const rebound[] = {"esc_rcarry_free_rebound_for",
                                          "esc_rcarry_free_rebound_match"};
    for (size_t i = 0; i < sizeof rebound / sizeof rebound[0]; i++) {
        it(rebound[i], "outer-mutation");
        carry_row(rebound[i], false);
    }
}

/* gitea #2080: a hidden spawn's copied argument joins the caller's region
 * pool, and the walk binds the parameter as minted in the pass. A reply-only
 * borrower and a dispatch to a non-parking implementation are hidden spawns
 * (velo_lang_call_hides_spawn, not velo_lang_task_may_park); a borrowed
 * struct's str kept in a carried field is copied out; the copied closure kept
 * in an object from before the loop refuses. */
static void
test_escape_hidden_spawn_args(void)
{
    it("esc_hspawn_reply_closure", "none");
    it("esc_hspawn_dispatch_closure", "none");
    it("esc_hspawn_borrowed_struct_carry", "none");
    carry_row("esc_hspawn_borrowed_struct_carry", true);
    it("esc_hspawn_reply_store_closure", "outer-mutation");
}

/* gitea #2098: a factory that builds its struct into a local and returns it
 * unaliased is fresh, so the caller's receiver is carried; an alias of the
 * local (passed, stored, appended, captured, sent, spawned, returned inside
 * another value, bound to another name, a parameter, a non-fresh write)
 * keeps it a plain receiver, whose fields are kept long-lived. */
static void
test_escape_factory_local(void)
{
    it("esc_factory_local_carried", "none");
    carry_row("esc_factory_local_carried", true);
    /* every aliased row is judged before the test fails, so a too-lax rule
     * names each shape it admits */
    static const char *const aliased[] = {
        "esc_factory_local_passed",     "esc_factory_local_stored",
        "esc_factory_local_appended",   "esc_factory_local_lambda",
        "esc_factory_local_sent",       "esc_factory_local_spawn_parks",
        "esc_factory_local_other_path", "esc_factory_local_rebound",
        "esc_factory_local_param",      "esc_factory_local_stale_write"};
    char bad[1024] = "";
    size_t used = 0;
    for (size_t i = 0; i < sizeof aliased / sizeof aliased[0]; i++) {
        char buf[2048];
        bool ok = trace_of(aliased[i], buf, sizeof buf);
        const char *at = ok ? strstr(buf, "scope: main@") : NULL;
        const char *eol = at != NULL ? strchr(at, '\n') : NULL;
        const char *el = at != NULL ? strstr(at, ": eligible") : NULL;
        ok = el != NULL && (eol == NULL || el < eol) &&
             strstr(buf, "carry: main@") == NULL;
        if (!ok && used < sizeof bad) {
            int w = snprintf(bad + used, sizeof bad - used, " %s", aliased[i]);
            used += w > 0 ? (size_t)w : 0;
        }
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", bad,
                                     "aliased rows not eligible-uncarried");
}

/* gitea #2070: a `str` field reached through struct fields of a root local
 * is carried when every intermediate is fresh wherever it is built or
 * written and is used only as a field base or a confined callee's receiver
 * or argument (escape/path_carry.velo). Every row is judged before the test
 * fails, so a too-lax or too-strict rule names each shape it gets wrong. */
static void
test_escape_path_carry(void)
{
    static const char *const yes[] = {
        "esc_path_inline",        "esc_path_method",
        "esc_path_outer_method",  "esc_path_free_task",
        "esc_path_factory",       "esc_path_factory_local",
        "esc_path_outside_write", "esc_path_none_test",
        "esc_path_three",         "esc_path_generic",
        "esc_path_returns_field", "esc_path_generic_intermediate",
        "esc_path_bytes_method"};
    static const char *const no[] = {
        "esc_path_ctor_alias",         "esc_path_none_ctor",
        "esc_path_value_read",         "esc_path_kept",
        "esc_path_method_returns",     "esc_path_match",
        "esc_path_for_literal",        "esc_path_lambda",
        "esc_path_written_in_pass",    "esc_path_callee_writes",
        "esc_path_outside_alias",      "esc_path_factory_param",
        "esc_path_factory_local_leak", "esc_path_too_deep",
        "esc_path_self_returns",       "esc_path_protocol",
        "esc_path_two_paths",          "esc_path_two_paths_trans",
        "esc_path_two_paths_method"};
    char bad[1024] = "";
    size_t used = 0;
    for (size_t i = 0;
         i < sizeof yes / sizeof yes[0] + sizeof no / sizeof no[0]; i++) {
        bool want = i < sizeof yes / sizeof yes[0];
        const char *name = want ? yes[i] : no[i - sizeof yes / sizeof yes[0]];
        char buf[2048];
        bool ok = trace_of(name, buf, sizeof buf);
        /* a carried path field's line names a field of a field */
        const char *cy = ok ? strstr(buf, "carry: main@") : NULL;
        bool path = false;
        for (; cy != NULL; cy = strstr(cy + 1, "carry: main@")) {
            const char *colon = strstr(cy, ": ");
            colon = colon != NULL ? strstr(colon + 2, ": ") : NULL;
            const char *eol = strchr(cy, '\n');
            const char *dot1 = colon != NULL ? strchr(colon, '.') : NULL;
            const char *dot2 = dot1 != NULL ? strchr(dot1 + 1, '.') : NULL;
            path = path || (dot2 != NULL && (eol == NULL || dot2 < eol));
        }
        if ((!ok || path != want) && used < sizeof bad) {
            int w = snprintf(bad + used, sizeof bad - used, " %s", name);
            used += w > 0 ? (size_t)w : 0;
        }
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", bad, "path rows judged wrong");
}

/* gitea #2121: a scope carries up to VELO_LANG_SCOPE_MAX_CARRY (8) names
 * and fields, here eight fields replaced by a parking wrapper's method with
 * no region named for `self`; a name written only pre-mark values takes no
 * carry; one more used carry refuses the scope (carry-cap), never rewinds it
 * with the extra one long-lived (escape/carry_cap.velo). */
static void
test_escape_carry_cap(void)
{
    char buf[2048];
    TEST_ASSERT_TRUE(trace_of("esc_carry_cap_eight", buf, sizeof buf));
    TEST_ASSERT_NOT_NULL(
        strstr(buf, "scope: run@38 for iteration: eligible\n"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "carry: run@38 for: o.r.h\n"));
    dest_row("esc_carry_cap_eight", "run", 0u, 0, 0, VELO_LANG_LL_SRC_NONE);
    it("esc_carry_cap_premark", "none");
    TEST_ASSERT_TRUE(trace_of("esc_carry_cap_premark", buf, sizeof buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, " for: o.r.h\n"));
    TEST_ASSERT_NULL(strstr(buf, " for: s\n"));
    it("esc_carry_cap_candidates", "carry-cap");
    it("esc_carry_cap_nine", "carry-cap");
    it("esc_carry_cap_names", "carry-cap");
}

/* gitea #2102: a confined callee may test its `T | None` parameter against
 * None (`is None`, `is not None`, `== None`, `None !=`): the receiver stays
 * carried, a parking method's too. A guarded callee that keeps the struct
 * (appended, stored in a field) is not confined; a match capture of the
 * parameter is not either (escape/none_test.velo). */
static void
test_escape_none_test(void)
{
    static const char *const yes[] = {"esc_none_test_carried",
                                      "esc_none_test_parking",
                                      "esc_none_test_plain"};
    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        it(yes[i], "none");
        carry_row(yes[i], true);
    }
    static const char *const no[] = {
        "esc_none_test_kept", "esc_none_test_stored", "esc_none_test_match"};
    for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) {
        it(no[i], "none");
        carry_row(no[i], false);
    }
    /* gitea #2104: the parking method's store keeps into the loop's region */
    it("esc_none_test_match_parking", "none");
    carry_row("esc_none_test_match_parking", false);
}

/* gitea #2106: one call binding two carried plain roots (`f(o, p)`) carried
 * both while only the first was the callee's carried receiver, so the other
 * root's field read as outer, and natively a retaining `@extern` kept a
 * pointer the rewind poisoned. Neither is carried now; the loop still
 * rewinds, keeping both fields long-lived (escape/receiver_carry.velo). */
static void
test_escape_two_carried_roots(void)
{
    static const char *const rows[] = {"esc_rcarry_two_roots",
                                       "esc_rcarry_two_roots_second"};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        it(rows[i], "none");
        carry_row(rows[i], false);
    }
}

/* The ok half of a fallible user call is classed by what its `return`s
 * build: a match's ok capture over a fresh-building callee is private, as a
 * `!` is; over a callee handing back an outer value it is not, and an error
 * arm's binding stays unknown (escape/fallible_ok.velo). */
static void
test_escape_fallible_ok_half(void)
{
    it("esc_ok_fallible_capture_dunder", "none");
    it("esc_ok_fallible_tryprop_dunder", "none");
    it("esc_fallible_capture_returns_outer", "outer-receiver");
    it("esc_fallible_tryprop_returns_outer", "outer-receiver");
    it("esc_fallible_error_arm_dunder", "outer-receiver");
    it("esc_ok_fallible_capture_deep_walk", "none");
}

/* gitea #2006: DEEP mode's class of a free call joins its returns with each
 * parameter bound to the call's own argument class; a hidden spawn's result
 * stays fresh (a reply-only callee too), and a free task reading a carried
 * root's field binds that parameter MIXED|REACH, so its result handed to a
 * retaining `@extern` refuses the carry (the loop keeps the field
 * long-lived, with no carry). */
static void
test_escape_returns_class(void)
{
    it("esc_ok_returned_param_fresh_arg", "none");
    it("esc_returned_param_outer_arg", "none");
    it("esc_returned_param_fresh_to_outer_binding", "outer-binding");
    it("esc_parking_returned_param_stays_fresh", "outer-binding");
    it("esc_recursive_returned_param_fallback", "none");
    it("esc_hspawn_reply_returns_param", "none");
    carry_row("esc_hspawn_reply_returns_param", true);
    it("esc_carried_root_free_task_extern", "none");
    carry_row("esc_carried_root_free_task_extern", false);
}

/* velo_lang_hidden_spawn_binds_fresh, parameter by parameter: a `mut` struct
 * or container is passed by pointer; a `mut` function value is copied. */
static void
test_escape_hidden_spawn_binds_fresh(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("escape", "esc_hspawn_binds_fresh", &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types));
    const velo_ast_node_t *d = top_task(loaded.merged, "f");
    TEST_ASSERT_NOT_NULL(d);
    /* a g h s c n xs t k p */
    static const bool want[] = {false, true,  true, false, false,
                                true,  false, true, false, false};
    TEST_ASSERT_EQUAL_size_t(sizeof want / sizeof want[0], d->items.count);
    for (size_t j = 0; j < d->items.count; j++) {
        char msg[32];
        (void)snprintf(msg, sizeof msg, "parameter %zu", j);
        TEST_ASSERT_EQUAL_MESSAGE(
            want[j], velo_lang_hidden_spawn_binds_fresh(d, j), msg);
    }
    TEST_ASSERT_FALSE(velo_lang_hidden_spawn_binds_fresh(d, d->items.count));
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* Case @p name's task @p task: is its exit plan's region per call, for a
 * task that may park (the plan's half of cg_task_ll_child)? */
static void
child_row(const char *name, const char *task, bool child)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("escape", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        name);
    const velo_ast_node_t *d = top_task(loaded.merged, task);
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        d != NULL ? velo_lang_exit_plan_create(loaded.merged, d, &plan)
                  : VELO_ERROR_INVALID_ARGUMENT;
    bool per_call = plan != NULL && plan->ll_per_call;
    bool got = per_call && velo_lang_task_may_park(loaded.merged, d);
    velo_lang_exit_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_MESSAGE(child, got, name);
    TEST_ASSERT_TRUE_MESSAGE(!got || per_call, name);
}

/* gitea #1756 S3: a called task that parks gets a per-call region; since
 * gitea #2104 it takes destinations as a callee that cannot park does, and
 * its caller's loop names one (escape/parking_callees.velo). */
static void
test_escape_parking_callees(void)
{
    it("esc_park_root_local", "none");
    it("esc_park_mut_param", "none");
    it("esc_park_caller_names", "none");
    it("esc_park_names_inner", "none");
    ll_row("esc_park_root_local", "fill", 1, 1, true);
    child_row("esc_park_root_local", "fill", true);
    child_row("esc_park_root_local", "main", false);
    /* its own `mut` parameter is a destination parameter */
    ll_row("esc_park_mut_param", "fill", 1, 1, true);
    dest_row("esc_park_mut_param", "fill", 1u, 1, 0, VELO_LANG_LL_SRC_NONE);
    child_row("esc_park_mut_param", "fill", true);
    /* the caller's loop names its own region for it */
    dest_row("esc_park_caller_names", "main", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    child_row("esc_park_caller_names", "add", true);
    /* a parking task names its own region for a non-parking callee */
    dest_row("esc_park_names_inner", "mid", 0u, 0, 1, VELO_LANG_LL_SRC_OWN);
    child_row("esc_park_names_inner", "mid", true);
    child_row("esc_park_names_inner", "note", false);
}

/* gitea #2104: a parking callee takes the destination its caller names for
 * a `mut` parameter, forwarded down a chain of parking tasks; a protocol
 * dispatch and a spawn name none (escape/park_dest.velo). */
static void
test_escape_park_dest(void)
{
    it("esc_park_dest_param", "none");
    dest_row("esc_park_dest_param", "drain", 1u, 0, 1, 0);
    it("esc_park_dest_nested", "none");
    dest_row("esc_park_dest_nested", "pump", 1u, 0, 1, 0);
    dest_row("esc_park_dest_nested", "drain", 1u, 0, 2, 0);
    it("esc_park_dest_dispatch", "outer-mutation");
    it("esc_park_dest_dispatch_twin", "outer-mutation");
    it("esc_park_dest_spawned", "none");
    /* the loop's call forwards drain's destination; the spawn's call has no
     * row */
    dest_row("esc_park_dest_spawned", "drain", 3u, 0, 1, 0);
}

/* velo_lang_region_roots_create: an installed table answers
 * velo_lang_task_ll_region and velo_lang_task_may_park as the whole-program
 * visit and the cancel plan do, only for its own program, and installs
 * nest. */
static void
test_escape_region_roots_table(void)
{
    static const char *const names[] = {"worker", "helper", "named", "waiter"};
    enum { N = 4 };
    velo_lang_loaded_t a = {0};
    velo_lang_loaded_t b = {0};
    velo_lang_typeinfo_t *ta = NULL;
    velo_lang_typeinfo_t *tb = NULL;
    load_checked("esc_region_roots", &a, &ta);
    load_checked("esc_region_roots", &b, &tb);
    velo_lang_ll_region_t want[N];
    bool parks[N];
    for (int i = 0; i < N; i++) {
        const velo_ast_node_t *t = top_task(a.merged, names[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(t, names[i]);
        want[i] = velo_lang_task_ll_region(a.merged, t);
        parks[i] = velo_lang_task_may_park(a.merged, t);
    }
    /* spawned only: a root; called, or read as a value: not one */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_TASK, want[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL, want[1]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL, want[2]);
    /* called and parks: per call too (#1756 S3) */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LL_CALL, want[3]);
    TEST_ASSERT_FALSE(parks[1]);
    TEST_ASSERT_TRUE(parks[3]);
    velo_lang_region_roots_t *ra = NULL;
    velo_lang_region_roots_t *rb = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_region_roots_create(a.merged, &ra));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_region_roots_create(b.merged, &rb));
    velo_lang_region_roots_install(ra);
    for (int i = 0; i < N; i++) {
        const velo_ast_node_t *t = top_task(a.merged, names[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            want[i], velo_lang_task_ll_region(a.merged, t), names[i]);
        /* twice: the first ask fills the memo, the second reads it */
        TEST_ASSERT_EQUAL_MESSAGE(
            parks[i], velo_lang_task_may_park(a.merged, t), names[i]);
        TEST_ASSERT_EQUAL_MESSAGE(
            parks[i], velo_lang_task_may_park(a.merged, t), names[i]);
    }
    /* Nested: b's table answers for b, a's asks walk; then a's again. */
    velo_lang_region_roots_install(rb);
    for (int i = 0; i < N; i++) {
        const velo_ast_node_t *tb_task = top_task(b.merged, names[i]);
        const velo_ast_node_t *ta_task = top_task(a.merged, names[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            want[i], velo_lang_task_ll_region(b.merged, tb_task), names[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            want[i], velo_lang_task_ll_region(a.merged, ta_task), names[i]);
        TEST_ASSERT_EQUAL_MESSAGE(
            parks[i], velo_lang_task_may_park(b.merged, tb_task), names[i]);
        TEST_ASSERT_EQUAL_MESSAGE(
            parks[i], velo_lang_task_may_park(a.merged, ta_task), names[i]);
    }
    velo_lang_region_roots_destroy(rb);
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            want[i],
            velo_lang_task_ll_region(a.merged, top_task(a.merged, names[i])),
            names[i]);
    }
    velo_lang_region_roots_destroy(ra);
    velo_lang_region_roots_destroy(NULL);
    velo_lang_typeinfo_free(ta);
    velo_lang_typeinfo_free(tb);
    velo_lang_loaded_free(&a);
    velo_lang_loaded_free(&b);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_escape_measured_shapes_are_eligible);
    RUN_TEST(test_escape_trace_mints_nothing);
    RUN_TEST(test_escape_word_stores_admitted);
    RUN_TEST(test_escape_private_values_admitted);
    RUN_TEST(test_escape_copying_crossings_admitted);
    RUN_TEST(test_escape_suspension_clauses);
    RUN_TEST(test_escape_exit_sinks);
    RUN_TEST(test_escape_tls_and_extern_handles);
    RUN_TEST(test_escape_binding_sinks);
    RUN_TEST(test_escape_mutation_sinks);
    RUN_TEST(test_escape_call_sinks);
    RUN_TEST(test_escape_crossing_sinks);
    RUN_TEST(test_escape_handle_and_parallel_declines);
    RUN_TEST(test_escape_scope_rewind_declines_corpus);
    RUN_TEST(test_escape_scope_rewind_instance_corpus);
    RUN_TEST(test_escape_cross_class_table);
    RUN_TEST(test_escape_callee_visit_discipline);
    RUN_TEST(test_escape_reason_table_complete);
    RUN_TEST(test_escape_not_a_scope);
    RUN_TEST(test_escape_trace_text);
    RUN_TEST(test_escape_trace_carry);
    RUN_TEST(test_escape_defaults_are_walked);
    RUN_TEST(test_escape_pending_children_in_region);
    RUN_TEST(test_escape_section9_pins);
    RUN_TEST(test_escape_call_scopes);
    RUN_TEST(test_escape_long_lived_placement);
    RUN_TEST(test_escape_callee_destinations);
    RUN_TEST(test_escape_method_regions);
    RUN_TEST(test_escape_receiver_destinations);
    RUN_TEST(test_escape_receiver_carry);
    RUN_TEST(test_escape_receiver_carry_factory);
    RUN_TEST(test_escape_receiver_carry_parking);
    RUN_TEST(test_escape_receiver_carry_free_task);
    RUN_TEST(test_escape_hidden_spawn_args);
    RUN_TEST(test_escape_hidden_spawn_binds_fresh);
    RUN_TEST(test_escape_factory_local);
    RUN_TEST(test_escape_none_test);
    RUN_TEST(test_escape_two_carried_roots);
    RUN_TEST(test_escape_path_carry);
    RUN_TEST(test_escape_carry_cap);
    RUN_TEST(test_escape_returns_class);
    RUN_TEST(test_escape_parking_callees);
    RUN_TEST(test_escape_park_dest);
    RUN_TEST(test_escape_value_scopes);
    RUN_TEST(test_escape_fallible_ok_half);
    RUN_TEST(test_escape_value_scope_string_pool);
    RUN_TEST(test_escape_region_roots_table);
    return UNITY_END();
}
