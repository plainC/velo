/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_census.c
 * @brief C backend, async lowering: the park census, latch guards and naming.
 *
 * The park and resume-state census (native_block_park_count and its
 * Domain-escape counts, native_async_state_count), the latch-guard and
 * fault-bail emitters, and the async task and run_fn names.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/cancel_plan.h" /* the cancel plan */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_USER_PREFIX (the entry's fixed
                                 name, which @abi does not move) */
#include "velo/lang/native.h"

/* ========================================================================== */
/* Native async lowering (slice 1): `sleep` / `with Domain()` / `spawn`. */
/*                                                                             */
/* An async task lowers to a Velo state-machine run_fn (not a plain function):
 */
/* one resume state per park point. `main` becomes a messaging-tier Domain */
/* owner embedding a velo_nursery_t; a spawned task becomes a suspending child.
 */
/* Lower a suspending task to a native C state machine (park/resume mechanics)
 */
/* scalars (the async path is gated to pure int/float/bool programs — no arena/
 */
/* file/print/fallible machinery yet). See docs/structured-concurrency.md and */
/* the proven nursery pattern in tests/integration/test_nursery_system.c. */
/* ========================================================================== */

static int native_block_park_count(const cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *block);

/* Park points inside a `with Domain()` block: the body's parks (await / select
 * / sleep, through any if/loops — the same walk emit_async_branch does) plus
 * the final drain-join. */
/* How many `return` statements @p node's subtree contains. Each one the
 * Domain-body walker reaches emits a drain-join of its own, so the park count
 * must include them — exactly, not approximately. Why the whole subtree is the
 * right set today, and what would break that, is in native_domain_park_count.
 */
/* Break/continue statements in a Domain body that ESCAPE it — i.e. whose
 * target loop is the one OUTSIDE the block. Each emits a drain-join, so the
 * park count must include them.
 *
 * Exactness has TWO halves, and only one is visible here. This function models
 * the emitter's `!lctx->in_domain` test structurally, by not descending into a
 * nested FOR/WHILE — a break inside one targets THAT loop, stays in the block,
 * and emits no join. The other half is WALKER REACHABILITY: every container
 * whose break this counts but the walker never reaches must make its
 * enclosing loop decline — that is the exit plan's one
 * unthreaded edge, a jump leaving a defer body (plan_jump_leaves_defer,
 * codegen_gate_park.c), plus a jump from a SYNC-lowered loop that leaves the
 * Domain (sync_region_jump_owes_join: its join is a park the sync lowering
 * cannot host). See native_domain_park_count. */

/* True when @p node's subtree DECLARES a loop labelled @p label — used only
 * to answer "does this label resolve to a loop still inside the domain"
 * below. FOR/WHILE's own label field, not the checker's resolution (which
 * this backend re-derives structurally, the same posture as every other
 * gate/count predicate in this file). */
typedef struct {
    const char *label;
    uint32_t label_len;
} subtree_declares_label_q_t;

static velo_ast_visit_t
subtree_declares_label_visit(const velo_ast_node_t *node, void *ctx)
{
    const char *label = ((subtree_declares_label_q_t *)ctx)->label;
    uint32_t label_len = ((subtree_declares_label_q_t *)ctx)->label_len;
    if (label == NULL) {
        return VELO_AST_VISIT_SKIP;
    }
    if ((node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) &&
        node->label != NULL && node->label_len == label_len &&
        memcmp(node->label, label, label_len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_declares_label(const velo_ast_node_t *node, const char *label,
                       uint32_t label_len)
{
    subtree_declares_label_q_t q = {label, label_len};
    return velo_ast_visit(node, subtree_declares_label_visit, &q);
}

struct domain_escapes {
    const velo_ast_node_t *domain_body;
    int n;
};

/* The walk's tag is 1 once the walk has passed through a loop DECLARED
 * inside the domain body (node_count_nested_domain_escapes' half). */
static void
domain_escapes_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                    uintptr_t tag, void *ctx)
{
    struct domain_escapes *e = ctx;
    if (node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) {
        if (tag == 0 || (node->text != NULL &&
                         !subtree_declares_label(e->domain_body, node->text,
                                                 node->text_len))) {
            e->n++;
        }
        return;
    }
    if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        velo_ast_walk_push(w, node->kind == VELO_AST_FOR ? node->c : node->b,
                           1);
        return;
    }
    velo_ast_walk_push_children(w, node, tag);
}

/* The NESTED half of node_count_domain_loop_escapes below: @p node has
 * already been reached through at least one loop DECLARED
 * inside @p domain_body, so an UNNAMED break/continue found here targets
 * that loop (stays inside the domain, never counted) — only a NAMED one
 * that resolves to something outside @p domain_body still escapes. */
static int
node_count_nested_domain_escapes(const velo_ast_node_t *node,
                                 const velo_ast_node_t *domain_body)
{
    struct domain_escapes e = {domain_body, 0};
    if (node != NULL) {
        (void)velo_ast_walk(node, 1, domain_escapes_step, &e);
    }
    return e.n;
}

/* found by PLANTING (a real `assert(!state_drift)` abort,
 * not reasoning) on the first admitted shape that put a NAMED continue
 * inside a nested `for`/`while` within a `with Domain()` block, targeting a
 * loop OUTSIDE the domain. A "stop descending at a nested FOR/WHILE, its
 * break/continue targets IT" rule (correct for an UNNAMED one — see
 * node_count_nested_domain_escapes) would UNDER-count that escape by one:
 * emit_async_exit_edge allocates one
 * resume state for it regardless of how many loop levels it is nested
 * beneath (this function's own doc — "an escape nested N deep is counted
 * once per enclosing scope" — describes DOMAIN nesting depth, not loop
 * nesting depth, and the two are independent axes), so a count that missed
 * the crossings a nested-loop search would find aborts release-safely via
 * `state_drift` instead (CLAUDE.md: the check is one-sided, UNDER only).
 * @p node is
 * walked from `with->b` (the domain body, unchanged from every existing
 * call site) and is ALSO the fixed root @p domain_body every label in the
 * walk resolves against. */
static int
node_count_domain_loop_escapes(const velo_ast_node_t *node,
                               const velo_ast_node_t *domain_body)
{
    /* A FOR/WHILE's OWN unnamed break/continue targets IT, staying inside
     * the domain; a NAMED one nested inside it may still escape, so the walk
     * keeps looking below it, but only for a label match. A break/continue
     * reached UN-NESTED (no loop between here and the domain body's own
     * reach) always escapes: nothing declared so far could be its target. */
    struct domain_escapes e = {domain_body, 0};
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, domain_escapes_step, &e);
    }
    return e.n;
}

