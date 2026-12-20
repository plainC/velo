/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's async STATEMENT WALKER (split from codegen_async.c;
 * the family's overview is codegen_async.c's header, the cross-file seam
 * codegen_async_internal.h): the loop context chain
 * (loop_ctx_resolve, the edge rewinds), emit_async_branch -- the one walker
 * every park-bearing block goes through -- and its goto machines: the `!`
 * hoist, `if` and `match` (subject hoist and per-pattern arm tests). The
 * resumable `for` / `while` / `coop` loops are codegen_async_loop.c. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (label suffixes) */
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/exit_plan.h" /* the exit plan's entries */
#include "velo/lang/native.h"
#include "velo/lang/token.h"

/* the rewinds a walker break/continue @p x owes AFTER its
 * defers and Domain joins and BEFORE its goto (design §2.2's edge order):
 * one per rewinding level from @p lctx (the innermost) up to @p target,
 * innermost first — the target's own only for a `break` (its last pass
 * ends); a `continue` lands on the target's `_cont` label, which runs its
 * rewind. Each is emitted when the exit plan owes a REWIND on that level's
 * loop (the sync edge's plan_level_rewind twin): a rewind the
 * level's lowering has but the plan does not owe is a loud internal error.
 * The S0 recorder notes every REWIND the plan's order names, the
 * `continue` target's (its landing's) included. An async loop is never a
 * lazy pull; a generator step walker's DELEGATION loop is (@c lazy), and
 * a sync-lowered statement's jump into the step
 * walker's loops comes through here too: such a level notes the plan's
 * GEN_FREE first (natively the inner instance is an arena cell — nothing
 * to free), the target's only for a `break`. Non-static: the sync
 * lowerer's outer-jump arm (lower_walker_outer_jump) reads it. */
cx_node_t *
lower_async_edge_rewinds(cg_t *cg, const velo_lang_exit_t *x,
                         const loop_ctx_t *lctx, const loop_ctx_t *target,
                         bool is_break)
{
    cx_node_t *seq = cx_seq(cg);
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    for (const loop_ctx_t *p = lctx; p != NULL && !cg->failed; p = p->parent) {
        if (p->lazy && (p != target || is_break)) {
            if (p->gen_closes) {
                VELO_LANG_EXIT_REC_NOTE(
                    VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                    VELO_LANG_EXIT_OB_GEN_CLOSE, p->node, 0);
            }
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                                    VELO_LANG_EXIT_OB_GEN_FREE, p->node, 0);
            /* The delegation level's inner instance ends here (the VM's
             * GEN_FREE): closed first when it owes one,
             * its --trace-gen `free` written. */
            cx_push(cg, seq,
                    cg_gen_walker_level_end(cg, p, cg_gen_trace_why(x)));
        }
        bool owed = false;
        for (uint32_t k = 0; k < n; k++) {
            if (obs[k].kind == VELO_LANG_EXIT_OB_REWIND &&
                obs[k].node == p->node) {
                owed = true;
            }
        }
        if (owed) {
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                                    VELO_LANG_EXIT_OB_REWIND, p->node, 0);
        }
        if (p == target && !is_break) {
            break;
        }
        if ((p->rewind != 0 || (p->inst_rewind != 0 && p != target)) && !owed) {
            cg_fail(cg, x != NULL ? x->node : p->node, VELO_CG_UNSUPPORTED,
                    "internal: the exit plan and the loop's own lowering "
                    "disagree on a rewind");
            break;
        }
        cx_push(cg, seq,
                lower_scope_rewind(cg, p->rewind, p->amark, p->fmark, p->rmark,
                                   p->node));
        if (p != target) {
            /* a task-frame lazy level's INSTANCE scope, left
             * for good (its own `break` lands on the loop end's rewind). */
            cx_push(cg, seq,
                    lower_scope_rewind(cg, p->inst_rewind, p->inst_amark, NULL,
                                       NULL, p->node));
        }
        if (p == target) {
            break;
        }
    }
    return seq;
}

/* The frame of @p lctx (innermost first) a break/continue's exit @p x
 * targets: the exit plan's @c target loop (the walk
 * resolved the label, or took the innermost loop, once for every backend;
 * the VM's loop_level_of and the sync lowerer's sync_loop_ctx_resolve read
 * the same node). NULL when no open frame holds it — a plan/lowering
 * disagreement the caller reports loudly. */
const loop_ctx_t *
loop_ctx_resolve(const loop_ctx_t *lctx, const velo_lang_exit_t *x)
{
    for (const loop_ctx_t *p = lctx; x != NULL && p != NULL; p = p->parent) {
        if (p->node == x->target) {
            return p;
        }
    }
    return NULL;
}

/* `velo_coop_tick_charge(&velo__coop, N)` for the N `coop` loops of @p lctx
 * strictly inside @p target a named jump crosses — their back-edge budget
 * charge is skipped; nothing for a same-level jump. The charge
 * only: the yield comes at the next coop back-edge's check. */
static cx_node_t *
lower_coop_crossing_charge(cg_t *cg, const loop_ctx_t *lctx,
                           const loop_ctx_t *target)
{
    int crossed = 0;
    for (const loop_ctx_t *p = lctx; p != NULL && p != target; p = p->parent) {
        if (p->is_coop) {
            crossed++;
        }
    }
    cx_node_t *seq = cx_seq(cg);
    if (crossed > 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(
            cg, seq,
            cx_textf(cg, "velo_coop_tick_charge(&velo__coop, %d);\n", crossed));
    }
    return seq;
}

/* @ref lower_walker_goto (codegen_async_internal.h). */
cx_node_t *
lower_walker_goto(cg_t *cg, const velo_ast_node_t *task, const char *suffix)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__"));
    if (task != NULL) {
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
    }
    /* cx_textf copies; cx_text would borrow the loop's stack buffer. */
    cx_push(cg, seq, cx_textf(cg, "%s;\n", suffix));
    return seq;
}

/* @ref lower_walker_outer_jump (codegen_async_internal.h). */
cx_node_t *
lower_walker_outer_jump(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                        const velo_lang_exit_t *x)
{
    cx_node_t *seq = cx_seq(cg);
    const loop_ctx_t *target = loop_ctx_resolve(cg->sync_outer_lctx, x);
    if (target == NULL) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: the exit plan's break/continue target is not an "
                "open loop of this lowering");
        return seq;
    }
    if (cg_exit_owes_join(cg, x)) {
        /* Gate-guaranteed (sync_region_jump_owes_join): a join is a park,
         * and a sync-lowered statement has no resume state to host one. */
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a jump out of a sync-lowered statement owes a "
                "Domain join (gate/emitter drift)");
        return seq;
    }
    bool brk = n->kind == VELO_AST_BREAK;
    /* The plan's order (exit_plan.h): the defers down to the target's
     * entry, then per level innermost first — every SYNC level is left for
     * good (its rewinds; a lazy one's GEN_FREE, its instance a C block
     * local the goto leaves), then the walker levels strictly inside the
     * target, then the target's own (a `break`'s; a `continue` lands on the
     * target's `_cont`, which runs it) — then the coop charge and the jump. */
    cx_push(cg, seq, lower_exit_defers(cg, mod, x));
    cx_push(cg, seq,
            lower_sync_edge_rewinds(cg, x, /*target=*/NULL,
                                    /*with_target=*/false,
                                    /*target_instance=*/false));
    cx_push(cg, seq,
            lower_async_edge_rewinds(cg, x, cg->sync_outer_lctx, target, brk));
    cx_push(cg, seq,
            lower_coop_crossing_charge(cg, cg->sync_outer_lctx, target));
    cx_push(cg, seq,
            lower_walker_goto(cg, cg->sync_outer_task,
                              brk ? target->brk : target->cont));
    return seq;
}

/* subtree_has_named_ctrl_to (codegen_gate_park.c, declared in
 * codegen_gate_internal.h) is this same search, generalized to either BREAK or
 * CONTINUE and shared with the sync backend's own question.
 * Found by PLANTING (a real compile error, not reasoning) while lowering
 * the first admitted named-crossing shape: `continue outer` from an INNER loop
 * resolved to the right `_cont` label at the goto site (loop_ctx_resolve), but
 * `outer`'s OWN need_cont (see subtree_targets_this_continue below) never
 * learned it needed to EMIT that label, because block_has_own_continue stops
 * descending at a nested FOR/WHILE — correct for an UNNAMED continue (it always
 * belongs to the nearest loop, so one hidden behind a nested loop is never an
 * OUTER loop's), wrong for a NAMED one, which can target an ancestor from
 * arbitrarily deep inside. `gcc -Werror=unused-label` caught both ends of the
 * same miss in one build: the outer loop's now-undefined `_cont` (nothing
 * emitted it) and the inner loop's now-unused one (nothing goes there any more,
 * per the companion fix below). Never mismatches a nested loop's OWN label:
 * DEC-63-6 (docs/named-loops.md §7) makes a duplicate label among a loop's own
 * enclosing chain a compile error, so no loop between here and its match can
 * share a label, and an unnamed continue's `text == NULL` can never equal a
 * non-NULL label. */

typedef struct {
    const char *label;
    uint32_t label_len;
    bool found;
} targets_continue_q_t;

static void
targets_this_continue_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                           uintptr_t tag, void *ctx)
{
    targets_continue_q_t *q = ctx;
    if (node->kind == VELO_AST_CONTINUE) {
        q->found = node->text == NULL ||
                   (q->label != NULL && node->text_len == q->label_len &&
                    memcmp(node->text, q->label, q->label_len) == 0);
    } else if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        q->found = subtree_has_named_ctrl_to(
            node->kind == VELO_AST_FOR ? node->c : node->b, VELO_AST_CONTINUE,
            q->label, q->label_len);
    } else {
        velo_ast_walk_push_children(w, node, tag);
        return;
    }
    if (q->found) {
        velo_ast_walk_stop(w);
    }
}

/* need_cont for a loop with OWN label @p label / @p label_len (NULL/0 if
 * unlabeled): does @p node's subtree hold a `continue` that resolves to
 * THIS loop? The other half of the SAME planted finding as the function
 * above: a plain block_has_own_continue(body) over-counts too, in the
 * opposite direction from under-counting — it returns true for ANY
 * `continue` reachable without crossing a nested loop, regardless of what
 * it names, so `for i in .. as top: for j in .. as outer: continue top`
 * (a continue sitting DIRECTLY in `outer`'s own body, not hidden behind any
 * further loop, but naming an ancestor two levels out) made `outer` think
 * it needed its own `_cont` label — emitted, and then unused, since
 * loop_ctx_resolve correctly sends that goto straight to `top` instead.
 * A directly-reachable continue counts for THIS loop only when it is
 * UNNAMED (targets the nearest enclosing loop, which is us) or explicitly
 * named to match; one naming something else skips past us. A continue
 * reachable only through a further-nested loop still counts when NAMED to
 * match (subtree_has_named_ctrl_to, arbitrary depth) — an unnamed one
 * there is never ours, so that arm is deliberately blind to unnamed text.
 * Non-static since the generator step walker's loops ask it
 * too (a named `continue` may now target one). */
bool
subtree_targets_this_continue(const velo_ast_node_t *node, const char *label,
                              uint32_t label_len)
{
    targets_continue_q_t q = {label, label_len, false};
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, targets_this_continue_step, &q);
    }
    return q.found;
}

