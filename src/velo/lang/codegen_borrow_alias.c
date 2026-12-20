/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The alias analysis behind the struct borrow rules: the by-reference parts a
 * type can reach and the overlap test over them (cg_types_may_alias), and the
 * flow half of the result-alias proof (param_result_may_alias: a value a task
 * returns, fails with or yields is provably fresh, or it may share a part with
 * the caller). The borrow frame rules that ask them are codegen_borrow.c's. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_call_kind.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

#include "typecheck_internal.h" /* struct_satisfies_protocol: the checker's rule */

/* The by-reference parts a value of one type can reach: the struct decls (a
 * generic struct by its decl, every instance alike) and the container /
 * Array / Chan / File / Socket types, with `wild` set where the walk cannot
 * bound what is reachable (a function value's captures, a future, an
 * unresolved type, a depth or capacity past the bound). A protocol reaches
 * every struct of the program that satisfies it (struct_satisfies_protocol):
 * the checker admits nothing else into a protocol slot, and the dispatch
 * thunks switch over the same set. Immutable values (scalars, enums, chars,
 * str, bytes, ranges) contribute nothing: sharing one is unobservable. */
typedef struct {
    const velo_ast_node_t *decls[CG_REACH_MAX];
    size_t ndecls;
    const struct velo_lang_type *types[CG_REACH_MAX];
    size_t ntypes;
    /* The (decl, instance) pairs whose fields were walked: a generic struct
     * is walked once per distinct instance, so `Box[Acc]` after `Box[int]`
     * still reaches Acc. */
    const velo_ast_node_t *walked_decl[CG_REACH_MAX];
    const struct velo_lang_type *walked_inst[CG_REACH_MAX];
    size_t nwalked;
    bool wild;
} cg_reach_t;

static void reach_type(const cg_t *cg, cg_reach_t *r,
                       const struct velo_lang_type *t, int depth);

/* Adds struct decl @p sd to the set and walks its fields under instance
 * @p inst, once per distinct (decl, instance) pair (the cycle guard). */
static void
reach_struct(const cg_t *cg, cg_reach_t *r, const velo_ast_node_t *sd,
             const struct velo_lang_type *inst, int depth)
{
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
        r->wild = true;
        return;
    }
    bool have = false;
    for (size_t i = 0; i < r->ndecls; i++) {
        have = have || r->decls[i] == sd;
    }
    if (!have) {
        if (r->ndecls == CG_REACH_MAX) {
            r->wild = true;
            return;
        }
        r->decls[r->ndecls++] = sd;
    }
    for (size_t i = 0; i < r->nwalked; i++) {
        if (r->walked_decl[i] == sd &&
            (r->walked_inst[i] == inst ||
             (r->walked_inst[i] != NULL && inst != NULL &&
              velo_lang_type_eq(r->walked_inst[i], inst)))) {
            return;
        }
    }
    if (r->nwalked == CG_REACH_MAX) {
        r->wild = true;
        return;
    }
    r->walked_decl[r->nwalked] = sd;
    r->walked_inst[r->nwalked++] = inst;
    if (struct_is_extern_handle(sd)) {
        return; /* opaque: its identity is the foreign pointer */
    }
    for (size_t i = 0; i < sd->items.count; i++) {
        reach_type(cg, r, field_type(sd, inst, sd->items.items[i]), depth + 1);
    }
}

/* The variant structs of sum decl @p sumd, or wild when one is unfindable. */
static void
reach_sum(const cg_t *cg, cg_reach_t *r, const velo_ast_node_t *sumd, int depth)
{
    if (sumd == NULL || sumd->kind != VELO_AST_SUM_DECL) {
        r->wild = true;
        return;
    }
    for (size_t i = 0; i < sumd->items.count; i++) {
        const velo_ast_node_t *v = sumd->items.items[i];
        reach_struct(cg, r,
                     find_struct_by_name(cg, v->mod_id, v->text, v->text_len),
                     NULL, depth + 1);
    }
}

/* Protocol type @p t: every struct in the program that satisfies it
 * (struct_satisfies_protocol, the checker's rule); wild when the decl is
 * unknown or a satisfier is generic (its instance is unknown here). */