/* Escapes that emit the enclosing block's drain-join on their way out: a
 * `return`, and since the error edge landed, a `fail`. ONE function over both
 * kinds rather than a term each, because they are counted for the identical
 * reason and emit the identical join — two functions summed at the call site
 * is a term someone adds an emitter arm without, and an under-count desyncs
 * every resume state after it.
 *
 * ADDING A KIND HERE IS HALF THE CHANGE. The count is exact only because the
 * GATES decline every escape the walker cannot reach, so a new kind must be
 * added to stmt_has_joining_escape (node_has_escape before it)
 * in the SAME commit — domain_branch_plain_stmt_ok's
 * fall-through above all (select arms route through it since the arm
 * unification retired native_arm_body_ok's own escape guard). Adding FAIL
 * here while the arm guard still read node_has_return made a `fail` in a
 * select arm count a join nobody emits, and `--emit-c` aborted on the
 * park-count assert. `!` (TRYPROP) has its kind below — its
 * walker arm, this kind, and the gate guards moved together, as this
 * paragraph demands. */
static velo_ast_visit_t
node_count_escape_joins_visit(const velo_ast_node_t *node, void *ctx)
{
    /* `!` (TRYPROP): its error edge joins exactly as fail's does. The
     * whole-subtree trust stands: buried TRYPROPs are declined by the same
     * stmt_has_joining_escape guards that fence buried fail/return
     * (domain_branch_ok's fall-through), so every counted one is
     * walker-reachable. */
    if (node->kind == VELO_AST_RETURN || node->kind == VELO_AST_FAIL ||
        node->kind == VELO_AST_TRYPROP) {
        (*(int *)ctx)++;
    }
    return VELO_AST_VISIT_DESCEND;
}

static int
node_count_escape_joins(const velo_ast_node_t *node)
{
    int n = 0;
    (void)velo_ast_visit(node, node_count_escape_joins_visit, &n);
    return n;
}

/* The nursery slot the statement being emitted RIGHT NOW lowers against: the
 * innermost open `with Domain()` scope, or 0 outside any.
 *
 * A NAMED PREDICATE because four emitter sites ask it — the two spawn forms
 * (owner-child and plain), the module spawn, and `d.cancel()` — and a
 * condition inlined at several sites on the same axis is a drift waiting to
 * happen: the compiler cannot catch two copies that disagree, and there is
 * nothing to drift if there is one copy.
 *
 * Outside every Domain it is the IMPLICIT nursery of a task whose async-call
 * root stands there (task_implicit_nursery_slot). */
int
cg_current_nursery_slot(const cg_t *cg)
{
    return cg->n_domain_marks > 0 ? cg->n_domain_marks - 1
                                  : cg->implicit_nursery_slot;
}

static int
native_domain_park_count(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *with)
{
    /* +1 for the fall-through drain-join, +1 for every `return` that ESCAPES
     * the block, since each emits its own drain-join (emit_async_branch).
     *
     * THIS COUNT AIMS AT EXACT, and the live check is ONE-SIDED:
     * emit_native_async_run's drift check is `count < state + 1` (see its
     * comment — an over-count only makes the VELO_CG_MAX_TASK_STATES gate
     * conservative, an under-count is the refusable direction). Exactness
     * is still the target because a habitual over-count erodes the ceiling;
     * the dispatch/labels cannot desync either way — the dispatch is built
     * from the walk's own counter.
     *
     * Walking the WHOLE subtree is exact only because every escape it counts
     * that the walker does NOT reach is gate-declined. THREE guards carry
     * that since the select-arm unification (its arms are walker-reachable
     * now — lower_native_select threads bodies through emit_async_branch
     * with lctx, so arm escapes are counted AND emitted, agreement by
     * construction), and all three are load-bearing:
     *   - domain_branch_plain_stmt_ok's stmt_has_joining_escape (a buried
     *     `fail` / `return` / `!` the exit plan says leaves the Domain, in
     *     a statement the walker hands whole to the sync lowerer — a
     *     park-free `if` / `match` holding one is WALKED, and so is a loop
     *     that lowers resumably, so its escape is counted AND emitted) —
     *     select arms route
     *     THROUGH domain_branch_ok (native_arm_body_ok) whole — the return
     *     fence was lifted jointly with the VM's;
     *   - a `return` in a loop body: walker-reachable in every loop gate
     *     (the coop gates' `!node_has_return(body)`,
     *     the last of the three, went — the coop body is emit_async_branch);
     *   - the break/continue term: plan_jump_leaves_defer (a jump leaving a
     *     defer body, the one edge no walker threads) and
     *     sync_region_jump_owes_join (a jump from a sync-lowered loop that
     *     leaves the Domain). History: SELECT's arms were taught to recurse
     *     TOGETHER with the emitter threading — teaching the gate alone,
     *     with lower_native_select still lctx-less, was MEASURED to abort
     *     `--emit-c` on a legal program: a count with no emitter.
     *
     * The retired arm guard was not hypothetical bookkeeping: while
     * lower_native_select took no lctx, a `fail` in a `case` or `timeout`
     * arm counted a join nobody could emit — aborting `--emit-c` on a legal
     * program. A guard drifting behind the count is this term's
     * characteristic failure, and it is why adding a kind above says to
     * change both together. A nested Domain remains the other hazard.
     *
     * Admitting any of these — a return buried in a park-free `if`, a break in
     * a select arm — means counting only walker-REACHABLE escapes instead. */
    return native_block_park_count(cg, mod, with->b) + 1 +
           node_count_escape_joins(with->b) +
           node_count_domain_loop_escapes(with->b, with->b);
}