/* emit_async_branch's CG_STMT_PLAIN admission (and every case that falls
 * back to it: a park-free CG_STMT_IF / CG_STMT_MATCH, a CG_STMT_RETURN /
 * CG_STMT_FAIL / CG_STMT_TRYPROP_ROOT outside a `with Domain()`, and a
 * CG_STMT_SOCKET_PARK_BIND whose authoritative resolver says it is not
 * actually a park) — an ordinary straight-line native statement. The gate
 * admits EXACTLY this shape; a park-bearing statement it did not vet is a
 * gate/emitter drift — fail loudly rather than lower it blindly into a
 * segfault. factored out so every one of those cases shares one
 * copy instead of each re-deriving it (or, before this, all of them
 * literally falling through the SAME bottom of one big if-chain). */
static void
emit_async_branch_plain_stmt(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *s, const loop_ctx_t *lctx)
{
    if (node_has_async_or_call(cg, mod, s)) {
        cg_fail(cg, s, VELO_CG_UNSUPPORTED,
                "unsupported async construct in a branch / Domain body");
        return;
    }
    /* a labelled jump out of this sync-lowered statement
     * targets one of the walker's own loops; the sync lowerer's BREAK /
     * CONTINUE arm reads them here (lower_walker_outer_jump). */
    const loop_ctx_t *saved_outer = cg->sync_outer_lctx;
    const velo_ast_node_t *saved_task = cg->sync_outer_task;
    cg->sync_outer_lctx = lctx;
    cg->sync_outer_task = task;
    cx_push(cg, fn, lower_native_stmt(cg, mod, s));
    cg->sync_outer_lctx = saved_outer;
    cg->sync_outer_task = saved_task;
}

/* the PARK under a whole-statement `!` (stmt_tryprop_park_prop on
 * @p st) is hoisted into a fresh `velo__hcall<N>` temp right here — the
 * statement's own park point — by the SAME emitter its own binding / `match`
 * subject form goes through (a sync call to a parking task: spawn into the
 * future the collector registered for this statement, then the await park; a
 * fallible park builtin: its own _park_into emitter), and the call_subst seam
 * is opened so the statement's ordinary `!` lowering reads the temp for that
 * operand. The temp needs no persistence: it is read in the same re-entry
 * as the park. Returns false (nothing emitted) when @p st holds no such `!`;
 * the caller closes the seam with emit_async_call_subst_close. */
bool
emit_async_tryprop_hoist_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *st, const local_set_t *all,
                              int *state)
{
    const velo_ast_node_t *prop = stmt_tryprop_park_prop(cg, mod, st);
    if (prop == NULL) {
        return false;
    }
    if (state == NULL || task == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "a hoisted `!` operand has no resume state here");
        return false;
    }
    const velo_ast_node_t *p = prop->a;
    unsigned hid = cg->discard_seq++;
    char hbuf[32];
    int hn = snprintf(hbuf, sizeof hbuf, "velo__hcall%u", hid);
    uint32_t hlen = (hn > 0 && (size_t)hn < sizeof hbuf) ? (uint32_t)hn : 0;
    const char *dest = cx_intern(cg, hbuf, hlen);
    cg_ctype_t pct = ctype_of(p);
    const velo_ast_node_t *psd = nominal_decl(p->rtype);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, psd, NULL, p->rtype,
                         (int)pct, NULL));
    cx_push(cg, fn, cx_textf(cg, "%s;\n", dest));
    if (node_is_async_user_call(cg, mod, p)) {
        /* The future temp is the one collect_spawn_futures registered for
         * this statement: a LET/ASSIGN root keys on its binding's NAME,
         * every other position on the call site (inline_discard_call_key). */
        char key[CG_FOR_TEMP_NAME_MAX];
        const char *knm = NULL;
        uint32_t knl = 0;
        if (st->kind == VELO_AST_LET) {
            knm = st->text;
            knl = st->text_len;
        } else if (st->kind == VELO_AST_ASSIGN) {
            knm = st->a->text;
            knl = st->a->text_len;
        } else {
            int km = inline_discard_call_key(cg, mod, task->b, p->a, st, key,
                                             sizeof key);
            knm = key;
            knl = (km > 0 && (size_t)km < sizeof key) ? (uint32_t)km : 0;
        }
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m = knl > 0 ? inline_spawn_future_name(knm, knl, ftmp, sizeof ftmp)
                        : -1;
        if (m <= 0 || (size_t)m >= sizeof ftmp) {
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "a hoisted `!` call's future temp name is too long");
            return false;
        }
        const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
        cx_push(cg, fn,
                lower_native_async_call_root(cg, mod, p, fdup, (uint32_t)m));
        emit_async_await_park_into(
            cg, fn, mod, task, dest, /*bind=*/NULL, /*nm=*/NULL,
            /*nl=*/0, pct, psd, p->rtype, fdup, (uint32_t)m, all, state,
            /*registry_park=*/false, p, CG_AWAIT_SYNC_CALL);
    } else if (tls_park_kind_of(cg, mod, p) != VELO_NAT_PARK_NONE) {
        emit_async_tls_park_into(cg, fn, mod, task, st, p, dest, /*nm=*/NULL,
                                 /*nl=*/0, all, state);
    } else if (node_is_socket_park(p)) {
        emit_async_socket_park_any_into(cg, fn, mod, task, st, p, dest,
                                        /*nm=*/NULL, /*nl=*/0, all, state);
    } else if (node_is_timed_recv(p)) {
        emit_async_recv_park_into(cg, fn, mod, task, /*cond=*/NULL, st, p,
                                  /*body=*/NULL, dest, /*nm=*/NULL, /*nl=*/0,
                                  /*opstr=*/" = ", /*discard=*/false, all,
                                  state, /*closed_end=*/NULL);
    } else {
        /* tryprop_park_operand admits nothing else (of the recvs only a
         * timed one is fallible). */
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: a hoisted `!` operand has no park emitter");
        return false;
    }
    assert(cg->call_subst_node == NULL);
    cg->call_subst_node = p;
    cg->call_subst_name = dest;
    return true;
}

/* THE ASYNC WALKERS' ROUTING TEST: does the exit plan say
 * @p x leaves a `with Domain()` (owes a JOIN)? An escape that leaves one is
 * the walker's own edge (its value, then emit_async_exit_edge, then the
 * jump); one that does not is the sync lowerer's. The live nesting must
 * agree, JOIN BY JOIN: the plan's JOINs must be exactly the scopes open
 * above @p target_depth (0 for a return / fail / `!`, the target loop's
 * recorded depth for a break / continue) -- scope n_domain_marks-1 down to
 * target_depth, each once, in that order. A boolean "owes any join" would
 * let a plan that drops an OUTER scope's join pass (the slice-4b Blocker
 * class: the unjoined scope falls to the unwind path and is cancelled), and
 * the VM emits from the same plan with no depth of its own, so this live
 * depth is the one independent witness (§8's shared-wrong-answer risk).
 * A disagreement is a loud internal error (the VM's plan_loop_agrees
 * twin; the Debug assert first, on the saved predicate -- CLAUDE.md's
 * park-count order), never a silently unjoined scope or a join on one no
 * block opened. False after a failure (@p x NULL). */
bool
async_exit_leaves_domain(cg_t *cg, const velo_lang_exit_t *x, int target_depth)
{
    if (x == NULL || cg->failed) {
        return false;
    }
    uint32_t n = 0;
    const velo_lang_exit_ob_t *obs = cg_exit_obs(cg, x, &n);
    int want = cg->n_domain_marks - 1;
    bool exact = true;
    for (uint32_t k = 0; k < n; k++) {
        if (obs[k].kind != VELO_LANG_EXIT_OB_JOIN) {
            continue;
        }
        exact = exact && want >= target_depth && obs[k].scope == (uint32_t)want;
        want--;
    }
    exact = exact && want == target_depth - 1;
    assert(exact);
    if (!exact) {
        cg_fail(cg, x->node, VELO_CG_UNSUPPORTED,
                "internal: the exit plan's Domain joins and the walker's "
                "Domain nesting disagree");
        return false;
    }
    return cg->n_domain_marks > target_depth;
}

/* a `!` whose ERROR EDGE the async walker emits itself, for the
 * two positions the sync statement lowering has no `!` arm for: an
 * `if`/`elif` CONDITION, and a `return` value that LEAVES a `with Domain()`
 * (the Domain RETURN arm evaluates its value through lower_native_expr,
 * which declines a TRYPROP). Inside a Domain this is the CG_STMT_TRYPROP_ROOT
 * arm's own composition (hoist, re-wrapped store, error-exit defers and
 * joins innermost-first, jump); outside one it is the sync preamble. Either
 * way the OK value is `velo__eu<k>.velo__ok` afterwards, and the return is k.
 */
static unsigned
emit_async_tryprop_edge(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const local_set_t *all,
                        int *state, const velo_ast_node_t *prop)
{
    unsigned k = 0;
    const velo_lang_exit_t *x = cg_plan_exit(cg, prop);
    if (!async_exit_leaves_domain(cg, x, 0)) {
        cx_push(cg, fn, lower_eu_tryprop_preamble(cg, mod, prop, &k));
        return k;
    }
    cx_push(cg, fn, lower_eu_tryprop_hoist(cg, mod, prop, &k));
    /* the lazy levels this edge leaves end after the error is
     * taken (lower_eu_tryprop_preamble's order); none outside a parking
     * lazy pull's body. */
    cx_push(cg, fn, cg_gen_frame_levels_end(cg, prop));
    cx_push(cg, fn, lower_eu_rewrap_store(cg, mod, k));
    const velo_ast_node_t *rec = cg_exit_rec_enter(cg, prop);
    emit_async_exit_edge(cg, fn, mod, task, all, state, x);
    cg->exit_rec_key = rec;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__terminate;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    return k;
}

/* Name of `velo__eu<k>.velo__ok`, interned for the call_subst seam. */
static const char *
tryprop_ok_name(cg_t *cg, unsigned k)
{
    char b[48];
    int n = snprintf(b, sizeof b, "velo__eu%u.velo__ok", k);
    return cx_intern(cg, b, (n > 0 && (size_t)n < sizeof b) ? (uint32_t)n : 0);
}

/* The `!` NESTED in @p s's value (stmt_nested_tryprop: `t += f(x)!`,
 * `y = f(x)! + 1`, `print(f(x)!)`, `return f(x)! * 2`) whose error edge the
 * exit plan says leaves a `with Domain()`: the walker emits that edge ahead
 * of the statement (emit_async_tryprop_edge: hoist, error-exit defers and
 * joins, jump), and the statement's value then reads the `!`'s ok half
 * through the tryprop-subst seam, which lower_native_stmt honours without
 * hoisting the `!` again. False (nothing emitted, the seam untouched) for any
 * other statement; on true the caller restores the seam to @p saved_node /
 * @p saved_name once the statement is lowered. */
static bool
emit_async_nested_tryprop_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *s, const local_set_t *all,
                               int *state, const velo_ast_node_t **saved_node,
                               const char **saved_name)
{
    const velo_ast_node_t *np = stmt_nested_tryprop(cg, mod, s);
    if (np == NULL || !async_exit_leaves_domain(cg, cg_plan_exit(cg, np), 0)) {
        return false;
    }
    unsigned k = emit_async_tryprop_edge(cg, fn, mod, task, all, state, np);
    *saved_node = cg->tryprop_subst_node;
    *saved_name = cg->tryprop_subst_name;
    cg->tryprop_subst_node = np;
    cg->tryprop_subst_name = tryprop_ok_name(cg, k);
    return true;
}

