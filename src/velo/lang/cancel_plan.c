/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared cancel plan. Design: docs/defer-on-cancel-
 * design.md §4-§5; the contract and the readers are cancel_plan.h's.
 *
 * HOW THE WALK IS SHAPED. One pass over the body in EVALUATION order, holding
 * the lexical state a backend holds at the same point — the chain head (the
 * last obligation armed and still in force), the armed-defer count, the open
 * Domain scopes (each with its join obligation and its ENTRY head / defer
 * floor) and the enclosing loops (each with the scope count at its entry, so
 * a `break`/`continue` knows which scopes it leaves). A BLOCK saves and
 * restores the head and the defer count, which is how a defer stops being
 * armed when its block exits — the walk's equivalent of both compilers'
 * `n_defers = mark` / `n_eu_defers = mark` — and why a defer in a loop body
 * or a branch is on the chain of a park only inside that body or branch.
 *
 * Every park records the head it was reached with, PLUS the explicit triple a
 * backend site passes (§4.3). The two join kinds take theirs from the SCOPE,
 * never from the walk's current state: at a fall-through join the scope's
 * block has already exited (its defers ran), and at an escape edge the
 * scope's defers were inlined before its join — in both, the head is the
 * scope's own join, whose successor is what was armed at its entry.
 *
 * THE EXIT PLAN READS THIS SAME WALK (plan_walk.h): at every
 * escape — `return` / `fail` / `!` / `break` / `continue` and a Domain's
 * fall-through — the walk hands its callback the chain head and the floor
 * the edge stops at, so the order an escape runs its defers and joins in is
 * this walk's chain, never a second walker's floors. A cancel-plan build
 * passes no callback. */

#include "velo/lang/cancel_plan.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"   /* velo_lang_meta_native_index */
#include "velo/lang/native.h" /* the TLS begin rows */
#include "velo/lang/plan_walk.h"
#include "velo/lang/type.h"
#include "velo/lang/waits.h"

/* ------------------------------------------------------------ the ids --- */

static const char *const g_park_ids[VELO_LANG_CANCEL_PARK_KIND_COUNT] = {
    [VELO_LANG_CANCEL_PARK_SLEEP] = "sleep",
    [VELO_LANG_CANCEL_PARK_AWAIT] = "await",
    [VELO_LANG_CANCEL_PARK_SELECT] = "select",
    [VELO_LANG_CANCEL_PARK_COOP_YIELD] = "coop-yield",
    [VELO_LANG_CANCEL_PARK_CHAN_FOR] = "chan-for",
    [VELO_LANG_CANCEL_PARK_PARKING_CALL] = "parking-call",
    [VELO_LANG_CANCEL_PARK_CALL] = "call",
    [VELO_LANG_CANCEL_PARK_FILE_IO] = "file-io",
    [VELO_LANG_CANCEL_PARK_SCOPE_JOIN] = "scope-join",
    [VELO_LANG_CANCEL_PARK_ESCAPE_JOIN] = "escape-join",
};

static const char *const g_ob_ids[VELO_LANG_CANCEL_OB_KIND_COUNT] = {
    [VELO_LANG_CANCEL_OB_DEFER] = "defer",
    [VELO_LANG_CANCEL_OB_ERRDEFER] = "errdefer",
    [VELO_LANG_CANCEL_OB_SCOPE_JOIN] = "join",
    [VELO_LANG_CANCEL_OB_CALL_JOIN] = "call-join",
    [VELO_LANG_CANCEL_OB_TXN_ABORT] = "txn-abort",
};

const char *
velo_lang_cancel_park_kind_id(velo_lang_cancel_park_kind_t kind)
{
    return (unsigned)kind < VELO_LANG_CANCEL_PARK_KIND_COUNT ? g_park_ids[kind]
                                                             : "?";
}

const char *
velo_lang_cancel_ob_kind_id(velo_lang_cancel_ob_kind_t kind)
{
    return (unsigned)kind < VELO_LANG_CANCEL_OB_KIND_COUNT ? g_ob_ids[kind]
                                                           : "?";
}

/* ----------------------------------------------------------- the walk --- */

typedef struct {
    int32_t ob;            /* its SCOPE_JOIN obligation */
    int32_t entry_head;    /* the head when it opened */
    uint32_t entry_defers; /* the armed-defer count when it opened */
} cp_scope_t;

/* The FOR / WHILE, the open scopes and the chain head at its entry. */
typedef velo_lang_plan_loop_t cp_loop_t;

typedef struct {
    velo_lang_cancel_plan_t *plan;
    size_t obs_cap;
    size_t parks_cap;
    velo_lang_waits_t *waits;
    int32_t head;
    uint32_t defers;
    cp_scope_t *scopes;
    uint32_t nscopes;
    uint32_t scopes_cap;
    cp_loop_t *loops;
    uint32_t nloops;
    uint32_t loops_cap;
    const velo_ast_node_t *in_defer;
    const velo_ast_node_t *in_lambda;
    /* The chain head a BLOCK held at its end, before it restored the head
     * it was entered with: a Domain's fall-through edge runs from here. */
    int32_t block_end_head;
    /* The exit plan's escape sink (plan_walk.h); NULL for a cancel plan. */
    velo_lang_plan_escape_fn on_escape;
    /* The exit plan's loop-table sink; NULL otherwise. */
    velo_lang_plan_loop_fn on_loop;
    /* The fault plan's site sink; NULL otherwise. */
    velo_lang_plan_site_fn on_site;
    /* The generator plan's yield sink; NULL otherwise. */
    velo_lang_plan_escape_fn on_yield;
    /* The generator plan's RESUME STATES sink; NULL
     * otherwise. */
    velo_lang_plan_resume_fn on_resume;
    /* The statement being walked (cp_stmt; NULL at the body's top): the
     * owner a head / lambda / nested statement is reported with. */
    const velo_ast_node_t *cur_stmt;
    void *escape_ctx;
    bool oom;
} cp_t;

