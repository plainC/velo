/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/recursion_plan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/types.h"

struct velo_lang_recursion_plan {
    const velo_ast_node_t **guards; /* sorted by address */
    size_t nguards;
    const velo_ast_node_t **dunders; /* guarded dunder decls, sorted */
    size_t ndunders;
};

/* An implicit edge: declaration @c from's body hands a value to the runtime,
 * which may call the user-written dunder @c to (decl indices). */
typedef struct {
    size_t from;
    size_t to;
} rp_iedge_t;

/* A static call edge: the call node, and its target's declaration index. */
typedef struct {
    const velo_ast_node_t *call;
    size_t to;
} rp_edge_t;

typedef struct {
    const velo_ast_node_t **decls; /* tasks and methods, program order */
    size_t ndecls;
    size_t *slot_of; /* open addressing over decls: index + 1, 0 = empty */
    size_t mask;
    rp_edge_t *edges; /* every decl's edges, grouped by decl in order */
    size_t nedges;
    size_t cap_edges;
    size_t *first; /* [ndecls + 1]: decl u's edges are first[u]..first[u+1] */
    const velo_ast_node_t **guards;
    size_t nguards;
    size_t cap_guards;
    /* Every call is a guard point: a default value's, which runs in the frame
     * of whoever calls without the argument, not its declaration's. */
    bool guard_all;
    bool oom;
    /* THE IMPLICIT HALF: per decl, whether it is a user-written dunder the
     * runtime calls with no CALL node (__str__, __eq__, __hash__), the
     * implicit edges into them, and the guarded ones. */
    bool *is_dunder;
    rp_iedge_t *iedges;
    size_t niedges;
    size_t cap_iedges;
    size_t *last_from; /* per dunder: 1 + the last decl given an edge to it */
    bool *dunder_guard;
    size_t cur; /* the decl whose body the implicit walk is in */
} rp_build_t;

static size_t
rp_hash(const velo_ast_node_t *d)
{
    uintptr_t x = (uintptr_t)d;
    x ^= x >> 17;
    x *= (uintptr_t)0x9e3779b97f4a7c15ULL;
    return (size_t)(x ^ (x >> 29));
}

/* The index of declaration @p d, or SIZE_MAX when it is not a task or
 * method of the table. */
static size_t
rp_index(const rp_build_t *b, const velo_ast_node_t *d)
{
    if (d == NULL || b->ndecls == 0) {
        return SIZE_MAX;
    }
    for (size_t h = rp_hash(d) & b->mask;; h = (h + 1) & b->mask) {
        size_t s = b->slot_of[h];
        if (s == 0) {
            return SIZE_MAX;
        }
        if (b->decls[s - 1] == d) {
            return s - 1;
        }
    }
}

static void
rp_guard(rp_build_t *b, const velo_ast_node_t *call)
{
    if (b->nguards == b->cap_guards) {
        size_t nc = b->cap_guards == 0 ? 16 : b->cap_guards * 2;
        const velo_ast_node_t **g = (const velo_ast_node_t **)realloc(
            (void *)b->guards, nc * sizeof *g);
        if (g == NULL) {
            b->oom = true;
            return;
        }
        b->guards = g;
        b->cap_guards = nc;
    }
    b->guards[b->nguards++] = call;
}

static void
rp_edge(rp_build_t *b, const velo_ast_node_t *call, size_t to)
{
    if (b->nedges == b->cap_edges) {
        size_t nc = b->cap_edges == 0 ? 64 : b->cap_edges * 2;
        rp_edge_t *e = realloc(b->edges, nc * sizeof *e);
        if (e == NULL) {
            b->oom = true;
            return;
        }
        b->edges = e;
        b->cap_edges = nc;
    }
    b->edges[b->nedges++] = (rp_edge_t){.call = call, .to = to};
}

/* The method @p name of the struct or enum @p sdecl, or NULL. */
static const velo_ast_node_t *
rp_method_of(const velo_ast_node_t *sdecl, const char *name, uint32_t len)
{
    if (sdecl == NULL || sdecl->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sdecl->b->items.count; i++) {
        const velo_ast_node_t *m = sdecl->b->items.items[i];
        if (m->kind == VELO_AST_TASK_DECL && m->text_len == len &&
            memcmp(m->text, name, len) == 0) {
            return m;
        }
    }
    return NULL;
}

