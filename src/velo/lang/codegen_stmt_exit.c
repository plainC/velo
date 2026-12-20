/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_stmt_exit.c
 * @brief C backend, statement lowering: exit edges, defers and error-union
 * edges.
 *
 * The native head-condition and error bails, the exit-plan recorder and
 * accessors, the defer bodies run at an exit (including the fault edge), and
 * the error-union return / fail values and `!`-propagation preambles.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/exit_plan.h"      /* the sync exit edge */
#include "velo/lang/fault_plan.h"     /* every fault position */
#include "velo/lang/file_park_plan.h" /* the file latch's sites */
#include "velo/lang/recursion_plan.h" /* freed with the plans */
#include "velo/lang/type.h"

static cx_node_t *lower_owed_fault_bail(cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *owed);

/* The may-fault rule's type classes (fault_plan.h), read off the native C
 * type (a type variable resolves through the active substitution). */
velo_lang_fault_tclass_t
cg_fault_tclass(const velo_ast_node_t *n)
{
    cg_ctype_t t = ctype_of(n);
    if (ct_is_scalar(t)) {
        return VELO_LANG_FAULT_TCLASS_SCALAR;
    }
    if (t == CT_FILE || t == CT_SOCKET) {
        return VELO_LANG_FAULT_TCLASS_HANDLE;
    }
    if (cg_iter_changed_fault(t) != NULL) {
        return VELO_LANG_FAULT_TCLASS_KEYED;
    }
    return VELO_LANG_FAULT_TCLASS_OTHER;
}

/* Contract and rationale in codegen_stmt_internal.h. */
cx_node_t *
lower_iter_step_check(cg_t *cg, uint16_t mod, const velo_ast_node_t *loop,
                      cx_node_t *coll, const char *ver)
{
    const velo_ast_node_t *iter =
        loop->kind == VELO_AST_FOR ? loop->b : loop->c;
    const char *kind = cg_iter_changed_fault(ctype_of(iter));
    cx_node_t *seq = cx_seq(cg);
    if (kind == NULL) {
        return seq;
    }
    bool stamp = cg->native_has_fallible && cg->cur_fault_site > 0 &&
                 velo_lang_fault_for_step_may_fault(loop, cg_fault_tclass);
    cx_push(cg, seq,
            cx_text(cg, stamp ? "velo_cghead(velo_cgiter_same("
                                "velo_cgkeyed_ver(("
                              : "velo_cgiter_same(velo_cgkeyed_ver(("));
    cx_push(cg, seq, coll);
    cx_push(cg, seq,
            cx_textf(cg, ")->velo__index), %s, velo__err, %s)", ver, kind));
    if (stamp) {
        cx_push(cg, seq,
                cx_textf(cg, ", velo__err, %d)",
                         cg_fault_site_index(cg, mod, iter)));
    }
    cx_push(cg, seq, cx_text(cg, " && "));
    return seq;
}

/* A head that provably cannot latch gets no stamp, so the stamp (and its
 * emitted text) appears only where a head CAN fault. */
static bool
head_cannot_fault(const velo_ast_node_t *e)
{
    return velo_lang_fault_expr_cannot_fault(e, cg_fault_tclass);
}

/* Contract and rationale in codegen_stmt_internal.h. */
cx_node_t *
lower_native_head_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *cond)
{
    if (!return_needs_fault_site(cg, cond) || head_cannot_fault(cond)) {
        return lower_native_expr(cg, mod, cond);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cghead("));
    cx_push(cg, seq, lower_native_expr(cg, mod, cond));
    cx_push(
        cg, seq,
        cx_textf(cg, ", velo__err, %d)", cg_fault_site_index(cg, mod, cond)));
    return seq;
}

/* The `if (*velo__err != VELO_SUCCESS) { velo_cgsite(N); }` line after a head
 * stored into a temp, N the site the fault plan's HEAD row blames; empty
 * where lower_native_head_leave is. Its one caller is that function's
 * defer-body arm, where nothing jumps. */
static cx_node_t *
lower_native_head_site(cg_t *cg, uint16_t mod, const velo_ast_node_t *head)
{
    cx_node_t *seq = cx_seq(cg);
    if (return_needs_fault_site(cg, head) && !head_cannot_fault(head)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "if (*velo__err != VELO_SUCCESS) { velo_cgsite(%d); "
                         "}\n",
                         cg_fault_site_index(cg, mod, head)));
    }
    return seq;
}

/* Contract and rationale in codegen_stmt_internal.h. */
cx_node_t *
lower_native_head_leave(cg_t *cg, uint16_t mod, const velo_ast_node_t *head)
{
    if (cg->in_eu_defer_body != 0 || !return_needs_fault_site(cg, head) ||
        head_cannot_fault(head)) {
        /* A defer body never jumps (lower_native_stmt's rule): it stamps. */
        return lower_native_head_site(cg, mod, head);
    }
    int saved_site = cg->cur_fault_site;
    const velo_ast_node_t *saved_site_node = cg->cur_fault_node;
    cg->cur_fault_site = cg_fault_site_index(cg, mod, head);
    cg->cur_fault_node = head;
    cx_node_t *seq = lower_native_fault_jump(cg, mod);
    cg->cur_fault_site = saved_site;
    cg->cur_fault_node = saved_site_node;
    return seq;
}

