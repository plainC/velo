/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_classify_await.c
 * @brief C backend classification: async call roots, await decoding and minted
 * temp names.
 *
 * Domain and nursery shape, async call roots, spawn targets, await decoding
 * and slot counts, the park-order probes, and the temp names a loop, an
 * inline spawn or a try-propagation mints.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h> /* SIZE_MAX (extern_native_struct_c_size's sentinel) */
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the joint every minted name is built on */
#include "velo/lang/token.h"

/* True if @p task opens a `with Domain()` at its top level — a Domain owner
 * (messaging-tier, embeds the nursery). Only such a task (not merely `main`)
 * lowers to the owner shape; a suspending child never opens a Domain.
 *
 * ANYWHERE in the body, not just at the top level: a Domain may sit inside a
 * loop or branch (slice 4), and a task owning one is an owner wherever it
 * sits. The top-level-only scan this replaced left such a task unclassified,
 * so its struct lost velo__nursery while the emitter still wrote to one. */
/* Note the WHOLE-SUBTREE walk: slice 4 admits a `with Domain()` inside a loop
 * body or branch, and a task owning one is an owner wherever it sits. A
 * top-level-only scan classified such a task as a NON-owner, so its struct got
 * no velo__nursery member while the emitter still wrote to one — uncompilable
 * C, caught by the compiled-and-run rule.
 *
 * Safe against the file `with`: that form is DESUGARED at parse time (a LET
 * plus a block defer), so a VELO_AST_WITH node is always a Domain by the time
 * codegen sees one. */
bool
task_has_domain(const velo_ast_node_t *task)
{
    return task->b != NULL && subtree_has_domain_with(task->b);
}

/* How many `velo_nursery_t` slots @p task's struct carries.
 *
 * A NAMED PREDICATE because four sites read it and they must agree by
 * construction, not by vigilance: the struct member's array size, the index
 * bound the Domain emitter counts up to, the terminate sweep that cancels and
 * joins every OPEN slot, and the state-count family's owner term. Two inline
 * copies of a size on two different axes is the exact shape of slice 3's
 * four-Blocker defect class (a member keyed one way, its free keyed another).
 *
 * An IMPLICIT owner gets one more than its Domain depth, for the nursery its
 * parking calls outside every Domain ride. A non-owner gets 0 and emits no
 * member.
 */
int
task_nursery_slots(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    if (!task_is_owner_shape(cg, mod, task)) {
        return 0;
    }
    return subtree_domain_depth(task->b) +
           (task_has_async_call_root(cg, mod, task) ? 1 : 0);
}

int
task_implicit_nursery_slot(const velo_ast_node_t *task)
{
    return task->b != NULL ? subtree_domain_depth(task->b) : 0;
}

static bool subtree_has_async_call_root(const cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *n);
static bool subtree_has_outer_async_call_root(const cg_t *cg, uint16_t mod,
                                              const velo_ast_node_t *n);

/* True if @p st is a LET/ASSIGN whose RHS is an admitted sync-call-to-async
 * root — either the CALL directly, or a TRYPROP wrapping it (`r: T = f() !` /
 * `r = f() !`, the shape native_tryprop_root_ok admits at the statement gate).
 * ONE spelling for every caller that classifies a statement this way —
 * task_has_async_call_root and subtree_has_async_ call_root just below, the
 * task-top statement walk's `call_root`, and async_branch_ok's and
 * domain_branch_ok's own CG_STMT_TRYPROP_ROOT arms (codegen_gate_park.c /
 * codegen_gate_domain.c) — so they cannot drift on which root shapes count.
 * Before this existed, the first two inlined `(LET||ASSIGN) &&
 * call_to_async_ok(cg, mod, st->b)` directly: call_to_async_ok's own shape test
 * (node_is_async_user_call) requires a bare CALL, so a TRYPROP-wrapped root was
 * invisible to EITHER copy — the task never became an implicit owner (no
 * nursery/futures machinery), and the statement walk saw node_has_async_call
 * true with no admitted root under it and declined the whole task with "an
 * async-callee call outside the admitted root position", even though the
 * *statement* gate (native_tryprop_root_ok) already admitted the identical
 * shape. Not static: async_branch_ok and domain_branch_ok (codegen_gate_park.c
 * / codegen_gate_domain.c) use it too, so a TRYPROP-wrapped root in a loop body
 * / async branch (or nested in one inside a `with Domain()`) is classified as a
 * root rather than silently passed to a generic fallback that cannot lower it.
 * */
bool
stmt_is_async_call_root(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    /* a `match f(...):` SUBJECT or a bare discarded
     * `f(...)` statement is the same root in the two other positions a park
     * walker hosts it, so either makes its task an implicit owner exactly as
     * the binding does — see hoisted_async_call_ok, which names every
     * reader that has to agree a position is a root. Passed @p st directly:
     * the predicate itself tells a MATCH from an EXPR_STMT (and refuses
     * everything else), so this call covers both without a second arm. */
    if (hoisted_async_call_ok(cg, mod, st)) {
        return true;
    }
    /* a whole-statement `!` over a sync call to a parking task
     * in ANY hoisted position (an `if` condition, a `return` value too, not
     * only the LET/ASSIGN/bare forms below) — the same implicit spawn. */
    {
        const velo_ast_node_t *tp = stmt_tryprop_park_prop(cg, mod, st);
        if (tp != NULL && node_is_async_user_call(cg, mod, tp->a)) {
            return true;
        }
    }
    /* a bare `g() !` statement — the discarded-result twin of
     * the LET/ASSIGN TRYPROP root just below, composed with the bare
     * discard hoisted_async_call_ok already recognizes for an UN-wrapped
     * call. hoisted_async_call_ok itself refuses this (its own `call`
     * extraction requires `st->a->kind == VELO_AST_CALL`, and a TRYPROP is
     * not a CALL), so it needs its own arm rather than a widening of that
     * one — native_tryprop_discard_ok is the SAME predicate the statement
     * gate admits it through, so root classification cannot drift from
     * admission. */
    if (st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
        st->a->kind == VELO_AST_TRYPROP &&
        node_is_async_user_call(cg, mod, st->a->a)) {
        return native_tryprop_discard_ok(cg, mod, st->a);
    }
    /* a BARE `st->kind == VELO_AST_TRYPROP` (not wrapped
     * in an EXPR_STMT) is NOT unwrapped above or here — classify_async_stmt
     * documents that spelling as reachable only from a macro-synthesized
     * tree (the parser always wraps a bare discarded expression in an
     * EXPR_STMT), so an async-callee root in that shape still falls through
     * to a gate's generic fallback unchecked. Low-reach; noted rather than
     * fixed here, same as the identical gap classify_async_stmt's own
     * comment already flags. */
    if (st->kind != VELO_AST_LET && st->kind != VELO_AST_ASSIGN) {
        return false;
    }
    const velo_ast_node_t *call =
        st->b != NULL && st->b->kind == VELO_AST_TRYPROP ? st->b->a : st->b;
    return call_to_async_ok(cg, mod, call);
}