/* Does @p call hand a function value to its callee (a builtin's `key=`, a
 * native's callback)? A callee with no velo body can call it back. */
static bool
rp_passes_function(const velo_ast_node_t *call)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg->kind == VELO_AST_KWARG) {
            arg = arg->a;
        }
        if (arg != NULL && arg->rtype != NULL &&
            arg->rtype->kind == VELO_LT_FUNC) {
            return true;
        }
    }
    return false;
}

/* Has the task @p d a parameter of function type? Its body's call through
 * it is then the guard point, not the call handing it the value. */
static bool
rp_takes_function(const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p->kind == VELO_AST_PARAM && p->rtype != NULL &&
            p->rtype->kind == VELO_LT_FUNC) {
            return true;
        }
    }
    return false;
}

/* Record an edge to declaration @p d, which has a body; a declaration the
 * table does not hold fails closed, a guard point. */
static void
rp_edge_to(rp_build_t *b, const velo_ast_node_t *call, const velo_ast_node_t *d)
{
    size_t v = rp_index(b, d);
    if (v == SIZE_MAX) {
        rp_guard(b, call);
    } else {
        rp_edge(b, call, v);
    }
}

/* Record @p call: an edge to the declaration it resolves to, a guard point
 * when no static edge can follow it, or nothing (a constructor, a builtin
 * or a native or `@extern` row that is handed no function value). */
static void
rp_call(rp_build_t *b, const velo_ast_node_t *call)
{
    if (b->guard_all) {
        rp_guard(b, call);
        return;
    }
    const velo_ast_node_t *d = call->resolved_decl;
    if (d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL) {
        rp_edge_to(b, call, d);
        /* A function value its parameters cannot take reaches a builtin
         * behind the declaration (`sorted(xs, key=f)`). */
        if (rp_passes_function(call) && !rp_takes_function(d)) {
            rp_guard(b, call);
        }
        return;
    }
    const velo_ast_node_t *callee = call->a;
    if (callee != NULL && callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->rtype != NULL) {
        const struct velo_lang_type *rt = callee->a->rtype;
        switch (rt->kind) {
        case VELO_LT_STRUCT:
        case VELO_LT_ENUM: {
            const velo_ast_node_t *m =
                rp_method_of(rt->sdecl, callee->text, callee->text_len);
            if (m != NULL && m->b != NULL) {
                rp_edge_to(b, call, m);
                return;
            }
            break;
        }
        case VELO_LT_PROTOCOL:
        case VELO_LT_SUM:
        case VELO_LT_VAR:
            rp_guard(b, call);
            return;
        default:
            break;
        }
    }
    if ((callee != NULL && callee->rtype != NULL &&
         callee->rtype->kind == VELO_LT_FUNC) ||
        rp_passes_function(call)) {
        rp_guard(b, call);
    }
}

static velo_ast_visit_t rp_visit(const velo_ast_node_t *n, void *ctx);

static void
rp_walk(rp_build_t *b, const velo_ast_node_t *n)
{
    if (n != NULL) {
        (void)velo_ast_visit(n, rp_visit, b);
    }
}

static velo_ast_visit_t
rp_visit(const velo_ast_node_t *n, void *ctx)
{
    rp_build_t *b = ctx;
    if (n->kind == VELO_AST_SPAWN) {
        /* The spawned call's operands run here; the call itself is a task. */
        const velo_ast_node_t *call = n->a;
        if (call != NULL && call->kind == VELO_AST_CALL) {
            if (call->a != NULL && call->a->kind == VELO_AST_ATTR) {
                rp_walk(b, call->a->a);
            }
            for (size_t i = 0; i < call->items.count; i++) {
                rp_walk(b, call->items.items[i]);
            }
            return VELO_AST_VISIT_SKIP;
        }
        return VELO_AST_VISIT_DESCEND;
    }
    if (n->kind == VELO_AST_CALL) {
        rp_call(b, n);
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
rp_add_decl(rp_build_t *b, const velo_ast_node_t *d, size_t *at)
{
    if (b->decls != NULL) {
        b->decls[*at] = d;
    }
    (*at)++;
}

/* Count (decls NULL) or fill the declaration table, in program order. */
static size_t
rp_collect(rp_build_t *b, const velo_ast_node_t *program)
{
    size_t at = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            rp_add_decl(b, d, &at);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (d->b->items.items[m]->kind == VELO_AST_TASK_DECL) {
                    rp_add_decl(b, d->b->items.items[m], &at);
                }
            }
        }
    }
    return at;
}

