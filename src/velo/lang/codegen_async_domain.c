/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's async CANCEL and DOMAIN-EXIT emitters (split from
 * codegen_async.c; the family's overview is codegen_async.c's header, the
 * cross-file seam codegen_async_internal.h): the native cancel
 * chain (the per-state cancel record, the landing chain terminate jumps into,
 * the join reservations) and the `with Domain()` machinery around it -- the
 * scope-deadline park, the drain-join, the escape-edge exit joins and the
 * Domain block emitter. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf (label suffixes) */
#include <stdlib.h> /* calloc/realloc/free (the cancel-chain tables) */
#include <string.h>

#include "velo/lang/ast.h"         /* velo_ast_with_session */
#include "velo/lang/cancel_plan.h" /* the cancel chain */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/exit_plan.h" /* the S0 recorder notes */
#include "velo/lang/faultmsg.h"  /* fault rows baked into emitted literals */
#include "velo/lang/gen_plan.h"  /* the RESUME STATES row */
#include "velo/lang/waits.h"     /* the hidden-spawn census */

/* =================== The native cancel chain ========= */
/*
 * Design: docs/defer-on-cancel-design.md §4.4. A task cancelled while parked
 * re-enters its run_fn at `velo__terminate:` with the park's resume state
 * still in `user_state`, so that state IS the cancel record: terminate
 * switches on it into an out-of-line LANDING CHAIN — one landing per defer
 * obligation, each the defer's body lowered by the same
 * lower_eu_defer_bodies_down_to every exit edge uses, chained by gotos in
 * the cancel plan's order. Nothing new runs on the uncancelled path.
 */

void
cg_cancel_fini(cg_t *cg)
{
    velo_lang_cancel_plan_destroy(cg->cplan);
    cg->cplan = NULL;
    velo_lang_waits_destroy(cg->hspawn_waits);
    cg->hspawn_waits = NULL;
    velo_lang_gen_plan_destroy(cg->rplan);
    cg->rplan = NULL;
    free(cg->cancel_head);
    cg->cancel_head = NULL;
    cg->cancel_head_cap = 0;
    free(cg->cchain_memo);
    cg->cchain_memo = NULL;
    cg->n_cchain_memo = 0;
    cg->cchain_memo_cap = 0;
    free(cg->cancel_join_state);
    cg->cancel_join_state = NULL;
    cg->cancel_join_cap = 0;
    free(cg->fault_live);
    cg->fault_live = NULL;
    cg->fault_live_cap = 0;
    cg->fchain_task = NULL;
    free((void *)cg->cancel_call_fut);
    cg->cancel_call_fut = NULL;
    cg->cancel_call_fut_cap = 0;
}

/**
 * Does @p task run a cancel chain natively — some park it stores a resume
 * state at runs one (velo_lang_cancel_plan_run_head: defers, since S3 an
 * owner's scope cancel-joins, since S4 a sync call's callee cancel-join)?
 *
 * Read where the task's plan is built (emit_native_async_run) and asserted
 * by emit_cancel_chain. Memoised per decl: a plan is built from the whole
 * program's call graph. False, without building anything, for a task whose
 * body holds no `defer` and makes no sync call to a parking callee. (Until S4
 * it also keyed a `velo__no_cchain` member that kept a SYNC-CALL callee from
 * running its chain; the callee of a sync call now runs its chain like any
 * cancelled child — the VM runs the callee frames' chains — so the member is
 * gone.)
 */
bool
task_has_cancel_chain(cg_t *cg, const velo_ast_node_t *task)
{
    /* A body with a `defer`, or one that makes a sync call to a parking
     * callee: even with nothing of its own to run, its chain is that call's
     * CALL_JOIN, whose landing ADOPTS a fault the callee's cancel chain
     * raised — on the VM the callee is frames of this task, so that fault is
     * this task's whatever this frame armed (DEC-DC-4 (a); S4 review). */
    if (!velo_lang_cancel_body_has_defer(task) &&
        !task_has_async_call_root(cg, task->mod_id, task)) {
        return false;
    }
    if (cg_task_has_fault_fields(cg, task)) {
        /* A FAULT runs the chain too (§10), from any fallible statement:
         * the plan is needed whether or not a park owes anything. */
        return true;
    }
    for (size_t i = 0; i < cg->n_cchain_memo; i++) {
        if (cg->cchain_memo[i].decl == task) {
            return cg->cchain_memo[i].has;
        }
    }
    velo_lang_cancel_plan_t *plan = NULL;
    if (velo_lang_cancel_plan_create(cg->prog, task, &plan) != VELO_SUCCESS) {
        cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory building the cancel plan");
        return false;
    }
    bool has =
        velo_lang_cancel_plan_has_chain(plan, VELO_LANG_CANCEL_ON_NATIVE);
    velo_lang_cancel_plan_destroy(plan);
    if (cg->n_cchain_memo == cg->cchain_memo_cap) {
        size_t nc = cg->cchain_memo_cap == 0 ? 8 : cg->cchain_memo_cap * 2;
        void *g = realloc(cg->cchain_memo, nc * sizeof *cg->cchain_memo);
        if (g == NULL) {
            cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory building the cancel plan");
            return has;
        }
        cg->cchain_memo = g;
        cg->cchain_memo_cap = nc;
    }
    cg->cchain_memo[cg->n_cchain_memo].decl = task;
    cg->cchain_memo[cg->n_cchain_memo].has = has;
    cg->n_cchain_memo++;
    return has;
}

/* Grow cancel_head to cover @p state, new slots "not noted" (-2). */
static bool
cg_cancel_head_reserve(cg_t *cg, int state)
{
    if (state < cg->cancel_head_cap) {
        return true;
    }
    int nc = cg->cancel_head_cap == 0 ? 16 : cg->cancel_head_cap;
    while (nc <= state) {
        nc *= 2;
    }
    int32_t *g = realloc(cg->cancel_head, (size_t)nc * sizeof *g);
    if (g == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory noting a cancel head");
        return false;
    }
    for (int i = cg->cancel_head_cap; i < nc; i++) {
        g[i] = -2;
    }
    cg->cancel_head = g;
    cg->cancel_head_cap = nc;
    return true;
}

static void
cg_cancel_set(cg_t *cg, int state, int32_t head)
{
    if (cg->cplan == NULL || state < 0 || !cg_cancel_head_reserve(cg, state)) {
        return;
    }
    /* One state, one park: a second note must agree (the select arms and the
     * deadline sub-park reuse their statement's state, and say the same). */
    assert(cg->cancel_head[state] == -2 || cg->cancel_head[state] == head);
    cg->cancel_head[state] = head;
}

/**
 * Note the chain the park storing @p state runs on a cancel: the plan's park
 * at (@p node, @p joining_scope) — the EXPLICIT key the emitting site holds
 * (§4.3), never the emitter's live defer / Domain stacks. A node the plan
 * does not list (or lists for the VM alone) leaves the state un-noted, and
 * emit_cancel_chain then DECLINES the task in every build — a
 * park site keyed on the wrong node is loud, not silent.
 */
void
cg_cancel_note(cg_t *cg, int state, const velo_ast_node_t *node,
               int32_t joining_scope)
{
    if (cg->cplan == NULL) {
        return;
    }
    const velo_lang_cancel_park_t *pk =
        velo_lang_cancel_plan_find(cg->cplan, node, joining_scope);
    if (pk == NULL || (pk->backends & VELO_LANG_CANCEL_ON_NATIVE) == 0) {
        return; /* a VM-only park (file I/O, a lambda's) is none here */
    }
    cg_cancel_set(cg, state,
                  velo_lang_cancel_plan_run_head(cg->cplan, pk,
                                                 VELO_LANG_CANCEL_ON_NATIVE));
}

/**
 * Note a SYNC CALL's await park: the plan's CALL park at
 * @p call, whose native head is the callee's CALL_JOIN (§4.1's third kind),
 * and record @p futnm — the persisted local holding the implicit spawn's
 * result future — for that obligation's landing, which adopts a fault the
 * callee's own cancel chain raised (emit_cchain_join_landing).
 */