/* True if @p task has an admitted sync call to an async task at a ROOT
 * position — a top-level LET/ASSIGN, or (CPLX-LOOP-ROOT) one buried in a
 * top-level while/for/if/match container's subtree, where the container's
 * own gate judges the root. Such a task is an IMPLICIT owner: it spawns
 * and joins through its own nursery exactly like a Domain owner, with
 * init at entry and the drain-join at body end (the Domain block's shape
 * stretched over the whole body). */
bool
task_has_async_call_root(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task)
{
    if (task->b == NULL) {
        return false;
    }
    for (size_t i = 0; i < task->b->items.count; i++) {
        const velo_ast_node_t *st = task->b->items.items[i];
        if (stmt_is_async_call_root(cg, mod, st)) {
            return true;
        }
        if (stmt_is_complex_none_call(cg, mod, st)) {
            /* GIR1's bare shape is a root park too: without this term
             * the futures latch and the owner shape missed a task whose
             * ONLY async construct is the bare call — velo__futures was
             * written but never declared (review Blocker; the fixture's
             * Domain masked it, which is why its third position exists).
             */
            return true;
        }
        if ((st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR ||
             st->kind == VELO_AST_IF || st->kind == VELO_AST_MATCH ||
             st->kind == VELO_AST_BLOCK ||
             /* a futureless select's arm bodies, the twin of
              * native_task_ok's gate_owned_container term. */
             st->kind == VELO_AST_SELECT) &&
            subtree_has_outer_async_call_root(cg, mod, st)) {
            /* CPLX-LOOP-ROOT: a call root inside a top-level loop/if/match
             * body makes the task an implicit owner exactly as a top-level
             * root does — without this term the struct lost velo__regions /
             * velo__futures while the (now-reachable) emitter arms wrote to
             * both: uncompilable C, the probe's second find. */
            return true;
        }
    }
    return false;
}

/* True if @p task has an ADMITTED root-position async call anywhere the
 * emitters lower one: at its own top level (the implicit-owner shape), or at
 * the top level of a WITH body (riding the Domain's nursery). The
 * program-level LATCHES (fallible: the implicit nursery_reserve can reject;
 * futures: the synthetic future) key on THIS — task_has_async_call_root
 * stays Domain-excluding for the owner-shape/state-count questions
 * (re-review Blocker: a Domain whose ONLY async construct was a sync call
 * emitted velo_cgfault with no velo__err and read an uninitialised future).
 */
bool
task_has_async_call_any(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *task)
{
    if (task_has_async_call_root(cg, mod, task)) {
        return true;
    }
    if (task->b == NULL) {
        return false;
    }
    /* WHOLE-SUBTREE, deliberately. This drives program_has_futures /
     * program_has_fallible — whether velo__futures and velo__err exist at all
     * — so a miss is the "predicate misses it, struct loses the member,
     * emitter writes to it" shape that produced uncompilable C twice in slice
     * 4 (velo__nursery, velo__deadline). The old scan looked only at
     * TOP-LEVEL `with` statements and their IMMEDIATE bodies, which a Domain
     * inside a loop escapes. Unreachable today — but the REASON moved with
     * CPLX-LOOP-ROOT: a Domain-less task's top-level container holding a
     * call root is now ADMITTED, and it is task_has_async_call_root's own
     * container term that short-circuits above before this subtree scan can
     * matter (the remaining nested-call shapes task_inst_is_native still
     * declines). Belt not brace either way — over-latching costs only an
     * unused pool field and an unused error latch, which makes the safe
     * direction free. */
    return subtree_has_async_call_root(cg, mod, task->b);
}

/* True if @p n's subtree holds a ROOT-position admitted sync-call-to-async
 * (a LET/ASSIGN whose rhs call_to_async_ok accepts). */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    bool outside_domains; /* a root in a Domain rides that Domain's nursery */
} subtree_has_async_call_root_q_t;

