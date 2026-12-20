/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_slicerec.c
 * @brief Checker front end: recursion over a slice passes an offset instead.
 *
 * A task that recurses on the rest of a list or str, `f(xs[1:])`, copies that
 * rest on every call. Where the parameter is only read, the task's body moves
 * into a worker that takes the original value and an offset, and the task
 * itself calls the worker at offset 0:
 *
 *     task f(xs: List[int], acc: int) -> int:
 *         return f___I___at(xs=xs, acc=acc, xs___I___off=0)
 *
 *     task f___I___at(xs: List[int], acc: int, xs___I___off: int) -> int:
 *         <body, with:>
 *             len(xs)        ->  len(xs) - xs___I___off
 *             xs[k]          ->  xs[xs___I___off + k]
 *             f(xs[k:], a)   ->  f___I___at(xs, a,
 *                                  xs___I___off=min(xs___I___off + k, len(xs)))
 *
 * The worker's self calls are then ordinary self calls, so the tail-call
 * rewrite (typecheck_tailcall.c) turns the tail ones into a loop.
 *
 * Equivalence. Below the first call, the original reads a COPY of the
 * suffix, taken when the slice was made; the worker reads the caller's
 * VALUE itself. The two agree as long as that value does not change while
 * any read of it can still happen. An immutable parameter freezes only what
 * is reached through its own name (docs/mutability-design.md): the caller
 * may hold the same list through a `mut` binding. So every route by which
 * the caller's list could change, or be read later, is closed:
 *
 *  - the task itself: every use of the parameter is one of the reads below
 *    (`k` a non-negative int literal) or the parameter passed back to the
 *    same position of a self call, so nothing stores, returns, iterates,
 *    compares or hands on the value itself; no parameter is `mut`
 *    (task_eligible), and an immutable one cannot be mutated or passed to a
 *    `mut` parameter, through any alias;
 *  - a `mutates` function value (a closure writing through a capture of the
 *    caller's `mut` list): refused when the type of ANY parameter can reach
 *    one (directly, inside a container or function type, through struct and
 *    sum fields; a protocol when any struct or sum of the program does;
 *    `any`/`Func` or a type name the walk cannot resolve counts as reaching
 *    one: tc_ann_reaches_mutates). A callee can then hold such a value
 *    only by making it over values of its own;
 *  - another task, while this one parks: a `spawn` argument and a channel
 *    `send` copy a plain List (copy-on-write, a send snapshot), so no other
 *    task holds the caller's list mutably; a `shared List` is not rewritten;
 *  - a later read: a use inside a `lambda` is refused, so no closure keeps
 *    reading the value after the call returns.
 *
 * C behind an `@extern` is outside this argument, as it is outside the
 * freezing of any immutable value.
 *
 * A `str` is immutable everywhere, so the parameter-type rule is asked only
 * for a `List`; the lambda rule holds for both. Each allowed read keeps its
 * result and its fault: `xs[k]` faults exactly when `off + k >= len(xs)`,
 * i.e. when `k` is past the suffix, with the same message; a slice past the
 * end is empty, as `min` keeps it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"

/* One parameter's analysis over the worker's body. */
typedef struct {
    const velo_ast_node_t *task; /* the task as written (its name) */
    size_t pi;                   /* the sliced parameter's position */
    const char *name;            /* that parameter's name */
    uint32_t name_len;
    /* The slots the rewrite edits, gathered before any edit. */
    velo_ast_list_t len_slots;   /* each `len(xs)` CALL slot, cast */
    velo_ast_list_t index_nodes; /* each `xs[k]` INDEX */
    velo_ast_list_t self_calls;  /* each self CALL */
    size_t allowed;              /* IDENT uses of xs inside those shapes */
    size_t uses;                 /* every IDENT use of xs */
    size_t slices;               /* self calls passing `xs[k:]` */
    bool refused;
    bool oom;
} slice_scan_t;

static bool
same_text(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, text, len) == 0;
}

static bool
is_ident(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_IDENT && same_text(n, text, len);
}

