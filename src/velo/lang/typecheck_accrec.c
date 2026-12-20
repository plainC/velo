/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_accrec.c
 * @brief Checker front end: str-building recursion carries an accumulator.
 *
 * `return p + f(x)` in a task `f` returning `str` is not a tail call: the
 * concatenation runs after the call. The task's body moves into a worker that
 * takes the prefix built so far as a first parameter, and the task calls it
 * with the empty prefix:
 *
 *     task f(x: int) -> str:
 *         return f___I___acc("", x=x)
 *
 *     task f___I___acc(f___I___pre: str, x: int) -> str:
 *         <body, with:>
 *             return p + f(a)   ->  return f___I___acc(f___I___pre + p, a)
 *             return f(a)       ->  return f___I___acc(f___I___pre, a)
 *             return e          ->  return f___I___pre + e
 *
 * Every self call of the worker is then a tail call, which the tail-call
 * rewrite (typecheck_tailcall.c) turns into a loop appending to the prefix.
 *
 * Equivalence: the worker returns `pre + f(x)` for every `x`, by induction
 * over the calls, because str concatenation is associative; nothing runs in a
 * different order. The prefix `p` is evaluated before the call's arguments in
 * both forms (the prefix parameter is the first one, and a call evaluates in
 * parameter order), and a concatenation of two `str`s cannot fault. So every
 * `p` and every returned `e` must be PROVABLY a `str` before a single type is
 * known (str_valued): a struct `p` with its own `__add__` would become
 * `pre + p`, which is no str concatenation (and a type error: there is no
 * reflected add), and a mistyped `e` would be reported as a `+` instead of as
 * the return. Only `str` qualifies at all: integer `+` and `*` reassociated
 * would fault (overflow) at a different partial sum, or not at all, and a
 * List has no `+`. A suffix (`f(x) + s`) is left alone: `s` would run before
 * the call instead of after it.
 *
 * Not rewritten: a task with a self call anywhere but in one of the three
 * returns above, in a lambda, or under a `with` (Domain, file), `select` or
 * `defer` (cleanup runs after the call there, so no loop could use it), or
 * whose self calls do not bind its parameters cleanly (the checker then
 * reports them as written).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* How many initializers deep str_valued follows a local. */
#define ACC_PROOF_DEPTH 8

/* How many names one task's proof remembers a verdict for. */
#define ACC_MEMO_MAX 32

/* A name's verdict, proved once per task. */
typedef enum {
    ACC_NAME_PROVING = 0, /* under way: a cycle reads as not proved */
    ACC_NAME_STR,
    ACC_NAME_NOT_STR,
} acc_name_verdict_t;

typedef struct {
    const char *name;
    uint32_t len;
    acc_name_verdict_t verdict;
} acc_memo_t;

/* The analysis of one task's body (run on its worker clone). */
typedef struct {
    const velo_ast_node_t *prog;
    const velo_ast_node_t *task; /* the task as written (its name) */
    const velo_ast_node_t *body; /* the clone's body, for local bindings */
    velo_ast_list_t prefixed;    /* each `return p + f(...)` RETURN */
    velo_ast_list_t tails;       /* each `return f(...)` RETURN */
    velo_ast_list_t bases;       /* each other RETURN with a value */
    size_t calls;                /* every self call */
    size_t placed;               /* self calls in one of the two shapes */
    bool own_str;                /* the program declares a `str` */
    acc_memo_t memo[ACC_MEMO_MAX];
    size_t nmemo;
    bool refused;
    bool oom;
} acc_scan_t;

static bool
same_text(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, text, len) == 0;
}

static bool
is_self_call(const acc_scan_t *s, const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT &&
           !velo_ast_callee_is_pinned_builtin(n->a) &&
           same_text(n->a, s->task->text, s->task->text_len);
}

/* A plain `str` annotation (not a refinement or an alias of it). */
static bool
is_str_type(const velo_ast_node_t *t)
{
    return t != NULL && t->kind == VELO_AST_TYPE && !t->flag &&
           t->items.count == 0 && same_text(t, "str", 3);
}

/* -------------------------------------------- the str-valued proof --- */