/* Contract and rationale in codegen_stmt_internal.h. */
cx_node_t *
lower_native_head_bail(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                       const velo_ast_node_t *head)
{
    cx_node_t *seq = cx_seq(cg);
    if (return_needs_fault_site(cg, head) && !head_cannot_fault(head)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
        /* The bail's own stamp is the cursor's (emit_fault_bail_goto): point
         * it at the HEAD row's site for this one edge — the `timeout` arm
         * is not the cursor's `select` — and restore it after. */
        int saved_site = cg->cur_fault_site;
        const velo_ast_node_t *saved_site_node = cg->cur_fault_node;
        cg->cur_fault_site = cg_fault_site_index(cg, mod, head);
        cg->cur_fault_node = head;
        cx_push(cg, seq, cx_indent(cg));
        emit_fault_bail_goto(cg, seq, task);
        cg->cur_fault_site = saved_site;
        cg->cur_fault_node = saved_site_node;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    return seq;
}

/* Contract and rationale in codegen_stmt_internal.h. */
const char *
cg_latch_conjunct(const cg_t *cg)
{
    return cg->native_has_fallible ? "*velo__err == VELO_SUCCESS && " : "";
}

/* The function-leaving edge a latched error takes: main jumps to terminate,
 * a void helper bare-returns, a valued one returns its zero — a fault must
 * LEAVE, not merely latch, or the statements after it would run natively
 * while the VM's fault kills the task (the flip's backend-divergence
 * Blocker). Caller supplies its own indent. */
cx_node_t *
lower_native_error_bail(cg_t *cg, uint16_t mod)
{
    cx_node_t *seq = cx_seq(cg);
    if (cg->in_gen_step) {
        /* A generator STEP's C function returns a velo_gen_outcome_t — "did
         * it yield?" — not the generator's own return type, so the zero to
         * return here is VELO_GEN_DONE (stream exhausted), exactly as the
         * RETURN arm of lower_native_stmt already emits for a bare `return`
         * in a step. FIRST, because the shape is decided by the C function
         * being emitted rather than by the velo type: without it a
         * `-> yields <ptr>` step emitted `return NULL;` from a bool function
         * — compiling only by C11 6.5.16.1's pointer-to-_Bool conversion and
         * right only by coincidence — and a step whose collected type is a
         * by-value aggregate would not compile at all.
         *
         * A FAULT is not a declared failure: it exits as DONE, and the
         * caller's own latch guard is what carries the fault outward. Only a
         * `fail` / `!` reaches VELO_GEN_FAILED. */
        cx_push(cg, seq, cx_text(cg, "return VELO_GEN_DONE;\n"));
    } else if (cg->in_native_main_task) {
        cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    } else if (cg->in_gen_eager) {
        /* An EAGERLY-COLLECTED
         * generator's own velo_gen_depth_enter() has already succeeded by
         * the time any of ITS statements can bail, so this edge must
         * leave through the SAME single exit every other one does
         * (emit_native_task_one's `velo__gen_leave:` label) rather than
         * returning directly — a bail that skipped it would leak the
         * depth level onto this THREAD-local counter forever (no
         * per-task reset), silently overcounting every later, unrelated
         * generator pull on the same OS thread. The value carried out is
         * this bail's zero, exactly as the plain "else" below computes
         * for a non-generator valued function — only the EXIT differs. */
        cx_push(cg, seq, cx_text(cg, "velo__gen_ret = "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_zero, mod,
                             task_ret_struct(cg, cg->cur_native_task), NULL,
                             task_ret_type(cg->cur_native_task),
                             (int)task_ret_ctype(cg, cg->cur_native_task),
                             NULL));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__gen_leave;\n"));
    } else if (task_ret_ctype(cg, cg->cur_native_task) == CT_VOID) {
        /* A bare return — `return 0;` in a void C function is the ISO C
         * violation the void-helper entry guard already fixed. */
        cx_push(cg, seq, cx_text(cg, "return;\n"));
    } else {
        cx_push(cg, seq, cx_text(cg, "return "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_zero, mod,
                             task_ret_struct(cg, cg->cur_native_task), NULL,
                             task_ret_type(cg->cur_native_task),
                             (int)task_ret_ctype(cg, cg->cur_native_task),
                             NULL));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    return seq;
}

#ifndef NDEBUG
/* The S0 recorder's frame-ending GEN_FREE notes for the edge keyed @p key
 * (a RETURN / FAIL, a `!`). */
static void
cg_exit_rec_gen_frees(const cg_t *cg, const velo_ast_node_t *key)
{
    /* Every lazy level this lowering has open, innermost first: the sync C
     * loops (a lazy pull's instance is a C block local, gone when the edge
     * leaves the block), then the generator step walker's delegation loops
     * (an arena-held inner instance, abandoned to the arena) — the plan's
     * frame-ending GEN_FREE list, noted from this backend's own frames.
     * Notes only: nothing is emitted. */
    for (const struct sync_loop_ctx *p = cg->sync_loop_chain; p != NULL;
         p = p->parent) {
        /* A fallible pull's own `!` (keyed on the loop's iterable) leaves
         * after its loop: the failed instance already ended (the step's
         * failed outcome), and the plan walks that `!` outside the loop. */
        if (p->lazy && p->node->b != key) {
            if (p->gen_closes) {
                VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, key,
                                        VELO_LANG_EXIT_OB_GEN_CLOSE, p->node,
                                        (uint32_t)p->depth);
            }
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, key,
                                    VELO_LANG_EXIT_OB_GEN_FREE, p->node,
                                    (uint32_t)p->depth);
        }
    }
    for (const loop_ctx_t *l = cg->rec_lctx; l != NULL; l = l->parent) {
        if (l->lazy) {
            if (l->gen_closes) {
                VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, key,
                                        VELO_LANG_EXIT_OB_GEN_CLOSE, l->node,
                                        0);
            }
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, key,
                                    VELO_LANG_EXIT_OB_GEN_FREE, l->node, 0);
        }
    }
}
#endif

/* The armed defer bodies at an exit edge, LIFO, innermost down to (but
 * not including) @p down_to — 0 for a task exit, a block/loop mark for a
 * scope exit; errdefer only when @p error_exit.
 *
 * Statements re-lower per edge, and the fault edge (lower_fault_defers)
 * re-lowers every armed body too. That cannot recurse: a statement inside a
 * defer body takes no fault edge (in_eu_defer_body: it SKIPS on a latched
 * fault), so a body never re-lowers the statement emitting it. The ceiling
 * in defer_relower_open turns a regression of that into a DECLINE instead of
 * a runaway emitter. This is the ONE place a defer body's statements are
 * lowered. */
const velo_ast_node_t *
cg_exit_rec_enter(cg_t *cg, const velo_ast_node_t *key)
{
    const velo_ast_node_t *saved = cg->exit_rec_key;
    cg->exit_rec_key = key;
    VELO_LANG_EXIT_REC_BEGIN(VELO_LANG_EXIT_REC_NATIVE, key);
#ifndef NDEBUG
    if (key != NULL &&
        (key->kind == VELO_AST_RETURN || key->kind == VELO_AST_FAIL ||
         key->kind == VELO_AST_TRYPROP)) {
        cg_exit_rec_gen_frees(cg, key);
    }
#endif
    return saved;
}

const velo_ast_node_t *
cg_exit_rec_stmt(cg_t *cg, const velo_ast_node_t *n)
{
    const velo_ast_node_t *cur = cg->exit_rec_key;
    bool escapes = n->kind == VELO_AST_RETURN || n->kind == VELO_AST_FAIL ||
                   n->kind == VELO_AST_BREAK || n->kind == VELO_AST_CONTINUE;
    if (escapes && cur != NULL && cur->kind == n->kind &&
        cur->line == n->line && cur->col == n->col) {
        /* The same statement, re-dispatched: the sync RETURN arm recurses
         * on a stack COPY of its node (`bare` / `eval`
         * shapes), which must stay under the original's key. A copy is
         * never dispatched FIRST; if one were, its key would be unknown to
         * the plan and the S0 cross-check's unplanned-edge test fails. */
        return cur;
    }
    if (!escapes) {
        cg->exit_rec_key = NULL;
        return cur;
    }
    return cg_exit_rec_enter(cg, n);
}

/* Open a defer-body re-lowering at an exit edge — the ceiling and the
 * C-loop-depth floor below; false (after a cg_fail) when it declines. Paired
 * with defer_relower_close; both edge emitters (the mark-based
 * lower_eu_defer_bodies_down_to and the plan-based lower_exit_defers) go
 * through the pair, so the counter stays maintained in one place. */
static bool
defer_relower_open(cg_t *cg, int *saved_depth)
{
    /* A CEILING that cannot fire as the code stands: real nesting only comes
     * from a `break`/`continue` inside a loop inside a defer body (one
     * level), and the fault edge's re-lowering (lower_fault_defers) is never
     * entered from inside a defer body. It is here because the alternative
     * failure is not a decline: an edge that re-lowered the statement
     * emitting it ran the emitter away to an OOM kill, and test_lang_codegen
     * runs the emitter in-process with no cap. 8 is far above legitimate
     * use and far below trouble. */
    if (cg->in_eu_defer_body >= 8) {
        cg_fail(cg, cg->n_eu_defers > 0 ? cg->eu_defers[0] : NULL,
                VELO_CG_UNSUPPORTED,
                "defer bodies nested too deeply while lowering an exit edge");
        return false;
    }
    /* The C-LOOP-DEPTH floor a break/continue
     * found while re-lowering THIS defer body must not reach at or below —
     * mirroring the VM's defer_emit_n_loops (compiler.c's
     * emit_defer_bodies_range), saved/restored around the same loop
     * in_eu_defer_body already brackets, and read by the BREAK/CONTINUE
     * case below. */
    *saved_depth = cg->eu_defer_entry_loop_depth;
    cg->eu_defer_entry_loop_depth =
        cg->sync_loop_chain != NULL ? cg->sync_loop_chain->depth + 1 : 0;
    cg->in_eu_defer_body++;
    return true;
}

