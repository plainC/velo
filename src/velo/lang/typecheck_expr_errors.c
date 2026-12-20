/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_expr_errors.c
 * @brief Error-union expressions: the postfix `!` and `await h ! TaskFault`.
 *
 * Split out of typecheck_expr.c (pure move): the TRYPROP arm of
 * check_expr_impl and await_fault_view. Both are declared in
 * typecheck_errunion.h. See typecheck.c's own top-of-file doc for the
 * two-pass checker this file is a satellite of.
 */

#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h" /* tc_note_return */
#include "velo/lang/typecheck_internal.h"

/* @ref await_fault_view (typecheck_errunion.h). */
type_t
await_fault_view(tc_t *tc, const velo_ast_node_t *node, type_t f)
{
    if (!f.contained) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "`await h ! TaskFault` needs h spawned into "
                "`Domain(isolate=True)`: in a plain Domain the child's fault "
                "cancels its siblings and the join re-raises it");
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *tf = struct_lookup(tc, node->text, node->text_len);
    uint16_t pm = 0;
    if (!tc_prelude_mod(tc, &pm)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: `! TaskFault` needs the prelude; load the program "
                "through the loader");
        return scalar(TY_ANY);
    }
    if (tf == NULL || tf->mod_id != pm || tf->op != VELO_TOK_KW_ERROR) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'TaskFault' here names a declaration other than the "
                "prelude's, which shadows it: rename that one to observe a "
                "child's fault");
        return scalar(TY_ANY);
    }
    record_named_decl(tc, node, tf);
    type_t el = *f.elem;
    if (el.kind != TY_ERRUNION) {
        return (type_t){
            .kind = TY_ERRUNION, .elem = elem_ptr(tc, el), .sdecl = tf};
    }
    enum { VIEW_MAX_ERRS = 8 };
    const velo_ast_node_t *edecls[VIEW_MAX_ERRS];
    size_t ne = 0;
    const velo_ast_node_t *err = el.sdecl;
    if (err->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < err->items.count && ne < VIEW_MAX_ERRS; i++) {
            edecls[ne++] = err->items.items[i]->resolved_decl;
        }
    } else {
        edecls[ne++] = err;
    }
    for (size_t i = 0; i < ne; i++) {
        if (edecls[i] == tf) {
            return el; /* the child's own error set already holds it */
        }
    }
    if (ne >= VIEW_MAX_ERRS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "the child's error set already holds %d error types; "
                "`! TaskFault` cannot add a ninth",
                VIEW_MAX_ERRS);
        return scalar(TY_ANY);
    }
    edecls[ne++] = tf;
    const velo_ast_node_t *sum = errunion_sum_decl(tc, node, edecls, ne);
    if (sum == NULL) {
        return scalar(TY_ANY);
    }
    el.sdecl = sum;
    return el;
}

/* The postfix `e !` arm of check_expr_impl (typecheck_errunion.h). */
type_t
check_expr_tryprop(tc_t *tc, const velo_ast_node_t *node)
{
    /* postfix `e !` — propagate the error half to the enclosing task and
     * narrow to the ok type. Requires: e is an error union, the
     * enclosing task is fallible, and its error set covers e's. */
    type_t v = check_expr(tc, node->a);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (tc->in_default) {
        /* Checked BEFORE the fallible-context test below:
         * a default is checked with tc->cur_ret still set to the
         * enclosing task's return type, so a default inside a fallible
         * task would otherwise sail through that test — this must fire
         * identically whether or not the enclosing task is fallible.
         * Checked BEFORE in_lambda too (below) — deliberately: a `!`
         * inside a lambda that a default constructs (`cb: () -> int =
         * lambda: f() !`) is doubly wrong (no caller AND the wrong
         * one), and naming the default is the more useful of the two
         * true diagnoses since the lambda itself is unreachable at
         * default-evaluation time regardless. in_default is never
         * cleared while descending into a nested lambda body, so this
         * ordering is what decides which of the two fires. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' inside a default value: it has no caller to "
                "propagate the error to (handle the error with 'match', "
                "or make it required)");
        return scalar(TY_ANY);
    }
    if (tc->in_defer) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' inside a defer body: a defer runs AT an exit, so it "
                "cannot introduce one (handle the error with 'match')");
        return scalar(TY_ANY);
    }
    if (tc->in_lambda) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' inside a lambda: it would return from the LAMBDA, "
                "not the enclosing task (handle the error with 'match')");
        return scalar(TY_ANY);
    }
    if (tc_in_parallel_body(tc)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' cannot leave a parallel for: the iterations run "
                "concurrently; handle the error in the body with 'match' "
                "and fail after the loop");
        return scalar(TY_ANY);
    }
    if (v.kind != TY_ERRUNION) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' propagates a fallible result, but the expression is "
                "%s (not 'T ! E')",
                tn(v));
        return scalar(TY_ANY);
    }
    if (tc->cur_ret.kind != TY_ERRUNION) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' returns the error to the caller, so the enclosing "
                "task must be declared fallible ('-> T ! E'); it returns "
                "%s",
                tn(tc->cur_ret));
        return scalar(TY_ANY);
    }
    if (!eu_errs_subset(v.sdecl, tc->cur_ret.sdecl)) {
        char have[96];
        errset_name(tc->cur_ret.sdecl, have, sizeof have);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'!' propagates %s, but the enclosing task's error set "
                "(%s) does not include every error it can carry",
                tn(v), have);
        return scalar(TY_ANY);
    }
    /* the error half leaves the task here, running every
     * armed defer and errdefer; it is a `fail` of what `e` may borrow
     * (DEC-802-4 (b)). */
    tc_note_return(tc, node->a, 0);
    flow_exit(tc, TC_EXIT_ERROR, -1, node);
    return deref_or_any(v.elem);
}
