/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_bind.c
 * @brief Binding a call's arguments to a callee's parameters (see
 * velo/lang/ast_bind.h).
 *
 * The binder, the keyword reorder and the evaluation-order and copy-order
 * queries over its result.
 */

#include "velo/lang/ast_bind.h"

#include <stdio.h>  /* snprintf (bind-call diagnostics) */
#include <string.h> /* memcmp (keyword-name match) */

#include "velo/lang/ast.h"
#include "velo/lang/ast_visit.h"  /* velo_ast_walk: may_effect_node */
#include "velo/lang/extern_ffi.h" /* velo_lang_extern_out_type */
#include "velo/lang/token.h"      /* VELO_TOK_STAR, VELO_TOK_SLASH */
#include "velo/lang/type.h"       /* VELO_LT_*: type_runs_dunders */

/* Is @p p an `@extern` OUT parameter — one the C callee WRITES THROUGH, which
 * therefore takes no argument at the velo call site?
 *
 * The binder has to know, because it is what maps positional arguments onto
 * parameters: with `sqlite3_open_v2(path, Out[Db], flags, vfs)` the second
 * written argument is `flags`, which belongs at decl position 2. Asking the
 * ONE predicate here rather than taking a skip-mask from each caller means
 * every bind site — the checker's, the VM compiler's two, the C backend's two
 * — gets it right without opting in, and a future one cannot forget. */
static bool
param_is_out(const velo_ast_node_t *p)
{
    return p->a != NULL && velo_lang_extern_out_type(p->a, NULL);
}

/* True if PARAM/KWARG node @p a's name equals @p b's. */
static bool
name_eq(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    return a->text_len == b->text_len &&
           memcmp(a->text, b->text, a->text_len) == 0;
}