static void
defer_relower_close(cg_t *cg, int saved_depth)
{
    cg->eu_defer_entry_loop_depth = saved_depth;
    cg->in_eu_defer_body--;
}

static const velo_ast_node_t *cg_defer_owed(const cg_t *cg, int i);

/* Re-lower ONE armed defer body (@p defer, the DEFER node; an errdefer when
 * @p err) into @p seq, noting it for the S0 recorder. */
static void
lower_one_defer(cg_t *cg, uint16_t mod, cx_node_t *seq,
                const velo_ast_node_t *defer, bool err)
{
    if (defer->kind == VELO_AST_TRANSACTION) {
        /* An armed transaction (lower_shared_txn) runs its ABORT, never its
         * body: a `!` / `fail` out of it, a fault inside it, its cancel-chain
         * landing. */
        VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                                VELO_LANG_EXIT_OB_TXN_ABORT, defer, 0);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_lang_shared_txn_abort();\n"));
        return;
    }
    VELO_LANG_EXIT_REC_NOTE(
        VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
        err ? VELO_LANG_EXIT_OB_ERRDEFER : VELO_LANG_EXIT_OB_DEFER, defer, 0);
    const velo_ast_node_t *body = defer->b;
    /* A defer armed INSIDE another defer's body (a `with <file>` close)
     * runs at its block's end even when a fault inside the outer body is
     * latched: it runs under a clear latch and the fault goes back after,
     * as lower_fault_defers does for the frame's own. Unlatched, it is the
     * plain body and its own fault propagates. A chain-ending copy (a
     * cancel landing, a generator close) ends the chain at a fault instead,
     * as the VM's landing copy does. */
    bool under_fault = cg->in_eu_defer_body > 1 && cg->native_has_fallible &&
                       !cg->in_cancel_landing && !cg->in_gen_close_defer;
    if (under_fault) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(
            cg, seq,
            cx_text(cg, "const velo_error_code_t velo__nsv = *velo__err;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "const char *velo__nmsg = velo_cgmsg_get();\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo__nsv != VELO_SUCCESS) { *velo__err = "
                            "VELO_SUCCESS; }\n"));
    }
    for (size_t j = 0; j < body->items.count && !cg->failed; j++) {
        cx_push(cg, seq, lower_native_stmt(cg, mod, body->items.items[j]));
    }
    if (under_fault) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__nsv != VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_cgfault_drop(velo__err);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    if (velo__nmsg == NULL) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "        velo_cgmsg_reset();\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    }\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    *velo__err = velo__nsv;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
}

cx_node_t *
lower_gen_close_defer(cg_t *cg, uint16_t mod, const velo_ast_node_t *defer,
                      bool err)
{
    cx_node_t *seq = cx_seq(cg);
    int saved_depth = 0;
    if (!defer_relower_open(cg, &saved_depth)) {
        return seq;
    }
    const velo_ast_node_t *rec = cg->exit_rec_key;
    cg->exit_rec_key = NULL;
    bool saved_close = cg->in_gen_close_defer;
    cg->in_gen_close_defer = true;
    lower_one_defer(cg, mod, seq, defer, err);
    cg->in_gen_close_defer = saved_close;
    cg->exit_rec_key = rec;
    defer_relower_close(cg, saved_depth);
    return seq;
}

cx_node_t *
lower_eu_defer_bodies_down_to(cg_t *cg, uint16_t mod, int down_to,
                              bool error_exit)
{
    cx_node_t *seq = cx_seq(cg);
    for (int i = cg->n_eu_defers - 1; i >= down_to && !cg->failed; i--) {
        if (cg->eu_defer_err[i] && !error_exit) {
            continue;
        }
        int saved_depth = 0;
        if (!defer_relower_open(cg, &saved_depth)) {
            return seq;
        }
        lower_one_defer(cg, mod, seq, cg->eu_defers[i], cg->eu_defer_err[i]);
        defer_relower_close(cg, saved_depth);
        cx_push(cg, seq, lower_owed_fault_bail(cg, mod, cg_defer_owed(cg, i)));
    }
    return seq;
}

cx_node_t *
lower_eu_defer_bodies(cg_t *cg, uint16_t mod, bool error_exit)
{
    return lower_eu_defer_bodies_down_to(cg, mod, 0, error_exit);
}

/* The cancel-plan obligation a fault here runs first: what the edge owes
 * (fault_owed_on), else cur_fault_node's armed head (the fault plan's
 * @c armed); -1 for nothing. Only meaningful with a cancel plan. */
static int32_t
cg_fault_head(cg_t *cg)
{
    if (cg->cplan == NULL) {
        return -1;
    }
    if (cg->fault_owed_on) {
        return velo_lang_cancel_plan_ob_of(cg->cplan, cg->fault_owed);
    }
    if (cg->cur_fault_node == NULL) {
        return -1;
    }
    const velo_lang_fault_site_t *site =
        cg_plan_site(cg, cg->cur_native_task, cg->cur_fault_node);
    return site != NULL ? velo_lang_cancel_plan_ob_of(cg->cplan, site->armed)
                        : -1;
}

/* @ref cg_fault_head_set (codegen_stmt_internal.h). */
cx_node_t *
cg_fault_head_set(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->native_has_fallible || cg->failed || !cg_fault_chain_on(cg) ||
        cg->in_eu_defer_body > 0) {
        return seq;
    }
    int32_t h = cg_fault_head(cg);
    if (h >= 0 && cg_fault_note(cg, h)) {
        cx_push(cg, seq, cx_textf(cg, "velo__t->velo__fhead = %d; ", h + 1));
    }
    return seq;
}

/* @ref lower_fault_defers (codegen_stmt_internal.h). */
cx_node_t *
lower_fault_defers(cg_t *cg, uint16_t mod)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->native_has_fallible || cg->failed || cg->in_eu_defer_body > 0) {
        return seq;
    }
    if (cg_fault_chain_on(cg)) {
        /* An async run: terminate runs the chain from here (the cancel
         * chain's landings, entered in fault mode). */
        int32_t h = cg_fault_head(cg);
        if (h >= 0 && cg_fault_note(cg, h)) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "velo__t->velo__fhead = %d;\n", h + 1));
        }
        return seq;
    }
    /* A sync body: every armed defer and errdefer, innermost first — or,
     * at an edge (fault_owed_on), from the one the edge still owes — each
     * under a clear latch, then the original fault back (DEC-99-1/2). */
    int top = cg->n_eu_defers - 1;
    if (cg->fault_owed_on) {
        top = -1;
        for (int i = cg->n_eu_defers - 1; i >= 0; i--) {
            if (cg->eu_defers[i] == cg->fault_owed) {
                top = i;
                break;
            }
        }
        if (top < 0 && cg->fault_owed != NULL) {
            cg_fail(cg, cg->fault_owed, VELO_CG_UNSUPPORTED,
                    "internal: a fault edge owes a defer that is not armed");
            return seq;
        }
    }
    if (top < 0) {
        return seq;
    }
    int saved_depth = 0;
    if (!defer_relower_open(cg, &saved_depth)) {
        return seq;
    }
    const velo_ast_node_t *rec = cg->exit_rec_key;
    cg->exit_rec_key = NULL; /* a fault is no exit edge of the plan */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "const velo_error_code_t velo__fsv = *velo__err;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "const char *velo__fmsg = velo_cgmsg_get();\n"));
    for (int i = top; i >= 0 && !cg->failed; i--) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "*velo__err = VELO_SUCCESS;\n"));
        lower_one_defer(cg, mod, seq, cg->eu_defers[i], cg->eu_defer_err[i]);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_cgfault_drop(velo__err);\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__fmsg == NULL) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    velo_cgmsg_reset();\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "*velo__err = velo__fsv;\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->exit_rec_key = rec;
    defer_relower_close(cg, saved_depth);
    return seq;
}