static void cp_stmt(cp_t *c, const velo_ast_node_t *n);
static void cp_expr(cp_t *c, const velo_ast_node_t *n);
static void cp_site(cp_t *c, velo_lang_plan_site_kind_t kind,
                    const velo_ast_node_t *n);

static bool
cp_grow(void **arr, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) {
        return true;
    }
    size_t nc = *cap == 0 ? 16 : *cap * 2;
    while (nc < need) {
        nc *= 2;
    }
    void *na = realloc(*arr, nc * elem);
    if (na == NULL) {
        return false;
    }
    *arr = na;
    *cap = nc;
    return true;
}

static int32_t
cp_add_ob(cp_t *c, velo_lang_cancel_ob_kind_t kind, const velo_ast_node_t *node,
          int32_t prev, uint32_t scope)
{
    velo_lang_cancel_plan_t *p = c->plan;
    if (c->oom ||
        !cp_grow((void **)&p->obs, &c->obs_cap, p->n_obs + 1, sizeof *p->obs)) {
        c->oom = true;
        return -1;
    }
    p->obs[p->n_obs] = (velo_lang_cancel_ob_t){.kind = kind,
                                               .node = node,
                                               .prev = prev,
                                               .scope = scope,
                                               .in_defer = c->in_defer};
    return (int32_t)p->n_obs++;
}

static void
cp_add_park(cp_t *c, velo_lang_cancel_park_kind_t kind,
            const velo_ast_node_t *node, uint32_t defer_top,
            uint32_t scope_depth, int32_t joining, int32_t head,
            int32_t call_join, unsigned backends)
{
    velo_lang_cancel_plan_t *p = c->plan;
    if (c->oom || !cp_grow((void **)&p->parks, &c->parks_cap, p->n_parks + 1,
                           sizeof *p->parks)) {
        c->oom = true;
        return;
    }
    if (c->in_lambda != NULL) {
        /* The C backend declines a lambda that can park (codegen_gate.c's
         * lambda arm), so a park in one exists on the VM alone. */
        backends &= VELO_LANG_CANCEL_ON_VM;
    }
    p->parks[p->n_parks++] = (velo_lang_cancel_park_t){
        .kind = kind,
        .node = node,
        .defer_top = defer_top,
        .scope_depth = scope_depth,
        .joining_scope = joining,
        .head = head,
        .call_join = call_join,
        .backends = backends,
        .in_defer = c->in_defer,
        .in_lambda = c->in_lambda,
    };
    /* a native park is a native resume state, numbered here --
     * except a coop loop's per-pass yield, numbered at its loop's entry
     * (cp_loop). */
    if (c->on_resume != NULL && (backends & VELO_LANG_CANCEL_ON_NATIVE) != 0 &&
        kind != VELO_LANG_CANCEL_PARK_COOP_YIELD) {
        c->on_resume(c->escape_ctx, VELO_LANG_PLAN_RESUME_PARK, node, joining);
    }
}

/* A direct `accept_tls` / `connect_tls`: a call bound to a
 * body-less `@native` whose registry row begins a TLS session. Never a park
 * (cancel_plan.h), but natively a resume LABEL. Keyed on the resolved
 * declaration's row, never the callee's name -- the C backend's
 * tls_park_kind_of rule. */
static bool
cp_tls_begin(const velo_ast_node_t *n)
{
    const velo_ast_node_t *d = n->resolved_decl;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
        return false;
    }
    int row = velo_lang_meta_native_index(d);
    if (row < 0) {
        return false;
    }
    velo_nat_park_t k = velo_lang_native_at(row)->park;
    return k == VELO_NAT_PARK_TLS_ACCEPT || k == VELO_NAT_PARK_TLS_CONNECT;
}

/* An ORDINARY park: the current lexical head and stacks. */
static void
cp_park_here(cp_t *c, velo_lang_cancel_park_kind_t kind,
             const velo_ast_node_t *node, unsigned backends)
{
    cp_add_park(c, kind, node, c->defers, c->nscopes, -1, c->head, -1,
                backends);
}

/* The join of open scope @p k at a node that LEAVES it (or, for the
 * fall-through join, has just left its block): head = the scope's own join,
 * defer floor = its entry's (§4.3). */