static void
reach_protocol(const cg_t *cg, cg_reach_t *r, const struct velo_lang_type *t,
               int depth)
{
    const velo_ast_node_t *pd = t->sdecl;
    if (pd == NULL || pd->kind != VELO_AST_PROTOCOL_DECL) {
        r->wild = true;
        return;
    }
    for (size_t i = 0; i < cg->prog->items.count && !r->wild; i++) {
        const velo_ast_node_t *s = cg->prog->items.items[i];
        if (s->kind == VELO_AST_STRUCT_DECL &&
            struct_satisfies_protocol(s, pd)) {
            if (struct_decl_is_generic(s)) {
                r->wild = true;
                return;
            }
            reach_struct(cg, r, s, NULL, depth + 1);
        }
    }
}

/* Adds a container-like type @p t once (velo_lang_type_eq). */
static void
reach_add_type(cg_reach_t *r, const struct velo_lang_type *t)
{
    for (size_t i = 0; i < r->ntypes; i++) {
        if (velo_lang_type_eq(r->types[i], t)) {
            return;
        }
    }
    if (r->ntypes == CG_REACH_MAX) {
        r->wild = true;
        return;
    }
    r->types[r->ntypes++] = t;
}

static void
reach_type(const cg_t *cg, cg_reach_t *r, const struct velo_lang_type *t,
           int depth)
{
    if (r->wild) {
        return;
    }
    t = tsubst_resolve(t);
    if (t == NULL || depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        r->wild = true;
        return;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_STRING:
    case VELO_LT_ENUM:
    case VELO_LT_RANGE:
    case VELO_LT_CHAR:
    case VELO_LT_BYTES:
    case VELO_LT_HANDLE:
        return;
    case VELO_LT_STRUCT:
        reach_struct(cg, r, t->sdecl,
                     t->sdecl != NULL && t->sdecl->c != NULL ? t : NULL, depth);
        return;
    case VELO_LT_SUM:
        reach_sum(cg, r, t->sdecl, depth);
        return;
    case VELO_LT_OPTIONAL: /* reaches what its payload reaches */
        reach_type(cg, r, t->elem, depth + 1);
        return;
    case VELO_LT_ERRUNION:
        reach_type(cg, r, t->elem, depth + 1);
        if (t->sdecl != NULL) {
            if (t->sdecl->kind == VELO_AST_SUM_DECL) {
                reach_sum(cg, r, t->sdecl, depth + 1);
            } else {
                reach_struct(cg, r, t->sdecl, NULL, depth + 1);
            }
        }
        return;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_DICT:
        reach_add_type(r, t);
        reach_type(cg, r, t->elem, depth + 1);
        if (t->kind == VELO_LT_DICT) {
            reach_type(cg, r, t->key, depth + 1);
        }
        return;
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; i < t->nelems; i++) {
            reach_type(cg, r, t->elems[i], depth + 1);
        }
        return;
    case VELO_LT_ARRAY:
    case VELO_LT_CHAN:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        reach_add_type(r, t);
        return;
    case VELO_LT_PROTOCOL:
        reach_protocol(cg, r, t, depth);
        return;
    case VELO_LT_FUNC:
    case VELO_LT_FUTURE:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        r->wild = true;
        return;
    }
    r->wild = true; /* unreachable under -Werror=switch */
}

/* Is anything in @p r reachable at all? */
static bool
reach_nonempty(const cg_reach_t *r)
{
    return r->wild || r->ndecls > 0 || r->ntypes > 0;
}

/* May a value of type @p a and one of type @p b share a by-reference part
 * (the same struct decl, an equal container / Array / Chan / handle type),
 * judged over every type each can reach? Answers true whenever either reach
 * cannot be bounded (a function value, a future, an unresolved type). The
 * overlap test behind param_rw_borrow_ok (H1) and copied_arg_aliases_borrow
 * (H2), docs/struct-borrow-crossing-design.md. */
bool
cg_types_may_alias(const cg_t *cg, const struct velo_lang_type *a,
                   const struct velo_lang_type *b)
{
    cg_reach_t ra = {0};
    cg_reach_t rb = {0};
    reach_type(cg, &ra, a, 0);
    reach_type(cg, &rb, b, 0);
    if ((ra.wild && reach_nonempty(&rb)) || (rb.wild && reach_nonempty(&ra))) {
        return true;
    }
    for (size_t i = 0; i < ra.ndecls; i++) {
        for (size_t k = 0; k < rb.ndecls; k++) {
            if (ra.decls[i] == rb.decls[k]) {
                return true;
            }
        }
    }
    for (size_t i = 0; i < ra.ntypes; i++) {
        for (size_t k = 0; k < rb.ntypes; k++) {
            if (velo_lang_type_eq(ra.types[i], rb.types[k])) {
                return true;
            }
        }
    }
    return false;
}