/**
 * After a defer body at an edge (@p owed: what a fault inside it still owes,
 * exit_plan.h's fault_next — NULL = nothing): `if latched { cleanup; leave }`
 * with the cleanup run from @p owed, so the rest of the edge and the floor
 * run once and the finished part never again. Empty where a fault takes no
 * edge of its own (lower_fault_defers' exemptions, a cancel landing).
 * Callers: lower_one_defer's edge callers in codegen_stmt_exit.c.
 */
static cx_node_t *
lower_owed_fault_bail(cg_t *cg, uint16_t mod, const velo_ast_node_t *owed)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->native_has_fallible || cg->failed || cg->in_eu_defer_body > 0 ||
        cg->in_cancel_landing) {
        return seq;
    }
    const velo_ast_node_t *saved = cg->fault_owed;
    bool saved_on = cg->fault_owed_on;
    cg->fault_owed = owed;
    cg->fault_owed_on = true;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cg->indent++;
    cx_push(cg, seq, lower_fault_defers(cg, mod));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, lower_native_error_bail(cg, mod));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->fault_owed = saved;
    cg->fault_owed_on = saved_on;
    return seq;
}

/* What a fault inside armed defer @p i (an eu_defers index) still owes when
 * it runs at a block's fall-through: its chain predecessor — in an async
 * run with a chain the cancel plan's (a scope join may come next), else the
 * defer armed before it. */
static const velo_ast_node_t *
cg_defer_owed(const cg_t *cg, int i)
{
    if (cg_fault_chain_on(cg)) {
        int32_t at = velo_lang_cancel_plan_ob_of(cg->cplan, cg->eu_defers[i]);
        int32_t prev = at >= 0 ? cg->cplan->obs[at].prev : -1;
        return prev >= 0 ? cg->cplan->obs[prev].node : NULL;
    }
    return i > 0 ? cg->eu_defers[i - 1] : NULL;
}

/* ---- the sync exit edge, read from the exit plan ----
 * Contracts in codegen_plan_internal.h (cg_plan_exit). */

/* The plan of @p decl, built on first read and cached for the emission. */
const velo_lang_exit_plan_t *
cg_plan_of(cg_t *cg, const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < cg->n_xplans; i++) {
        if (cg->xplans[i]->decl == decl) {
            return cg->xplans[i];
        }
    }
    if (cg->n_xplans == cg->xplans_cap) {
        size_t nc = cg->xplans_cap == 0 ? 8 : cg->xplans_cap * 2;
        velo_lang_exit_plan_t **na = (velo_lang_exit_plan_t **)realloc(
            (void *)cg->xplans, nc * sizeof *na);
        if (na == NULL) {
            cg_fail(cg, decl, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory building the exit plan");
            return NULL;
        }
        cg->xplans = na;
        cg->xplans_cap = nc;
    }
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc = velo_lang_exit_plan_create(cg->prog, decl, &plan);
    if (rc != VELO_SUCCESS) {
        cg_fail(cg, decl, rc, "internal: the exit plan could not be built");
        return NULL;
    }
    cg->xplans[cg->n_xplans++] = plan;
    return plan;
}

const velo_lang_exit_t *
cg_plan_exit(cg_t *cg, const velo_ast_node_t *esc)
{
    if (cg->failed) {
        return NULL;
    }
    const velo_ast_node_t *decl = cg->cur_native_task;
    const velo_lang_exit_plan_t *plan =
        decl != NULL ? cg_plan_of(cg, decl) : NULL;
    if (plan == NULL && cg->failed) {
        return NULL;
    }
    const velo_lang_exit_t *x = velo_lang_exit_plan_find(plan, esc);
    const velo_ast_node_t *open = cg->exit_rec_key;
    if (x == NULL && open != NULL && open != esc && open->kind == esc->kind &&
        open->line == esc->line && open->col == esc->col) {
        /* A stack COPY of the open escape (the RETURN arm's
         * `bare` / `eval` shapes) is its original's edge. */
        x = velo_lang_exit_plan_find(plan, open);
    }
    if (x == NULL) {
        cg_fail(cg, esc, VELO_CG_UNSUPPORTED,
                "internal: the exit plan has no entry for this escape");
    }
    return x;
}

const velo_lang_exit_t *
cg_gate_plan_exit(const cg_t *cg, const velo_ast_node_t *esc)
{
    if (cg->failed || esc == NULL) {
        return NULL;
    }
    const velo_ast_node_t *decl = cg_decline_scope_decl();
    if (decl == NULL) {
        decl = cg->cur_native_task;
    }
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return NULL;
    }
    /* The cache is the emitter's (cg_plan_of): a gate holds a const cg_t,
     * and building a plan on first read is the one mutation it makes — the
     * same plan the emitter reads later, built once. */
    const velo_lang_exit_plan_t *plan = cg_plan_of((cg_t *)cg, decl);
    return velo_lang_exit_plan_find(plan, esc);
}

const velo_lang_exit_ob_t *
cg_exit_obs(const cg_t *cg, const velo_lang_exit_t *x, uint32_t *n)
{
    const velo_lang_exit_plan_t *p = plan_holding(cg, x);
    *n = p != NULL ? x->count : 0;
    return p != NULL ? &p->obs[x->first] : NULL;
}

bool
cg_exit_owes_join(const cg_t *cg, const velo_lang_exit_t *x)
{
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    for (uint32_t k = 0; k < n; k++) {
        if (obs[k].kind == VELO_LANG_EXIT_OB_JOIN) {
            return true;
        }
    }
    return false;
}

/* Do @p x's obligations [@p from, @p to) hold a defer body (or a
 * transaction's abort)? */
static bool
cg_exit_range_owes_defers(const cg_t *cg, const velo_lang_exit_t *x,
                          uint32_t from, uint32_t to)
{
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    for (uint32_t k = from; k < to && k < n; k++) {
        if (obs[k].kind == VELO_LANG_EXIT_OB_DEFER ||
            obs[k].kind == VELO_LANG_EXIT_OB_ERRDEFER ||
            obs[k].kind == VELO_LANG_EXIT_OB_TXN_ABORT) {
            return true;
        }
    }
    return false;
}

cx_node_t *
lower_exit_defers_range(cg_t *cg, uint16_t mod, const velo_lang_exit_t *x,
                        uint32_t from, uint32_t to)
{
    cx_node_t *seq = cx_seq(cg);
    if (x == NULL || cg->failed ||
        !cg_exit_range_owes_defers(cg, x, from, to)) {
        return seq;
    }
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    for (uint32_t k = from; k < to && k < n && !cg->failed; k++) {
        const velo_lang_exit_ob_t *ob = &obs[k];
        int saved_depth = 0;
        switch (ob->kind) {
        case VELO_LANG_EXIT_OB_DEFER:
        case VELO_LANG_EXIT_OB_ERRDEFER:
            if (k > 0 && (obs[k - 1].kind == VELO_LANG_EXIT_OB_GEN_CLOSE ||
                          obs[k - 1].kind == VELO_LANG_EXIT_OB_GEN_FREE)) {
                /* A close-time defer before this one may have faulted. */
                cx_push(cg, seq,
                        lower_owed_fault_bail(cg, mod, obs[k - 1].fault_next));
            }
            if (!defer_relower_open(cg, &saved_depth)) {
                return seq;
            }
            lower_one_defer(cg, mod, seq, ob->node,
                            ob->kind == VELO_LANG_EXIT_OB_ERRDEFER);
            defer_relower_close(cg, saved_depth);
            cx_push(cg, seq, lower_owed_fault_bail(cg, mod, ob->fault_next));
            break;
        case VELO_LANG_EXIT_OB_JOIN:
            cg_fail(cg, x->node, VELO_CG_UNSUPPORTED,
                    "internal: a defer run of an exit edge holds a Domain "
                    "join (emit_async_exit_edge splits an async edge at its "
                    "joins; a sync edge owes none)");
            break;
        case VELO_LANG_EXIT_OB_TXN_ABORT:
            /* Always the edge's first: the body holds no defer, and an abort
             * cannot fault, so no owed bail follows it. */
            lower_one_defer(cg, mod, seq, ob->node, /*err=*/true);
            break;
        case VELO_LANG_EXIT_OB_TXN_COMMIT:
            /* A fall-through's (lower_shared_txn), never an escape's. */
            cg_fail(cg, x->node, VELO_CG_UNSUPPORTED,
                    "internal: an escape the exit plan says commits");
            break;
        case VELO_LANG_EXIT_OB_GEN_CLOSE:
        case VELO_LANG_EXIT_OB_GEN_FREE:
        case VELO_LANG_EXIT_OB_REWIND:
        case VELO_LANG_EXIT_OB_KIND_COUNT:
            break; /* loop-structural: lower_sync_edge_rewinds / S4 */
        }
    }
    return seq;
}