int
velo_ast_bind_call(const velo_ast_node_t *call, const velo_ast_node_t *decl,
                   size_t first_param, size_t max_args, velo_bind_result_t *res,
                   char *errbuf, size_t errsz, const velo_ast_node_t **at)
{
    *at = call;
    /* Precondition (the checker enforces it): the ordinary parameters precede
     * any `*args`/`**kwargs`, so the first n_normal params are exactly the
     * ordinary ones — the keyword-match and default-fill loops below index them
     * as decl->items[first_param + k] for k < n_normal.
     * Classify the callee's parameters: the ordinary ones (which take
     * positional or keyword arguments) precede an optional `*args` then
     * `**kwargs`. */
    size_t n_normal = 0;
    /* Ordinary params before a bare `*` separator (op == VELO_TOK_STAR marks a
     * keyword-only param) accept positional arguments; the keyword-only ones,
     * which follow, take a keyword argument or their default only. */
    size_t n_pos = 0; /* positional params a CALLER writes (outs excluded) */
    size_t n_posslots =
        0; /* …and the decl positions they span (outs included) */
    bool hit_kwonly = false;
    res->vararg_param = NULL;
    res->kwargs_param = NULL;
    res->nextra_pos = 0;
    res->nextra_kw = 0;
    res->ncall = (int)call->items.count;
    for (size_t j = first_param; j < decl->items.count; j++) {
        const velo_ast_node_t *p = decl->items.items[j];
        if (p->aux == VELO_AST_PARAM_VARARG) {
            res->vararg_param = p;
        } else if (p->aux == VELO_AST_PARAM_KWARGS) {
            res->kwargs_param = p;
        } else {
            if (p->op == VELO_TOK_STAR) {
                hit_kwonly = true;
            } else if (!hit_kwonly) {
                n_posslots++;
                if (!param_is_out(p)) {
                    n_pos++;
                }
            }
            n_normal++;
        }
    }
    /* The resulting parameter count (each ordinary param, plus one slot each
     * for a `*args` list and a `**kwargs` dict) must fit the callee's
     * fixed-size argument buffer as well as this result's own scratch arrays.
     */
    size_t nresult = n_normal + (res->vararg_param != NULL ? 1 : 0) +
                     (res->kwargs_param != NULL ? 1 : 0);
    if (n_normal > VELO_AST_BIND_MAX || nresult > max_args) {
        snprintf(errbuf, errsz, "too many parameters");
        return -1;
    }
    res->nfixed = (int)n_normal;
    bool claimed[VELO_AST_BIND_MAX] = {false};
    /* Positional arguments come first; a keyword ends the positional run. The
     * first n_normal fill the ordinary params; any surplus go to `*args`. */
    size_t i = 0;
    /* A DECL cursor, not the argument index: an OUT parameter occupies a decl
     * position but consumes no argument, so the two run at different rates.
     * `fixed[]` stays DECL-INDEXED — every consumer walks it in lockstep with
     * decl->items — and an out position simply keeps its NULL. */
    size_t slot = 0;
    for (; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg->kind == VELO_AST_KWARG) {
            break;
        }
        while (slot < n_posslots &&
               param_is_out(decl->items.items[first_param + slot])) {
            slot++;
        }
        if (slot < n_posslots) {
            res->fixed[slot] = arg;
            res->fixed_src[slot] = (int16_t)i;
            claimed[slot] = true;
            slot++;
        } else if (res->vararg_param != NULL) {
            if (res->nextra_pos >= VELO_AST_BIND_MAX) {
                snprintf(errbuf, errsz, "too many arguments");
                return -1;
            }
            res->extra_pos_src[res->nextra_pos] = (int16_t)i;
            res->extra_pos[res->nextra_pos++] = arg;
        } else {
            snprintf(errbuf, errsz,
                     "too many positional arguments (expected %zu)", n_pos);
            return -1;
        }
    }
    /* Keyword arguments: match an ordinary param, else collect into `**kwargs`.
     */
    for (; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg->kind != VELO_AST_KWARG) {
            *at = arg;
            snprintf(errbuf, errsz,
                     "a positional argument cannot follow a keyword argument");
            return -1;
        }
        size_t k = 0;
        bool posonly_name = false;
        for (; k < n_normal; k++) {
            const velo_ast_node_t *cand = decl->items.items[first_param + k];
            if (name_eq(cand, arg)) {
                if (cand->op == VELO_TOK_SLASH) {
                    posonly_name = true; /* by position only: not a match */
                    continue;
                }
                break;
            }
        }
        if (k < n_normal && param_is_out(decl->items.items[first_param + k])) {
            *at = arg;
            snprintf(errbuf, errsz,
                     "parameter '%.*s' is an out parameter: the callee writes "
                     "it, so it takes no argument",
                     (int)arg->text_len, arg->text);
            return -1;
        }
        if (k < n_normal) {
            if (claimed[k]) {
                *at = arg;
                snprintf(errbuf, errsz, "multiple values for parameter '%.*s'",
                         (int)arg->text_len, arg->text);
                return -1;
            }
            res->fixed[k] = arg->a;
            res->fixed_src[k] = (int16_t)i;
            claimed[k] = true;
        } else if (res->kwargs_param != NULL) {
            for (int e = 0; e < res->nextra_kw; e++) {
                if (name_eq(res->extra_kw[e], arg)) {
                    *at = arg;
                    snprintf(errbuf, errsz,
                             "multiple values for keyword argument '%.*s'",
                             (int)arg->text_len, arg->text);
                    return -1;
                }
            }
            if (res->nextra_kw >= VELO_AST_BIND_MAX) {
                snprintf(errbuf, errsz, "too many keyword arguments");
                return -1;
            }
            res->extra_kw_src[res->nextra_kw] = (int16_t)i;
            res->extra_kw[res->nextra_kw++] =
                arg; /* KWARG node: name + value */
        } else {
            *at = arg;
            snprintf(errbuf, errsz,
                     posonly_name
                         ? "parameter '%.*s' is positional-only: pass it by "
                           "position"
                         : "unexpected keyword argument '%.*s'",
                     (int)arg->text_len, arg->text);
            return -1;
        }
    }
    /* Fill unclaimed ordinary params from their defaults, or fail. */
    for (size_t k = 0; k < n_normal; k++) {
        if (!claimed[k]) {
            res->fixed_src[k] = -1;
            const velo_ast_node_t *param = decl->items.items[first_param + k];
            if (param_is_out(param)) {
                /* EXPLICITLY, not by omission: `res` is a caller's stack
                 * struct, so a slot left alone holds garbage rather than the
                 * NULL every consumer keys an out position on. */
                res->fixed[k] = NULL;
                continue;
            }
            if (param->b == NULL) {
                snprintf(errbuf, errsz, "missing argument for parameter '%.*s'",
                         (int)param->text_len, param->text);
                return -1;
            }
            res->fixed[k] = param->b; /* the default value expression */
        }
    }
    return 0;
}

