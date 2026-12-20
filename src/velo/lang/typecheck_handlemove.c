/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_handlemove.c
 * @brief A task that MOVES its own Socket / File parameter into a spawned
 *        task (`spawn f(s)`) cannot be called without `spawn`.
 *
 * A handle argument of a SYNC call is BORROWED: the caller still owns it and
 * closes it. The spawn inside the callee moves the handle out of the pool the
 * caller owns it in, so the caller's next use of it fails on the VM
 * (`sock_port() failed`) while the native lowering of the call declines
 * (codegen_classify.c, VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN). The checker
 * refuses the call, so both backends reject the same programs. The same task
 * stays callable with `spawn`, where the argument is moved by design.
 *
 * ONE walk, ONE leaf test: the callee's body is searched for a spawn that
 * passes a Socket/File parameter by its bare name (positional or keyword). A
 * rename (`t = s; spawn f(t)`) needs no tracking here: a Socket/File bound to
 * a second name is refused where it is bound (the alias rule of the spawn
 * move check). A call through a FUNCTION VALUE (`f = relay; f(c)`) is judged
 * by the tasks the local name is bound to; a value of unknown origin (a
 * parameter, a field, a lambda, a reassignment from anything else) given a
 * Socket/File argument is refused, since the task it holds cannot be seen.
 * Recording check only: it reads `resolved_decl` and `rtype`, after every
 * body and clone is checked.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_ERROR_LANG_TYPE */

/* The TASK_DECL @p call reaches: a direct call's resolved declaration, or a
 * method of the receiver's recorded struct type; NULL for anything else. */
static const velo_ast_node_t *
call_target(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call->resolved_decl;
    if (d == NULL && call->a != NULL && call->a->kind == VELO_AST_ATTR &&
        call->a->aux != VELO_AST_ATTR_MODULE_MEMBER && call->a->a != NULL) {
        const velo_lang_type_t *rt = call->a->a->rtype;
        if (rt != NULL && rt->kind == VELO_LT_STRUCT && rt->sdecl != NULL) {
            d = method_lookup(rt->sdecl, call->a->text, call->a->text_len);
        }
    }
    return d != NULL && d->kind == VELO_AST_TASK_DECL ? d : NULL;
}

/* The Socket / File parameter of task @p d its body spawns bare, or NULL. */
static const velo_ast_node_t *
moved_handle_param(const velo_ast_node_t *d)
{
    if (d->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM || p->rtype == NULL ||
            (p->rtype->kind != VELO_LT_SOCKET &&
             p->rtype->kind != VELO_LT_FILE)) {
            continue;
        }
        if (velo_ast_spawns_with_bare_name(d->b, p->text, p->text_len)) {
            return p;
        }
    }
    return NULL;
}

/* The parameter of the task @p call spawns that is given a LENT field
 * (spawn_borrow, DEC-1573-1 (b)) and that its body spawns bare, or NULL;
 * @p lent is that argument. A move there would take the stream out of a
 * pool that does not own it, while its owner still holds it. */
static const velo_ast_node_t *
lent_moved_param(const velo_ast_node_t *call, const velo_ast_node_t **lent)
{
    const velo_ast_node_t *d = call->resolved_decl;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL) {
        return NULL;
    }
    velo_bind_result_t res;
    char errbuf[128];
    const velo_ast_node_t *at = call;
    if (velo_ast_bind_call(call, d, 0, VELO_AST_BIND_MAX, &res, errbuf,
                           sizeof errbuf, &at) < 0) {
        return NULL; /* the checker bound it already; nothing lent here */
    }
    int k = 0;
    for (size_t i = 0; i < d->items.count && k < res.nfixed; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM) {
            continue;
        }
        const velo_ast_node_t *arg = res.fixed[k++];
        if (arg != NULL && arg->spawn_borrow &&
            velo_ast_spawns_with_bare_name(d->b, p->text, p->text_len)) {
            *lent = arg;
            return p;
        }
    }
    return NULL;
}