/* @ref cg_sync_edge_join_belt (codegen_stmt_internal.h). */
void
cg_sync_edge_join_belt(cg_t *cg, const velo_lang_exit_t *x)
{
    if (x != NULL && !cg->failed && cg_exit_owes_join(cg, x)) {
        cg_fail(cg, x->node, VELO_CG_UNSUPPORTED,
                "internal: a sync-lowered return / fail / `!` owes a Domain "
                "join (gate/emitter drift: the walker's arm emits it)");
    }
}

cx_node_t *
lower_exit_defers(cg_t *cg, uint16_t mod, const velo_lang_exit_t *x)
{
    return lower_exit_defers_range(cg, mod, x, 0, x != NULL ? x->count : 0);
}

/* The fault plan of @p decl, built on first read and cached
 * for the emission beside the exit plans. */
static const velo_lang_fault_plan_t *
cg_fault_plan_of(cg_t *cg, const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < cg->n_fplans; i++) {
        if (cg->fplans[i]->decl == decl) {
            return cg->fplans[i];
        }
    }
    if (cg->n_fplans == cg->fplans_cap) {
        size_t nc = cg->fplans_cap == 0 ? 8 : cg->fplans_cap * 2;
        velo_lang_fault_plan_t **na = (velo_lang_fault_plan_t **)realloc(
            (void *)cg->fplans, nc * sizeof *na);
        if (na == NULL) {
            cg_fail(cg, decl, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory building the fault plan");
            return NULL;
        }
        cg->fplans = na;
        cg->fplans_cap = nc;
    }
    velo_lang_fault_plan_t *plan = NULL;
    velo_error_code_t rc = velo_lang_fault_plan_create(cg->prog, decl, &plan);
    if (rc != VELO_SUCCESS) {
        cg_fail(cg, decl, rc, "internal: the fault plan could not be built");
        return NULL;
    }
    cg->fplans[cg->n_fplans++] = plan;
    return plan;
}

const velo_lang_fault_site_t *
cg_plan_site(cg_t *cg, const velo_ast_node_t *decl, const velo_ast_node_t *n)
{
    if (cg->failed) {
        return NULL;
    }
    /* ASSERT FIRST, THEN cg_fail (the park-count check's order): a site
     * asked for with no cur_native_task is loud in Debug. */
    bool in_body = decl != NULL;
    assert(in_body);
    if (!in_body) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a fault site outside any task body");
        return NULL;
    }
    const velo_lang_fault_plan_t *plan = cg_fault_plan_of(cg, decl);
    return velo_lang_fault_plan_find(plan, n);
}

bool
cg_fault_plan_frameless(cg_t *cg, const velo_ast_node_t *decl)
{
    const velo_lang_fault_plan_t *plan =
        decl != NULL && !cg->failed ? cg_fault_plan_of(cg, decl) : NULL;
    return plan != NULL && plan->frameless;
}

void
cg_exit_plans_fini(cg_t *cg)
{
    velo_lang_recursion_plan_destroy(cg->recursion);
    cg->recursion = NULL;
    for (size_t i = 0; i < cg->n_fplans; i++) {
        velo_lang_fault_plan_destroy(cg->fplans[i]);
    }
    free((void *)cg->fplans);
    cg->fplans = NULL;
    cg->n_fplans = 0;
    cg->fplans_cap = 0;
    for (size_t i = 0; i < cg->n_xplans; i++) {
        velo_lang_exit_plan_destroy(cg->xplans[i]);
    }
    free((void *)cg->xplans);
    cg->xplans = NULL;
    cg->n_xplans = 0;
    cg->xplans_cap = 0;
}

/* The value of a `return <val>` from a task whose return ctype is CT_ERRUNION.
 *
 * TWO ARMS, and which one applies is decided HERE ONCE for all four return
 * sites (see the header):
 *
 * - `<val>` is an OK value ⇒ wrap it:
 *   `( velo_cgeu_X ){ .velo__is_err = 0, .velo__ok = <val> }`.
 * - `<val>` is ITSELF the union (`return inner(n)` where inner is `-> T ! E`,
 *   or a local inferred from such a call) ⇒ PASS IT THROUGH. Wrapping it was
 *   the pre-existing miscompile: the ok member is `T`, so initialising it from
 *   a `velo_cgeu_*` is "incompatible types" and the emitted C did not compile,
 *   while the VM ran the program fine — a checker-accepts / VM-runs /
 *   backend-rejects divergence.
 *
 * `ctype_of(val) == CT_ERRUNION` is a SUFFICIENT test for the second arm: a
 * union may not nest (`(int ! A) ! B` is a parse error) and may not be spelled
 * in any of the positions that could carry a FOREIGN one into a return — a
 * parameter, a struct field, a local annotation, a container type argument, a
 * `type` alias — and the checker requires the returned union to be the task's
 * EXACTLY: a wider error set (`int ! A` into `int ! A | B`) and a differing ok
 * half are both refused (`assignable`'s TY_ERRUNION arm demands the same error
 * decl AND an invariant ok half, so no protocol/sum/float widening slips
 * through either). So a CT_ERRUNION value in this position can only be @p ut
 * itself. All of it MEASURED. One fence sits OUTSIDE the type system proper:
 * `assignable`'s TY_FUNC arm had a covariant return (now invariant, which
 * closes this on its own), so a function type with a fallible return would
 * accept a plain task value and `return f(n)` through such a local would be
 * checker-legal — it cannot reach this helper because the grammar cannot spell
 * `(int) -> int ! A` (a parse error) and a fallible task read as a value is
 * refused by fn_type_native (its recorded signature carries the union, a
 * non-native position). A future widening of either must re-examine this arm.
 *
 * The ONE position where a `!` is accepted rather than refused is a
 * generator's `-> yields T ! E`, which records `List[T] ! E`. Such a
 * generator LOWERS, and the reason it never reaches this helper is total: a
 * generator's `return` is EXHAUSTION, which carries no value at all, so a
 * generator never reaches this helper. Its exhaustion value has its own
 * emitter (cg_gen_acc_value), which is where the ok-wrap of the collected
 * list lives.
 *
 * Semantics of the passthrough arm, matching the VM: this is a NORMAL return
 * that happens to carry a union, NOT a `!` propagation — the block's plain
 * `defer`s run, its `errdefer`s do not, even when the union carries an error.
 * `return inner(n) !` is the spelling that takes the error exit. */