/* The FLOW half of H1 (param_result_may_alias), FAIL-CLOSED: may a value
 * @p decl returns, fails with or yields share a by-reference part with
 * anything the caller holds? It answers "no" only when every such value is
 * PROVABLY FRESH (expr_fresh); any shape it does not recognise answers
 * "may alias". */
#define CG_FRESH_MAX_DEPTH 16

typedef struct {
    const cg_t *cg;
    const velo_ast_node_t *decl;
    int depth;
} fresh_ctx_t;

static bool expr_fresh(fresh_ctx_t *c, const velo_ast_node_t *e);

/* Can a value of @p e's static type hold a by-reference part at all? An
 * immutable value (a scalar, an enum, a str) shares nothing observable; a
 * function value counts as by-ref (it may capture one). */
static bool
expr_type_holds_byref(const cg_t *cg, const velo_ast_node_t *e)
{
    cg_reach_t r = {0};
    if (e->rtype == NULL) {
        return true;
    }
    reach_type(cg, &r, e->rtype, 0);
    return reach_nonempty(&r);
}

static bool
ident_is(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == len &&
           memcmp(n->text, name, len) == 0;
}

/* Is @p e the local @p name, or a path (`name.f`, `name[i]`) rooted at it? */
static bool
path_rooted_at(const velo_ast_node_t *e, const char *name, uint32_t len)
{
    while (e != NULL && ((e->kind == VELO_AST_ATTR &&
                          e->aux != VELO_AST_ATTR_MODULE_MEMBER) ||
                         e->kind == VELO_AST_INDEX)) {
        e = e->a;
    }
    return ident_is(e, name, len);
}

/* Did the checker resolve the plain-name call @p call to a lowered builtin
 * (`str`, `format`, `append`, `len`...) rather than leave it a call through a
 * function VALUE (aux stays -1; every kind after STRUCT_CTOR in
 * ast_call_kind.h is a builtin)? A builtin may store one operand into
 * another, but never into a place it did not receive: the rule below demands
 * every by-ref operand be rooted at the local and the result hold no by-ref
 * part. */
static bool
call_is_resolved_builtin(const velo_ast_node_t *call)
{
    return call->a != NULL && call->a->kind == VELO_AST_IDENT &&
           call->aux > (int32_t)VELO_AST_CALL_STRUCT_CTOR;
}

/* A call whose result holds no by-ref part and whose by-ref receiver and
 * arguments are all rooted at @p name: @p name's occurrences in it can make
 * nothing else share @p name's value. */
static bool
call_confined_to(const cg_t *cg, const velo_ast_node_t *decl,
                 const velo_ast_node_t *call, const char *name, uint32_t len)
{
    if (call->kind != VELO_AST_CALL || expr_type_holds_byref(cg, call)) {
        return false;
    }
    /* A function VALUE may store its arguments anywhere it captured. */
    if (call->a == NULL ||
        (call->a->kind != VELO_AST_ATTR &&
         callee_async_target_decl(cg, decl->mod_id, call) == NULL &&
         !call_is_resolved_builtin(call))) {
        return false;
    }
    if (call->a != NULL && call->a->kind == VELO_AST_ATTR &&
        call->a->aux != VELO_AST_ATTR_MODULE_MEMBER &&
        expr_type_holds_byref(cg, call->a->a) &&
        !path_rooted_at(call->a->a, name, len)) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg != NULL && arg->kind == VELO_AST_KWARG) {
            arg = arg->a;
        }
        if (arg != NULL && expr_type_holds_byref(cg, arg) &&
            !path_rooted_at(arg, name, len)) {
            return false;
        }
    }
    return true;
}

typedef struct {
    fresh_ctx_t *c;
    const char *name;
    uint32_t len;
    int lets;
    bool bad;
} local_use_t;

static void local_use_walk(local_use_t *u, const velo_ast_node_t *n,
                           bool allowed);

static void
result_pos_walk(local_use_t *u, const velo_ast_node_t *e)
{
    if (e == NULL || u->bad) {
        return;
    }
    switch (e->kind) {
    case VELO_AST_IDENT:
        return;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
        for (size_t i = 0; i < e->items.count; i++) {
            result_pos_walk(u, e->items.items[i]);
        }
        result_pos_walk(u, e->a);
        result_pos_walk(u, e->b);
        return;
    case VELO_AST_COND:
        local_use_walk(u, e->a, false);
        result_pos_walk(u, e->b);
        result_pos_walk(u, e->c);
        return;
    case VELO_AST_TRYPROP:
        result_pos_walk(u, e->a);
        return;
    case VELO_AST_CALL:
        if (is_struct_ctor(u->c->cg, e)) {
            for (size_t i = 0; i < e->items.count; i++) {
                const velo_ast_node_t *arg = e->items.items[i];
                result_pos_walk(u, arg != NULL && arg->kind == VELO_AST_KWARG
                                       ? arg->a
                                       : arg);
            }
            return;
        }
        break;
    default:
        break;
    }
    local_use_walk(u, e, false);
}