/* What the bindings of one local name hold, over a task body. */
typedef struct {
    const velo_ast_node_t *moving; /* a bound task that moves a handle */
    bool bound;                    /* at least one binding to a task */
    bool unknown;                  /* a binding that is not a task name */
} fv_scan_t;

static void
fv_scan(const velo_ast_node_t *n, const char *name, uint32_t len, fv_scan_t *st)
{
    if (n == NULL || n->kind == VELO_AST_BINARY) {
        return;
    }
    const velo_ast_node_t *rhs = NULL;
    bool binds = false;
    const velo_ast_node_t *who =
        n->kind == VELO_AST_LET ? n
                                : (n->kind == VELO_AST_ASSIGN ? n->a : NULL);
    if (who != NULL &&
        (n->kind == VELO_AST_LET || who->kind == VELO_AST_IDENT) &&
        who->text_len == len && memcmp(who->text, name, len) == 0) {
        binds = true;
        rhs = n->b;
    }
    if (binds) {
        const velo_ast_node_t *d = rhs != NULL && rhs->kind == VELO_AST_IDENT
                                       ? rhs->resolved_decl
                                       : NULL;
        if (d != NULL && d->kind == VELO_AST_TASK_DECL) {
            st->bound = true;
            if (st->moving == NULL) {
                st->moving = moved_handle_param(d);
            }
        } else {
            st->unknown = true;
        }
    }
    fv_scan(n->a, name, len, st);
    fv_scan(n->b, name, len, st);
    fv_scan(n->c, name, len, st);
    for (size_t i = 0; i < n->items.count; i++) {
        fv_scan(n->items.items[i], name, len, st);
    }
}

static bool
is_handle_type(const velo_lang_type_t *t)
{
    return t != NULL && (t->kind == VELO_LT_SOCKET || t->kind == VELO_LT_FILE);
}

/* Does @p call, a call through a function value, hand it a Socket/File that
 * the value's task may move? @p body is the enclosing task declaration. */
static bool
fv_call_moves(const velo_ast_node_t *call, const velo_ast_node_t *body)
{
    bool handle_arg = false;
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        const velo_ast_node_t *val =
            arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg;
        handle_arg = handle_arg || (val != NULL && is_handle_type(val->rtype));
    }
    if (!handle_arg || call->a == NULL || call->a->rtype == NULL ||
        call->a->rtype->kind != VELO_LT_FUNC) {
        return false;
    }
    const velo_ast_node_t *f = call->a;
    if (f->kind != VELO_AST_IDENT || body == NULL) {
        return true; /* origin not visible */
    }
    for (size_t i = 0; i < body->items.count; i++) {
        const velo_ast_node_t *p = body->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM &&
            p->text_len == f->text_len &&
            memcmp(p->text, f->text, f->text_len) == 0) {
            return true;
        }
    }
    fv_scan_t st = {NULL, false, false};
    fv_scan(body->b, f->text, f->text_len, &st);
    return !st.bound || st.unknown || st.moving != NULL;
}

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *decl; /* the enclosing task or method */
} hm_ctx_t;

/* ---- a lent field's producer -----------------------------------------------
 * A Socket field lent to a spawned task must not share its stream with a
 * sibling field. The task that produced the value (or one it reaches by
 * calls) may store one Socket local into two holders (`Pair(a=s, b=s)`); the
 * construction stays legal, only the lend is refused. A holder store is a
 * Socket local given to a call whose result or receiver can hold it, to a
 * `mut` holder parameter, to a literal, to a field or element, or renamed; a
 * store in a loop counts twice. Untraced: a parameter `p`. */

#define LEND_STORE_NAMES 32
#define LEND_CALLEES_MAX 64

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *names[LEND_STORE_NAMES];
    int count[LEND_STORE_NAMES];
    int n;
    bool twice;
} store_scan_t;