static velo_ast_visit_t
subtree_has_async_call_root_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((subtree_has_async_call_root_q_t *)ctx)->cg;
    uint16_t mod = ((subtree_has_async_call_root_q_t *)ctx)->mod;
    if (((subtree_has_async_call_root_q_t *)ctx)->outside_domains &&
        n->kind == VELO_AST_WITH) {
        return VELO_AST_VISIT_SKIP;
    }
    if (stmt_is_async_call_root(cg, mod, n)) {
        return VELO_AST_VISIT_STOP;
    }
    if (stmt_is_complex_none_call(cg, mod, n)) {
        return VELO_AST_VISIT_STOP; /* the bare shape's term, beside its binding
                                       twin */
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_async_call_root(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n)
{
    subtree_has_async_call_root_q_t q = {cg, mod, false};
    return velo_ast_visit(n, subtree_has_async_call_root_visit, &q);
}

static bool
subtree_has_outer_async_call_root(const cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n)
{
    subtree_has_async_call_root_q_t q = {cg, mod, true};
    return velo_ast_visit(n, subtree_has_async_call_root_visit, &q);
}

/* An owner in EITHER form: the syntactic `with Domain()` opener, or the
 * implicit sync-call-to-async shape above. Drives the messaging-tier +
 * nursery + future-pool struct members and the owner run emission. */
bool
task_is_owner_shape(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    return task_has_domain(task) || task_has_async_call_root(cg, mod, task);
}

/* (node_spawns_decl, the per-query "does this subtree spawn @p task" walk,
 * lived here until the spawn graph subsumed it — see cg_spawn_graph_build.
 * Its resolver-not-name-match lesson is recorded there with the
 * explicit-edge semantics.) */

/* The CALL inside a `spawn <call> inside d` names the child task; resolve its
 * top-level VELO_AST_TASK_DECL AS SEEN FROM module @p mod — a flat (IDENT)
 * callee, or a module-DOTTED one (`spawn m.f(...) inside
 * d`, the checker having tagged its callee VELO_AST_ATTR_MODULE_MEMBER) — or
 * NULL if not a plain (possibly dotted) task call.
 *
 * Delegates to callee_task_decl, the ONE place the gate and the emitter
 * already agree on which task an ORDINARY call resolves to (flat or
 * dotted); a spawn's callee is that same CALL node, so reusing it here means
 * a spawn and a plain call can never resolve the same dotted name to two
 * different answers — a FOURTH by-name resolver would have been exactly the
 * drift this file's own checklist warns about. Its two callers,
 * native_spawn_ok (the GATE) and emit_native_async_spawn (the EMITTER), must
 * still answer identically, and do — both go through this one function. */
const velo_ast_node_t *
spawn_target_decl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *spawn)
{
    const velo_ast_node_t *call = spawn->a;
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL) {
        return NULL;
    }
    return callee_task_decl(cg, mod, call);
}

/* Extract a binding statement's target name and right-hand side: a LET
 * (text=name, a=annotation, b=rhs), an ASSIGN `name = rhs` (a=IDENT, b=rhs), or
 * a bare EXPR_STMT (no name, a=rhs — e.g. an unbound `spawn`). Returns false
 * for anything else. Used by the lowering of a Domain block's spawn / await
 * bindings. */
bool
async_stmt_binding(const velo_ast_node_t *st, const char **name, uint32_t *len,
                   const velo_ast_node_t **rhs)
{
    *name = NULL;
    *len = 0;
    *rhs = NULL;
    if (st->kind == VELO_AST_LET) {
        *name = st->text;
        *len = st->text_len;
        *rhs = st->b;
        return true;
    }
    if (st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
        st->a != NULL && st->a->kind == VELO_AST_IDENT) {
        *name = st->a->text;
        *len = st->a->text_len;
        *rhs = st->b;
        return true;
    }
    if (st->kind == VELO_AST_EXPR_STMT) {
        *rhs = st->a;
        return true;
    }
    return false;
}

/* @ref compound_await_decode (codegen_classify_internal.h). Decode a
 * COMPOUND-assign await `target += await X` / `target -= await X`: unlike
 * async_stmt_binding's plain `=` (which BINDS the target from the await
 * result), a compound assign READS the target, so the await result goes to a
 * transient temp and the op (st->op, PLUSEQ/MINUSEQ) then applies — a use, not
 * a binding. Sets @p target (the IDENT) and @p await_node (the VELO_AST_AWAIT)
 * for that shape. */
bool
compound_await_decode(const velo_ast_node_t *st, const velo_ast_node_t **target,
                      const velo_ast_node_t **await_node)
{
    if (st->kind == VELO_AST_ASSIGN && cg_park_augassign(st->op) &&
        st->a != NULL && st->a->kind == VELO_AST_IDENT && st->b != NULL &&
        st->b->kind == VELO_AST_AWAIT) {
        *target = st->a;
        *await_node = st->b;
        return true;
    }
    return false;
}

/* @ref node_collect_awaits (codegen_classify_internal.h). a -> b -> c -> items
 * is source order for the expression kinds the insensitivity fence ADMITS
 * (idents, literals, the scalar operator allow-list) — which makes this
 * the VM's left-to-right evaluation order there, so the emitter's
 * collection-order parks await in the VM's sequence. Outside that set the
 * claim is NOT total (a conditional evaluates its condition first); the
 * fence declines those shapes before any consumer acts on the order. */
typedef struct {
    const velo_ast_node_t **out;
    int cap;
    int n;
} collect_awaits_t;

static velo_ast_visit_t
node_collect_awaits_visit(const velo_ast_node_t *expr, void *ctx)
{
    collect_awaits_t *c = ctx;
    if (expr->kind != VELO_AST_AWAIT) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (c->n < c->cap) {
        c->out[c->n] = expr;
    }
    c->n++;
    return VELO_AST_VISIT_SKIP;
}

int
node_collect_awaits(const velo_ast_node_t *expr, const velo_ast_node_t **out,
                    int cap)
{
    collect_awaits_t c = {out, cap, 0};
    (void)velo_ast_visit(expr, node_collect_awaits_visit, &c);
    return c.n;
}

/* PARK-ORDER INSENSITIVITY — the fence that makes the await-in-expression
 * lowering evaluation-order-safe. The VM evaluates an expression left to
 * right, parking mid-expression at the await; the native lowering parks
 * FIRST and evaluates the whole surrounding expression after. That reorder
 * is invisible exactly when every non-await part's VALUE cannot change
 * across a park AND no EFFECT can fire on the wrong side of it. THREE effect
 * carriers are refused, each a measured divergence:
 *   - a CALL (its prints/faults would fire after the park natively, before
 *     it on the VM), except the statement-position print() root itself,
 *     which runs after every argument on the VM too;
 *   - a SHORT-CIRCUIT edge (`and`/`or`: the VM may never evaluate the
 *     awaited side at all, while this lowering always parks — measured,
 *     `flag or await h > 0` ran the child natively and not on the VM);
 *   - a FAULT edge (`/ // % ** << >>` lower through checked helpers whose
 *     fault is an effect: `10 // z + await h` with z == 0 faulted before
 *     the park on the VM and after the child ran natively).
 * Hence the operator ALLOW-LIST below rather than a kind test: only the
 * infallible, non-short-circuiting operators pass, so the next operator
 * someone adds is refused until somebody argues it in — a deny-list of
 * today's fallible six would drift silently. The allow-list also stands in
 * as the nativeness belt for the admitted tree (every admitted operator
 * over scalars lowers natively by construction).
 * Field / index / by-ref reads are refused for the value half: on the VM a
 * child can share the underlying object (spawn args are shared references
 * there) and mutate it mid-park. CONSERVATIVE over the whole expression —
 * the parts the VM evaluates after the await are constrained too, which
 * over-declines (a call to the RIGHT of the await would be safe); a decline
 * is safe, a reorder is not. */