/* Walk one if-branch block (then / else): a `sleep` is a park, a nested `if`
 * with a park recurses, anything else is straight-line native. The gate
 * admits EXACTLY this shape; a park-bearing statement it did not vet is a
 * gate/emitter drift — fail loudly rather than lower it blindly into a
 * segfault.
 *
 * The UNIVERSAL async-statement walker, shared by if branches, coop-loop
 * bodies, AND the Domain body. Its arms are the union of every context's park
 * kinds; each context's gate (async_branch_ok / domain_branch_ok) restricts
 * what actually reaches it, so e.g. an `await` (Domain-only, checker-gated) can
 * never appear in a non-Domain if branch. */
void
emit_async_branch(cg_t *cg, cx_node_t *fn, uint16_t mod,
                  const velo_ast_node_t *task, const velo_ast_node_t *block,
                  const local_set_t *all, int *state, int *if_seq,
                  const loop_ctx_t *lctx)
{
    /* Every emit_async_branch call site passes a genuine NESTED block (an
     * if branch, a match arm, a loop body, the Domain body) — never the
     * task body — so the walker itself is the ONE defer-scope seam for
     * the async side (review round 2: wrapping one call site left four
     * divergent). The block's own defers emit at its fall-through and
     * pop. */
    int velo_dmark = cg->n_eu_defers;
    /* One of the per-statement loops that set the fault-site cursor;
     * the others are the top-level body loop in emit_native_async_run and
     * emit_gen_branch's own loop for a generator's
     * lazy step fn. Every async bail beneath this statement reports it —
     * see emit_fault_bail_goto. */
    int velo_saved_site = cg->cur_fault_site;
    const velo_ast_node_t *velo_saved_site_node = cg->cur_fault_node;
    const velo_ast_node_t *velo_saved_rec = cg->exit_rec_key;
    for (size_t i = 0; i < block->items.count && !cg->failed; i++) {
        const velo_ast_node_t *s = block->items.items[i];
        /* A statement boundary: declare what the last one reserved. */
        cg_fn_seq_drain(cg);
        if (cg->native_has_fallible) {
            cg->cur_fault_site = cg_fault_site_index(cg, mod, s);
            cg->cur_fault_node = s;
        } else if (cg->native_depth_fatal) {
            cg->cur_fault_node = s; /* the fatal recursion guard's */
            cg->cur_fault_mod = mod;
        }
        /* The exit plan's S0 recorder key (exit_plan.h): per statement. */
        cg->exit_rec_key = velo_saved_rec;
        (void)cg_exit_rec_stmt(cg, s);
        /* classify FIRST. The switch below has NO `default:`
         * (cg_stmt_shape_t's own doc, codegen_gate_internal.h) -- every shape
         * gets its own case, even one this walker has never needed to
         * treat specially (it shares emit_async_branch_plain_stmt with
         * CG_STMT_PLAIN rather than being silently swallowed). */
        switch (classify_async_stmt(cg, mod, s)) {
        case CG_STMT_PASS:
            continue; /* does nothing: emit nothing */
        case CG_STMT_BREAK_CONTINUE: {
            /* In the manual goto-machine a C break/continue has no enclosing C
             * loop; it becomes a goto to the loop's own label (break -> done,
             * continue -> the label before the advance). lctx carries them from
             * the enclosing emit_async_loop. NULL is a gate-guaranteed
             * impossibility (the checker refuses a break outside a loop, and
             * plan_jump_leaves_defer boxes the one edge no walker threads);
             * fail loud rather than deref NULL. */
            if (lctx == NULL) {
                cg_fail(cg, s, VELO_CG_UNSUPPORTED,
                        "break/continue with no enclosing resumable loop");
                return;
            }
            /* The TARGET level is the exit plan's (loop_ctx_resolve): the
             * loop the walk resolved the label to, or the innermost. `target ==
             * NULL` is a plan/lowering disagreement (the checker has already
             * validated a named target resolves — DEC-63-6), loud like `lctx ==
             * NULL` above. */
            const velo_lang_exit_t *x = cg_plan_exit(cg, s);
            const loop_ctx_t *target = loop_ctx_resolve(lctx, x);
            if (target == NULL) {
                if (x != NULL) {
                    cg_fail(cg, s, VELO_CG_UNSUPPORTED,
                            "internal: the exit plan's break/continue target "
                            "is not an open loop of this lowering");
                }
                return;
            }
            const char *suffix =
                s->kind == VELO_AST_BREAK ? target->brk : target->cont;
            /* A break/continue whose target loop lies OUTSIDE an enclosing
             * `with Domain()` LEAVES the block, so it closes it on the way —
             * the same edge a `return` takes, and the hole the VM half found
             * had been open all along (unbanned, unjoined, so the next
             * `with Domain()` failed with "nested Domain is not supported").
             *
             * The block's own defers go first, then the join, then the rest
             * down to the target loop's entry — the fall-through edge's
             * order, which the EXIT PLAN lists for this escape
             * (exit_plan.h): the defers armed since the target was
             * entered and a join per Domain opened since, however many loop
             * LEVELS lie in between (a loop opened INSIDE the block does
             * not leave it and joins nothing). Unlike the return edge there
             * is no value to hoist, so the edge is the plan's list and the
             * jump. The agreement check reads the target's recorded depth
             * against the plan's verdict. Async has no per-level
             * OPERAND-STACK residue to walk in addition (unlike the VM's
             * pop_on_break/gen_on_break): a loop's iteration state here is
             * a persisted C local, never pushed anywhere, so there is
             * nothing else to clean up level by level. */
            (void)async_exit_leaves_domain(cg, x, target->domain_depth);
            emit_async_exit_edge(cg, fn, mod, task, all, state, x);
            /* defers -> Domain joins (above) -> the rewinds of
             * every level this edge ends a pass of -> the jump. */
            cx_push(cg, fn,
                    lower_async_edge_rewinds(cg, x, lctx, target,
                                             s->kind == VELO_AST_BREAK));
            /* a named jump past a `coop` loop
             * skips its back-edge; charge each crossed one's reduction on
             * the jump (nothing for a same-level jump). */
            cx_push(cg, fn, lower_coop_crossing_charge(cg, lctx, target));
            cx_push(cg, fn, lower_walker_goto(cg, task, suffix));
            continue;
        }
        case CG_STMT_SLEEP:
            emit_async_sleep_park(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_SELECT:
            cx_push(cg, fn,
                    lower_native_select(cg, mod, task, s, state, all, if_seq,
                                        lctx));
            continue;
        case CG_STMT_IF:
            /* An `if` routes to the goto-machine emitter when it CONTAINS a
             * park (node_has_async_or_call) OR carries a break/continue for
             * the enclosing loop (lctx != NULL and block_has_own_loop_ctrl):
             * a park-free `if i>5: break` still cannot be a real C `if`
             * (its `break;` would have no C loop). classify_async_stmt's
             * CG_STMT_IF fires for every `if` (its own doc), so that
             * decision is re-applied here, not baked into the shape. */
            /* A labelled jump leaving through a NESTED loop routes here too
             * (stmt_has_nested_loop_escape — the gates' IF arms
             * read the same predicate): that loop must lower resumably, which
             * only this walker's recursion does. */
            /* And one holding a `return` / `fail` / `!` the exit plan says
             * leaves a `with Domain()`: the walker's
             * arms emit the join the sync lowerer cannot. */
            if (stmt_needs_walker(cg, mod, s) ||
                (lctx != NULL && block_has_own_loop_ctrl(s))) {
                emit_async_if(cg, fn, mod, task, s, all, state, if_seq, lctx);
                continue;
            }
            emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
            continue;
        case CG_STMT_AWAIT_EXPR:
            /* An expression-position await — classify_async_stmt tries this
             * BEFORE CG_STMT_MATCH (its own doc), which would otherwise
             * claim `match await h:` and walk into a scrutinee it cannot
             * park on. Mirrors the gate's arm order (domain_branch_ok). */
            emit_async_await_expr_stmt(cg, fn, mod, task, s, all, state, if_seq,
                                       lctx);
            continue;
        case CG_STMT_MATCH:
            /* A `match` routes to the goto-machine emitter exactly when
             * cg_match_walks says so (its gates ask the same predicate): a
             * park-free match whose only reason to avoid the plain sync
             * lowerer is a buried break/continue still needs
             * emit_async_match's lctx threading, not the plain
             * lower_native_stmt a park-free/ctrl-free match falls to —
             * that path emits a literal C break/continue with no enclosing
             * C loop to bind it to. */
            if (cg_match_walks(cg, mod, s)) {
                emit_async_match(cg, fn, mod, task, s, all, state, if_seq,
                                 lctx);
                continue;
            }
            emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
            continue;
        case CG_STMT_LOOP_COOP:
            emit_async_loop(cg, fn, mod, task, s, /*coop=*/true, all, state,
                            if_seq, lctx);
            continue;
        case CG_STMT_LOOP_RECV:
            emit_async_recv_loop(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_LOOP_PARK:
            /* A plain (non-coop) for/while whose body parks each iteration (a
             * spawn+await in a Domain, a sleep) — a resumable goto-loop with no
             * budget yield. The gate (native_*_loop_ok) admits exactly the
             * range for / indexed list-or-string for / native-cond while shape
             * emit_async_loop handles. */
            emit_async_loop(cg, fn, mod, task, s, /*coop=*/false, all, state,
                            if_seq, lctx);
            continue;
        case CG_STMT_SOCKET_PARK_BIND:
            /* The AUTHORITATIVE resolver -- re-checked here independently of
             * classify_async_stmt's own stmt_is_socket_park_bind test
             * (stmt_is_socket_park_bind's TLS half uses this same resolver,
             * so there is no bare-name reader anywhere in this file). Using the
             * authoritative form HERE is what makes a user task shadowing a
             * `tls` op name (same name, a BODY, no `from tls import`) lower
             * and run as an ordinary call instead of being mistaken for the
             * bespoke op and declined. When NEITHER resolver actually fires
             * (the shadow case), this falls to the same plain-statement path
             * an ordinary call takes. */
            if (tls_park_kind_of(cg, mod, socket_park_bind_call(s)) !=
                VELO_NAT_PARK_NONE) {
                emit_async_tls_park(cg, fn, mod, task, s, all, state);
                continue;
            }
            if (node_is_socket_park(socket_park_bind_call(s))) {
                emit_async_socket_park_any(cg, fn, mod, task, s, all, state);
                continue;
            }
            emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
            continue;
        case CG_STMT_COMPOUND_AWAIT:
            /* `target += await X`: park on the await, then apply the op to the
             * target — not an async_stmt_binding (a compound assign reads its
             * target). */
            emit_async_compound_await(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_COMPLEX_NONE_CALL: {
            /* GIR1: the bare `-> None` complex call inside a Domain body —
             * the fixture's own `_loop_run(loop)` position. Dispatch +
             * park + DISCARD, the task-top arm's Domain twin. */
            const velo_ast_node_t *callee = s->a->a;
            char ftmp[CG_FOR_TEMP_NAME_MAX];
            int m = inline_spawn_future_name(callee->text, callee->text_len,
                                             ftmp, sizeof ftmp);
            const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
            emit_extern_predispatch_deadline_guard(cg, fn, task, mod, s->a);
            emit_async_complex_dispatch(cg, fn, mod, s->a, fdup, (uint32_t)m);
            emit_async_await_park_discard(cg, fn, mod, task, fdup, (uint32_t)m,
                                          all, state, s->a);
            continue;
        }
        case CG_STMT_HOISTED_CALL_DISCARD:
            /* a bare `f(...)` statement — the entire result
             * discarded — calling a PARKING velo task, nested in a Domain
             * body branch or loop (CPLX-LOOP-ROOT). Rides the Domain's own
             * nursery exactly as the binding arm below does; the shared
             * emitter (emit_async_discard_call) is the task-top arm's
             * Domain twin, same as the GIR1 arm just above it. */
            emit_async_discard_call(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_SPAWN_BIND: {
            const char *nm;
            uint32_t nl;
            const velo_ast_node_t *rhs = NULL;
            /* async_stmt_binding cannot fail here: classify_async_stmt only
             * returns this shape after this exact decode already matched
             * (and @p rhs is not always @p s->b -- see the bare unbound
             * `spawn X()` EXPR_STMT case). */
            (void)async_stmt_binding(s, &nm, &nl, &rhs);
            /* Mint the result future only if it is actually awaited. A
             * bound spawn whose future is never consumed is dead: mint it
             * BARE (NULL bind), so the child skips its fulfill and builds
             * no region — otherwise a by-ref result's region would be
             * created and adopted by nobody, leaking it (the owner frees
             * only regions it adopts at an await). Discarding the unread
             * result matches the pre-region behaviour. */
            bool live = future_is_awaited(task, nm, nl);
            /* No guard here: it lives inside
             * lower_native_async_spawn_call, which all five spawn-emitting
             * paths reach. */
            cx_push(cg, fn,
                    lower_native_async_spawn(cg, mod, rhs, live ? nm : NULL,
                                             live ? nl : 0));
            continue;
        }
        case CG_STMT_AWAIT_BIND: {
            const char *nm;
            uint32_t nl;
            const velo_ast_node_t *rhs = NULL;
            (void)async_stmt_binding(s, &nm, &nl, &rhs);
            if (rhs->a->kind == VELO_AST_SPAWN) {
                /* Inline `name = await (spawn X)`: spawn into a synthetic
                 * future temp, then park on it. */
                emit_async_inline_await_spawn(cg, fn, mod, task, s, nm, nl, rhs,
                                              all, state);
            } else {
                emit_async_await_park(cg, fn, mod, task, s, nm, nl, rhs, all,
                                      state);
            }
            continue;
        }
        case CG_STMT_ASYNC_CALL_BIND: {
            const char *nm;
            uint32_t nl;
            const velo_ast_node_t *rhs = NULL;
            /* classify_async_stmt restricts this shape to LET/ASSIGN (never
             * a bare EXPR_STMT), so @p rhs equals @p s->b, unlike the two
             * binds just above. */
            (void)async_stmt_binding(s, &nm, &nl, &rhs);
            if (node_is_fnval_async_call(cg, rhs)) {
                emit_async_fnval_call_bind(cg, fn, mod, task, s, nm, nl, rhs,
                                           all, state);
                continue;
            }
            /* `v = slow(7)` inside a Domain body — the sync-call-to-async
             * root rides the SAME nursery: spawn into the synthetic
             * future temp, park on it (the inline await-spawn's shape
             * with a bare CALL). (The BARE None-complex statement takes
             * its own case above — see CG_STMT_COMPLEX_NONE_CALL.) */
            char ftmp[CG_FOR_TEMP_NAME_MAX];
            int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
            const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
            if (node_is_complex_extern_call(cg, mod, rhs)) {
                /* The S7b branch, Domain-body twin of the task-top
                 * arm's. The guard first: the VM refuses an
                 * already-expired dispatch, so the job must not be
                 * posted here either (review Blocker — a
                 * side-effecting extern otherwise ran natively
                 * only). */
                emit_extern_predispatch_deadline_guard(cg, fn, task, mod, rhs);
                emit_async_complex_dispatch(cg, fn, mod, rhs, fdup,
                                            (uint32_t)m);
            } else {
                cx_push(cg, fn,
                        lower_native_async_call_root(cg, mod, rhs, fdup,
                                                     (uint32_t)m));
            }
            emit_async_call_park_bind(cg, fn, mod, task, s, nm, nl, rhs, fdup,
                                      (uint32_t)m, all, state);
            continue;
        }
        case CG_STMT_WITH_DOMAIN:
            /* A `with Domain()` nested in a loop body / branch (slice 4), or
             * LEXICALLY INSIDE ANOTHER DOMAIN (slice 4c) — the same emitter
             * the top-level statement loop uses, which is what makes the two
             * cases one. emit_async_domain_block takes its slot from the open
             * depth, so an inner block gets its own nursery rather than
             * re-initialising the enclosing one.
             *
             * Re-entry (a Domain in a loop) still reuses that slot: each entry
             * inits and its drain-join finis, so an iteration's children are
             * joined before the next begins. */
            emit_async_domain_block(cg, fn, mod, task, s, all, state, if_seq,
                                    lctx);
            continue;
        case CG_STMT_BLOCK:
            /* A desugared BLOCK spliced in as an ordinary statement — the
             * with-file desugar (parse_with_file: `{ name = resource;
             * defer: close(name); <body...> }`) and, IDENTICALLY, the
             * destructuring-unpack desugar (desugar_unpack: `{ tmp = rhs;
             * a = tmp[0]; ... }`, parser.c — its own doc calls out "the
             * with-file discipline" for exactly this reason: same
             * LET-as-first-item, splice-not-nest shape). Neither carries
             * any async construct or nursery of its own, unlike the actual
             * nested `with Domain()` case above. Recurse into THIS SAME
             * walker rather than emit_async_domain_block: the block is just
             * another sequence of statements in whatever context enclosed
             * it (a Domain body, an if branch, a loop body, another
             * with-file's spliced body), so its own LET/DEFER/TRYPROP/park
             * statements get exactly the arms they would get one level up.
             * The recursive call pushes and pops its OWN defer mark
             * (`velo_dmark` at the top of this function), so the block's
             * normal-exit defers (the close call) flush at its own
             * fall-through — while an escaping `return`/`fail`/`!` inside
             * it still reaches every OUTER scope's joins and defers through
             * its exit-plan entry, exactly as it would if the escape sat
             * one level up: those arms key off the plan's list for the
             * escape, not this block's own nesting. Fires unconditionally
             * (called from both the Domain-body walk and the async `if`
             * branch / coop-loop walk), so async_branch_ok's matching BLOCK
             * case (codegen_gate_park.c) has to
             * admit the shape on that side too, not just domain_branch_ok's.
             *
             * domain_branch_ok's matching BLOCK case (codegen_gate_domain.c) is
             * the gate that admits this shape: a buried `!` on a with-file
             * LET's (or an unpack's) rhs needs a walker arm, which only a
             * descent into this BLOCK exposes. */
            emit_async_branch(cg, fn, mod, task, s, all, state, if_seq, lctx);
            continue;
        case CG_STMT_RECV_BIND:
            /* A STANDALONE recv (`v = recv(ch)`), as opposed to the recv-LOOP
             * case above: one park, no surrounding loop. Same emitter, cond
             * NULL. */
            emit_async_recv_park(cg, fn, mod, task, /*cond=*/NULL, s,
                                 /*body=*/NULL, all, state);
            continue;
        case CG_STMT_RECV_DISCARD:
            /* A bare, DISCARDED recv (`recv(ch)`) — in an if/else arm, a
             * match arm, a loop body, or a Domain body directly. The
             * standalone-bind case's own twin: same park, same emitter
             * (emit_async_recv_park_into's `discard` arm), no destination to
             * fill. */
            emit_async_recv_discard(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_CHAN_SEND:
            /* A NESTED send — in an if/else arm, a match arm, a loop body, or
             * a Domain body. Unbounded, a send is a plain buffered call the
             * sync statement lowerer emits. Under the chan-cap latch it is
             * a PARK point, and it takes the SAME emitter the top-level
             * statement loop uses — a nested park is nothing special here,
             * since the walker already threads `state` and persists locals
             * for sleep/await/select. The count family counts this through
             * the same stmt_is_bounded_send_park predicate, so the ceiling
             * stays honest. */
            if (cg->native_has_chan_cap) {
                emit_async_send_park(cg, fn, mod, task, s, all, state);
            } else {
                cx_push(cg, fn, lower_native_stmt(cg, mod, s));
            }
            continue;
        case CG_STMT_IO_PARK:
            emit_async_io_park(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_SERVED_PARK:
            emit_async_served_park(cg, fn, mod, task, s, all, state);
            continue;
        case CG_STMT_CHAN_REPLY:
            /* a `reply(ch, v)` — never parks, so the sync
             * statement lowerer (lower_chan_reply) suffices wherever it
             * sits, exactly as for the close below. */
        case CG_STMT_CHAN_CLOSE:
            /* A bare `close(ch)` — in an if/else arm, a match arm, a loop
             * body, or a Domain body directly. Unlike send,
             * close NEVER parks whatever the channel's bound (see
             * node_has_sync_unlowerable_async's own doc for why the SEND
             * term alone moves with the chan-cap latch and close is
             * excluded unconditionally), so there is no park-vs-plain split
             * here: the ordinary sync statement lowerer always suffices. */
            cx_push(cg, fn, lower_native_stmt(cg, mod, s));
            continue;
        case CG_STMT_CANCEL:
            /* `d.cancel()` — signal the block's children TERMINATE. No park and
             * no resume state, so the park-count family needs no term for it;
             * and it does NOT join, so the block's own drain-join (or an
             * escape's) still waits, exactly as on the VM. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg,
                             "velo_nursery_cancel(&velo__t->"
                             "velo__nursery[%d]);\n",
                             cg_current_nursery_slot(cg)));
            continue;
        case CG_STMT_RETURN: {
            /* Outside a `with Domain()` (the exit plan owes no join) a
             * `return` is an ordinary escape with no nursery to orphan —
             * falls to the plain-statement path below like any other
             * statement. classify_async_stmt fires this shape
             * unconditionally, so that domain-or-not distinction is
             * re-applied here, from the plan.
             *
             * a `return f(...)` over a parking task first parks
             * on the call into a temp (emit_async_call_subst_open) — ahead
             * of the value below, so it is still evaluated before any
             * defer or join; the seam stays open until the value is read. */
            const velo_lang_exit_t *x = cg_plan_exit(cg, s);
            bool leaves = async_exit_leaves_domain(cg, x, 0);
            bool ret_hoisted =
                emit_async_call_subst_open(cg, fn, mod, task, s, all, state);
            /* `return f(...)!` / `return op(...)!` — the `!`'s
             * operand parks into a temp first, then the ordinary `!`
             * lowering reads it (outside a Domain the sync return's own
             * preamble; inside one, the explicit edge just below). */
            if (!ret_hoisted) {
                ret_hoisted = emit_async_tryprop_hoist_open(cg, fn, mod, task,
                                                            s, all, state);
            }
            if (leaves && s->a != NULL && s->a->kind == VELO_AST_TRYPROP) {
                /* A `return X!` that LEAVES a `with Domain()`: the `!`'s own
                 * error edge first (joins included), then the leave below
                 * with the OK half as its value. The value is read through
                 * lower_native_expr, which has no `!` arm — this was a hard
                 * emitter failure even for a sync X. */
                unsigned k = emit_async_tryprop_edge(cg, fn, mod, task, all,
                                                     state, s->a);
                emit_async_call_subst_close(cg);
                cg->call_subst_node = s->a;
                cg->call_subst_name = tryprop_ok_name(cg, k);
                ret_hoisted = true;
            }
            /* `return f(x)! * 2` leaving one: the nested `!`'s edge the same
             * way, its ok half read through the tryprop-subst seam. */
            const velo_ast_node_t *tp_node = NULL;
            const char *tp_name = NULL;
            bool nested = leaves && emit_async_nested_tryprop_open(
                                        cg, fn, mod, task, s, all, state,
                                        &tp_node, &tp_name);
            if (!leaves) {
                if (ret_hoisted) {
                    /* The call IS the park this statement holds, and it has
                     * just been emitted — the plain arm's no-park belt would
                     * see it in the AST and refuse. */
                    cx_push(cg, fn, lower_native_stmt(cg, mod, s));
                } else {
                    emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
                }
                emit_async_call_subst_close(cg);
                continue;
            }
            /* A `return` that LEAVES a `with Domain()`. It must close the block
             * on the way out or the children are orphaned — the hazard the VM
             * avoids by emitting the same joins at the same seam
             * (compiler.c's emit_exit_obs).
             *
             * The edge is emitted here rather than delegated to
             * lower_native_stmt because its ORDER is the whole correctness
             * argument: the return VALUE first, then the EXIT PLAN's list
             * for this escape (per scope left, innermost first, its own
             * defers and then its drain-join; then the defers below the
             * outermost scope -- the table in exit_plan.h, "THE
             * OBLIGATIONS", read by emit_async_exit_edge and by the VM's
             * emit_exit_obs alike), then the exit jump.
             *
             * The value leads (a value is captured
             * before any defer can mutate it) carried onto the escape edge,
             * and it equally fixes WHEN a side-effecting return expression
             * is observed: the VM compiles the expression and only then
             * emits the plan's defers -> DOMAIN_JOIN -> defers, so any
             * other order diverges SILENTLY (a Domain-body `defer: x = 99`
             * would give native 99 against the VM's 1, and `return note(5)`
             * would print the child before the expression).
             *
             * The hoist target is the PERSISTED result slot, not the
             * block-scoped velo__dret: a join PARKS, and a C local does not
             * survive a return-and-resume.
             *
             * retct may be CT_ERRUNION even with no `fail`/`!` in the
             * Domain body: a task can be declared `-> int ! E` and simply
             * `return` a value, with no fallible edge anywhere. This arm
             * therefore WRAPS, exactly as the sync return path does. */
            {
                /* a frame-ending edge ends every open lazy level
                 * BEFORE its value (the VM's emit_return_gen_frees; the sync
                 * RETURN's order) -- none outside a parking lazy pull. */
                cx_push(cg, fn, cg_gen_frame_levels_end(cg, s));
                if (s->a != NULL) {
                    cg_ctype_t retct = task_ret_ctype(cg, cg->cur_native_task);
                    /* THE VALUE ONLY is guarded. This arm deliberately
                     * bypasses lower_native_stmt to control the edge order,
                     * so nothing wraps the value expression — and it reads
                     * locals like any other. The plan's edge (defers,
                     * drain-joins) and the exit jump must STILL RUN for a
                     * faulted task: it is leaving the block either way, and
                     * the children still have to be joined. A variant of
                     * this shape looked safe only because an intervening
                     * await's fault bail fired first — safe by a rule in
                     * another emitter, which is not safety. */
                    if (cg_comp_of(s->a, NULL) != NULL) {
                        /* `return [comp]` leaving a `with
                         * Domain()` — this arm bypasses lower_native_stmt
                         * (the comment above), so it must arm the hoist
                         * substitution itself, exactly where the plain sync
                         * RETURN case does: BEFORE the value is evaluated
                         * (the value is captured
                         * before any defer can mutate it, since the hoist's own
                         * build loop is the value capture, just split into a
                         * temp). */
                        cx_push(cg, fn,
                                hoist_comprehension_stmt(cg, mod, s->a));
                    }
                    emit_latch_guard_open(cg, fn);
                    cx_push(cg, fn, cx_indent(cg));
                    /* a None task has no result slot, and a
                     * None-valued `return g()` has no value to store —
                     * evaluate it for its effect; a literal `None` runs
                     * nothing (an empty statement). */
                    bool void_ret = retct == CT_VOID;
                    if (void_ret) {
                        if (s->a->kind != VELO_AST_NONE) {
                            cx_push(cg, fn,
                                    lower_native_expr_to(cg, mod, s->a, retct));
                        }
                        cx_push(cg, fn, cx_text(cg, ";\n"));
                    } else {
                        cx_push(cg, fn,
                                cx_text(cg, "velo__t->velo__result = "));
                        /* A FALLIBLE owner's result slot is the error UNION, so
                         * an ok value has to be wrapped into it — the same
                         * two-armed shape the SYNC return path has always had.
                         * lower_eu_return_value also carries the
                         * OTHER arm (a value that is already the union passes
                         * through), so this site cannot drift from the sync
                         * ones. That arm is LIVE HERE, not theoretical: a
                         * SPAWNED fallible task reaches this escape with an
                         * awaited union (measured; `eu_bare_return_async` pins
                         * it). A CALLED fallible async task is what stays
                         * unreachable — it has no plain symbol, so the call
                         * site declines. */
                        if (retct == CT_ERRUNION) {
                            cx_push(cg, fn,
                                    lower_eu_return_value(
                                        cg, mod,
                                        task_ret_type(cg->cur_native_task),
                                        s->a));
                        } else {
                            cx_push(cg, fn,
                                    lower_native_expr_to(cg, mod, s->a, retct));
                        }
                        cx_push(cg, fn, cx_text(cg, ";\n"));
                    }
                    emit_latch_guard_close(cg, fn);
                    /* The return's own site BEFORE the block's defers run
                     * on the latched path: those bodies stamp their own
                     * statements' sites, and first-wins would
                     * otherwise blame a defer statement that never ran. */
                    cx_push(cg, fn, lower_return_fault_site(cg, mod, s->a));
                } else if (eu_ok_is_none(task_ret_type(cg->cur_native_task))) {
                    /* a bare `return` from a `None ! E` task
                     * (the only union a value-less return can leave) is
                     * `return None`: store the ok union explicitly rather
                     * than lean on the zeroed result slot reading as ok. */
                    cx_push(cg, fn, cx_indent(cg));
                    cx_push(cg, fn, cx_text(cg, "velo__t->velo__result = "));
                    cx_push(
                        cg, fn,
                        lower_eu_return_value(
                            cg, mod, task_ret_type(cg->cur_native_task), NULL));
                    cx_push(cg, fn, cx_text(cg, ";\n"));
                }
                /* Leave EVERY open scope — a return exits them all, innermost
                 * first, each with its own defers ahead of its join, then
                 * the defers below the outermost: the plan's list. */
                emit_async_exit_edge(cg, fn, mod, task, all, state, x);
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cg->implicit_end_label != NULL
                            ? cx_textf(cg, "goto %s;\n", cg->implicit_end_label)
                            : cx_text(cg, "goto velo__terminate;\n"));
            }
            if (nested) {
                cg->tryprop_subst_node = tp_node;
                cg->tryprop_subst_name = tp_name;
            }
            emit_async_call_subst_close(cg);
            continue;
        }
        case CG_STMT_FAIL: {
            /* Outside a `with Domain()`, same reasoning as CG_STMT_RETURN
             * above: no nursery to orphan, so this falls to the ordinary
             * plain-statement path. */
            const velo_lang_exit_t *x = cg_plan_exit(cg, s);
            if (!async_exit_leaves_domain(cg, x, 0)) {
                emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
                continue;
            }
            /* A `fail E(...)` that LEAVES a `with Domain()` — the ERROR twin of
             * the RETURN case above, and emitted here for the same reason: the
             * ORDER is the correctness argument, and the sync lowerer's FAIL
             * arm knows nothing about open scopes. The error VALUE is
             * constructed FIRST (the defers below may mutate
             * what the expression reads); then the plan's list for this
             * ERROR exit (`errdefer` bodies included; exit_plan.h's table),
             * then the jump.
             *
             * THE DEFERS AND JOINS INTERLEAVE PER SCOPE, which is the whole
             * reason this is an edge and not a flag. It also keeps the task
             * CANCELLABLE while it waits: the join here happens BEFORE
             * VELO_TASK_UNWIND_BEGIN, so a `cancel` arriving mid-wait still
             * lands. */
            {
                /* the lazy levels end before the value, as the
                 * RETURN case's. */
                cx_push(cg, fn, cg_gen_frame_levels_end(cg, s));
                cx_push(cg, fn, lower_fail_value_open(cg, mod, s->a));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "velo__t->velo__result = "));
                cx_push(cg, fn, lower_fail_union_expr(cg, mod, s->a));
                cx_push(cg, fn, cx_text(cg, ";\n"));
                cg->indent--;
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "}\n"));
                /* Leave EVERY open scope, innermost first, each with its own
                 * ERROR-exit defers ahead of its join: the plan's list. */
                emit_async_exit_edge(cg, fn, mod, task, all, state, x);
                /* Always velo__terminate, where the RETURN case honours
                 * cg->implicit_end_label. Not an oversight and not a
                 * difference in behaviour: that label exists only for an
                 * implicit owner (is_owner && !task_has_domain), and this
                 * case leaves a Domain — so it is unreachable here. Stated
                 * because a reader comparing the two otherwise-parallel arms
                 * will stop on it. */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "goto velo__terminate;\n"));
            }
            continue;
        }
        case CG_STMT_TRYPROP_ROOT: {
            /* `x = f() !` / `x: T = f() !` / a bare `f() !` whose ERROR edge
             * LEAVES a `with Domain()` — the FAIL case's mechanical twin:
             * hoist the operand union (lower_eu_tryprop_hoist
             * opens the error arm), store the re-wrapped error (the shared
             * lower_eu_rewrap_store — one spelling with the sync preamble),
             * then leave every open scope innermost-first with its
             * ERROR-exit defers ahead of its join, and jump. The joins live
             * INSIDE the error arm — unlike fail, this escape is
             * CONDITIONAL, and the ok path must fall through to the block's
             * own end-join untouched. Outside a `with Domain()` (the plan
             * owes the `!` no join) this needs none of that -- an ordinary
             * sync `!`, which falls to the plain-statement path exactly like
             * CG_STMT_RETURN/CG_STMT_FAIL do above. */
            /* a parking `!` operand (a sync call to a parking
             * task, a fallible park builtin) is parked into a temp first;
             * the rest of this arm then lowers the `!` reading it. */
            bool tp_hoisted =
                emit_async_tryprop_hoist_open(cg, fn, mod, task, s, all, state);
            const velo_ast_node_t *prop = NULL;
            {
                if (s->kind == VELO_AST_TRYPROP) {
                    prop = s;
                } else if (s->kind == VELO_AST_EXPR_STMT && s->a != NULL &&
                           s->a->kind == VELO_AST_TRYPROP) {
                    /* a bare `f(...) !` statement's REAL parser
                     * spelling — every bare expression statement is wrapped
                     * in an EXPR_STMT (parser.c never special-cases
                     * TRYPROP), so the disjunct above is reachable only from
                     * a macro-synthesized tree. lower_eu_tryprop_ok_bind is
                     * still handed @p s (the EXPR_STMT, not s->a) below: its
                     * st->kind dispatch discards for anything but
                     * LET/plain-ASSIGN, so the bare form's ok value is
                     * dropped exactly as the already-admitted bare-TRYPROP
                     * case above drops it. */
                    prop = s->a;
                } else if ((s->kind == VELO_AST_LET ||
                            (s->kind == VELO_AST_ASSIGN &&
                             s->op == VELO_TOK_ASSIGN)) &&
                           s->b != NULL && s->b->kind == VELO_AST_TRYPROP) {
                    prop = s->b;
                }
            }
            const velo_lang_exit_t *x =
                prop != NULL ? cg_plan_exit(cg, prop) : NULL;
            if (prop == NULL || !async_exit_leaves_domain(cg, x, 0)) {
                if (tp_hoisted) {
                    /* The park is already emitted — the plain arm's no-park
                     * belt would see the operand in the AST and refuse. */
                    cx_push(cg, fn, lower_native_stmt(cg, mod, s));
                    emit_async_call_subst_close(cg);
                } else {
                    emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
                }
                continue;
            }
            unsigned k = 0;
            cx_push(cg, fn, lower_eu_tryprop_hoist(cg, mod, prop, &k));
            if (tp_hoisted) {
                emit_async_call_subst_close(cg);
            }
            /* the lazy levels end after the error is taken. */
            cx_push(cg, fn, cg_gen_frame_levels_end(cg, prop));
            cx_push(cg, fn, lower_eu_rewrap_store(cg, mod, k));
            /* Leave EVERY open scope, innermost first, each with its own
             * ERROR-exit defers ahead of its join — the FAIL case's exact
             * sequence (the plan's list), inside the conditional arm. */
            const velo_ast_node_t *rec = cg_exit_rec_enter(cg, prop);
            emit_async_exit_edge(cg, fn, mod, task, all, state, x);
            cg->exit_rec_key = rec;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "goto velo__terminate;\n"));
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
            cx_push(cg, fn, lower_eu_tryprop_ok_bind(cg, mod, s, k));
            continue;
        }
        case CG_STMT_PLAIN: {
            /* `t += f(x)!` and the other nested-`!` statements: one whose
             * `!` leaves a `with Domain()` takes its edge here first. */
            const velo_ast_node_t *tp_node = NULL;
            const char *tp_name = NULL;
            bool nested = emit_async_nested_tryprop_open(
                cg, fn, mod, task, s, all, state, &tp_node, &tp_name);
            emit_async_branch_plain_stmt(cg, fn, mod, task, s, lctx);
            if (nested) {
                cg->tryprop_subst_node = tp_node;
                cg->tryprop_subst_name = tp_name;
            }
            continue;
        }
        }
    }
    /* Restore the enclosing statement's site. The early `return`s above do
     * not: each has just called cg_fail, so nothing more is emitted at all. */
    cg->cur_fault_site = velo_saved_site;
    cg->cur_fault_node = velo_saved_site_node;
    (void)cg_exit_rec_enter(cg, block);
    if (!cg->failed && cg->n_eu_defers > velo_dmark) {
        cx_push(cg, fn,
                lower_eu_defer_bodies_down_to(cg, mod, velo_dmark,
                                              /*error_exit=*/false));
        cg->n_eu_defers = velo_dmark;
    }
    cg->exit_rec_key = velo_saved_rec;
}

