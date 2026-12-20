/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_rmw.c
 * @brief The lost-update warning for a read-modify-write that crosses
 *        statements on a shared or served collection.
 *
 * `v = d[k]` then `d[k] = v + 1` is two operations with a gap between: another
 * task's update lands in it and is overwritten. The one-statement shape
 * (`d[k] = d[k] + 1`) is warned where the store is checked
 * (typecheck_shared.c, typecheck_served.c); this pass catches the same store
 * when its value reaches the read through a local.
 *
 * Per task body, in source order and flow-insensitive: a local assigned from
 * an expression that reads a handle (an index, a `get`, `len`, `in`, or a
 * tainted local) is TAINTED by that handle; a plain store into a handle whose
 * value mentions a local tainted by the same handle warns. A read or store in
 * a `with d.transaction():` block is a validated snapshot: a read made in the
 * block does not taint its own stores, but one made outside it does (the
 * block's write is blind), and a taint made inside persists after it.
 * A destructuring assignment is desugared by the parser to a temporary and
 * one plain assignment per target, so a tuple target is the same dataflow.
 * The arms of an `if`, a `match` and a loop body are alternatives: each starts
 * from the taints before it and the taints after the statement are the union
 * of the arms' (a loop and a `match` also keep the taints from before, for
 * the path that runs no arm), so `if c: v = d[k] else: v = 0` keeps the
 * taint and a rebind before the store inside one arm still clears it. A loop
 * body is walked twice (the second walk starts from what the first left),
 * which finds a store that precedes its read in the body, a value carried
 * round the loop; a store is warned once.
 * Known limits (false negatives, or a rare false positive): nested loops walk
 * their body twice only to a depth of three; a `select` arm is walked in
 * order, not as an alternative; the tables stop growing when full (fewer
 * warnings, and a store past 64 warned ones may warn twice).
 * A name match, not a binding match: a warning only, so a shadowing local can
 * only add one. A table that fills stops adding taints (fewer warnings).
 *
 * RUNS ON THE RECORDING CHECK ONLY: it reads the recorded handle types.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_visit.h"
#include "velo/lang/native.h" /* VELO_NAT_SERVED_SET */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"

#define RMW_MAX_TAINTS 128
#define RMW_MAX_WARNED 64
#define RMW_MAX_LOOP_DEPTH 3

typedef struct {
    const velo_ast_node_t *local;  /* the binding's node: its name */
    const velo_ast_node_t *handle; /* an IDENT naming the handle read */
    const velo_ast_node_t *txn;    /* the transaction it was read in, or NULL */
} rmw_taint_t;

typedef struct {
    tc_t *tc;
    rmw_taint_t taints[RMW_MAX_TAINTS];
    size_t ntaints;
    const velo_ast_node_t *txn; /* the transaction being walked, or NULL */
    unsigned loops;             /* loop nesting */
    const velo_ast_node_t *warned[RMW_MAX_WARNED]; /* stores already warned */
    size_t nwarned;
} rmw_t;

/* A copy of a taint table: the state before a statement's alternatives, or
 * the union of the states they left. */
typedef struct {
    rmw_taint_t *t;
    size_t n;
} rmw_snap_t;

static bool
rmw_same_name(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    return a->text_len == b->text_len &&
           memcmp(a->text, b->text, a->text_len) == 0;
}

/* An IDENT holding a shared or served collection handle. */
static bool
rmw_is_handle(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_IDENT || n->rtype == NULL) {
        return false;
    }
    switch (n->rtype->kind) {
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        return true;
    default:
        return false;
    }
}

/* The handle IDENT @p e reads directly (an index, a get / len, a served read
 * call, `in`), or NULL. */
static const velo_ast_node_t *
rmw_direct_read(const velo_ast_node_t *e)
{
    const velo_ast_node_t *base = NULL;
    if (e->kind == VELO_AST_INDEX) {
        base = e->a;
    } else if (e->kind == VELO_AST_CALL && e->items.count > 0 && e->a != NULL &&
               e->a->kind == VELO_AST_IDENT &&
               (e->flag || name_eq(e->a, "get") || name_eq(e->a, "len"))) {
        base = e->items.items[0];
    } else if (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_KW_IN) {
        base = e->b;
    }
    return rmw_is_handle(base) ? base : NULL;
}