static velo_ast_visit_t
park_order_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_AWAIT) {
        /* Every await is a hole: the emitter reads each into its own
         * transient before the statement lowers (the multi-await widening),
         * and the decode guarantees every await under this expression is in
         * that set — so the hole test is the KIND, not one node's identity.
         * Do not descend: the future name inside is read at park time. */
        return VELO_AST_VISIT_SKIP;
    }
    switch (node->kind) {
    case VELO_AST_CALL:
        /* Only the print() a statement-position await expression roots in
         * (stmt_await_expr_of): None-typed, it never nests in a value. */
        return call_is_unshadowed(node, "print", 5) ? VELO_AST_VISIT_DESCEND
                                                    : VELO_AST_VISIT_STOP;
    case VELO_AST_IDENT:
    case VELO_AST_STRING:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_BINARY:
        switch (node->op) {
        case VELO_TOK_PLUS:
        case VELO_TOK_MINUS:
        case VELO_TOK_STAR:
        case VELO_TOK_LT:
        case VELO_TOK_LE:
        case VELO_TOK_GT:
        case VELO_TOK_GE:
        case VELO_TOK_EQ:
        case VELO_TOK_NE:
        case VELO_TOK_AMP:
        case VELO_TOK_PIPE:
        case VELO_TOK_CARET:
            break; /* infallible, never short-circuits: vet operands below */
        default:
            return VELO_AST_VISIT_STOP; /* and/or, / // % ** << >>, anything new
                                         */
        }
        break;
    case VELO_AST_UNARY:
        switch (node->op) {
        case VELO_TOK_MINUS:
        case VELO_TOK_TILDE:
        case VELO_TOK_KW_NOT:
            break;
        default:
            return VELO_AST_VISIT_STOP;
        }
        break;
    default:
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
expr_park_order_insensitive(const velo_ast_node_t *node)
{
    return !velo_ast_visit(node, park_order_visit, NULL);
}

/* @ref stmt_await_expr_decode (codegen_classify_internal.h). Decode a statement
 * whose EXPRESSION holds one or more awaits in non-root positions — the
 * widening past the plain-binding (`x = await h`) and compound (`t += await h`)
 * roots: `r = r + await h`, the MULTI form `r = await a + await b`
 * (persisted-slot machinery), and `match await h:` (an await scrutinee,
 * single or multi). SHAPE only; domain_await_expr_ok rules on
 * admissibility, including the count ceiling (VELO_CG_MAX_EXPR_AWAITS) —
 * shape stays here and policy there. Callers that need the await nodes use
 * node_collect_awaits. The plain-binding and compound shapes are
 * deliberately NOT claimed — the AWAIT/SPAWN rhs exclusion below is what
 * keeps the decoders' statement sets DISJOINT, and that exclusion (not arm
 * order, which varies per consumer) is the discipline; the one ordering
 * that IS load-bearing is relative to the park-bearing MATCH arms, which
 * would otherwise claim an await scrutinee. */
bool
stmt_await_expr_decode(const velo_ast_node_t *st)
{
    return expr_holds_await(stmt_await_expr_of(st));
}

/* @ref stmt_await_expr_of (codegen_classify_internal.h). */
const velo_ast_node_t *
stmt_await_expr_of(const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_ASSIGN && st->b != NULL &&
        st->b->kind != VELO_AST_AWAIT && st->b->kind != VELO_AST_SPAWN) {
        /* ASSIGN only, deliberately: a LET lowered inside the transient's
         * scope would declare its C local there and die with it — a LET
         * shape needs the persisted-binding path, the recorded next
         * widening beside by-ref results. */
        return st->b;
    }
    if (st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
        call_is_unshadowed(st->a, "print", 5)) {
        /* print() runs after its arguments, so parking on every await first
         * and printing after is the VM's order. */
        return st->a;
    }
    return st->kind == VELO_AST_MATCH ? st->a : NULL;
}

/* @ref expr_holds_await (codegen_classify_internal.h). */
bool
expr_holds_await(const velo_ast_node_t *expr)
{
    const velo_ast_node_t *sink[1];
    return expr != NULL && node_collect_awaits(expr, sink, 1) >= 1;
}

/* @ref await_expr_count_ok (codegen_classify_internal.h). */
bool
await_expr_count_ok(int naw)
{
    return naw <= VELO_CG_MAX_EXPR_AWAITS;
}

/* @ref await_names_future (codegen_classify_internal.h). */
bool
await_names_future(const velo_ast_node_t *aw)
{
    return aw->a != NULL && aw->a->kind == VELO_AST_IDENT;
}

/* Max awaits any one decodable statement under @p node holds (a generic
 * subtree walk: it can only OVER-count relative to the emitter's actual
 * statement contexts, which costs a few spare slot bytes, never a missing
 * member). Helper for task_expr_await_slots below. */
static velo_ast_visit_t
node_max_expr_awaits_visit(const velo_ast_node_t *node, void *ctx)
{
    int *best = ctx;
    if (stmt_await_expr_decode(node)) {
        /* Count without collecting — pass a one-slot sink. */
        const velo_ast_node_t *sink[1];
        int k = node_collect_awaits(stmt_await_expr_of(node), sink, 1);
        *best = k > *best ? k : *best;
    }
    return VELO_AST_VISIT_DESCEND;
}

static int
node_max_expr_awaits(const velo_ast_node_t *node)
{
    int best = 0;
    (void)velo_ast_visit(node, node_max_expr_awaits_visit, &best);
    return best;
}

/* @ref task_expr_await_slots (codegen_classify_internal.h). */
int
task_expr_await_slots(const velo_ast_node_t *task)
{
    int n = node_max_expr_awaits(task->b);
    return n > 1 ? n - 1 : 0;
}

