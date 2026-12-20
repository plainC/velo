/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The interprocedural reach walk (velo/lang/reach.h). A checker TU: the
 * method lookup and the protocol rule are the checker's own. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/prune.h" /* the reachable decls */
#include "velo/lang/reach.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h"

struct velo_lang_reach {
    const velo_ast_node_t *program;
    /* Per program item, reachable from the main module, or NULL (OOM). */
    bool *reached;
    /* Every possible target of a function-value call (a task taken as a
     * value, a lambda), built once on first use. */
    const velo_ast_node_t **fv;
    size_t nfv;
    size_t fv_cap;
    bool fv_built;
    /* The collect ran out of memory: the target list is partial, so every
     * later function-value call is a miss. */
    bool fv_failed;
    /* The current walk's visited decls (and lambdas). */
    const velo_ast_node_t **seen;
    size_t nseen;
    size_t seen_cap;
    int depth;
    const velo_lang_reach_ops_t *ops;
    void *ctx;
};

static bool
ptr_push(const velo_ast_node_t ***arr, size_t *n, size_t *cap,
         const velo_ast_node_t *p)
{
    if (*n == *cap) {
        size_t ncap = *cap == 0 ? 16 : *cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)*arr, ncap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        *arr = grown;
        *cap = ncap;
    }
    (*arr)[(*n)++] = p;
    return true;
}

static bool
ptr_seen(const velo_ast_node_t *const *arr, size_t n, const velo_ast_node_t *p)
{
    for (size_t i = 0; i < n; i++) {
        if (arr[i] == p) {
            return true;
        }
    }
    return false;
}

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

static bool
reach_miss(velo_lang_reach_t *r, velo_lang_reach_miss_t why,
           const velo_ast_node_t *decl, const velo_ast_node_t *call)
{
    return r->ops->miss != NULL && r->ops->miss(r->ctx, why, decl, call);
}

/* Is program item @p i a struct a PROTOCOL value of @p proto can hold: it
 * satisfies @p proto and the program can reach it? */
static bool
reach_satisfier(const velo_lang_reach_t *r, size_t i,
                const velo_ast_node_t *proto)
{
    const velo_ast_node_t *d = r->program->items.items[i];
    return d != NULL && d->kind == VELO_AST_STRUCT_DECL &&
           (r->reached == NULL || r->reached[i]) &&
           struct_satisfies_protocol(d, proto);
}

/* The struct decl a SUM variant IDENT names: by name AND module. */
static const velo_ast_node_t *
variant_struct_decl(const velo_lang_reach_t *r, const velo_ast_node_t *v)
{
    for (size_t i = 0; i < r->program->items.count; i++) {
        const velo_ast_node_t *d = r->program->items.items[i];
        if (d != NULL && d->kind == VELO_AST_STRUCT_DECL &&
            d->text_len == v->text_len && d->mod_id == v->mod_id &&
            memcmp(d->text, v->text, v->text_len) == 0) {
            return d;
        }
    }
    return NULL;
}

static bool reach_body(velo_lang_reach_t *r, const velo_ast_node_t *n);

/* Every possible function-value target under @p n: a task named in a VALUE
 * position (an IDENT / module-member ATTR stamped with its TASK_DECL) and
 * every lambda. */