/* Parks a park-bearing `if` contributes: the sleeps in its branches, recursing
 * through elif / a nested if. Mirrors emit_async_if's park-walk. */
static int
native_if_park_count(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    int p = native_block_park_count(cg, mod, n->b); /* then */
    /* a hoisted parking-call CONDITION is one more resume state
     * (the spawn mints, the immediate await parks), emitted ahead of the
     * branch — and an elif's own, by the recursion below, at the elif. */
    if (hoisted_async_call_ok(cg, mod, n) ||
        stmt_tryprop_park_prop(cg, mod, n) != NULL) {
        p++; /* or a `!`-propagated parking condition */
    }
    if (n->c != NULL) {
        p += n->c->kind == VELO_AST_IF
                 ? native_if_park_count(cg, mod, n->c)     /* elif */
                 : native_block_park_count(cg, mod, n->c); /* else */
    }
    return p;
}

/* Parks a block's statements contribute — one resume state per `sleep`,
 * `await`, `select` (plus its arm bodies' parks), standalone or loop `recv`
 * (plus a park per bounded send in the loop tail), bounded `send`, and
 * socket park; a nested `if`/`match`/Domain recurses; a `spawn` mints a
 * future (0 parks). Mirrors emit_async_branch's park-walk. Used for an if
 * branch, a coop loop body, and the Domain body.
 *
 * classify_async_stmt names WHICH shape a statement is; the
 * ARITHMETIC below (0, 1, or a sub-count) is this function's own, exactly as
 * it was before -- most cases just move the existing `p++`/recursion under a
 * `case` with no change to what they compute. The switch has NO `default:`
 * (cg_stmt_shape_t's own doc), so a shape with no case here would fail the
 * BUILD, not silently under-count into the state_drift assert this
 * function's header already warns about.
 *
 * TWO cases need MORE than their shape alone to answer, because
 * classify_async_stmt's shapes are coarser than this function's own
 * arms in exactly two spots — both already documented at the classifier's
 * own definition:
 *   - CG_STMT_TRYPROP_ROOT covers `x = f() !` for ANY callee f, matching
 *     domain_branch_ok's own TRYPROP-root admission (it never asks whether
 *     f is async); this function has no plain
 *     "TRYPROP-root" arm -- only a park for the narrower case where
 *     the wrapped callee IS an async user task, buried inside its LET/ASSIGN
 *     and EXPR_STMT arms. Replicated here by re-decoding which of the
 *     TRYPROP shapes matched and testing the wrapped callee, exactly as
 *     those two arms did.
 *   - CG_STMT_CHAN_SEND covers every send; only a BOUNDED one parks
 *     (stmt_is_bounded_send_park, which this function
 *     tests independently of any send-specific arm). */
