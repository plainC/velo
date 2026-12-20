/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_carry.c
 * @brief The scoped-pool escape predicate: CARRIED bindings.
 *
 * A `str` / `bytes` name an ITERATION or INSTANCE scope writes and a later
 * pass (or the code after the loop) reads is copied across the scope's
 * rewind instead of keeping the region; a future name an ITERATION scope
 * writes before every read in the pass keeps its one cell across it (escape.h's
 * velo_lang_scope_value_escapes_carrying). This file picks the candidates
 * (escape_mark_carried), a `str` / `bytes` field a CONFINED method called on
 * the struct replaces among them (docs/outer-mutation-rewind-design.md 7.4;
 * the struct bound to a constructor or a fresh factory's result, 7.6; a free
 * task's parameter as a method's `self`, 7.7), and lists the ones the region
 * writes a value minted in it (escape_collect_carried); escape.c's sink_bind
 * and name_cls give a carried name its meaning in the walk, and a callee
 * frame entered through a confined call knows the parameter bound to the
 * carried struct (escape_carry_recv). The seam is escape_internal.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape.h"
#include "velo/lang/escape_internal.h"
#include "velo/lang/slot.h" /* velo_lang_type_is_extern_handle */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

static bool
text_eq(const char *a, uint32_t al, const char *b, uint32_t bl)
{
    return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

/* Does @p n itself bind the name: a pattern capture / refinement, or a
 * lambda parameter? */
static bool
binds_here(const velo_ast_node_t *n, const char *t, uint32_t l)
{
    if (escape_pattern_binds(n) && text_eq(n->text, n->text_len, t, l)) {
        return true;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *p = n->items.items[i];
            if (p != NULL && text_eq(p->text, p->text_len, t, l)) {
                return true;
            }
        }
    }
    return false;
}

typedef struct {
    const char *t;
    uint32_t l;
    const velo_lang_type_t *type;
    bool bad;
} carry_q_t;

/* A future whose settled result a carry can keep: a scalar's lives in the
 * cell itself, a `str` / `bytes` one in one string (the VM's await copy) or
 * one adopted region (the C backend's). */
static bool
future_result_carries(const velo_lang_type_t *t)
{
    switch (tkind(t != NULL ? t->elem : NULL)) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return true;
    default:
        return false;
    }
}

/* One binding form of the name: the first sets the type, every other must
 * name the same kind (a future's, the same result kind too). */
static void
carry_note(carry_q_t *q, const velo_lang_type_t *t)
{
    velo_lang_type_kind_t k = tkind(t);
    bool fut = k == VELO_LT_FUTURE && future_result_carries(t);
    bool ok =
        (k == VELO_LT_STRING || k == VELO_LT_BYTES || fut) &&
        (q->type == NULL || (q->type->kind == k &&
                             (!fut || tkind(q->type->elem) == tkind(t->elem))));
    if (!ok) {
        q->bad = true;
    } else if (q->type == NULL) {
        q->type = t;
    }
}

static velo_ast_visit_t
carry_type_visit(const velo_ast_node_t *n, void *ctx)
{
    carry_q_t *q = ctx;
    switch (n->kind) {
    case VELO_AST_LET:
        if (text_eq(n->text, n->text_len, q->t, q->l)) {
            carry_note(q, n->b != NULL ? n->b->rtype : n->rtype);
        }
        break;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            text_eq(n->a->text, n->a->text_len, q->t, q->l)) {
            /* a declaring `=` leaves its target untyped: the value's type
             * is the binding's */
            const velo_lang_type_t *t = n->a->rtype;
            if (tkind(t) == VELO_LT_ANY && n->op == VELO_TOK_ASSIGN &&
                n->b != NULL) {
                t = n->b->rtype;
            }
            carry_note(q, t);
        }
        break;
    case VELO_AST_FOR:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
        if (text_eq(n->text, n->text_len, q->t, q->l)) {
            q->bad = true;
        }
        for (size_t i = 0; n->kind == VELO_AST_FOR && i < n->items.count; i++) {
            const velo_ast_node_t *t = n->items.items[i];
            if (text_eq(t->text, t->text_len, q->t, q->l)) {
                q->bad = true;
            }
        }
        break;
    default:
        if (binds_here(n, q->t, q->l)) {
            q->bad = true; /* a pattern capture or a lambda parameter */
        }
        break;
    }
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* The one type of a name @p task may CARRY across a rewind, or NULL: not a
 * parameter, and every binding form of it in the task a declaration or a
 * plain `=` / `+=` of one `str` type, of one `bytes` type, or of one future
 * type future_result_carries admits (so the VM has one slot row and the C
 * backend one variable for it). */
static const velo_lang_type_t *
carry_type(const velo_ast_node_t *task, const char *t, uint32_t l)
{
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p != NULL && text_eq(p->text, p->text_len, t, l)) {
            return NULL;
        }
    }
    carry_q_t q = {.t = t, .l = l, .type = NULL, .bad = false};
    (void)velo_ast_visit(task->b, carry_type_visit, &q);
    return q.bad ? NULL : q.type;
}

typedef struct {
    const char *t;
    uint32_t l;
    bool other; /* a write that is not an append of the name to itself */
} append_q_t;

/* `n = n + e` (the left-most operand of the `+` chain is `n` itself) or
 * `n += e`. */
static bool
is_self_append(const velo_ast_node_t *n, const char *t, uint32_t l)
{
    if (n->op == VELO_TOK_PLUSEQ) {
        return true;
    }
    const velo_ast_node_t *e = n->b;
    if (n->op != VELO_TOK_ASSIGN || e == NULL || e->kind != VELO_AST_BINARY ||
        e->op != VELO_TOK_PLUS) {
        return false;
    }
    while (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_PLUS &&
           e->a != NULL) {
        e = e->a;
    }
    return e->kind == VELO_AST_IDENT && text_eq(e->text, e->text_len, t, l);
}