bool
velo_ast_arg_is_inert(const velo_ast_node_t *n)
{
    if (n != NULL && n->kind == VELO_AST_KWARG) {
        n = n->a; /* a `**kwargs` extra: its value */
    }
    if (n == NULL) {
        return true;
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
    case VELO_AST_IDENT:
        return true;
    default:
        return false;
    }
}

/* Where KWARG value @p v is written among @p call's items; -1 when absent. */
static int
kw_value_src(const velo_ast_node_t *call, const velo_ast_node_t *v)
{
    for (size_t i = 0; v != NULL && i < call->items.count; i++) {
        const velo_ast_node_t *a = call->items.items[i];
        if (a->kind == VELO_AST_KWARG && a->a == v) {
            return (int)i;
        }
    }
    return -1;
}

bool
velo_ast_kw_values_reorder(const velo_ast_node_t *call,
                           const velo_ast_node_t *const *vals, size_t n)
{
    for (size_t p = 0; p < n; p++) {
        if (velo_ast_arg_is_inert(vals[p])) {
            continue;
        }
        int sp = kw_value_src(call, vals[p]);
        for (size_t q = p + 1; q < n; q++) {
            if (!velo_ast_arg_is_inert(vals[q]) &&
                kw_value_src(call, vals[q]) < sp) {
                return true;
            }
        }
    }
    return false;
}

const velo_ast_node_t *
velo_ast_bind_unit(const velo_bind_result_t *res, int u)
{
    if (u < res->nfixed) {
        return res->fixed[u];
    }
    u -= res->nfixed;
    if (u < res->nextra_pos) {
        return res->extra_pos[u];
    }
    return res->extra_kw[u - res->nextra_pos];
}

/* Unit @p u's place in the evaluation order: where it was written, or after
 * every written argument, by parameter, for a default. */
static int
bind_unit_rank(const velo_bind_result_t *res, int u)
{
    if (u < res->nfixed) {
        return res->fixed_src[u] >= 0 ? res->fixed_src[u] : res->ncall + u;
    }
    u -= res->nfixed;
    if (u < res->nextra_pos) {
        return res->extra_pos_src[u];
    }
    return res->extra_kw_src[u - res->nextra_pos];
}

int
velo_ast_bind_eval_order(const velo_bind_result_t *res,
                         int order[VELO_AST_BIND_UNITS], bool *reorder)
{
    int total = res->nfixed + res->nextra_pos + res->nextra_kw;
    int n = 0;
    for (int u = 0; u < total; u++) {
        if (u < res->nfixed && res->fixed[u] == NULL) {
            continue; /* an out parameter: nothing is evaluated */
        }
        /* Insertion by rank: at most VELO_AST_BIND_UNITS entries. */
        int r = bind_unit_rank(res, u);
        int at = n;
        while (at > 0 && bind_unit_rank(res, order[at - 1]) > r) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = u;
        n++;
    }
    *reorder = false;
    for (int i = 0; i < n && !*reorder; i++) {
        if (velo_ast_arg_is_inert(velo_ast_bind_unit(res, order[i]))) {
            continue;
        }
        for (int j = i + 1; j < n; j++) {
            if (order[j] < order[i] &&
                !velo_ast_arg_is_inert(velo_ast_bind_unit(res, order[j]))) {
                *reorder = true;
                break;
            }
        }
    }
    return n;
}