/* How the body binds one name. */
typedef struct {
    const char *name;
    uint32_t len;
    velo_ast_list_t values; /* each value an unannotated LET or `=` binds */
    bool typed_str;         /* a LET of it annotated `str` */
    bool other;             /* bound another way: a type, a loop, a pattern */
    bool oom;
} binds_q_t;

static velo_ast_visit_t
binds_visit(const velo_ast_node_t *n, void *ctx)
{
    binds_q_t *q = ctx;
    switch (n->kind) {
    case VELO_AST_LET:
        if (same_text(n, q->name, q->len)) {
            if (n->a != NULL) {
                q->typed_str = q->typed_str || is_str_type(n->a);
                q->other = q->other || !is_str_type(n->a);
            } else if (n->b != NULL &&
                       !ast_items_append(&q->values, (void *)n->b)) {
                q->oom = true;
            }
        }
        break;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            same_text(n->a, q->name, q->len)) {
            if (n->op != VELO_TOK_ASSIGN) {
                q->other = true; /* `+=` and kin keep the binding's type */
            } else if (n->b != NULL &&
                       !ast_items_append(&q->values, (void *)n->b)) {
                q->oom = true;
            }
        }
        break;
    case VELO_AST_FOR:
        q->other = q->other || same_text(n, q->name, q->len);
        for (size_t i = 0; i < n->items.count; i++) {
            q->other =
                q->other || same_text(n->items.items[i], q->name, q->len);
        }
        break;
    case VELO_AST_PATTERN:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_WITH:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_PARAM: /* a lambda's */
        q->other = q->other || same_text(n, q->name, q->len);
        break;
    default:
        break;
    }
    return q->oom ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Collect how the body binds @p name into @p q (free q->values after). */
static void
binds_of(acc_scan_t *s, const velo_ast_node_t *name, binds_q_t *q)
{
    *q = (binds_q_t){.name = name->text, .len = name->text_len};
    (void)velo_ast_visit(s->body, binds_visit, q);
    if (q->oom) {
        s->oom = true;
    }
}

/* The task's parameter named like @p n, or NULL. */
static const velo_ast_node_t *
param_named(const acc_scan_t *s, const velo_ast_node_t *n)
{
    for (size_t i = 0; i < s->task->items.count; i++) {
        const velo_ast_node_t *p = s->task->items.items[i];
        if (same_text(p, n->text, n->text_len)) {
            return p;
        }
    }
    return NULL;
}

static bool str_valued(acc_scan_t *s, const velo_ast_node_t *e, int depth);

/* `n + e...`: a `+` chain whose left-most operand is @p n's name. */
static bool
appends_to_self(const velo_ast_node_t *v, const velo_ast_node_t *n)
{
    if (v->kind != VELO_AST_BINARY || v->op != VELO_TOK_PLUS) {
        return false;
    }
    while (v->kind == VELO_AST_BINARY && v->op == VELO_TOK_PLUS &&
           v->a != NULL) {
        v = v->a;
    }
    return v->kind == VELO_AST_IDENT && same_text(v, n->text, n->text_len);
}

/* Is the name of @p n a `str` throughout the body: a parameter annotated
 * `str` or a local annotated so, or every value it is bound to a `str` (one
 * name has one type in the flat scope, so a single non-str value fails the
 * program as written: it must keep failing as written), with no loop
 * variable, pattern or other binding form reusing the name? An append to
 * the name itself (`s = s + e`) adds nothing either way. */
static bool
ident_proved_str(acc_scan_t *s, const velo_ast_node_t *n, int depth)
{
    const velo_ast_node_t *p = param_named(s, n);
    if (p != NULL && !is_str_type(p->a)) {
        return false;
    }
    binds_q_t q;
    binds_of(s, n, &q);
    bool typed = q.typed_str || p != NULL;
    bool ok = !q.oom && !q.other;
    size_t shown = 0;
    for (size_t i = 0; ok && !q.typed_str && i < q.values.count; i++) {
        const velo_ast_node_t *v = q.values.items[i];
        if (!appends_to_self(v, n)) {
            ok = str_valued(s, v, depth - 1);
            shown++;
        }
    }
    free((void *)q.values.items);
    return ok && (typed || shown > 0);
}