static velo_ast_visit_t
append_only_visit(const velo_ast_node_t *n, void *ctx)
{
    append_q_t *q = ctx;
    bool let =
        n->kind == VELO_AST_LET && text_eq(n->text, n->text_len, q->t, q->l);
    bool set = n->kind == VELO_AST_ASSIGN && n->a != NULL &&
               n->a->kind == VELO_AST_IDENT &&
               text_eq(n->a->text, n->a->text_len, q->t, q->l) &&
               !is_self_append(n, q->t, q->l);
    if (let || set) {
        q->other = true;
    }
    return q->other ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

typedef struct {
    const velo_ast_node_t *scope;
} in_loop_q_t;

static velo_ast_visit_t
is_scope_visit(const velo_ast_node_t *n, void *ctx)
{
    const in_loop_q_t *q = ctx;
    return n == q->scope ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
in_loop_visit(const velo_ast_node_t *n, void *ctx)
{
    const in_loop_q_t *q = ctx;
    if (n == q->scope) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind != VELO_AST_FOR && n->kind != VELO_AST_WHILE &&
        n->kind != VELO_AST_TRANSACTION) {
        return VELO_AST_VISIT_DESCEND;
    }
    return velo_ast_visit(n, is_scope_visit, ctx) ? VELO_AST_VISIT_STOP
                                                  : VELO_AST_VISIT_SKIP;
}

/* Does the scope's rewind run at most once per activation of its task: an
 * INSTANCE scope (the whole `for`) inside no loop of the body and no
 * transaction body (which re-runs on a conflict)? */
static bool
scope_rewinds_once(const ctx_t *c)
{
    if (c->kind != VELO_LANG_SCOPE_INSTANCE) {
        return false;
    }
    in_loop_q_t q = {.scope = c->scope};
    return !velo_ast_visit(c->task->b, in_loop_visit, &q);
}

/* Is every write of the name in the scope an append to itself? Such an
 * ACCUMULATOR is not carried where the scope rewinds again and again: its
 * copy would grow with every rewind (a quadratic cost where the append alone
 * is amortised), so the scope keeps its passes instead. An instance scope
 * that rewinds once per activation (c->rewinds_once) copies it once, a
 * cost linear in what the appends built. A buffer the pass also cuts or
 * resets (`buf = buf[k:]`, `line = ""`) stays carried. */
static bool
region_only_appends(const ctx_t *c, const char *t, uint32_t l)
{
    append_q_t q = {.t = t, .l = l, .other = false};
    (void)velo_ast_visit(c->scope, append_only_visit, &q);
    return !q.other && !c->rewinds_once;
}

/* --------------------------------------------- carried struct fields --- */

/* How deep the confined-callee walks follow calls passing the struct on. */
#define CONFINE_DEPTH 8
/* How many fresh factories one walk remembers (fresh_factory). */
#define CONFINE_FRESH_MEMO 32

/* A PATH (docs/outer-mutation-rewind-design.md 7.10): the field indexes of
 * a carried path field's intermediates, root outward; empty for a plain
 * carried field. */
typedef struct {
    int32_t aux[VELO_LANG_CARRY_PATH_MAX];
    unsigned n;
} cpath_t;

static bool
path_eq(const cpath_t *a, const cpath_t *b)
{
    return a->n == b->n &&
           (a->n == 0 || memcmp(a->aux, b->aux, a->n * sizeof a->aux[0]) == 0);
}

/* Path @p p without its first @p m fields. */
static cpath_t
path_tail(const cpath_t *p, unsigned m)
{
    cpath_t r = {.n = 0};
    for (unsigned i = m; i < p->n; i++) {
        r.aux[r.n++] = p->aux[i];
    }
    return r;
}

/* The longest ATTR chain decoded: a carried path and its leaf, plus one. */
#define CHAIN_MAX (VELO_LANG_CARRY_PATH_MAX + 2)

/* An ATTR chain `b.s1. ... .sL` (L >= 1), its steps root outward; @c base
 * is NULL when it does not end in an IDENT or is longer than CHAIN_MAX. */
typedef struct {
    const velo_ast_node_t *base;
    const velo_ast_node_t *step[CHAIN_MAX];
    unsigned n;
} chain_t;

static void
chain_of(const velo_ast_node_t *n, chain_t *ch)
{
    const velo_ast_node_t *rev[CHAIN_MAX];
    unsigned m = 0;
    ch->base = NULL;
    ch->n = 0;
    while (n != NULL && n->kind == VELO_AST_ATTR) {
        if (m == CHAIN_MAX) {
            return;
        }
        rev[m++] = n;
        n = n->a;
    }
    if (n == NULL || n->kind != VELO_AST_IDENT || m == 0) {
        return;
    }
    ch->base = n;
    ch->n = m;
    for (unsigned i = 0; i < m; i++) {
        ch->step[i] = rev[m - 1 - i];
    }
}

/* How many leading steps of chain @p ch are path @p p's fields, or -1 when
 * the chain is not based on the name t[0..l). */
static int
chain_matched(const chain_t *ch, const char *t, uint32_t l, const cpath_t *p)
{
    if (ch->base == NULL ||
        !text_eq(ch->base->text, ch->base->text_len, t, l)) {
        return -1;
    }
    unsigned m = 0;
    while (m < ch->n && m < p->n && ch->step[m]->aux >= 0 &&
           ch->step[m]->aux == p->aux[m]) {
        m++;
    }
    return (int)m;
}

/* Is @p e the name t[0..l) itself (*depth 0) or the name followed by exactly
 * the first *depth fields of path @p p (an INTERMEDIATE of it)? */
static bool
names_prefix(const velo_ast_node_t *e, const char *t, uint32_t l,
             const cpath_t *p, unsigned *depth)
{
    if (e != NULL && e->kind == VELO_AST_IDENT) {
        *depth = 0;
        return text_eq(e->text, e->text_len, t, l);
    }
    chain_t ch;
    chain_of(e, &ch);
    int m = chain_matched(&ch, t, l, p);
    if (m < 1 || (unsigned)m != ch.n) {
        return false;
    }
    *depth = (unsigned)m;
    return true;
}

/* The callees a confined-callee walk is inside, each with the parameter it
 * binds the struct (or a path's intermediate) to and the rest of the path
 * from there (a call back into one of them is judged by the walk in
 * progress). */
typedef struct {
    const velo_ast_node_t *prog;
    const velo_ast_node_t *open[CONFINE_DEPTH];
    int open_param[CONFINE_DEPTH];
    cpath_t open_path[CONFINE_DEPTH];
    unsigned nopen;
    /* the factories a fresh_factory walk is inside (not fresh to itself) */
    const velo_ast_node_t *fopen[CONFINE_DEPTH];
    unsigned nfopen;
    /* factories proved fresh: a "yes" holds whatever is open (an open
     * factory can only turn an answer into "no"), so it is kept */
    const velo_ast_node_t *fyes[CONFINE_FRESH_MEMO];
    unsigned nfyes;
} confine_t;

static bool
confine_is_open(const confine_t *k, const velo_ast_node_t *d, int j,
                const cpath_t *p)
{
    for (unsigned i = 0; i < k->nopen; i++) {
        if (k->open[i] == d && k->open_param[i] == j &&
            path_eq(&k->open_path[i], p)) {
            return true;
        }
    }
    return false;
}

static void
confine_open(confine_t *k, const velo_ast_node_t *d, int j, const cpath_t *p)
{
    k->open_param[k->nopen] = j;
    k->open_path[k->nopen] = *p;
    k->open[k->nopen++] = d;
}

/* The callee that call @p n binds the plain name t[0..l), or the name
 * followed by a leading part of path @p p (an intermediate: its length in
 * *depth), to, as one parameter (velo_lang_ll_call_args: a struct's own
 * method with it as its receiver, parameter 0, or a user task called by
 * name with it as an argument; no protocol or sum dispatch, nothing
 * generic), its index in *j and the bound argument in *arg; else NULL. Two
 * such arguments are NULL too, though field_use_visit refuses them first
 * (the other argument is a bare use). */
static const velo_ast_node_t *
path_call(const velo_ast_node_t *n, const char *t, uint32_t l, const cpath_t *p,
          int *j, const velo_ast_node_t **arg, unsigned *depth)
{
    if (n->kind != VELO_AST_CALL || n->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d = velo_lang_ll_call_args(n, args);
    int at = -1;
    unsigned dp = 0;
    for (int i = 0; d != NULL && i < VELO_LANG_LL_DEST_MAX; i++) {
        unsigned m = 0;
        if (args[i] != NULL && names_prefix(args[i], t, l, p, &m)) {
            if (at >= 0) {
                return NULL;
            }
            at = i;
            dp = m;
        }
    }
    if (at < 0) {
        return NULL;
    }
    *j = at;
    *arg = args[at];
    *depth = dp;
    return d;
}

/* path_call for the plain name alone. */
static const velo_ast_node_t *
root_call(const velo_ast_node_t *n, const char *t, uint32_t l, int *j,
          const velo_ast_node_t **arg)
{
    const cpath_t none = {.n = 0};
    unsigned depth = 0;
    return path_call(n, t, l, &none, j, arg, &depth);
}

/* Is call argument @p item the bound argument @p arg (or a keyword argument
 * naming it)? */
static bool
is_bound_arg(const velo_ast_node_t *item, const velo_ast_node_t *arg)
{
    return item == arg ||
           (item != NULL && item->kind == VELO_AST_KWARG && item->a == arg);
}

static bool callee_confined(confine_t *k, const velo_ast_node_t *d, int j,
                            const cpath_t *p);
static bool fresh_factory(confine_t *k, const velo_ast_node_t *d,
                          const cpath_t *p);

/* The value constructor call @p v gives field @p aux of its struct: the
 * positional or keyword argument naming it, else the field's default; NULL
 * when there is none. */
static const velo_ast_node_t *
ctor_field_value(const velo_ast_node_t *v, int32_t aux)
{
    const velo_ast_node_t *sd = v->resolved_decl;
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || aux < 0 ||
        (size_t)aux >= sd->items.count) {
        return NULL;
    }
    const velo_ast_node_t *fd = sd->items.items[aux];
    if (fd == NULL || fd->kind != VELO_AST_FIELD) {
        return NULL;
    }
    for (size_t i = 0; i < v->items.count; i++) {
        const velo_ast_node_t *a = v->items.items[i];
        if (a == NULL) {
            return NULL;
        }
        if (a->kind == VELO_AST_KWARG) {
            if (text_eq(a->text, a->text_len, fd->text, fd->text_len)) {
                return a->a;
            }
        } else if (i == (size_t)aux) {
            return a;
        }
    }
    return fd->b;
}

/* Is @p v a value nothing but its binding can hold, and so, along path
 * @p p, is every intermediate in it (docs/outer-mutation-rewind-design.md
 * 7.6, 7.10): a struct constructor's result, or a call of a FRESH FACTORY
 * (fresh_factory) by its name or a module's, whose field p1 is again such a
 * value (an argument or a field default; never None, never a name), and so
 * on along the path? */
static bool
deep_fresh(confine_t *k, const velo_ast_node_t *v, const cpath_t *p)
{
    if (v == NULL || v->kind != VELO_AST_CALL || v->a == NULL ||
        !velo_ast_call_kind_applies(v)) {
        return false;
    }
    if (v->aux == VELO_AST_CALL_STRUCT_CTOR) {
        if (p->n == 0) {
            return true;
        }
        cpath_t rest = path_tail(p, 1);
        return deep_fresh(k, ctor_field_value(v, p->aux[0]), &rest);
    }
    bool named = v->a->kind == VELO_AST_IDENT ||
                 (v->a->kind == VELO_AST_ATTR &&
                  v->a->aux == VELO_AST_ATTR_MODULE_MEMBER);
    return named && v->aux == VELO_AST_CALL_USER_TASK &&
           fresh_factory(k, v->resolved_decl, p);
}

static bool
fresh_struct_value(confine_t *k, const velo_ast_node_t *v)
{
    const cpath_t none = {.n = 0};
    return deep_fresh(k, v, &none);
}

typedef struct {
    confine_t *k;
    const velo_ast_node_t *d; /* the factory */
    const cpath_t *p;
    unsigned returns;
    bool bad;
} fresh_q_t;

static bool factory_local_unaliased(confine_t *k, const velo_ast_node_t *d,
                                    const velo_ast_node_t *e, const cpath_t *p);

static velo_ast_visit_t
fresh_returns_visit(const velo_ast_node_t *n, void *ctx)
{
    fresh_q_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_RETURN) {
        q->returns++;
        q->bad = !deep_fresh(q->k, n->a, q->p) &&
                 !factory_local_unaliased(q->k, q->d, n->a, q->p);
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Is task @p d a FRESH FACTORY (docs/outer-mutation-rewind-design.md 7.6):
 * a task with a body, not generic, no generator, unable to park, that
 * returns, and whose every return is a deep_fresh value along path @p p or
 * an unaliased local of it (factory_local_unaliased)? A factory being
 * checked is not fresh to itself, so recursion refuses (the fixpoint starts
 * from "no"; the depth cap alone would also answer "no", later). A "yes"
 * for the empty path is memoised, so a fan-out of factories is walked once
 * each. */
static bool
fresh_factory(confine_t *k, const velo_ast_node_t *d, const cpath_t *p)
{
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator || velo_ast_decl_is_generic(d) ||
        k->nfopen == CONFINE_DEPTH) {
        return false;
    }
    for (unsigned i = 0; p->n == 0 && i < k->nfyes; i++) {
        if (k->fyes[i] == d) {
            return true;
        }
    }
    for (unsigned i = 0; i < k->nfopen; i++) {
        if (k->fopen[i] == d) {
            return false;
        }
    }
    if (velo_lang_task_may_park(k->prog, d)) {
        return false;
    }
    k->fopen[k->nfopen++] = d;
    fresh_q_t q = {.k = k, .d = d, .p = p, .returns = 0, .bad = false};
    (void)velo_ast_visit(d->b, fresh_returns_visit, &q);
    k->nfopen--;
    bool fresh = !q.bad && q.returns > 0;
    if (fresh && p->n == 0 && k->nfyes < CONFINE_FRESH_MEMO) {
        k->fyes[k->nfyes++] = d;
    }
    return fresh;
}

typedef struct {
    const char *t;
    uint32_t l;
    confine_t *k;
    /* the carried path through the name (empty for a plain field): a use
     * of an intermediate `t.p1. ... .pi` is held to the name's own rule */
    cpath_t p;
    /* the scope (NULL in a callee or a factory): an intermediate may be
     * written only outside it */
    const velo_ast_node_t *scope;
    bool in_scope;
    /* a callee's parameter: an intermediate may not be written at all */
    bool fixed;
    /* the task's local: a write of a fresh construction or a fresh
     * factory's result is a use too (a method's `self` may not be written
     * at all) */
    bool ctor_ok;
    /* a confined callee's parameter: `p is None` / `p is not None` is a use
     * too (none_test) */
    bool none_ok;
    bool bad; /* the struct reaches something other than a field access */
} field_use_q_t;

/* Is @p n `t is None` / `t is not None` (`==` / `!=` against the None
 * literal, either side): a test of the name's pointer alone, which hands the
 * struct to nothing (no `__eq__` runs: the checker rewrites only a pair of
 * one struct type)? */
static bool
none_test(const velo_ast_node_t *n, const char *t, uint32_t l)
{
    if (n->kind != VELO_AST_BINARY ||
        (n->op != VELO_TOK_EQ && n->op != VELO_TOK_NE) || n->a == NULL ||
        n->b == NULL) {
        return false;
    }
    const velo_ast_node_t *x = n->b->kind == VELO_AST_NONE ? n->a : n->b;
    const velo_ast_node_t *o = x == n->a ? n->b : n->a;
    return o->kind == VELO_AST_NONE && x->kind == VELO_AST_IDENT &&
           text_eq(x->text, x->text_len, t, l);
}

/* Every use of the struct local is a field access (an ATTR resolved to a
 * field, never a method callee) or a write of the binding with a fresh
 * construction, and no lambda names it: nothing else can hold the struct, so
 * nothing else reaches a field's value outside the walk's root frame. */
static velo_ast_visit_t
names_visit(const velo_ast_node_t *n, void *ctx)
{
    field_use_q_t *q = ctx;
    if (n->kind == VELO_AST_IDENT &&
        text_eq(n->text, n->text_len, q->t, q->l)) {
        q->bad = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t field_use_visit(const velo_ast_node_t *n, void *ctx);

/* An ATTR chain @p n through the name, with a carried path: reading a field
 * through it is a use; the chain naming an intermediate itself (a value of
 * the struct `t.p1. ... .pi`) or a method of one is not. */
static velo_ast_visit_t
path_attr_use(field_use_q_t *q, const velo_ast_node_t *n)
{
    chain_t ch;
    chain_of(n, &ch);
    int m = chain_matched(&ch, q->t, q->l, &q->p);
    if (m < 0) {
        return VELO_AST_VISIT_DESCEND;
    }
    q->bad = (unsigned)m == ch.n || ch.step[m]->aux < 0;
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
}

/* A write of an intermediate `t.p1. ... .pi` (@p depth i): admitted outside
 * the scope and outside a callee, as a deep_fresh value along the rest of
 * the path (docs/outer-mutation-rewind-design.md 7.10). */
static velo_ast_visit_t
path_write_use(field_use_q_t *q, const velo_ast_node_t *n, unsigned depth)
{
    cpath_t rest = path_tail(&q->p, depth);
    q->bad = q->fixed || q->in_scope || n->op != VELO_TOK_ASSIGN ||
             !deep_fresh(q->k, n->b, &rest);
    if (!q->bad) {
        (void)velo_ast_visit(n->b, field_use_visit, q);
    }
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
}

/* Every use of the name is a field access, the receiver of or an argument to
 * a CONFINED callee (callee_confined), or (with @c ctor_ok) a write of a
 * fresh construction or a fresh factory's result, and no lambda or spawn
 * names it: nothing but the name, and the parameter of a confined callee
 * called on it, holds the struct, so every read of a field is one the walk
 * sees as a carried field's. With a carried path, each intermediate on it is
 * held to the same rule (path_attr_use, path_write_use; callees get the
 * rest of the path). */
static velo_ast_visit_t
field_use_visit(const velo_ast_node_t *n, void *ctx)
{
    field_use_q_t *q = ctx;
    if (q->scope != NULL && n == q->scope && !q->in_scope) {
        q->in_scope = true;
        (void)velo_ast_visit(n, field_use_visit, q);
        q->in_scope = false;
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        /* a lambda's read of a field is judged in its own frame, where the
         * field is no pass value: it may not name the struct at all */
        (void)velo_ast_visit(n, names_visit, q);
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_SPAWN) {
        /* a spawned task runs beside this one: it may not name the struct */
        (void)velo_ast_visit(n, names_visit, q);
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (q->none_ok && none_test(n, q->t, q->l)) {
        return VELO_AST_VISIT_SKIP;
    }
    int j = -1;
    unsigned depth = 0;
    const velo_ast_node_t *arg = NULL;
    const velo_ast_node_t *m =
        path_call(n, q->t, q->l, &q->p, &j, &arg, &depth);
    if (m != NULL) {
        cpath_t rest = path_tail(&q->p, depth);
        q->bad = !callee_confined(q->k, m, j, &rest);
        for (size_t i = 0; i < n->items.count && !q->bad; i++) {
            if (!is_bound_arg(n->items.items[i], arg)) {
                (void)velo_ast_visit(n->items.items[i], field_use_visit, q);
            }
        }
        if (!q->bad && n->a != NULL && n->a->kind == VELO_AST_ATTR &&
            n->a->a != arg) {
            /* a free call's callee expression */
            (void)velo_ast_visit(n->a, field_use_visit, q);
        }
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    unsigned wd = 0;
    if (q->p.n > 0 && n->kind == VELO_AST_ASSIGN && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR &&
        names_prefix(n->a, q->t, q->l, &q->p, &wd)) {
        return path_write_use(q, n, wd);
    }
    if (q->p.n > 0 && n->kind == VELO_AST_ATTR) {
        return path_attr_use(q, n);
    }
    if (n->kind == VELO_AST_ATTR && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT &&
        text_eq(n->a->text, n->a->text_len, q->t, q->l)) {
        q->bad = n->aux < 0;
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    bool let =
        n->kind == VELO_AST_LET && text_eq(n->text, n->text_len, q->t, q->l);
    if (let || (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
                n->a->kind == VELO_AST_IDENT &&
                text_eq(n->a->text, n->a->text_len, q->t, q->l))) {
        /* only a fresh construction or a fresh factory's result (fresh
         * along the carried path too): any other value is a struct
         * something else may hold, and a read through it is no carried
         * field's */
        const velo_ast_node_t *v = n->b;
        q->bad = !q->ctor_ok || !deep_fresh(q->k, v, &q->p);
        if (!q->bad) {
            (void)velo_ast_visit(v, field_use_visit, q);
        }
        return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_IDENT &&
        text_eq(n->text, n->text_len, q->t, q->l)) {
        q->bad = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

typedef struct {
    field_use_q_t *use;
    bool bound; /* a pattern binds the name */
} factory_use_q_t;

/* field_use_visit over a factory's body, but a `return` of the local itself
 * is no use (the factory hands the one reference on), and a pattern binding
 * its name is (a store through it would reach another struct). */
static velo_ast_visit_t
factory_use_visit(const velo_ast_node_t *n, void *ctx)
{
    factory_use_q_t *q = ctx;
    field_use_q_t *u = q->use;
    if (n->kind == VELO_AST_RETURN && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT &&
        text_eq(n->a->text, n->a->text_len, u->t, u->l)) {
        return VELO_AST_VISIT_SKIP;
    }
    if (escape_pattern_binds(n) && text_eq(n->text, n->text_len, u->t, u->l)) {
        q->bound = true;
        return VELO_AST_VISIT_STOP;
    }
    velo_ast_visit_t r = field_use_visit(n, u);
    return u->bad ? VELO_AST_VISIT_STOP : r;
}

/* Is @p e, returned by factory @p d, a plain local of @p d (no parameter,
 * no loop or lambda binder) that nothing but itself holds: every write of it
 * a fresh construction or a fresh factory's result, every other use a field
 * access or a confined callee's receiver or argument, never passed,
 * stored, captured, spawned, rebound to another name or returned inside a
 * larger value (field_use_visit with ctor_ok)? Then the factory's result is
 * as fresh as a constructor's. Along path @p p, every intermediate is held
 * to the same rule, and every write of one is deep_fresh. */
static bool
factory_local_unaliased(confine_t *k, const velo_ast_node_t *d,
                        const velo_ast_node_t *e, const cpath_t *p)
{
    if (e == NULL || e->kind != VELO_AST_IDENT ||
        !escape_root_local(d, e, false)) {
        return false;
    }
    field_use_q_t use = {.t = e->text,
                         .l = e->text_len,
                         .k = k,
                         .p = *p,
                         .ctor_ok = true,
                         .bad = false};
    factory_use_q_t q = {.use = &use, .bound = false};
    (void)velo_ast_visit(d->b, factory_use_visit, &q);
    return !use.bad && !q.bound;
}

/* Is callee @p d CONFINED in its parameter @p j along path @p p
 * (docs/outer-mutation-rewind-design.md 7.4, 7.7, 7.10): a method or task
 * with a body, no generator, whose parameter j (a method's `self`) is used
 * only for field accesses and `is None` tests and passed only to confined
 * callees, never written and named by no lambda or spawn, and each
 * intermediate of the path through it likewise and never written? A call
 * back into a callee being checked is judged by that check. It may park:
 * nothing else holds the struct, so no task the park lets run reaches its
 * fields, and a parking call's stores land in its caller's arena before
 * the loop rewinds (7.7). */
static bool
callee_confined(confine_t *k, const velo_ast_node_t *d, int j, const cpath_t *p)
{
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator || velo_ast_decl_is_generic(d) || j < 0 ||
        (size_t)j >= d->items.count) {
        return false;
    }
    if (confine_is_open(k, d, j, p)) {
        return true;
    }
    const velo_ast_node_t *self = d->items.items[j];
    /* any binder of the parameter's name (a `for` variable, a capture):
     * a store through the name would then reach another struct */
    if (k->nopen == CONFINE_DEPTH || self == NULL ||
        self->kind != VELO_AST_PARAM ||
        velo_ast_subtree_writes_name(d->b, self->text, self->text_len)) {
        return false;
    }
    confine_open(k, d, j, p);
    field_use_q_t q = {.t = self->text,
                       .l = self->text_len,
                       .k = k,
                       .p = *p,
                       .fixed = true,
                       .ctor_ok = false,
                       .none_ok = true,
                       .bad = false};
    (void)velo_ast_visit(d->b, field_use_visit, &q);
    k->nopen--;
    return !q.bad;
}

/* Are @p a and @p b (ATTR chains) the same field of the same name, through
 * the same fields? */
static bool
same_field(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    chain_t ca;
    chain_t cb;
    chain_of(a, &ca);
    chain_of(b, &cb);
    if (ca.base == NULL || cb.base == NULL || ca.n != cb.n ||
        !text_eq(ca.base->text, ca.base->text_len, cb.base->text,
                 cb.base->text_len)) {
        return false;
    }
    for (unsigned i = 0; i < ca.n; i++) {
        if (ca.step[i]->aux < 0 || ca.step[i]->aux != cb.step[i]->aux) {
            return false;
        }
    }
    return true;
}

/* A store of @p n's field to itself plus more: `st.f = st.f + e`, or
 * `st.f += e`. */
static bool
field_self_append(const velo_ast_node_t *n)
{
    if (n->op == VELO_TOK_PLUSEQ) {
        return true;
    }
    const velo_ast_node_t *e = n->b;
    if (n->op != VELO_TOK_ASSIGN || e == NULL || e->kind != VELO_AST_BINARY ||
        e->op != VELO_TOK_PLUS) {
        return false;
    }
    while (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_PLUS &&
           e->a != NULL) {
        e = e->a;
    }
    return e->kind == VELO_AST_ATTR && same_field(e, n->a);
}

/* Is ATTR @p s a field of a struct (not an @extern handle) whose value is
 * a struct too: a step a carried path may take? */
static bool
path_step_ok(const velo_ast_node_t *s)
{
    return s->aux >= 0 && s->a != NULL &&
           tkind(s->a->rtype) == VELO_LT_STRUCT &&
           !velo_lang_type_is_extern_handle(s->a->rtype) &&
           tkind(s->rtype) == VELO_LT_STRUCT &&
           !velo_lang_type_is_extern_handle(s->rtype);
}

/* Is @p e the name, or the name followed by at most
 * VELO_LANG_CARRY_PATH_MAX struct fields (path_step_ok)? Its chain in
 * *@p ch (ch->n 0 for the bare name, ch->base the name). */
static bool
struct_path_expr(const velo_ast_node_t *e, chain_t *ch)
{
    if (e != NULL && e->kind == VELO_AST_IDENT) {
        ch->base = e;
        ch->n = 0;
        return true;
    }
    chain_of(e, ch);
    if (ch->base == NULL || ch->n > VELO_LANG_CARRY_PATH_MAX) {
        return false;
    }
    for (unsigned i = 0; i < ch->n; i++) {
        if (!path_step_ok(ch->step[i])) {
            return false;
        }
    }
    return true;
}

/* A store whose target is a `str` / `bytes` field reached from a plain IDENT
 * through at most VELO_LANG_CARRY_PATH_MAX struct fields (`b.p1. ... .pk.f`):
 * its chain in *@p ch. */
static bool
str_path_store(const velo_ast_node_t *n, chain_t *ch)
{
    const velo_ast_node_t *t = n->kind == VELO_AST_ASSIGN ? n->a : NULL;
    if (t == NULL || t->kind != VELO_AST_ATTR || t->aux < 0 ||
        !escape_t_text(t->rtype) || t->a == NULL ||
        tkind(t->a->rtype) != VELO_LT_STRUCT ||
        velo_lang_type_is_extern_handle(t->a->rtype)) {
        return false;
    }
    chain_t pre;
    if (!struct_path_expr(t->a, &pre)) {
        return false;
    }
    *ch = pre;
    ch->step[ch->n++] = t;
    return true;
}

/* The fields a path walk has come through from the scope's root: the ATTR
 * nodes naming each, root outward. */
typedef struct {
    const velo_ast_node_t *node[VELO_LANG_CARRY_PATH_MAX];
    unsigned n;
} pnodes_t;

static cpath_t
pnodes_path(const pnodes_t *pn)
{
    cpath_t p = {.n = pn->n};
    for (unsigned i = 0; i < pn->n; i++) {
        p.aux[i] = pn->node[i]->aux;
    }
    return p;
}

/* @p pre followed by the first @p m steps of chain @p ch; false past
 * VELO_LANG_CARRY_PATH_MAX. */
static bool
pnodes_join(const pnodes_t *pre, const chain_t *ch, unsigned m, pnodes_t *out)
{
    if (pre->n + m > VELO_LANG_CARRY_PATH_MAX) {
        return false;
    }
    *out = *pre;
    for (unsigned i = 0; i < m; i++) {
        out->node[out->n++] = ch->step[i];
    }
    return true;
}

/* A walk of the `str` field stores that reach a struct through its name
 * (and through the fields @c pre from the scope's root to it): in a body,
 * each `t.p. ... .f = v`, and through each callee the name or a struct path
 * from it is bound to a parameter of, its own stores through that parameter
 * (and so on through the calls passing it on). @c fn sees each store with
 * its full path from the root and stops the walk by returning true. */
typedef struct root_stores {
    const char *t;
    uint32_t l;
    pnodes_t pre;
    confine_t *k;
    bool (*fn)(struct root_stores *q, const velo_ast_node_t *store,
               const pnodes_t *path, const velo_ast_node_t *leaf);
    void *ctx;
    bool stop;
} root_stores_t;

static velo_ast_visit_t
root_stores_visit(const velo_ast_node_t *n, void *ctx)
{
    root_stores_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    chain_t ch;
    pnodes_t path;
    if (str_path_store(n, &ch) &&
        text_eq(ch.base->text, ch.base->text_len, q->t, q->l) &&
        pnodes_join(&q->pre, &ch, ch.n - 1, &path)) {
        q->stop = q->fn(q, n, &path, ch.step[ch.n - 1]);
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *m =
        !q->stop && n->kind == VELO_AST_CALL && n->a != NULL
            ? velo_lang_ll_call_args(n, args)
            : NULL;
    for (int j = 0;
         m != NULL && m->b != NULL && j < VELO_LANG_LL_DEST_MAX && !q->stop;
         j++) {
        pnodes_t in_pre;
        if (args[j] == NULL || !struct_path_expr(args[j], &ch) ||
            !text_eq(ch.base->text, ch.base->text_len, q->t, q->l) ||
            !pnodes_join(&q->pre, &ch, ch.n, &in_pre)) {
            continue;
        }
        cpath_t key = pnodes_path(&in_pre);
        if (confine_is_open(q->k, m, j, &key) || q->k->nopen == CONFINE_DEPTH) {
            continue;
        }
        const velo_ast_node_t *self = m->items.items[j];
        root_stores_t in = *q;
        in.t = self->text;
        in.l = self->text_len;
        in.pre = in_pre;
        confine_open(q->k, m, j, &key);
        (void)velo_ast_visit(m->b, root_stores_visit, &in);
        q->k->nopen--;
        q->stop = in.stop;
    }
    return q->stop ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

typedef struct {
    const pnodes_t *path;
    const velo_ast_node_t *leaf;
} field_key_t;

/* Is a store of the field (the ctx's path and leaf) through the name
 * anything but an append to itself? */
static bool
field_other_store(root_stores_t *q, const velo_ast_node_t *store,
                  const pnodes_t *path, const velo_ast_node_t *leaf)
{
    const field_key_t *key = q->ctx;
    cpath_t a = pnodes_path(path);
    cpath_t b = pnodes_path(key->path);
    return leaf->aux == key->leaf->aux && path_eq(&a, &b) &&
           !field_self_append(store);
}

/* Carried field @p i's path. */
static cpath_t
cfield_path_of(const ctx_t *c, unsigned i)
{
    cpath_t p = {.n = c->cfield_npath[i]};
    for (unsigned s = 0; s < p.n; s++) {
        p.aux[s] = c->cfield_path[i][s]->aux;
    }
    return p;
}

/* The candidate CARRIED FIELD index of field @p aux, through path @p p, of
 * the struct named rt[0..rl), or -1. */
static int
cfield_index(const ctx_t *c, const char *rt, uint32_t rl, const cpath_t *p,
             int32_t aux)
{
    for (unsigned i = 0; i < c->ncfields; i++) {
        cpath_t cp = cfield_path_of(c, i);
        if (c->cfield[i]->aux == aux && path_eq(&cp, p) &&
            text_eq(c->cfield_root[i], c->cfield_root_len[i], rt, rl)) {
            return (int)i;
        }
    }
    return -1;
}

typedef struct {
    ctx_t *c;
    const frame_t *f;
    const velo_ast_node_t *root; /* the IDENT the store reaches through */
} field_mark_q_t;

/* Does store target @p leaf (a `str` field reached from the struct @c root
 * names through the struct fields @p path, in the scope or in a callee the
 * struct or a path from it is bound to) make a new candidate CARRIED FIELD:
 * the struct is a plain local from before the scope that nothing aliases,
 * nor any intermediate of the path, each of those fresh wherever it is
 * built or written (field_use_visit), and the region does more than append
 * to the field (an accumulator's copy would grow every pass)? */
static void
field_mark(field_mark_q_t *q, const pnodes_t *path, const velo_ast_node_t *leaf)
{
    ctx_t *c = q->c;
    const velo_ast_node_t *base = q->root;
    cpath_t p = pnodes_path(path);
    if (cfield_index(c, base->text, base->text_len, &p, leaf->aux) >= 0 ||
        c->carry_over) {
        return;
    }
    const nm_t *e = escape_nm_find(q->f, base->text, base->text_len);
    if ((e != NULL && e->local) || !escape_root_local(c->task, base, false)) {
        return;
    }
    confine_t k = {.prog = c->prog};
    field_use_q_t u = {.t = base->text,
                       .l = base->text_len,
                       .k = &k,
                       .p = p,
                       .scope = c->scope,
                       .ctor_ok = true,
                       .bad = false};
    (void)velo_ast_visit(c->task->b, field_use_visit, &u);
    confine_t ka = {.prog = c->prog};
    field_key_t key = {.path = path, .leaf = leaf};
    root_stores_t qa = {.t = base->text,
                        .l = base->text_len,
                        .pre = {.n = 0},
                        .k = &ka,
                        .fn = field_other_store,
                        .ctx = &key,
                        .stop = false};
    (void)velo_ast_visit(c->scope, root_stores_visit, &qa);
    if (u.bad || (!qa.stop && !c->rewinds_once)) {
        return;
    }
    if (c->ncarry_cand == ESCAPE_CARRY_CAND_MAX) {
        c->carry_over = true; /* the scope refuses: carry-cap */
        return;
    }
    c->cfield[c->ncfields] = leaf;
    c->cfield_root[c->ncfields] = base->text;
    c->cfield_root_len[c->ncfields] = base->text_len;
    for (unsigned s = 0; s < path->n; s++) {
        c->cfield_path[c->ncfields][s] = path->node[s];
    }
    c->cfield_npath[c->ncfields] = path->n;
    c->cfield_root_type[c->ncfields] = base->rtype;
    c->cfield_used[c->ncfields] = false;
    c->ncfields++;
    c->ncarry_cand++;
}

/* A store through the parameter of a callee the scope's struct (or a path
 * from it) is bound to: a candidate of that struct's field. */
static bool
field_mark_method_store(root_stores_t *q, const velo_ast_node_t *store,
                        const pnodes_t *path, const velo_ast_node_t *leaf)
{
    (void)store;
    field_mark(q->ctx, path, leaf);
    return false;
}

/* Does another argument of call @p n than the @p j-th name the struct
 * @p base names (bare, or as the base of a path)? */
static bool
other_arg_names(const velo_ast_node_t *const *args, int j,
                const velo_ast_node_t *base)
{
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX; i++) {
        chain_t ch;
        if (i != j && args[i] != NULL && struct_path_expr(args[i], &ch) &&
            text_eq(ch.base->text, ch.base->text_len, base->text,
                    base->text_len)) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
field_mark_visit(const velo_ast_node_t *n, void *ctx)
{
    field_mark_q_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    chain_t ch;
    const pnodes_t none = {.n = 0};
    if (str_path_store(n, &ch)) {
        pnodes_t path;
        if (pnodes_join(&none, &ch, ch.n - 1, &path)) {
            q->root = ch.base;
            field_mark(q, &path, ch.step[ch.n - 1]);
        }
        return VELO_AST_VISIT_DESCEND;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *d =
        n->kind == VELO_AST_CALL ? velo_lang_ll_call_args(n, args) : NULL;
    for (int i = 0; d != NULL && d->b != NULL && i < VELO_LANG_LL_DEST_MAX;
         i++) {
        pnodes_t pre;
        if (args[i] == NULL || !struct_path_expr(args[i], &ch) ||
            other_arg_names(args, i, ch.base) ||
            !pnodes_join(&none, &ch, ch.n, &pre)) {
            continue;
        }
        /* the callee's own stores, through the parameter */
        q->root = ch.base;
        const velo_ast_node_t *self = d->items.items[i];
        cpath_t key = pnodes_path(&pre);
        confine_t k = {.prog = q->c->prog};
        confine_open(&k, d, i, &key);
        root_stores_t in = {.t = self->text,
                            .l = self->text_len,
                            .pre = pre,
                            .k = &k,
                            .fn = field_mark_method_store,
                            .ctx = q,
                            .stop = false};
        (void)velo_ast_visit(d->b, root_stores_visit, &in);
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The chain of @p e from frame @p f's view as a carried root and a path:
 * in the scope's frame its own base and fields, in a confined callee's the
 * carried receiver its parameter stands for, the receiver's path, then the
 * chain's fields. @p e is the bare name (no fields) or a chain of fields;
 * false for anything else, a frame with no carried receiver, a callee's
 * other name or a path past VELO_LANG_CARRY_PATH_MAX. */
static bool
frame_path_of(const frame_t *f, const velo_ast_node_t *e, const char **rt,
              uint32_t *rl, cpath_t *p)
{
    chain_t ch;
    if (e != NULL && e->kind == VELO_AST_IDENT) {
        ch.base = e;
        ch.n = 0;
    } else {
        chain_of(e, &ch);
        if (ch.base == NULL) {
            return false;
        }
    }
    p->n = 0;
    if (f->scope) {
        *rt = ch.base->text;
        *rl = ch.base->text_len;
    } else {
        const velo_ast_node_t *self = escape_crecv_param(f);
        if (self == NULL || !text_eq(self->text, self->text_len, ch.base->text,
                                     ch.base->text_len)) {
            return false;
        }
        *rt = f->crecv;
        *rl = f->crecv_len;
        for (unsigned i = 0; i < f->crecv_npath; i++) {
            p->aux[p->n++] = f->crecv_path[i];
        }
    }
    if (p->n + ch.n > VELO_LANG_CARRY_PATH_MAX) {
        return false;
    }
    for (unsigned i = 0; i < ch.n; i++) {
        if (ch.step[i]->aux < 0 || p->n == VELO_LANG_CARRY_PATH_MAX) {
            return false;
        }
        p->aux[p->n++] = ch.step[i]->aux;
    }
    return true;
}

int
escape_field_carried(const ctx_t *c, const frame_t *f,
                     const velo_ast_node_t *attr)
{
    if (c == NULL || c->ncfields == 0 || attr == NULL ||
        attr->kind != VELO_AST_ATTR || attr->aux < 0) {
        return -1;
    }
    const char *rt = NULL;
    uint32_t rl = 0;
    cpath_t p;
    if (!frame_path_of(f, attr->a, &rt, &rl, &p)) {
        return -1;
    }
    return cfield_index(c, rt, rl, &p, attr->aux);
}

const velo_ast_node_t *
escape_crecv_param(const frame_t *f)
{
    return f->crecv != NULL && f->decl != NULL && f->crecv_param >= 0 &&
                   (size_t)f->crecv_param < f->decl->items.count
               ? f->decl->items.items[f->crecv_param]
               : NULL;
}

/* Is @p p a leading part of carried field @p i's path? */
static bool
cfield_path_has_prefix(const ctx_t *c, unsigned i, const cpath_t *p)
{
    cpath_t cp = cfield_path_of(c, i);
    return p->n <= cp.n &&
           (p->n == 0 || memcmp(cp.aux, p->aux, p->n * sizeof p->aux[0]) == 0);
}

bool
escape_names_carried_root(const ctx_t *c, const frame_t *f,
                          const velo_ast_node_t *e)
{
    if (c == NULL || c->ncfields == 0 || e == NULL) {
        return false;
    }
    const char *rt = NULL;
    uint32_t rl = 0;
    cpath_t p;
    if (!frame_path_of(f, e, &rt, &rl, &p)) {
        return false;
    }
    for (unsigned i = 0; i < c->ncfields; i++) {
        if (text_eq(c->cfield_root[i], c->cfield_root_len[i], rt, rl) &&
            cfield_path_has_prefix(c, i, &p)) {
            return true;
        }
    }
    return false;
}

void
escape_carry_recv(const ctx_t *c, const frame_t *f, const velo_ast_node_t *call,
                  const velo_ast_node_t *d, const char **name, uint32_t *len,
                  int *param, int32_t *path, unsigned *npath)
{
    *name = NULL;
    *len = 0;
    *param = -1;
    *npath = 0;
    if (c == NULL || c->ncfields == 0 || call == NULL) {
        return;
    }
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    const velo_ast_node_t *m =
        call->kind == VELO_AST_CALL ? velo_lang_ll_call_args(call, args) : NULL;
    if (m != d) {
        return;
    }
    /* the one argument naming a carried root or a leading part of a carried
     * path (another one naming it leaves the callee unconfined) */
    for (int j = 0; d != NULL && j < VELO_LANG_LL_DEST_MAX; j++) {
        const char *rt = NULL;
        uint32_t rl = 0;
        cpath_t p;
        if (args[j] == NULL || !frame_path_of(f, args[j], &rt, &rl, &p)) {
            continue;
        }
        for (unsigned i = 0; i < c->ncfields; i++) {
            if (!text_eq(c->cfield_root[i], c->cfield_root_len[i], rt, rl) ||
                !cfield_path_has_prefix(c, i, &p)) {
                continue;
            }
            if (*name != NULL) {
                *name = NULL;
                *len = 0;
                *param = -1;
                *npath = 0;
                return;
            }
            *name = c->cfield_root[i];
            *len = c->cfield_root_len[i];
            *param = j;
            *npath = p.n;
            memcpy(path, p.aux, p.n * sizeof p.aux[0]);
            break;
        }
    }
}

/* Mark the root frame's candidate CARRIED bindings: every name the region
 * writes that is not scope-fresh and whose type carry_type admits, up to
 * ESCAPE_CARRY_CAND_MAX names and fields (one more sets carry_over: the
 * scope refuses, carry-cap).
 * A generator's loop carries too: a pass holding a `yield` is never
 * eligible, so a carry never crosses one, and the passes of a yield-free
 * loop run inside one generator step on both backends. An INSTANCE scope
 * carries across its one rewind, where the instance ends (on every edge
 * that rewinds it: the loop's end, a `break` of it or of an outer loop); a
 * region holding a `yield` is no instance scope either. */
void
escape_mark_carried(ctx_t *c, frame_t *f)
{
    if (c->carries == NULL || (c->kind != VELO_LANG_SCOPE_ITERATION &&
                               c->kind != VELO_LANG_SCOPE_INSTANCE)) {
        return;
    }
    c->rewinds_once = scope_rewinds_once(c);
    for (size_t i = 0; i < f->n; i++) {
        nm_t *e = &f->names[i];
        const velo_lang_type_t *ty =
            e->local ? NULL : carry_type(c->task, e->text, e->len);
        if (ty == NULL) {
            continue;
        }
        /* A CARRIED FUTURE: the pass reads it only after writing it, so no
         * pass awaits an earlier pass's cell; each rewind keeps the one cell
         * it names then (with its result), and the next one releases it. */
        bool fut = ty->kind == VELO_LT_FUTURE;
        if (fut ? c->kind != VELO_LANG_SCOPE_ITERATION || !e->pass_fresh
                : region_only_appends(c, e->text, e->len)) {
            continue;
        }
        if (c->ncarry_cand == ESCAPE_CARRY_CAND_MAX) {
            c->carry_over = true; /* the scope refuses: carry-cap */
            break;
        }
        e->carried = true;
        e->fut = fut;
        c->ncarry_cand++;
    }
    field_mark_q_t q = {.c = c, .f = f, .root = NULL};
    if (!c->carry_over) {
        (void)velo_ast_visit(c->scope, field_mark_visit, &q);
    }
}

/* The scope's CARRIED bindings: the candidates the region writes a value
 * minted in it (one written only values from before the mark needs no
 * copy). False, with nothing collected, when they are more than
 * VELO_LANG_SCOPE_MAX_CARRY: the scope refuses (carry-cap). */
bool
escape_collect_carried(ctx_t *c, const frame_t *f)
{
    velo_lang_scope_carries_t *out = c->carries;
    unsigned used = 0;
    for (size_t i = 0; i < f->n; i++) {
        used += f->names[i].carried && f->names[i].carry_used ? 1u : 0u;
    }
    for (unsigned i = 0; i < c->ncfields; i++) {
        used += c->cfield_used[i] ? 1u : 0u;
    }
    if (used > VELO_LANG_SCOPE_MAX_CARRY) {
        c->carry_over = true;
        return false;
    }
    for (size_t i = 0; out != NULL && i < f->n; i++) {
        const nm_t *e = &f->names[i];
        if (e->carried && e->carry_used) {
            out->at[out->count++] = (velo_lang_scope_carry_t){
                .name = e->text,
                .len = e->len,
                .type = carry_type(c->task, e->text, e->len)};
        }
    }
    for (unsigned i = 0; out != NULL && i < c->ncfields; i++) {
        const velo_ast_node_t *at = c->cfield[i];
        if (c->cfield_used[i]) {
            velo_lang_scope_carry_t *cy = &out->at[out->count++];
            *cy =
                (velo_lang_scope_carry_t){.name = c->cfield_root[i],
                                          .len = c->cfield_root_len[i],
                                          .type = at->rtype,
                                          .field = at,
                                          .npath = c->cfield_npath[i],
                                          .root_type = c->cfield_root_type[i]};
            for (unsigned s = 0; s < c->cfield_npath[i]; s++) {
                cy->path[s] = c->cfield_path[i][s];
            }
        }
    }
    return true;
}