static void
rmw_taint_drop(rmw_t *r, const velo_ast_node_t *local)
{
    size_t keep = 0;
    for (size_t i = 0; i < r->ntaints; i++) {
        if (!rmw_same_name(r->taints[i].local, local)) {
            r->taints[keep++] = r->taints[i];
        }
    }
    r->ntaints = keep;
}

/* Whether @p e mentions a local tainted by the handle @p h. In a transaction
 * a taint made in that same block is a validated snapshot read and does not
 * count; one made outside it (or in another block) does. */
static bool
rmw_mentions_taint(const rmw_t *r, const velo_ast_node_t *e,
                   const velo_ast_node_t *h)
{
    if (e == NULL) {
        return false;
    }
    if (e->kind == VELO_AST_IDENT) {
        for (size_t i = 0; i < r->ntaints; i++) {
            if (rmw_same_name(r->taints[i].local, e) &&
                rmw_same_name(r->taints[i].handle, h) &&
                (r->txn == NULL || r->taints[i].txn != r->txn)) {
                return true;
            }
        }
    }
    if (rmw_mentions_taint(r, e->a, h) || rmw_mentions_taint(r, e->b, h) ||
        rmw_mentions_taint(r, e->c, h)) {
        return true;
    }
    for (size_t i = 0; i < e->items.count; i++) {
        if (rmw_mentions_taint(r, e->items.items[i], h)) {
            return true;
        }
    }
    return false;
}

/* Whether @p e reads the handle @p h directly (the one-statement shape). */
static bool
rmw_reads_directly(const velo_ast_node_t *e, const velo_ast_node_t *h)
{
    if (e == NULL) {
        return false;
    }
    const velo_ast_node_t *base = rmw_direct_read(e);
    if (base != NULL && rmw_same_name(base, h)) {
        return true;
    }
    if (rmw_reads_directly(e->a, h) || rmw_reads_directly(e->b, h) ||
        rmw_reads_directly(e->c, h)) {
        return true;
    }
    for (size_t i = 0; i < e->items.count; i++) {
        if (rmw_reads_directly(e->items.items[i], h)) {
            return true;
        }
    }
    return false;
}

/* Taint @p local by every handle @p e reads, directly or through a tainted
 * local it mentions. */
static void
rmw_collect(rmw_t *r, const velo_ast_node_t *e, const velo_ast_node_t *local,
            rmw_taint_t *out, size_t *nout)
{
    if (e == NULL) {
        return;
    }
    const velo_ast_node_t *base = rmw_direct_read(e);
    if (base != NULL && *nout < RMW_MAX_TAINTS) {
        out[(*nout)++] =
            (rmw_taint_t){.local = local, .handle = base, .txn = r->txn};
    }
    if (e->kind == VELO_AST_IDENT) {
        for (size_t i = 0; i < r->ntaints && *nout < RMW_MAX_TAINTS; i++) {
            if (rmw_same_name(r->taints[i].local, e)) {
                out[(*nout)++] = (rmw_taint_t){.local = local,
                                               .handle = r->taints[i].handle,
                                               .txn = r->taints[i].txn};
            }
        }
    }
    rmw_collect(r, e->a, local, out, nout);
    rmw_collect(r, e->b, local, out, nout);
    rmw_collect(r, e->c, local, out, nout);
    for (size_t i = 0; i < e->items.count; i++) {
        rmw_collect(r, e->items.items[i], local, out, nout);
    }
}

/* Add @p t to the table unless the same (local, handle, transaction) is there
 * or the table is full. */
static void
rmw_add(rmw_t *r, const rmw_taint_t *t)
{
    for (size_t j = 0; j < r->ntaints; j++) {
        if (rmw_same_name(r->taints[j].local, t->local) &&
            rmw_same_name(r->taints[j].handle, t->handle) &&
            r->taints[j].txn == t->txn) {
            return;
        }
    }
    if (r->ntaints < RMW_MAX_TAINTS) {
        r->taints[r->ntaints++] = *t;
    }
}

/* `local = value` / `let local = value` replaces the local's taints; an
 * augmented assignment (@p keep) adds to them. */