void
cg_cancel_note_call(cg_t *cg, int state, const velo_ast_node_t *call,
                    const char *futnm)
{
    if (cg->cplan == NULL) {
        return;
    }
    while (call != NULL && call->kind == VELO_AST_TRYPROP) {
        call = call->a; /* `f(...)!` — the plan keys the CALL */
    }
    cg_cancel_note(cg, state, call, -1);
    const velo_lang_cancel_park_t *pk =
        velo_lang_cancel_plan_find(cg->cplan, call, -1);
    if (pk == NULL || (pk->backends & VELO_LANG_CANCEL_ON_NATIVE) == 0 ||
        pk->call_join < 0) {
        return;
    }
    size_t n = cg->cplan->n_obs;
    if (n > cg->cancel_call_fut_cap) {
        const char **g = (const char **)realloc(
            (void *)cg->cancel_call_fut, n * sizeof *cg->cancel_call_fut);
        if (g == NULL) {
            cg_fail(cg, call, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory noting a cancel head");
            return;
        }
        for (size_t i = cg->cancel_call_fut_cap; i < n; i++) {
            g[i] = NULL;
        }
        cg->cancel_call_fut = g;
        cg->cancel_call_fut_cap = n;
    }
    cg->cancel_call_fut[pk->call_join] = futnm;
}

/* @ref cg_resume_state (codegen_async_internal.h). */
void
cg_resume_state(cg_t *cg, int *state, const velo_ast_node_t *node,
                int32_t joining_scope)
{
    const velo_lang_gen_state_t *rs =
        velo_lang_gen_plan_state(cg->rplan, node, joining_scope);
    if (rs == NULL) {
        cg_fail(cg, node, VELO_CG_UNSUPPORTED,
                "internal: the task's resume plan has no state for this "
                "park");
        (*state)++;
        return;
    }
    if ((int)rs->ordinal != *state + 1) {
        cg_fail(cg, node, VELO_CG_UNSUPPORTED,
                "internal: the coroutine walk takes this park's resume "
                "state out of the plan's order");
    }
    *state = (int)rs->ordinal;
}

/**
 * Note that the park storing @p state owes NOTHING on a cancel: the entry
 * state 0 (nothing is armed before the first statement), a state a label
 * takes but `user_state` never holds (`accept_tls` / `connect_tls`), the
 * reserved joins the plan lists by construction as the chain end (the
 * implicit owner's end drain, the terminate-phase unwind join), and a
 * reserved CANCEL-JOIN state (only the chain itself parks there, already
 * unwinding, so no cancel can land on it).
 */
void
cg_cancel_note_none(cg_t *cg, int state)
{
    cg_cancel_set(cg, state, -1);
}

/* @ref cg_task_has_fault_fields (codegen_async_internal.h). */
bool
cg_task_has_fault_fields(const cg_t *cg, const velo_ast_node_t *task)
{
    return cg->native_has_fallible && velo_lang_cancel_body_has_defer(task);
}

/* @ref cg_fault_chain_on (codegen_async_internal.h). */
bool
cg_fault_chain_on(const cg_t *cg)
{
    return cg->fchain_task != NULL && cg->cplan != NULL &&
           cg->in_native_main_task && cg->cur_native_task == cg->fchain_task;
}

/* @ref cg_fault_note (codegen_async_internal.h). */
bool
cg_fault_note(cg_t *cg, int32_t ob)
{
    size_t n = cg->cplan->n_obs;
    if (ob < 0 || (size_t)ob >= n) {
        return false;
    }
    if (n > cg->fault_live_cap) {
        bool *g = realloc(cg->fault_live, n * sizeof *g);
        if (g == NULL) {
            cg_fail(cg, cg->fchain_task, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory noting a fault head");
            return false;
        }
        for (size_t i = cg->fault_live_cap; i < n; i++) {
            g[i] = false;
        }
        cg->fault_live = g;
        cg->fault_live_cap = n;
    }
    cg->fault_live[ob] = true;
    return true;
}

/* The node of the cancel-chain obligation after @p node's (the DEFER, or the
 * WITH of a scope join) — what a fault past it still owes — or NULL. */
static const velo_ast_node_t *
cg_cancel_prev_node(const cg_t *cg, const velo_ast_node_t *node)
{
    int32_t at = velo_lang_cancel_plan_ob_of(cg->cplan, node);
    int32_t prev = at >= 0 ? cg->cplan->obs[at].prev : -1;
    return prev >= 0 ? cg->cplan->obs[prev].node : NULL;
}

/* Mark @p live every obligation some noted head among states 0..@p nstates
 * reaches; true when any was. One walk, shared by the join reservation and
 * the emitter, so the two cannot disagree on which obligations get a
 * landing. */
static bool
cg_cancel_live(const cg_t *cg, int nstates, bool *live)
{
    const velo_lang_cancel_plan_t *plan = cg->cplan;
    bool any = false;
    for (int st = 0; st <= nstates && st < cg->cancel_head_cap; st++) {
        for (int32_t at = cg->cancel_head[st]; at >= 0 && !live[at];
             at = plan->obs[at].prev) {
            live[at] = true;
            any = true;
        }
    }
    /* The FAULT heads (§10) run the same landings. */
    for (size_t h = 0; h < cg->fault_live_cap && h < plan->n_obs; h++) {
        if (!cg->fault_live[h]) {
            continue;
        }
        for (int32_t at = (int32_t)h; at >= 0 && !live[at];
             at = plan->obs[at].prev) {
            live[at] = true;
            any = true;
        }
    }
    return any;
}

/* Does obligation @p ob's landing PARK — a SCOPE_JOIN (S3) or a sync call's
 * CALL_JOIN (S4)? A NAMED PREDICATE because three sites must agree on it:
 * the state reservation (cg_cancel_reserve_joins), the chain's entry sweep
 * and the landing dispatch (both emit_cancel_chain) — a join that got a
 * landing but no reserved state would park with nowhere to resume. */
static bool
cg_cancel_ob_is_join(const velo_lang_cancel_ob_t *ob)
{
    return ob->kind == VELO_LANG_CANCEL_OB_SCOPE_JOIN ||
           ob->kind == VELO_LANG_CANCEL_OB_CALL_JOIN;
}

/* The nursery SLOT a join obligation waits on. A SCOPE_JOIN's plan depth IS
 * the emitter's slot; a CALL_JOIN's plan scope counts the scopes open at the
 * call (0 = none), and the callee was spawned into cg_current_nursery_slot
 * at that point — the innermost open scope's slot, or the implicit slot
 * outside every Domain. */
static int
cg_cancel_join_slot(const cg_t *cg, const velo_lang_cancel_ob_t *ob)
{
    if (ob->kind == VELO_LANG_CANCEL_OB_CALL_JOIN) {
        return ob->scope > 0 ? (int)ob->scope - 1 : cg->implicit_nursery_slot;
    }
    return (int)ob->scope;
}

/**
 * RESERVE a resume state for every SCOPE_JOIN / CALL_JOIN obligation on some
 * chain: its cancel-join landing PARKS — through
 * velo_task_unwind_park, as the terminate-phase join does — and resumes at
 * its own label inside the chain. Called after the body walk (every park's
 * head is noted, so the live set is known) and BEFORE the resume dispatch is
 * filled, which builds a case for s0..s`*state`: a state claimed later would
 * have no case and a wake would land on the dispatch's `default:`
 * (VELO_TASK_FAIL). native_async_state_count charges for these with an
 * over-count (native_count_withs + native_count_user_calls). A no-op for a
 * task without a plan.
 */
void
cg_cancel_reserve_joins(cg_t *cg, const velo_ast_node_t *task, int *state)
{
    const velo_lang_cancel_plan_t *plan = cg->cplan;
    if (plan == NULL || cg->failed) {
        return;
    }
    size_t n = plan->n_obs > 0 ? plan->n_obs : 1;
    if (n > cg->cancel_join_cap) {
        int *g = realloc(cg->cancel_join_state, n * sizeof *g);
        if (g == NULL) {
            cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory reserving the cancel joins");
            return;
        }
        cg->cancel_join_state = g;
        cg->cancel_join_cap = n;
    }
    bool *live = calloc(n, sizeof *live);
    if (live == NULL) {
        cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory reserving the cancel joins");
        return;
    }
    (void)cg_cancel_live(cg, *state, live);
    for (size_t k = 0; k < plan->n_obs; k++) {
        cg->cancel_join_state[k] = -1;
        if (live[k] && cg_cancel_ob_is_join(&plan->obs[k])) {
            (*state)++;
            cg->cancel_join_state[k] = *state;
            cg_cancel_note_none(cg, *state);
        }
    }
    free(live);
}

/* `goto velo__<task>_cl<k>;` — or the chain end for @p k < 0. */
static void
emit_cchain_goto(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *task,
                 int32_t k, const char *endl)
{
    cx_push(cg, seq, cx_indent(cg));
    if (k >= 0) {
        cx_push(cg, seq, cx_text(cg, "goto velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_cl%d;\n", (int)k));
    } else {
        cx_push(cg, seq, cx_textf(cg, "goto %s;\n", endl));
    }
}

/**
 * Terminate's FIRST-WINS takes of the fault site and message out of the
 * thread-local slots — the twin of the sync main task's copy; the message
 * has its own guard, see that copy's comment. TWO sites read
 * them: the top of terminate (after the cancel chain) and a cancel-join
 * landing about to PARK (emit_cchain_join_landing), because a landing that
 * faulted before the park would otherwise lose its record: the wake's entry
 * resets both slots (velo_cgsite_reset / velo_cgmsg_reset), and a later,
 * SKIPPED landing then stamps its own site. Only
 * under native_has_fallible, which declares the fields.
 */
cx_node_t *
emit_fault_record_takes(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__fault_site == 0) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_text(cg, "    velo__t->velo__fault_site = velo_cgsite_get();\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__fault_msg == NULL) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo__t->velo__fault_msg = "
                        "velo_cgmsg_take(velo__t->velo__fault_msgbuf);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* One CANCEL-JOIN landing (§4.4 / §5 rule 2): wait for scope
 * @p slot's children — already signalled by the chain's entry sweep — to
 * settle, RESUMABLY (state @p st, its own label), then close the scope the
 * way its drain-join would (deadline cleared, nursery fini'd — so the
 * terminate tail's sweep and drain skip it), then go on to @p prev.
 *
 * Bounded by the shutdown budget like the terminate-phase join: the park is
 * velo_task_unwind_park's, and on its GIVE-UP edge the chain jumps to its end
 * — DEC-DC-5 (a): no further defer runs (an outer defer could release what
 * a still-live child reaches); the tail then abandons every scope still open
 * and leaks as it always has. An UNUSABLE nursery (owner_id <= 0: a failed
 * init, whose children never report) is the same give-up edge — waiting
 * would hang, and skipping it would run outer defers under live children.
 * A landing that parks first takes the fault record a faulted defer landing
 * left (emit_fault_record_takes). Never raises a child's failure:
 * like the tail's cleanup join this is not the block's normal drain-join
 * (DEC-FP-1 raises only there).
 *
 * A SYNC CALL's CALL_JOIN (§4.1's third kind; @p is_call)
 * waits for the CALL's OWN future (@p call_fut) to settle, not for the slot
 * the callee was spawned into (DEC-563-6 (a)): the VM runs a
 * sync callee as frames of the caller's task, so the caller's own defers
 * follow the callee's chain at once while the SIBLINGS in the same scope
 * are still unwinding — a slot drain here let a sibling's defer print before
 * the caller's (p09k: `parkee defer, sib defer, block defer` against the
 * VM's `parkee defer, block defer, sib defer`). The siblings are joined by
 * the scope's own SCOPE_JOIN landing later on the chain, which also closes
 * the slot (this landing never does; the implicit slot is closed by
 * terminate's tail as always). The wake is the callee's terminal credit
 * (velo_credit_settle_terminal, at the band's head for a sync-call child) —
 * a sibling's credit wakes this park too, and it re-tests the future. The
 * `owner_id > 0` guard stays: an unusable nursery's children carry no
 * record and wake nobody, so that wait would hang (the give-up edge).
 *
 * It ADOPTS a fault the callee's cancel chain raised (@p call_fut, the
 * call's result future): on the VM a faulting cancel-time defer in those
 * frames is the TASK's fault — DEC-DC-4 (a): it wins, the remaining defers
 * are skipped, the joins still run — so natively the caller takes the
 * callee's record exactly as its uncancelled await of the same call does
 * (velo_cgfault_adopt). A callee that was cleanly cancelled
 * breaks its future and is no fault. */
static void
emit_cchain_join_landing(cg_t *cg, cx_node_t *seq, uint16_t mod,
                         const velo_ast_node_t *task, const local_set_t *all,
                         int slot, int st, int32_t prev, const char *endl,
                         bool is_call, const char *call_fut)
{
    cx_push(cg, seq, cx_text(cg, "velo__"));
    cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, seq, cx_textf(cg, "_s%d_label:;\n", st));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_textf(cg, "if (velo__t->velo__nursery[%d].owner_id > 0) {\n", slot));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    if (is_call && call_fut != NULL) {
        cx_push(cg, seq, cx_text(cg, "if (!velo_future_is_ready("));
        cx_push(cg, seq, cx_ident(cg, call_fut, (uint32_t)strlen(call_fut)));
        cx_push(cg, seq, cx_text(cg, ")) {\n"));
    } else {
        cx_push(cg, seq,
                cx_textf(cg,
                         "if (velo_nursery_drain(&velo__t->velo__nursery[%d], "
                         "velo__self, NULL, NULL) > 0) {\n",
                         slot));
    }
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_task_status_t velo__ust;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "if (velo_task_unwind_park(velo__self, "
                        "&velo__t->velo__unwind_deadline, &velo__ust)) {\n"));
    cg->indent++;
    if (cg->native_has_fallible) {
        /* A defer landing before this one may have faulted: keep its record
         * across the park (emit_fault_record_takes). */
        cx_push(cg, seq, emit_fault_record_takes(cg));
    }
    cx_push(cg, seq, lower_async_persist_locals(cg, all));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "velo__self->user_state = %d;\n", st));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "return velo__ust;\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    /* The give-up edge: no further defers (DEC-DC-5 (a)). */
    emit_cchain_goto(cg, seq, task, -1, endl);
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    if (is_call) {
        if (call_fut != NULL && cg->native_has_fallible) {
            uint32_t fl = (uint32_t)strlen(call_fut);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS && "));
            cx_push(cg, seq, cx_ident(cg, call_fut, fl));
            cx_push(cg, seq, cx_text(cg, " != NULL && velo_future_failed("));
            cx_push(cg, seq, cx_ident(cg, call_fut, fl));
            cx_push(cg, seq, cx_text(cg, ") && velo_future_error("));
            cx_push(cg, seq, cx_ident(cg, call_fut, fl));
            cx_push(cg, seq, cx_text(cg, ") != VELO_ERROR_FUTURE_BROKEN) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    *velo__err = "
                                "(velo_error_code_t)velo_future_error("));
            cx_push(cg, seq, cx_ident(cg, call_fut, fl));
            cx_push(cg, seq, cx_text(cg, ");\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    if (!velo_cgfault_adopt("));
            cx_push(cg, seq, cx_ident(cg, call_fut, fl));
            cx_push(cg, seq, cx_text(cg, ")) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "        velo_cgmsg(velo_cgawaited_text("
                                "*velo__err));\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    }\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
    } else {
        if (task_has_domain_deadline(cg, mod, task)) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "velo__t->velo__domain_deadline[%d] = 0;\n",
                             slot));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_nursery_fini(&velo__t->velo__nursery[%d]);\n",
                         slot));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "} else {\n"));
    /* An UNUSABLE nursery (a failed init: its children run but never
     * report) cannot be waited for — so it is the GIVE-UP edge, not a
     * skip: running the outer defers now could release what those live
     * children reach (DEC-DC-5 (a); the VM's CANCEL_JOIN ends its chain the
     * same way). */
    cg->indent++;
    emit_cchain_goto(cg, seq, task, -1, endl);
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    emit_cchain_goto(cg, seq, task, prev, endl);
}