/* A non-negative int literal: its lexeme is digits (and `_` separators). */
static bool
is_nonneg_int(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_INT || n->text_len == 0 ||
        n->text[0] < '0' || n->text[0] > '9') {
        return false;
    }
    /* At most nine digits: with the offset at most the length, the sum
     * `off + k` cannot overflow. */
    if (n->text_len > 9) {
        return false;
    }
    for (uint32_t i = 0; i < n->text_len; i++) {
        if (n->text[i] < '0' || n->text[i] > '9') {
            return false; /* a separator, a hex/octal/binary prefix */
        }
    }
    return true;
}

/* `xs[k:]`: a start that is a non-negative literal, no stop, no step. */
static bool
is_suffix_slice(const slice_scan_t *s, const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_SLICE &&
           is_ident(n->a, s->name, s->name_len) && is_nonneg_int(n->b) &&
           n->c == NULL && n->items.count == 0;
}

static bool
is_self_call(const slice_scan_t *s, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT &&
           !velo_ast_callee_is_pinned_builtin(n->a) &&
           same_text(n->a, s->task->text, s->task->text_len);
}

/* The argument slot of @p call bound to the sliced parameter, or NULL when
 * the call does not bind it plainly (then the task is refused). */
static velo_ast_node_t **
param_slot(const slice_scan_t *s, velo_ast_node_t *call)
{
    velo_ast_node_t **found = NULL;
    size_t pos = 0;
    bool seen_kw = false;
    for (size_t k = 0; k < call->items.count; k++) {
        velo_ast_node_t **slot = &call->items.items[k];
        if ((*slot)->kind == VELO_AST_UNARY && (*slot)->op == VELO_TOK_STAR) {
            return NULL; /* a `*t` spread: positions unknown until expanded */
        }
        if ((*slot)->kind == VELO_AST_KWARG) {
            seen_kw = true;
            if (same_text(*slot, s->name, s->name_len)) {
                if (found != NULL) {
                    return NULL;
                }
                found = &(*slot)->a;
            }
            continue;
        }
        if (seen_kw) {
            return NULL;
        }
        if (pos++ == s->pi) {
            found = slot;
        }
    }
    return found != NULL && *found != NULL ? found : NULL;
}

static bool
push(slice_scan_t *s, velo_ast_list_t *list, velo_ast_node_t *n)
{
    if (!ast_items_append(list, n)) {
        s->oom = true;
        return false;
    }
    return true;
}

/* A binding (or a use of a name the rewrite emits) that a name would hit. */
static bool
binds_reserved(const slice_scan_t *s, const char *text, uint32_t len)
{
    if (text == NULL) {
        return false;
    }
    return (len == s->name_len && memcmp(text, s->name, len) == 0) ||
           (len == s->task->text_len &&
            memcmp(text, s->task->text, len) == 0) ||
           (len == 3 && memcmp(text, "len", 3) == 0) ||
           (len == 3 && memcmp(text, "min", 3) == 0);
}