cx_node_t *
lower_eu_return_value(cg_t *cg, uint16_t mod, const struct velo_lang_type *ut,
                      const velo_ast_node_t *val)
{
    if (val != NULL && ctype_of(val) == CT_ERRUNION) {
        return lower_native_expr_to(cg, mod, val, CT_ERRUNION);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, ut,
                         CT_ERRUNION, NULL));
    if (eu_ok_is_none(ut)) {
        /* `return None` (or a bare `return`, @p val NULL) from a
         * `None ! E` task — no ok value; the unit member stays zero. The
         * RETURN gate admits no other value here (a None-typed call would
         * have to RUN first), so anything else is a gate/emitter split. */
        if (val != NULL && val->kind != VELO_AST_NONE) {
            cg_fail(cg, val, VELO_CG_UNSUPPORTED,
                    "internal: a `None ! E` return value that is not the "
                    "None literal reached the emitter");
        }
        cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 0 }"));
        return seq;
    }
    if (val == NULL) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "internal: a value-less return from a fallible task whose ok "
                "half is not None");
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 0, .velo__ok = "));
    const struct velo_lang_type *ok = tsubst_resolve(ut->elem);
    cx_push(cg, seq,
            lower_native_expr_to_t(cg, mod, val, ctype_of_type(ok), ok));
    cx_push(cg, seq, cx_text(cg, " }"));
    return seq;
}

/* @ref lower_eu_value (codegen_stmt_internal.h). */
cx_node_t *
lower_eu_value(cg_t *cg, uint16_t mod, const struct velo_lang_type *ut,
               const velo_ast_node_t *val)
{
    switch (cg_eu_value_role(ut, val)) {
    case CG_EU_OK:
        if (eu_ok_is_none(ut) && val->kind != VELO_AST_NONE) {
            /* a None-typed call: run it, then the ok record */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "("));
            cx_push(cg, seq, lower_native_expr(cg, mod, val));
            cx_push(cg, seq, cx_text(cg, ", ("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, ut,
                                 CT_ERRUNION, NULL));
            cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 0 })"));
            return seq;
        }
        return lower_eu_return_value(cg, mod, ut, val);
    case CG_EU_UNION:
        return lower_eu_return_value(cg, mod, ut, val);
    case CG_EU_ERROR: {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, ut,
                             CT_ERRUNION, NULL));
        cx_push(cg, seq,
                cx_textf(cg,
                         "){ .velo__is_err = 1, .velo__err = "
                         "(velo_cgproto){%d, (void *)",
                         struct_index(cg, expr_struct(val))));
        cx_push(cg, seq, lower_native_expr(cg, mod, val));
        cx_push(cg, seq, cx_text(cg, "} }"));
        return seq;
    }
    case CG_EU_NONE:
    default:
        cg_fail(cg, val, VELO_CG_UNSUPPORTED,
                "internal: a value the gate did not admit reached a stored "
                "error union");
        return cx_text(cg, "");
    }
}

/* does the value of a `return <val>` / `fail <val>` need its own
 * fault SITE recorded? Those two statements are exempt from the statement
 * fault EDGE (lower_native_stmt's `guard`): they carry the result and are
 * already leaving, so nothing jumps after them — and so nothing recorded
 * WHERE a fault in their expression happened either. The CALLER's own edge
 * would latch the caller's statement, and a sync-call-to-async callee's
 * failed future would carry no site for the adopt to read. The VM names the
 * callee's `return`/`fail`, which is the spec.
 *
 * True in a program that threads the latch, for a statement with a
 * position, unless the value is a plain name or a literal — which cannot
 * latch anything by itself, so those keep their one-line form. Anything else
 * (a call, an index, arithmetic, a construction) qualifies: the check is
 * TOTAL rather than census-driven, the same posture as the statement fault
 * edge itself (node_has_fallible's list misses, e.g., an allocation that
 * runs out).
 *
 * ONE PREDICATE for the two sites that must agree: the plain sync RETURN arm
 * (which routes the value through a temp exactly when this holds) and
 * lower_return_fault_site (which emits the check exactly when this holds). */
bool
return_needs_fault_site(const cg_t *cg, const velo_ast_node_t *val)
{
    if (!cg->native_has_fallible || cg->cur_fault_site <= 0 || val == NULL) {
        return false;
    }
    switch (val->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
        return false;
    default:
        return true;
    }
}

/* `if (*velo__err != VELO_SUCCESS) { velo_cgsite(N); }` for the
 * current statement — emitted AFTER a `return`/`fail` value has been
 * evaluated into somewhere (a temp, the result slot), on the fault path only,
 * when return_needs_fault_site says so (empty otherwise). velo_cgsite is
 * first-wins, so a fault that a nested call already positioned inside its own
 * callee keeps the callee's site — the innermost faulting statement wins, as
 * on the VM.
 *
 * Callers: every valued arm of lower_native_stmt_body's RETURN case, and
 * lower_fail_value_open — which serves all three FAIL emitters: the sync arm
 * (including its generator step and eager-collect sub-arms) and
 * emit_async_branch's Domain-escape FAIL, where the check is redundant with
 * the exit join's bail but harmless (first-wins, the same site) — and the
 * Domain-escape RETURN arm in emit_async_branch. That arm cannot rely on the
 * block's exit join's bail (emit_fault_bail_goto) to record cur_fault_site,
 * since the block's defers run BEFORE that join, and a defer
 * body stamps its own statements' sites on a latched fault, so the return
 * must stamp first (pinned: native_defer_fault_position_domain_escape_return).
 */
cx_node_t *
lower_return_fault_site(cg_t *cg, uint16_t mod, const velo_ast_node_t *val)
{
    cx_node_t *seq = cx_seq(cg);
    if (!return_needs_fault_site(cg, val)) {
        return seq;
    }
    /* A FAULTED value with something armed leaves through the fault edge
     * (§10): every armed defer and errdefer, not the escape's own set. */
    cg->indent++;
    cx_node_t *fd = lower_fault_defers(cg, mod);
    cg->indent--;
    if (fd->nkids > 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "    velo_cgsite(%d);\n", cg->cur_fault_site));
        cx_push(cg, seq, fd);
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_native_error_bail(cg, mod));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "if (*velo__err != VELO_SUCCESS) { velo_cgsite(%d); }\n",
                     cg->cur_fault_site));
    return seq;
}

/* A `fail`'s error value, in the two pieces its three callers share.
 *
 * THE CALLERS DIFFER ONLY IN WHERE THE BLOCK CLOSES, which is why this is two
 * functions and not one: a SYNC fallible fn returns the union (block closes
 * after the return), the main-task arm stores it and jumps (same), and
 * emit_async_branch's Domain-escape arm must CLOSE the block first and then
 * interleave the block's defers and drain-joins before its jump. What is
 * identical across all three is the hoist and the literal — and those carry the
 * rules that outlive any one arm: the error expression is
 * evaluated BEFORE any defer body can mutate what it reads) and the cgproto
 * {index, obj} representation the sum machinery dispatches on.
 *
 * ONE COPY of each because nothing can catch a drift between two emitters on
 * one axis, and the union representation is exactly the sort of thing that
 * moves.
 *
 * _open emits `{` + the hoist and LEAVES cg->indent incremented; the caller
 * emits the tail and the closing brace. */
cx_node_t *
lower_fail_value_open(cg_t *cg, uint16_t mod, const velo_ast_node_t *err)
{
    const velo_ast_node_t *esd = expr_struct(err);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname,
                         esd != NULL ? esd->mod_id : 0, esd, NULL,
                         err != NULL ? err->rtype : NULL, 0, NULL));
    cx_push(cg, seq, cx_text(cg, " *velo__dfail = "));
    cx_push(cg, seq, lower_native_expr(cg, mod, err));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, lower_return_fault_site(cg, mod, err));
    return seq;
}