static int
native_block_park_count(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *block)
{
    if (block == NULL) {
        return 0;
    }
    int p = 0;
    for (size_t i = 0; i < block->items.count; i++) {
        const velo_ast_node_t *s = block->items.items[i];
        switch (classify_async_stmt(cg, mod, s)) {
        case CG_STMT_RETURN:
            /* A return escapes (its joins are counted by
             * node_count_escape_joins, not here) — but a hoisted parking-call
             * VALUE (`return f(...)`) parks once first. */
            if (hoisted_async_call_ok(cg, mod, s) ||
                stmt_tryprop_park_prop(cg, mod, s) != NULL) {
                p++; /* or a `return op(...)!` */
            }
            continue;
        case CG_STMT_PASS:
        case CG_STMT_BREAK_CONTINUE:
        case CG_STMT_CANCEL:
        case CG_STMT_FAIL:
        case CG_STMT_SPAWN_BIND:
        case CG_STMT_CHAN_CLOSE:
        case CG_STMT_CHAN_REPLY:
            /* None of these park: PASS/break/continue/cancel do nothing;
             * fail escapes (counted by node_count_escape_joins, not here); a
             * bare spawn only mints a future; close never parks whatever the
             * channel's bound. */
            continue;
        case CG_STMT_SLEEP:
            p++;
            continue;
        case CG_STMT_SELECT:
            /* The select's own re-polling park, PLUS every arm body's parks
             * (the arm unification: bodies lower through the walker, so
             * their parks are real resume states — this count mirrors the
             * emitter exactly, as the if/match arms below do). */
            p++;
            for (size_t a = 0; a < s->items.count; a++) {
                /* Every item is CASE or TIMEOUT with its body in ->b — any
                 * other kind is refused by native_select_ok's else arm. */
                p += native_block_park_count(cg, mod, s->items.items[a]->b);
            }
            continue;
        case CG_STMT_WITH_DOMAIN:
            p += native_domain_park_count(cg, mod, s); /* body + drain-join */
            continue;
        case CG_STMT_BLOCK:
            /* a desugared BLOCK (with-file or
             * destructuring-unpack, see domain_branch_ok's BLOCK arm,
             * codegen_gate_domain.c) spliced in as its own statement — recurse
             * the SAME as domain_branch_ok / emit_async_branch now do, or a
             * park buried inside it (`with open(p)! as f: h = spawn x()
             * inside d; await h`) is invisible to this STATEMENT-KIND walk
             * and under-counts, which is exactly the state_drift assert in
             * emit_native_async_run this function's own header warns about.
             * The BLOCK itself is never a park (only its own contents can
             * be), so no +1 here — unlike WITH just above, which adds its
             * own drain-join park too. */
            p += native_block_park_count(cg, mod, s);
            continue;
        case CG_STMT_IF:
            p += native_if_park_count(cg, mod, s);
            continue;
        case CG_STMT_LOOP_COOP:
            /* a nested coop loop: its budget-yield state + any body parks
             * (+ a channel `for`'s loop-head park) */
            p += 1 + native_block_park_count(
                         cg, mod, s->kind == VELO_AST_WHILE ? s->b : s->c);
            if (node_is_chan_for(s)) {
                p++;
            }
            continue;
        case CG_STMT_LOOP_RECV:
            /* a channel recv-loop is one self-looping park state, PLUS a
             * park per bounded send, IO park and served op in its tail (the
             * bounded twin —
             * mirrors the tail emitter exactly) */
            p++;
            for (size_t j = 1; j < s->b->items.count; j++) {
                if (stmt_is_bounded_send_park(cg, s->b->items.items[j]) ||
                    stmt_is_io_park(cg, mod, s->b->items.items[j]) ||
                    stmt_served_call(s->b->items.items[j]) != NULL) {
                    p++;
                }
            }
            continue;
        /* CG_STMT_RECV_BIND / CG_STMT_RECV_DISCARD / CG_STMT_COMPLEX_NONE_CALL
         * each contribute a flat +1 for unrelated reasons -- merged into one
         * case (clang-tidy's bugprone-branch-clone) rather than three
         * branches whose bodies differ only in which comment explains the
         * +1: a standalone recv is one park state; a bare,
         * discarded recv parks identically (same emit_async_recv_park_into
         * machinery, just with no destination to fill); GIR1's bare
         * None-complex call mints its dispatch (0) and parks on the
         * discard await (1) -- the SAME predicate the gate and both
         * emitters read (the count-family rule). */
        case CG_STMT_RECV_BIND:
        case CG_STMT_RECV_DISCARD:
        case CG_STMT_COMPLEX_NONE_CALL:
            p++;
            continue;
        case CG_STMT_LOOP_PARK:
            /* a plain (non-coop) loop that parks in its body — no resume state
             * of its own (structural label); only its body parks count */
            p += native_block_park_count(
                cg, mod, s->kind == VELO_AST_WHILE ? s->b : s->c);
            if (node_is_chan_for(s) || cg_file_for_parks(cg, s)) {
                p++; /* the loop-head park */
            }
            continue;
        case CG_STMT_CHAN_SEND:
            /* a bounded program's send parks on full; unbounded is a plain
             * buffered call and never parks (stmt_is_bounded_send_park is
             * the test). */
            if (stmt_is_bounded_send_park(cg, s)) {
                p++;
            }
            continue;
        /* CG_STMT_SOCKET_PARK_BIND / CG_STMT_ASYNC_CALL_BIND /
         * CG_STMT_HOISTED_CALL_DISCARD each contribute a flat +1 for
         * unrelated reasons -- merged into one case
         * (clang-tidy's bugprone-branch-clone): accept / sock_recv /
         * sock_read parks on the fd; a `tls` operation takes one resume
         * state too -- INCLUDING the two that never wait (accept_tls /
         * connect_tls), because the emitter gives every kind its own label
         * and the count family must agree with the emitter, not with the
         * waiting. The CLASSIFICATION into CG_STMT_SOCKET_PARK_BIND (the
         * switch's own input, classify_async_stmt -> stmt_is_socket_park_bind,
         * codegen_gate_domain.c) now reads the AUTHORITATIVE tls_park_kind_of
         * for its TLS half rather than a bare-name test: a renamed
         * `@native[module="tls", name="read_tls"]` row must classify the same
         * way tls_park_kind_of does (its own doc in codegen_classify.c). A
         * bare-name form here would miss a renamed LET bind the gate ADMITS
         * (tls_park_bind_ok), under-classifying to CG_STMT_PLAIN and reserving
         * this case ZERO resume states while the emitter's own re-check
         * (CG_STMT_SOCKET_PARK_BIND's dispatch below) still emits one -- a
         * resume label the count never budgeted, caught as `state_drift`'s
         * assert (a SIGABRT). A user task merely SHADOWING a `tls` op name
         * (same name, own body, no `from tls import`) is unaffected either way:
         * tls_park_kind_of's decl resolution already requires a body-less
         * `@native` declaration
         * (`d->b == NULL`), so a shadow never matches here regardless of
         * which form classifies it. A sync call to an async task (bound or a
         * bare DISCARDED call) parks identically: the spawn mints (0), the
         * immediate await parks (1). */
        case CG_STMT_IO_PARK:
        case CG_STMT_SERVED_PARK:
        case CG_STMT_SOCKET_PARK_BIND:
        case CG_STMT_ASYNC_CALL_BIND:
        case CG_STMT_HOISTED_CALL_DISCARD:
            p++;
            continue;
        case CG_STMT_TRYPROP_ROOT: {
            /* This shape covers every `!` root, but only a TRYPROP whose
             * wrapped callee is an async user task actually parks (the
             * spawn mints (0), the immediate await parks (1)) — an ordinary
             * sync tryprop-root parks not at all. Re-decode which of the
             * three TRYPROP shapes matched, exactly as the sibling
             * LET/ASSIGN and EXPR_STMT arms do. */
            const velo_ast_node_t *callee = NULL;
            if ((s->kind == VELO_AST_LET || s->kind == VELO_AST_ASSIGN) &&
                s->b != NULL && s->b->kind == VELO_AST_TRYPROP) {
                callee = s->b->a; /* `x = f() !` */
            } else if (s->kind == VELO_AST_EXPR_STMT && s->a != NULL &&
                       s->a->kind == VELO_AST_TRYPROP) {
                callee = s->a->a; /* a bare DISCARDED `g() !` */
            }
            /* or a `!` over a fallible park BUILTIN — the
             * walker parks it into a temp first: one resume state, the
             * same as an async callee's spawn + await. */
            if ((callee != NULL && node_is_async_user_call(cg, mod, callee)) ||
                stmt_tryprop_park_prop(cg, mod, s) != NULL) {
                p++;
            }
            continue;
        }
        /* CG_STMT_COMPOUND_AWAIT / CG_STMT_AWAIT_BIND each park once for
         * unrelated reasons -- merged into one case
         * (clang-tidy's bugprone-branch-clone): `target += await X` parks
         * once on the await (the += applies to a transient temp after, so
         * it adds no resume state); an await binding parks once too (a
         * bare spawn binding, which only mints a future, is the
         * CG_STMT_SPAWN_BIND case above, 0 parks). */
        case CG_STMT_COMPOUND_AWAIT:
        case CG_STMT_AWAIT_BIND:
            p++;
            continue;
        case CG_STMT_AWAIT_EXPR: {
            /* an expression-position await parks once PER AWAIT (the
             * multi-await widening); the surrounding statement applies to
             * the transients after — and this shape is classified BEFORE
             * CG_STMT_MATCH (classify_async_stmt's own doc), which would
             * otherwise count an await-scrutinee match's park-free arms as
             * zero and lose the scrutinee's own parks */
            const velo_ast_node_t *xsink[1];
            p += node_collect_awaits(stmt_await_expr_of(s), xsink, 1);
            continue;
        }
        case CG_STMT_MATCH:
            /* a park-bearing match: the SUM of every arm body's parks — only
             * one arm runs, but each arm-body park needs its own reserved
             * resume state (distinct _sN label), exactly as an if sums
             * then+else. Unconditional (like CG_STMT_IF above): a park-free
             * match's subject/arm tests below all read false/0 and its arm
             * sum recurses to 0, so this needs no separate re-check the way
             * the gates and the emitter do. */
            /* the SUBJECT may itself be a `tls` park, hoisted
             * into the match's own temp by emit_goto_match_subject through
             * emit_async_tls_park — the same +1 the `x = <op>(...)` binding
             * case above contributes, and for the same reason (every kind gets
             * its own resume label, including the two that never wait). It
             * precedes every arm, so it is counted before the arm sum. */
            if (match_subject_park_kind(cg, mod, s) != VELO_NAT_PARK_NONE) {
                p++;
            }
            /* or the SUBJECT is a sync call to a parking velo
             * task, hoisted through the LET form's own spawn + await — the
             * same +1 the `x = f(...)` binding case above contributes (the
             * spawn mints, the immediate await parks). The two subject hoists
             * are mutually exclusive (a `tls` row is not a velo task), and
             * the subject precedes every arm, so both are counted before the
             * arm sum. */
            if (hoisted_async_call_ok(cg, mod, s)) {
                p++;
            }
            /* or the SUBJECT is a socket-park builtin
             * (accept/sock_recv/sock_read) or a channel `recv` — the same
             * +1 either contributes as an ordinary LET/ASSIGN binding (the
             * case just above this one, and the recv case above that),
             * because emit_goto_match_subject hoists either through the
             * IDENTICAL binding-form emitter, just pointed at the match's
             * own temp instead of a bound local. Mutually exclusive with
             * every arm above (a socket-park/recv callee is never a `tls`
             * row or a user task), and the subject precedes every arm here
             * too. */
            if (s->a != NULL &&
                (node_is_socket_park(s->a) || node_is_chan_recv(s->a))) {
                p++;
            }
            for (size_t a = 0; a < s->items.count; a++) {
                p += native_block_park_count(cg, mod, s->items.items[a]->c);
            }
            continue;
        case CG_STMT_PLAIN:
            continue;
        }
    }
    return p;
}