static velo_ast_visit_t
mentions_visit(const velo_ast_node_t *n, void *ctx)
{
    const slice_scan_t *s = ctx;
    return is_ident(n, s->name, s->name_len) ? VELO_AST_VISIT_STOP
                                             : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
scan_visit(velo_ast_node_t **slot, void *ctx)
{
    slice_scan_t *s = ctx;
    velo_ast_node_t *n = *slot;
    switch (n->kind) {
    /* An `@` form expands later, into anything. */
    case VELO_AST_META:
    case VELO_AST_META_IF:
    case VELO_AST_META_FOR:
    case VELO_AST_META_QUOTE:
        s->refused = true;
        return VELO_AST_VISIT_STOP;
    /* A closure could read the value after the call returns. */
    case VELO_AST_LAMBDA:
        if (velo_ast_visit(n, mentions_visit, s)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_LET:
    case VELO_AST_PATTERN:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_WITH:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_PARAM:
        if (binds_reserved(s, n->text, n->text_len)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_FOR:
        if (binds_reserved(s, n->text, n->text_len)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *t = n->items.items[i];
            if (t != NULL && binds_reserved(s, t->text, t->text_len)) {
                s->refused = true;
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            binds_reserved(s, n->a->text, n->a->text_len)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_IDENT:
        if (same_text(n, s->name, s->name_len)) {
            s->uses++;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_INDEX:
        if (is_ident(n->a, s->name, s->name_len) && n->items.count == 0 &&
            is_nonneg_int(n->b)) {
            s->allowed++;
            (void)push(s, &s->index_nodes, n);
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_CALL:
        if (n->a != NULL && is_ident(n->a, "len", 3) &&
            !velo_ast_callee_is_pinned_builtin(n->a) && n->items.count == 1 &&
            is_ident(n->items.items[0], s->name, s->name_len)) {
            s->allowed++;
            /* The slot, not the node: the CALL is replaced by a BINARY. */
            (void)push(s, &s->len_slots, (velo_ast_node_t *)slot);
            return VELO_AST_VISIT_DESCEND;
        }
        if (is_self_call(s, n)) {
            velo_ast_node_t **arg =
                tc_rewrite_binds_cleanly(s->task, n) ? param_slot(s, n) : NULL;
            if (arg == NULL) {
                s->refused = true;
                return VELO_AST_VISIT_STOP;
            }
            if (is_suffix_slice(s, *arg)) {
                s->allowed++;
                s->slices++;
            } else if (is_ident(*arg, s->name, s->name_len)) {
                s->allowed++;
            }
            (void)push(s, &s->self_calls, n);
        }
        return VELO_AST_VISIT_DESCEND;
    default:
        return VELO_AST_VISIT_DESCEND;
    }
}

/* Can any parameter of @p task reach a `mutates` function value? */
static bool
params_reach_mutates(const tc_t *tc, const velo_ast_node_t *task)
{
    for (size_t i = 0; i < task->items.count; i++) {
        if (tc_ann_reaches_mutates(tc, task->items.items[i]->a)) {
            return true;
        }
    }
    return false;
}

/* May @p task be rewritten at all (any parameter)? */
static bool
task_eligible(const velo_ast_node_t *task)
{
    if (task->kind != VELO_AST_TASK_DECL || task->b == NULL ||
        task->text == NULL || task->is_generator || task->mono_clone ||
        task->flag || task->metas.count > 0 ||
        /* Already a worker, unless the accumulator rewrite made it. */
        (task->body_of != NULL &&
         task->body_rewrite != VELO_AST_BODY_ACCUMULATOR) ||
        velo_ast_decl_is_generic(task) ||
        (task->mod_id == 0 && task->text_len == 4 &&
         memcmp(task->text, "main", 4) == 0) ||
        velo_lang_meta_is_module_task(task)) {
        return false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->kind != VELO_AST_PARAM || p->a == NULL || p->flag ||
            p->aux != VELO_AST_PARAM_NORMAL) {
            return false;
        }
    }
    return true;
}

/* A `List[T]` or `str` annotation: the two sliceable values the rewrite
 * reads by offset. */
static bool
sliceable_annotation(const velo_ast_node_t *t)
{
    /* Not a `shared List` (TYPE flag): other tasks change it, and the
     * checker refuses a slice of one. */
    return t != NULL && t->kind == VELO_AST_TYPE && !t->flag &&
           ((same_text(t, "List", 4) && t->items.count == 1) ||
            (same_text(t, "str", 3) && t->items.count == 0));
}

static void
scan_free(slice_scan_t *s)
{
    free((void *)s->len_slots.items);
    free((void *)s->index_nodes.items);
    free((void *)s->self_calls.items);
}

/* A builtin call `name(a, b)` (b may be NULL), its callee pinned so no local
 * can capture it. NULL on OOM (the arguments are freed). */
static velo_ast_node_t *
builtin_call(const velo_ast_node_t *at, const char *name, velo_ast_node_t *a,
             velo_ast_node_t *b)
{
    velo_ast_node_t *callee = derive_ident(at, name, (uint32_t)strlen(name));
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    if (callee == NULL || call == NULL || a == NULL ||
        !ast_items_append(&call->items, a)) {
        velo_ast_free(callee);
        velo_ast_free(call);
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    if (b != NULL && !ast_items_append(&call->items, b)) {
        velo_ast_free(call);
        velo_ast_free(b);
        return NULL;
    }
    return call;
}

/* A KWARG `name=value`. NULL on OOM (value freed). */
static velo_ast_node_t *
kwarg(const velo_ast_node_t *at, const char *name, uint32_t len,
      velo_ast_node_t *value)
{
    velo_ast_node_t *k =
        value != NULL ? derive_named(VELO_AST_KWARG, at, name, len) : NULL;
    if (k == NULL) {
        velo_ast_free(value);
        return NULL;
    }
    k->a = value;
    return k;
}

/* Rewrite worker @p w (the analysed clone) in place: every read through the
 * offset, every self call to the worker. false on OOM. */
static bool
rewrite_worker(tc_t *tc, slice_scan_t *s, const char *wname, uint32_t wlen,
               const char *off, uint32_t off_len)
{
    /* Reads first: no edit below grows a list these slots sit in. */
    for (size_t i = 0; i < s->len_slots.count; i++) {
        velo_ast_node_t **slot = (velo_ast_node_t **)s->len_slots.items[i];
        velo_ast_node_t *call = *slot;
        velo_ast_pin_builtin_callee(call->a);
        velo_ast_node_t *sub = derive_bin(call, VELO_TOK_MINUS, call,
                                          derive_ident(call, off, off_len));
        if (sub == NULL) {
            *slot = NULL; /* derive_bin freed the call */
            return false;
        }
        *slot = sub;
    }
    for (size_t i = 0; i < s->index_nodes.count; i++) {
        velo_ast_node_t *ix = s->index_nodes.items[i];
        velo_ast_node_t *k = ix->b;
        ix->b = derive_bin(k, VELO_TOK_PLUS, derive_ident(k, off, off_len), k);
        if (ix->b == NULL) {
            return false;
        }
    }
    for (size_t i = 0; i < s->self_calls.count; i++) {
        velo_ast_node_t *call = s->self_calls.items[i];
        velo_ast_node_t **arg = param_slot(s, call);
        velo_ast_node_t *offv = NULL;
        if (is_suffix_slice(s, *arg)) {
            /* `xs[k:]` -> `xs`, `off=min(off + k, len(xs))`. */
            velo_ast_node_t *sl = *arg;
            velo_ast_node_t *k = sl->b;
            sl->b = NULL;
            velo_ast_node_t *base = sl->a;
            sl->a = NULL;
            *arg = base;
            velo_ast_free(sl);
            offv = builtin_call(
                k, "min",
                derive_bin(k, VELO_TOK_PLUS, derive_ident(k, off, off_len), k),
                builtin_call(k, "len", derive_ident(k, s->name, s->name_len),
                             NULL));
        } else if (is_ident(*arg, s->name, s->name_len)) {
            offv = derive_ident(*arg, off, off_len);
        } else {
            offv = derive_int(tc, *arg, 0);
        }
        velo_ast_node_t *kw = kwarg(call, off, off_len, offv);
        if (kw == NULL || !ast_items_append(&call->items, kw)) {
            velo_ast_free(kw);
            return false;
        }
        call->a->text = wname;
        call->a->text_len = wlen;
    }
    return true;
}

/* The task's own body after the move: `return <worker>(<params>, off=0)`. */
static velo_ast_node_t *
wrapper_body(tc_t *tc, const velo_ast_node_t *task, const char *wname,
             uint32_t wlen, const char *off, uint32_t off_len)
{
    const velo_ast_node_t *at = task->b;
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    velo_ast_node_t *blk = derive_node(VELO_AST_BLOCK, at);
    velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, at);
    bool ok = call != NULL && blk != NULL && ret != NULL;
    if (ok) {
        call->a = derive_ident(at, wname, wlen);
        ok = call->a != NULL;
    }
    for (size_t i = 0; ok && i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        /* By keyword: a keyword-only parameter takes no position; a
         * positional-only one takes nothing else. */
        velo_ast_node_t *id =
            p->op == VELO_TOK_SLASH
                ? derive_ident(at, p->text, p->text_len)
                : kwarg(at, p->text, p->text_len,
                        derive_ident(at, p->text, p->text_len));
        ok = id != NULL && ast_items_append(&call->items, id);
        if (!ok) {
            velo_ast_free(id);
        }
    }
    velo_ast_node_t *kw =
        ok ? kwarg(at, off, off_len, derive_int(tc, at, 0)) : NULL;
    ok = ok && kw != NULL && ast_items_append(&call->items, kw);
    if (!ok) {
        velo_ast_free(kw);
        velo_ast_free(call);
        velo_ast_free(blk);
        velo_ast_free(ret);
        return NULL;
    }
    ret->a = call;
    if (!ast_items_append(&blk->items, ret)) {
        velo_ast_free(ret);
        velo_ast_free(blk);
        return NULL;
    }
    return blk;
}

/* Try parameter @p pi of @p task: true when the task was rewritten. On OOM,
 * fails the check. */
static bool
try_param(tc_t *tc, velo_ast_node_t *task, size_t pi)
{
    const velo_ast_node_t *p = task->items.items[pi];
    velo_ast_node_t *w = velo_ast_clone(task);
    if (w == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return false;
    }
    slice_scan_t s = {
        .task = task,
        .pi = pi,
        .name = p->text,
        .name_len = p->text_len,
    };
    for (size_t i = 0; i < task->items.count && !s.refused; i++) {
        const velo_ast_node_t *q = task->items.items[i];
        s.refused = i != pi && binds_reserved(&s, q->text, q->text_len);
    }
    if (!s.refused) {
        (void)velo_ast_visit_slots(&w->b, scan_visit, &s);
    }
    if (s.oom || s.refused || s.slices == 0 || s.uses != s.allowed) {
        bool oom = s.oom;
        scan_free(&s);
        velo_ast_free(w);
        if (oom) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        }
        return false;
    }
    uint32_t wlen = 0;
    uint32_t off_len = 0;
    const char *wname =
        tc_rewrite_mint(tc, task->text, task->text_len, "at", &wlen);
    const char *off =
        tc_rewrite_mint(tc, p->text, p->text_len, "off", &off_len);
    velo_ast_node_t *offp =
        off != NULL ? derive_named(VELO_AST_PARAM, task, off, off_len) : NULL;
    velo_ast_node_t *offt =
        offp != NULL ? derive_named(VELO_AST_TYPE, task, "int", 3) : NULL;
    velo_ast_node_t *body =
        offt != NULL ? wrapper_body(tc, task, wname, wlen, off, off_len) : NULL;
    bool ok = wname != NULL && body != NULL &&
              rewrite_worker(tc, &s, wname, wlen, off, off_len);
    scan_free(&s);
    if (ok) {
        offp->aux = VELO_AST_PARAM_NORMAL;
        /* A default, so it may follow one; every call passes it by name. */
        offp->b = derive_int(tc, task, 0);
        ok = offp->b != NULL;
    }
    if (ok) {
        offp->a = offt;
        offt = NULL;
        ok = ast_items_append(&w->items, offp);
    }
    if (ok) {
        offp = NULL;
        w->text = wname;
        w->text_len = wlen;
        if (w->src_name == NULL) {
            w->src_name = task->src_name != NULL ? task->src_name : task->text;
            w->src_name_len =
                task->src_name != NULL ? task->src_name_len : task->text_len;
        }
        w->body_of = task;
        w->body_rewrite = VELO_AST_BODY_SLICE_OFFSET;
        /* The loader's merged program frees shallowly: a node added to its
         * items rides the program's pool (typecheck_annot.c's pattern). */
        velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
        w->prog_owned = true;
        ok = velo_ast_own(prog, w);
        if (ok && !ast_items_append(&prog->items, w)) {
            /* Owned by the pool now: it frees there, not here. */
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
            return false;
        }
        if (!ok) {
            w->prog_owned = false;
        }
    }
    if (!ok) {
        velo_ast_free(offt);
        velo_ast_free(offp);
        velo_ast_free(body);
        velo_ast_free(w);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return false;
    }
    velo_ast_free(task->b);
    task->b = body;
    return true;
}

void
tc_rewrite_slice_recursion(tc_t *tc)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    /* Every `len(xs)` is read as the builtin. */
    if (tc_rewrite_program_declares(prog, "len")) {
        return;
    }
    const size_t n = prog->items.count; /* the workers append past it */
    for (size_t i = 0; i < n && !tc->failed; i++) {
        velo_ast_node_t *d = prog->items.items[i];
        if (!task_eligible(d)) {
            continue;
        }
        for (size_t pi = 0; pi < d->items.count && !tc->failed; pi++) {
            const velo_ast_node_t *t = d->items.items[pi]->a;
            /* The parameter-type rule: a `str` cannot change, a List can. */
            if (sliceable_annotation(t) &&
                (same_text(t, "str", 3) || !params_reach_mutates(tc, d)) &&
                try_param(tc, d, pi)) {
                break;
            }
        }
    }
}
