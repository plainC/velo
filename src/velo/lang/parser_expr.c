/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_expr.c
 * @brief domain.velo parser: expressions and comprehensions.
 *
 * Comprehensions, primary and postfix forms, the unary and binary operator
 * spine, comparison chains, lambdas and the conditional expression.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle.h" /* the internal joint the generator desugar mints */
#include "velo/lang/parser_internal.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER (multi-for) */

static velo_ast_node_t *parse_unary_nested(parser_t *p);
static velo_ast_node_t *parse_power(parser_t *p);
static velo_ast_node_t *parse_expr_nocond(parser_t *p);
#include "velo/lang/string.h"

/* Rename every read of @p old_name under @p node to @p new_name
 * (comp_scope_binder). A lambda that binds the same name as a parameter
 * shadows it in its body, so the walk stops there; a comprehension nested in
 * the element was renamed first (it finishes parsing first), so any read of
 * the spelling left under it -- its iterable -- is ours. A KWARG/ATTR name or
 * a callee pinned to a builtin is not an IDENT read. */
/* comp_rename_reads's query. */
typedef struct {
    const char *old_name;
    uint32_t old_len;
    const char *new_name;
    uint32_t new_len;
} comp_rename_t;

static velo_ast_visit_t
comp_rename_visit(velo_ast_node_t **slot, void *ctx)
{
    const comp_rename_t *r = ctx;
    velo_ast_node_t *node = *slot;
    if (node->kind == VELO_AST_IDENT) {
        if (node->text != NULL && node->text_len == r->old_len &&
            !velo_ast_callee_is_pinned_builtin(node) &&
            memcmp(node->text, r->old_name, r->old_len) == 0) {
            node->text = r->new_name;
            node->text_len = r->new_len;
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *prm = node->items.items[i];
            if (prm->text_len == r->old_len &&
                memcmp(prm->text, r->old_name, r->old_len) == 0) {
                return VELO_AST_VISIT_SKIP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
comp_rename_reads(velo_ast_node_t *node, const char *old_name, uint32_t old_len,
                  const char *new_name, uint32_t new_len)
{
    comp_rename_t r = {old_name, old_len, new_name, new_len};
    (void)velo_ast_visit_slots(&node, comp_rename_visit, &r);
}

/* A comprehension's loop variable is scoped to the comprehension
 * (Python 3's rule): it is visible in the element, the dict value and
 * the filter, never in the iterable and never after. Both backends (and the
 * checker) bind a name in the enclosing task's scope, so `i = 1000; [i for i
 * in xs]` overwrote the task's `i`. Instead of teaching each of them a scope,
 * the binder is renamed here, once, to `x___C___<n>` -- a spelling no source
 * can write (mangle.h) -- with every read of it, so it is a fresh local of
 * its own on every path. Diagnostics scrub the joint back to `x`. False on
 * OOM (the error is set). */
static bool
comp_scope_binder(parser_t *p, velo_ast_node_t *n)
{
    /* The spelling, the joint, up to 10 digits and the NUL. */
    size_t cap = (size_t)n->text_len + VELO_MANGLE_JOINT_COMPREHENSION_LEN + 11;
    char *nm = malloc(cap);
    int nlen =
        nm != NULL
            ? snprintf(nm, cap, "%.*s" VELO_MANGLE_JOINT_COMPREHENSION "%u",
                       (int)n->text_len, n->text, p->comp_seq++)
            : -1;
    const char *name = nlen > 0 && (size_t)nlen < cap && p->program != NULL
                           ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                           : NULL;
    free(nm);
    if (name == NULL) {
        fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return false;
    }
    comp_rename_reads(n->a, n->text, n->text_len, name, (uint32_t)nlen);
    comp_rename_reads(n->b, n->text, n->text_len, name, (uint32_t)nlen);
    for (size_t i = 0; i < n->items.count; i++) {
        comp_rename_reads(n->items.items[i], n->text, n->text_len, name,
                          (uint32_t)nlen);
    }
    n->text = name;
    n->text_len = (uint32_t)nlen;
    return true;
}

/* ---- tuple targets `[e for k, v in it]` ----------------------------------
 * Desugared here: the comprehension binds a minted name to the whole
 * element and every read of a target becomes a position of it (`k` ->
 * `t[0]`, `v` -> `t[1]`), each stamped where the read was written. A lambda
 * that rebinds a target keeps its own; a nested comprehension's binder is
 * renamed already, so its reads never match. The element is a tuple read
 * by constant index (or a struct by position), so a repeated read is the
 * same value. node->ival holds the target count, which the checker holds to
 * the element's arity. */

#define COMP_MAX_TARGETS 16

/* The refusal of a generator expression beside another argument (Python
 * refuses it unparenthesised too). */
#define GENEXP_SOLE_ARG                                                        \
    "a generator expression must be the call's sole argument: write a list "   \
    "comprehension `[e for x in xs]`"

typedef struct {
    parser_t *p;
    const velo_token_t *const *targets;
    size_t n;
    unsigned live;     /* bit k: target k is not shadowed here */
    const char *whole; /* the minted binder every read indexes */
    uint32_t whole_len;
} comp_targets_t;

static velo_ast_visit_t comp_targets_visit(velo_ast_node_t **slot, void *ctx);

/* A lambda rebinds the targets its parameters name: walk its body with
 * only the others live. */
static velo_ast_visit_t
comp_targets_lambda(velo_ast_node_t *lam, const comp_targets_t *t)
{
    comp_targets_t inner = *t;
    for (size_t i = 0; i < lam->items.count; i++) {
        const velo_ast_node_t *prm = lam->items.items[i];
        for (size_t k = 0; k < t->n; k++) {
            if (prm->text_len == t->targets[k]->length &&
                memcmp(prm->text, t->targets[k]->lexeme, prm->text_len) == 0) {
                inner.live &= ~(1u << k);
            }
        }
    }
    if (inner.live == t->live) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (lam->a != NULL &&
        velo_ast_visit_slots(&lam->a, comp_targets_visit, &inner)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_SKIP;
}

static velo_ast_visit_t
comp_targets_visit(velo_ast_node_t **slot, void *ctx)
{
    const comp_targets_t *t = ctx;
    velo_ast_node_t *node = *slot;
    if (node->kind == VELO_AST_LAMBDA) {
        return comp_targets_lambda(node, t);
    }
    if (node->kind != VELO_AST_IDENT || node->text == NULL ||
        velo_ast_callee_is_pinned_builtin(node)) {
        return VELO_AST_VISIT_DESCEND;
    }
    for (size_t k = t->n; k-- > 0;) { /* a repeated `_` reads its last */
        const velo_token_t *tg = t->targets[k];
        if ((t->live & (1u << k)) == 0 || node->text_len != tg->length ||
            memcmp(node->text, tg->lexeme, tg->length) != 0) {
            continue;
        }
        static const char *const digits[COMP_MAX_TARGETS] = {
            "0", "1", "2",  "3",  "4",  "5",  "6",  "7",
            "8", "9", "10", "11", "12", "13", "14", "15"};
        velo_ast_node_t *idx =
            new_node(t->p, VELO_AST_INDEX, node->line, node->col);
        velo_ast_node_t *pos =
            new_node(t->p, VELO_AST_INT, node->line, node->col);
        if (idx == NULL || pos == NULL) {
            free(idx);
            free(pos);
            return VELO_AST_VISIT_STOP;
        }
        pos->text = digits[k];
        pos->text_len = (uint32_t)strlen(digits[k]);
        node->text = t->whole;
        node->text_len = t->whole_len;
        idx->a = node;
        idx->b = pos;
        *slot = idx;
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_SKIP;
}

/* Rewrite every read of @p targets in @p n's element, value and filter.
 * False after failing. */
static bool
comp_tuple_targets(parser_t *p, velo_ast_node_t *n,
                   const velo_token_t *const *targets, size_t count)
{
    /* The binder is the first target's spelling on the comprehension
     * joint, a name no source can spell, so no lambda parameter or outer
     * name captures a read of it (and a query pattern's `$k` stays a hole). */
    size_t cap = targets[0]->length + VELO_MANGLE_JOINT_COMPREHENSION_LEN + 11;
    char *nm = malloc(cap);
    int nlen =
        nm != NULL
            ? snprintf(nm, cap, "%.*s" VELO_MANGLE_JOINT_COMPREHENSION "%u",
                       (int)targets[0]->length, targets[0]->lexeme,
                       p->comp_seq++)
            : -1;
    const char *whole = nlen > 0 && (size_t)nlen < cap && p->program != NULL
                            ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                            : NULL;
    free(nm);
    if (whole == NULL) {
        return false;
    }
    /* A constant position of a checked arity cannot fault: the rewrite's
     * INDEX nodes are not an effect a later walrus must wait for. */
    bool eff_before = p->eff_seen;
    comp_targets_t t = {p,     targets,       count, (1u << count) - 1u,
                        whole, (uint32_t)nlen};
    velo_ast_node_t **parts[] = {&n->a, &n->b};
    for (size_t i = 0; i < 2; i++) {
        if (*parts[i] != NULL &&
            velo_ast_visit_slots(parts[i], comp_targets_visit, &t)) {
            return false;
        }
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (velo_ast_visit_slots(&n->items.items[i], comp_targets_visit, &t)) {
            return false;
        }
    }
    p->eff_seen = eff_before;
    n->ival = (int64_t)count;
    n->text = whole;
    n->text_len = (uint32_t)nlen;
    return !p->failed;
}

/* ---- the walrus `(name := expr)` -----------------------------------------
 * Hoisted, not an expression kind: the expression keeps the bare name and the
 * binding becomes an ordinary assignment run just before the statement (see
 * parser_t.wl). That is only the same program when the binding is the FIRST
 * thing the statement evaluates, so it is refused after anything that can run
 * code or fault, and inside any part that may not run at all (the right of
 * `and`/`or`, a conditional's arms, a lambda body, a comprehension, a chain's
 * third operand on, an `elif` condition). */

/* `name :=` with the two characters adjacent, at the current token. */
bool
walrus_ahead(const parser_t *p)
{
    const velo_token_t *c = peek_at(p, 1);
    const velo_token_t *e = peek_at(p, 2);
    return cur(p)->kind == VELO_TOK_IDENT && c->kind == VELO_TOK_COLON &&
           e->kind == VELO_TOK_ASSIGN && e->line == c->line &&
           e->col == c->col + 1;
}

void
walrus_note_read(parser_t *p, const velo_token_t *t)
{
    if (p->nreads == p->reads_cap) {
        size_t cap = p->reads_cap == 0 ? 16 : p->reads_cap * 2;
        struct walrus_read *grown = realloc(p->reads, cap * sizeof(*grown));
        if (grown == NULL) {
            return; /* a missed note only loses a refusal in a corner */
        }
        p->reads = grown;
        p->reads_cap = cap;
    }
    p->reads[p->nreads++] = (struct walrus_read){t->lexeme, t->length};
}

velo_ast_node_t *
parse_walrus(parser_t *p)
{
    const velo_token_t *name = parser_advance(p);
    parser_advance(p); /* ':' */
    parser_advance(p); /* '=' */
    for (size_t i = 0; i < p->nreads; i++) {
        if (p->reads[i].len == name->length &&
            memcmp(p->reads[i].name, name->lexeme, name->length) == 0) {
            return fail_at(p, VELO_ERROR_LANG_SYNTAX, name->line, name->col,
                           "a walrus `:=` is hoisted before its statement, "
                           "but `%.*s` is read earlier in this statement and "
                           "would see the new value: make it its own "
                           "statement",
                           (int)name->length, name->lexeme);
        }
    }
    if (p->eff_seen) {
        return fail_at(p, VELO_ERROR_LANG_SYNTAX, name->line, name->col,
                       "a walrus `:=` is hoisted before its statement, but "
                       "something earlier in this statement can run code or "
                       "fault: make it its own statement (`%.*s = ...`)",
                       (int)name->length, name->lexeme);
    }
    size_t reads0 = p->nreads;
    velo_ast_node_t *value = parse_expr(p);
    if (p->failed) {
        velo_ast_free(value);
        return NULL;
    }
    p->eff_seen = false; /* the value runs first, in order, at the hoist */
    p->nreads = reads0;  /* ... and so do its reads */
    if (p->wl_count == p->wl_cap) {
        size_t cap = p->wl_cap == 0 ? 4 : p->wl_cap * 2;
        struct walrus_item *grown = realloc(p->wl, cap * sizeof(*grown));
        if (grown == NULL) {
            velo_ast_free(value);
            return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        p->wl = grown;
        p->wl_cap = cap;
    }
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, name->line, name->col);
    if (id == NULL) {
        velo_ast_free(value);
        return NULL;
    }
    id->text = name->lexeme;
    id->text_len = name->length;
    p->wl[p->wl_count++] = (struct walrus_item){name->lexeme, name->length,
                                                name->line, name->col, value};
    return id;
}

velo_ast_node_t *
parse_expr_or_walrus(parser_t *p)
{
    return walrus_ahead(p) ? parse_walrus(p) : parse_expr(p);
}

/* Fail if a walrus was recorded after @p base: @p where names the part of the
 * expression that may not run. True after failing. */
bool
walrus_refuse_since(parser_t *p, size_t base, const char *where)
{
    if (p->wl_count <= base) {
        return false;
    }
    fail_at(p, VELO_ERROR_LANG_SYNTAX, p->wl[base].line, p->wl[base].col,
            "a walrus `:=` cannot bind in %s: it is hoisted before the "
            "statement and would run when this part does not; make it its "
            "own statement",
            where);
    return true;
}

void
walrus_free(parser_t *p)
{
    for (size_t i = 0; i < p->wl_count; i++) {
        velo_ast_free(p->wl[i].value);
    }
    free(p->wl);
    p->wl = NULL;
    p->wl_count = 0;
    p->wl_cap = 0;
    free(p->reads);
    p->reads = NULL;
    p->nreads = 0;
    p->reads_cap = 0;
    p->eff_seen = false;
}

/* ---- multi-`for` comprehensions ------------------------------------------
 * `[e for x in xs for y in f(x) if c]` is `_flatten([[e for y in f(x) if c]
 * for x in xs])`: each later clause is the element of the one before, every
 * element is computed in Python's order, and the prelude's `_flatten` joins
 * the lists (the C backend runs the levels as nested loops into the
 * destination instead, cg_comp_of). A set comprehension is `set()` of that
 * list; a dict one takes one `for` (its value cannot be flattened). Every
 * binder is the whole comprehension's in Python, so a filter, or an iterable
 * after the first, that reads a LATER clause's binder is refused
 * (comp_later_binder_read) rather than read from the enclosing scope. */

#define COMP_MAX_LEVEL_NAMES 64

/* The clauses parsed so far: their count and every clause's target names. */
typedef struct {
    size_t levels;
    size_t nnames;
    const velo_token_t *names[COMP_MAX_LEVEL_NAMES];
} comp_levels_t;

static velo_ast_node_t *parse_comp_level(parser_t *p, velo_ast_comp_kind_t kind,
                                         velo_ast_node_t *elem,
                                         velo_ast_node_t *value, uint32_t line,
                                         uint32_t col, velo_token_kind_t close,
                                         const char *close_desc,
                                         comp_levels_t *levels);

/* comp_later_binder_read's query. */
typedef struct {
    const velo_token_t *const *names; /* the later clauses' binders */
    size_t nnames;
    const velo_token_t *const *own; /* this clause's, which read its own */
    size_t nown;
    const velo_token_t *hit;
} comp_later_t;

static bool
comp_token_is(const velo_token_t *t, const char *text, uint32_t len)
{
    return (t->length != 1 || t->lexeme[0] != '_') && len == t->length &&
           memcmp(text, t->lexeme, t->length) == 0;
}

/* The later binder named @p text, or NULL. */
static const velo_token_t *
comp_later_name(const comp_later_t *q, const char *text, uint32_t len)
{
    for (size_t i = 0; i < q->nown; i++) {
        if (comp_token_is(q->own[i], text, len)) {
            return NULL;
        }
    }
    for (size_t i = 0; i < q->nnames; i++) {
        if (comp_token_is(q->names[i], text, len)) {
            return q->names[i];
        }
    }
    return NULL;
}

static velo_ast_visit_t
comp_later_visit(const velo_ast_node_t *node, void *ctx)
{
    comp_later_t *q = ctx;
    if (node->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *prm = node->items.items[i];
            if (prm->text != NULL &&
                comp_later_name(q, prm->text, prm->text_len) != NULL) {
                return VELO_AST_VISIT_SKIP; /* the lambda's own binding */
            }
        }
        return VELO_AST_VISIT_DESCEND;
    }
    if (node->kind != VELO_AST_IDENT || node->text == NULL ||
        velo_ast_callee_is_pinned_builtin(node)) {
        return VELO_AST_VISIT_DESCEND;
    }
    q->hit = comp_later_name(q, node->text, node->text_len);
    return q->hit != NULL ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Whether @p e reads a later clause's binder that its own clause does not
 * bind too (@p q); fails naming it. A nested comprehension's own binders
 * were renamed when it was parsed, so any read left of the spelling is
 * ours. */
static bool
comp_later_binder_read(parser_t *p, const velo_ast_node_t *e, comp_later_t q)
{
    if (e == NULL || q.nnames == 0 ||
        !velo_ast_visit(e, comp_later_visit, &q)) {
        return false;
    }
    fail_at(p, VELO_ERROR_LANG_SYNTAX, e->line, e->col,
            "'%.*s' is bound by a later `for` of this comprehension (Python "
            "reads it there, not from the enclosing scope)",
            (int)q.hit->length, q.hit->lexeme);
    return true;
}

/* The cursor is at a later `for` of comprehension @p n, whose own targets
 * are levels->names from @p own: its element becomes the list
 * comprehension of the clauses that follow, which takes the closing token.
 * False after failing. */
static bool
comp_inner_for(parser_t *p, velo_ast_node_t *n, velo_token_kind_t close,
               const char *close_desc, comp_levels_t *levels, size_t own,
               bool outermost)
{
    if (n->aux == (int32_t)VELO_AST_COMP_DICT) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "a dict comprehension takes one `for`: build it in a loop");
        return false;
    }
    const velo_token_t *f = cur(p);
    velo_ast_node_t *elem = n->a;
    n->a = NULL;
    size_t mark = levels->nnames;
    n->a = parse_comp_level(p, VELO_AST_COMP_LIST, elem, NULL, f->line, f->col,
                            close, close_desc, levels);
    if (n->a == NULL || p->failed) {
        return false;
    }
    comp_later_t q = {.names = levels->names + mark,
                      .nnames = levels->nnames - mark,
                      .own = levels->names + own,
                      .nown = mark - own};
    return !(!outermost && comp_later_binder_read(p, n->c, q)) &&
           !(n->items.count > 0 &&
             comp_later_binder_read(p, n->items.items[0], q));
}

/* A call of the builtin-like @p name with the sole argument @p arg (freed
 * on failure), at @p arg's position. */
static velo_ast_node_t *
comp_wrap_call(parser_t *p, const char *name, bool pin, velo_ast_node_t *arg)
{
    velo_ast_node_t *call = new_node(p, VELO_AST_CALL, arg->line, arg->col);
    velo_ast_node_t *callee = new_node(p, VELO_AST_IDENT, arg->line, arg->col);
    if (call == NULL || callee == NULL) {
        velo_ast_free(call);
        velo_ast_free(callee);
        velo_ast_free(arg);
        return NULL;
    }
    callee->text = name;
    callee->text_len = (uint32_t)strlen(name);
    if (pin) {
        velo_ast_pin_builtin_callee(callee); /* a user `set` must not capture */
    }
    call->a = callee;
    adopt(p, &call->items, arg);
    return call;
}

/* The outer list comprehension @p n of @p levels `for`s (each inner one the
 * element of the one before) as `_flatten(...)` of it, once per extra
 * level, and a set's as `set()` of that. */
static velo_ast_node_t *
comp_flatten(parser_t *p, velo_ast_node_t *n, velo_ast_comp_kind_t kind,
             size_t levels)
{
    n->aux = (int32_t)VELO_AST_COMP_LIST;
    velo_ast_node_t *out = n;
    for (size_t i = 1; i < levels && out != NULL && !p->failed; i++) {
        out = comp_wrap_call(p, VELO_PRELUDE_HELPER(flatten), false, out);
    }
    if (out != NULL && !p->failed && kind == VELO_AST_COMP_SET) {
        out = comp_wrap_call(p, "set", true, out);
    }
    return out;
}

/* Finish one level of a comprehension after the element (+ dict value) and
 * a peeked `for`: `<elem> for <var> in <iterable> [if <cond>]`, then either
 * the next level (comp_inner_for) or @p close. Takes ownership of @p elem /
 * @p value (frees them on error); @p levels gathers the clauses. */
static velo_ast_node_t *
parse_comp_level(parser_t *p, velo_ast_comp_kind_t kind, velo_ast_node_t *elem,
                 velo_ast_node_t *value, uint32_t line, uint32_t col,
                 velo_token_kind_t close, const char *close_desc,
                 comp_levels_t *levels)
{
    const bool outermost = levels->levels++ == 0;
    velo_ast_node_t *n = new_node(p, VELO_AST_COMPREHENSION, line, col);
    if (n == NULL) {
        velo_ast_free(elem);
        velo_ast_free(value);
        return NULL;
    }
    n->a = elem;
    n->b = value;
    n->aux = (int32_t)kind;
    parser_advance(p); /* 'for' */
    if (!check(p, VELO_TOK_IDENT)) {
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "expected a loop variable after 'for'");
    }
    const velo_token_t *var = parser_advance(p);
    n->text = var->lexeme;
    n->text_len = var->length;
    const velo_token_t *targets[COMP_MAX_TARGETS] = {var};
    size_t ntargets = 1;
    while (parser_accept(p, VELO_TOK_COMMA)) {
        if (!check(p, VELO_TOK_IDENT)) {
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        check(p, VELO_TOK_LPAREN)
                            ? "a comprehension's loop targets are names "
                              "(`for k, v in ...`); a nested target is not "
                              "supported"
                            : "expected a name after ',' in a "
                              "comprehension's loop targets");
        }
        const velo_token_t *tg = parser_advance(p);
        for (size_t k = 0; k < ntargets; k++) {
            if ((tg->length != 1 || tg->lexeme[0] != '_') &&
                targets[k]->length == tg->length &&
                memcmp(targets[k]->lexeme, tg->lexeme, tg->length) == 0) {
                velo_ast_free(n);
                return fail_at(p, VELO_ERROR_LANG_SYNTAX, tg->line, tg->col,
                               "'%.*s' is bound twice by this "
                               "comprehension's targets",
                               (int)tg->length, tg->lexeme);
            }
        }
        if (ntargets == COMP_MAX_TARGETS) {
            velo_ast_free(n);
            return fail_at(p, VELO_ERROR_LANG_SYNTAX, tg->line, tg->col,
                           "a comprehension binds at most %d targets",
                           COMP_MAX_TARGETS);
        }
        targets[ntargets++] = tg;
    }
    if (levels->nnames + ntargets > COMP_MAX_LEVEL_NAMES) {
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "a comprehension binds at most %d names over its `for`s",
                    COMP_MAX_LEVEL_NAMES);
    }
    const size_t own = levels->nnames;
    for (size_t k = 0; k < ntargets; k++) {
        levels->names[levels->nnames++] = targets[k];
    }
    size_t wl0 = p->wl_count;
    if (!expect(p, VELO_TOK_KW_IN, "'in'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->c = parse_expr_nocond(p); /* the iterable — see parse_expr_nocond's
                                     doc for why this must not be the full
                                     parse_expr (DEC-TERN-2). */
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (parser_accept(p, VELO_TOK_KW_IF)) {
        adopt(p, &n->items, parse_expr(p)); /* the filter condition */
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (walrus_refuse_since(p, wl0, "a comprehension")) {
        velo_ast_free(n);
        return NULL;
    }
    bool more = check(p, VELO_TOK_KW_FOR);
    if (more &&
        !comp_inner_for(p, n, close, close_desc, levels, own, outermost)) {
        velo_ast_free(n);
        return NULL;
    }
    /* Only a generator-expression argument closes on ')' (call_genexp_arg). */
    if (!more && close == VELO_TOK_RPAREN && check(p, VELO_TOK_COMMA)) {
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED, GENEXP_SOLE_ARG);
    }
    if (!more && !expect(p, close, close_desc)) {
        velo_ast_free(n);
        return NULL;
    }
    if ((ntargets > 1 && !comp_tuple_targets(p, n, targets, ntargets)) ||
        !comp_scope_binder(p, n)) {
        if (!p->failed) {
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* A comprehension from its first `for` on (the cursor), @p elem (and a
 * dict's @p value) already parsed; a multi-`for` one through comp_flatten.
 * Takes the closing @p close. */
static velo_ast_node_t *
parse_comprehension(parser_t *p, velo_ast_comp_kind_t kind,
                    velo_ast_node_t *elem, velo_ast_node_t *value,
                    uint32_t line, uint32_t col, velo_token_kind_t close,
                    const char *close_desc)
{
    comp_levels_t levels = {0};
    velo_ast_node_t *n = parse_comp_level(p, kind, elem, value, line, col,
                                          close, close_desc, &levels);
    return n != NULL && levels.levels > 1
               ? comp_flatten(p, n, kind, levels.levels)
               : n;
}

/* ---- a generator expression as the sole argument -------------------------
 * `sum(x * x for x in xs)` is the list comprehension `sum([x * x for x in
 * xs])`: sound only for a consumer that takes every element anyway (sum, min,
 * max, set, str's `.join`), which then sees the same elements in the same
 * order, with every element computed before the first is consumed. A
 * consumer that may stop early (any, all, next) would run the element on
 * values Python never reaches, so it is refused by name; so is any other
 * callee name. The NAME is only a first filter: the comprehension is marked
 * genexp-born and the checker refuses it unless the call resolves to the
 * builtin itself (a user `task sum` or a struct's `join` may stop early). */

static bool
genexp_callee_eager(const velo_ast_node_t *callee)
{
    static const char *const eager[] = {"sum", "min", "max", "set"};
    if (callee->kind == VELO_AST_ATTR) {
        return callee->text_len == 4 && memcmp(callee->text, "join", 4) == 0;
    }
    if (callee->kind != VELO_AST_IDENT) {
        return false;
    }
    for (size_t i = 0; i < sizeof eager / sizeof eager[0]; i++) {
        if (callee->text_len == strlen(eager[i]) &&
            memcmp(callee->text, eager[i], callee->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* The cursor is at the `for` after call @p call's first argument: make that
 * argument the element of a genexp-born list comprehension, which takes the
 * closing `)`. @p wl0 is the walrus count before the argument. False after
 * failing. */
static bool
call_genexp_arg(parser_t *p, velo_ast_node_t *call, size_t wl0)
{
    velo_ast_node_t *elem = call->items.items[0];
    const velo_ast_node_t *callee = call->a;
    if (elem->kind == VELO_AST_KWARG) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED, GENEXP_SOLE_ARG);
        return false;
    }
    if (!genexp_callee_eager(callee)) {
        bool lazy =
            callee->kind == VELO_AST_IDENT &&
            ((callee->text_len == 3 && (memcmp(callee->text, "any", 3) == 0 ||
                                        memcmp(callee->text, "all", 3) == 0)) ||
             (callee->text_len == 4 && memcmp(callee->text, "next", 4) == 0));
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             lazy ? "a generator expression here would run on elements "
                    "Python's lazy one never reaches: pass a list "
                    "comprehension `[e for x in xs]` or write a loop"
                  : "a generator expression is an argument only of sum, "
                    "min, max, set or a `.join`: write a list comprehension "
                    "`[e for x in xs]`");
        return false;
    }
    if (walrus_refuse_since(p, wl0, "a comprehension")) {
        return false;
    }
    call->items.count = 0;
    velo_ast_node_t *comp =
        parse_comprehension(p, VELO_AST_COMP_LIST, elem, NULL, elem->line,
                            elem->col, VELO_TOK_RPAREN, "')'");
    if (comp == NULL) {
        return false;
    }
    /* The genexp-born mark: on a multi-`for`'s, under its `_flatten`s. */
    velo_ast_node_t *born = comp;
    while (born->kind == VELO_AST_CALL) {
        born = born->items.items[0];
    }
    born->flag = true;
    adopt(p, &call->items, comp);
    return !p->failed;
}

/* primary := literal | IDENT | '(' expr ')' */
static velo_ast_node_t *
parse_primary(parser_t *p)
{
    const velo_token_t *t = cur(p);
    velo_ast_kind_t kind;
    switch (t->kind) {
    case VELO_TOK_KW_TRUE_OLD:
    case VELO_TOK_KW_FALSE_OLD:
        /* Tombstoned spellings (naming freeze R1). Own token kinds rather
         * than identifiers, so EVERY position fails: as an IDENT a stale
         * `case true:` silently became a capture-anything pattern —
         * review-measured, both backends agreeing on the wrong answer. */
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "'true'/'false' were renamed — booleans are "
                    "`True`/`False` (CapWords, like `None`; the naming "
                    "freeze, docs/lang/naming.md R1)");
    case VELO_TOK_AT:
        /* `@quote(e)` — a macro's quoted EXPRESSION (docs/macros-design.md
         * DEC-MACRO-2), told apart from an ordinary `@name(...)` attribute by
         * its identifier being "quote" (not a keyword, not a table lookup —
         * the same soft-check `is_quote_ident` gives the statement form). */
        if (is_quote_ident(peek2(p))) {
            return parse_meta_quote_expr(p);
        }
        /* A COMPILE-TIME expression: `@typename(x)`, or the `@typeof(x)` of an
         * `@if` condition. The meta layer folds it away during the check — the
         * node is replaced by what it evaluates to — so no backend ever sees
         * it. Parens mean the same here as everywhere else in the `@` surface:
         * the compiler invokes it, right where it stands. */
        return parse_meta_call(p);
    case VELO_TOK_INT:
    case VELO_TOK_SIZE: /* an int of bytes; the text keeps the unit */
        kind = VELO_AST_INT;
        break;
    case VELO_TOK_FLOAT:
        kind = VELO_AST_FLOAT;
        break;
    case VELO_TOK_STRING:
    /* A raw string is an ordinary STRING node whose text is the `r"…"` lexeme;
     * the decoder (velo_lang_string_unescape) takes the raw path on that
     * prefix, so no flag needs threading through the AST — it shares the STRING
     * arm. */
    case VELO_TOK_RSTRING:
        kind = VELO_AST_STRING;
        break;
    case VELO_TOK_FSTRING:
        return parse_fstring(p);
    case VELO_TOK_CHAR: {
        /* Validate the one-code-point rule HERE (like a docstring's `"""`), so
         * every VELO_AST_CHAR node is well-formed and the backends re-decode
         * the lexeme without re-validating. */
        int64_t cp;
        if (!velo_lang_parse_char_literal(t->lexeme, t->length, &cp)) {
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "a char literal must be exactly one code point");
        }
        kind = VELO_AST_CHAR;
        break;
    }
    case VELO_TOK_BYTES: {
        /* Validate the body HERE (the char precedent): ASCII-only, the fixed
         * escape set, `\xHH` with exactly two digits. The decoder names the
         * rule it tripped, so the diagnostic says what to do; a well-formed
         * literal is re-decoded by each backend without re-validating. */
        char *decoded = NULL;
        size_t dlen = 0;
        const char *why = NULL;
        if (!velo_lang_bytes_unescape(t->lexeme, t->length, &decoded, &dlen,
                                      &why)) {
            if (why == NULL) {
                return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            }
            return fail(p, VELO_ERROR_LANG_UNEXPECTED, "%s", why);
        }
        free(decoded);
        kind = VELO_AST_BYTES;
        break;
    }
    case VELO_TOK_DURATION:
        kind = VELO_AST_DURATION;
        break;
    case VELO_TOK_IDENT:
        /* `shared Dict[K, V]()`: a shared value constructed where no
         * annotation fixes its type. The TYPE node becomes the CALL's callee
         * (the checker's typecheck_shared.c reads it). */
        if (at_shared_qualifier(p)) {
            velo_ast_node_t *ty = parse_type(p);
            if (p->failed) {
                velo_ast_free(ty);
                return NULL;
            }
            if (!check(p, VELO_TOK_LPAREN)) {
                const char *q =
                    ty->ival == VELO_AST_TYPE_SERVED ? "served" : "shared";
                velo_ast_node_t *err =
                    fail(p, VELO_ERROR_LANG_SYNTAX,
                         "a `%s` type in an expression constructs one: "
                         "`%s %.*s[...]()`",
                         q, q, (int)ty->text_len, ty->text);
                velo_ast_free(ty);
                return err;
            }
            return ty;
        }
        kind = VELO_AST_IDENT;
        break;
    case VELO_TOK_KW_TRUE:
    case VELO_TOK_KW_FALSE: {
        parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_BOOL, t->line, t->col);
        if (n != NULL) {
            n->flag = (t->kind == VELO_TOK_KW_TRUE);
        }
        return n;
    }
    case VELO_TOK_KW_NONE:
        parser_advance(p);
        return new_node(p, VELO_AST_NONE, t->line, t->col);
    case VELO_TOK_LPAREN: {
        /* `(e)` groups; `()` / `(e,)` / `(e1, e2, …)` build a tuple (a fixed,
         * immutable sequence). A single `(e)` with no comma is grouping. */
        parser_advance(p);
        if (check(p, VELO_TOK_RPAREN)) { /* () empty tuple */
            parser_advance(p);
            return new_node(p, VELO_AST_TUPLE, t->line, t->col);
        }
        velo_ast_node_t *first = parse_expr_or_walrus(p);
        if (p->failed) {
            velo_ast_free(first);
            return NULL;
        }
        if (!check(p, VELO_TOK_COMMA)) { /* (e) grouping */
            if (!expect(p, VELO_TOK_RPAREN, "')'")) {
                velo_ast_free(first);
                return NULL;
            }
            return first;
        }
        velo_ast_node_t *n = new_node(p, VELO_AST_TUPLE, t->line, t->col);
        if (n == NULL) {
            velo_ast_free(first);
            return NULL;
        }
        adopt(p, &n->items, first);
        while (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
            if (check(p, VELO_TOK_RPAREN)) {
                break; /* trailing comma */
            }
            adopt(p, &n->items, parse_expr(p));
        }
        if (p->failed || !expect(p, VELO_TOK_RPAREN, "')'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_TOK_LBRACKET: { /* list literal [e, …] or comprehension [e for …]
                               */
        parser_advance(p);
        if (check(p, VELO_TOK_RBRACKET)) { /* [] empty list */
            parser_advance(p);
            return new_node(p, VELO_AST_LIST, t->line, t->col);
        }
        size_t wl0 = p->wl_count;
        velo_ast_node_t *first = parse_expr(p);
        if (p->failed) {
            velo_ast_free(first);
            return NULL;
        }
        if (check(p, VELO_TOK_KW_FOR)) { /* [e for x in it if c] */
            if (walrus_refuse_since(p, wl0, "a comprehension")) {
                velo_ast_free(first);
                return NULL;
            }
            return parse_comprehension(p, VELO_AST_COMP_LIST, first, NULL,
                                       t->line, t->col, VELO_TOK_RBRACKET,
                                       "']'");
        }
        velo_ast_node_t *n = new_node(p, VELO_AST_LIST, t->line, t->col);
        if (n == NULL) {
            velo_ast_free(first);
            return NULL;
        }
        adopt(p, &n->items, first);
        while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
               !check(p, VELO_TOK_RBRACKET)) {
            adopt(p, &n->items, parse_expr(p));
        }
        if (p->failed || !expect(p, VELO_TOK_RBRACKET, "']'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_TOK_LBRACE: {
        /* `{}` is an empty dict; `{k: v, …}` is a dict; `{e, …}` is a set. The
         * first element decides: a `:` after it means dict, else set. */
        parser_advance(p);
        if (check(p, VELO_TOK_RBRACE)) { /* {} -> empty dict */
            parser_advance(p);
            return new_node(p, VELO_AST_DICT, t->line, t->col);
        }
        size_t wl0 = p->wl_count;
        velo_ast_node_t *first = parse_expr(p);
        if (p->failed) {
            velo_ast_free(first);
            return NULL;
        }
        bool is_dict = check(p, VELO_TOK_COLON);
        velo_ast_node_t *dict_value = NULL;
        if (is_dict) {         /* the first pair's ': value' */
            parser_advance(p); /* ':' */
            dict_value = parse_expr(p);
            if (p->failed) {
                velo_ast_free(first);
                velo_ast_free(dict_value);
                return NULL;
            }
        }
        if (check(p, VELO_TOK_KW_FOR)) { /* {e for …} or {k: v for …} */
            if (walrus_refuse_since(p, wl0, "a comprehension")) {
                velo_ast_free(first);
                velo_ast_free(dict_value);
                return NULL;
            }
            return parse_comprehension(
                p, is_dict ? VELO_AST_COMP_DICT : VELO_AST_COMP_SET, first,
                dict_value, t->line, t->col, VELO_TOK_RBRACE, "'}'");
        }
        velo_ast_node_t *n = new_node(p, is_dict ? VELO_AST_DICT : VELO_AST_SET,
                                      t->line, t->col);
        if (n == NULL) {
            velo_ast_free(first);
            velo_ast_free(dict_value);
            return NULL;
        }
        adopt(p, &n->items, first);
        if (is_dict) {
            /* Adopt unconditionally (adopt is owned-or-freed) so dict_value is
             * never leaked even if the `first` adopt failed on OOM. */
            adopt(p, &n->items, dict_value);
        }
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        while (parser_accept(p, VELO_TOK_COMMA) && !check(p, VELO_TOK_RBRACE)) {
            adopt(p, &n->items, parse_expr(p)); /* key or element */
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            if (is_dict) {
                if (!expect(p, VELO_TOK_COLON, "':' after a key")) {
                    velo_ast_free(n);
                    return NULL;
                }
                adopt(p, &n->items, parse_expr(p)); /* value */
                if (p->failed) {
                    velo_ast_free(n);
                    return NULL;
                }
            }
        }
        if (!expect(p, VELO_TOK_RBRACE, "'}'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_TOK_KW_CONST:
        /* `const` reaching an EXPRESSION means it was written inside a task or
         * a struct body. Say the actual rule, rather than report it as a
         * mystery token: a const is module-level, and a local needs no `const`
         * because a binding is already immutable unless declared `mut`. */
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "a 'const' is module-level; a local binding is already "
                    "immutable unless declared 'mut'");
    case VELO_TOK_KW_ERROR:
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "'error' is a keyword here: call a method named "
                    "'error' dotted, 'log.error(...)', and a task named "
                    "'error' from an importing module, 'mod.error(...)'");
    default:
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "expected an expression but got %s",
                    velo_token_kind_name(t->kind));
    }
    parser_advance(p);
    velo_ast_node_t *n = new_node(p, kind, t->line, t->col);
    if (n != NULL) {
        n->text = t->lexeme;
        n->text_len = t->length;
        if (kind == VELO_AST_IDENT) {
            walrus_note_read(p, t);
        }
        if (kind == VELO_AST_IDENT && p->pin_n > 0) {
            for (size_t k = 0; k < p->pin_n; k++) {
                if (t->lexeme == p->pin_src + p->pin_offs[k]) {
                    velo_ast_pin_builtin_callee(n);
                }
            }
        }
    }
    return n;
}

/* postfix := primary ( '(' [args] ')' | '.' IDENT | '[' expr ']' )*
 *
 * A run of trailers (`x.a.a...`, `f()()...`, `x[0][0]...`) builds a left spine
 * as deep as it is long, which the checker and both backends walk recursively.
 * So each trailer counts one level against the SAME budget as
 * the nesting around it (an operator chain, by contrast, is walked in a loop
 * and not counted): the tree depth after k trailers is
 * D_k = 1 + max(D_{k-1}, depth of the k-th trailer's own arguments), D_0 the
 * primary's depth, and base + D_k may not exceed VELO_LANG_MAX_NESTING. */
static velo_ast_node_t *
parse_postfix(parser_t *p)
{
    int base = p->nest_depth;
    int outer_peak = p->nest_peak;
    p->nest_peak = base;
    velo_ast_node_t *node = parse_primary(p);
    if (p->failed) {
        velo_ast_free(
            node); /* NULL on failure today; defensive + frees if not */
        return NULL;
    }
    int depth = p->nest_peak - base;
    bool open = false; /* a trailer was parsed since the last accounting */
    for (;;) {
        if (open) {
            /* An argument / index expression went through parse_expr's own
             * nest_enter, which already counted the level the trailer node
             * itself occupies above it: take that one back, or a nested call
             * `f(f(f(...)))` would cost two levels each. */
            int rdepth = p->nest_peak - base;
            rdepth = rdepth > 0 ? rdepth - 1 : 0;
            depth = 1 + (rdepth > depth ? rdepth : depth);
            if (base + depth > VELO_LANG_MAX_NESTING) {
                velo_ast_free(node);
                /* parse_fstring keys on this message's prefix. */
                return fail(p, VELO_ERROR_LANG_SYNTAX,
                            "expression too deep: a run of postfix trailers "
                            "counts one level per trailer; with the nesting "
                            "around it this one passes %d levels; name the "
                            "parts",
                            VELO_LANG_MAX_NESTING);
            }
        }
        p->nest_peak = base;
        open = true;
        const velo_token_t *t = cur(p);
        if (at_fault_view(p)) {
            break; /* `await h ! TaskFault`: the await arm takes it */
        }
        if (parser_accept(p, VELO_TOK_BANG)) {
            /* postfix `<expr> !` — propagate the error half of a fallible
             * result to the enclosing task (docs/lang/error-model.md). A
             * trailer like a call's `(`, so `parse(s)!.field` chains. */
            velo_ast_node_t *prop =
                new_node(p, VELO_AST_TRYPROP, t->line, t->col);
            if (prop == NULL) {
                velo_ast_free(node);
                return NULL;
            }
            prop->a = node;
            node = prop;
            continue;
        }
        if (parser_accept(p, VELO_TOK_LPAREN)) {
            /* The call runs AFTER its arguments: they are parsed under the
             * effect state of what came before the call. */
            bool eff_before = p->eff_seen;
            velo_ast_node_t *call =
                new_node(p, VELO_AST_CALL, node->line, node->col);
            if (call == NULL) {
                velo_ast_free(node);
                return NULL;
            }
            p->eff_seen = eff_before;
            call->a = node;
            node = call;
            bool genexp = false;
            if (!check(p, VELO_TOK_RPAREN)) {
                do {
                    size_t wl0 = p->wl_count;
                    adopt(p, &node->items, parse_call_arg(p));
                    if (p->failed) {
                        velo_ast_free(node);
                        return NULL;
                    }
                    if (node->items.count > 1 && check(p, VELO_TOK_KW_FOR)) {
                        fail(p, VELO_ERROR_LANG_UNEXPECTED, GENEXP_SOLE_ARG);
                        velo_ast_free(node);
                        return NULL;
                    }
                    if (node->items.count == 1 && check(p, VELO_TOK_KW_FOR)) {
                        genexp = true;
                        if (!call_genexp_arg(p, node, wl0)) {
                            velo_ast_free(node);
                            return NULL;
                        }
                        break;
                    }
                } while (parser_accept(p, VELO_TOK_COMMA) &&
                         !check(p, VELO_TOK_RPAREN));
            }
            if (!genexp && !expect(p, VELO_TOK_RPAREN, "')'")) {
                velo_ast_free(node);
                return NULL;
            }
            p->eff_seen = true;
        } else if (parser_accept(p, VELO_TOK_DOT)) {
            const velo_token_t *name = expect_name(p, "an attribute name");
            if (name == NULL) {
                velo_ast_free(node);
                return NULL;
            }
            velo_ast_node_t *attr = new_node(p, VELO_AST_ATTR, t->line, t->col);
            if (attr == NULL) {
                velo_ast_free(node);
                return NULL;
            }
            attr->a = node;
            attr->text = name->lexeme;
            attr->text_len = name->length;
            node = attr;
        } else if (parser_accept(p, VELO_TOK_LBRACKET)) {
            /* `base[i]` (INDEX) or `base[start:stop]` / `base[start:stop:step]`
             * (SLICE, with its optional step). Any of the three
             * may be omitted (`[a:]`, `[:b]`, `[:]`, `[::c]`, `[a::]`, …). The
             * colon is what distinguishes a slice from a plain index — a plain
             * index has none. */
            velo_ast_node_t *start = NULL;
            if (!check(p, VELO_TOK_COLON) && !check(p, VELO_TOK_RBRACKET)) {
                start = parse_expr(p);
                if (p->failed) {
                    velo_ast_free(node);
                    velo_ast_free(start);
                    return NULL;
                }
            }
            if (parser_accept(p, VELO_TOK_COLON)) {
                velo_ast_node_t *stop = NULL;
                if (!check(p, VELO_TOK_RBRACKET) && !check(p, VELO_TOK_COLON)) {
                    stop = parse_expr(p);
                    if (p->failed) {
                        velo_ast_free(node);
                        velo_ast_free(start);
                        velo_ast_free(stop);
                        return NULL;
                    }
                }
                /* A second `:step` segment (`a[::2]`, `a[1:9:3]`). Rides the
                 * SLICE node's otherwise-unused `items[0]` slot — absent
                 * leaves `items` empty, exactly as before this segment
                 * existed. */
                velo_ast_node_t *step = NULL;
                if (parser_accept(p, VELO_TOK_COLON) &&
                    !check(p, VELO_TOK_RBRACKET)) {
                    step = parse_expr(p);
                    if (p->failed) {
                        velo_ast_free(node);
                        velo_ast_free(start);
                        velo_ast_free(stop);
                        velo_ast_free(step);
                        return NULL;
                    }
                }
                velo_ast_node_t *sl =
                    new_node(p, VELO_AST_SLICE, t->line, t->col);
                if (sl == NULL) {
                    velo_ast_free(node);
                    velo_ast_free(start);
                    velo_ast_free(stop);
                    velo_ast_free(step);
                    return NULL;
                }
                sl->a = node;
                sl->b = start;
                sl->c = stop;
                adopt(p, &sl->items, step);
                if (p->failed) {
                    velo_ast_free(sl);
                    return NULL;
                }
                node = sl;
            } else {
                /* A plain index — the expression is required (`s[]` is bad). */
                if (start == NULL) {
                    velo_ast_free(node);
                    return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                                "expected an index expression");
                }
                velo_ast_node_t *idx =
                    new_node(p, VELO_AST_INDEX, t->line, t->col);
                if (idx == NULL) {
                    velo_ast_free(node);
                    velo_ast_free(start);
                    return NULL;
                }
                idx->a = node;
                idx->b = start;
                /* `f[8, 4]` — a bracket with SEVERAL arguments. The extra ones
                 * ride `items`; an ordinary subscript leaves `items` empty, so
                 * this shape is byte-for-byte what it always was. What a
                 * multi-argument bracket MEANS is the checker's decision: only
                 * a generic task's name makes it an explicit instantiation,
                 * and every other base is refused there. */
                while (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
                    /* A comma COMMITS to another argument. Letting the loop
                     * stop on `]` instead would quietly legalise `xs[0,]`,
                     * which is a parse error at HEAD and means nothing here —
                     * the generic-parameter list's own trailing-comma
                     * tolerance is a different grammar with a different
                     * reason. */
                    if (check(p, VELO_TOK_RBRACKET)) {
                        velo_ast_free(idx);
                        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                                    "expected another argument after ','");
                    }
                    /* A KEYWORD argument (`Tensor[F32, [2, 3], device=host]()`
                     *) rides `items` beside the positional
                     * ones. Never position 0: that is `idx->b`, parsed above,
                     * and it is also where the SLICE grammar lives. */
                    adopt(p, &idx->items,
                          at_bracket_kwarg(p, 1) ? parse_bracket_kwarg(p)
                                                 : parse_expr(p));
                }
                if (p->failed) {
                    velo_ast_free(idx);
                    return NULL;
                }
                node = idx;
            }
            if (!expect(p, VELO_TOK_RBRACKET, "']'")) {
                velo_ast_free(node);
                return NULL;
            }
        } else {
            break;
        }
    }
    p->nest_peak = base + depth > outer_peak ? base + depth : outer_peak;
    return node;
}

/* unary := ('-' | '+' | '~') unary | postfix */
velo_ast_node_t *
parse_unary(parser_t *p)
{
    if (check(p, VELO_TOK_MINUS) || check(p, VELO_TOK_PLUS) ||
        check(p, VELO_TOK_TILDE)) {
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_UNARY, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->op = t->kind; /* MINUS (negate), PLUS (identity) or TILDE (not) */
        n->a = parse_unary_nested(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        if (n->a->kind != VELO_AST_INT && n->a->kind != VELO_AST_FLOAT) {
            p->eff_seen = true; /* a struct's `__neg__` runs here */
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_AWAIT)) {
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_AWAIT, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->a = parse_unary_nested(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        if (at_fault_view(p)) {
            /* `await h ! TaskFault`: the fault VIEW of the handle. The type
             * name rides the AWAIT's text, so a name walk reaches its decl. */
            parser_advance(p); /* '!' */
            const velo_token_t *ty = parser_advance(p);
            n->text = ty->lexeme;
            n->text_len = ty->length;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_SPAWN)) {
        return parse_spawn_expr(p);
    }
    return parse_power(p);
}

/* A unary operand that NESTS one level deeper: the operand of a
 * `-`/`~`/`await` and the right side of a `**` recurse without passing
 * through parse_expr, so they count here. */
static velo_ast_node_t *
parse_unary_nested(parser_t *p)
{
    if (!nest_enter(p)) {
        return NULL;
    }
    velo_ast_node_t *n = parse_unary(p);
    nest_leave(p);
    return n;
}

/* power := postfix [ '**' unary ]   (right-associative, and binds tighter than
 * a leading unary minus — `-2 ** 2` is `-(2 ** 2)` — while its exponent is a
 * full unary, so `2 ** -1` parses; both match Python). */
static velo_ast_node_t *
parse_power(parser_t *p)
{
    velo_ast_node_t *base = parse_postfix(p);
    if (p->failed) {
        velo_ast_free(
            base); /* NULL on failure today; defensive + frees if not */
        return NULL;
    }
    if (!check(p, VELO_TOK_STARSTAR)) {
        return base;
    }
    const velo_token_t *t = parser_advance(p);
    velo_ast_node_t *bin = new_node(p, VELO_AST_BINARY, base->line, base->col);
    if (bin == NULL) {
        velo_ast_free(base);
        return NULL;
    }
    bin->op = t->kind;
    bin->a = base;
    /* The right side is a unary: right-assoc, and `2 ** -1` parses. */
    bin->b = parse_unary_nested(p);
    if (p->failed) {
        velo_ast_free(bin);
        return NULL;
    }
    p->eff_seen = true; /* a negative int exponent faults; a dunder runs */
    return bin;
}

/* Length of the left spine of BINARY nodes under @p n (0 for any other node).
 * A chain's left operand is the tighter level's result, so this walks only
 * the spine that level built: each level pays its own chain once. */
static size_t
binary_spine_len(const velo_ast_node_t *n)
{
    size_t len = 0;
    while (n != NULL && n->kind == VELO_AST_BINARY) {
        len++;
        n = n->a;
    }
    return len;
}

/* Generic left-associative binary level: @p next is the tighter level and the
 * predicate decides which operator tokens bind at this level.
 *
 * A flat chain (`a + b + c + ...`) is not nesting in the source, but it builds
 * a tree as deep as it is long. Every walk of the front end and both backends
 * follows such a left spine iteratively, so a chain is bounded
 * by VELO_LANG_MAX_CHAIN operators -- a limit on memory, not on the C stack --
 * and costs nothing on the nesting budget. The spine length counts across
 * precedence levels (`a * b * c + d + e` is one spine of four operators),
 * checked per operator so an absurd chain stops before the tree outgrows
 * anything. */
static velo_ast_node_t *
parse_binary(parser_t *p, velo_ast_node_t *(*next)(parser_t *),
             bool (*is_op)(velo_token_kind_t))
{
    velo_ast_node_t *left = next(p);
    if (p->failed) {
        return NULL;
    }
    size_t spine = binary_spine_len(left);
    while (is_op(cur(p)->kind)) {
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *bin =
            new_node(p, VELO_AST_BINARY, left->line, left->col);
        if (bin == NULL) {
            velo_ast_free(left);
            return NULL;
        }
        bin->op = t->kind;
        bin->a = left;
        left = bin;
        if (t->kind == VELO_TOK_SLASH || t->kind == VELO_TOK_SLASHSLASH ||
            t->kind == VELO_TOK_PERCENT || t->kind == VELO_TOK_SHL ||
            t->kind == VELO_TOK_SHR) {
            p->eff_seen = true; /* a zero divisor / bad shift faults */
        }
        size_t wl0 = p->wl_count;
        /* A part that may not run refuses a walrus by NAME, not by the
         * effects before it: parse it with a clean flag, merge after. */
        bool eff_before = p->eff_seen;
        if (t->kind == VELO_TOK_KW_AND || t->kind == VELO_TOK_KW_OR) {
            p->eff_seen = false;
        }
        bin->b = next(p);
        p->eff_seen = p->eff_seen || eff_before;
        if (p->failed) {
            velo_ast_free(left);
            return NULL;
        }
        if ((t->kind == VELO_TOK_KW_AND || t->kind == VELO_TOK_KW_OR) &&
            walrus_refuse_since(p, wl0, "the right of `and` / `or`")) {
            velo_ast_free(left);
            return NULL;
        }
        p->eff_seen = true; /* a struct operator runs its dunder here */
        if (++spine > VELO_LANG_MAX_CHAIN) {
            velo_ast_free(left);
            /* parse_fstring keys on this message's prefix. */
            return fail(p, VELO_ERROR_LANG_SYNTAX,
                        "expression too deep: an operator chain ('a + b + "
                        "...') passes %d operators (the limit on a flat "
                        "chain); split it into named parts",
                        VELO_LANG_MAX_CHAIN);
        }
    }
    return left;
}

static bool
is_mul_op(velo_token_kind_t k)
{
    return k == VELO_TOK_STAR || k == VELO_TOK_SLASH ||
           k == VELO_TOK_SLASHSLASH || k == VELO_TOK_PERCENT;
}

static bool
is_shift_op(velo_token_kind_t k)
{
    return k == VELO_TOK_SHL || k == VELO_TOK_SHR;
}

static bool
is_add_op(velo_token_kind_t k)
{
    return k == VELO_TOK_PLUS || k == VELO_TOK_MINUS;
}

static bool
is_cmp_op(velo_token_kind_t k)
{
    return k == VELO_TOK_EQ || k == VELO_TOK_NE || k == VELO_TOK_LT ||
           k == VELO_TOK_LE || k == VELO_TOK_GT || k == VELO_TOK_GE;
}

static bool
is_and_op(velo_token_kind_t k)
{
    return k == VELO_TOK_KW_AND;
}

static bool
is_or_op(velo_token_kind_t k)
{
    return k == VELO_TOK_KW_OR;
}

static velo_ast_node_t *
parse_term(parser_t *p)
{
    return parse_binary(p, parse_unary, is_mul_op);
}

static velo_ast_node_t *
parse_additive(parser_t *p)
{
    return parse_binary(p, parse_term, is_add_op);
}

/* Bitwise levels, tighter-to-looser: shift < & < ^ < | (Python precedence),
 * all looser than the arithmetic below and tighter than comparison above. */
static bool
is_bitand_op(velo_token_kind_t k)
{
    return k == VELO_TOK_AMP;
}

static bool
is_bitxor_op(velo_token_kind_t k)
{
    return k == VELO_TOK_CARET;
}

static bool
is_bitor_op(velo_token_kind_t k)
{
    return k == VELO_TOK_PIPE;
}

static velo_ast_node_t *
parse_shift(parser_t *p)
{
    return parse_binary(p, parse_additive, is_shift_op);
}

static velo_ast_node_t *
parse_bitand(parser_t *p)
{
    return parse_binary(p, parse_shift, is_bitand_op);
}

static velo_ast_node_t *
parse_bitxor(parser_t *p)
{
    return parse_binary(p, parse_bitand, is_bitxor_op);
}

static velo_ast_node_t *
parse_bitor(parser_t *p)
{
    return parse_binary(p, parse_bitxor, is_bitor_op);
}

/* The chain code of a comparison token (`not in` is passed as VELO_TOK_KW_NOT,
 * `is` / `is not` arrive as VELO_TOK_EQ / VELO_TOK_NE). */
static velo_ast_chain_op_t
chain_op_code(velo_token_kind_t k)
{
    switch (k) {
    case VELO_TOK_LT:
        return VELO_AST_CHAIN_OP_LT;
    case VELO_TOK_LE:
        return VELO_AST_CHAIN_OP_LE;
    case VELO_TOK_GT:
        return VELO_AST_CHAIN_OP_GT;
    case VELO_TOK_GE:
        return VELO_AST_CHAIN_OP_GE;
    case VELO_TOK_EQ:
        return VELO_AST_CHAIN_OP_EQ;
    case VELO_TOK_NE:
        return VELO_AST_CHAIN_OP_NE;
    case VELO_TOK_KW_IN:
        return VELO_AST_CHAIN_OP_IN;
    default:
        return VELO_AST_CHAIN_OP_NOT_IN;
    }
}

/* A VELO_AST_CHAIN of @p nops comparisons (@p ops, chain codes) over
 * @p operands (nops + 1, adopted; freed on failure). NULL after failing. */
static velo_ast_node_t *
chain_new(parser_t *p, velo_ast_node_t **operands,
          const velo_ast_chain_op_t *ops, int nops)
{
    velo_ast_node_t *n =
        new_node(p, VELO_AST_CHAIN, operands[0]->line, operands[0]->col);
    if (n == NULL) {
        for (int i = 0; i <= nops; i++) {
            velo_ast_free(operands[i]);
        }
        return NULL;
    }
    uint64_t packed = 0;
    for (int i = 0; i < nops; i++) {
        packed |= (uint64_t)ops[i] << (3 * i);
    }
    n->aux = nops;
    n->ival = (int64_t)packed;
    for (int i = 0; i <= nops; i++) {
        adopt(p, &n->items, operands[i]); /* frees on OOM */
    }
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* Is @p call `range(hi)` / `range(lo, hi)` with no keyword argument (the
 * shape a membership test reads as bounds)? */
static bool
is_range_bounds_call(const velo_ast_node_t *call)
{
    if (call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->kind != VELO_AST_IDENT || call->a->text_len != 5 ||
        memcmp(call->a->text, "range", 5) != 0 ||
        (call->items.count != 1 && call->items.count != 2)) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        if (call->items.items[i]->kind == VELO_AST_KWARG) {
            return false;
        }
    }
    return true;
}

/* Take the bounds out of range call @p call (is_range_bounds_call) into
 * *@p lo (a minted 0 for `range(hi)`) and *@p hi, then free the call. false
 * on OOM (failed; the call freed). */
static bool
take_range_bounds(parser_t *p, velo_ast_node_t *call, velo_ast_node_t **lo,
                  velo_ast_node_t **hi)
{
    velo_ast_node_t *zero = NULL;
    if (call->items.count == 1) {
        zero = new_node(p, VELO_AST_INT, call->line, call->col);
        if (zero == NULL) {
            velo_ast_free(call);
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return false;
        }
        zero->text = "0";
        zero->text_len = 1;
    }
    *lo = zero != NULL ? zero : call->items.items[0];
    *hi = call->items.items[call->items.count - 1];
    /* Detach the bounds from the call, then free it (and `range`). */
    call->items.count = 0;
    velo_ast_free(call);
    return true;
}

/* `x in range(hi)` / `x in range(lo, hi)`: rewritten to a range tail
 * (VELO_AST_CHAIN with op VELO_TOK_KW_IN) over the operands x, lo, hi (lo is
 * 0 for the one-argument form), which the checker links as `lo <= x < hi`
 * and requires to be ints. The operands evaluate in the order x, lo, hi, each
 * once, as CPython evaluates `x in range(lo, hi)` (x, then the range's
 * bounds). A stepped range, a keyword or a spread argument is left alone (the
 * checker refuses the membership test). NULL when @p in is not that shape.
 * Takes the operands from @p in (which the caller still frees). */
static velo_ast_node_t *
in_range_chain(parser_t *p, velo_ast_node_t *in)
{
    if (!is_range_bounds_call(in->b)) {
        return NULL;
    }
    velo_ast_node_t *x = in->a;
    velo_ast_node_t *lo = NULL;
    velo_ast_node_t *hi = NULL;
    velo_ast_node_t *call = in->b;
    in->b = NULL;
    if (!take_range_bounds(p, call, &lo, &hi)) {
        return NULL;
    }
    in->a = NULL;
    velo_ast_node_t *operands[3] = {x, lo, hi};
    static const velo_ast_chain_op_t ops[2] = {VELO_AST_CHAIN_OP_IN,
                                               VELO_AST_CHAIN_OP_IN};
    velo_ast_node_t *chain = chain_new(p, operands, ops, 2);
    if (chain != NULL) {
        chain->op = VELO_TOK_KW_IN;
    }
    return chain;
}

/* comparison := bitor (cmp_op bitor)*
 * cmp_op := == | != | < | <= | > | >= | in | not in | is [not] None
 *
 * A run of TWO OR MORE comparisons (`a < b == c in d`) becomes a single
 * VELO_AST_CHAIN: Python's `a < b and b == c and c in d`, each operand
 * evaluated once, left to right, stopping at the first false comparison. A
 * single comparison stays its ordinary node (`x is None` is `x == None`,
 * `x not in c` is `not (x in c)`). */
static velo_ast_node_t *parse_comparison_core(parser_t *p);

/* An operator applied (a comparison, a chain, `in`) can run a struct's dunder
 * once its operands are in: a walrus after it is refused. */
static velo_ast_node_t *
parse_comparison(parser_t *p)
{
    velo_ast_node_t *n = parse_comparison_core(p);
    if (n != NULL &&
        (n->kind == VELO_AST_BINARY || n->kind == VELO_AST_CHAIN ||
         (n->kind == VELO_AST_UNARY && n->op == VELO_TOK_KW_NOT))) {
        p->eff_seen = true;
    }
    return n;
}

/* The comparison operator at the cursor, consumed: its token kind
 * (VELO_TOK_KW_NOT for `not in`; `is` / `is not` read as VELO_TOK_EQ /
 * VELO_TOK_NE with *@p is_none set), or 0 when the cursor holds none. */
static velo_token_kind_t
take_cmp_op(parser_t *p, bool *is_none)
{
    *is_none = false;
    velo_token_kind_t k = cur(p)->kind;
    if (is_cmp_op(k) || k == VELO_TOK_KW_IN) {
        parser_advance(p);
        return k;
    }
    if (k == VELO_TOK_KW_NOT && peek2(p)->kind == VELO_TOK_KW_IN) {
        parser_advance(p); /* 'not' */
        parser_advance(p); /* 'in' */
        return VELO_TOK_KW_NOT;
    }
    /* `is` is a contextual word, read only where an operand has just ended. */
    if (k == VELO_TOK_IDENT && cur(p)->length == 2 &&
        memcmp(cur(p)->lexeme, "is", 2) == 0) {
        parser_advance(p);
        bool negated = false;
        if (check(p, VELO_TOK_KW_NOT)) {
            parser_advance(p);
            negated = true;
        }
        *is_none = true;
        return negated ? VELO_TOK_NE : VELO_TOK_EQ;
    }
    return (velo_token_kind_t)0;
}

/* The right operand of one comparison: `None` after `is` (identity against
 * None IS the equality there: a struct, sum or protocol value equals None iff
 * it is None, so any other right-hand side is a parse error and the sugar can
 * never mean more than `== None`), else a bitor. NULL after failing. */
static velo_ast_node_t *
cmp_operand(parser_t *p, bool is_none)
{
    if (!is_none) {
        return parse_bitor(p);
    }
    if (!check(p, VELO_TOK_KW_NONE)) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "'is' compares only with None: write `is None`, "
                    "`is not None`, or use `==`");
    }
    const velo_token_t *nt = parser_advance(p);
    return new_node(p, VELO_AST_NONE, nt->line, nt->col);
}

/* One comparison `left op right` as its ordinary node (see
 * parse_comparison_core), placed at @p at (the operator) or, when NULL, at
 * @p left. Takes both operands. NULL after failing. */
static velo_ast_node_t *
cmp_single(parser_t *p, velo_token_kind_t op, const velo_token_t *at,
           velo_ast_node_t *left, velo_ast_node_t *right)
{
    bool neg_in = op == VELO_TOK_KW_NOT;
    /* An ordinary comparison sits at its left operand, `in` and `is` at
     * their operator. */
    uint32_t line = at != NULL ? at->line : left->line;
    uint32_t col = at != NULL ? at->col : left->col;
    velo_ast_node_t *bin = new_node(p, VELO_AST_BINARY, line, col);
    if (bin == NULL) {
        velo_ast_free(left);
        velo_ast_free(right);
        return NULL;
    }
    bin->op = neg_in ? VELO_TOK_KW_IN : op;
    bin->a = left;
    bin->b = right;
    if (bin->op != VELO_TOK_KW_IN) {
        return bin;
    }
    velo_ast_node_t *chain = in_range_chain(p, bin);
    if (p->failed) {
        velo_ast_free(bin);
        return NULL;
    }
    if (chain != NULL) {
        velo_ast_free(bin); /* its operands now live in the chain */
        bin = chain;
    }
    if (!neg_in) {
        return bin;
    }
    velo_ast_node_t *not_node = new_node(p, VELO_AST_UNARY, line, col);
    if (not_node == NULL) {
        velo_ast_free(bin);
        return NULL;
    }
    not_node->op = VELO_TOK_KW_NOT;
    not_node->a = bin;
    return not_node;
}

static velo_ast_node_t *
parse_comparison_core(parser_t *p)
{
    velo_ast_node_t *first = parse_bitor(p);
    if (p->failed) {
        return first;
    }
    velo_ast_node_t *operands[VELO_AST_CHAIN_MAX + 1];
    velo_token_kind_t ops[VELO_AST_CHAIN_MAX];
    const velo_token_t *at = NULL;
    int nops = 0;
    operands[0] = first;
    for (;;) {
        const velo_token_t *t = cur(p);
        bool is_none = false;
        velo_token_kind_t op = take_cmp_op(p, &is_none);
        if (op == 0) {
            break;
        }
        if (nops >= VELO_AST_CHAIN_MAX) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED, "comparison chain too long");
            for (int i = 0; i <= nops; i++) {
                velo_ast_free(operands[i]);
            }
            return NULL;
        }
        if (nops == 0 &&
            (is_none || op == VELO_TOK_KW_IN || op == VELO_TOK_KW_NOT)) {
            at = t;
        }
        size_t wl0 = p->wl_count;
        velo_ast_node_t *right = cmp_operand(p, is_none);
        /* A chain stops at the first false comparison, so its third operand
         * on may not run. */
        if (nops >= 1 && !p->failed && p->wl_count > wl0) {
            walrus_refuse_since(p, wl0, "a comparison chain's later operand");
        }
        if (p->failed) {
            velo_ast_free(right);
            for (int i = 0; i <= nops; i++) {
                velo_ast_free(operands[i]);
            }
            return NULL;
        }
        ops[nops] = op;
        operands[++nops] = right;
    }
    if (nops == 0) {
        return first;
    }
    /* `x in (a, b, c)` tests membership in the literal's elements: the tuple
     * literal is read as the list literal of the same elements. Only as the
     * last operand: a middle one is also the next comparison's left side. */
    velo_ast_node_t *last = operands[nops];
    if ((ops[nops - 1] == VELO_TOK_KW_IN || ops[nops - 1] == VELO_TOK_KW_NOT) &&
        last->kind == VELO_AST_TUPLE && last->items.count > 0) {
        last->kind = VELO_AST_LIST;
    }
    if (nops == 1) {
        return cmp_single(p, ops[0], at, operands[0], operands[1]);
    }
    velo_ast_chain_op_t codes[VELO_AST_CHAIN_MAX];
    for (int i = 0; i < nops; i++) {
        codes[i] = chain_op_code(ops[i]);
    }
    /* `a < x in range(lo, hi)`: the range's bounds become the chain's last
     * two operands (a range tail, VELO_AST_CHAIN), evaluated after x as the
     * range would be; a range in the middle of a chain stays a call, which
     * the checker refuses. */
    bool tail =
        (ops[nops - 1] == VELO_TOK_KW_IN || ops[nops - 1] == VELO_TOK_KW_NOT) &&
        is_range_bounds_call(last);
    if (tail && nops + 1 > VELO_AST_CHAIN_MAX) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "comparison chain too long (an `in range(...)` tail counts "
             "two)");
        for (int i = 0; i <= nops; i++) {
            velo_ast_free(operands[i]);
        }
        return NULL;
    }
    if (tail) {
        if (!take_range_bounds(p, last, &operands[nops], &operands[nops + 1])) {
            for (int i = 0; i < nops; i++) {
                velo_ast_free(operands[i]);
            }
            return NULL;
        }
        codes[nops] = codes[nops - 1];
        nops++;
    }
    velo_ast_node_t *chain = chain_new(p, operands, codes, nops);
    if (chain != NULL && tail) {
        chain->op = VELO_TOK_KW_IN;
    }
    return chain;
}

/* not := 'not' not | comparison   (prefix; binds looser than comparison, so
 * `not a == b` is `not (a == b)`, matching Python). */
static velo_ast_node_t *
parse_not(parser_t *p)
{
    if (check(p, VELO_TOK_KW_NOT)) {
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_UNARY, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->op = VELO_TOK_KW_NOT;
        /* Counted per `not`, like parse_unary_nested. */
        if (!nest_enter(p)) {
            velo_ast_free(n);
            return NULL;
        }
        n->a = parse_not(p);
        nest_leave(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    return parse_comparison(p);
}

/* and := not ('and' not)* */
static velo_ast_node_t *
parse_and(parser_t *p)
{
    return parse_binary(p, parse_not, is_and_op);
}

/* or := and ('or' and)* */
static velo_ast_node_t *
parse_or(parser_t *p)
{
    return parse_binary(p, parse_and, is_or_op);
}

/* expr := or  (precedence: or < and < not < comparison < arithmetic) */
/* `lambda p0, p1, …: <expr>` — an anonymous function. Params are bare untyped
 * identifiers; the body is a single expression (right-extending, so
 * `lambda x: x + n` binds the whole `x + n`). */
static velo_ast_node_t *
parse_lambda(parser_t *p)
{
    const velo_token_t *kw = parser_advance(p); /* 'lambda' */
    velo_ast_node_t *n = new_node(p, VELO_AST_LAMBDA, kw->line, kw->col);
    if (n == NULL) {
        return NULL;
    }
    if (!check(p, VELO_TOK_COLON)) { /* zero params allowed (`lambda: e`) */
        do {
            const velo_token_t *name = cur(p);
            if (!expect(p, VELO_TOK_IDENT, "a lambda parameter name")) {
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_node_t *param =
                new_node(p, VELO_AST_PARAM, name->line, name->col);
            if (param == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            param->text = name->lexeme;
            param->text_len = name->length;
            adopt(p, &n->items, param);
        } while (!p->failed && parser_accept(p, VELO_TOK_COMMA));
    }
    if (p->failed ||
        !expect(p, VELO_TOK_COLON, "':' after lambda parameters")) {
        velo_ast_free(n);
        return NULL;
    }
    size_t wl0 = p->wl_count;
    bool eff_before = p->eff_seen;
    p->eff_seen = false;  /* see parse_binary */
    n->a = parse_expr(p); /* the body expression */
    p->eff_seen = p->eff_seen || eff_before;
    if (p->failed || walrus_refuse_since(p, wl0, "a lambda body")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* cond_expr := or ('if' or 'else' expr)?  Python's `test` rule: the 'then' arm
 * (@p then, already parsed by the caller) was an `or_test`; the condition is
 * itself restricted to `or_test` (no nested bare conditional/lambda in
 * condition position without parens — matches Python); the 'else' arm recurses
 * into parse_expr, which is what makes the whole form RIGHT-associative:
 * `a if c1 else b if c2 else d` parses as `a if c1 else (b if c2 else d)`,
 * never grouping the earlier 'else' with the later 'if'. Binds looser than
 * `or`/`and`/`not` (both arms and the condition are already-reduced `or`
 * expressions by the time this runs) and tighter than `lambda` (parse_expr
 * peels off a leading `lambda` before ever reaching here, so
 * `lambda: a if c else b` is one lambda whose body is the whole conditional,
 * not a conditional between two lambdas). DEC-TERN-1 (docs/lang/README.md).
 * Takes ownership of @p then (frees it on error). */
static velo_ast_node_t *
parse_cond_expr(parser_t *p, velo_ast_node_t *then_arm)
{
    const velo_token_t *kw = parser_advance(p); /* 'if' */
    velo_ast_node_t *n = new_node(p, VELO_AST_COND, kw->line, kw->col);
    if (n == NULL) {
        velo_ast_free(then_arm);
        return NULL;
    }
    n->b = then_arm;
    n->a = parse_or(p); /* the condition */
    if (p->failed ||
        !expect(p, VELO_TOK_KW_ELSE, "'else' in a conditional expression")) {
        velo_ast_free(n);
        return NULL;
    }
    size_t wl0 = p->wl_count;
    bool eff_before = p->eff_seen;
    p->eff_seen = false;  /* see parse_binary */
    n->c = parse_expr(p); /* the 'else' arm — right-associative */
    p->eff_seen = p->eff_seen || eff_before;
    if (p->failed || walrus_refuse_since(p, wl0, "an `else` arm")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

static velo_ast_node_t *
parse_expr_level(parser_t *p)
{
    if (check(p, VELO_TOK_KW_LAMBDA)) {
        return parse_lambda(p);
    }
    size_t wl0 = p->wl_count;
    velo_ast_node_t *n = parse_or(p);
    if (p->failed || n == NULL) {
        return n;
    }
    if (check(p, VELO_TOK_KW_IF)) {
        if (walrus_refuse_since(p, wl0, "the `then` arm of a conditional")) {
            velo_ast_free(n);
            return NULL;
        }
        return parse_cond_expr(p, n);
    }
    return n;
}

/* One expression level (counted): a bracket, paren, call
 * argument, conditional arm or lambda body each nests through here. */
velo_ast_node_t *
parse_expr(parser_t *p)
{
    if (!nest_enter(p)) {
        return NULL;
    }
    velo_ast_node_t *n = parse_expr_level(p);
    nest_leave(p);
    return n;
}

/* expr_nocond := or  (no lambda, no bare conditional at THIS level). Used only
 * for a comprehension's `for <var> in <iterable>` clause (DEC-TERN-2): the
 * grammar continues right there with an optional `if <filter>`, and if the
 * iterable were parsed with the full `parse_expr` (which absorbs a trailing
 * 'if' into an attempted conditional expression), a legitimate filter's `if`
 * would be swallowed as `<iterable> if <cond> else …` and then fail looking
 * for a missing `else` — `[x for x in xs if p]` would report "expected
 * 'else'" instead of parsing `if p` as the comprehension's filter. Mirrors
 * Python's `or_test` used in `comp_for`'s iterable position (Python restricts
 * the FILTER's condition the same way via `test_nocond`, but this grammar
 * allows only one filter per comprehension with nothing following it, so
 * there is no matching trap on that side to guard against). */
static velo_ast_node_t *
parse_expr_nocond(parser_t *p)
{
    return parse_or(p);
}