/* Walks @p n, recording whether local @p u->name is used anywhere a value
 * could come to share it with something else: only its LET / plain-IDENT
 * ASSIGN bindings (whose values must be fresh), a non-by-ref read through
 * it, a store of a non-by-ref value into it, a call confined to it, and a
 * return / fail / yield (checked as a whole by the caller) are allowed. */
static void
local_use_walk(local_use_t *u, const velo_ast_node_t *n, bool allowed)
{
    if (n == NULL || u->bad) {
        return;
    }
    const cg_t *cg = u->c->cg;
    if ((n->kind == VELO_AST_PATTERN || n->kind == VELO_AST_CASE ||
         n->kind == VELO_AST_RECV_ARM || n->kind == VELO_AST_COMPREHENSION ||
         n->kind == VELO_AST_PARAM || n->kind == VELO_AST_WITH) &&
        n->text_len == u->len && memcmp(n->text, u->name, u->len) == 0) {
        u->bad = true;
        return;
    }
    switch (n->kind) {
    case VELO_AST_IDENT:
        if (!allowed && ident_is(n, u->name, u->len)) {
            u->bad = true;
        }
        return;
    case VELO_AST_LET:
        if (n->text_len == u->len && memcmp(n->text, u->name, u->len) == 0) {
            u->lets++;
            if (!expr_fresh(u->c, n->b)) {
                u->bad = true;
                return;
            }
        }
        local_use_walk(u, n->b, false);
        return;
    case VELO_AST_ASSIGN:
        if (ident_is(n->a, u->name, u->len)) {
            if (n->op != VELO_TOK_ASSIGN || !expr_fresh(u->c, n->b)) {
                u->bad = true;
                return;
            }
            local_use_walk(u, n->b, false);
            return;
        }
        if (path_rooted_at(n->a, u->name, u->len)) {
            /* a store INTO the local: only a non-by-ref value */
            if (expr_type_holds_byref(cg, n->b)) {
                u->bad = true;
                return;
            }
            const velo_ast_node_t *t = n->a;
            while (t != NULL && t->kind != VELO_AST_IDENT) {
                if (t->kind == VELO_AST_INDEX) {
                    local_use_walk(u, t->b, false);
                }
                t = t->a;
            }
            local_use_walk(u, n->b, false);
            return;
        }
        break;
    case VELO_AST_FOR:
        if (n->text_len == u->len && memcmp(n->text, u->name, u->len) == 0) {
            u->bad = true;
            return;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (ident_is(n->items.items[i], u->name, u->len)) {
                u->bad = true;
                return;
            }
        }
        break;
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
    case VELO_AST_YIELD:
        result_pos_walk(u, n->a);
        return;
    case VELO_AST_CALL:
        if (call_confined_to(cg, u->c->decl, n, u->name, u->len)) {
            if (n->a != NULL && n->a->kind == VELO_AST_ATTR) {
                local_use_walk(u, n->a->a, true);
            }
            for (size_t i = 0; i < n->items.count; i++) {
                const velo_ast_node_t *arg = n->items.items[i];
                local_use_walk(
                    u,
                    arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg,
                    true);
            }
            return;
        }
        break;
    case VELO_AST_ATTR:
    case VELO_AST_INDEX:
        if (!expr_type_holds_byref(cg, n) &&
            path_rooted_at(n, u->name, u->len)) {
            if (n->kind == VELO_AST_INDEX) {
                local_use_walk(u, n->b, false);
                local_use_walk(u, n->a, true);
            }
            return; /* a non-by-ref read through the local */
        }
        if (allowed && path_rooted_at(n, u->name, u->len)) {
            if (n->kind == VELO_AST_INDEX) {
                local_use_walk(u, n->b, false);
            }
            return;
        }
        break;
    default:
        break;
    }
    local_use_walk(u, n->a, false);
    local_use_walk(u, n->b, false);
    local_use_walk(u, n->c, false);
    for (size_t i = 0; i < n->items.count; i++) {
        local_use_walk(u, n->items.items[i], false);
    }
}