/* Walk @p d's parameter defaults (a task) or field defaults (a struct): a
 * default is compiled at each call site that leaves the argument out, so its
 * calls run in whatever frame that is, and each is a guard point. */
static void
rp_walk_item_defaults(rp_build_t *b, const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *it = d->items.items[i];
        if ((it->kind == VELO_AST_PARAM || it->kind == VELO_AST_FIELD) &&
            it->b != NULL) {
            rp_walk(b, it->b);
        }
    }
}

static void
rp_walk_defaults(rp_build_t *b, const velo_ast_node_t *program)
{
    b->guard_all = true;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL) {
            rp_walk_item_defaults(b, d);
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (d->b->items.items[m]->kind == VELO_AST_TASK_DECL) {
                    rp_walk_item_defaults(b, d->b->items.items[m]);
                }
            }
        }
    }
    b->guard_all = false;
}

/* ---- the implicit dunders ---------------------------------------------
 *
 * The runtime calls a user-written `__str__` (print, str(), an f-string, a
 * container's render) or `__eq__` / `__hash__` (a keyed container, a
 * container compare) with no CALL node in the source. Each body's operands
 * give IMPLICIT EDGES to every such dunder their static type can reach; a
 * dunder an implicit back edge enters (rp_back_edges) is a GUARDED DUNDER,
 * checked wherever it is entered. FAIL CLOSED: every operand
 * counts unless its position cannot call a dunder (rp_judge_children), and a
 * type that names no concrete declaration reaches every dunder. */

static bool
rp_is_dunder_name(const velo_ast_node_t *m)
{
    return (m->text_len == 7 && memcmp(m->text, "__str__", 7) == 0) ||
           (m->text_len == 6 && memcmp(m->text, "__eq__", 6) == 0) ||
           (m->text_len == 8 && memcmp(m->text, "__hash__", 8) == 0);
}

static void
rp_iedge(rp_build_t *b, size_t to)
{
    if (b->cur == SIZE_MAX) {
        /* a default's operand: it runs in whichever frame leaves the
         * argument out, so the dunder it reaches is guarded outright */
        b->dunder_guard[to] = true;
        return;
    }
    if (b->last_from[to] == b->cur + 1) {
        return;
    }
    b->last_from[to] = b->cur + 1;
    if (b->niedges == b->cap_iedges) {
        size_t nc = b->cap_iedges == 0 ? 32 : b->cap_iedges * 2;
        rp_iedge_t *e = realloc(b->iedges, nc * sizeof *e);
        if (e == NULL) {
            b->oom = true;
            return;
        }
        b->iedges = e;
        b->cap_iedges = nc;
    }
    b->iedges[b->niedges++] = (rp_iedge_t){.from = b->cur, .to = to};
}

/* An edge to every dunder: a value whose concrete type is not known here. */
static void
rp_iedge_all(rp_build_t *b)
{
    for (size_t v = 0; v < b->ndecls; v++) {
        if (b->is_dunder[v]) {
            rp_iedge(b, v);
        }
    }
}

/* The struct and enum declarations one type walk has entered. */
typedef struct {
    const velo_ast_node_t *seen[32];
    size_t nseen;
    bool all; /* gave up: edges to every dunder */
} rp_reach_t;

static void rp_reach_type(rp_build_t *b, rp_reach_t *r,
                          const struct velo_lang_type *t);

/* Edges to the dunders declaration @p d (a struct, enum, sum or protocol)
 * can reach: its own user-written ones and its fields'. */