/* The `fail`'s ERROR half alone — `(velo_cgproto){idx, velo__dfail}`, the
 * inner half of lower_fail_union_expr's literal. A fallible generator's STEP
 * hands exactly this out through its error out-parameter (it has no union to
 * return), so the two spellings of that cgproto stay one. Valid only inside a
 * block opened by lower_fail_value_open, which declares velo__dfail. */
cx_node_t *
lower_fail_proto_expr(cg_t *cg, const velo_ast_node_t *err)
{
    return cx_textf(cg, "(velo_cgproto){%d, velo__dfail}",
                    struct_index(cg, expr_struct(err)));
}

/* The error-union literal itself: `(<union>){ .velo__is_err = 1, .velo__err =
 * (velo_cgproto){idx, velo__dfail} }`. Valid only inside a block opened by
 * lower_fail_value_open, which is what declares velo__dfail. */
cx_node_t *
lower_fail_union_expr(cg_t *cg, uint16_t mod, const velo_ast_node_t *err)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                         task_ret_type(cg->cur_native_task), CT_ERRUNION,
                         NULL));
    cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 1, .velo__err = "));
    cx_push(cg, seq, lower_fail_proto_expr(cg, err));
    cx_push(cg, seq, cx_text(cg, " }"));
    return seq;
}

/* The FAILED exit of a FALLIBLE generator's step function: hand the error's
 * {tag, obj} cgproto out through the step's error out-parameter and return
 * the third outcome. @p proto is the cgproto EXPRESSION, already lowered by
 * the caller (a `fail`'s freshly minted `(velo_cgproto){idx, velo__dfail}`,
 * a propagated `velo__eu<k>.velo__err`, or an inner step's own out-param).
 *
 * THE ONE SPELLING of that exit, and its THREE callers are the whole list:
 * the `fail` arm of lower_native_stmt; lower_eu_propagate_proto, which serves
 * BOTH the TRYPROP preamble and the fallible lazy pull site's propagate path
 * (lower_native_for); and emit_gen_branch's delegation failed edge
 * (codegen_async_gen.c). It exists because each of those otherwise emits
 * `return <the union>;`, which is the collect fn's C return type and not the
 * step's: getting it wrong does not compile (measured — that was the
 * fence-lift's first diagnostic), but three inline copies of the right thing
 * would still be three chances to drift on WHICH out-parameter carries the
 * error. Caller supplies its own indent context. */
cx_node_t *
lower_gen_step_failed(cg_t *cg, cx_node_t *proto)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "*velo__gerr = "));
    cx_push(cg, seq, proto);
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "return VELO_GEN_FAILED;\n"));
    return seq;
}

/* The exhaustion VALUE of a generator's eager COLLECTING form: the collected
 * `velo__gen_acc`, wrapped into the ok half of the declared union when the
 * generator is FALLIBLE. `-> yields T ! E` records `List[T] ! E`, so that
 * form's C return type is the UNION and a bare `velo__gen_acc` does not
 * compile there.
 *
 * FOUR SITES, all exhaustion edges of the same one collecting body, and they
 * must agree or a fallible generator's eager use is wrong on one path and
 * right on the others: the bare `return` of a SYNC collect fn and of a
 * SPAWNED one (both in lower_native_stmt's RETURN arm), and the fall-off-end
 * tail of each (emit_native_task_one here, emit_native_async_run in
 * codegen_async.c). Reaching for task_ret_type at each was the shape that
 * left the spawned arm behind in slice 1's three-readers lesson. The two
 * SPAWNED arms are PROPHYLACTIC today, not pinnable: `main` may not return
 * `List[T] ! E` (the entry-task return whitelist) and a spawned fallible
 * generator is refused by this slice's own spawn-site decline — so no
 * program reaches them yet, and a reader should not hunt for their pin. */
cx_node_t *
cg_gen_acc_value(cg_t *cg, uint16_t mod, const velo_ast_node_t *gen)
{
    if (!cg_gen_is_fallible(gen)) {
        return cx_text(cg, "velo__gen_acc");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                         task_ret_type(gen), CT_ERRUNION, NULL));
    cx_push(cg, seq,
            cx_text(cg, "){ .velo__is_err = 0, .velo__ok = velo__gen_acc }"));
    return seq;
}

/* The HOIST half of the TRYPROP lowering: evaluate the
 * operand union into velo__eu<k> and OPEN the error arm (indent++ — the
 * caller's propagation lines nest inside, and the caller closes). Split from
 * the propagation so the Domain escape edge can interleave its error-exit
 * defers and drain-joins between the hoist and the jump; the sync preamble
 * below recomposes the two back to back, so the split changes no sync
 * emission. */
cx_node_t *
lower_eu_tryprop_hoist(cg_t *cg, uint16_t mod, const velo_ast_node_t *prop,
                       unsigned *out_k)
{
    unsigned k = cg->match_seq++;
    *out_k = k;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                         prop->a->rtype, CT_ERRUNION, NULL));
    cx_push(cg, seq, cx_textf(cg, "velo__eu%u = ", k));
    cx_push(cg, seq, lower_native_expr(cg, mod, prop->a));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "if (velo__eu%u.velo__is_err) {\n", k));
    cg->indent++;
    return seq;
}

/* The RE-WRAP STORE from a bare {tag, obj} ERROR: @p proto re-wrapped in the
 * ENCLOSING declaration's union (the cgproto tag is global, so a superset
 * re-wrap is a plain copy), stored into velo__result (a task emission — the
 * sync-fn `return` would not compile against the run_fn's status return type),
 * returned (a sync fn), or handed out through the step's error out-parameter
 * (a FALLIBLE generator's step function, which has no union to return).
 *
 * The THREE enclosing shapes in one place, so no propagate edge can serve two
 * of them and miss the third. @p proto is consumed once. */
cx_node_t *
lower_eu_propagate_proto(cg_t *cg, uint16_t mod, cx_node_t *proto)
{
    if (cg->in_gen_step_fallible) {
        return lower_gen_step_failed(cg, proto);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    /* An EAGERLY collected generator's `!` leaves through the one exit
     * (velo__gen_leave) every other edge of that body takes -- the `fail`
     * arm, lower_native_error_bail, the bare `return` -- because that label
     * runs velo_gen_depth_leave(): a direct return here leaked one level of
     * the THREAD-local depth counter per failing collect, so after 200 of
     * them an unrelated collect faulted natively while the VM ran on
     * (the depth-leak class). It is also where --trace-gen
     * writes the collect's `fail` and `free` (which first routed
     * this edge here, under the flag only). */
    bool gen_leave = cg->in_gen_eager && !cg->in_native_main_task;
    if (cg->in_native_main_task) {
        cx_push(cg, seq, cx_text(cg, "velo__t->velo__result = ("));
    } else if (gen_leave) {
        cx_push(cg, seq, cx_text(cg, "velo__gen_ret = ("));
    } else {
        cx_push(cg, seq, cx_text(cg, "return ("));
    }
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                         task_ret_type(cg->cur_native_task), CT_ERRUNION,
                         NULL));
    cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 1, .velo__err = "));
    cx_push(cg, seq, proto);
    cx_push(cg, seq, cx_text(cg, " };\n"));
    if (gen_leave) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__gen_leave;\n"));
    }
    return seq;
}

/* The RE-WRAP STORE after a TRYPROP hoist: the hoisted union's error half
 * through the shared propagate edge. ONE spelling for the sync preamble and
 * the Domain escape edge, so the two cannot drift. */