static bool
socket_expr(const velo_ast_node_t *e)
{
    return e != NULL && e->rtype != NULL && e->rtype->kind == VELO_LT_SOCKET;
}

/* One Socket-typed expression @p e given to a holder. */
static void
store_note(store_scan_t *st, const velo_ast_node_t *e, bool in_loop)
{
    if (e == NULL || !socket_expr(e)) {
        return;
    }
    if (e->kind != VELO_AST_IDENT) {
        st->twice = st->twice || !handle_expr_owns(st->tc, e);
        return;
    }
    for (int i = 0; i < st->n; i++) {
        if (st->names[i]->text_len == e->text_len &&
            memcmp(st->names[i]->text, e->text, e->text_len) == 0) {
            st->count[i] += in_loop ? 2 : 1;
            st->twice = st->twice || st->count[i] >= 2;
            return;
        }
    }
    if (st->n == LEND_STORE_NAMES) {
        st->twice = true; /* too many to track: refuse */
        return;
    }
    st->names[st->n] = e;
    st->count[st->n] = in_loop ? 2 : 1;
    st->twice = st->twice || st->count[st->n] >= 2;
    st->n++;
}

#define LEND_TYPE_DEPTH 6

/* Can a value of type @p t reach a Socket? Judged by its fields and element
 * types; a generic, a sum, a protocol, a function value or a type past the
 * depth bound answers yes. */
static bool
type_reaches_socket(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > LEND_TYPE_DEPTH) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_ARRAY:
    case VELO_LT_RANGE:
        return false;
    case VELO_LT_SOCKET:
        return true;
    case VELO_LT_ERRUNION:
    case VELO_LT_OPTIONAL:
    case VELO_LT_FUTURE:
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_reaches_socket(t->elem, depth + 1);
    case VELO_LT_DICT:
        return type_reaches_socket(t->key, depth + 1) ||
               type_reaches_socket(t->elem, depth + 1);
    case VELO_LT_STRUCT: {
        const velo_ast_node_t *sd = t->sdecl;
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
            velo_ast_decl_is_generic(sd)) {
            return true;
        }
        for (size_t i = 0; i < sd->items.count; i++) {
            const velo_ast_node_t *f = sd->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD &&
                type_reaches_socket(tc_field_rtype(f), depth + 1)) {
                return true;
            }
        }
        return false;
    }
    default:
        return true;
    }
}

/* Is @p call's result, or its receiver, a holder a Socket argument could be
 * stored in? */
static bool
holder_type(const velo_lang_type_t *t)
{
    return t != NULL && type_reaches_socket(t, 0);
}

/* The Socket locals among the arguments of @p call, noted as stores. */
static void
store_call_args(store_scan_t *st, const velo_ast_node_t *call, bool in_loop)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        store_note(st,
                   arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg,
                   in_loop);
    }
}

/* Does one Socket local appear twice among the arguments of @p call? */
static bool
call_args_repeat(const velo_ast_node_t *call)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *x = call->items.items[i];
        x = x != NULL && x->kind == VELO_AST_KWARG ? x->a : x;
        for (size_t j = i + 1;
             j < call->items.count && x != NULL && socket_expr(x); j++) {
            const velo_ast_node_t *y = call->items.items[j];
            y = y != NULL && y->kind == VELO_AST_KWARG ? y->a : y;
            if (y != NULL && x->kind == VELO_AST_IDENT &&
                y->kind == VELO_AST_IDENT && x->text_len == y->text_len &&
                memcmp(x->text, y->text, x->text_len) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* Does the task @p d take a `mut` parameter that can hold a Socket (a
 * setter: it may store another argument into it)? */
static bool
has_mut_holder_param(const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM && p->flag &&
            p->rtype != NULL && p->rtype->kind != VELO_LT_SOCKET &&
            type_reaches_socket(p->rtype, 0)) {
            return true;
        }
    }
    return false;
}