static void
cp_park_join(cp_t *c, velo_lang_cancel_park_kind_t kind,
             const velo_ast_node_t *node, uint32_t k)
{
    const cp_scope_t *s = &c->scopes[k];
    cp_add_park(c, kind, node, s->entry_defers, k + 1, (int32_t)k, s->ob, -1,
                VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
}

/* An escape that leaves every open scope down to (not including) depth
 * @p floor: one join per scope, innermost first — the exit plan's order
 * (exit_plan.h), which both backends' escape edges read. */
static void
cp_escape_joins(cp_t *c, const velo_ast_node_t *node, uint32_t floor)
{
    for (uint32_t k = c->nscopes; k > floor; k--) {
        cp_park_join(c, VELO_LANG_CANCEL_PARK_ESCAPE_JOIN, node, k - 1);
    }
}

/* Report escape @p node to the exit plan's sink, if any: it runs the chain
 * from @p head down to (not including) @p floor; @p target is a
 * break/continue's target loop index, else -1. */
static void
cp_note_escape(const cp_t *c, const velo_ast_node_t *node, int32_t head,
               int32_t floor, int32_t target)
{
    if (c->on_escape == NULL || c->oom) {
        return;
    }
    velo_lang_plan_escape_t e = {
        .node = node,
        .head = head,
        .floor = floor,
        .obs = c->plan->obs,
        .loops = c->loops,
        .nloops = c->nloops,
        .target = target,
        .in_defer = c->in_defer,
        .in_lambda = c->in_lambda,
    };
    c->on_escape(c->escape_ctx, &e);
}

/* Report YIELD @p node to the generator plan's sink, if any: a suspension
 * with the chain armed there (plan_walk.h). */
static void
cp_note_yield(const cp_t *c, const velo_ast_node_t *node)
{
    if (c->on_yield == NULL || c->oom) {
        return;
    }
    velo_lang_plan_escape_t e = {
        .node = node,
        .head = c->head,
        .floor = -1,
        .obs = c->plan->obs,
        .loops = c->loops,
        .nloops = c->nloops,
        .target = -1,
        .in_defer = c->in_defer,
        .in_lambda = c->in_lambda,
    };
    c->on_yield(c->escape_ctx, &e);
}

static void
cp_block(cp_t *c, const velo_ast_node_t *b)
{
    if (b == NULL) {
        c->block_end_head = c->head;
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        cp_stmt(c, b);
        c->block_end_head = c->head;
        return;
    }
    int32_t head = c->head;
    uint32_t defers = c->defers;
    for (size_t i = 0; i < b->items.count; i++) {
        cp_stmt(c, b->items.items[i]);
    }
    c->block_end_head = c->head;
    c->head = head;
    c->defers = defers;
}

static bool
cp_name_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

static velo_lang_type_kind_t
cp_kind(const velo_ast_node_t *n)
{
    return n != NULL && n->rtype != NULL ? n->rtype->kind : VELO_LT_ANY;
}

/* A CALL: its operands first (the receiver / callee expression, then the
 * arguments — both evaluated before the call runs), then the call itself. */
static void
cp_call(cp_t *c, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (callee != NULL && callee->kind != VELO_AST_IDENT) {
        /* A method call's operand is its receiver; a call through a
         * function-typed FIELD evaluates the whole field read. */
        cp_expr(c, callee->kind == VELO_AST_ATTR &&
                           !velo_ast_call_is_field_value(n)
                       ? callee->a
                       : callee);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        cp_expr(c, n->items.items[i]);
    }
    /* A GENERATOR call is the eager driver (or a lazy `for`'s instance): the
     * body runs as a generator, which can never park (a parking pull
     * faults), so it is no resume point. */
    if (n->resolved_decl != NULL && n->resolved_decl->is_generator) {
        return;
    }
    /* Each backend's own notion of a park (waits.h's modes): the native one
     * has a callee that reaches only an `accept_tls` / `connect_tls` park
     * POSITION or a `reply` (natively that callee is a state-machine task
     * the caller spawns and awaits; on the VM its frames never suspend) — so
     * a call is a park on both, on one, or on neither. */
    velo_lang_wait_reach_t nat =
        velo_lang_waits_call(c->waits, n, VELO_LANG_WAIT_MODE_NATIVE);
    velo_lang_wait_reach_t vm =
        velo_lang_waits_call(c->waits, n, VELO_LANG_WAIT_MODE_VM);
    if (c->on_resume != NULL && nat == VELO_LANG_WAIT_NONE &&
        c->in_lambda == NULL && cp_tls_begin(n)) {
        c->on_resume(c->escape_ctx, VELO_LANG_PLAN_RESUME_LABEL, n, -1);
    }
    if (nat == VELO_LANG_WAIT_NONE && vm == VELO_LANG_WAIT_NONE) {
        return;
    }
    unsigned on = 0;
    if (vm != VELO_LANG_WAIT_NONE) {
        on |= VELO_LANG_CANCEL_ON_VM;
    }
    if (nat != VELO_LANG_WAIT_NONE) {
        on |= VELO_LANG_CANCEL_ON_NATIVE;
    }
    if (nat == VELO_LANG_WAIT_CALLEE) {
        /* Natively the caller spawns the callee and awaits it: a child that
         * must be cancel-joined BEFORE anything this body armed (§4.1). */
        int32_t cj =
            cp_add_ob(c, VELO_LANG_CANCEL_OB_CALL_JOIN, n, c->head, c->nscopes);
        cp_add_park(c, VELO_LANG_CANCEL_PARK_CALL, n, c->defers, c->nscopes, -1,
                    c->head, cj, on);
        return;
    }
    if (vm == VELO_LANG_WAIT_CALLEE) {
        cp_park_here(c, VELO_LANG_CANCEL_PARK_CALL, n, on);
        return;
    }
    /* The call itself parks: a direct park on the VM is one natively too,
     * except a print or write the VM runs without parking natively
     * (nopark_plan.h), which is a VM park alone. */
    assert(nat != VELO_LANG_WAIT_NONE || cp_name_is(callee, "print") ||
           cp_name_is(callee, "write"));
    cp_park_here(c, VELO_LANG_CANCEL_PARK_PARKING_CALL, n, on);
}

static void
cp_children(cp_t *c, const velo_ast_node_t *n)
{
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            c->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            cp_expr(c, kids[i]);
        }
        free((void *)kids);
        return;
    }
    cp_expr(c, n->a);
    cp_expr(c, n->b);
    cp_expr(c, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        cp_expr(c, n->items.items[i]);
    }
}

