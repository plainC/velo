/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_rx.c
 * @brief The RECEIVE SUMMARY: which request channels each task may take a
 *        call off, stamped for the quiescence rule's exact pass
 *        (lang_cluster.c, velo_chan_rx_held).
 *
 * Runs at the back of the RECORDING check, after every body and clone is
 * checked (it reads `resolved_decl` and `rtype`). Never fails the check: it
 * only stamps (ast.h, "THE RECEIVE SUMMARY").
 *
 * - TASK_DECL `rx_params`: bit k when the task may receive on its k-th
 *   parameter, a request channel — by a `recv` on it, or by passing it on
 *   to a parameter of a task it CALLS or SPAWNS that has the bit. A
 *   fixpoint over the top-level tasks (the bits only grow). A spawn of the
 *   task counts the child as a live receiver of that argument until it ends
 *   (velo_lang_reqstate_rx_hold).
 * - `Chan()` mint `rx_hold`: the minting task may itself receive on the
 *   local it binds — a `recv`, or a synchronous call that has the bit. Only
 *   a SPAWN hands the channel to another task's count; a call runs inside
 *   the minting task's own life.
 *
 * TRACKABLE NAMES. A received channel must be a bare name that is either a
 * parameter no statement rebinds, or a local every binding of which is a
 * `Chan()` mint (velo_ast_subtree_writes_name_unless: the language's one
 * name-write set). Anything else — a channel read from a field, a container
 * element, a call's result, a closure capture, a receive inside a method or
 * a lambda, a receiving task taken as a function value, a receiving
 * generator or variadic task, a request channel handed to a body-less
 * (`@extern`) task — makes the PROGRAM untrackable: every mint is
 * then stamped held, so the exact pass fails nothing and the coarse rule
 * stands. Over-holding only keeps a queue; under-holding would fail a call
 * a live task could still answer, so every doubt holds.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/chan.h" /* velo_lang_chan_type_is_request */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"

typedef struct {
    /* The top-level task whose body is walked, or NULL for code that is
     * not one (a method, a default): a receive there is untrackable. */
    velo_ast_node_t *task;
    /* The CALL of the SPAWN being visited (a pre-order walk sees the SPAWN
     * just before it). */
    const velo_ast_node_t *spawn_call;
    int lambda; /* nesting depth inside a lambda body */
    bool changed;
    bool untrack;
} rx_t;

static bool
rx_callee_named(const velo_ast_node_t *call, const char *name, uint32_t len)
{
    const velo_ast_node_t *c = call->a;
    return call->resolved_decl == NULL && c != NULL &&
           c->kind == VELO_AST_IDENT && c->text_len == len &&
           memcmp(c->text, name, len) == 0;
}

/* A `Chan(...)` mint: the builtin, never a user task of that name. */
static bool
rx_is_mint(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
           rx_callee_named(n, "Chan", 4) && n->rtype != NULL &&
           n->rtype->kind == VELO_LT_CHAN;
}

static bool
rx_write_is_mint(const velo_ast_node_t *w)
{
    return w->kind == VELO_AST_LET && rx_is_mint(w->b);
}

/* The index of @p d's parameter named @p name, or -1. */
static int
rx_param_index(const velo_ast_node_t *d, const char *name, uint32_t len)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->text_len == len &&
            memcmp(p->text, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool
rx_all_params_plain(const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM ||
            p->aux != VELO_AST_PARAM_NORMAL) {
            return false;
        }
    }
    return true;
}

typedef struct {
    const char *name;
    uint32_t len;
} rx_name_t;