/* Lower a park-bearing (or break/continue-bearing) `if`/`elif`/`else` as a
 * manual goto machine so a `sleep` in a branch can be a resume state (a real C
 * `if` cannot be re-entered mid-body), and so a `break`/`continue` in a branch
 * can goto the enclosing loop's label (a real C `if` has no loop to break). The
 * resume label sits INSIDE a branch after the park, so the resume dispatch
 * lands past the cond guard and the sleep return — neither re-runs. Structural
 * labels `if<id>_{else,end}` are their own namespace (not resume states);
 * `*if_seq` numbers them, `*state` numbers the parks. @p lctx (the enclosing
 * loop's break/continue targets) is passed straight through to each branch. */
void
emit_async_if(cg_t *cg, cx_node_t *fn, uint16_t mod,
              const velo_ast_node_t *task, const velo_ast_node_t *st,
              const local_set_t *all, int *state, int *if_seq,
              const loop_ctx_t *lctx)
{
    int id = (*if_seq)++;
    /* A faulted task does not evaluate the condition — see emit_latch_skip_to.
     * To the END label, not the else: a faulted task takes NEITHER arm. */
    char if_end[24];
    snprintf(if_end, sizeof if_end, "_if%d_end", id);
    emit_latch_skip_to(cg, fn, task, if_end);
    /* a parking-call condition is spawned and awaited into a
     * temp first (an elif's at the elif — this function recurses for it). */
    bool hoisted =
        emit_async_call_subst_open(cg, fn, mod, task, st, all, state);
    /* `if f(...)!:` / `if op(...)!:` — park the operand into a
     * temp, emit the `!`'s error edge (a sync `if` has no `!` arm), then test
     * the OK half. */
    if (!hoisted &&
        emit_async_tryprop_hoist_open(cg, fn, mod, task, st, all, state)) {
        unsigned k =
            emit_async_tryprop_edge(cg, fn, mod, task, all, state, st->a);
        emit_async_call_subst_close(cg);
        cg->call_subst_node = st->a;
        cg->call_subst_name = tryprop_ok_name(cg, k);
        hoisted = true;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!("));
    cx_push(cg, fn, lower_native_head_cond(cg, mod, st->a));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    if (hoisted) {
        emit_async_call_subst_close(cg);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_if%d_else;\n", id));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* then-branch */
    emit_async_branch(cg, fn, mod, task, st->b, all, state, if_seq, lctx);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_if%d_end;\n", id));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_if%d_else:;\n", id));
    /* else / elif */
    if (st->c != NULL) {
        if (st->c->kind == VELO_AST_IF) {
            /* an `elif` is recursed into directly, so nothing has
             * pointed the site cursor at ITS node; its condition is a head
             * and must name the elif's own line, not the outer `if`'s. */
            int elif_saved_site = cg->cur_fault_site;
            const velo_ast_node_t *elif_saved_site_node = cg->cur_fault_node;
            if (cg->native_has_fallible) {
                cg->cur_fault_site = cg_fault_site_index(cg, mod, st->c);
                cg->cur_fault_node = st->c;
            } else if (cg->native_depth_fatal) {
                cg->cur_fault_node = st->c; /* the fatal recursion guard's */
                cg->cur_fault_mod = mod;
            }
            emit_async_if(cg, fn, mod, task, st->c, all, state, if_seq, lctx);
            cg->cur_fault_site = elif_saved_site;
            cg->cur_fault_node = elif_saved_site_node;
        } else {
            emit_async_branch(cg, fn, mod, task, st->c, all, state, if_seq,
                              lctx);
        }
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_if%d_end:;\n", id));
}

/* Emit a List[int]-subject arm's TEST in the async goto form: skip to the arm's
 * fail label `velo__match<mid>_a<alab>` unless the pattern holds (a wildcard,
 * a fixed-length sequence whose int-literal elements match, or an or of such
 * sequences: lower_list_seq_cond / lower_list_seq_binds), then bind the
 * element captures, then a SEPARATE guard skip — the guard may read the just-
 * bound captures, so it cannot fold into the length cond. Mirrors the sync
 * lower_list_match_arm in goto shape; the shared epilogue (body + goto end +
 * the fail label) follows in emit_async_match. @p task is the enclosing async
 * task — NULL when called from the generator step machinery (emit_gen_match);
 * a capture stores through lower_match_capture_target either way, which
 * resolves the frame member. */
static void
emit_async_list_arm_test(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task,
                         const velo_ast_node_t *pat,
                         const velo_ast_node_t *guard, unsigned mid,
                         size_t alab)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!("));
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, fn, cx_text(cg, "1"));
    } else {
        cx_push(cg, fn, lower_list_seq_cond(cg, mod, pat, mid));
    }
    cx_push(cg, fn, cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    if (pat->aux != VELO_AST_PAT_WILDCARD) {
        lower_list_seq_binds(cg, mod, fn, pat, mid);
    }
    if (guard != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!("));
        cx_push(cg, fn, lower_native_expr(cg, mod, guard));
        cx_push(cg, fn,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    }
}

/* Emit an ERROR-UNION-subject arm's TEST in the async goto form (mirroring
 * the sync lower_eu_match_arm's tests): an OK arm (capture / wildcard)
 * skips to the fail label when velo__is_err — the capture binds the ok
 * member FIRST, unconditionally like the int arm's capture. That hoist
 * DEVIATES from sync (which binds inside the !is_err block) and is safe
 * because the eu repr is a PLAIN STRUCT holding both members (not a C
 * union) and every eu construction is a designated-initializer compound
 * literal, so the ok member on an error value is ZERO-FILLED (C11
 * 6.7.9p21) — the dead bind copies zero bits into an arm-scoped capture
 * nothing else reads. Do not "fix" the hoist back without restructuring
 * the goto shape. An ERROR arm (a variant, or an or of them) skips unless
 * velo__is_err and the variant tag match (lower_eu_err_cond), then binds the
 * destructured fields from the tagged obj (by position, mirroring the decl's
 * field order exactly as sync does); a literal field sub-pattern is
 * gate-declined (native_eu_pattern_ok) — neither eu emitter tests it. A guard
 * is a separate skip AFTER the binds (it reads them). The capture locals are
 * declared by the ordinary collected-locals machinery and persist across an
 * arm-body park like any async local. */
static void
emit_async_eu_arm_test(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const velo_ast_node_t *pat,
                       const velo_ast_node_t *guard, unsigned mid, size_t alab)
{
    if (pat->aux == VELO_AST_PAT_CAPTURE || pat->aux == VELO_AST_PAT_WILDCARD) {
        if (pat->aux == VELO_AST_PAT_CAPTURE) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, lower_match_capture_target(cg, pat));
            cx_push(cg, fn, cx_textf(cg, " = velo__match%u.velo__ok;\n", mid));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "if (velo__match%u.velo__is_err) "
                         "goto velo__match%u_a%zu;\n",
                         mid, mid, alab));
    } else {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!("));
        cx_push(cg, fn, lower_eu_err_cond(cg, mod, pat, mid));
        cx_push(cg, fn,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
        lower_eu_err_binds(cg, mod, fn, pat, mid);
    }
    if (guard != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!("));
        cx_push(cg, fn, lower_native_expr(cg, mod, guard));
        cx_push(cg, fn,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    }
}

/* Emit a Dict[str,int]-subject arm's TEST in the async goto form: find each
 * mapping key once into an ARM-UNIQUE index temp (velo__mk<mid>_a<alab>_<j> —
 * so two dict arms in one match, sharing mid, don't collide a temp name in the
 * flat, block-less async body), skip to the fail label unless every key is
 * present (and any int-literal values match), then bind the value captures,
 * then a separate guard skip. Mirrors the sync lower_dict_match_arm in goto
 * shape; @p kt is the subject dict's key type (lower_dict_match_find). */
static void
emit_async_dict_arm_test(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task,
                         const velo_ast_node_t *pat,
                         const velo_ast_node_t *guard, unsigned mid,
                         size_t alab, cg_ctype_t dct,
                         const struct velo_lang_type *kt)
{
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg, "if (!(1)) goto velo__match%u_a%zu;\n", mid, alab));
    } else {
        size_t nkeys = pat->items.count / 2;
        for (size_t j = 0; j < nkeys; j++) {
            cx_push(cg, fn, cx_indent(cg));
            char subj[32];
            (void)snprintf(subj, sizeof subj, "velo__match%u", mid);
            cx_push(
                cg, fn,
                cx_textf(cg, "int64_t velo__mk%u_a%zu_%zu = ", mid, alab, j));
            cx_push(cg, fn,
                    lower_dict_match_find(cg, mod, dct, kt,
                                          pat->items.items[2 * j], subj));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!(1"));
        for (size_t j = 0; j < nkeys; j++) {
            cx_push(cg, fn,
                    cx_textf(cg, " && velo__mk%u_a%zu_%zu >= 0", mid, alab, j));
        }
        for (size_t j = 0; j < nkeys; j++) {
            const velo_ast_node_t *vp = pat->items.items[2 * j + 1];
            if (vp->aux == VELO_AST_PAT_LITERAL &&
                native_pattern_lit_dead(vp)) {
                cx_push(cg, fn, cx_text(cg, " && 0")); /* never matches */
            } else if (pattern_is_none_literal(vp)) {
                cx_push(cg, fn, cx_text(cg, " && "));
                cx_node_t *slot = cx_seq(cg);
                cx_push(cg, slot, lower_slot_read_open(cg, mod, vp));
                cx_push(cg, slot,
                        cx_textf(cg,
                                 "velo__match%u->velo__values"
                                 "[velo__mk%u_a%zu_%zu]",
                                 mid, mid, alab, j));
                cx_push(cg, slot, lower_slot_read_close(cg, vp));
                cx_push(cg, fn, lower_none_value_test(cg, vp, slot));
            } else if (vp->aux == VELO_AST_PAT_LITERAL) {
                cx_push(cg, fn,
                        cx_textf(cg,
                                 " && velo__match%u->velo__values"
                                 "[velo__mk%u_a%zu_%zu] == ",
                                 mid, mid, alab, j));
                cx_push(cg, fn, lower_native_expr(cg, mod, vp->a));
            }
        }
        cx_push(cg, fn,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
        for (size_t j = 0; j < nkeys; j++) {
            const velo_ast_node_t *vp = pat->items.items[2 * j + 1];
            if (vp->aux == VELO_AST_PAT_CAPTURE) {
                /* Read the value slot back as its typed value (float
                 * reinterpret, str/struct pointer cast), like the sync dict
                 * arm. */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, lower_match_capture_target(cg, vp));
                cx_push(cg, fn, cx_text(cg, " = "));
                cx_push(cg, fn, lower_slot_read_open(cg, mod, vp));
                cx_push(
                    cg, fn,
                    cx_textf(cg,
                             "velo__match%u->velo__values[velo__mk%u_a%zu_%zu]",
                             mid, mid, alab, j));
                cx_push(cg, fn, lower_slot_read_close(cg, vp));
                cx_push(cg, fn, cx_text(cg, ";\n"));
            }
        }
    }
    if (guard != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!("));
        cx_push(cg, fn, lower_native_expr(cg, mod, guard));
        cx_push(cg, fn,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    }
}

/* The end of the goto-match prologue once the subject temp is filled: the
 * `(void)` that keeps a wildcard-only match warning-clean, or for a
 * `T | None` subject the payload temp. Returns the ctype the arms dispatch
 * on. */
static cg_ctype_t
emit_goto_match_subject_end(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const struct velo_lang_type *opt_payload, bool opt,
                            cg_ctype_t sct, cg_ctype_t pct, unsigned mid)
{
    if (opt) {
        cx_push(cg, fn,
                lower_opt_match_payload(cg, mod, opt_payload, pct, mid));
        return pct;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "(void)velo__match%u;\n", mid));
    return sct;
}

/* The goto-machine match PROLOGUE: the faulted-task skip, then the subject
 * evaluated ONCE into `velo__match<mid>`. Returns the subject's ctype, which
 * every caller needs to pick its arm tests.
 *
 * The subject temp's C type is `int64_t` for an int subject (NULL nominal
 * decl), or `enum <Name>` for an enum subject (nominal_decl supplies the decl,
 * exactly as the sync lower_native_match does). A NULL decl for an enum would
 * deref NULL in emit_enum_cname; the gates' CT_ENUM admission guarantees a
 * non-NULL one, so assert it rather than crash — mirroring the identical guard
 * in lower_native_match.
 *
 * THE SUBJECT MAY ITSELF BE A PARK, in any of FOUR shapes that share one
 * declare-then-fill mechanism, because none of them has a plain C symbol for
 * lower_native_expr to call:
 * - a `tls` row: `match read_tls(c, n):` fills the temp through
 *     emit_async_tls_park_into — the binding form's own emitter — because a
 *     parking registry row's `cname` is NULL;
 * - a SYNC CALL to a parking velo task: `match
 *     read_request_tls(c):` fills it through lower_native_async_call_root +
 *     emit_async_await_park_into — the LET form `x = f(...)`'s own two halves
 *     — because such a callee lowers only as a state-machine run_fn;
 * - a socket-park builtin: `match sock_read(c, n):` /
 *     `match accept(l):` / `match sock_recv(c):` fill the temp through
 *     emit_async_socket_read_park_into / emit_async_socket_accept_timeout_
 *     park_into / emit_async_socket_park_into — the SAME split the LET/ASSIGN
 *     binding dispatch (below in this file) already makes between sock_read,
 *     accept (error-union results, an optional timeout) and sock_recv —
 *     because a socket-park registry row's `cname` is
 *     NULL for the identical structural reason a `tls` row's is;
 * - a channel `recv`: `match recv(ch):` fills it through
 *     emit_async_recv_park_into (cond == NULL, body == NULL: the hoisted
 *     STANDALONE shape, never the recv-LOOP one — the `match` itself may
 *     still sit inside an enclosing `for`/`while`, each iteration building
 *     its own fresh temp) — because `recv` is bespoke chan machinery with
 *     no C call form at all, hoisted or not.
 * A `match await h:` scrutinee needs NONE of this: it rides the SEPARATE
 * expression-position-await machinery (domain_await_expr_ok /
 * stmt_await_expr_decode), which substitutes the awaited value into the
 * whole statement BEFORE this function ever sees it, so `st->a` there is
 * already a plain (scalar) expression by the time emit_goto_match_subject
 * runs.
 * Only the TASK machine can host any of the four (the generator step fn
 * reserves no resume states), so the extra @p task / @p all / @p state are
 * NULL from emit_gen_match and every hoist fails loudly there.
 *
 * Shared by BOTH goto machines (emit_async_match in a task's state machine,
 * emit_gen_match in a generator's step fn) — see emit_goto_match_arm_test. */
cg_ctype_t
emit_goto_match_subject(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        unsigned mid, const local_set_t *all, int *state)
{
    const velo_ast_node_t *subj_decl = nominal_decl(st->a->rtype);
    cg_ctype_t sct = ctype_of(st->a);
    assert(sct != CT_ENUM || subj_decl != NULL);
    /* A `T | None` subject fills `velo__mopt<mid>` instead, and its payload
     * temp `velo__match<mid>` follows (lower_opt_match_payload); the arms
     * dispatch on the payload's ctype. */
    const struct velo_lang_type *opt_payload = NULL;
    cg_ctype_t pct = sct;
    bool opt = cg_match_opt_subject(st->a, &opt_payload, &pct);
    const char *tname = opt ? "velo__mopt" : "velo__match";
    /* Before the SCRUTINEE is evaluated: it reads locals like any condition,
     * and a faulted task must not look at them (emit_latch_skip_to). */
    char m_end[32];
    snprintf(m_end, sizeof m_end, "match%u_end", mid);
    emit_latch_skip_to(cg, fn, /*task=*/NULL, m_end);
    bool parks = match_subject_park_kind(cg, mod, st) != VELO_NAT_PARK_NONE;
    /* the OTHER hoisted subject — a sync call to a parking velo
     * task, which has no plain C symbol for the same structural reason a
     * `tls` row has none. Mutually exclusive with `parks` (a `tls` row is not
     * a velo task), and it takes the identical declare-then-fill shape below.
     */
    bool call_hoist = hoisted_async_call_ok(cg, mod, st);
    /* the remaining syntactic park builtins, hoisted the SAME
     * way -- neither has a plain C symbol either (a socket park's registry
     * row has no `cname`; `recv` is bespoke chan machinery, not a call at
     * all in C). Both are mutually exclusive with `parks` / `call_hoist`: a
     * socket-park / `recv` callee is never a `tls` row or a user task. */
    bool sock_park_hoist = node_is_socket_park(st->a);
    bool recv_hoist = node_is_chan_recv(st->a);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, subj_decl, NULL,
                         st->a->rtype, (int)sct, NULL));
    if (!parks && !call_hoist && !sock_park_hoist && !recv_hoist) {
        cx_push(cg, fn, cx_textf(cg, "%s%u = ", tname, mid));
        cx_push(cg, fn, lower_native_expr(cg, mod, st->a));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, lower_native_head_leave(cg, mod, st->a));
        return emit_goto_match_subject_end(cg, fn, mod, opt_payload, opt, sct,
                                           pct, mid);
    }
    /* A PARKING SUBJECT: the temp is DECLARED here and FILLED by
     * the park walker, which is the whole of the fix. A `tls` operation has no
     * plain C symbol -- its registry row's `cname` is NULL -- so
     * lower_native_expr had nothing to call and dereferenced that NULL; what
     * it needs instead is emit_async_tls_park_into, the same emitter the
     * `x = <op>(...)` binding goes through, pointed at this temp.
     *
     * THE DECLARATION CARRIES NO INITIALISER, and a resume `goto` from the
     * dispatch lands on the park's own label BELOW it. Jumping over an
     * uninitialised declaration is well defined in C; jumping over an
     * initialised one would merely skip the initialisation, which is why the
     * non-parking arm above keeps its `= <expr>` and this one does not.
     *
     * NO PERSISTENCE, deliberately: the resume re-enters AT the park and the
     * assignment happens after it, in the same re-entry, so the temp is never
     * live across a suspension -- exactly the property this function's own
     * header comment already relies on for the arm tests ("the subject temp is
     * read only pre-park"). A park inside an arm BODY resumes past all of
     * this, as it always did.
     *
     * The GENERATOR machine passes a NULL @p state: its step fn reserves no
     * resume states, so it cannot host a park. native_gen_match_ok refuses
     * EITHER hoisted subject (it keeps the bare native_expr_ok test), so this
     * is the gate/emitter drift guard for both, not a reachable path -- loud,
     * never silent. */
    cx_push(cg, fn, cx_textf(cg, "%s%u;\n", tname, mid));
    if (state == NULL || task == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "a hoisted `match` subject has no resume state here");
        return sct;
    }
    /* 11 chars + at most 10 digits of a uint32_t + NUL = 22 <= 32, so this
     * cannot truncate; the clamp keeps cx_intern from ever copying past dbuf
     * if the spelling grows. */
    char dbuf[32];
    int dn = snprintf(dbuf, sizeof dbuf, "%s%u", tname, mid);
    uint32_t dlen = (dn > 0 && (size_t)dn < sizeof dbuf) ? (uint32_t)dn : 0;
    /* cx_text BORROWS; the park emitter holds the pointer until the tree is
     * written, so the name has to outlive this frame. */
    const char *dest = cx_intern(cg, dbuf, dlen);
    if (call_hoist) {
        /* THE SYNC-CALL-TO-ASYNC SUBJECT: the two halves the LET
         * form `x = f(...)` goes through, pointed at this temp — spawn the
         * callee into the synthetic future (lower_native_async_call_root, the
         * ONE spelling of that spawn), then the await park reads the settled
         * result in. Nothing about the shape is re-decided here; the whole of
         * the difference from the binding is WHERE the result lands, which is
         * why emit_async_await_park_into takes a destination rather than this
         * site taking a copy of the five payload reads.
         *
         * The future temp is keyed on the CALL SITE plus its occurrence
         * within the task (inline_discard_call_key's own doc has the full
         * argument for why the callee's bare name alone is not enough, and why
         * a macro expansion means the call site alone still is not), @p st
         * itself being the MATCH node — collect_spawn_futures's
         * hoisted_async_call_ok branch keys its registration on that SAME node,
         * so a name that exists here exists as a member (a non-IDENT callee is
         * refused at the gate, where there would be no key at all). */
        const velo_ast_node_t *call = st->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km = inline_discard_call_key(cg, mod, task->b, call->a, st, key,
                                         sizeof key);
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m =
            (km > 0 && (size_t)km < sizeof key)
                ? inline_spawn_future_name(key, (uint32_t)km, ftmp, sizeof ftmp)
                : -1;
        if (m <= 0 || (size_t)m >= sizeof ftmp) {
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "a `match` subject call's future temp name is too long");
            return sct;
        }
        const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
        cx_push(cg, fn,
                lower_native_async_call_root(cg, mod, call, fdup, (uint32_t)m));
        emit_async_await_park_into(cg, fn, mod, task, dest, /*bind=*/NULL,
                                   /*nm=*/NULL, /*nl=*/0, sct, subj_decl,
                                   st->a->rtype, fdup, (uint32_t)m, all, state,
                                   /*registry_park=*/false, call,
                                   CG_AWAIT_SYNC_CALL);
        return emit_goto_match_subject_end(cg, fn, mod, opt_payload, opt, sct,
                                           pct, mid);
    }
    if (parks) {
        emit_async_tls_park_into(cg, fn, mod, task, st, st->a, dest,
                                 /*nm=*/NULL, /*nl=*/0, all, state);
    } else if (sock_park_hoist) {
        /* `match accept(...):`, `match sock_read(...):`,
         * `match sock_write(...):`, `match connect(...):` -- the emitter the
         * `x = <park>` binding goes through, pointed at the match's temp. */
        emit_async_socket_park_any_into(cg, fn, mod, task, st, st->a, dest,
                                        /*nm=*/NULL, /*nl=*/0, all, state);
    } else {
        assert(recv_hoist);
        /* `match recv(ch):` — the STANDALONE shape (cond ==
         * NULL, body == NULL: the recv-LOOP shape's own `while`, never a
         * `match`), always a fresh " = " into the temp (never `+=`/`-=`,
         * which only an ASSIGN target can spell). */
        emit_async_recv_park_into(cg, fn, mod, task, /*cond=*/NULL, st, st->a,
                                  /*body=*/NULL, dest, /*nm=*/NULL, /*nl=*/0,
                                  /*opstr=*/" = ", /*discard=*/false, all,
                                  state, /*closed_end=*/NULL);
    }
    return emit_goto_match_subject_end(cg, fn, mod, opt_payload, opt, sct, pct,
                                       mid);
}