static void
store_scan(const velo_ast_node_t *n, bool in_loop, store_scan_t *st)
{
    if (n == NULL || st->twice) {
        return;
    }
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *recv =
            n->a != NULL && n->a->kind == VELO_AST_ATTR &&
                    n->a->aux != VELO_AST_ATTR_MODULE_MEMBER
                ? n->a->a
                : NULL;
        if (holder_type(n->rtype) ||
            (recv != NULL && holder_type(recv->rtype))) {
            store_call_args(st, n, in_loop);
        } else if (call_target(n) != NULL &&
                   (call_args_repeat(n) ||
                    has_mut_holder_param(call_target(n)))) {
            store_call_args(st, n, in_loop);
            st->twice = st->twice || call_args_repeat(n);
        }
    } else if (n->kind == VELO_AST_LIST || n->kind == VELO_AST_TUPLE ||
               n->kind == VELO_AST_SET || n->kind == VELO_AST_DICT) {
        for (size_t i = 0; i < n->items.count; i++) {
            store_note(st, n->items.items[i], in_loop);
        }
    } else if ((n->kind == VELO_AST_ASSIGN && n->a != NULL &&
                (n->a->kind == VELO_AST_ATTR ||
                 n->a->kind == VELO_AST_INDEX)) ||
               ((n->kind == VELO_AST_LET || n->kind == VELO_AST_ASSIGN) &&
                n->b != NULL && n->b->kind == VELO_AST_IDENT)) {
        /* a store into a field or element, or a rename */
        store_note(st, n->b, in_loop);
    }
    bool loop = in_loop || n->kind == VELO_AST_FOR ||
                n->kind == VELO_AST_WHILE || n->kind == VELO_AST_COMPREHENSION;
    store_scan(n->a, loop, st);
    store_scan(n->b, loop, st);
    store_scan(n->c, loop, st);
    for (size_t i = 0; i < n->items.count; i++) {
        store_scan(n->items.items[i], loop, st);
    }
}

/* Collect the tasks @p n calls into @p seen (a cap of LEND_CALLEES_MAX; past
 * it @p over is set and the caller refuses). */
static void
callees_collect(const velo_ast_node_t *n, const velo_ast_node_t **seen,
                int *nseen, bool *over)
{
    if (n == NULL || *over) {
        return;
    }
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *d = call_target(n);
        const velo_ast_node_t *recv =
            n->a != NULL && n->a->kind == VELO_AST_ATTR &&
                    n->a->aux != VELO_AST_ATTR_MODULE_MEMBER
                ? n->a->a
                : NULL;
        /* Followed only when it can keep a Socket: its result reaches one,
         * it takes a mutable holder, or it is a method of one. */
        if (d != NULL && !type_reaches_socket(d->rtype, 0) &&
            !has_mut_holder_param(d) &&
            !(recv != NULL && type_reaches_socket(recv->rtype, 0))) {
            d = NULL;
        }
        bool known = false;
        for (int i = 0; d != NULL && i < *nseen; i++) {
            known = known || seen[i] == d;
        }
        if (d != NULL && !known) {
            if (*nseen == LEND_CALLEES_MAX) {
                *over = true;
                return;
            }
            seen[(*nseen)++] = d;
        }
    }
    callees_collect(n->a, seen, nseen, over);
    callees_collect(n->b, seen, nseen, over);
    callees_collect(n->c, seen, nseen, over);
    for (size_t i = 0; i < n->items.count; i++) {
        callees_collect(n->items.items[i], seen, nseen, over);
    }
}

typedef enum {
    LEND_PRODUCER_OK,
    LEND_PRODUCER_STORES_TWICE,
    LEND_PRODUCER_TOO_BIG
} lend_verdict_t;

/* May the task @p d, or a task it reaches by calls, store one Socket
 * local into a holder twice? */