static void
cp_expr(cp_t *c, const velo_ast_node_t *n)
{
    if (n == NULL || c->oom) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_CALL:
        cp_call(c, n);
        return;
    case VELO_AST_AWAIT:
        cp_expr(c, n->a);
        cp_park_here(c, VELO_LANG_CANCEL_PARK_AWAIT, n,
                     VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
        return;
    case VELO_AST_SPAWN: {
        /* A spawn MINTS a future and never parks: only its operands — the
         * spawned call's receiver and arguments, and a priority band — run
         * in this task. The call itself runs in the child. */
        const velo_ast_node_t *call = n->a;
        if (call != NULL && call->kind == VELO_AST_CALL) {
            const velo_ast_node_t *callee = call->a;
            if (callee != NULL && callee->kind == VELO_AST_ATTR) {
                cp_expr(c, callee->a);
            }
            for (size_t i = 0; i < call->items.count; i++) {
                cp_expr(c, call->items.items[i]);
            }
        } else {
            cp_expr(c, call);
        }
        cp_expr(c, n->b);
        return;
    }
    case VELO_AST_TRYPROP:
        /* `<expr> !`: the operand, then the error edge — which leaves every
         * open scope of the body, joining each. */
        cp_expr(c, n->a);
        cp_note_escape(c, n, c->head, -1, -1);
        cp_escape_joins(c, n, 0);
        return;
    case VELO_AST_COMPREHENSION:
        cp_expr(c, n->c); /* the iterable, once */
        if (cp_kind(n->c) == VELO_LT_FILE && c->waits != NULL &&
            velo_lang_waits_has_pipe(c->waits)) {
            cp_park_here(c, VELO_LANG_CANCEL_PARK_FILE_IO, n,
                         VELO_LANG_CANCEL_ON_VM);
        }
        cp_expr(c, n->a);
        cp_expr(c, n->b);
        for (size_t i = 0; i < n->items.count; i++) {
            cp_expr(c, n->items.items[i]);
        }
        return;
    case VELO_AST_LAMBDA: {
        /* Its own frame: nothing of this body is armed in it. */
        int32_t head = c->head;
        uint32_t defers = c->defers;
        uint32_t nscopes = c->nscopes;
        uint32_t nloops = c->nloops;
        const velo_ast_node_t *in_lambda = c->in_lambda;
        cp_site(c, VELO_LANG_PLAN_SITE_LAMBDA, n);
        c->head = -1;
        c->defers = 0;
        c->nscopes = 0;
        c->nloops = 0;
        c->in_lambda = n;
        cp_expr(c, n->a);
        c->head = head;
        c->defers = defers;
        c->nscopes = nscopes;
        c->nloops = nloops;
        c->in_lambda = in_lambda;
        return;
    }
    default:
        cp_children(c, n);
        return;
    }
}

/* The fault plan's site reports (plan_walk.h): a statement
 * as cp_stmt enters it, a head as it is walked, a lambda as cp_expr meets
 * it — each with the statement in force as its owner. */
static void
cp_site(cp_t *c, velo_lang_plan_site_kind_t kind, const velo_ast_node_t *n)
{
    if (c->on_site != NULL && n != NULL) {
        /* A statement head is never a CALL_JOIN: that obligation only ever
         * heads its own call park's chain. */
        const velo_ast_node_t *armed =
            c->head >= 0 ? c->plan->obs[c->head].node : NULL;
        assert(c->head < 0 ||
               c->plan->obs[c->head].kind != VELO_LANG_CANCEL_OB_CALL_JOIN);
        c->on_site(c->escape_ctx, kind, n, c->cur_stmt, armed);
    }
}

/* A statement's HEAD expression: reported, then walked as an expression. */
static void
cp_head(cp_t *c, const velo_ast_node_t *n)
{
    cp_site(c, VELO_LANG_PLAN_SITE_HEAD, n);
    cp_expr(c, n);
}

static bool
cp_push_loop(cp_t *c, const velo_ast_node_t *n)
{
    size_t cap = c->loops_cap;
    if (!cp_grow((void **)&c->loops, &cap, (size_t)c->nloops + 1,
                 sizeof *c->loops)) {
        c->oom = true;
        return false;
    }
    c->loops_cap = (uint32_t)cap;
    c->loops[c->nloops++] = (cp_loop_t){
        .node = n, .entry_scopes = c->nscopes, .entry_head = c->head};
    return true;
}

/* The index into c->loops of the loop a `break`/`continue` @p n targets:
 * the loop labelled `n->text`, or the innermost; -1 when there is none (the
 * checker rejects that, so nothing is left). */
static int32_t
cp_loop_target(const cp_t *c, const velo_ast_node_t *n)
{
    for (uint32_t i = c->nloops; i > 0; i--) {
        const velo_ast_node_t *l = c->loops[i - 1].node;
        if (n->text == NULL ||
            (l->label != NULL && l->label_len == n->text_len &&
             memcmp(l->label, n->text, n->text_len) == 0)) {
            return (int32_t)(i - 1);
        }
    }
    return -1;
}