/* Resume states a native async task needs: the parks in its body (the ONE
 * park-count family — native_block_park_count, shared with if branches / coop
 * bodies / the Domain body), plus the initial state. Its ONLY
 * consumer is the gate's translation-limit ceiling (VELO_CG_MAX_TASK_STATES,
 * codegen.c): the run emitter takes no precomputed count — it builds
 * the resume dispatch from its own walk, so an estimate drift here can only
 * misjudge the ceiling check by a few states, never desync the dispatch from
 * the labels (the segfault class a READY_ENTER pairing had). */
/* SKIP A CONSTRUCT ENTIRELY because the task has already faulted:
 * `if (*velo__err != VELO_SUCCESS) goto velo__<task><suffix>;`.
 *
 * THE OTHER HALF OF THE LATCH OBLIGATION, and the distinction from
 * emit_fault_bail_if_latched is the whole reason both exist. That one guards a
 * PARK — "I have faulted, so I must not WAIT" — and jumps to velo__terminate.
 * This guards an EVALUATION — "I have faulted, so I must not LOOK" — and jumps
 * past the construct. Looking is what dereferences a local whose initialiser
 * the latch skipped, because under the latch model a faulting op does not jump:
 * it sets *velo__err and the statements after it skip themselves, leaving that
 * local NULL. Neither guard implies the other and a site can need both.
 *
 * WHY A HELPER AND NOT A TERM IN EACH CONDITION: the first fix
 * pushed `*velo__err == VELO_SUCCESS &&` into two condition strings, which
 * covered exactly those two conditions and left everything hoisted ABOVE them
 * still dereferencing — a `for i in range(len(xs))` evaluates the bound into a
 * persisted temp before the condition exists. A standalone skip placed before a
 * construct's whole setup covers all of it, and makes the question askable:
 * "which async construct evaluates something without calling this or
 * emit_latch_guard_open?"
 *
 * ASKABLE, NOT ANSWERED — and weakly so. Do not read a grep for these names as
 * a census: a later review found EIGHT more sites that call NEITHER helper,
 * because their emissions bypass lower_native_stmt's per-statement wrap
 * altogether (a spawn's arguments, a Domain-escaping return's value, a
 * generator's yield value and its nested-constructor args). The question a
 * census must ask is "what evaluates an expression outside that wrap", which
 * this name cannot answer. The count has been wrong FIVE times — the park
 * sites, this entry's original two, the first fix's two, and then six more
 * found by review after the helper existed (a recv back edge, three
 * generator-machine sites, a spawn's arguments, a Domain deadline). What kept
 * finding them was not a better grep but a better FAULT RECIPE: a fault in an
 * ARGUMENT (`row = build(ys[99])`) enters the callee latched, so it returns its
 * zero value and a LIVE non-NULL local BECOMES NULL. The weak recipe — fault,
 * then a skipped initialiser — can only leave NULL where nothing was ever
 * assigned, and therefore cannot reach a back edge at all. Any future census
 * must use the strong one.
 *
 * The SYNC lowerer needs none of this: it wraps each statement in
 * `if (*velo__err == VELO_SUCCESS) { ... }`, which skips a whole if/while
 * bodily. The async goto-machine cannot — its constructs span labels — so every
 * condition site here must carry the skip itself.
 *
 * @p task is the label's task qualifier, or NULL for a label that carries none.
 * Both spellings exist in this file — a loop is `velo__<task>_loop3_done`, a
 * match is `velo__match0_end` — and one function takes both rather than two
 * that could drift apart. Passing the wrong one is caught at COMPILE time by
 * the emitted C ("label used but not defined"), which is how the match caller
 * was found. */