static void
rp_reach_decl(rp_build_t *b, rp_reach_t *r, const velo_ast_node_t *d)
{
    if (r->all) {
        return;
    }
    if (d == NULL ||
        (d->kind != VELO_AST_STRUCT_DECL && d->kind != VELO_AST_ENUM_DECL &&
         d->kind != VELO_AST_SUM_DECL)) {
        r->all = true;
        return;
    }
    for (size_t i = 0; i < r->nseen; i++) {
        if (r->seen[i] == d) {
            return;
        }
    }
    if (r->nseen == sizeof r->seen / sizeof r->seen[0]) {
        r->all = true;
        return;
    }
    r->seen[r->nseen++] = d;
    if (d->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < d->items.count && !r->all; i++) {
            const velo_ast_node_t *v = d->items.items[i];
            if (v->rtype != NULL && v->rtype->kind == VELO_LT_STRUCT) {
                rp_reach_decl(b, r, v->rtype->sdecl);
            } else {
                rp_reach_decl(b, r, v->resolved_decl);
            }
        }
        return;
    }
    if (d->b != NULL) {
        for (size_t m = 0; m < d->b->items.count; m++) {
            const velo_ast_node_t *md = d->b->items.items[m];
            if (md->kind != VELO_AST_TASK_DECL) {
                continue;
            }
            size_t v = rp_index(b, md);
            if (v != SIZE_MAX && b->is_dunder[v]) {
                rp_iedge(b, v);
            }
        }
    }
    if (d->kind == VELO_AST_STRUCT_DECL) {
        for (size_t i = 0; i < d->items.count && !r->all; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            const struct velo_lang_type *ft =
                f->rtype != NULL ? f->rtype
                                 : (f->a != NULL ? f->a->rtype : NULL);
            if (ft == NULL) {
                r->all = true;
            } else {
                rp_reach_type(b, r, ft);
            }
        }
    }
}

static void
rp_reach_type(rp_build_t *b, rp_reach_t *r, const struct velo_lang_type *t)
{
    if (t == NULL || r->all) {
        return;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_STRING:
    case VELO_LT_CHAR:
    case VELO_LT_BYTES:
    case VELO_LT_RANGE:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_FUNC:
    case VELO_LT_HANDLE:
    case VELO_LT_ARRAY:
        return;
    case VELO_LT_STRUCT:
    case VELO_LT_ENUM:
    case VELO_LT_SUM:
        rp_reach_decl(b, r, t->sdecl);
        return;
    case VELO_LT_ERRUNION:
        rp_reach_type(b, r, t->elem);
        rp_reach_decl(b, r, t->sdecl);
        return;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_DICT:
    case VELO_LT_TUPLE:
    case VELO_LT_OPTIONAL:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
    case VELO_LT_CHAN:
    case VELO_LT_FUTURE:
        rp_reach_type(b, r, t->elem);
        rp_reach_type(b, r, t->key);
        for (uint32_t i = 0; i < t->nelems; i++) {
            rp_reach_type(b, r, t->elems[i]);
        }
        return;
    default: /* a protocol, a type variable, a kind added later */
        r->all = true;
        return;
    }
}

/* An operand of type @p t is handed to an operation that may render, hash
 * or compare it. */
static void
rp_operand(rp_build_t *b, const velo_ast_node_t *n)
{
    if (n == NULL || n->rtype == NULL || n->kind == VELO_AST_TYPE ||
        n->kind == VELO_AST_FUNC_TYPE || n->kind == VELO_AST_OPTIONAL_TYPE ||
        n->kind == VELO_AST_ERRUNION_TYPE) {
        return;
    }
    rp_reach_t r = {.nseen = 0, .all = false};
    rp_reach_type(b, &r, n->rtype);
    if (r.all) {
        rp_iedge_all(b);
    }
}

/* Is @p call a call of a velo declaration (a task or method with a body, a
 * constructor), whose arguments are only bound, never rendered or hashed? */
static bool
rp_binds_args(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call->resolved_decl;
    if (d != NULL && ((d->kind == VELO_AST_TASK_DECL && d->b != NULL) ||
                      d->kind == VELO_AST_STRUCT_DECL)) {
        return true;
    }
    const velo_ast_node_t *callee = call->a;
    if (callee != NULL && callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->rtype != NULL &&
        (callee->a->rtype->kind == VELO_LT_STRUCT ||
         callee->a->rtype->kind == VELO_LT_ENUM)) {
        const velo_ast_node_t *m = rp_method_of(callee->a->rtype->sdecl,
                                                callee->text, callee->text_len);
        return m != NULL && m->b != NULL;
    }
    return false;
}