/* The FAULT entry into the landing chain (docs/defer-on-cancel-design.md
 * §10), ahead of the cancel entry: a fault bail recorded its chain head in
 * `velo__fhead` (lower_fault_defers; obligation + 1, 0 = none). The
 * original fault's record is taken first, the latch saved and cleared (each
 * landing then drops a fault of its own), every open scope is signalled as
 * on a cancel (§5 rule 1) — the scope joins on the chain wait for children
 * that are stopping — and the chain runs from the head; its end restores the
 * fault. Only an owner's chain parks, under the unwind mark, so a TERMINATE
 * meanwhile cannot re-enter it. */
static void
emit_fchain_entry(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *task,
                  const velo_lang_cancel_plan_t *plan, bool joins, int nslots,
                  const char *endl)
{
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__fhead > 0) {\n"));
    cg->indent++;
    cx_push(cg, seq, emit_fault_record_takes(cg));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo__t->velo__fsave = *velo__err;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "*velo__err = VELO_SUCCESS;\n"));
    if (joins) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "VELO_TASK_UNWIND_BEGIN(velo__self);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         nslots - 1));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".owner_id > 0) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "        velo_nursery_cancel(&velo__t->"
                            "velo__nursery[velo__nsi]);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    }\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "switch (velo__t->velo__fhead) {\n"));
    for (size_t h = 0; h < cg->fault_live_cap && h < plan->n_obs; h++) {
        if (!cg->fault_live[h]) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "case %d:\n", (int)h + 1));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    goto velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_cl%d;\n", (int)h));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "default:\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "    goto %s;\n", endl));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/**
 * Emit @p task's LANDING CHAIN (§4.4) — the code terminate runs FIRST when it
 * was entered by a cancel: `switch (user_state)` to the chain head the
 * cancelled park noted, then one landing per obligation on some chain — a
 * defer's body, or (S3) a scope's resumable CANCEL-JOIN — each followed by a
 * goto to the obligation that runs next, the last one to the chain end.
 * Empty unless the task has a chain; @p *took_cancelled is set when it
 * emitted the `velo__cancelled` snapshot itself (see below).
 *
 * THE ORDER (§5): an OWNER's chain first SIGNALS every open nursery,
 * innermost first, at once (rule 1) — the entry sweep below — then runs, per
 * scope innermost first, that scope's armed defers LIFO and then its
 * cancel-join (rule 2), then the task-level defers (rule 3). All of it is in
 * the plan's `prev` links; this emits one landing per obligation and the
 * gotos between them.
 *
 * WHY AT THE TOP OF TERMINATE, not between the tail's sweep and drain as §4.4
 * sketched: the chain carries its OWN entry sweep, so it is self-contained,
 * and it still runs BEFORE terminate's first-wins fault-site/message take, so
 * a landing that faults is the site that take records (DEC-DC-4 (a)) — and a
 * cancel-join that parks after such a landing takes the record itself
 * before it parks, since the wake resets the thread-local slots. By the
 * time the tail runs, every scope the chain joined is closed (its nursery
 * fini'd: owner_id -1), so the tail's sweep and drain skip it; on the
 * give-up edge the scopes still open are re-signalled (a no-op on an
 * unwinding child), the tail's own park gives up at once (the budget is
 * already spent and stamped) and the tail abandons them, leaking as always.
 * The chain sees every local intact (the TERMINATING jump comes after the
 * locals restore; a cancel-join park persists them like any park) and every
 * pool, region and the arena still live (§5 rule 5).
 *
 * THE CANCELLED SNAPSHOT moves ABOVE the chain for a child with a future: a
 * cancel-join PARKS, and the resumed chain does not see sched_state ==
 * TERMINATING, so the snapshot below it would read a cancelled owner-child
 * as finished and fulfil a zero result (the field's own note). It is taken
 * here, before anything parks, and cleared at the chain end when a landing
 * FAULTED (DEC-DC-4 (a): the fault is the outcome).
 *
 * The TRIGGER is the task's own scheduling state, so it serves every task
 * kind — a spawned child, `main`, a module command (DEC-DC-9 (a)), the
 * callee of a sync call (S4: cancelled through its caller's implicit
 * nursery, or cut by a Domain deadline) — and terminate's other
 * entries (a fault bail, a normal return) never take it. The chain cannot
 * re-enter from the top: a landing never jumps (lower_native_stmt's landing
 * arm skips and stamps), nothing in a defer body parks (S0), and a
 * cancel-join park is taken after VELO_TASK_UNWIND_BEGIN, so a second
 * TERMINATE is ignored and the wake resumes at the join's own label.
 */