/* The WRAP form of the same obligation, for an emission that has no label to
 * skip to: `if (*velo__err == VELO_SUCCESS) { <emitted by the caller> }`.
 *
 * This is what the SYNC lowerer applies to every statement (codegen.c), and the
 * reason most of the codegen_async*.c family needs nothing: a statement routed
 * through lower_native_stmt is already wrapped. What needs THIS is an emission
 * the async walker makes DIRECTLY, bypassing that path — a `spawn`, a Domain's
 * deadline expression — where the operands are evaluated with no guard at all.
 *
 * Paired with emit_latch_skip_to so the census stays one grep over two names:
 * a construct with an end label SKIPS to it, an emission without one is
 * WRAPPED. Caller must close with emit_latch_guard_close. */
void
emit_latch_guard_open(cg_t *cg, cx_node_t *fn)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
    cg->indent++;
}

void
emit_latch_guard_close(cg_t *cg, cx_node_t *fn)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

void
emit_latch_skip_to(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task,
                   const char *suffix)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    if (task != NULL) {
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    }
    cx_push(cg, fn, cx_textf(cg, "%s;\n", suffix));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Emit, inside an EXPLICIT await's failed-future arm (an `await h` or a
 * select arm, never a sync-call await, which adopts the callee's fault as its
 * own), the print of the awaited child's OWN fault line (DEC-544-5): cgrt.h's
 * velo_cgfault_child_print, resolving the carried site through the unit's
 * velo_cg_fault_site (forward-declared beside the task prototypes,
 * codegen_program.c). The VM's twin is vm.c's vm_child_fault_print in the AWAIT
 * and SELECT_TRY arms. NOTHING in module mode: a host's stderr is not the
 * unit's to write, and its own fault crosses in the result slot. */