/* ident_proved_str, once per name and task. */
static bool
ident_str_valued(acc_scan_t *s, const velo_ast_node_t *n, int depth)
{
    for (size_t i = 0; i < s->nmemo; i++) {
        if (same_text(n, s->memo[i].name, s->memo[i].len)) {
            return s->memo[i].verdict == ACC_NAME_STR;
        }
    }
    if (s->nmemo == ACC_MEMO_MAX) {
        return false;
    }
    size_t k = s->nmemo++;
    s->memo[k] = (acc_memo_t){
        .name = n->text, .len = n->text_len, .verdict = ACC_NAME_PROVING};
    bool ok = ident_proved_str(s, n, depth);
    s->memo[k].verdict = ok ? ACC_NAME_STR : ACC_NAME_NOT_STR;
    return ok;
}

/* Is @p n a `List[str]` parameter the body never rebinds? */
static bool
ident_str_list_param(acc_scan_t *s, const velo_ast_node_t *n)
{
    const velo_ast_node_t *p = param_named(s, n);
    const velo_ast_node_t *t = p != NULL ? p->a : NULL;
    if (t == NULL || t->kind != VELO_AST_TYPE || t->flag ||
        !same_text(t, "List", 4) || t->items.count != 1 ||
        !is_str_type(t->items.items[0])) {
        return false;
    }
    binds_q_t q;
    binds_of(s, n, &q);
    bool none = !q.oom && !q.other && !q.typed_str && q.values.count == 0;
    free((void *)q.values.items);
    return none;
}

/* Does nothing in the body or the parameters bind @p name (a local would
 * shadow the declaration a call names)? */
static bool
unbound_in_body(acc_scan_t *s, const velo_ast_node_t *name)
{
    binds_q_t q;
    binds_of(s, name, &q);
    bool none = !q.oom && !q.other && !q.typed_str && q.values.count == 0;
    free((void *)q.values.items);
    return none && param_named(s, name) == NULL;
}

static velo_ast_visit_t
mentions_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *name = ctx;
    return same_text(n, name->text, name->text_len) ? VELO_AST_VISIT_STOP
                                                    : VELO_AST_VISIT_DESCEND;
}

/* A call of the one task of that name in the caller's module, declared
 * `-> str` and not generic, which no import and no local can rename. */
static bool
call_of_str_task(acc_scan_t *s, const velo_ast_node_t *callee)
{
    const velo_ast_node_t *found = NULL;
    for (size_t i = 0; i < s->prog->items.count; i++) {
        const velo_ast_node_t *d = s->prog->items.items[i];
        if (d->kind == VELO_AST_IMPORT &&
            velo_ast_visit(d, mentions_visit, (void *)callee)) {
            return false;
        }
        /* Only the caller's module: another module's task of that name is
         * not what the call names (a builtin may be). */
        if (d->mod_id == s->task->mod_id &&
            same_text(d, callee->text, callee->text_len)) {
            if (found != NULL || d->kind != VELO_AST_TASK_DECL) {
                return false;
            }
            found = d;
        }
    }
    return found != NULL && found != s->task && is_str_type(found->a) &&
           !velo_ast_decl_is_generic(found) && unbound_in_body(s, callee);
}

/* Is @p e certainly a `str`, judged from its shape before any type is
 * known? Conservative: a false answer costs only the rewrite. */