cx_node_t *
emit_cancel_chain(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                  int nstates, const local_set_t *all, bool snapshot,
                  bool *took_cancelled)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_lang_cancel_plan_t *plan = cg->cplan;
    *took_cancelled = false;
    if (plan == NULL || cg->failed) {
        return seq;
    }
    /* EVERY resume state was noted by the site that allocated it, from the
     * park's own key. A state nobody noted is a park the PLAN does not list
     * (a sync call into a callee whose only park position was
     * an `accept_tls` / `connect_tls`) or a park emitter that bypassed
     * cg_cancel_note. Either way the chain that state owes is unknown, so
     * the task DECLINES — in every build: a guessed chain would run the
     * wrong defers, an empty one would silently skip them, and an abort
     * would take the emitter down with it. The VM still runs the program. */
    for (int st = 0; st <= nstates; st++) {
        if (st >= cg->cancel_head_cap || cg->cancel_head[st] == -2) {
            CG_DECLINE(task, "a resume state the cancel plan lists no park "
                             "for (a plan/emitter disagreement)");
            cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                    "a resume state the cancel plan lists no park for");
            return seq;
        }
    }
    bool *live = calloc(plan->n_obs > 0 ? plan->n_obs : 1, sizeof *live);
    if (live == NULL) {
        cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory emitting the cancel chain");
        return seq;
    }
    if (!cg_cancel_live(cg, nstates, live)) {
        free(live);
        return seq;
    }
    bool joins = false;
    for (size_t k = 0; k < plan->n_obs; k++) {
        if (live[k] && cg_cancel_ob_is_join(&plan->obs[k])) {
            joins = true;
        }
    }
    char end[CG_FOR_TEMP_NAME_MAX];
    int en = snprintf(end, sizeof end, "velo__%.*s_cchain_end",
                      (int)task->text_len, task->text);
    if (en <= 0 || (size_t)en >= sizeof end) {
        free(live);
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "task name too long for a cancel-chain label");
        return seq;
    }
    const char *endl = cx_intern(cg, end, (uint32_t)en + 1);
    if (snapshot) {
        /* Before anything can park — see "THE CANCELLED SNAPSHOT" above. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo__t->velo__cancelled = "
                            "(velo__self->sched_state == "
                            "VELO_TASK_STATUS_TERMINATING);\n"));
        *took_cancelled = true;
    }
    /* A plan exists only for a task with a chain, so the member exists. */
    assert(task_has_cancel_chain(cg, task));
    int nslots = joins ? task_nursery_slots(cg, mod, task) : 0;
    bool fault_heads = false;
    for (size_t h = 0; h < cg->fault_live_cap && h < plan->n_obs; h++) {
        fault_heads = fault_heads || cg->fault_live[h];
    }
    if (fault_heads) {
        emit_fchain_entry(cg, seq, task, plan, joins, nslots, endl);
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "if (velo__self->sched_state == "
                        "VELO_TASK_STATUS_TERMINATING) {\n"));
    cg->indent++;
    if (joins) {
        /* A live scope join means a Domain, a live call join an implicit
         * spawn — either way an owner: the nursery array and the unwind
         * budget exist. The entry SWEEP (§5 rule 1) — every
         * usable nursery, innermost first, the tail's own sweep — under the
         * unwind mark, which a cancel-join park needs (it keeps the task
         * alive across the park and makes a second TERMINATE a no-op). */
        assert(nslots > 0);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "VELO_TASK_UNWIND_BEGIN(velo__self);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         nslots - 1));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".owner_id > 0) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "        velo_nursery_cancel(&velo__t->"
                            "velo__nursery[velo__nsi]);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    }\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "switch (velo__self->user_state) {\n"));
    for (int st = 0; st <= nstates && st < cg->cancel_head_cap; st++) {
        int32_t h = cg->cancel_head[st];
        if (h < 0) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "case %d:\n", st));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    goto velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_cl%d;\n", (int)h));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "default:\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "    goto %s;\n", endl));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    /* The landing bodies lower in a context with exactly ONE defer armed —
     * the landing's own — and through the one function that lowers every
     * defer body (lower_eu_defer_bodies_down_to), with errdefers included:
     * DEC-DC-3 (b), an errdefer runs on cancellation too. */
    int saved_n = cg->n_eu_defers;
    const velo_ast_node_t *saved_d0 = cg->eu_defers[0];
    bool saved_e0 = cg->eu_defer_err[0];
    const struct sync_loop_ctx *saved_chain = cg->sync_loop_chain;
    cg->sync_loop_chain = NULL;
    for (size_t k = plan->n_obs; k-- > 0 && !cg->failed;) {
        if (!live[k]) {
            continue;
        }
        const velo_lang_cancel_ob_t *ob = &plan->obs[k];
        cx_push(cg, seq, cx_text(cg, "velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_cl%d:;\n", (int)k));
        if (cg_cancel_ob_is_join(ob)) {
            int st = k < cg->cancel_join_cap ? cg->cancel_join_state[k] : -1;
            int slot = cg_cancel_join_slot(cg, ob);
            if (st < 0 || slot >= nslots) {
                /* cg_cancel_reserve_joins reserved one per live join, and
                 * cg_cancel_join_slot maps the plan's scope to the slot. */
                assert(st >= 0 && slot < nslots);
                cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                        "internal: a cancel-join landing has no state");
                break;
            }
            bool is_call = ob->kind == VELO_LANG_CANCEL_OB_CALL_JOIN;
            const char *fut = is_call && k < cg->cancel_call_fut_cap
                                  ? cg->cancel_call_fut[k]
                                  : NULL;
            /* Every call park notes its future (cg_cancel_note_call). */
            assert(!is_call || fut != NULL);
            emit_cchain_join_landing(cg, seq, mod, task, all, slot, st,
                                     ob->prev, endl, is_call, fut);
            continue;
        }
        cg->eu_defers[0] = ob->node;
        cg->eu_defer_err[0] = ob->kind == VELO_LANG_CANCEL_OB_ERRDEFER;
        cg->n_eu_defers = 1;
        /* A cancel LANDING is no exit edge: never noted (exit_plan.h). */
        const velo_ast_node_t *rec = cg->exit_rec_key;
        cg->exit_rec_key = NULL;
        cg->in_cancel_landing = true;
        cx_push(cg, seq,
                lower_eu_defer_bodies_down_to(cg, mod, 0, /*error_exit=*/true));
        cg->in_cancel_landing = false;
        cg->exit_rec_key = rec;
        if (fault_heads) {
            /* Fault mode (§10): a fault in this defer is dropped and the
             * next one runs (DEC-99-2); on a cancel it skips the rest. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__fhead > 0) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    velo_cgfault_drop(velo__err);\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        emit_cchain_goto(cg, seq, task, ob->prev, endl);
    }
    cg->n_eu_defers = saved_n;
    cg->eu_defers[0] = saved_d0;
    cg->eu_defer_err[0] = saved_e0;
    cg->sync_loop_chain = saved_chain;
    cx_push(cg, seq, cx_textf(cg, "%s:;\n", endl));
    if (fault_heads) {
        /* The fault's chain is over: the original fault is the outcome. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__fhead > 0) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    *velo__err = velo__t->velo__fsave;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo__t->velo__fhead = 0;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    if (*took_cancelled && cg->native_has_fallible) {
        /* DEC-DC-4 (a), amending DEC-FP-9(a): cancelled-wins UNLESS a
         * cancel-time defer faulted — then the fault is the outcome (the
         * future fails, the scope sees a FAIL), exactly as on the return
         * edge with a faulting defer. Every path out of the chain, the
         * give-up edge and a resumed cancel-join included, passes here. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo__t->velo__status != VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo__t->velo__cancelled = false;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    free(live);
    return seq;
}

/* The Domain block's DRAIN-JOIN: park until every child has reported, then
 * release what only a joined nursery makes safe to release (the future pool,
 * the channel pool) and fini the nursery.
 *
 * Extracted from emit_async_domain_block so an ESCAPE out of the block can emit
 * the same thing. Leaving a Domain by any edge must join it exactly as falling
 * off the end does — that is the block's whole contract — so the escape edges
 * cannot invent their own teardown, they reuse this.
 *
 * NOT the fault-join, which is a different shape on purpose: that one CANCELS
 * first, because a fault abandons the work. An escape is an ordinary exit and
 * WAITS, matching both the fall-through edge and the VM
 * (docs/async-terminate.md §7). Reusing the fault-join here would quietly
 * change the language semantics the VM half just fixed.
 *
 * Consumes one resume state, so every caller must be counted by the
 * native_*_park_count family or the dispatch and the labels drift apart. */
/* Emit the BOUNDED arm of a wait on a child: park with what is left of the
 * tightest enclosing scope deadline, or — if it has already run out — cancel
 * the expired scopes and jump back to @p retry_label to keep waiting UNBOUNDED.
 *
 * ONE EMITTER for the three waits that CANCEL AND RETRY — the drain-join, an
 * await and a bare select. The other two of the five (a recv, a send) FAIL on
 * expiry and emit their own arm, and a select with its own timeout clamps
 * instead. Bounding only some of the five bounds strictly LESS than the VM,
 * which is the divergence the decline this replaces existed to prevent — and
 * the send was missed on the first cut for exactly that reason. The caller
 * emits its ordinary unbounded park after this; when no deadline is live the
 * emitted `if` simply falls through to it.
 *
 * The retry jump is what makes expiry mean "cancel, then wait for them to
 * settle" rather than "give up": velo_cgdomain_expire CLEARS the deadlines it
 * fires, so the next pass computes no budget and takes the unbounded park. A
 * cancelled child still has to report, and a block never outlives its children.
 *
 * The retry label is built INSIDE this function and re-entered exactly as a
 * wake would be. Emits nothing when this task carries no scope-deadline
 * machinery. */
bool
task_has_domain_deadline(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task)
{
    return cg->native_has_domain_deadline &&
           task_nursery_slots(cg, mod, task) > 0;
}

/* Push `uint64_t <name> = velo_cgdomain_deadline(<the task's deadline>,
 * @p slots);` at the current indent into @p fn and return <name>: a name no
 * other deadline local of the program has, since one function can hold a
 * park's at function scope and a join's in a block below it, and a shared
 * name would shadow. */
const char *
cg_ddl_declare(cg_t *cg, cx_node_t *fn, int slots)
{
    char nm[24];
    int nn = snprintf(nm, sizeof nm, "velo__ddl%u", cg->ddl_seq++);
    const char *name = cx_intern(cg, nm, (uint32_t)nn);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "uint64_t %s = velo_cgdomain_deadline("
                     "velo__t->velo__domain_deadline, %d);\n",
                     name, slots));
    return name;
}