cx_node_t *
lower_eu_rewrap_store(cg_t *cg, uint16_t mod, unsigned k)
{
    return lower_eu_propagate_proto(cg, mod,
                                    cx_textf(cg, "velo__eu%u.velo__err", k));
}

/* The NAMED twin of lower_eu_rewrap_store, for a union that already lives in
 * a real (persisted) variable rather than a freshly-hoisted `velo__eu<k>` —
 * the sync-call-to-async TRYPROP root's hidden union temp,
 * which straddles a park and so cannot be the hoist's plain stack var. Same
 * propagate edge, so an admitted async TRYPROP root cannot drift from a
 * sync one on how the error half leaves. */
cx_node_t *
lower_eu_rewrap_store_named(cg_t *cg, uint16_t mod, const char *nm, uint32_t nl)
{
    return lower_eu_propagate_proto(
        cg, mod, cx_textf(cg, "%.*s.velo__err", (int)nl, nm));
}

/* The OK-half binding after a TRYPROP hoist: `<target> = <ok_val>;` for a LET
 * (@p st text-named) or plain-ASSIGN (@p st->a IDENT) root; a bare root binds
 * nothing and callers emit nothing (@p ok_val then unused — freed with the
 * arena, never written). @p ok_val is consumed at most once. ONE spelling for
 * every caller that binds a TRYPROP's ok half — the sync arms, the Domain
 * escape edge and the async sync-call-to-async
 * root — so none of them can drift on how the value lands. */
static cx_node_t *
lower_eu_ok_bind(cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                 cx_node_t *ok_val)
{
    cx_node_t *seq = cx_seq(cg);
    const char *name = NULL;
    uint32_t len = 0;
    if (st->kind == VELO_AST_LET) {
        name = st->text;
        len = st->text_len;
    } else if (st->kind == VELO_AST_ASSIGN && st->a != NULL &&
               st->a->kind == VELO_AST_IDENT) {
        name = st->a->text;
        len = st->a->text_len;
    } else {
        return seq; /* a bare `f() !` root: the ok value is discarded */
    }
    /* Bound at binding_ctype's identity, as every other LET / ASSIGN arm and
     * the gate's rebind probe are (the ASSIGN arm bound at the
     * ok value's own type, so `mut w: Shape = ...` then `w = mkc() !` got a
     * separate Circle variable the later `show(w)` could not take). A struct
     * ok half into a sum / protocol binding gains its tag here, the wrap
     * lower_native_expr_to gives any other value. */
    const velo_ast_node_t *bsd = NULL;
    const struct velo_lang_type *blt = NULL;
    cg_ctype_t bct = binding_ctype(cg, st, &bsd, &blt);
    cg_alloc_t *ba = cg_alloc_bind(cg, name, len, bct, bsd, blt);
    const velo_ast_node_t *okd = st->b != NULL && ctype_of(st->b) == CT_STRUCT
                                     ? expr_struct(st->b)
                                     : NULL;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cg_alloc_spelling(cg, ba, name, len));
    cx_push(cg, seq, cx_text(cg, " = "));
    if (ct_is_cgproto(bct) && okd != NULL) {
        cx_push(cg, seq,
                cx_textf(cg, "(velo_cgproto){%d, ", struct_index(cg, okd)));
        cx_push(cg, seq, ok_val);
        cx_push(cg, seq, cx_text(cg, "}"));
    } else {
        cx_push(cg, seq, lower_eu_ok_into(cg, mod, st->b, bct, blt, ok_val));
    }
    cx_push(cg, seq, cx_text(cg, ";\n"));
    return seq;
}

/* @ref lower_eu_ok_into (codegen_stmt_internal.h). */
cx_node_t *
lower_eu_ok_into(cg_t *cg, uint16_t mod, const velo_ast_node_t *src,
                 cg_ctype_t slot, const struct velo_lang_type *slot_t,
                 cx_node_t *ok_val)
{
    if (src == NULL) {
        return ok_val;
    }
    const struct velo_lang_type *st_t = tsubst_resolve(slot_t);
    if (src->rtype != NULL && src->rtype->kind == VELO_LT_NONE &&
        st_t != NULL && st_t->kind != VELO_LT_NONE) {
        /* a None ok half into a slot the checker let hold None: spelled as
         * a `None` literal there is (an absent record, a None tag, NULL);
         * @p ok_val, a read of the hoisted result, has nothing to run */
        static const velo_ast_node_t none_lit = {.kind = VELO_AST_NONE};
        return lower_native_expr_to_t(cg, mod, &none_lit, slot, slot_t);
    }
    if (src->widen_float && ctype_of(src) == CT_INT) {
        /* cast as lower_native_expr casts any widened int (MSVC's C4244) */
        cx_node_t *w = cx_seq(cg);
        cx_push(cg, w, cx_text(cg, "(double)("));
        cx_push(cg, w, ok_val);
        cx_push(cg, w, cx_text(cg, ")"));
        ok_val = w;
    }
    if (slot != CT_OPTIONAL || ctype_of(src) == CT_OPTIONAL ||
        src->rtype == NULL || src->rtype->kind == VELO_LT_NONE) {
        return ok_val;
    }
    /* a T into a `T | None` slot: the wrap lower_optional_wrap gives any
     * other value */
    char tok[160];
    if (!cg_opt_payload_token(cg, src, tok, sizeof tok)) {
        cg_fail(cg, src, VELO_CG_UNSUPPORTED,
                "an optional's payload could not be named natively");
        return ok_val;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "(velo_cgopt_%s){true, ", tok));
    cx_push(cg, seq, ok_val);
    cx_push(cg, seq, cx_text(cg, "}"));
    return seq;
}

cx_node_t *
lower_eu_tryprop_ok_bind(cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                         unsigned k)
{
    return lower_eu_ok_bind(cg, mod, st,
                            cx_textf(cg, "velo__eu%u.velo__ok", k));
}

/* The NAMED twin of lower_eu_tryprop_ok_bind, for the same reason
 * lower_eu_rewrap_store_named exists: the sync-call-to-async TRYPROP root's
 * union already lives in a persisted variable, not a freshly-hoisted
 * `velo__eu<k>`. */
cx_node_t *
lower_eu_ok_bind_named(cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                       const char *nm, uint32_t nl)
{
    return lower_eu_ok_bind(cg, mod, st,
                            cx_textf(cg, "%.*s.velo__ok", (int)nl, nm));
}

/* The TRYPROP-root preamble: hoist, then propagate — the error-exit defers,
 * the re-wrapped store/return, the jump. The value expression afterwards is
 * `velo__eu<k>.velo__ok`. The Domain escape edge does NOT use this whole:
 * it composes hoist + its own interleaved defers/joins + the shared re-wrap
 * (emit_async_branch's TRYPROP arm). */
cx_node_t *
lower_eu_tryprop_preamble(cg_t *cg, uint16_t mod, const velo_ast_node_t *prop,
                          unsigned *out_k)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, lower_eu_tryprop_hoist(cg, mod, prop, out_k));
    /* --trace-gen: the lazy levels this edge leaves end after the error is
     * taken and before the chain (the VM's emit_propagate_gen_frees). */
    cx_push(cg, seq, cg_gen_frame_levels_end(cg, prop));
    const velo_ast_node_t *rec = cg_exit_rec_enter(cg, prop);
    cg_sync_edge_join_belt(cg, cg_plan_exit(cg, prop));
    cx_push(cg, seq, lower_exit_defers(cg, mod, cg_plan_exit(cg, prop)));
    cg->exit_rec_key = rec;
    cx_push(cg, seq, lower_eu_rewrap_store(cg, mod, *out_k));
    if (cg->in_native_main_task) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}