static velo_ast_visit_t
collect_fv_visit(const velo_ast_node_t *n, void *ctx)
{
    velo_lang_reach_t *r = ctx;
    if ((n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) &&
        n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL &&
        !ptr_seen(r->fv, r->nfv, n->resolved_decl) &&
        !ptr_push(&r->fv, &r->nfv, &r->fv_cap, n->resolved_decl)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_LAMBDA &&
        !ptr_push(&r->fv, &r->nfv, &r->fv_cap, n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Enter callee @p d, reached through @p call (NULL for the root and an
 * implicit dunder): a task, a method, a lambda, or a struct whose
 * constructor runs its field defaults. */
static bool
reach_enter(velo_lang_reach_t *r, const velo_ast_node_t *d,
            const velo_ast_node_t *call)
{
    if (d == NULL) {
        return reach_miss(r, VELO_LANG_REACH_MISS_UNRESOLVED, NULL, call);
    }
    if (d->kind == VELO_AST_TASK_DECL && d->b == NULL) {
        return r->ops->bodyless != NULL && r->ops->bodyless(r->ctx, d, call);
    }
    if (velo_ast_decl_is_generic(d)) {
        return reach_miss(r, VELO_LANG_REACH_MISS_UNRESOLVED, d, call);
    }
    if (ptr_seen(r->seen, r->nseen, d)) {
        return false; /* walked already, or on the path (a cycle) */
    }
    if (!ptr_push(&r->seen, &r->nseen, &r->seen_cap, d)) {
        return reach_miss(r, VELO_LANG_REACH_MISS_UNRESOLVED, d, call);
    }
    if (r->depth >= VELO_LANG_REACH_MAX_DEPTH) {
        return reach_miss(r, VELO_LANG_REACH_MISS_DEPTH, d, call);
    }
    r->depth++;
    bool stop = false;
    if (d->kind == VELO_AST_LAMBDA) {
        stop = reach_body(r, d->a);
    } else if (d->kind == VELO_AST_STRUCT_DECL) {
        /* A CONSTRUCTOR call runs the struct's FIELD DEFAULTS (its `b` is
         * the methods container, not code a ctor runs). */
        for (size_t i = 0; !stop && i < d->items.count; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            stop =
                f != NULL && f->kind == VELO_AST_FIELD && reach_body(r, f->b);
        }
    } else {
        /* A parameter DEFAULT runs on a call that omits it (in the caller,
         * but it is the callee's code, reached from here). */
        for (size_t i = 0; !stop && i < d->items.count; i++) {
            const velo_ast_node_t *p = d->items.items[i];
            stop = p != NULL && reach_body(r, p->b);
        }
        stop = stop || reach_body(r, d->b);
    }
    r->depth--;
    return stop;
}

/* A method call on a PROTOCOL receiver dispatches at run time to the method
 * of that name on some struct that SATISFIES the protocol. */
static bool
reach_dispatch(velo_lang_reach_t *r, const velo_ast_node_t *call,
               const velo_ast_node_t *attr, const velo_ast_node_t *proto)
{
    for (size_t i = 0; i < r->program->items.count; i++) {
        if (!reach_satisfier(r, i, proto)) {
            continue;
        }
        const velo_ast_node_t *m = method_lookup(r->program->items.items[i],
                                                 attr->text, attr->text_len);
        if (m != NULL && reach_enter(r, m, call)) {
            return true;
        }
    }
    return false;
}

/* A call through a function value: every possible target. */
static bool
reach_func_value(velo_lang_reach_t *r, const velo_ast_node_t *call)
{
    if (!r->fv_built) {
        r->fv_built = true;
        r->fv_failed = velo_ast_visit(r->program, collect_fv_visit, r);
    }
    if (r->fv_failed) {
        return reach_miss(r, VELO_LANG_REACH_MISS_UNRESOLVED, NULL, call);
    }
    for (size_t i = 0; i < r->nfv; i++) {
        if (reach_enter(r, r->fv[i], call)) {
            return true;
        }
    }
    return false;
}

static bool
reach_call(velo_lang_reach_t *r, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        return reach_enter(r, n->resolved_decl, n);
    }
    if (velo_ast_call_kind_applies(n) && n->aux == VELO_AST_CALL_STRUCT_CTOR &&
        tkind(n->rtype) == VELO_LT_STRUCT && n->rtype->sdecl != NULL &&
        reach_enter(r, n->rtype->sdecl, n)) {
        return true;
    }
    if (callee == NULL) {
        return false;
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        const velo_ast_node_t *recv = callee->a;
        const velo_lang_type_t *rt = recv != NULL ? recv->rtype : NULL;
        switch (rt != NULL ? rt->kind : VELO_LT_ANY) {
        case VELO_LT_STRUCT:
        case VELO_LT_ENUM: {
            const velo_ast_node_t *m =
                method_lookup(rt->sdecl, callee->text, callee->text_len);
            if (m != NULL) {
                return reach_enter(r, m, n);
            }
            break; /* a builtin method on a struct value (e.g. a dunder) */
        }
        case VELO_LT_PROTOCOL:
            return reach_dispatch(r, n, callee, rt->sdecl);
        default:
            break; /* a builtin method (`s.find`, `xs.append`, ...) */
        }
    }
    if (tkind(callee->rtype) == VELO_LT_FUNC) {
        return r->ops->func_value != NULL ? r->ops->func_value(r->ctx, n)
                                          : reach_func_value(r, n);
    }
    return r->ops->builtin_call != NULL && r->ops->builtin_call(r->ctx, n);
}

/* The IMPLICIT dispatch: a struct value's dunders run without a CALL node, so
 * every struct-typed expression enters every dunder of its type (a protocol
 * fans out to the satisfying structs, a sum to its variants). Over-
 * approximate by design; the seen-set keeps it to one visit per method. */
static bool
reach_dunders_of(velo_lang_reach_t *r, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL) {
        return false;
    }
    switch (sdecl->kind) {
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_ENUM_DECL:
        if (sdecl->b == NULL || velo_ast_decl_is_generic(sdecl)) {
            return false;
        }
        for (size_t i = 0; i < sdecl->b->items.count; i++) {
            const velo_ast_node_t *m = sdecl->b->items.items[i];
            if (m != NULL && m->kind == VELO_AST_TASK_DECL && m->text_len > 4 &&
                m->text[0] == '_' && m->text[1] == '_' &&
                reach_enter(r, m, NULL)) {
                return true;
            }
        }
        return false;
    case VELO_AST_PROTOCOL_DECL:
        for (size_t i = 0; i < r->program->items.count; i++) {
            if (reach_satisfier(r, i, sdecl) &&
                reach_dunders_of(r, r->program->items.items[i])) {
                return true;
            }
        }
        return false;
    case VELO_AST_SUM_DECL:
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *v = sdecl->items.items[i];
            if (v != NULL && reach_dunders_of(r, variant_struct_decl(r, v))) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

/* The dunders of every struct a value of type @p t can HOLD: through the
 * element, key, tuple positions and an error union's halves. A type
 * descriptor is a tree; the dunder bodies are bounded by `seen`. */
static bool
reach_dunders_in_type(velo_lang_reach_t *r, const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_STRUCT:
    case VELO_LT_ENUM:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
        return reach_dunders_of(r, t->sdecl);
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return reach_dunders_in_type(r, t->elem);
    case VELO_LT_DICT:
        return reach_dunders_in_type(r, t->key) ||
               reach_dunders_in_type(r, t->elem);
    case VELO_LT_TUPLE:
        if (t->elems == NULL || t->nelems == 0) {
            return reach_dunders_in_type(r, t->elem);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (reach_dunders_in_type(r, t->elems[i])) {
                return true;
            }
        }
        return false;
    case VELO_LT_ERRUNION:
        return reach_dunders_in_type(r, t->elem) ||
               reach_dunders_of(r, t->sdecl);
    default:
        return false;
    }
}

static velo_ast_visit_t
reach_visit(const velo_ast_node_t *n, void *ctx)
{
    velo_lang_reach_t *r = ctx;
    if (r->ops->node != NULL) {
        velo_ast_visit_t v = r->ops->node(r->ctx, n);
        if (v != VELO_AST_VISIT_DESCEND) {
            return v;
        }
    }
    if (reach_dunders_in_type(r, n->rtype)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_CALL && reach_call(r, n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
reach_body(velo_lang_reach_t *r, const velo_ast_node_t *n)
{
    return velo_ast_visit(n, reach_visit, r);
}

velo_lang_reach_t *
velo_lang_reach_create(const velo_ast_node_t *program)
{
    velo_lang_reach_t *r = calloc(1, sizeof *r);
    if (r == NULL) {
        return NULL;
    }
    r->program = program;
    size_t nitems = program->items.count;
    r->reached = malloc((nitems > 0 ? nitems : 1) * sizeof *r->reached);
    if (r->reached != NULL &&
        velo_lang_prune_reachable(program, r->reached) != VELO_SUCCESS) {
        free(r->reached);
        r->reached = NULL;
    }
    return r;
}

void
velo_lang_reach_destroy(velo_lang_reach_t *r)
{
    if (r == NULL) {
        return;
    }
    free((void *)r->fv);
    free((void *)r->seen);
    free(r->reached);
    free(r);
}

const bool *
velo_lang_reach_reached(const velo_lang_reach_t *r)
{
    return r->reached;
}

bool
velo_lang_reach_walk(velo_lang_reach_t *r, const velo_ast_node_t *root,
                     const velo_lang_reach_ops_t *ops, void *ctx)
{
    r->nseen = 0;
    r->depth = 0;
    r->ops = ops;
    r->ctx = ctx;
    return reach_enter(r, root, NULL);
}

bool
velo_lang_reach_walk_expr(velo_lang_reach_t *r, const velo_ast_node_t *expr,
                          const velo_lang_reach_ops_t *ops, void *ctx)
{
    r->nseen = 0;
    r->depth = 0;
    r->ops = ops;
    r->ctx = ctx;
    return reach_body(r, expr);
}