static void
rmw_bind(rmw_t *r, const velo_ast_node_t *local, const velo_ast_node_t *value,
         bool keep)
{
    rmw_taint_t fresh[RMW_MAX_TAINTS];
    size_t nfresh = 0;
    rmw_collect(r, value, local, fresh, &nfresh);
    if (!keep) {
        rmw_taint_drop(r, local);
    }
    for (size_t i = 0; i < nfresh; i++) {
        rmw_add(r, &fresh[i]);
    }
}

/* A plain store `h[k] = value` into the handle @p h. */
static void
rmw_store(rmw_t *r, const velo_ast_node_t *stmt, const velo_ast_node_t *h,
          const velo_ast_node_t *value)
{
    if (rmw_reads_directly(value, h) || !rmw_mentions_taint(r, value, h)) {
        return; /* the one-statement shape is warned where it is checked */
    }
    for (size_t i = 0; i < r->nwarned; i++) {
        if (r->warned[i] == stmt) {
            return; /* the second walk of a loop body found it again */
        }
    }
    if (r->nwarned < RMW_MAX_WARNED) {
        r->warned[r->nwarned++] = stmt;
    }
    const char *msg = TC_RMW_SHARED_MSG;
    if (h->rtype->kind == VELO_LT_SERVED_DICT) {
        msg = TC_RMW_SERVED_MSG;
    } else if (h->rtype->kind == VELO_LT_SHARED_LIST) {
        msg = TC_RMW_SHARED_LIST_MSG;
    }
    tc_warning(r->tc, VELO_ERROR_LANG_TYPE, stmt, "%s", msg);
}

static bool
rmw_is_served_set(const velo_ast_node_t *call)
{
    return call->kind == VELO_AST_CALL && call->flag && call->a != NULL &&
           call->a->kind == VELO_AST_IDENT && call->items.count == 3 &&
           call->a->text_len == strlen(VELO_NAT_SERVED_SET) &&
           memcmp(call->a->text, VELO_NAT_SERVED_SET, call->a->text_len) == 0;
}

static velo_ast_visit_t rmw_visit(const velo_ast_node_t *n, void *ctx);

/* The taints now in @p r, as a copy (out of memory: false, @p s empty). */
static bool
rmw_save(const rmw_t *r, rmw_snap_t *s)
{
    s->t = NULL;
    s->n = 0;
    if (r->ntaints == 0) {
        return true;
    }
    s->t = malloc(r->ntaints * sizeof *s->t);
    if (s->t == NULL) {
        return false;
    }
    memcpy(s->t, r->taints, r->ntaints * sizeof *s->t);
    s->n = r->ntaints;
    return true;
}

/* Merge @p r's taints into the union @p acc (a taint already there is not
 * added twice; an allocation failure drops the rest, fewer warnings). */