/* Whether @p t is a value whose operators dispatch to user code (a struct's
 * dunders, a sum's or protocol's through it). */
static bool
type_runs_dunders(const struct velo_lang_type *t)
{
    return t != NULL && (t->kind == VELO_LT_STRUCT || t->kind == VELO_LT_SUM ||
                         t->kind == VELO_LT_PROTOCOL);
}

/* velo_ast_walk callback of bind_unit_may_effect: stops at the first node
 * that may run user code. Only literals, names, field reads, f-strings and
 * operators, subscripts and container literals over values with no dunders
 * are known not to. */
static void
may_effect_node(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
                void *ctx)
{
    (void)tag;
    (void)ctx;
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
    case VELO_AST_IDENT:
        return;
    case VELO_AST_ATTR:
        velo_ast_walk_push(w, n->a, 0); /* a field read runs nothing */
        return;
    case VELO_AST_BINARY:
    case VELO_AST_CHAIN:
    case VELO_AST_UNARY:
    case VELO_AST_COND:
    case VELO_AST_INDEX:
    case VELO_AST_SLICE:
    case VELO_AST_FSTRING:
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET: {
        bool dunder = type_runs_dunders(n->a != NULL ? n->a->rtype : NULL) ||
                      type_runs_dunders(n->b != NULL ? n->b->rtype : NULL) ||
                      type_runs_dunders(n->c != NULL ? n->c->rtype : NULL);
        for (size_t i = 0; i < n->items.count && !dunder; i++) {
            const velo_ast_node_t *it = n->items.items[i];
            dunder = it != NULL && type_runs_dunders(it->rtype);
        }
        if (dunder) {
            velo_ast_walk_stop(w);
            return;
        }
        velo_ast_walk_push_children(w, n, 0);
        return;
    }
    default:
        velo_ast_walk_stop(w); /* a call, an await, ...: may run anything */
        return;
    }
}

/* Whether unit @p u can change an object a copied argument holds: a written
 * argument that may run user code (may_effect_node). An omitted default is
 * the callee's expression and names none of the caller's objects. */
static bool
bind_unit_may_effect(const velo_bind_result_t *res, int u)
{
    if (u < res->nfixed && res->fixed_src[u] < 0) {
        return false;
    }
    const velo_ast_node_t *e = velo_ast_bind_unit(res, u);
    if (e != NULL && e->kind == VELO_AST_KWARG) {
        e = e->a; /* a `**kwargs` extra: its value */
    }
    return e != NULL && velo_ast_walk(e, 0, may_effect_node, NULL);
}

bool
velo_ast_bind_copy_moves(const velo_bind_result_t *res,
                         const int order[VELO_AST_BIND_UNITS], int n,
                         const bool copied[VELO_AST_BIND_UNITS])
{
    int pos[VELO_AST_BIND_UNITS];
    for (int i = 0; i < n; i++) {
        pos[order[i]] = i;
    }
    for (int i = 0; i < n; i++) {
        int c = order[i];
        if (!copied[c]) {
            continue;
        }
        for (int j = 0; j < n; j++) {
            int e = order[j];
            if (e != c && bind_unit_may_effect(res, e) &&
                (c < e) != (pos[c] < pos[e])) {
                return true;
            }
        }
    }
    return false;
}

bool
velo_ast_bind_copy_shows(const velo_bind_result_t *res,
                         const int order[VELO_AST_BIND_UNITS], int n,
                         const bool copied[VELO_AST_BIND_UNITS],
                         bool shows[VELO_AST_BIND_UNITS])
{
    for (int u = 0; u < VELO_AST_BIND_UNITS; u++) {
        shows[u] = false;
    }
    bool any = false;
    bool effect_after = false; /* a non-inert unit later in the order */
    for (int i = n - 1; i >= 0; i--) {
        int u = order[i];
        if (copied[u] && effect_after) {
            shows[u] = true;
            any = true;
        }
        if (bind_unit_may_effect(res, u)) {
            effect_after = true;
        }
    }
    return any;
}