/* True if @p node's subtree binds or consumes a future — an `await`, or a
 * `spawn` bound to a name (its future is stored + awaited). Such a program
 * needs the future pool + child result-future machinery (slice 2). */
static velo_ast_visit_t
node_has_futures_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_AWAIT) {
        return VELO_AST_VISIT_STOP;
    }
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if ((node->kind == VELO_AST_LET || node->kind == VELO_AST_ASSIGN) &&
        async_stmt_binding(node, &nm, &nl, &rhs) && nm != NULL && rhs != NULL &&
        rhs->kind == VELO_AST_SPAWN) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_futures(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_futures_visit, NULL);
}

/* A name clamped to fit a C temp's base (@p buf, NUL-terminated, its length
 * returned): @p text up to bufsz - 10 characters, else its head plus `_` and
 * eight hex digits of a hash over the WHOLE name and then each of @p salt (a
 * loop's position), so two names that share a long prefix get distinct C names
 * instead of one truncated name. A name past the head is always hashed, so a
 * written name never equals a hashed base. @p bufsz must exceed 10. The one
 * copy: the binding-name temps and the loop temps clamp through it, passing no
 * salt where the name must be stable per binding. */
size_t
cg_name_clamped_base(const char *text, size_t len, const uint32_t *salt,
                     size_t nsalt, char *buf, size_t bufsz)
{
    _Static_assert(CG_FOR_TEMP_BASE_MAX > 10, "room for the hash suffix");
    assert(bufsz > 10);
    const size_t keep = bufsz - 1 - 9; /* "_" + 8 hex digits */
    if (len <= keep) {
        memcpy(buf, text, len);
        buf[len] = '\0';
        return len;
    }
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)text[i]) * 16777619u;
    }
    for (size_t i = 0; i < nsalt; i++) {
        h = (h ^ salt[i]) * 16777619u;
    }
    memcpy(buf, text, keep);
    snprintf(buf + keep, 10, "_%08x", (unsigned)h);
    return bufsz - 1;
}

/* The base a loop's temporaries are named from, in @p buf: the loop variable's
 * name clamped (cg_name_clamped_base) with its position as the salt.
 * for_temp_base (sync emitter) and coop_for_temp_name (the async emitter, with
 * no cg) both read it, so they derive the same name. */
static size_t
for_temp_clamped_base(const velo_ast_node_t *fornode, char *buf, size_t bufsz)
{
    const uint32_t salt[3] = {fornode->line, fornode->col, fornode->mod_id};
    return cg_name_clamped_base(fornode->text, fornode->text_len, salt, 3, buf,
                                bufsz);
}

/* Resolve a collision-free base for a loop's C temporaries: the loop var name,
 * with trailing `_`s added until no <base>___I___<role> clashes with a
 * user local.
 *
 * The escalation below is UNREACHABLE, and kept anyway. Every name it mints
 * holds the joint, and the lexer accepts no identifier that does — so a user
 * local can never equal one, whatever the loop variable is. That is airtight in
 * a way the earlier `__` spelling was NOT: with two underscores a base of `_`
 * (the wildcard) minted `___stop`, which a program could write, because that
 * `__` sits inside a leading run rather than between two names. The third
 * underscore is what removed the caveat.
 *
 * It stays because it is ~20 lines, because it is this emitter's own hygiene if
 * a future temp family is spelled differently, and because deleting
 * live-looking code in the same change that argues it is dead is how you find
 * out the argument had a hole — which is exactly what happened to the last
 * version of this comment. Delete it on a later pass, once the argument has
 * aged.
 *
 * It walks the ROLE table (mangle.h) rather than a list of its own. The check
 * is only ever as complete as the set it iterates, and when that set was a
 * second list it drifted — see the table's comment for what it missed.
 *
 * TODO: `cand[160]` below is its own unnamed bound. At a ~155-char base the
 * candidate truncates and the check silently SKIPS that role rather than
 * comparing it. Harmless only for the same reason the escalation is dead — no
 * user local can hold the joint — so sizing it to CG_FOR_TEMP_NAME_MAX is a
 * real behaviour change, and belongs with the deletion above rather than with
 * the slice that merely moved the spelling. */
void
for_temp_base(const cg_t *cg, const velo_ast_node_t *fornode, char *buf,
              size_t bufsz)
{
    size_t len = for_temp_clamped_base(fornode, buf, bufsz);
    for (;;) {
        buf[len] = '\0';
        bool clash = false;
        for (int r = 0; r < VELO_MANGLE_FOR_TEMP_ROLE_COUNT && !clash; r++) {
            char cand[160];
            int m = velo_mangle_for_temp(cand, sizeof cand, buf,
                                         (velo_mangle_for_temp_role_t)r);
            if (m > 0 && (size_t)m < sizeof cand &&
                local_seen(cg->locals, cand, (uint32_t)m)) {
                clash = true;
            }
        }
        if (!clash || len + 2 >= bufsz) {
            return;
        }
        buf[len++] = '_';
    }
}

/* @ref coop_for_temp_name (codegen_classify_internal.h). Mints
 * `<loopvar>___I___<role>` from the loop var's text. Unlike for_temp_base it
 * does NOT escalate on collision: the ___I___ joint is unforgeable, so this
 * name never clashes with a user local, and for the same reason for_temp_base's
 * escalation is dead — the two agree on the ONLY reachable (no-clash) result,
 * which is what lets this and the async emitter derive the same name without
 * cg. */
int
coop_for_temp_name(const velo_ast_node_t *fornode,
                   velo_mangle_for_temp_role_t role, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)for_temp_clamped_base(fornode, base, sizeof base);
    return velo_mangle_for_temp(out, cap, base, role);
}

/* @ref coop_for_index_name (codegen_classify_internal.h). The K-role temp — an
 * indexed coop-for's synthetic index. */
int
coop_for_index_name(const velo_ast_node_t *fornode, char *out, size_t cap)
{
    return coop_for_temp_name(fornode, VELO_MANGLE_FOR_TEMP_K, out, cap);
}