static void
cp_with(cp_t *c, const velo_ast_node_t *n)
{
    /* The deadline, the isolate argument and the session are evaluated
     * before the scope opens. (A deadline's own sub-park reuses the parked
     * statement's resume point, so it is no park point of its own.) */
    cp_head(c, n->a);
    cp_head(c, n->c);
    const velo_ast_node_t *session = velo_ast_with_session(n);
    if (session != NULL) {
        cp_head(c, session->a);
    }
    size_t cap = c->scopes_cap;
    if (!cp_grow((void **)&c->scopes, &cap, (size_t)c->nscopes + 1,
                 sizeof *c->scopes)) {
        c->oom = true;
        return;
    }
    c->scopes_cap = (uint32_t)cap;
    uint32_t k = c->nscopes;
    int32_t ob = cp_add_ob(c, VELO_LANG_CANCEL_OB_SCOPE_JOIN, n, c->head, k);
    if (c->oom) {
        return;
    }
    c->scopes[k] = (cp_scope_t){
        .ob = ob, .entry_head = c->head, .entry_defers = c->defers};
    c->nscopes++;
    c->head = ob;
    cp_block(c, n->b);
    /* The fall-through edge: the block's own defers, then its join. */
    cp_note_escape(c, n, c->block_end_head, c->scopes[k].entry_head, -1);
    /* The fall-through drain-join: the block's defers have run. */
    cp_park_join(c, VELO_LANG_CANCEL_PARK_SCOPE_JOIN, n, k);
    c->nscopes = k;
    c->head = c->scopes[k].entry_head;
    c->defers = c->scopes[k].entry_defers;
}

/* `with d.transaction():`: the collection is a head; the body runs with
 * the block's ABORT armed (a fault or an error exit inside it discards the
 * attempt first); its fall-through is an escape of its own, keyed on the
 * TRANSACTION, whose chain is that one ABORT (the exit plan turns it into the
 * COMMIT, §4.3): the checker leaves no defer in the body. */
static void
cp_txn(cp_t *c, const velo_ast_node_t *n)
{
    cp_head(c, n->a);
    int32_t entry = c->head;
    int32_t ob =
        cp_add_ob(c, VELO_LANG_CANCEL_OB_TXN_ABORT, n, c->head, c->nscopes);
    if (c->oom) {
        return;
    }
    c->head = ob;
    cp_block(c, n->b);
    cp_note_escape(c, n, ob, entry, -1);
    c->head = entry;
}

static void
cp_defer(cp_t *c, const velo_ast_node_t *n)
{
    int32_t prev = c->head;
    /* The body: only file I/O can park in it (S0). Whatever copy is
     * running, the defers armed BEFORE this one remain owed. */
    const velo_ast_node_t *in_defer = c->in_defer;
    c->in_defer = n;
    cp_block(c, n->b);
    c->in_defer = in_defer;
    c->head = cp_add_ob(
        c, n->flag ? VELO_LANG_CANCEL_OB_ERRDEFER : VELO_LANG_CANCEL_OB_DEFER,
        n, prev, c->nscopes);
    c->defers++;
}