static void
rmw_snap_merge(rmw_snap_t *acc, const rmw_t *r)
{
    for (size_t i = 0; i < r->ntaints; i++) {
        bool seen = false;
        for (size_t j = 0; j < acc->n && !seen; j++) {
            seen = rmw_same_name(acc->t[j].local, r->taints[i].local) &&
                   rmw_same_name(acc->t[j].handle, r->taints[i].handle) &&
                   acc->t[j].txn == r->taints[i].txn;
        }
        if (seen || acc->n >= RMW_MAX_TAINTS) {
            continue;
        }
        rmw_taint_t *grown = realloc(acc->t, (acc->n + 1) * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        acc->t = grown;
        acc->t[acc->n++] = r->taints[i];
    }
}

/* Walk @p alts as alternatives that each start from the taints before them
 * and leave their union (plus the taints from before when @p skip: no
 * alternative runs, as a loop that runs no iteration or a `match` with no
 * matching arm). A loop alternative is walked twice, the second walk
 * starting from what the first left joined with the taints from before; a
 * loop variable @p var is a fresh binding each walk. */
static void
rmw_walk_alts(rmw_t *r, const velo_ast_node_t *const *alts, size_t nalts,
              bool skip, const velo_ast_node_t *var, bool loop)
{
    rmw_snap_t base;
    rmw_snap_t acc = {NULL, 0};
    if (!rmw_save(r, &base)) {
        for (size_t i = 0; i < nalts; i++) {
            velo_ast_visit(alts[i], rmw_visit, r); /* no join: out of memory */
        }
        return;
    }
    if (skip && base.n > 0) {
        acc.t = malloc(base.n * sizeof *acc.t);
        if (acc.t != NULL) {
            memcpy(acc.t, base.t, base.n * sizeof *acc.t);
            acc.n = base.n;
        }
    }
    unsigned passes = loop && r->loops < RMW_MAX_LOOP_DEPTH ? 2 : 1;
    r->loops += loop ? 1 : 0;
    for (size_t i = 0; i < nalts; i++) {
        r->ntaints = base.n;
        if (base.n > 0) {
            memcpy(r->taints, base.t, base.n * sizeof *base.t);
        }
        for (unsigned pass = 0; pass < passes; pass++) {
            if (var != NULL) {
                rmw_taint_drop(r, var);
            }
            velo_ast_visit(alts[i], rmw_visit, r);
            for (size_t k = 0; k < base.n && pass + 1 < passes; k++) {
                rmw_add(r, &base.t[k]);
            }
        }
        rmw_snap_merge(&acc, r);
    }
    r->loops -= loop ? 1 : 0;
    r->ntaints = 0;
    for (size_t i = 0; i < acc.n; i++) {
        rmw_add(r, &acc.t[i]);
    }
    free(base.t);
    free(acc.t);
}

static velo_ast_visit_t
rmw_visit(const velo_ast_node_t *n, void *ctx)
{
    rmw_t *r = ctx;
    switch (n->kind) {
    case VELO_AST_IF: {
        velo_ast_visit(n->a, rmw_visit, r);
        const velo_ast_node_t *arms[2] = {n->b, n->c};
        rmw_walk_alts(r, arms, 2, false, NULL, false);
        return r->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_WHILE: {
        velo_ast_visit(n->a, rmw_visit, r);
        const velo_ast_node_t *body[1] = {n->b};
        rmw_walk_alts(r, body, 1, true, NULL, true);
        return r->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_MATCH: {
        velo_ast_visit(n->a, rmw_visit, r);
        rmw_walk_alts(r, (const velo_ast_node_t *const *)n->items.items,
                      n->items.count, true, NULL, false);
        return r->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_TRANSACTION: {
        const velo_ast_node_t *saved = r->txn;
        r->txn = n;
        velo_ast_visit(n->a, rmw_visit, r);
        velo_ast_visit(n->b, rmw_visit, r);
        velo_ast_visit(n->c, rmw_visit, r);
        for (size_t i = 0; i < n->items.count; i++) {
            velo_ast_visit(n->items.items[i], rmw_visit, r);
        }
        r->txn = saved;
        return VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_FOR: {
        velo_ast_visit(n->b, rmw_visit, r);
        const velo_ast_node_t *body[1] = {n->c};
        rmw_walk_alts(r, body, 1, true, n, true);
        return r->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    case VELO_AST_LET:
        if (n->b != NULL) {
            rmw_bind(r, n, n->b, false);
        }
        break;
    case VELO_AST_ASSIGN:
        if (n->a == NULL) {
            break;
        }
        if (velo_token_is_augassign(n->op)) {
            if (n->a->kind == VELO_AST_IDENT) {
                rmw_bind(r, n->a, n->b, true);
            }
            break;
        }
        if (n->a->kind == VELO_AST_IDENT) {
            rmw_bind(r, n->a, n->b, false);
        } else if (n->a->kind == VELO_AST_INDEX && rmw_is_handle(n->a->a)) {
            rmw_store(r, n, n->a->a, n->b);
        }
        break;
    case VELO_AST_EXPR_STMT:
        if (n->a != NULL && rmw_is_served_set(n->a) &&
            rmw_is_handle(n->a->items.items[0])) {
            rmw_store(r, n, n->a->items.items[0], n->a->items.items[2]);
        }
        break;
    default:
        break;
    }
    return r->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static void
rmw_check_decl(tc_t *tc, const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return;
    }
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = decl->mod_id;
    rmw_t r = {.tc = tc};
    velo_ast_visit(decl->b, rmw_visit, &r);
    tc->cur_mod = saved;
}

void
tc_check_rmw_across_statements(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            rmw_check_decl(tc, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                rmw_check_decl(tc, d->b->items.items[m]);
            }
        }
    }
}