static velo_ast_visit_t
rx_stamp_visit(const velo_ast_node_t *n, void *ctx)
{
    const rx_name_t *q = ctx;
    if (n->kind == VELO_AST_LET && n->text_len == q->len &&
        memcmp(n->text, q->name, q->len) == 0 && rx_is_mint(n->b)) {
        ((velo_ast_node_t *)n->b)->rx_hold = true;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Channel expression @p e reaches a receive of the current task; @p via_spawn
 * when it gets there through a spawned child (which counts itself). */
static void
rx_contribute(rx_t *w, const velo_ast_node_t *e, bool via_spawn)
{
    if (w->task == NULL || w->lambda > 0 || e == NULL ||
        e->kind != VELO_AST_IDENT) {
        w->untrack = true;
        return;
    }
    const velo_ast_node_t *body = w->task->b;
    int k = rx_param_index(w->task, e->text, e->text_len);
    if (k >= 0) {
        if ((unsigned)k >= VELO_AST_RX_MAX_PARAMS ||
            velo_ast_subtree_writes_name(body, e->text, e->text_len)) {
            w->untrack = true;
            return;
        }
        uint32_t bit = 1u << (unsigned)k;
        if ((w->task->rx_params & bit) == 0) {
            w->task->rx_params |= bit;
            w->changed = true;
        }
        return;
    }
    if (!velo_ast_subtree_writes_name(body, e->text, e->text_len) ||
        velo_ast_subtree_writes_name_unless(body, e->text, e->text_len,
                                            rx_write_is_mint)) {
        w->untrack = true; /* not a local, or one bound otherwise too */
        return;
    }
    if (!via_spawn) {
        rx_name_t q = {e->text, e->text_len};
        (void)velo_ast_visit(body, rx_stamp_visit, &q);
    }
}

/* A call or spawn of a body-less task (`@extern`, a coroutine) handed a
 * request channel: what the C side does with it is not visible here. */
static bool
rx_bodyless_takes_request(const velo_ast_node_t *n)
{
    const velo_ast_node_t *t = n->resolved_decl;
    if (t == NULL || t->kind != VELO_AST_TASK_DECL || t->b != NULL) {
        return false;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = n->items.items[i];
        if (a != NULL && a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        if (a != NULL && velo_lang_chan_type_is_request(a->rtype)) {
            return true;
        }
    }
    return false;
}

static void
rx_call(rx_t *w, const velo_ast_node_t *n)
{
    if (rx_callee_named(n, "recv", 4) &&
        (n->items.count == 1 || n->items.count == 2)) {
        const velo_ast_node_t *ch = n->items.items[0];
        if (velo_lang_chan_type_is_request(ch->rtype)) {
            rx_contribute(w, ch, false);
        } else if (ch->rtype == NULL || ch->rtype->kind != VELO_LT_CHAN) {
            w->untrack = true; /* an unrecorded channel type */
        }
        return;
    }
    const velo_ast_node_t *t = n->resolved_decl;
    if (rx_bodyless_takes_request(n)) {
        w->untrack = true; /* C code may take calls off it, unseen */
        return;
    }
    if (t == NULL || t->kind != VELO_AST_TASK_DECL || t->rx_params == 0) {
        return;
    }
    velo_bind_result_t res;
    char err[64];
    const velo_ast_node_t *at = NULL;
    if (!rx_all_params_plain(t) ||
        velo_ast_bind_call(n, t, 0, VELO_AST_BIND_MAX, &res, err, sizeof err,
                           &at) < 0) {
        w->untrack = true;
        return;
    }
    bool via_spawn = n == w->spawn_call;
    for (int k = 0; k < res.nfixed && (unsigned)k < VELO_AST_RX_MAX_PARAMS;
         k++) {
        if ((t->rx_params & (1u << (unsigned)k)) == 0) {
            continue;
        }
        const velo_ast_node_t *arg = res.fixed[k];
        const velo_ast_node_t *p = t->items.items[k];
        if (arg == NULL || arg == p->b) {
            w->untrack = true; /* a defaulted channel: no caller's name */
            return;
        }
        rx_contribute(w, arg, via_spawn);
    }
}

static void rx_walk(rx_t *w, const velo_ast_node_t *n);

static velo_ast_visit_t
rx_visit(const velo_ast_node_t *n, void *ctx)
{
    rx_t *w = ctx;
    if (w->untrack) {
        return VELO_AST_VISIT_STOP;
    }
    switch (n->kind) {
    case VELO_AST_TASK_DECL:
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_ENUM_DECL:
        /* A template's body was never recorded; its clones are walked. */
        return velo_ast_decl_is_generic(n) ? VELO_AST_VISIT_SKIP
                                           : VELO_AST_VISIT_DESCEND;
    case VELO_AST_LAMBDA:
        w->lambda++;
        rx_walk(w, n->a);
        w->lambda--;
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_SPAWN:
        w->spawn_call = n->a;
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_CALL:
        rx_call(w, n);
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_IDENT:
    case VELO_AST_ATTR:
        /* A task taken as a VALUE: a call through it is not traced. */
        if (n->resolved_decl != NULL &&
            n->resolved_decl->kind == VELO_AST_TASK_DECL &&
            n->resolved_decl->rx_params != 0) {
            w->untrack = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    default:
        return VELO_AST_VISIT_DESCEND;
    }
}

static void
rx_walk(rx_t *w, const velo_ast_node_t *n)
{
    (void)velo_ast_visit(n, rx_visit, w);
}

/* Walk declaration @p d: a top-level task's body as @p task, its parameter
 * defaults (and anything else) as code that is no task's own. */
static void
rx_walk_decl(rx_t *w, velo_ast_node_t *d, velo_ast_node_t *task)
{
    w->task = NULL;
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM) {
            rx_walk(w, p->b);
        }
    }
    w->task = task;
    rx_walk(w, d->b);
    w->task = NULL;
}

static velo_ast_visit_t
rx_reset_visit(const velo_ast_node_t *n, void *ctx)
{
    bool *any_recv = ctx;
    velo_ast_node_t *m = (velo_ast_node_t *)n;
    m->rx_hold = false;
    m->rx_params = 0;
    if (n->kind == VELO_AST_CALL && rx_callee_named(n, "recv", 4) &&
        (n->items.count == 1 || n->items.count == 2)) {
        const velo_ast_node_t *ch = n->items.items[0];
        if (ch->rtype == NULL || ch->rtype->kind != VELO_LT_CHAN ||
            velo_lang_chan_type_is_request(ch->rtype)) {
            *any_recv = true;
        }
    }
    if (n->kind == VELO_AST_CALL && rx_bodyless_takes_request(n)) {
        *any_recv = true;
    }
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
rx_hold_all_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    velo_ast_node_t *m = (velo_ast_node_t *)n;
    m->rx_params = 0;
    if (rx_is_mint(n)) {
        m->rx_hold = true;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Every top-level, non-template task with a body. */
static bool
rx_is_task(const velo_ast_node_t *d)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           !velo_ast_decl_is_generic(d);
}

void
tc_mark_rx_summary(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    bool any_recv = false;
    (void)velo_ast_visit(program, rx_reset_visit, &any_recv);
    if (!any_recv) {
        return; /* no task can take a call: nothing is held */
    }
    rx_t w;
    memset(&w, 0, sizeof w);
    size_t nitems = program->items.count;
    do {
        w.changed = false;
        for (size_t i = 0; i < nitems && !w.untrack; i++) {
            velo_ast_node_t *d = program->items.items[i];
            if (rx_is_task(d)) {
                rx_walk_decl(&w, d, d);
            }
        }
    } while (w.changed && !w.untrack);
    /* With the bits final: everything that is not a top-level task's body
     * (a method, a struct default) must not receive, and a task with bits
     * must be one a spawn binds plainly. */
    for (size_t i = 0; i < nitems && !w.untrack; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d == NULL || velo_ast_decl_is_generic(d)) {
            continue;
        }
        if (rx_is_task(d)) {
            if (d->rx_params != 0 &&
                (d->is_generator || !rx_all_params_plain(d))) {
                w.untrack = true;
            }
        } else if (d->kind != VELO_AST_TASK_DECL) {
            w.task = NULL;
            rx_walk(&w, d);
        }
    }
    if (w.untrack) {
        (void)velo_ast_visit(program, rx_hold_all_visit, NULL);
    }
}