/* @ref inline_spawn_future_name (codegen_classify_internal.h). The synthetic
 * persisted future temp for an INLINE `<name> = await (spawn X inside d)`: the
 * spawn's result future has no source name (unlike the two-statement `f = spawn
 * X; name = await f`), so one is minted from the binding NAME — unique per
 * await result in a task — with the internal joint and a "fut" role distinct
 * from every for-temp role. collect_spawn_futures (types it a velo_future_t*),
 * collect_async_locals (fields + restores it), and the emitter all derive the
 * SAME name with NO cg, so they never drift; the ___I___ joint is
 * lexer-unforgeable, so it cannot collide with a source identifier. */
int
inline_spawn_future_name(const char *bind, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(bind, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "fut", base);
}

/* @ref inline_tryprop_union_name (codegen_classify_internal.h). The synthetic
 * persisted UNION temp for a sync-call-to-async TRYPROP root (`r: T = f() !` /
 * `r = f()
 * !` where f is effectively async): the await's raw {is_err,
 * ok, err} result has to land SOMEWHERE before the is_err check can run, and
 * unlike the sync TRYPROP hoist's plain stack `velo__euK` (computed and
 * consumed with no park in between), this one straddles a park — the spawn
 * mints the future, the await SUSPENDS the run_fn, and the is_err check can
 * only run after it resumes — so it must be a PERSISTED field, not a stack
 * variable. Named from the BINDING (unique per root in a task, mirroring
 * inline_spawn_future_name's "fut" sibling with an "eu" role instead), with
 * the SAME lexer-unforgeable internal joint. collect_tryprop_root_eu_temps
 * (types it as the callee's own error-union type, via native_local_type's
 * fallback) and the run emitter derive the SAME name with NO cg, so they
 * cannot drift. */
int
inline_tryprop_union_name(const char *bind, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(bind, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "eu", base);
}

/* The binding `!` root shape tryprop_root_union_temp keys: @p n binds a name
 * (@p nm / @p nl) from a TRYPROP over a sync call to an async task, whose
 * `T ! E` type is @p *ut. */
static bool
tryprop_root_binding(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                     const char **nm, uint32_t *nl,
                     const struct velo_lang_type **ut)
{
    const velo_ast_node_t *rhs;
    if (!async_stmt_binding(n, nm, nl, &rhs) || *nm == NULL || rhs == NULL ||
        rhs->kind != VELO_AST_TRYPROP ||
        !node_is_async_user_call(cg, mod, rhs->a)) {
        return false;
    }
    *ut = rhs->a->rtype;
    return true;
}

/* The distinct union C types tryprop_root_union_ord has met so far. */
struct tryprop_union_ord {
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *root;
    char seen[CG_FRAME_MAX_IDENTS][CG_CNAME_BUF_MAX];
    int nseen;
    int ord;       /* the answer, once @p root is reached */
    bool overflow; /* a type past CG_FRAME_MAX_IDENTS distinct ones */
};

/* Walk @p n in pre-order up to the root @p o->root, collecting the distinct
 * union C types of the `!` roots binding @p o->nm; at the root itself set
 * @p o->ord (1-based, an existing type's slot or the next). */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    struct tryprop_union_ord *o;
} tryprop_union_walk_t;