/* Is @p name a local of the body (not a parameter) bound only by LETs and
 * plain assignments of FRESH values and used only where nothing else can
 * come to share its value (local_use_walk)? */
static bool
local_is_fresh(fresh_ctx_t *c, const char *name, uint32_t len)
{
    const velo_ast_node_t *decl = c->decl;
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL && p->text_len == len &&
            memcmp(p->text, name, len) == 0) {
            return false;
        }
    }
    local_use_t u = {c, name, len, 0, false};
    local_use_walk(&u, decl->b, false);
    return !u.bad && u.lets > 0;
}

/* May @p e only evaluate to a value sharing no by-ref part with anything
 * that existed before the call? */
static bool
expr_fresh(fresh_ctx_t *c, const velo_ast_node_t *e)
{
    if (e == NULL || !expr_type_holds_byref(c->cg, e)) {
        return true;
    }
    if (c->depth >= CG_FRESH_MAX_DEPTH) {
        return false;
    }
    c->depth++;
    bool ok = false;
    switch (e->kind) {
    case VELO_AST_IDENT:
        ok = local_is_fresh(c, e->text, e->text_len);
        break;
    case VELO_AST_CALL:
        if (call_is(e, VELO_AST_CALL_BUILTIN_DEEPCOPY)) {
            ok = true; /* a fresh copy shares nothing */
            break;
        }
        if (e->a != NULL && e->a->kind == VELO_AST_IDENT &&
            callee_async_target_decl(c->cg, c->decl->mod_id, e) == NULL &&
            !is_struct_ctor(c->cg, e)) {
            break; /* a function VALUE: it may return what it captured */
        }
        ok = e->a == NULL || e->a->kind != VELO_AST_ATTR ||
             e->a->aux == VELO_AST_ATTR_MODULE_MEMBER ||
             !expr_type_holds_byref(c->cg, e->a->a);
        for (size_t i = 0; ok && i < e->items.count; i++) {
            const velo_ast_node_t *arg = e->items.items[i];
            if (arg != NULL && arg->kind == VELO_AST_KWARG) {
                arg = arg->a;
            }
            /* a constructor's fresh by-ref argument stays fresh inside it;
             * any other call's by-ref argument may come back out */
            ok = arg == NULL || (is_struct_ctor(c->cg, e)
                                     ? expr_fresh(c, arg)
                                     : !expr_type_holds_byref(c->cg, arg));
        }
        break;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
        ok = true;
        for (size_t i = 0; ok && i < e->items.count; i++) {
            ok = expr_fresh(c, e->items.items[i]);
        }
        ok = ok && expr_fresh(c, e->a) && expr_fresh(c, e->b);
        break;
    case VELO_AST_COND:
        ok = expr_fresh(c, e->a) && expr_fresh(c, e->b) && expr_fresh(c, e->c);
        break;
    case VELO_AST_TRYPROP:
        ok = expr_fresh(c, e->a);
        break;
    case VELO_AST_AWAIT:
        ok = true; /* a child's result: its arguments were copies */
        break;
    default:
        break;
    }
    c->depth--;
    return ok;
}

typedef struct {
    fresh_ctx_t *c;
    bool found;
} fresh_ret_q_t;

static velo_ast_visit_t
fresh_ret_visit(const velo_ast_node_t *n, void *ctx)
{
    fresh_ret_q_t *q = ctx;
    if ((n->kind == VELO_AST_RETURN || n->kind == VELO_AST_FAIL ||
         n->kind == VELO_AST_YIELD) &&
        !expr_fresh(q->c, n->a)) {
        q->found = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* May a value @p decl returns (or fails with, or yields) share a by-ref part
 * with anything the caller holds, its borrowed parameters included?
 * Fail-closed: "no" only when every such value is provably fresh. */
static bool
result_flow_may_alias(const cg_t *cg, const velo_ast_node_t *decl)
{
    if (decl->b == NULL) {
        return false;
    }
    fresh_ctx_t c = {cg, decl, 0};
    fresh_ret_q_t q = {&c, false};
    (void)velo_ast_visit(decl->b, fresh_ret_visit, &q);
    return q.found;
}

/* @ref param_result_may_alias (codegen_internal.h). */
bool
param_result_may_alias(const cg_t *cg, const velo_ast_node_t *decl,
                       const velo_ast_node_t *prm)
{
    /* The type-level overlap first (cheap; a result type that can share
     * nothing with the parameter settles it), then the body's flow. */
    return prm != NULL &&
           cg_types_may_alias(cg, task_ret_type(decl), prm->rtype) &&
           result_flow_may_alias(cg, decl);
}