void
emit_domain_deadline_park(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task,
                          uint16_t mod, const local_set_t *all, int state)
{
    emit_domain_deadline_park_on(cg, fn, task, mod, all, state, NULL);
}

/* emit_domain_deadline_park, with the bounded park ALSO waking on a select's
 * `readable` arm fd when @p readable is non-NULL — the expiry
 * test and the budget are the same; only the park call differs. */
void
emit_domain_deadline_park_on(cg_t *cg, cx_node_t *fn,
                             const velo_ast_node_t *task, uint16_t mod,
                             const local_set_t *all, int state,
                             const velo_ast_node_t *readable)
{
    if (!task_has_domain_deadline(cg, mod, task)) {
        return;
    }
    int n = task_nursery_slots(cg, mod, task);
    /* The retry label is BUILT HERE, from the two parameters this already has,
     * rather than passed in by each caller. Three call sites constructing it
     * meant three `if (rn > 0 && rn < sizeof rl)` guards with no else — and a
     * task name near the buffer limit would then silently skip the bounded arm
     * and park UNBOUNDED, which is precisely the divergence the bounded
     * park exists to prevent. One place to overflow, and it fails LOUDLY. */
    char rl[CG_FOR_TEMP_NAME_MAX];
    int rn = snprintf(rl, sizeof rl, "velo__%.*s_s%d_label",
                      (int)task->text_len, task->text, state);
    if (rn <= 0 || (size_t)rn >= sizeof rl) {
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "task name too long for a Domain-deadline retry label");
        return;
    }
    const char *retry_label = cx_intern(cg, rl, (uint32_t)rn + 1);
    const char *ddl = cg_ddl_declare(cg, fn, n);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s != 0) {\n", ddl));
    cg->indent++;
    /* ONE clock read, shared by the expiry test and the budget below: two reads
     * could straddle the deadline and compute a budget from a `now` that has
     * already passed it. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint64_t velo__dnow = velo_clock_now_ns();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (velo__dnow >= %s) {\n", ddl));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "    velo_cgdomain_expire(velo__t->velo__nursery, "
                     "velo__t->velo__domain_deadline, %d);\n",
                     n));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "    goto %s;\n", retry_label));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", state));
    if (readable != NULL) {
        char rem[64];
        int rmn = snprintf(rem, sizeof rem,
                           "velo_cgdomain_remaining_ms(%s, velo__dnow)", ddl);
        emit_select_io_park(cg, fn, mod, readable,
                            cx_intern(cg, rem, (uint32_t)rmn));
    } else {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "return velo_task_receive_timeout(velo__self, "
                         "velo_cgdomain_remaining_ms(%s, velo__dnow));\n",
                         ddl));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

static void
emit_domain_drain_join(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const local_set_t *all,
                       int *state, int slot, const velo_ast_node_t *key,
                       const velo_ast_node_t *with)
{
    /* A fault bail here owes this scope's join (a fault before it) or what
     * follows the join (a failed child, raised once the scope is closed). */
    const velo_ast_node_t *saved_owed = cg->fault_owed;
    bool saved_owed_on = cg->fault_owed_on;
    bool owes = cg_fault_chain_on(cg);
    if (owes) {
        cg->fault_owed = with;
        cg->fault_owed_on = true;
    }
    /* The exit plan's S0 recorder (exit_plan.h): an escape's join is noted
     * under the escape (already open); a fall-through join opens its
     * WITH's own emission. */
    if (key != NULL && key->kind == VELO_AST_WITH) {
        VELO_LANG_EXIT_REC_BEGIN(VELO_LANG_EXIT_REC_NATIVE, key);
    }
    VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, key,
                            VELO_LANG_EXIT_OB_JOIN, NULL, (uint32_t)slot);
    /* Bail if a preceding fallible op ALREADY faulted. A FAULT
     * ABANDONS THE WORK, so it must not take this join, which WAITS: the
     * terminate path this jumps to cancels every open scope and then joins,
     * which is what the VM does when it unwinds. Without it the emitted owner
     * ran its children to completion while the VM cancelled them — a SILENT
     * divergence, and one that hid behind a matching exit code (both backends
     * failed; only the child's output differed).
     *
     * This is the drain-join half of the guard; the await park carries
     * the same one. Both are the edge emit_fault_bail_goto's own comment
     * predicted would be missed again — it is the third, after the recv edge.
     *
     * Before the label, like every sibling bail: a first arrival is tested, a
     * resume from this park is not. */
    emit_fault_bail_if_latched(cg, fn, task);
    /* Drain completions; park until every child has reported. A wake
     * re-enters this same state to drain again. Its number is the plan's,
     * keyed as the cancel note below. */
    cg_resume_state(cg, state, key, slot);
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    /* A JOIN park: keyed on (@p key, @p slot) — the WITH for
     * the fall-through join, the ESCAPING node for an escape edge's — whose
     * plan head is THIS scope's cancel-join, never the defers the emitter's
     * live stack still holds here (the block's, already run: §4.3). */
    cg_cancel_note(cg, *state, key, slot);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "if (velo_nursery_drain(&velo__t->velo__nursery[%d], "
                     "velo__self, "
                     "NULL, NULL) > 0) {\n",
                     slot));
    cg->indent++;
    /* BOUNDED first: with a live scope deadline, park with what is LEFT of it
     * — or, if it has run out, cancel the expired scopes and retry this same
     * drain unbounded. Falls through to the flat park below when nothing is
     * bounded, which is every program not using `with Domain(<deadline>)`. */
    emit_domain_deadline_park(cg, fn, task, mod, all, *state);
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "VELO_TASK_BLOCK_RECEIVE(velo__self);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* DEC-FP-1/FP-8: SNAPSHOT this scope's failure latch BEFORE the fini below
     * ZEROES it (the velo__joined precedent). The drain above has joined every
     * child; the runtime latched `failed` and cancelled the siblings on the
     * first FAIL credit (velo_nursery_credit). Raised after the scope closes
     * (below the fini), so a faulted child faults the parent as if the first
     * statement past the block had faulted. Guarded on native_has_fallible: a
     * program with no spawn cannot fault a child and has no velo__err to raise
     * into. A UNIQUE per-drain name (state), because a task may drain several
     * scopes (nested / sequential Domain blocks). */
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "bool velo__failed_s%d = "
                         "velo_nursery_failed(&velo__t->velo__nursery[%d]);\n",
                         *state, slot));
        /* WHICH child failed: the first failing child's note,
         * copied out here because the fini below frees it. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "char velo__jnote_s%d[VELO_LANG_FAULT_NOTE_MAX];\n",
                         *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_cgjoin_note_take(velo__jnote_s%d, "
                         "&velo__t->velo__nursery[%d]);\n",
                         *state, slot));
    }
    /* Every child has now joined (fulfilled its future before
     * reporting), so the pool's futures are safe to release. Freeing
     * HERE — rather than in terminate — means an OOM partial-spawn
     * abort (which jumps to terminate with children still queued +
     * borrowing pool futures) leaks the pool instead of freeing it out
     * from under them. The free also resets the pool, so a later Domain
     * block reuses it cleanly — at the OUTERMOST join, which is the only one
     * that frees (see the slot == 0 guard below). An INNER Domain in a loop
     * therefore grows the pools across iterations until that outer join,
     * rather than reclaiming per iteration; still strictly better than the VM,
     * which grows to end of run, and future_binding_recyclable covers the
     * common `h = spawn …; y = await h` shape. */
    /* ONLY AT THE OUTERMOST SCOPE'S JOIN (slot 0), because the pools are
     * per-TASK while the join is per-SCOPE. "Every child has joined, so the
     * futures are safe" is true of THIS scope's children; an inner scope's join
     * says nothing about the OUTER scope's, which are still outstanding and
     * still borrowing pool futures. Freeing there would hand a live child a
     * freed future — the same use-after-free class as slice 3's Blocker 2,
     * where a pool was freed before a settle that still read it.
     *
     * Slot 0's join closes the last open scope, so by then every child of every
     * scope has reported. Sequential (non-nested) Domain blocks are all slot 0
     * and free exactly as they always did. */
    if (cg->native_has_futures && slot == 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_future_pool_free(&velo__t->"
                            "velo__futures);\n"));
    }
    /* Likewise the channel pool: children borrowing its channels have
     * all joined at the drain-join, so free (+ reset) it here rather
     * than in terminate (whose abort paths would free it under still-
     * queued children).
     *
     * This is not the owner's ONLY free point: a channel
     * minted AFTER the block lands in the reset pool and is freed by
     * the owner's SECOND free at the top of terminate — guarded on
     * outstanding == 0 AND emitted before velo_nursery_fini zeroes
     * that counter, so an abort mid-block keeps the deliberate
     * leak-over-UAF posture. A task that uses a channel past a join keeps
     * the pool for that free alone (chan_pool_frees_at_join); a pool held so
     * reclaims nothing until the task ends, as the VM's. */
    if (cg->native_has_channels && slot == 0 &&
        chan_pool_frees_at_join(cg, mod, task)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_chan_pool_free(&velo__t->velo__chans);"
                            "\n"));
        /* The free restarts the pool's hold indices: every per-binding
         * channel hold starts over (velo_chan_pool_rebind's contract). */
        for (size_t i = 0; cg->chan_holds != NULL && i < cg->chan_holds->count;
             i++) {
            const char *hnm = cg->chan_holds->names[i];
            char hn[CG_FOR_TEMP_NAME_MAX];
            int m = binding_chan_hold_name(hnm, (uint32_t)strlen(hnm), hn,
                                           sizeof hn);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo__t->"));
            cx_push(cg, fn,
                    cx_ident(cg, cx_intern(cg, hn, (uint32_t)m), (uint32_t)m));
            cx_push(cg, fn, cx_text(cg, " = 0;\n"));
        }
    }
    /* Fini the nursery HERE, not only at terminate, because a task may
     * open a SECOND `with Domain()` block and each one inits. Since the
     * child-id array is grown on demand, re-initialising a live nursery
     * would strand the previous block's array — exactly what
     * velo_nursery_init's contract forbids, and it leaked 256 B per
     * extra block until this existed. The VM has always finid at its
     * DOMAIN_JOIN; this makes the backends agree.
     *
     * The terminate fini stays: it is idempotent (a zeroed nursery
     * frees NULL and skips the unregister) and still covers the abort
     * paths that jump past this join. fini-then-init is the same cycle
     * the VM runs — init re-registers the owner, so a later block is
     * unaffected.
     *
     * This fini does NOT necessarily unregister the owner, and that is
     * the whole reason it is safe for a SPAWNED owner (else the fini would
     * release a slot the OUTER nursery still lists in its children[]).
     *
     * The registration is refcounted. A spawned owner
     * holds TWO: its parent's spawn took one, this block's init took
     * the other, so this release leaves the slot standing and the task
     * addressable. Without the parent's hold the release would clear the
     * slot mid-life and the parent's `cancel` would silently skip this
     * task — pinned by the core case
     * test_cancel_reaches_a_child_that_closed_its_own_nursery plus the
     * VM's cancel_reaches_child_past_its_own_domain. A LATER block's
     * init then reuses the SAME index (acquire reuses an existing
     * registration), so the id its parent recorded stays correct.
     *
     * For `main` nothing changes: it has one holder, so this does
     * unregister it — and nothing addresses `main` by registry id, so
     * the re-registration has no observer. */
    /* The scope is closing: its deadline must not outlive it. A later
     * wait computing the tightest ENCLOSING budget would otherwise still see
     * this closed scope's deadline and bound itself by a block that has already
     * finished. */
    if (task_has_domain_deadline(cg, mod, task)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg, "velo__t->velo__domain_deadline[%d] = 0;\n", slot));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "velo_nursery_fini(&velo__t->velo__nursery[%d]);\n",
                     slot));
    /* the scope has closed; if a child faulted, RAISE now. The exact
     * shape of the await arm's failed check (*velo__err + emit_fault_bail_goto)
     * — the terminate path it bails to already cancels + joins any OUTER open
     * scopes, and its fini / pool frees are idempotent on this
     * already-closed scope. one emitter serves BOTH the fall-through
     * drain (block end) and emit_async_exit_edge's per-level escape joins, so
     * a `return`/`break` racing a child fault raises instead of exiting. This
     * is the NORMAL drain-join ONLY; the give-up / cleanup joins live in
     * emit_native_async_run's terminate label and its abandon frees — separate
     * emitters that never call this one, so they keep their deliberate-leak
     * posture and do not raise (design §2.7). */
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "if (velo__failed_s%d) {\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg,
                     "    velo_cgjoin_fault(velo__err, \"%s\", "
                     "velo__jnote_s%d);\n",
                     velo_lang_fault_text(VELO_LANG_FAULT_SPAWNED_TASK_FAILED),
                     *state));
        cx_push(cg, fn, cx_indent(cg));
        if (owes) {
            cg->fault_owed = cg_cancel_prev_node(cg, with);
        }
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cg->fault_owed = saved_owed;
    cg->fault_owed_on = saved_owed_on;
}