static velo_ast_visit_t
tryprop_root_union_ord_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((tryprop_union_walk_t *)ctx)->cg;
    uint16_t mod = ((tryprop_union_walk_t *)ctx)->mod;
    struct tryprop_union_ord *o = ((tryprop_union_walk_t *)ctx)->o;
    if (o->ord != 0) {
        return VELO_AST_VISIT_STOP;
    }
    const char *bnm;
    uint32_t bnl;
    const struct velo_lang_type *ut;
    if (tryprop_root_binding(cg, mod, n, &bnm, &bnl, &ut) && bnl == o->nl &&
        memcmp(bnm, o->nm, bnl) == 0) {
        char buf[CG_CNAME_BUF_MAX];
        if (!eu_cname_buf_sync_moved(cg, ut, buf, sizeof buf)) {
            buf[0] = '\0'; /* unnameable: its own gate declines it */
        }
        int k = 0;
        while (k < o->nseen && strcmp(o->seen[k], buf) != 0) {
            k++;
        }
        if (k == o->nseen) {
            if (o->nseen == CG_FRAME_MAX_IDENTS) {
                o->overflow = true; /* no slot to name it by */
                return VELO_AST_VISIT_SKIP;
            }
            memcpy(o->seen[o->nseen++], buf, sizeof buf);
        }
        if (n == o->root) {
            o->ord = k + 1;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
tryprop_root_union_ord(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       struct tryprop_union_ord *o)
{
    tryprop_union_walk_t w = {cg, mod, o};
    (void)velo_ast_visit(n, tryprop_root_union_ord_visit, &w);
}

int
tryprop_root_union_temp(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *body,
                        const velo_ast_node_t *root, char *out, size_t cap)
{
    const char *nm;
    uint32_t nl;
    const struct velo_lang_type *ut;
    if (!tryprop_root_binding(cg, mod, root, &nm, &nl, &ut)) {
        return -1;
    }
    int m = inline_tryprop_union_name(nm, nl, out, cap);
    if (m <= 0 || (size_t)m >= cap) {
        return -1;
    }
    struct tryprop_union_ord o = {.nm = nm, .nl = nl, .root = root};
    tryprop_root_union_ord(cg, mod, body, &o);
    if (o.overflow) {
        /* More distinct union types than names to give them (unreached by
         * any known program): no temp, so every reader fails or skips it
         * rather than share one temp between two C types. */
        return -1;
    }
    if (o.ord <= 1) {
        /* The first union type (or a root this walk did not reach): the
         * plain name, byte-identical for every program that binds a name
         * by `!` roots of one union type. */
        return m;
    }
    int t = snprintf(out + m, cap - (size_t)m, "%d", o.ord);
    return t > 0 && (size_t)t < cap - (size_t)m ? m + t : -1;
}

/* @ref inline_discard_call_key (codegen_classify_internal.h). The call-site key
 * for a DISCARDED async call's hidden temp(s) — a future
 * (inline_spawn_future_name) and, for a TRYPROP-wrapped discard, a union
 * (inline_tryprop_union_name). Neither temp has a BINDING to key on (the
 * whole point of a discarded call is that its result has nowhere to land),
 * so keying on the bare CALLEE NAME alone (`callee->text`/`callee->text_len`
 * fed straight into the two functions above) reads fine because a callee's
 * spelling is almost always call-site-unique in practice, but NOTHING
 * GUARANTEES IT: two
 * DIFFERENT declarations can share a spelling (a free task `g` and a struct
 * method `g` — an ATTR callee's own `text` is just the trailing method
 * name, with no receiver folded in, and hoisted_async_call_ok's own doc
 * says so explicitly: "the synthetic future temp is keyed on the callee
 * node's own text ... which is the ATTR node's method NAME for a dotted
 * call"). collect_spawn_futures / collect_tryprop_root_eu_temps /
 * find_tryprop_root_union_type write a temp's TYPE on FIRST MATCH, so a
 * second, differently-shaped occurrence of the same spelling reads its
 * parked result through the FIRST occurrence's layout: with equal-sized
 * payloads it survives by luck, with (say) a `bool` vs an `int` ok half it
 * is a LeakSanitizer-caught leak or worse.
 *
 * WHAT MAKES A KEY ACTUALLY UNIQUE, AND WHY THE NAME ALONE NEVER CAN: a
 * spelling is a property of the SOURCE TEXT the programmer chose, which two
 * unrelated declarations are free to share on purpose (shadowing a name
 * across a struct/free-task boundary is not even a naming collision by this
 * language's own rules — they live in different namespaces). Only the CALL
 * SITE — where in the program this particular invocation sits — is capable
 * of being unique per occurrence, so the key has to be a property of the
 * site, not of the callee. This folds in @p site's SOURCE POSITION
 * (line, then column): two syntactically distinct call sites written BY HAND
 * cannot share a position.
 *
 * BUT A MACRO EXPANSION IS NOT WRITTEN BY HAND, AND (LINE, COL) ALONE IS NOT
 * ENOUGH THERE : `velo_ast_stamp_position`
 * (typecheck.c, `macro_expand`) stamps a macro's WHOLE cloned template
 * subtree to its ONE invocation position — the same discipline f-string
 * desugaring already relies on for ITS positions — so two DIFFERENT
 * statements spliced from a SINGLE expansion (`mix(5)!` and `b.mix()!`, both
 * written inside one `@quote:` block) get the IDENTICAL (line, col), and if
 * they resolve to two DIFFERENT declarations sharing a spelling (a free task
 * `mix`, a method `Boxed2.mix`) they collide on the SAME struct field exactly
 * as a bare-name key would. "Two syntactically distinct call sites cannot
 * share a position outside of a macro-synthesized tree" is true and beside
 * the point: the collision this function exists to prevent happens PRECISELY
 * inside one.
 *
 * SO the key folds in a third component, an OCCURRENCE ORDINAL — the count of
 * key-generating sites (inline_discard_call_key_site: hoisted_async_call_ok's
 * two forms, a `match` SUBJECT or a bare non-wrapped discard, or a
 * TRYPROP-wrapped bare discard) that share @p site's exact (line, col), in a
 * canonical PRE-ORDER walk (node itself, then `a`, `b`, `c`, `items`,
 * recursively — the same shape every collect_/find_ walker in this file
 * already uses over a task's body) of @p body, counted up to and including
 * @p site itself, found by POINTER IDENTITY (inline_discard_call_walk). Two
 * statements spliced from the SAME expansion are two DIFFERENT AST nodes at
 * two DIFFERENT positions in that one walk, so they get consecutive ordinals
 * (0, 1, …) even though their (line, col) is identical.
 *
 * THE ORDINAL NEEDS NO CROSS-PASS SYNCHRONISATION, WHICH IS WHY A COUNTED
 * OCCURRENCE IS SAFE HERE WHERE A "SHARED COUNTER" WAS REJECTED BELOW:
 * inline_discard_call_walk is not mutable state threaded between the
 * collector's pass and the emitter's later, separate pass over the same
 * tree — it is a PURE function of (@p body, @p site), re-derived FRESH by
 * whichever pass calls it. Two calls with the same arguments always return
 * the same ordinal, whether they come from the same pass or two entirely
 * different ones, because there is only ONE walk (this one) and every caller
 * invokes it fresh rather than reading a number some earlier pass left
 * behind — so there is nothing for a change landing in one reader and not
 * its sibling to desynchronise. @p body is the ENCLOSING TASK's (or
 * generator's) top-level block — every caller already has `task->b` in hand
 * for exactly this purpose, so no new state is threaded to supply it either.
 *
 * Three alternatives were considered and rejected, for the (line, col) half
 * of the key:
 *   - the RESOLVED DECLARATION (a pointer or a table index): neither
 *     collect_spawn_futures nor find_tryprop_root_union_type resolves one
 *     through a cg_t at these call sites (they only have the callee AST
 *     node), and a raw pointer value would not be byte-deterministic across
 *     compiler runs — required for the checked-in compiler passes and the
 *     build-time module emits (docs/two-stage-build.md);
 *   - a THREADED SHARED COUNTER (bumped once per occurrence as the
 *     collection walk and the emitter's own, separate walk each visit a
 *     node): needs the two walks to visit every node in lock-step to agree
 *     on a number, which a change landing in one walk but not its sibling
 *     would silently break — the exact drift class this whole naming family
 *     exists to prevent, and exactly why the occurrence ordinal above is
 *     RE-DERIVED per call instead of threaded as shared state;
 *   - the STATEMENT'S OWN AST POINTER: same non-determinism problem as the
 *     declaration pointer, one level up.
 * Line/col needs neither: it is the codebase's existing site-identity idiom
 * (@ref cg_fault_site_index) used here as a plain composed string instead of
 * a shared cg-side table, because collection and emission are separate
 * passes over the same tree that share no state — each must re-derive the
 * identical key from the AST node alone, which (line, col, ordinal), with no
 * lookup, already does.
 *
 * TRADE-OFF, ACCEPTED: keying on the call site gives each occurrence its
 * own struct field, giving up the reuse a shared key would allow for two
 * SEQUENTIAL discards of one declaration; a field per call site is never
 * wrong, only larger.
 *
 * Only DISCARD sites call this — a LET/ASSIGN-bound root keys on its own
 * (already call-site-unique) binding name via inline_spawn_future_name /
 * inline_tryprop_union_name directly and is untouched by this function.
 * The GIR1 bare `-> None` complex-extern dispatch (stmt_is_complex_none_call)
 * is ALSO untouched: its callee is always a free extern C symbol, never a
 * struct method, so the free-task-vs-method collision this function exists
 * to prevent cannot arise there.
 *
 * stmt_has_joining_escape (codegen_gate_spawn.c, which reads the exit plan per
 * escape) is a generic bare-TRYPROP recognizer: like node_count_escape_joins,
 * it is a whole-subtree "does this contain one" walk with no name to derive and
 * no temp to key, so it needs no change for this or any future revision of this
 * key scheme. */
static bool
inline_discard_call_key_site(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    if (hoisted_async_call_ok(cg, mod, n)) {
        return true;
    }
    /* an `if f(...)!:` / `return f(...)!` hoisted operand keys
     * its future on its statement the same way. */
    if ((n->kind == VELO_AST_IF || n->kind == VELO_AST_RETURN) &&
        stmt_tryprop_park_prop(cg, mod, n) != NULL &&
        node_is_async_user_call(cg, mod, n->a->a)) {
        return true;
    }
    return n->kind == VELO_AST_EXPR_STMT && n->a != NULL &&
           n->a->kind == VELO_AST_TRYPROP &&
           node_is_async_user_call(cg, mod, n->a->a);
}

/* Pre-order walk of @p n (see inline_discard_call_key's doc for the walk
 * order and why it needs no agreement with any OTHER walk over the same
 * tree) counting inline_discard_call_key_site matches that share @p site's
 * exact (line, col) into *count, stopping the instant @p site itself is
 * reached by POINTER identity and writing the running count — BEFORE this
 * site's own increment, so the first occurrence is ordinal 0 — into *ord.
 * Returns true once @p site has been found, which short-circuits the rest of
 * the walk on the way back out. */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *site;
    unsigned *count;
    unsigned *ord;
} inline_discard_call_walk_q_t;

static velo_ast_visit_t
inline_discard_call_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((inline_discard_call_walk_q_t *)ctx)->cg;
    uint16_t mod = ((inline_discard_call_walk_q_t *)ctx)->mod;
    const velo_ast_node_t *site = ((inline_discard_call_walk_q_t *)ctx)->site;
    unsigned *count = ((inline_discard_call_walk_q_t *)ctx)->count;
    unsigned *ord = ((inline_discard_call_walk_q_t *)ctx)->ord;
    if (inline_discard_call_key_site(cg, mod, n) && n->line == site->line &&
        n->col == site->col) {
        if (n == site) {
            *ord = *count;
            return VELO_AST_VISIT_STOP;
        }
        (*count)++;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
inline_discard_call_walk(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         const velo_ast_node_t *site, unsigned *count,
                         unsigned *ord)
{
    inline_discard_call_walk_q_t q = {cg, mod, site, count, ord};
    return velo_ast_visit(n, inline_discard_call_walk_visit, &q);
}

int
inline_discard_call_key(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *body,
                        const velo_ast_node_t *callee,
                        const velo_ast_node_t *site, char *out, size_t cap)
{
    unsigned count = 0;
    unsigned ord = 0;
    inline_discard_call_walk(cg, mod, body, site, &count, &ord);
    int n = snprintf(out, cap,
                     "%.*s" VELO_MANGLE_JOINT_INTERNAL
                     "L%uC%u" VELO_MANGLE_JOINT_INTERNAL "N%u",
                     (int)callee->text_len, callee->text, site->line, site->col,
                     ord);
    if (n >= 0 && (size_t)n < cap) {
        return n;
    }
    /* A callee name too long for the key: its head and a hash of the whole
     * name and the site, so two such calls keep distinct keys. */
    const uint32_t salt[3] = {site->line, site->col, ord};
    return (int)cg_name_clamped_base(callee->text, callee->text_len, salt, 3,
                                     out, cap);
}

/* @ref range_resumable_computed_stop (codegen_classify_internal.h). The stop
 * bound of a RESUMABLE range `for` (coop, or a plain park-bearing loop — both
 * lowered by emit_async_loop, both selected by loop_lowers_resumable, which
 * includes a park-free loop a labelled jump leaves or one holding a
 * `d.cancel()`) when that bound is a
 * COMPUTED expression (not an int literal or a bare name). Such a bound is
 * evaluated ONCE into a persisted STOP-role temp — matching the VM, which
 * materialises the range once, and immune to a body that mutates the bound's
 * inputs (e.g. `range(0, len(xs))` with an appending body). A literal/bare-name
 * bound stays inline (re-read; the gate proves a bare name is not reassigned),
 * so this returns NULL for it and the temp is never minted. */
const velo_ast_node_t *
range_resumable_computed_stop(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *fornode)
{
    if (fornode->kind != VELO_AST_FOR || fornode->b == NULL ||
        ctype_of(fornode->b) != CT_RANGE ||
        !loop_lowers_resumable(cg, mod, fornode)) {
        return NULL;
    }
    const velo_ast_node_t *rng = fornode->b;
    size_t na = rng->items.count;
    const velo_ast_node_t *stop_e = rng->items.items[na >= 2 ? 1 : 0];
    if (stop_e == NULL || stop_e->kind == VELO_AST_INT ||
        stop_e->kind == VELO_AST_IDENT) {
        return NULL;
    }
    return stop_e;
}

/* @ref range_resumable_computed_step (codegen_classify_internal.h). */
const velo_ast_node_t *
range_resumable_computed_step(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *fornode)
{
    if (fornode->kind != VELO_AST_FOR || fornode->b == NULL ||
        ctype_of(fornode->b) != CT_RANGE || fornode->b->items.count < 3 ||
        range_step_literal_sign(fornode->b) != 0 ||
        !loop_lowers_resumable(cg, mod, fornode)) {
        return NULL;
    }
    return fornode->b->items.items[2];
}