static bool
str_valued(acc_scan_t *s, const velo_ast_node_t *e, int depth)
{
    if (e == NULL || depth <= 0 || s->oom) {
        return false;
    }
    switch (e->kind) {
    case VELO_AST_STRING:
    case VELO_AST_FSTRING:
        return true;
    case VELO_AST_BINARY:
        /* A `str` left operand makes `+` a concatenation (no reflected add):
         * anything else on its right is an error either way. */
        return e->op == VELO_TOK_PLUS && str_valued(s, e->a, depth);
    case VELO_AST_COND:
        return str_valued(s, e->b, depth) && str_valued(s, e->c, depth);
    case VELO_AST_SLICE:
        return str_valued(s, e->a, depth);
    case VELO_AST_INDEX: {
        if (e->items.count != 0) {
            return false;
        }
        /* A `List[str]` parameter's element, or a str's one-char str. */
        if (e->a != NULL && e->a->kind == VELO_AST_IDENT &&
            ident_str_list_param(s, e->a)) {
            return true;
        }
        return str_valued(s, e->a, depth);
    }
    case VELO_AST_IDENT:
        return ident_str_valued(s, e, depth);
    case VELO_AST_CALL: {
        const velo_ast_node_t *callee = e->a;
        if (callee == NULL || callee->kind != VELO_AST_IDENT) {
            return false;
        }
        if (same_text(callee, "str", 3)) {
            /* The conversion: one positional argument, the builtin `str`. */
            return !s->own_str && e->items.count == 1 &&
                   ((const velo_ast_node_t *)e->items.items[0])->kind !=
                       VELO_AST_KWARG &&
                   unbound_in_body(s, callee);
        }
        return call_of_str_task(s, callee);
    }
    default:
        return false;
    }
}

/* ------------------------------------------------------ the scan --- */

static bool
push(acc_scan_t *s, velo_ast_list_t *list, velo_ast_node_t *n)
{
    if (!ast_items_append(list, n)) {
        s->oom = true;
        return false;
    }
    return true;
}