static lend_verdict_t
task_may_store_twice(tc_t *tc, const velo_ast_node_t *d)
{
    const velo_ast_node_t *seen[LEND_CALLEES_MAX];
    int nseen = 0;
    bool over = false;
    seen[nseen++] = d;
    for (int i = 0; i < nseen && !over; i++) {
        if (seen[i]->b == NULL) {
            continue;
        }
        store_scan_t st = {.tc = tc, .n = 0, .twice = false};
        store_scan(seen[i]->b, false, &st);
        if (st.twice) {
            return LEND_PRODUCER_STORES_TWICE;
        }
        callees_collect(seen[i]->b, seen, &nseen, &over);
    }
    return over ? LEND_PRODUCER_TOO_BIG : LEND_PRODUCER_OK;
}

typedef struct {
    const velo_ast_node_t *task; /* the producing task, when refused */
    lend_verdict_t why;
} lend_producer_t;

/* Judge the producer of a binding whose value is @p rhs (`f()`, `f()!`). */
static void
lend_judge(tc_t *tc, const velo_ast_node_t *rhs, lend_producer_t *out)
{
    if (rhs != NULL && rhs->kind == VELO_AST_TRYPROP) {
        rhs = rhs->a;
    }
    const velo_ast_node_t *d =
        rhs != NULL && rhs->kind == VELO_AST_CALL ? call_target(rhs) : NULL;
    if (d == NULL || out->task != NULL) {
        return;
    }
    lend_verdict_t v = task_may_store_twice(tc, d);
    if (v != LEND_PRODUCER_OK) {
        out->task = d;
        out->why = v;
    }
}

/* Walk @p n for a binding of the local @p name (a `let`, an assignment or a
 * match capture) whose producing task may store one Socket twice. */
static void
lend_producer(tc_t *tc, const velo_ast_node_t *n, const char *name,
              uint32_t len, lend_producer_t *out)
{
    if (n == NULL || out->task != NULL) {
        return;
    }
    const velo_ast_node_t *who =
        n->kind == VELO_AST_LET ? n
                                : (n->kind == VELO_AST_ASSIGN ? n->a : NULL);
    if (who != NULL &&
        (n->kind == VELO_AST_LET || who->kind == VELO_AST_IDENT) &&
        who->text_len == len && memcmp(who->text, name, len) == 0) {
        lend_judge(tc, n->b, out);
    }
    if (n->kind == VELO_AST_MATCH) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm != NULL && arm->a != NULL &&
                arm->a->aux == VELO_AST_PAT_CAPTURE &&
                arm->a->text_len == len &&
                memcmp(arm->a->text, name, len) == 0) {
                lend_judge(tc, n->a, out);
            }
        }
    }
    const velo_ast_node_t *kids[3] = {n->a, n->b, n->c};
    for (size_t i = 0; i < 3; i++) {
        lend_producer(tc, kids[i], name, len, out);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        lend_producer(tc, n->items.items[i], name, len, out);
    }
}

/* The lent field argument of the spawn call @p call whose base was bound from
 * a task that may store one Socket twice; @p out names that task. */
static const velo_ast_node_t *
lent_from_aliasing_producer(const hm_ctx_t *cx, const velo_ast_node_t *call,
                            lend_producer_t *out)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        arg = arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg;
        if (arg == NULL || !arg->spawn_borrow || arg->kind != VELO_AST_ATTR ||
            arg->a == NULL || arg->a->kind != VELO_AST_IDENT ||
            cx->decl == NULL) {
            continue;
        }
        lend_producer(cx->tc, cx->decl->b, arg->a->text, arg->a->text_len, out);
        if (out->task != NULL) {
            return arg;
        }
    }
    return NULL;
}