/* Judge @p n's children: each is an operand (rp_operand) unless its
 * position only binds, stores, returns or reads a field of it. */
static void
rp_judge_children(rp_build_t *b, const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_LET:
    case VELO_AST_RETURN:
    case VELO_AST_YIELD:
    case VELO_AST_EXPR_STMT:
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_KWARG: /* judged with its call */
        return;
    case VELO_AST_ASSIGN:
        if (n->op == VELO_TOK_ASSIGN) {
            return;
        }
        break;
    case VELO_AST_ATTR:
        if (n->a != NULL && n->a->rtype != NULL &&
            (n->a->rtype->kind == VELO_LT_STRUCT ||
             n->a->rtype->kind == VELO_LT_ENUM ||
             n->a->rtype->kind == VELO_LT_SUM ||
             n->a->rtype->kind == VELO_LT_PROTOCOL)) {
            return; /* a field read, or a method's receiver */
        }
        break;
    case VELO_AST_CALL: {
        bool binds = rp_binds_args(n);
        rp_operand(b, n->b);
        rp_operand(b, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arg = n->items.items[i];
            if (arg->kind == VELO_AST_KWARG) {
                arg = arg->a;
            }
            if (!binds) {
                rp_operand(b, arg);
            }
        }
        return; /* the callee: an ATTR judges its own receiver */
    }
    default:
        break;
    }
    rp_operand(b, n->a);
    rp_operand(b, n->b);
    rp_operand(b, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        rp_operand(b, n->items.items[i]);
    }
}

static velo_ast_visit_t
rp_implicit_visit(const velo_ast_node_t *n, void *ctx)
{
    rp_build_t *b = ctx;
    if (b->oom) {
        return VELO_AST_VISIT_STOP;
    }
    rp_judge_children(b, n);
    return VELO_AST_VISIT_DESCEND;
}

static void
rp_implicit_walk(rp_build_t *b, size_t cur, const velo_ast_node_t *n)
{
    if (n != NULL) {
        b->cur = cur;
        (void)velo_ast_visit(n, rp_implicit_visit, b);
    }
}

/* Every declaration's body, and every default (rp_iedge's SIZE_MAX). */
static void
rp_implicit_edges(rp_build_t *b, const velo_ast_node_t *program)
{
    for (size_t u = 0; u < b->ndecls && !b->oom; u++) {
        rp_implicit_walk(b, u, b->decls[u]->b);
    }
    for (size_t i = 0; program != NULL && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        for (size_t k = 0; k < d->items.count; k++) {
            const velo_ast_node_t *it = d->items.items[k];
            if ((d->kind == VELO_AST_TASK_DECL ||
                 d->kind == VELO_AST_STRUCT_DECL) &&
                (it->kind == VELO_AST_PARAM || it->kind == VELO_AST_FIELD)) {
                rp_implicit_walk(b, SIZE_MAX, it->b);
            }
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                for (size_t k = 0;
                     md->kind == VELO_AST_TASK_DECL && k < md->items.count;
                     k++) {
                    if (md->items.items[k]->kind == VELO_AST_PARAM) {
                        rp_implicit_walk(b, SIZE_MAX, md->items.items[k]->b);
                    }
                }
            }
        }
    }
}

/* THE DEPTH-FIRST WALK over the explicit and the implicit edges together:
 * an edge into a declaration still on the walk's stack is a back edge. An
 * explicit one makes its call a guard point; an implicit one makes the dunder
 * it enters a guarded dunder. Removing the back edges leaves the graph
 * acyclic, so every cycle passes a check. Each declaration's explicit edges
 * come first, in source order, so a program with no implicit edge is walked
 * exactly as the explicit graph alone. Iterative, so a long call chain costs
 * no C stack here. Then every explicit call of a guarded dunder is a guard
 * point too: the dunder is checked wherever it is entered. */