static velo_ast_visit_t
has_self_call_visit(const velo_ast_node_t *n, void *ctx)
{
    return is_self_call(ctx, n) ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
scan_visit(velo_ast_node_t **slot, void *ctx)
{
    acc_scan_t *s = ctx;
    velo_ast_node_t *n = *slot;
    switch (n->kind) {
    /* An `@` form expands later, into anything (a return, a call). */
    case VELO_AST_META:
    case VELO_AST_META_IF:
    case VELO_AST_META_FOR:
    case VELO_AST_META_QUOTE:
        s->refused = true;
        return VELO_AST_VISIT_STOP;
    /* Cleanup, or a later run, after a self call inside. */
    case VELO_AST_DEFER:
    case VELO_AST_SELECT:
    case VELO_AST_LAMBDA:
        if (velo_ast_visit(n, has_self_call_visit, s)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_WITH:
        if (same_text(n, s->task->text, s->task->text_len) ||
            velo_ast_visit(n, has_self_call_visit, s)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_LET:
    case VELO_AST_PATTERN:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_PARAM:
    case VELO_AST_FOR:
        /* A local named like the task would capture `f(...)`. */
        if (same_text(n, s->task->text, s->task->text_len)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_ASSIGN:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            same_text(n->a, s->task->text, s->task->text_len)) {
            s->refused = true;
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_RETURN:
        if (n->a == NULL) {
            return VELO_AST_VISIT_DESCEND;
        }
        if (is_self_call(s, n->a)) {
            s->placed++;
            (void)push(s, &s->tails, n);
        } else if (n->a->kind == VELO_AST_BINARY && n->a->op == VELO_TOK_PLUS &&
                   is_self_call(s, n->a->b)) {
            s->placed++;
            (void)push(s, &s->prefixed, n);
        } else {
            (void)push(s, &s->bases, n);
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_CALL:
        if (is_self_call(s, n)) {
            s->calls++;
            if (!tc_rewrite_binds_cleanly(s->task, n)) {
                s->refused = true;
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_DESCEND;
    default:
        return VELO_AST_VISIT_DESCEND;
    }
}

/* Is every prefix and every base value provably a `str`? */
static bool
values_str_valued(acc_scan_t *s)
{
    for (size_t i = 0; i < s->prefixed.count; i++) {
        const velo_ast_node_t *ret = s->prefixed.items[i];
        if (!str_valued(s, ret->a->a, ACC_PROOF_DEPTH)) {
            return false;
        }
    }
    for (size_t i = 0; i < s->bases.count; i++) {
        const velo_ast_node_t *ret = s->bases.items[i];
        if (!str_valued(s, ret->a, ACC_PROOF_DEPTH)) {
            return false;
        }
    }
    return true;
}

static bool
task_eligible(const velo_ast_node_t *task)
{
    if (task->kind != VELO_AST_TASK_DECL || task->b == NULL ||
        task->text == NULL || task->is_generator || task->mono_clone ||
        task->flag || task->metas.count > 0 || task->body_of != NULL ||
        velo_ast_decl_is_generic(task) ||
        (task->mod_id == 0 && task->text_len == 4 &&
         memcmp(task->text, "main", 4) == 0) ||
        velo_lang_meta_is_module_task(task) || !is_str_type(task->a)) {
        return false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->kind != VELO_AST_PARAM || p->a == NULL || p->flag ||
            p->aux != VELO_AST_PARAM_NORMAL ||
            same_text(p, task->text, task->text_len)) {
            return false;
        }
    }
    return true;
}

static void
scan_free(acc_scan_t *s)
{
    free((void *)s->prefixed.items);
    free((void *)s->tails.items);
    free((void *)s->bases.items);
}

/* ---------------------------------------------------- the rewrite --- */

/* Turn self call @p call into a call of the worker with @p pre (owned) as
 * its first argument. false on OOM (@p pre freed). */
static bool
retarget(velo_ast_node_t *call, velo_ast_node_t *pre, const char *wname,
         uint32_t wlen)
{
    velo_ast_list_t items = {0};
    bool ok = pre != NULL && ast_items_append(&items, pre);
    for (size_t i = 0; ok && i < call->items.count; i++) {
        ok = ast_items_append(&items, call->items.items[i]);
    }
    if (!ok) {
        velo_ast_free(pre);
        free((void *)items.items);
        return false;
    }
    free((void *)call->items.items);
    call->items = items;
    call->a->text = wname;
    call->a->text_len = wlen;
    return true;
}

/* Rewrite the worker's returns. false on OOM. */
static bool
rewrite_worker(acc_scan_t *s, const char *wname, uint32_t wlen, const char *pre,
               uint32_t pre_len)
{
    for (size_t i = 0; i < s->bases.count; i++) {
        velo_ast_node_t *ret = s->bases.items[i];
        velo_ast_node_t *e = ret->a;
        ret->a = derive_bin(e, VELO_TOK_PLUS, derive_ident(e, pre, pre_len), e);
        if (ret->a == NULL) {
            return false;
        }
    }
    for (size_t i = 0; i < s->tails.count; i++) {
        velo_ast_node_t *call = s->tails.items[i]->a;
        if (!retarget(call, derive_ident(call, pre, pre_len), wname, wlen)) {
            return false;
        }
    }
    for (size_t i = 0; i < s->prefixed.count; i++) {
        velo_ast_node_t *ret = s->prefixed.items[i];
        velo_ast_node_t *sum = ret->a;
        velo_ast_node_t *p = sum->a;
        velo_ast_node_t *call = sum->b;
        sum->a = NULL;
        sum->b = NULL;
        velo_ast_free(sum);
        ret->a = call;
        velo_ast_node_t *acc =
            derive_bin(p, VELO_TOK_PLUS, derive_ident(p, pre, pre_len), p);
        if (acc == NULL || !retarget(call, acc, wname, wlen)) {
            return false;
        }
    }
    return true;
}

/* The task's own body after the move: `return <worker>("", <params>)`. */
static velo_ast_node_t *
wrapper_body(tc_t *tc, const velo_ast_node_t *task, const char *wname,
             uint32_t wlen)
{
    const velo_ast_node_t *at = task->b;
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, at);
    velo_ast_node_t *blk = derive_node(VELO_AST_BLOCK, at);
    velo_ast_node_t *ret = derive_node(VELO_AST_RETURN, at);
    velo_ast_node_t *empty = derive_string(tc, at, "", 0);
    bool ok = call != NULL && blk != NULL && ret != NULL && empty != NULL;
    if (ok) {
        call->a = derive_ident(at, wname, wlen);
        ok = call->a != NULL && ast_items_append(&call->items, empty);
    }
    if (ok) {
        empty = NULL;
    }
    for (size_t i = 0; ok && i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        /* By keyword: a keyword-only parameter takes no position. */
        velo_ast_node_t *v = derive_ident(at, p->text, p->text_len);
        velo_ast_node_t *k =
            p->op == VELO_TOK_SLASH ? v /* positional-only: by position */
            : v != NULL ? derive_named(VELO_AST_KWARG, at, p->text, p->text_len)
                        : NULL;
        ok = k != NULL;
        if (ok) {
            if (k != v) {
                k->a = v;
            }
            ok = ast_items_append(&call->items, k);
        }
        if (!ok) {
            velo_ast_free(k != NULL ? k : v);
        }
    }
    if (!ok) {
        velo_ast_free(empty);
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

/* Rewrite @p task when its body has the shape. On OOM, fails the check. */
static void
try_task(tc_t *tc, velo_ast_node_t *task, bool own_str)
{
    velo_ast_node_t *w = velo_ast_clone(task);
    if (w == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return;
    }
    acc_scan_t s = {
        .prog = tc->program,
        .task = task,
        .body = w->b,
        .own_str = own_str,
    };
    (void)velo_ast_visit_slots(&w->b, scan_visit, &s);
    bool take = !s.oom && !s.refused && s.prefixed.count > 0 &&
                s.calls == s.placed && values_str_valued(&s) && !s.oom;
    if (!take) {
        bool oom = s.oom;
        scan_free(&s);
        velo_ast_free(w);
        if (oom) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        }
        return;
    }
    uint32_t wlen = 0;
    uint32_t pre_len = 0;
    const char *wname =
        tc_rewrite_mint(tc, task->text, task->text_len, "acc", &wlen);
    const char *pre =
        tc_rewrite_mint(tc, task->text, task->text_len, "pre", &pre_len);
    velo_ast_node_t *prep =
        pre != NULL ? derive_named(VELO_AST_PARAM, task, pre, pre_len) : NULL;
    if (prep != NULL) {
        prep->aux = VELO_AST_PARAM_NORMAL;
        prep->a = derive_named(VELO_AST_TYPE, task, "str", 3);
    }
    velo_ast_node_t *body =
        wname != NULL ? wrapper_body(tc, task, wname, wlen) : NULL;
    bool ok = prep != NULL && prep->a != NULL && body != NULL &&
              rewrite_worker(&s, wname, wlen, pre, pre_len);
    scan_free(&s);
    if (ok) {
        /* The prefix is the FIRST parameter: evaluated before the rest. */
        velo_ast_list_t items = {0};
        ok = ast_items_append(&items, prep);
        for (size_t i = 0; ok && i < w->items.count; i++) {
            ok = ast_items_append(&items, w->items.items[i]);
        }
        if (ok) {
            free((void *)w->items.items);
            w->items = items;
            prep = NULL;
        } else {
            free((void *)items.items);
        }
    }
    if (ok) {
        w->text = wname;
        w->text_len = wlen;
        if (w->src_name == NULL) {
            w->src_name = task->src_name != NULL ? task->src_name : task->text;
            w->src_name_len =
                task->src_name != NULL ? task->src_name_len : task->text_len;
        }
        w->body_of = task;
        w->body_rewrite = VELO_AST_BODY_ACCUMULATOR;
        /* The loader's merged program frees shallowly: a node added to its
         * items rides the program's pool (typecheck_annot.c's pattern). */
        velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
        w->prog_owned = true;
        ok = velo_ast_own(prog, w);
        if (ok && !ast_items_append(&prog->items, w)) {
            /* Owned by the pool now: it frees there, not here. */
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
            return;
        }
        if (!ok) {
            w->prog_owned = false;
        }
    }
    if (!ok) {
        velo_ast_free(prep);
        velo_ast_free(body);
        velo_ast_free(w);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return;
    }
    velo_ast_free(task->b);
    task->b = body;
}

void
tc_rewrite_accumulator_recursion(tc_t *tc)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const bool own_str = tc_rewrite_program_declares(prog, "str");
    const size_t n = prog->items.count; /* the workers append past it */
    for (size_t i = 0; i < n && !tc->failed; i++) {
        velo_ast_node_t *d = prog->items.items[i];
        if (task_eligible(d)) {
            try_task(tc, d, own_str);
        }
    }
}