/* Check every call under @p n that is NOT the call of a `spawn`. */
static void
visit(const hm_ctx_t *cx, const velo_ast_node_t *n)
{
    tc_t *tc = cx->tc;
    if (n == NULL || tc->failed) {
        return;
    }
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *d = call_target(n);
        const velo_ast_node_t *p = d != NULL ? moved_handle_param(d) : NULL;
        if (d == NULL && fv_call_moves(n, cx->decl)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                    "a call through a function value hands it a Socket/File "
                    "that the task it holds may move into a spawned task: "
                    "call the task by name, or spawn it");
            return;
        }
        if (p != NULL) {
            uint32_t nlen = 0;
            const char *nm = decl_name(d, &nlen);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                    "'%.*s' moves its %s parameter '%.*s' into a spawned "
                    "task: call it with `spawn` (a plain call leaves the "
                    "caller holding a handle given away)",
                    (int)nlen, nm,
                    p->rtype->kind == VELO_LT_SOCKET ? "Socket" : "File",
                    (int)p->text_len, p->text);
            return;
        }
    }
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        n->a->kind == VELO_AST_CALL) {
        const velo_ast_node_t *lent = NULL;
        const velo_ast_node_t *p = lent_moved_param(n->a, &lent);
        if (p != NULL) {
            uint32_t nlen = 0;
            const char *nm = decl_name(n->a->resolved_decl, &nlen);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, lent,
                    "'%.*s' moves its Socket parameter '%.*s' into a "
                    "spawned task, so it cannot borrow '%.*s.%.*s' (a "
                    "borrowed stream stays with its owner)",
                    (int)nlen, nm, (int)p->text_len, p->text,
                    (int)lent->a->text_len, lent->a->text, (int)lent->text_len,
                    lent->text);
            return;
        }
        lend_producer_t prod = {NULL, LEND_PRODUCER_OK};
        const velo_ast_node_t *alias =
            lent_from_aliasing_producer(cx, n->a, &prod);
        if (alias != NULL) {
            uint32_t nlen = 0;
            const char *nm = decl_name(prod.task, &nlen);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, alias,
                    prod.why == LEND_PRODUCER_TOO_BIG
                        ? "'%.*s.%.*s' cannot be lent to a spawned task: "
                          "'%.*s', which produced '%.*s', calls too many "
                          "tasks to check that it keeps each Socket in one "
                          "holder"
                        : "'%.*s.%.*s' cannot be lent to a spawned task: "
                          "'%.*s' (or a task it calls), which produced "
                          "'%.*s', may store one Socket into two holders, so "
                          "two fields could be one stream",
                    (int)alias->a->text_len, alias->a->text,
                    (int)alias->text_len, alias->text, (int)nlen, nm,
                    (int)alias->a->text_len, alias->a->text);
            return;
        }
        /* The spawned call itself moves its arguments by design; only its
         * argument and callee EXPRESSIONS can hold a sync call. */
        visit(cx, n->a->a);
        for (size_t i = 0; i < n->a->items.count; i++) {
            visit(cx, n->a->items.items[i]);
        }
        visit(cx, n->b);
        visit(cx, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            visit(cx, n->items.items[i]);
        }
        return;
    }
    if (n->kind == VELO_AST_BINARY && n->a != NULL &&
        n->a->kind == VELO_AST_BINARY) {
        const velo_ast_node_t **spine = NULL;
        size_t ns = 0;
        if (!velo_ast_spine_collect(n, &spine, &ns)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return;
        }
        visit(cx, spine[ns - 1]->a);
        for (size_t k = ns; k-- > 0;) {
            visit(cx, spine[k]->b);
            visit(cx, spine[k]->c);
            for (size_t i = 0; i < spine[k]->items.count; i++) {
                visit(cx, spine[k]->items.items[i]);
            }
        }
        free((void *)spine);
        return;
    }
    visit(cx, n->a);
    visit(cx, n->b);
    visit(cx, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        visit(cx, n->items.items[i]);
    }
}

void
tc_check_sync_handle_moves(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL || program == NULL) {
        return;
    }
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            hm_ctx_t cx = {tc, d};
            visit(&cx, d->b);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md != NULL && md->kind == VELO_AST_TASK_DECL) {
                    hm_ctx_t mcx = {tc, md};
                    visit(&mcx, md->b);
                }
            }
        }
    }
}
