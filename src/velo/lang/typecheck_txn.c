/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_txn.c
 * @brief The checker's rules for a `with d.transaction():` body
 *        (docs/shared-collections-transactions.md §4.2).
 *
 * A body may RE-RUN (a conflicting commit runs it again on a fresh snapshot),
 * so it must be pure apart from its write set:
 *   - rules 1 and 3, the TXN-PURE query (typecheck_defer.c
 *     tc_txn_body_impure): no wait and no side effect, through any call;
 *   - rule 2: no assignment to a binding declared before the block, and no
 *     mutation of an object reachable from one (typecheck_dunder.c
 *     tc_txn_body_mutates, the read-only walk with those bindings as its
 *     roots). A binding first assigned in the body holds the committed run's
 *     value after it;
 *   - rule 4: no `spawn`, Domain, `defer` / `errdefer` or `yield` in the body
 *     (and no nested transaction, refused while checking it);
 *   - rule 5: `return`, and a `break` / `continue` leaving the body, are
 *     refused (DEC-68-3); `!`, `fail` and a fault abort the block.
 * Rule 7 (`len`) and DEC-68-10 (one collection) are refused while the body is
 * checked (typecheck_shared.c).
 *
 * RUNS ON THE RECORDING CHECK ONLY, after every body and monomorphized clone
 * has been checked: it reads the recorded callees and types.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h" /* velo_lang_capture_entry_t */
#include "velo/lang/lexer.h"        /* VELO_LANG_MAX_INDENT */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"

/* The bindings declared before one block: its roots. */
typedef struct {
    velo_lang_capture_entry_t *items;
    uint32_t count;
    uint32_t cap;
    bool oom;
} txn_names_t;

static void
txn_names_add(txn_names_t *ns, const velo_ast_node_t *n, const char *text,
              uint32_t len)
{
    if (ns->oom || text == NULL || len == 0) {
        return;
    }
    for (uint32_t i = 0; i < ns->count; i++) {
        if (ns->items[i].name_len == len &&
            memcmp(ns->items[i].name, text, len) == 0) {
            return;
        }
    }
    if (ns->count == ns->cap) {
        uint32_t cap = ns->cap ? ns->cap * 2 : 16;
        velo_lang_capture_entry_t *grown =
            realloc(ns->items, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            ns->oom = true;
            return;
        }
        ns->items = grown;
        ns->cap = cap;
    }
    ns->items[ns->count++] = (velo_lang_capture_entry_t){
        .name = text, .name_len = len, .ref = n, .type = n->rtype};
}

static bool
txn_names_has(const txn_names_t *ns, const char *text, uint32_t len)
{
    for (uint32_t i = 0; i < ns->count; i++) {
        if (ns->items[i].name_len == len &&
            memcmp(ns->items[i].name, text, len) == 0) {
            return true;
        }
    }
    return false;
}

/* Is @p n written before @p at starts? */
static bool
txn_before(const velo_ast_node_t *n, const velo_ast_node_t *at)
{
    return n->line < at->line || (n->line == at->line && n->col < at->col);
}

/* Call @p fn for every name a binding statement or loop @p n introduces: a
 * `let`, an assignment's target names, a loop / pattern / `case` name. */
typedef void (*txn_bind_fn)(void *ctx, const velo_ast_node_t *n,
                            const char *text, uint32_t len);

static void
txn_bind_targets(const velo_ast_node_t *n, txn_bind_fn fn, void *ctx)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_IDENT) {
        fn(ctx, n, n->text, n->text_len);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        txn_bind_targets(n->items.items[i], fn, ctx);
    }
}

static void
txn_bindings_of(const velo_ast_node_t *n, txn_bind_fn fn, void *ctx)
{
    switch (n->kind) {
    case VELO_AST_LET:
    case VELO_AST_FOR:
    case VELO_AST_PATTERN:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_WITH:
        fn(ctx, n, n->text, n->text_len);
        break;
    case VELO_AST_ASSIGN:
        txn_bind_targets(n->a, fn, ctx);
        break;
    default:
        break;
    }
}

typedef struct {
    txn_names_t *names;
    const velo_ast_node_t *txn;
} txn_outer_t;

static void
txn_outer_bind(void *ctx, const velo_ast_node_t *n, const char *text,
               uint32_t len)
{
    txn_outer_t *o = ctx;
    txn_names_add(o->names, n, text, len);
}

static velo_ast_visit_t
txn_outer_visit(const velo_ast_node_t *n, void *ctx)
{
    txn_outer_t *o = ctx;
    if (n == o->txn) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its parameters are its own */
    }
    if (txn_before(n, o->txn)) {
        txn_bindings_of(n, txn_outer_bind, o);
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The bindings declared before @p txn in @p decl: every parameter (`self`
 * included) and every name bound by a statement written before the block. */
static void
txn_outer_names(const velo_ast_node_t *decl, const velo_ast_node_t *txn,
                txn_names_t *names)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM) {
            txn_names_add(names, p, p->text, p->text_len);
        }
    }
    txn_outer_t o = {.names = names, .txn = txn};
    velo_ast_visit(decl->b, txn_outer_visit, &o);
}