static void
cp_loop(cp_t *c, const velo_ast_node_t *n)
{
    const velo_ast_node_t *body;
    if (n->kind == VELO_AST_FOR) {
        cp_head(c, n->b); /* the iterable, once */
        body = n->c;
    } else {
        body = n->b;
    }
    if (!cp_push_loop(c, n)) {
        return;
    }
    if (c->on_loop != NULL) {
        c->on_loop(c->escape_ctx, n, c->nloops - 1);
    }
    if (n->flag && c->on_resume != NULL && c->in_lambda == NULL) {
        /* the coop loop's resume state is its loop TOP, taken
         * natively before its body's states; its park (COOP_YIELD, below)
         * is keyed on the body. */
        c->on_resume(c->escape_ctx, VELO_LANG_PLAN_RESUME_COOP, body, -1);
    }
    if (n->kind == VELO_AST_FOR) {
        if (cp_kind(n->b) == VELO_LT_CHAN) {
            /* The per-iteration channel park, at the loop head. */
            cp_park_here(c, VELO_LANG_CANCEL_PARK_CHAN_FOR, n,
                         VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
        } else if (cp_kind(n->b) == VELO_LT_FILE && c->waits != NULL &&
                   (velo_lang_waits_has_pipe(c->waits) ||
                    velo_lang_waits_file_site(c->waits, n))) {
            cp_park_here(c, VELO_LANG_CANCEL_PARK_FILE_IO, n,
                         VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
        }
    }
    if (n->kind == VELO_AST_WHILE) {
        cp_head(c, n->a); /* the condition, every pass, before the body */
    }
    cp_block(c, body);
    if (n->flag) {
        /* The per-pass coop yield: after the pass's own defers ran. Keyed on
         * the loop's BODY block — never otherwise a park node — because a
         * `coop for` over a channel or a File already has its loop-head
         * park on the FOR node, and (node, joining_scope) is unique. */
        cp_park_here(c, VELO_LANG_CANCEL_PARK_COOP_YIELD, body,
                     VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
    }
    c->nloops--;
}

static void cp_stmt_core(cp_t *c, const velo_ast_node_t *n);

/* One statement: reported as a fault site (owner: the enclosing statement),
 * then walked with itself as the owner of everything beneath. */
static void
cp_stmt(cp_t *c, const velo_ast_node_t *n)
{
    if (n == NULL || c->oom) {
        return;
    }
    cp_site(c, VELO_LANG_PLAN_SITE_STMT, n);
    const velo_ast_node_t *outer = c->cur_stmt;
    c->cur_stmt = n;
    cp_stmt_core(c, n);
    c->cur_stmt = outer;
}

static void
cp_stmt_core(cp_t *c, const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_BLOCK:
        cp_block(c, n);
        return;
    case VELO_AST_DEFER:
        cp_defer(c, n);
        return;
    case VELO_AST_WITH:
        cp_with(c, n);
        return;
    case VELO_AST_TRANSACTION:
        cp_txn(c, n);
        return;
    case VELO_AST_FOR:
    case VELO_AST_WHILE:
        cp_loop(c, n);
        return;
    case VELO_AST_IF:
        cp_head(c, n->a);
        cp_block(c, n->b);
        if (n->c != NULL) {
            if (n->c->kind == VELO_AST_IF) {
                cp_stmt(c, n->c);
            } else {
                cp_block(c, n->c);
            }
        }
        return;
    case VELO_AST_MATCH:
        cp_head(c, n->a);
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            cp_head(c, arm->b); /* the guard */
            cp_block(c, arm->c);
        }
        return;
    case VELO_AST_SELECT:
        /* Every arm's future / duration is evaluated, then the ONE wait;
         * an arm body runs after it. */
        for (size_t i = 0; i < n->items.count; i++) {
            cp_head(c, n->items.items[i]->a);
        }
        cp_park_here(c, VELO_LANG_CANCEL_PARK_SELECT, n,
                     VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
        for (size_t i = 0; i < n->items.count; i++) {
            cp_block(c, n->items.items[i]->b);
        }
        return;
    case VELO_AST_SLEEP:
        cp_expr(c, n->a);
        cp_park_here(c, VELO_LANG_CANCEL_PARK_SLEEP, n,
                     VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM);
        return;
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
        /* The value first, then every open scope's join (§4.3: the head of
         * each is that scope's join — its defers were inlined before it). */
        cp_expr(c, n->a);
        cp_note_escape(c, n, c->head, -1, -1);
        cp_escape_joins(c, n, 0);
        return;
    case VELO_AST_YIELD:
        /* The value, then the suspension (never a park: a generator body
         * cannot park; the gen plan reads it as a resume point). */
        cp_expr(c, n->a);
        cp_note_yield(c, n);
        return;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        int32_t t = cp_loop_target(c, n);
        cp_note_escape(c, n, c->head, t >= 0 ? c->loops[t].entry_head : c->head,
                       t);
        cp_escape_joins(c, n, t >= 0 ? c->loops[t].entry_scopes : c->nscopes);
        return;
    }
    default:
        /* LET / ASSIGN / EXPR_STMT / DEL / RAISE / CANCEL / PASS …:
         * expressions. */
        cp_children(c, n);
        return;
    }
}

/* ---------------------------------------------------------- the API --- */

void
velo_lang_cancel_plan_destroy(velo_lang_cancel_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    free(plan->obs);
    free(plan->parks);
    free(plan);
}

/* Build @p decl's plan with the shared query context @p waits. */
static velo_error_code_t
cp_build(const velo_ast_node_t *decl, velo_lang_waits_t *waits,
         velo_lang_cancel_plan_t **out)
{
    velo_lang_cancel_plan_t *plan =
        (velo_lang_cancel_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    plan->is_generator = decl->is_generator;
    /* The BODY only. A parameter default is not walked: the VM compiles it
     * into each CALLER's chunk (compile_bound_args), so a park in one belongs
     * to no single body's plan — none exists in the corpus, and the call that
     * supplies it is already a CALL park (waits.h walks defaults). A
     * generator's body is walked too: it has no park, but its obligations
     * are the chain a fault in it runs, spawned or pulled. */
    cp_t c = {.plan = plan, .waits = waits, .head = -1};
    cp_block(&c, decl->b);
    free(c.scopes);
    free(c.loops);
    if (c.oom) {
        velo_lang_cancel_plan_destroy(plan);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    *out = plan;
    return VELO_SUCCESS;
}

/* The LAMBDAS of a parameter default. A default is compiled
 * into each CALLER (the VM's compile_bound_args, native's omitted-argument
 * lowering), so nothing else of it belongs to this body's plan -- but a
 * lambda in it is registered against THIS task (register_closures walks
 * defaults) and its helper function is emitted once, under this
 * task's plan; it is reported here, in its own frame, with no owner (a
 * lambda has no position of its own: corollary 2). Nothing else of the
 * default is walked. */
static void
cp_default_lambdas(cp_t *c, const velo_ast_node_t *n)
{
    if (n == NULL || c->oom) {
        return;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        cp_expr(c, n);
        return;
    }
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            c->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            cp_default_lambdas(c, kids[i]);
        }
        free((void *)kids);
        return;
    }
    cp_default_lambdas(c, n->a);
    cp_default_lambdas(c, n->b);
    cp_default_lambdas(c, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        cp_default_lambdas(c, n->items.items[i]);
    }
}

velo_error_code_t
velo_lang_plan_walk(const velo_ast_node_t *decl, velo_lang_waits_t *waits,
                    velo_lang_plan_escape_fn fn, velo_lang_plan_loop_fn on_loop,
                    velo_lang_plan_site_fn on_site,
                    velo_lang_plan_escape_fn on_yield, void *ctx)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* A scratch plan: the chain the escapes index lives in its obs. Walked
     * for a GENERATOR too — it never parks, but it returns and breaks. */
    velo_lang_cancel_plan_t *plan =
        (velo_lang_cancel_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    cp_t c = {.plan = plan,
              .waits = waits,
              .head = -1,
              .block_end_head = -1,
              .on_escape = fn,
              .on_loop = on_loop,
              .on_site = on_site,
              .on_yield = on_yield,
              .escape_ctx = ctx};
    cp_block(&c, decl->b);
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM) {
            cp_default_lambdas(&c, p->b);
        }
    }
    free(c.scopes);
    free(c.loops);
    velo_lang_cancel_plan_destroy(plan);
    return c.oom ? VELO_ERROR_OUT_OF_MEMORY : VELO_SUCCESS;
}

