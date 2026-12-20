/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The EXPR_STMT family of the statement dispatcher (codegen_stmt_lower.c's
 * lower_native_stmt_body): a bulk call's comprehension source built ahead,
 * print() with its built-ahead comprehension arguments, set_priority, a
 * by-reference channel send or reply, a bare `f() !`, and a plain
 * expression evaluated for its effect. */

#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"

cx_node_t *
lower_native_expr_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A bulk call's comprehension source: built into a temp in a block
     * around the statement, which then reads it (the substitution). A
     * fault while building skips the call, as the VM never reaches it. */
    const velo_ast_node_t *hc = stmt_hoisted_comp_src(cg, mod, n);
    if (hc != NULL && cg->comp_hoist_node != hc) {
        cx_node_t *hs = cx_seq(cg);
        cx_push(cg, hs, cx_indent(cg));
        cx_push(cg, hs, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, hs, hoist_comprehension_stmt(cg, mod, hc));
        cx_push(cg, hs, cx_indent(cg));
        cx_push(cg, hs, cx_textf(cg, "if (%s1) {\n", cg_latch_conjunct(cg)));
        cg->indent++;
        cx_push(cg, hs, lower_native_expr_stmt(cg, mod, n));
        /* Disarmed: a statement emitted again (a defer body on each
         * exit edge) hoists afresh into a block of its own. */
        cg->comp_hoist_node = NULL;
        cg->indent--;
        cx_push(cg, hs, cx_indent(cg));
        cx_push(cg, hs, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, hs, cx_indent(cg));
        cx_push(cg, hs, cx_text(cg, "}\n"));
        return hs;
    }
    /* A print statement lifts its string args to temps first (single-eval),
     * so print(fn()) evaluates fn() once. */
    if (call_is_print(cg, mod, n->a)) {
        /* A comprehension argument is built ahead (the print gate's
         * cg_comp_hoists). */
        const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
        int nh =
            cg_comp_hoists((const velo_ast_node_t *const *)n->a->items.items,
                           n->a->items.count, hs);
        if (nh <= 0) {
            return lower_native_print_stmt(cg, mod, n->a);
        }
        cx_node_t *ps = cx_seq(cg);
        int mark = hoist_comprehensions_open(cg, mod, ps, hs, nh);
        cx_push(cg, ps, lower_native_print_stmt(cg, mod, n->a));
        hoist_comprehensions_close(cg, ps, nh, mark);
        return ps;
    }
    /* `set_priority(band)`: the running task re-bands ITSELF, through the
     * header its run_fn was handed. `velo__self` is a velo_task_header_t *
     * in every run_fn shape (a messaging owner's is reached through its
     * base), and the gate has already refused a task that lowers as a plain
     * function, which would have no self at all. */
    if (call_is_set_priority(cg, mod, n->a)) {
        if (n->a->items.count != 1) {
            /* The gate declines this shape and the checker hard-errors on
             * it, so reaching here means the two drifted — fail loudly
             * rather than fall through to the generic call path, which
             * would emit a call to a task that does not exist. */
            cg_fail(cg, n->a, VELO_CG_UNSUPPORTED,
                    "set_priority takes exactly one band");
            return cx_text(cg, "");
        }
        cx_node_t *sp = cx_seq(cg);
        cx_push(cg, sp, cx_indent(cg));
        cx_push(cg, sp,
                cx_text(cg, "velo_task_set_priority(velo__self, "
                            "(velo_task_priority_t)"));
        cx_push(cg, sp, lower_native_expr(cg, mod, n->a->items.items[0]));
        cx_push(cg, sp, cx_text(cg, ");\n"));
        return sp;
    }
    /* A by-reference channel send is a block (region + envelope), not an
     * expression — see node_is_chan_byref_send. */
    if (n->a != NULL && node_is_chan_reply(n->a)) {
        /* before the by-ref send arm, which a by-ref
         * reply also satisfies (node_is_chan_byref_send). */
        return lower_chan_reply(cg, mod, n->a);
    }
    if (n->a != NULL && node_is_chan_byref_send(n->a)) {
        return lower_chan_byref_send(cg, mod, n->a);
    }
    if (n->a != NULL && n->a->kind == VELO_AST_TRYPROP) {
        /* a bare `f(...) !` statement — the SAME
         * TRYPROP-root preamble the LET/ASSIGN/RETURN roots use
         * (lower_eu_tryprop_preamble: hoist, propagate-on-error,
         * interleaved defers, jump), with lower_eu_tryprop_ok_bind's
         * own bare-root fallback discarding the ok value (@p n here is
         * the EXPR_STMT itself, whose kind is neither LET nor ASSIGN,
         * so lower_eu_ok_bind's `st->kind` dispatch falls to "a bare
         * `f() !` root: the ok value is discarded" and emits nothing
         * for it — ONE copy, no separate discard path to drift).
         *
         * Never reached for an async-callee operand: task_is_async_eff
         * routes such a task's whole body through emit_async_branch
         * instead, whose own EXPR_STMT+TRYPROP arm (codegen_async_branch.c)
         * is the async twin — the sync/async split every
         * other TRYPROP root already has. */
        unsigned k = 0;
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, n->a, &k));
        cx_push(cg, seq, lower_eu_tryprop_ok_bind(cg, mod, n, k));
        return seq;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "(void)("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, ");\n"));
    return seq;
}