/* One ARM's pattern + guard test in the goto form: skip to the arm's fail label
 * `velo__match<mid>_a<alab>` unless the pattern (and then the guard) holds,
 * binding whatever captures the pattern names on the way.
 *
 * Per subject: an INT/FLOAT/BOOL/ENUM capture binds the whole subject then a
 * shared `velo__match == <member>` cond (enum members lower as expressions); a
 * STR uses lower_str_pattern_cond (velo_cgstr_eq value-compare, no capture); a
 * LIST / DICT / ERROR-UNION delegates to emit_async_{list,dict,eu}_arm_test
 * (length / key-find / tag cond + element/value/field binds), mirroring the
 * sync lower_{list,dict,eu}_match_arm. A whole capture over a LIST / TUPLE /
 * DICT subject takes the scalar bind-then-guard tail. A `T | None` subject @p
 * subj tests presence first (velo_ast_pattern_unwraps /
 * velo_ast_pattern_is_none), and @p sct is then its payload's ctype.
 *
 * THE ONE COPY OF THE PER-SUBJECT DECISION, read by both goto machines
 * (emit_async_match, emit_gen_match). Written twice it is exactly the drift
 * shape this codebase keeps paying for: the two would agree until one subject
 * kind was widened. It also fixes the gates' obligation in one place — a
 * subject or pattern either machine's gate admits must have an arm HERE, which
 * is why native_gen_match_ok's subject/pattern half is native_async_match_ok's
 * verbatim. */