/* THE ASYNC EXIT EDGE's defers and joins, read from the exit plan (exit_plan.h,
 * docs/convergence-root-cause-design.md §2.3 (a), §5 S3): @p x's obligations in
 * the plan's order -- the defer / errdefer runs between its joins through
 * lower_exit_defers_range, each JOIN as the drain-join of the scope it names
 * (its nursery slot IS the scope depth). The plan lists an escape leaving K
 * scopes as K joins, innermost first, each preceded by that scope's own armed
 * defers (the fall-through edge's order, repeated per level), then the defers
 * below the outermost scope -- the order this emitter and the VM's
 * emit_exit_obs both read (rather than each restating it from their own
 * floors). The loop-structural GEN_FREE / REWIND entries are not this emitter's
 * (lower_async_edge_rewinds; S4).
 *
 * Each scope WAITS rather than cancels: an escape is an ordinary exit, so
 * it joins; only a fault cancels. Getting the direction wrong is not a
 * decline but a semantic divergence, and getting the COUNT wrong is the
 * slice-4b Blocker: a single-level escape emitted one join, and the scope
 * left unjoined fell through to the unwind path, which CANCELS -- so a
 * `return` out of a nested Domain silently killed the outer block's
 * children instead of waiting for them.
 *
 * A JOIN on a scope that is not open (its depth at or past n_domain_marks)
 * is the plan and the live Domain nesting disagreeing -- a loud internal
 * error (the VM's plan_loop_agrees twin), never a park on a nursery slot
 * no block opened.
 *
 * Consumes one resume state PER JOIN, and native_domain_park_count already
 * charges for them: node_count_escape_joins and node_count_domain_loop_escapes
 * walk the WHOLE subtree, so an escape nested N deep is counted once per
 * enclosing scope. That was measured, not assumed -- with this emitter still
 * single-level, a depth-2 escape read `emitted=6 counted=7`. Do NOT add a term
 * there to "fix" nesting; the drift check refuses an under-count and an
 * over-count erodes the state ceiling (the check is one-sided -- see
 * emit_native_async_run). */