velo_error_code_t
velo_lang_plan_walk_resume(const velo_ast_node_t *decl,
                           velo_lang_waits_t *waits,
                           velo_lang_plan_resume_fn on_resume, void *ctx)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL ||
        decl->is_generator || waits == NULL || on_resume == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_lang_cancel_plan_t *plan =
        (velo_lang_cancel_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    plan->decl = decl;
    /* The BODY only, as cp_build walks it: a default's park belongs to the
     * caller's chunk, and its lambdas cannot park natively. */
    cp_t c = {.plan = plan,
              .waits = waits,
              .head = -1,
              .block_end_head = -1,
              .on_resume = on_resume,
              .escape_ctx = ctx};
    cp_block(&c, decl->b);
    free(c.scopes);
    free(c.loops);
    velo_lang_cancel_plan_destroy(plan);
    return c.oom ? VELO_ERROR_OUT_OF_MEMORY : VELO_SUCCESS;
}

velo_error_code_t
velo_lang_cancel_plan_create(const velo_ast_node_t *program,
                             const velo_ast_node_t *decl,
                             velo_lang_cancel_plan_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (program == NULL || decl == NULL || out == NULL ||
        decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_lang_waits_t *waits = velo_lang_waits_create(program);
    if (waits == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = cp_build(decl, waits, out);
    velo_lang_waits_destroy(waits);
    return rc;
}

const velo_lang_cancel_park_t *
velo_lang_cancel_plan_find(const velo_lang_cancel_plan_t *plan,
                           const velo_ast_node_t *node, int32_t joining_scope)
{
    if (plan == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->n_parks; i++) {
        if (plan->parks[i].node == node &&
            plan->parks[i].joining_scope == joining_scope) {
            return &plan->parks[i];
        }
    }
    return NULL;
}

int32_t
velo_lang_cancel_plan_run_head(const velo_lang_cancel_plan_t *plan,
                               const velo_lang_cancel_park_t *park,
                               unsigned backend)
{
    if (plan == NULL || park == NULL) {
        return -1;
    }
    /* THE HEAD EACH BACKEND RUNS, one copy (cancel_plan.h). Since S4 every
     * park runs its whole chain — nothing is left on the far side of a
     * slice boundary. The one difference between the backends is a CALL
     * park's: natively the callee is a separate, implicitly spawned task, so
     * the caller's chain begins with that child's CANCEL-JOIN (call_join);
     * on the VM the callee is frames ABOVE this one, whose own chains the
     * multi-frame driver runs first, so this frame's chain is the lexical
     * head. A park in a LAMBDA frame has head -1 by construction (a lambda
     * body is an expression: nothing is armed in it), and the frames below
     * it run their own chains. */
    int32_t head = park->head;
    if (backend == VELO_LANG_CANCEL_ON_NATIVE && park->call_join >= 0) {
        head = park->call_join;
    }
    /* Asserted, not assumed: a chain is made of the four obligation kinds,
     * and a CALL_JOIN only ever HEADS one (it is no obligation's
     * successor) — so a walk that met one past the head would be a plan
     * bug. */
    for (int32_t at = head; at >= 0; at = plan->obs[at].prev) {
        assert(plan->obs[at].kind < VELO_LANG_CANCEL_OB_KIND_COUNT);
        assert(at == head ||
               plan->obs[at].kind != VELO_LANG_CANCEL_OB_CALL_JOIN);
    }
    return head;
}

int32_t
velo_lang_cancel_plan_ob_of(const velo_lang_cancel_plan_t *plan,
                            const velo_ast_node_t *node)
{
    if (plan == NULL || node == NULL) {
        return -1;
    }
    for (size_t i = 0; i < plan->n_obs; i++) {
        const velo_lang_cancel_ob_t *ob = &plan->obs[i];
        if (ob->node == node && ob->kind != VELO_LANG_CANCEL_OB_CALL_JOIN) {
            return (int32_t)i;
        }
    }
    return -1;
}

bool
velo_lang_cancel_plan_has_chain(const velo_lang_cancel_plan_t *plan,
                                unsigned backend)
{
    if (plan == NULL) {
        return false;
    }
    for (size_t i = 0; i < plan->n_parks; i++) {
        if ((plan->parks[i].backends & backend) != 0 &&
            velo_lang_cancel_plan_run_head(plan, &plan->parks[i], backend) >=
                0) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
cp_has_defer_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_DEFER || n->kind == VELO_AST_TRANSACTION) {
        return VELO_AST_VISIT_STOP; /* a transaction arms its ABORT */
    }
    if (n->kind == VELO_AST_LAMBDA) {
        /* its own frame: nothing armed in it is this body's */
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
cp_has_defer(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, cp_has_defer_visit, NULL);
}

bool
velo_lang_cancel_body_has_defer(const velo_ast_node_t *decl)
{
    return decl != NULL && decl->kind == VELO_AST_TASK_DECL &&
           cp_has_defer(decl->b);
}

/* --------------------------------------------------------- the trace --- */

/* The name a park prints after its kind: a call's callee, or nothing. */
static void
cp_print_park_name(const velo_lang_cancel_park_t *pk, FILE *out)
{
    const velo_ast_node_t *n = pk->node;
    if (n->kind != VELO_AST_CALL || n->a == NULL) {
        return;
    }
    const velo_ast_node_t *callee = n->a;
    const velo_ast_node_t *r = n->resolved_decl;
    if (r != NULL && r->kind == VELO_AST_TASK_DECL && r->static_of != NULL &&
        r->src_name != NULL) {
        /* A static method's call names its minted task: show `P.make`. */
        fprintf(out, " '%.*s'", (int)r->src_name_len, r->src_name);
    } else if (callee->kind == VELO_AST_IDENT ||
               callee->kind == VELO_AST_ATTR) {
        fprintf(out, " '%.*s'", (int)callee->text_len, callee->text);
    } else {
        fprintf(out, " 'function value'");
    }
}

static void
cp_print_ob(const velo_lang_cancel_ob_t *ob, FILE *out)
{
    const velo_ast_node_t *n = ob->node;
    switch (ob->kind) {
    case VELO_LANG_CANCEL_OB_SCOPE_JOIN:
        if (n->text != NULL && n->text_len > 0) {
            fprintf(out, "join %.*s@%u", (int)n->text_len, n->text, n->line);
        } else {
            fprintf(out, "join@%u", n->line);
        }
        return;
    case VELO_LANG_CANCEL_OB_CALL_JOIN: {
        const velo_ast_node_t *callee = n->a;
        if (callee != NULL &&
            (callee->kind == VELO_AST_IDENT || callee->kind == VELO_AST_ATTR)) {
            fprintf(out, "call-join '%.*s'@%u", (int)callee->text_len,
                    callee->text, n->line);
        } else {
            fprintf(out, "call-join@%u", n->line);
        }
        return;
    }
    default:
        fprintf(out, "%s@%u", velo_lang_cancel_ob_kind_id(ob->kind), n->line);
        return;
    }
}

static void
cp_print_decl_name(const velo_ast_node_t *owner, const velo_ast_node_t *decl,
                   FILE *out)
{
    if (owner != NULL) {
        fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
    }
    fprintf(out, "%.*s", (int)decl->text_len, decl->text);
}

void
velo_lang_cancel_plan_print(const velo_lang_cancel_plan_t *plan,
                            const velo_ast_node_t *owner, FILE *out)
{
    if (plan == NULL || out == NULL) {
        return;
    }
    const velo_ast_node_t *d = plan->decl;
    fprintf(out, "cancel-plan: ");
    cp_print_decl_name(owner, d, out);
    if (plan->is_generator) {
        fprintf(out, "@%u: generator, never parks\n", d->line);
        return;
    }
    fprintf(out, "@%u: %zu park%s\n", d->line, plan->n_parks,
            plan->n_parks == 1 ? "" : "s");
    for (size_t i = 0; i < plan->n_parks; i++) {
        const velo_lang_cancel_park_t *pk = &plan->parks[i];
        fprintf(out, "park: ");
        cp_print_decl_name(owner, d, out);
        fprintf(out, "@%u:%u %s", pk->node->line, pk->node->col,
                velo_lang_cancel_park_kind_id(pk->kind));
        cp_print_park_name(pk, out);
        if (pk->joining_scope >= 0) {
            fprintf(out, " [%u/%u/%d]", pk->defer_top, pk->scope_depth,
                    (int)pk->joining_scope);
        } else {
            fprintf(out, " [%u/%u/-]", pk->defer_top, pk->scope_depth);
        }
        if ((pk->backends & VELO_LANG_CANCEL_ON_NATIVE) == 0) {
            fprintf(out, " vm-only");
        }
        if ((pk->backends & VELO_LANG_CANCEL_ON_VM) == 0) {
            fprintf(out, " native-only");
        }
        if (pk->in_defer != NULL) {
            fprintf(out, " in-defer@%u", pk->in_defer->line);
        }
        if (pk->in_lambda != NULL) {
            fprintf(out, " in-lambda@%u", pk->in_lambda->line);
        }
        fprintf(out, ":");
        int32_t at = pk->call_join >= 0 ? pk->call_join : pk->head;
        if (at < 0) {
            fprintf(out, " end");
        }
        for (bool first = true; at >= 0; first = false) {
            const velo_lang_cancel_ob_t *ob = &plan->obs[at];
            fprintf(out, first ? " " : ", ");
            cp_print_ob(ob, out);
            at = ob->prev;
        }
        fprintf(out, "\n");
    }
}

static bool
cp_traceable(const velo_ast_node_t *d, uint16_t mod_id)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == mod_id && !velo_ast_decl_is_generic(d);
}

static bool
cp_trace_one(const velo_ast_node_t *owner, const velo_ast_node_t *d,
             velo_lang_waits_t *waits, FILE *out)
{
    velo_lang_cancel_plan_t *plan = NULL;
    if (cp_build(d, waits, &plan) != VELO_SUCCESS) {
        return false;
    }
    velo_lang_cancel_plan_print(plan, owner, out);
    velo_lang_cancel_plan_destroy(plan);
    return true;
}

size_t
velo_lang_cancel_plan_trace(const velo_ast_node_t *program, uint16_t mod_id,
                            FILE *out)
{
    if (program == NULL || out == NULL) {
        return 0;
    }
    /* ONE query context for the whole trace, so its memo spans every body. */
    velo_lang_waits_t *waits = velo_lang_waits_create(program);
    if (waits == NULL) {
        return (size_t)-1;
    }
    size_t count = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (cp_traceable(d, mod_id)) {
            ok = cp_trace_one(NULL, d, waits, out);
            count++;
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == mod_id && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; ok && j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (cp_traceable(m, mod_id)) {
                    ok = cp_trace_one(d, m, waits, out);
                    count++;
                }
            }
        }
    }
    velo_lang_waits_destroy(waits);
    return ok ? count : (size_t)-1;
}