void
emit_child_fault_print(cg_t *cg, cx_node_t *seq, const char *fut, size_t futlen)
{
    if (cg->module_mode) {
        return;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    velo_cgfault_child_print("));
    cx_push(cg, seq, cx_ident(cg, fut, futlen));
    cx_push(cg, seq, cx_text(cg, ", velo_cg_fault_site);\n"));
}

/* Emit the fault bail's jump target. Every fault edge must use this, or a
 * missed one skips cleanup entirely.
 *
 * DO NOT PUT A COUNT HERE: a stale count is worse than absent — a reader
 * checking "have I found them all" against a stale number stops
 * looking. The census is now a GREP, and that is the whole point of the
 * emit_fault_bail_if_latched helper below: the already-latched park guards are
 * one name, and the remaining callers here are the edges that first SET the
 * latch (a select arm's and the await prologue's velo_future_failed checks,
 * the closed-channel recv fault).
 *
 * The distinction that hid the original miss: park prologues bail on an
 * ALREADY-LATCHED *velo__err rather than on velo_future_failed, so grepping
 * for the latter finds only a fraction of them (the missed recv edge alone
 * leaked 552 B).
 *
 * It is always `goto velo__terminate`, and the seam is kept so joining stays
 * a property of the terminate label, never of the EDGE: a join on a dedicated
 * `_faultjoin` label would make the edges be found one at a time, which is how
 * the recv edge was missed. As terminate can suspend, the join lives at the
 * terminate label (see emit_native_async_run) and serves every path into
 * cleanup: every bail above, a plain fall-through, and the entry dispatch's
 * TERMINATING case — an external cancel, which is NEVER routed to the
 * fault-join (it is not a fault), so only this join covers it. */
void
emit_fault_bail_goto(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *task)
{
    /* `task` is unused now that every bail has the same target. It stays in the
     * signature because the CALL SITES are the seam's whole value: a future
     * per-task unwind target (a `defer` that awaits, an owner-specific budget)
     * changes this function instead of hunting the edges again — which is the
     * hunt that missed the recv edge, and then four more. */
    (void)task;
    /* WHERE the fault was (T2b). This is the async side's whole coverage: the
     * ~20 edges that end here are handed the TASK declaration, never the
     * statement, so the site comes from the cursor the statement loops set
     * (cg->cur_fault_site) rather than from a parameter threaded through all
     * of them — the hunt this seam exists to avoid. FIRST-WINS in the runtime
     * makes it a no-op whenever the faulting statement already latched its
     * own site; it matters for the edges that ADOPT another task's failure (an
     * await of a failed child) or raise one here (a refused spawn, an expired
     * Domain deadline), which is exactly where the position was missing. */
    if (cg->cur_fault_site > 0) {
        cx_push(cg, seq,
                cx_textf(cg, "    velo_cgsite(%d);\n", cg->cur_fault_site));
        cx_push(cg, seq, cx_indent(cg));
    }
    /* The fault's cleanup (§10): the chain head, on the goto's own line,
     * or (outside a chain) the armed defers. */
    if (cg_fault_chain_on(cg)) {
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, cg_fault_head_set(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
        return;
    }
    cg->indent++;
    cx_node_t *fd = lower_fault_defers(
        cg, cg->cur_native_task != NULL ? cg->cur_native_task->mod_id : 0);
    cg->indent--;
    if (fd->nkids > 0) {
        cx_push(cg, seq, cx_text(cg, "\n"));
        cx_push(cg, seq, fd);
        cx_push(cg, seq, cx_indent(cg));
    }
    cx_push(cg, seq, cx_text(cg, "    goto velo__terminate;\n"));
}

/* Emit the ALREADY-LATCHED fault bail: `if (*velo__err != VELO_SUCCESS) goto
 * velo__terminate;`. Every PARK must emit this before it waits.
 *
 * THE RULE, stated once so the next hunt is a grep and not a judgement call:
 * under the latch model a faulting op does not jump — it sets *velo__err, and
 * the statements after it are wrapped in `if (*velo__err == VELO_SUCCESS)` and
 * skip themselves. **A park cannot skip itself. It WAITS.** So a faulted task
 * walks into its next park and sits there, holding children the VM has already
 * cancelled (four of eight park emitters were missing this).
 *
 * A NAMED HELPER rather than the six verbatim copies this replaces, for the
 * reason CLAUDE.md gives one level down for emitter predicates: the compiler
 * cannot catch a drifted duplicate, and there is nothing to drift if there is
 * one copy. It also makes "have I found them all" answerable by grepping this
 * name — the previous census lived in a comment, said SIX, and was wrong by
 * half by the time anyone needed it.
 *
 * DISTINCT from the future-failed bails (the await prologue, a select arm),
 * which test whether a CHILD failed and adopt its error into *velo__err before
 * jumping. Those set the latch; this one reacts to it already being set. Both
 * end at emit_fault_bail_goto.
 *
 * PLACEMENT: after a park's resume label when anything other than the resume
 * dispatch can enter it — a loop back-edge, notably — and before it otherwise.
 * The recv loop is the case that proved this matters: its label IS the
 * back-edge target, so a guard emitted before it was jumped straight past. */
void
emit_fault_bail_if_latched(cg_t *cg, cx_node_t *seq,
                           const velo_ast_node_t *task)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    emit_fault_bail_goto(cg, seq, task);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* A channel park whose operand is a struct-FIELD read (chan_park_operand_ok)
 * must not hand a NULL channel to the runtime: a None struct on the field path
 * LATCHES the fault (*velo__err) and yields NULL, and velo_chan_send_reserve /
 * velo_chan_try_recv_raw lock it at once. So the operand is evaluated once,
 * right after the park's label (first arrival, resume and a loop back-edge
 * alike), and a fault it raised bails before any velo_chan_* call — the VM's
 * "field access on None" fault. Every later read of the operand in the park
 * then reads the same live cell (nothing can rebind the field between them). A
 * bare NAME never faults, so it emits nothing here and its output stays
 * byte-identical. Read by emit_async_send_park and emit_async_recv_park_into
 * (recv and ask). */
void
emit_chan_operand_fault_bail(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *chexpr)
{
    if (chexpr == NULL || chexpr->kind == VELO_AST_IDENT) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "(void)("));
    cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

struct count_kind {
    velo_ast_kind_t kind;
    int n;
};

static velo_ast_visit_t
count_kind_outside_lambda_visit(const velo_ast_node_t *n, void *ctx)
{
    struct count_kind *c = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == c->kind) {
        c->n++;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* How many `with` nodes @p n holds outside a lambda — an UPPER bound on the
 * SCOPE_JOIN obligations a task's cancel plan can list, one per Domain
 * (cancel_plan.c's cp_with). */
static int
native_count_withs(const velo_ast_node_t *n)
{
    struct count_kind c = {VELO_AST_WITH, 0};
    (void)velo_ast_visit(n, count_kind_outside_lambda_visit, &c);
    return c.n;
}

/* How many CALLs @p n holds outside a lambda — an UPPER bound on the CALL_JOIN
 * obligations a task's cancel plan can list, one per call to a parking callee
 * (cancel_plan.c's cp_call). EVERY call: a method, a protocol dispatch, a
 * constructor's field defaults or a function value can all reach a parking
 * callee (the plan asks waits.h, which fans out through each), and an
 * over-count is the safe direction. */
static int
native_count_user_calls(const velo_ast_node_t *n)
{
    struct count_kind c = {VELO_AST_CALL, 0};
    (void)velo_ast_visit(n, count_kind_outside_lambda_visit, &c);
    return c.n;
}

int
native_async_state_count(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task)
{
    /* The implicit owner's end-of-body drain-join is one more resume state
     * (the WITH form counts its drain inside native_domain_park_count). */
    int implicit = task_has_async_call_root(cg, mod, task) ? 1 : 0;
    /* Every OWNER carries a terminate-phase JOIN: one more resume state for its
     * drain park (emitted at the terminate label in emit_native_async_run).
     * Keyed on owner-shape ALONE — where the old fault-edge join also required
     * fallible+futures, because it existed only to serve a fault bail. The join
     * now serves every path into cleanup, including an external cancel, so it
     * exists wherever there is a nursery to cancel and drain. */
    int unwind_join = task_is_owner_shape(cg, mod, task) ? 1 : 0;
    /* Each live SCOPE_JOIN / CALL_JOIN obligation's
     * cancel-join landing is a reserved resume state
     * (cg_cancel_reserve_joins). An OVER-count on purpose — every `with`
     * and every call of an owner whose body holds a defer or makes a sync
     * call to a parking callee (task_has_cancel_chain's two terms),
     * without building the plan — because this runs where the plan does not
     * (the gate's ceiling), and the drift check is one-sided: an over-count
     * only makes the ceiling conservative. */
    int cancel_joins =
        unwind_join && (velo_lang_cancel_body_has_defer(task) ||
                        task_has_async_call_root(cg, mod, task))
            ? native_count_withs(task->b) + native_count_user_calls(task->b)
            : 0;
    return native_block_park_count(cg, mod, task->b) + 1 + implicit +
           unwind_join + cancel_joins;
}

/* `<prefix><mangled>` — the async family's name stem for @p task. An async
 * METHOD is owner-qualified (`<prefix><Struct>___S___<name>`), mirroring
 * cg_gen_name and the `<prefix><Struct>___S___<method>` sync call naming —
 * two structs may each declare an async `tick`. A plain task keeps its exact
 * old spelling (mod 0, as the two callers below always passed).
 *
 * THE ENTRY TASK KEEPS THE DEFAULT PREFIX: the host driver and the module
 * factory (emit_module_surface) construct `velo_user_main___I___task_t` /
 * `velo_user_main___I___run` by name. Keyed on is_main_task, since it is the
 * ENTRY that owns the fixed name in whichever shape it lowers. A non-entry
 * task called `main` in an imported module is qualified
 * (`velo_user_geometry___M___main`) and is not this. */
static cx_node_t *
cg_async_name_stem(cg_t *cg, const velo_ast_node_t *task)
{
    const velo_ast_node_t *owner = cg_method_owner_struct(cg, task);
    if (owner == NULL) {
        const char *pfx =
            is_main_task(task) ? VELO_MANGLE_USER_PREFIX : cg->user_prefix;
        return cx_delegate2(cg, cx_emit_user_name_pfx, 0, task, pfx, NULL, 0,
                            NULL);
    }
    /* A METHOD can never be the entry, so the exemption does not reach here. */
    return cx_member_cname(cg, cg->user_prefix, owner->mod_id, owner,
                           task->text, task->text_len);
}

/* `velo_user_<name>___I___task_t` — the task struct type, minted through the
 * internal joint so no declared name can spell it. `main`'s is
 * `velo_user_main___I___task_t`, the name the host driver constructs. */
cx_node_t *
lower_async_type_name(cg_t *cg, const velo_ast_node_t *task)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cg_async_name_stem(cg, task));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "task_t"));
    return seq;
}

/* `velo_user_<name>___I___run` — the run_fn name, minted as the task type. */
cx_node_t *
lower_async_run_name(cg_t *cg, const velo_ast_node_t *task)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cg_async_name_stem(cg, task));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "run"));
    return seq;
}