static void
rp_back_edges(rp_build_t *b)
{
    size_t n = b->ndecls;
    if (n == 0) {
        return;
    }
    unsigned char *color = calloc(n, 1); /* 0 new, 1 on the stack, 2 done */
    size_t *stack = malloc(n * sizeof *stack);
    size_t *next = malloc(n * sizeof *next);
    size_t *ifirst = calloc(n + 1, sizeof *ifirst);
    size_t *ito = malloc((b->niedges + 1) * sizeof *ito);
    size_t *fill = malloc((n + 1) * sizeof *fill);
    if (color == NULL || stack == NULL || next == NULL || ifirst == NULL ||
        ito == NULL || fill == NULL) {
        b->oom = true;
        goto out;
    }
    for (size_t i = 0; i < b->niedges; i++) {
        ifirst[b->iedges[i].from + 1]++;
    }
    for (size_t u = 0; u < n; u++) {
        ifirst[u + 1] += ifirst[u];
    }
    memcpy(fill, ifirst, (n + 1) * sizeof *fill);
    for (size_t i = 0; i < b->niedges; i++) {
        ito[fill[b->iedges[i].from]++] = b->iedges[i].to;
    }
    for (size_t root = 0; root < n; root++) {
        if (color[root] != 0) {
            continue;
        }
        size_t sp = 0;
        stack[sp++] = root;
        color[root] = 1;
        next[root] = 0;
        while (sp > 0) {
            size_t u = stack[sp - 1];
            size_t nexp = b->first[u + 1] - b->first[u];
            size_t nimp = ifirst[u + 1] - ifirst[u];
            if (next[u] == nexp + nimp) {
                color[u] = 2;
                sp--;
                continue;
            }
            size_t k = next[u]++;
            const rp_edge_t *e = k < nexp ? &b->edges[b->first[u] + k] : NULL;
            size_t to = e != NULL ? e->to : ito[ifirst[u] + (k - nexp)];
            if (color[to] == 1) {
                if (e != NULL) {
                    rp_guard(b, e->call);
                } else {
                    b->dunder_guard[to] = true;
                }
            } else if (color[to] == 0 && sp < n) {
                /* a declaration is pushed once, so sp < n always holds */
                color[to] = 1;
                next[to] = 0;
                stack[sp++] = to;
            }
        }
    }
    for (size_t e = 0; e < b->nedges; e++) {
        if (b->dunder_guard[b->edges[e].to]) {
            rp_guard(b, b->edges[e].call);
        }
    }
out:
    free(color);
    free(stack);
    free(next);
    free(ifirst);
    free(ito);
    free(fill);
}

static int
rp_cmp(const void *x, const void *y)
{
    uintptr_t a = (uintptr_t)*(const velo_ast_node_t *const *)x;
    uintptr_t c = (uintptr_t)*(const velo_ast_node_t *const *)y;
    return (a > c) - (a < c);
}