/* The body walk: rules 4 and 5, and rule 2's rebinding half. */
typedef struct {
    tc_t *tc;
    const txn_names_t *outer;
    /* The loops entered inside the body, innermost last. */
    const velo_ast_node_t *loops[VELO_LANG_MAX_INDENT];
    uint32_t nloops;
    const velo_ast_node_t *bad;
    const char *what;
    const char *name;
    uint32_t name_len;
} txn_body_t;

static void
txn_rebind(void *ctx, const velo_ast_node_t *n, const char *text, uint32_t len)
{
    txn_body_t *b = ctx;
    if (b->bad == NULL && txn_names_has(b->outer, text, len)) {
        b->bad = n;
        b->name = text;
        b->name_len = len;
    }
}

/* Does a `break` / `continue` @p n target a loop entered inside the body? */
static bool
txn_jump_stays(const txn_body_t *b, const velo_ast_node_t *n)
{
    if (n->text == NULL) {
        return b->nloops > 0;
    }
    for (uint32_t i = b->nloops; i > 0; i--) {
        const velo_ast_node_t *l = b->loops[i - 1];
        if (l->label != NULL && l->label_len == n->text_len &&
            memcmp(l->label, n->text, n->text_len) == 0) {
            return true;
        }
    }
    return false;
}

static void txn_walk(txn_body_t *b, const velo_ast_node_t *n);

static void
txn_walk_kids(txn_body_t *b, const velo_ast_node_t *n)
{
    txn_walk(b, n->a);
    txn_walk(b, n->b);
    txn_walk(b, n->c);
    for (size_t i = 0; i < n->items.count && b->bad == NULL; i++) {
        txn_walk(b, n->items.items[i]);
    }
}

static void
txn_walk(txn_body_t *b, const velo_ast_node_t *n)
{
    if (n == NULL || b->bad != NULL || n->kind == VELO_AST_LAMBDA) {
        return;
    }
    const char *what = NULL;
    switch (n->kind) {
    case VELO_AST_RETURN:
        what = "return out of it (end the body instead)";
        break;
    case VELO_AST_YIELD:
        what = "yield";
        break;
    case VELO_AST_SPAWN:
        what = "spawn a task";
        break;
    case VELO_AST_WITH:
        what = "open a Domain";
        break;
    case VELO_AST_DEFER:
        what = n->flag ? "hold an errdefer" : "hold a defer";
        break;
    case VELO_AST_TRANSACTION:
        what = "open a transaction";
        break;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        if (!txn_jump_stays(b, n)) {
            what = n->kind == VELO_AST_BREAK ? "break out of it"
                                             : "continue a loop outside it";
        }
        break;
    default:
        break;
    }
    if (what != NULL) {
        b->bad = n;
        b->what = what;
        return;
    }
    txn_bindings_of(n, txn_rebind, b);
    if (b->bad != NULL) {
        return;
    }
    bool loop = (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) &&
                b->nloops < VELO_LANG_MAX_INDENT;
    if (loop) {
        b->loops[b->nloops++] = n;
    }
    txn_walk_kids(b, n);
    if (loop) {
        b->nloops--;
    }
}

/* Check one TRANSACTION @p txn of @p decl. */
static void
txn_check_one(tc_t *tc, const velo_ast_node_t *program,
              const velo_ast_node_t *decl, const velo_ast_node_t *txn)
{
    txn_names_t outer = {0};
    txn_outer_names(decl, txn, &outer);
    if (outer.oom) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, txn, "out of memory");
        free(outer.items);
        return;
    }
    txn_body_t b = {.tc = tc, .outer = &outer};
    txn_walk(&b, txn->b);
    if (b.bad != NULL && b.what != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, b.bad, "a transaction body cannot %s",
                b.what);
    } else if (b.bad != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, b.bad,
                "a transaction body may run more than once: it cannot assign "
                "'%.*s', declared before the block",
                (int)(b.name_len > 32 ? 32 : b.name_len), b.name);
    } else if (!tc_txn_body_impure(tc, program, decl, txn)) {
        (void)tc_txn_body_mutates(tc, program, txn, outer.items, outer.count);
    }
    free(outer.items);
}

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *program;
    const velo_ast_node_t *decl;
} txn_find_t;

static velo_ast_visit_t
txn_find_visit(const velo_ast_node_t *n, void *ctx)
{
    txn_find_t *f = ctx;
    if (f->tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_TRANSACTION) {
        txn_check_one(f->tc, f->program, f->decl, n);
        return f->tc->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Check every transaction in @p decl (a task or a method), in its declaring
 * module's scope. */
static void
txn_check_decl(tc_t *tc, const velo_ast_node_t *program,
               const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return;
    }
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = decl->mod_id;
    txn_find_t f = {.tc = tc, .program = program, .decl = decl};
    velo_ast_visit(decl->b, txn_find_visit, &f);
    tc->cur_mod = saved;
}

void
tc_check_transactions(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            txn_check_decl(tc, program, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                txn_check_decl(tc, program, d->b->items.items[m]);
            }
        }
    }
}