void
emit_async_exit_edge(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *task, const local_set_t *all,
                     int *state, const velo_lang_exit_t *x)
{
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    uint32_t run = 0;
    for (uint32_t k = 0; k < n && !cg->failed; k++) {
        if (obs[k].kind != VELO_LANG_EXIT_OB_JOIN) {
            continue;
        }
        cx_push(cg, fn, lower_exit_defers_range(cg, mod, x, run, k));
        if (obs[k].scope >= (uint32_t)cg->n_domain_marks) {
            cg_fail(cg, x->node, VELO_CG_UNSUPPORTED,
                    "internal: the exit plan joins a Domain scope that is "
                    "not open");
            return;
        }
        emit_domain_drain_join(cg, fn, mod, task, all, state, (int)obs[k].scope,
                               x->node, obs[k].node);
        run = k + 1;
    }
    cx_push(cg, fn, lower_exit_defers_range(cg, mod, x, run, n));
}

/* Lower a `with Domain()` block: open the nursery, walk the body through
 * the universal async walker, then the drain-join that parks until every
 * child has reported and frees the pools it is now safe to free.
 *
 * Extracted from emit_native_async_run's top-level statement loop so a Domain
 * can also appear INSIDE a loop body (slice 4). It depends on nothing but the
 * walk state — `all`, `state`, `if_seq` — which is what made the extraction
 * mechanical; the nursery itself is a single per-task field that a second
 * block re-initialises, so per-iteration reuse needs no new storage. */