velo_error_code_t
velo_lang_recursion_plan_create(const velo_ast_node_t *program,
                                velo_lang_recursion_plan_t **out)
{
    *out = NULL;
    rp_build_t b = {0};
    velo_lang_recursion_plan_t *plan = calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    b.ndecls = program != NULL ? rp_collect(&b, program) : 0;
    size_t slots = 16;
    while (slots < 2 * b.ndecls) {
        slots *= 2;
    }
    b.mask = slots - 1;
    b.decls =
        (const velo_ast_node_t **)malloc((b.ndecls + 1) * sizeof *b.decls);
    b.slot_of = calloc(slots, sizeof *b.slot_of);
    b.first = malloc((b.ndecls + 1) * sizeof *b.first);
    b.is_dunder = calloc(b.ndecls + 1, sizeof *b.is_dunder);
    b.dunder_guard = calloc(b.ndecls + 1, sizeof *b.dunder_guard);
    b.last_from = calloc(b.ndecls + 1, sizeof *b.last_from);
    if (b.decls == NULL || b.slot_of == NULL || b.first == NULL ||
        b.is_dunder == NULL || b.dunder_guard == NULL || b.last_from == NULL) {
        b.oom = true;
        goto done;
    }
    if (b.ndecls > 0) {
        (void)rp_collect(&b, program);
    }
    for (size_t i = 0; i < b.ndecls; i++) {
        size_t h = rp_hash(b.decls[i]) & b.mask;
        while (b.slot_of[h] != 0) {
            h = (h + 1) & b.mask;
        }
        b.slot_of[h] = i + 1;
    }
    for (size_t i = 0; program != NULL && i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if ((d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL) {
            continue;
        }
        for (size_t k = 0; k < d->b->items.count; k++) {
            const velo_ast_node_t *m = d->b->items.items[k];
            size_t v = rp_index(&b, m);
            /* an enum's only implicit dunder is its string form */
            if (v != SIZE_MAX && m->b != NULL && !m->derived &&
                rp_is_dunder_name(m) &&
                (d->kind == VELO_AST_STRUCT_DECL || m->text_len == 7)) {
                b.is_dunder[v] = true;
            }
        }
    }
    for (size_t u = 0; u < b.ndecls && !b.oom; u++) {
        b.first[u] = b.nedges;
        rp_walk(&b, b.decls[u]->b);
    }
    if (program != NULL) {
        rp_walk_defaults(&b, program);
    }
    b.first[b.ndecls] = b.nedges;
    if (!b.oom) {
        rp_implicit_edges(&b, program);
    }
    if (!b.oom) {
        rp_back_edges(&b);
    }
    size_t ndunders = 0;
    for (size_t i = 0; !b.oom && i < b.ndecls; i++) {
        ndunders += b.dunder_guard[i] ? 1 : 0;
    }
    if (!b.oom && ndunders > 0) {
        plan->dunders =
            (const velo_ast_node_t **)malloc(ndunders * sizeof *plan->dunders);
        if (plan->dunders == NULL) {
            b.oom = true;
        } else {
            for (size_t i = 0; i < b.ndecls; i++) {
                if (b.dunder_guard[i]) {
                    plan->dunders[plan->ndunders++] = b.decls[i];
                }
            }
            qsort((void *)plan->dunders, plan->ndunders, sizeof *plan->dunders,
                  rp_cmp);
        }
    }
done:
    free((void *)b.decls);
    free(b.slot_of);
    free(b.first);
    free(b.edges);
    free(b.is_dunder);
    free(b.dunder_guard);
    free(b.last_from);
    free(b.iedges);
    if (b.oom) {
        free((void *)b.guards);
        free((void *)plan->dunders);
        free(plan);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (b.nguards > 1) {
        /* A call may be named twice (a callback to an out-of-table target,
         * a back edge too); keep one. */
        qsort((void *)b.guards, b.nguards, sizeof *b.guards, rp_cmp);
        size_t kept = 1;
        for (size_t i = 1; i < b.nguards; i++) {
            if (b.guards[i] != b.guards[kept - 1]) {
                b.guards[kept++] = b.guards[i];
            }
        }
        b.nguards = kept;
    }
    plan->guards = b.guards;
    plan->nguards = b.nguards;
    *out = plan;
    return VELO_SUCCESS;
}

void
velo_lang_recursion_plan_destroy(velo_lang_recursion_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    free((void *)plan->guards);
    free((void *)plan->dunders);
    free(plan);
}

bool
velo_lang_recursion_plan_guards(const velo_lang_recursion_plan_t *plan,
                                const velo_ast_node_t *call)
{
    if (plan == NULL || call == NULL || plan->nguards == 0) {
        return false;
    }
    return bsearch((const void *)&call, (const void *)plan->guards,
                   plan->nguards, sizeof *plan->guards, rp_cmp) != NULL;
}

bool
velo_lang_recursion_plan_guards_dunder(const velo_lang_recursion_plan_t *plan,
                                       const velo_ast_node_t *decl)
{
    if (plan == NULL || decl == NULL || plan->ndunders == 0) {
        return false;
    }
    return bsearch((const void *)&decl, (const void *)plan->dunders,
                   plan->ndunders, sizeof *plan->dunders, rp_cmp) != NULL;
}

size_t
velo_lang_recursion_plan_count(const velo_lang_recursion_plan_t *plan)
{
    return plan != NULL ? plan->nguards : 0;
}

size_t
velo_lang_recursion_plan_dunder_count(const velo_lang_recursion_plan_t *plan)
{
    return plan != NULL ? plan->ndunders : 0;
}