void
emit_goto_match_arm_test(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task,
                         const velo_ast_node_t *subj,
                         const velo_ast_node_t *pat,
                         const velo_ast_node_t *guard, cg_ctype_t sct,
                         unsigned mid, size_t alab)
{
    /* A dead literal arm (native_match_arm_dead) never matches: jump past
     * it. Its body still lowers, so its resume labels stay defined. */
    if (native_match_pat_dead(pat)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "goto velo__match%u_a%zu;\n", mid, alab));
        return;
    }
    /* A `T | None` subject (velo__mopt<mid>, its payload velo__match<mid>):
     * an unwrapping arm is the payload's own test behind a presence test;
     * `case None:` tests absence; `_` / a whole capture test nothing. */
    const struct velo_lang_type *opt_payload = NULL;
    cg_ctype_t payload_ct = sct;
    if (cg_match_opt_subject(subj, &opt_payload, &payload_ct)) {
        bool niche = opt_payload->nullable;
        if (velo_ast_pattern_unwraps(pat)) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (!("));
            cx_push(cg, fn, opt_presence_cond(cg, mid, niche, true));
            cx_push(cg, fn,
                    cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
        } else {
            if (cg_opt_arm_takes_whole(pat) &&
                pat->aux == VELO_AST_PAT_CAPTURE) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, lower_match_capture_target(cg, pat));
                cx_push(cg, fn, cx_textf(cg, " = velo__mopt%u;\n", mid));
            }
            /* One test, always emitted: it keeps the arm's fail label
             * referenced. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (!("));
            cx_push(cg, fn,
                    velo_ast_pattern_is_none(pat)
                        ? opt_presence_cond(cg, mid, niche, false)
                        : cx_text(cg, "1"));
            if (guard != NULL) {
                cx_push(cg, fn, cx_text(cg, " && ("));
                cx_push(cg, fn, lower_native_expr(cg, mod, guard));
                cx_push(cg, fn, cx_text(cg, ")"));
            }
            cx_push(cg, fn,
                    cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
            return;
        }
    }
    if (cg_match_whole_capture(pat, sct)) {
        sct = CT_INT; /* the bind-then-guard tail below */
    }
    if (sct == CT_LIST_I64) {
        emit_async_list_arm_test(cg, fn, mod, task, pat, guard, mid, alab);
        return;
    }
    if (sct == CT_ERRUNION) {
        emit_async_eu_arm_test(cg, fn, mod, task, pat, guard, mid, alab);
        return;
    }
    if (sct == CT_DICT_SI || sct == CT_DICT_II || sct == CT_DICT_STRUCT) {
        const struct velo_lang_type *dt =
            tsubst_resolve(opt_payload != NULL ? opt_payload : subj->rtype);
        emit_async_dict_arm_test(cg, fn, mod, task, pat, guard, mid, alab, sct,
                                 dt != NULL ? dt->key : NULL);
        return;
    }
    if (sct == CT_SUM || sct == CT_PROTOCOL || sct == CT_STRUCT) {
        cx_push(cg, fn,
                lower_goto_any_arm_test(cg, mod, pat, guard, mid, alab,
                                        sct != CT_STRUCT));
        return;
    }
    if (sct == CT_TUPLE) {
        cx_push(cg, fn,
                lower_goto_tuple_arm_test(cg, mod, pat, guard, mid, alab));
        return;
    }
    bool scalar = sct == CT_INT || sct == CT_FLOAT || sct == CT_BOOL ||
                  sct == CT_ENUM || sct == CT_STRING;
    assert(scalar && "cg_goto_match_subject_ok names this subject ctype");
    if (!scalar) {
        cg_fail(cg, pat, VELO_CG_UNSUPPORTED,
                "a goto-form match over this subject type has no arm test");
        return;
    }
    /* A capture binds the whole subject (int/enum/str, or a whole
     * list/tuple/dict) before the guard, which may read it. Then one guarded
     * cond: a str subject
     * compares by value (velo_cgstr_eq), int/enum by `==`. */
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, lower_match_capture_target(cg, pat));
        cx_push(cg, fn, cx_textf(cg, " = velo__match%u;\n", mid));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!("));
    cx_push(cg, fn,
            sct == CT_STRING ? lower_str_pattern_cond(cg, mod, pat, mid)
                             : lower_int_pattern_cond(cg, mod, pat, mid));
    if (guard != NULL) {
        cx_push(cg, fn, cx_text(cg, " && ("));
        cx_push(cg, fn, lower_native_expr(cg, mod, guard));
        cx_push(cg, fn, cx_text(cg, ")"));
    }
    cx_push(cg, fn, cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
}

/* Lower a park-bearing `match` over a subject cg_goto_match_subject_ok names
 * as a goto machine so an arm BODY can hold a park (a real C
 * switch/if cannot be re-entered mid-body). The subject is evaluated once into
 * velo__match<mid>; each arm tests its pattern + guard and on no-match jumps to
 * the next arm. A matched arm's body is walked by emit_async_branch (its parks
 * become resume states) and jumps to the end.
 *
 * On resume, the dispatch lands INSIDE a matched arm's body, PAST the subject
 * eval and every arm test — harmless because the subject temp (and the dict
 * find temps) are read only pre-park and every capture is a persisted local
 * restored before dispatch (the same skip-the-setup idiom the loops rely on).
 * The subject temp + labels use cg->match_seq (build order == serialize order),
 * exactly like the sync lower_native_match; a wildcard/capture arm's cond is
 * `1`, and the `(void)` cast keeps a wildcard-only match warning-clean.
 *
 * The subject eval and the per-arm tests are emit_goto_match_{subject,arm_test}
 * — shared with the generator step fn's emit_gen_match, which differs from this
 * only in which walker runs an arm body.
 *
 * @p lctx THREADS INTO EACH ARM BODY, as in `select`'s arms: a break/continue
 * in an arm resolves to
 * the enclosing loop's goto labels exactly as one directly in the loop body
 * would, and emit_async_branch's own RETURN/FAIL/`!` arms (unconditional,
 * keyed on the escape's exit-plan entry alone) already emit the Domain's
 * drain-join for an escape wherever the walker reaches it, an arm body
 * included. No loop gate boxes a match-arm
 * jump (plan_jump_leaves_defer declines only a jump leaving a defer
 * body): a `lctx` this function receives NULL is a
 * gate-guaranteed impossibility from a loop, but domain_await_expr_ok's
 * `match await f:` path
 * calls this with whatever `lctx` its own enclosing statement had — NULL
 * outside any loop, same as an ordinary Domain-body statement. */
void
emit_async_match(cg_t *cg, cx_node_t *fn, uint16_t mod,
                 const velo_ast_node_t *task, const velo_ast_node_t *st,
                 const local_set_t *all, int *state, int *if_seq,
                 const loop_ctx_t *lctx)
{
    unsigned mid = cg->match_seq++;
    cg_ctype_t sct =
        emit_goto_match_subject(cg, fn, mod, task, st, mid, all, state);
    for (size_t i = 0; i < st->items.count; i++) {
        const velo_ast_node_t *arm = st->items.items[i];
        emit_goto_match_arm_test(cg, fn, mod, task, st->a, arm->a, arm->b, sct,
                                 mid, i + 1);
        emit_async_branch(cg, fn, mod, task, arm->c, all, state, if_seq, lctx);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "goto velo__match%u_end;\n", mid));
        cx_push(cg, fn, cx_textf(cg, "velo__match%u_a%zu:;\n", mid, i + 1));
    }
    emit_match_dead_edge(cg, fn, st);
    cx_push(cg, fn, cx_textf(cg, "velo__match%u_end:;\n", mid));
}