void
emit_async_domain_block(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const local_set_t *all, int *state, int *if_seq,
                        const loop_ctx_t *lctx)
{
    /* with Domain(): open the nursery, walk the body (spawn / await /
     * select, now also through if/loops — the universal walker), then
     * the drain-join. */
    /* This block's slot IS its nesting depth: scope i lives in nursery[i], so
     * an inner block never touches the outer's live nursery. Sharing one
     * (the state before slice 4c) meant the inner init RE-INITIALISED a live
     * nursery and stranded the outer scope's outstanding children — measured
     * with the gate lifted as native 2 against the VM's 12. */
    int slot = cg->n_domain_marks;
    if (slot >= VELO_CG_MAX_DOMAIN_DEPTH) {
        /* Gate-guaranteed (native_domain_ok declines past the cap); fail loud
         * rather than write past the stack, which is what a gate/emitter drift
         * would otherwise do silently. */
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "Domain nesting too deep");
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "velo_nursery_init(&velo__t->velo__nursery[%d], "
                     "velo__self);\n",
                     slot));
    if (st->flag) {
        /* `isolate=True` (DEC-CF-1/2): the checker already
         * proved this is a literal and copied it onto `st->flag`, so this is
         * an unconditional emit, not a runtime branch — the native mirror of
         * the VM's post-init `velo_nursery_set_isolate` call
         * (VELO_DOMAIN_IS_ISOLATE(in->arg) in vm.c's DOMAIN_OPEN handler).
         * Right after init, the ONE writer of the field, before anything
         * else touches this slot's nursery. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_nursery_set_isolate(&velo__t->velo__nursery[%d]"
                         ", true);\n",
                         slot));
    }
    if (st->ival > 0) {
        /* `memory=` (a checked literal, its bytes on `st->ival`): the VM's
         * post-isolate velo_nursery_set_memory_budget call in DOMAIN_OPEN.
         * Every edge that closes the slot runs velo_nursery_fini, which gives
         * the owner back the budget it had. */
        emit_latch_guard_open(cg, fn);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "if (!velo_nursery_set_memory_budget("
                         "&velo__t->velo__nursery[%d], %lldLL)) {\n",
                         slot, (long long)st->ival));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM);\n"));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        emit_latch_guard_close(cg, fn);
    }
    if (task_has_domain_deadline(cg, mod, task)) {
        /* ARM the scope deadline, if this block has one. Absolute, taken
         * at OPEN: the budget covers the whole block, so a wait later in the
         * body gets what is LEFT rather than a fresh full duration — which is
         * what makes `with Domain(50ms)` bound the block rather than each of
         * its waits separately.
         *
         * The slot is cleared (not left stale) for an UNBOUNDED block, because
         * a Domain inside a loop re-enters this slot: an earlier iteration's
         * bounded scope must not leak its deadline into a later unbounded one.
         *
         * ONE EXCEPTION, currently unreachable: a LATCHED owner skips this
         * whole arm (the guard around it), so it does not clear the slot
         * either. A re-entered bounded Domain could then see a stale deadline —
         * except that emit_async_loop's own skip means a latched task never
         * re-enters the loop that would re-enter this block. A note, not a bug;
         * it becomes one if that skip is ever narrowed. */
        if (velo_ast_with_deadline(st) == NULL) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg, "velo__t->velo__domain_deadline[%d] = 0;\n",
                             slot));
        } else {
            /* RANGE-VALIDATED, mirroring the VM's DOMAIN_OPEN arm: a deadline
             * of 0, a negative one or one past UINT32_MAX is a runtime ERROR
             * (`Domain()` / `Domain(None)` is the unbounded form; a 0 would
             * expire at once, and a negative cast unchecked wraps to a
             * deadline in the past).
             *
             * The expression is evaluated ONCE into a temp: it may have side
             * effects, and it is read twice below.
             *
             * ORDER DIFFERS FROM THE VM, deliberately and with no observable
             * consequence. The VM validates BEFORE its DOMAIN_OPEN, with the
             * stated reason that the error then cannot leave a half-opened
             * scope behind to unwind. Here the nursery is already inited when
             * this runs, and the bail is safe because terminate cancels and
             * finis every open slot on the way out — the same path an ordinary
             * fault inside the block takes. Verified ASan-clean on the
             * out-of-range shape. Noted because the VM's comment is a claim a
             * reader will try to match here and would not find. */
            /* The DEADLINE EXPRESSION is evaluated here, above the block's
             * first guard, and reads locals like any other expression — so a
             * faulted owner dereferenced it. `with Domain(len(row))` after a
             * latching fault was rc=139 against the VM's rc=1.
             * Wrapped rather than skipped: the block that follows has no label
             * to jump to at this point. */
            emit_latch_guard_open(cg, fn);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "int64_t velo__dms = "));
            cx_push(cg, fn,
                    lower_native_expr(cg, mod, velo_ast_with_deadline(st)));
            cx_push(cg, fn, cx_text(cg, ";\n"));
            /* A fault in the deadline names the `with` (the plan's HEAD
             * row) and leaves here, before the range check could
             * restate it as a range fault. */
            cx_push(cg, fn,
                    lower_native_head_bail(cg, mod, task,
                                           velo_ast_with_deadline(st)));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "if (velo__dms <= 0 || velo__dms > "
                                "(int64_t)UINT32_MAX) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    (void)velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE);\n"));
            cx_push(cg, fn, cx_indent(cg));
            emit_fault_bail_goto(cg, fn, task);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg,
                             "velo__t->velo__domain_deadline[%d] = "
                             "velo_clock_now_ns() + (uint64_t)velo__dms * "
                             "1000000ULL;\n",
                             slot));
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
            emit_latch_guard_close(cg, fn);
        }
    }
    const velo_ast_node_t *session = velo_ast_with_session(st);
    if (session != NULL) {
        /* `session=` (the checker's int `_id` read): the VM's
         * velo_oslang_domain_bind call in DOMAIN_OPEN, after the deadline.
         * A closed id binds nothing and faults; the slot's fini, on every
         * edge that closes it, puts the old binding back. Guarded and
         * head-bailed as the deadline is, and evaluated after the open as
         * the deadline is (the VM evaluates both before it), so what the
         * expression allocates counts against this block's `memory=`. */
        emit_latch_guard_open(cg, fn);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "int64_t velo__sid = "));
        cx_push(cg, fn, lower_native_expr(cg, mod, session->a));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, lower_native_head_bail(cg, mod, task, session->a));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg,
                     "velo_oslang_bind_t velo__sb = velo_oslang_domain_bind("
                     "&velo__t->velo__nursery[%d], velo__sid);\n",
                     slot));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo__sb == VELO_OSLANG_BIND_OOM) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM);\n"));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo__sb != VELO_OSLANG_BIND_OK) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    (void)velo_cgfault_kind(velo__err, "
                            "VELO_LANG_FAULT_DOMAIN_SESSION_CLOSED);\n"));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        emit_latch_guard_close(cg, fn);
    }
    /* The Domain body is a defer scope via emit_async_branch's
     * own mark (the walker is the ONE async seam): its defers run
     * at the body's fall-through, BEFORE the drain-join below.
     *
     * PUSH the scope for the walker: the depth is the slot index, and an
     * escape's joins come from the exit plan, checked against this depth
     * (async_exit_leaves_domain). Pushed and popped rather than set and
     * cleared: an escape out of a NESTED block must find every enclosing
     * scope open, not just the innermost. */
    cg->n_domain_marks = slot + 1;
    /* The ENCLOSING loop's break/continue targets are threaded through, not
     * dropped. A Domain may sit inside a loop (slice 4), and a `break` in its
     * body targets that outer loop — leaving the block, so the walker joins on
     * the way out. Passing NULL here (as this did) made such a break hit the
     * "no enclosing resumable loop" loud-fail instead, which is why the gates
     * had to decline it. */
    emit_async_branch(cg, fn, mod, task, st->b, all, state, if_seq, lctx);
    /* POP before the fall-through join, so the join below emits at THIS
     * block's level and an enclosing block's walk resumes at its own. */
    cg->n_domain_marks = slot;
    /* The FALL-THROUGH join. A body whose last statement is a `return` has
     * already joined at its escape, so this one is unreachable — emitted
     * anyway, costing one of VELO_CG_MAX_TASK_STATES. Cheap to leave: the
     * count family counts it either way, so suppressing it would mean teaching
     * both the emitter and the count the same reachability question, to save a
     * state in a program that has states to spare. */
    emit_domain_drain_join(cg, fn, mod, task, all, state, slot, st, st);
}
