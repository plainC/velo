/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_tailcall.c
 * @brief Checker front end: a task's self tail calls become a loop.
 *
 * `return f(a, b)` inside task `f` is rewritten, before any declaration is
 * checked, into a simultaneous rebind of the parameters and a `continue` of a
 * `while True` loop wrapped around the body:
 *
 *     while True as f___I___tail:
 *         <body, each tail call replaced by:>
 *             n___I___t0: int = a     # every argument, in source order,
 *             acc___I___t0: int = b   # then each default, by parameter
 *             n = n___I___t0          # then every parameter
 *             acc = acc___I___t0
 *             continue f___I___tail
 *         break f___I___tail          # only when the body can fall through
 *
 * Both backends see an ordinary loop, so the exit, fault and escape plans need
 * no new kind, and the loop is a rewind candidate like any other. The rewrite
 * is a pure front-end desugar in the sense of the parallel-for one
 * (docs/lang/README.md, "Self tail calls run as a loop"): it runs only where it
 * is provably equivalent, and every synthesized statement carries the
 * `return`'s position (the fault position rule names a statement's start),
 * the `continue` the call's.
 *
 * A `str` or `bytes` parameter lives in a local, `<param>___I___cur`
 * (mangle.h's VELO_MANGLE_TAIL_LOCAL), bound
 * before the loop: a loop pass may carry a local across its rewind, never a
 * parameter. An argument that only appends to it (`acc + x`, read by no
 * later argument) is assigned in place, `acc = acc + x`, the accumulator
 * shape the loop builds in its long-lived region instead of copying per
 * pass.
 *
 * A call is a TAIL call only where nothing runs after it in this task: a
 * `return` whose value is the bare call, reached through if/elif/else, match
 * arms and the bodies of ordinary (not `coop`, not `parallel`) loops. A
 * `with` (Domain, file, transaction), `select` or a naked block statement is
 * never entered: its cleanup runs after the call. A task with a `defer` or
 * `errdefer` anywhere is left alone (the loop would run a deferred body once
 * per iteration, in the wrong order), as is one with a lambda (a capture of a
 * parameter would see the rebound value) or an `@` form (it expands later,
 * into anything).
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* the joint the minted names are built on */
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* macro_charge_copy */

/* The arity a tail call may bind; a task with more parameters is left
 * alone. */
#define TAIL_MAX_PARAMS 32

/* One task's rewrite in progress. */
typedef struct {
    tc_t *tc;
    velo_ast_node_t *task;
    size_t nparams;
    const char *label; /* the minted loop label, owned by the program */
    uint32_t label_len;
    unsigned sites; /* tail calls rewritten so far */
    bool oom;
} tail_t;

static bool
same_text(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n->text != NULL && n->text_len == len &&
           memcmp(n->text, text, len) == 0;
}

/* Is @p name the task's own name or one of its parameters'? */
static bool
names_task_or_param(const velo_ast_node_t *task, const char *name, uint32_t len)
{
    if (name == NULL) {
        return false;
    }
    if (task->text_len == len && memcmp(task->text, name, len) == 0) {
        return true;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        if (same_text(task->items.items[i], name, len)) {
            return true;
        }
    }
    return false;
}

/* Refuse the whole task: a defer/errdefer, a lambda, a yield, an `@` form, or
 * a binding that shadows the task's name or a parameter (then `f(...)` or a
 * rebound `n = ...` would name something else in that scope). */
static velo_ast_visit_t
refuse_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *task = ctx;
    switch (n->kind) {
    case VELO_AST_DEFER:
    case VELO_AST_LAMBDA:
    case VELO_AST_YIELD:
    /* An `@` form expands later, in the body check: what it becomes (a
     * defer, a lambda, a return) is not visible here. */
    case VELO_AST_META:
    case VELO_AST_META_IF:
    case VELO_AST_META_FOR:
    case VELO_AST_META_QUOTE:
        return VELO_AST_VISIT_STOP;
    case VELO_AST_LET:
    case VELO_AST_PATTERN:
    case VELO_AST_CASE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_WITH:
    case VELO_AST_COMPREHENSION:
        return names_task_or_param(task, n->text, n->text_len)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_DESCEND;
    case VELO_AST_FOR:
        if (names_task_or_param(task, n->text, n->text_len)) {
            return VELO_AST_VISIT_STOP;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *t = n->items.items[i];
            if (t != NULL && names_task_or_param(task, t->text, t->text_len)) {
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_DESCEND;
    case VELO_AST_ASSIGN:
        /* `f = ...` binds a local named like the task. */
        return n->a != NULL && n->a->kind == VELO_AST_IDENT &&
                       same_text(n->a, task->text, task->text_len)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_DESCEND;
    default:
        return VELO_AST_VISIT_DESCEND;
    }
}

/* May @p task's self tail calls be rewritten at all? */
static bool
task_rewritable(const velo_ast_node_t *task)
{
    if (task->kind != VELO_AST_TASK_DECL || task->b == NULL ||
        task->text == NULL || task->is_generator || task->mono_clone ||
        task->flag || velo_ast_decl_is_generic(task) ||
        task->items.count > TAIL_MAX_PARAMS) {
        return false;
    }
    /* An entry may not call itself: the checker refuses the call as
     * written. */
    if ((task->mod_id == 0 && task->text_len == 4 &&
         memcmp(task->text, "main", 4) == 0) ||
        velo_lang_meta_is_module_task(task)) {
        return false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        /* A `mut` parameter hands its argument's object over to be mutated,
         * a varargs one packs its arguments: neither is a plain rebind. */
        if (p->kind != VELO_AST_PARAM || p->a == NULL || p->flag ||
            p->aux != VELO_AST_PARAM_NORMAL ||
            same_text(p, task->text, task->text_len)) {
            return false;
        }
    }
    return !velo_ast_visit(task->b, refuse_visit, (void *)task);
}

static velo_ast_visit_t
names_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_IDENT ? VELO_AST_VISIT_STOP
                                     : VELO_AST_VISIT_DESCEND;
}

/* Parameter @p j's argument: the written one, else its default. */
static const velo_ast_node_t *
param_arg(const tail_t *t, velo_ast_node_t **by_param[], size_t j)
{
    return by_param[j] != NULL ? *by_param[j] : t->task->items.items[j]->b;
}

/* Bind the arguments of @p call to the task's parameters: @p by_param[j] is
 * the expression slot for parameter j, NULL where the call omits it (its
 * default then applies), and @p order lists the parameters in the order
 * their arguments evaluate: the written ones as written, then the omitted
 * ones by parameter (velo_ast_bind_eval_order's rule), or plain parameter
 * order where that cannot show. false when the call
 * does not bind cleanly (the checker reports it on the call left as
 * written). */
static bool
bind_args(const tail_t *t, velo_ast_node_t *call, velo_ast_node_t ***by_param,
          size_t *order)
{
    size_t nwritten = 0;
    size_t pos = 0;
    bool seen_kw = false;
    for (size_t k = 0; k < call->items.count; k++) {
        velo_ast_node_t **slot = &call->items.items[k];
        size_t j = t->nparams;
        if ((*slot)->kind == VELO_AST_UNARY && (*slot)->op == VELO_TOK_STAR) {
            return false; /* a `*t` spread binds after the checker expands it */
        }
        if ((*slot)->kind == VELO_AST_KWARG) {
            seen_kw = true;
            for (size_t i = 0; i < t->nparams; i++) {
                if (same_text(t->task->items.items[i], (*slot)->text,
                              (*slot)->text_len)) {
                    if (t->task->items.items[i]->op == VELO_TOK_SLASH) {
                        return false; /* positional-only: the binder refuses */
                    }
                    j = i;
                    break;
                }
            }
            slot = &(*slot)->a;
        } else if (!seen_kw && pos < t->nparams &&
                   t->task->items.items[pos]->op != VELO_TOK_STAR) {
            j = pos++;
        }
        if (j == t->nparams || by_param[j] != NULL || *slot == NULL) {
            return false;
        }
        by_param[j] = slot;
        order[nwritten++] = j;
    }
    for (size_t j = 0; j < t->nparams; j++) {
        if (by_param[j] == NULL) {
            order[nwritten++] = j;
        }
    }
    /* Parameter order where no program could tell the difference. */
    bool reorder = false;
    for (size_t a = 0; a < t->nparams && !reorder; a++) {
        for (size_t b = a + 1; b < t->nparams && !reorder; b++) {
            reorder =
                order[b] < order[a] &&
                !velo_ast_arg_is_inert(param_arg(t, by_param, order[a])) &&
                !velo_ast_arg_is_inert(param_arg(t, by_param, order[b]));
        }
    }
    for (size_t j = 0; !reorder && j < t->nparams; j++) {
        order[j] = j;
    }
    for (size_t j = 0; j < t->nparams; j++) {
        const velo_ast_node_t *dflt = t->task->items.items[j]->b;
        /* An omitted default resolves in the declaration's scope; cloned
         * into this body, a name in it could bind a local instead. */
        if (by_param[j] == NULL &&
            (dflt == NULL || velo_ast_visit(dflt, names_visit, NULL))) {
            return false;
        }
    }
    return true;
}

/* Is @p s `return <self call>`? */
static bool
is_self_tail_return(const tail_t *t, const velo_ast_node_t *s)
{
    if (s->kind != VELO_AST_RETURN || s->a == NULL ||
        s->a->kind != VELO_AST_CALL) {
        return false;
    }
    const velo_ast_node_t *callee = s->a->a;
    return callee != NULL && callee->kind == VELO_AST_IDENT &&
           !velo_ast_callee_is_pinned_builtin(callee) &&
           same_text(callee, t->task->text, t->task->text_len);
}

/* Append @p stmt to @p list (ownership taken either way). */
static bool
push_stmt(tail_t *t, velo_ast_list_t *list, velo_ast_node_t *stmt)
{
    if (stmt == NULL || !ast_items_append(list, stmt)) {
        velo_ast_free(stmt);
        t->oom = true;
        return false;
    }
    return true;
}

/* A `str` or `bytes` parameter, the two kinds a loop pass may carry across
 * its rewind (escape_carry.c) when the binding is a local. */
static bool
carried_kind_param(const velo_ast_node_t *p)
{
    const velo_ast_node_t *t = p->a;
    return t != NULL && t->kind == VELO_AST_TYPE && !t->flag &&
           t->items.count == 0 &&
           (same_text(t, "str", 3) || same_text(t, "bytes", 5));
}

/* `p + e...`: a `+` chain whose left-most operand is the parameter @p p
 * itself (escape_carry.c's self-append shape). */
static bool
appends_to(const velo_ast_node_t *e, const velo_ast_node_t *p)
{
    if (e == NULL || e->kind != VELO_AST_BINARY || e->op != VELO_TOK_PLUS) {
        return false;
    }
    while (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_PLUS &&
           e->a != NULL) {
        e = e->a;
    }
    return e->kind == VELO_AST_IDENT && same_text(e, p->text, p->text_len);
}

static velo_ast_visit_t
reads_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *p = ctx;
    return n->kind == VELO_AST_IDENT && same_text(n, p->text, p->text_len)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

/* May the parameter at evaluation step @p at of @p order take its argument
 * as `p = p + e` in place, with no temp? Its argument appends to it, it is
 * one the loop keeps in a local, and no argument evaluated after it reads it
 * (the earlier ones are already in their temps). The append is then the
 * shape the loop keeps in its long-lived region instead of copying it every
 * pass. */
static bool
appends_in_place(const tail_t *t, velo_ast_node_t **by_param[],
                 const size_t *order, size_t at)
{
    size_t j = order[at];
    const velo_ast_node_t *p = t->task->items.items[j];
    if (by_param[j] == NULL || !carried_kind_param(p) ||
        !appends_to(*by_param[j], p)) {
        return false;
    }
    for (size_t s = at + 1; s < t->nparams; s++) {
        size_t k = order[s];
        if (by_param[k] != NULL &&
            velo_ast_visit(*by_param[k], reads_visit, (void *)p)) {
            return false;
        }
    }
    return true;
}

/* The statements replacing the tail call `return <call>` @p ret, each at
 * @p ret's position: one temp per parameter
 * (in evaluation order, an omitted one as its name-free default), every
 * parameter assigned from its temp, and the `continue`. The argument
 * expressions MOVE out of the call into the temps. false when the call does not
 * bind (left as written) or on OOM (t->oom). */
static bool
lower_tail_call(tail_t *t, const velo_ast_node_t *ret, velo_ast_list_t *out)
{
    velo_ast_node_t *call = ret->a;
    velo_ast_node_t **by_param[TAIL_MAX_PARAMS] = {0};
    size_t order[TAIL_MAX_PARAMS] = {0};
    if (!bind_args(t, call, by_param, order)) {
        return false;
    }
    if (t->label == NULL) {
        t->label = tc_rewrite_mint(t->tc, t->task->text, t->task->text_len,
                                   "tail", &t->label_len);
        if (t->label == NULL) {
            t->oom = true;
            return false;
        }
    }
    char suffix[32];
    snprintf(suffix, sizeof suffix, "t%u", t->sites);
    const char *tmp[TAIL_MAX_PARAMS] = {0};
    uint32_t tmp_len[TAIL_MAX_PARAMS] = {0};
    for (size_t j = 0; j < t->nparams; j++) {
        const velo_ast_node_t *p = t->task->items.items[j];
        tmp[j] =
            tc_rewrite_mint(t->tc, p->text, p->text_len, suffix, &tmp_len[j]);
        if (tmp[j] == NULL) {
            t->oom = true;
            return false;
        }
    }
    /* Every argument in the order a call evaluates them: as written, then
     * each omitted one as its default. */
    bool in_place[TAIL_MAX_PARAMS] = {false};
    for (size_t at = 0; at < t->nparams; at++) {
        size_t j = order[at];
        const velo_ast_node_t *p = t->task->items.items[j];
        velo_ast_node_t *init = NULL;
        if (appends_in_place(t, by_param, order, at)) {
            in_place[j] = true;
            init = *by_param[j];
            *by_param[j] = NULL;
            velo_ast_node_t *app = derive_assign(
                ret, derive_ident(ret, p->text, p->text_len), init);
            if (app != NULL) {
                velo_ast_stamp_str_append(app); /* as the parser would */
            }
            if (!push_stmt(t, out, app)) {
                return false;
            }
            continue;
        }
        if (by_param[j] != NULL) {
            init = *by_param[j];
            *by_param[j] = NULL;
        } else {
            if (!macro_charge_copy(
                    t->tc, ret, p->b,
                    "default arguments copied into tail calls")) {
                return false;
            }
            init = velo_ast_clone(p->b);
        }
        velo_ast_node_t *let = derive_let(ret, tmp[j], tmp_len[j],
                                          velo_ast_clone(p->a), init, false);
        if (let != NULL) {
            let->tail_arg = true;
        }
        if (!push_stmt(t, out, let)) {
            return false;
        }
    }
    for (size_t j = 0; j < t->nparams; j++) {
        const velo_ast_node_t *p = t->task->items.items[j];
        if (in_place[j]) {
            continue;
        }
        if (!push_stmt(t, out,
                       derive_assign(ret,
                                     derive_ident(ret, p->text, p->text_len),
                                     derive_ident(ret, tmp[j], tmp_len[j])))) {
            return false;
        }
    }
    /* The `continue` stands for the call: it carries the call's position,
     * which `--facts` and `--uses` report. It cannot fault. */
    velo_ast_node_t *cont = derive_node(VELO_AST_CONTINUE, call);
    if (cont != NULL) {
        cont->text = t->label;
        cont->text_len = t->label_len;
    }
    return push_stmt(t, out, cont);
}

static bool rewrite_block(tail_t *t, velo_ast_node_t *blk);

/* Descend into the tail-position blocks of statement @p s. */
static bool
rewrite_children(tail_t *t, velo_ast_node_t *s)
{
    switch (s->kind) {
    case VELO_AST_IF:
        if (!rewrite_block(t, s->b)) {
            return false;
        }
        if (s->c == NULL) {
            return true;
        }
        return s->c->kind == VELO_AST_IF ? rewrite_children(t, s->c)
                                         : rewrite_block(t, s->c);
    case VELO_AST_MATCH:
        for (size_t i = 0; i < s->items.count; i++) {
            if (!rewrite_block(t, s->items.items[i]->c)) {
                return false;
            }
        }
        return true;
    case VELO_AST_WHILE:
        return s->flag || s->is_parallel || rewrite_block(t, s->b);
    case VELO_AST_FOR:
        return s->flag || s->is_parallel || rewrite_block(t, s->c);
    default:
        /* Every other statement either holds no block, or holds one whose
         * cleanup runs after a call inside it (with, select, a naked
         * block). */
        return true;
    }
}

/* Rewrite the tail calls of @p blk in place. false on OOM only. */
static bool
rewrite_block(tail_t *t, velo_ast_node_t *blk)
{
    if (blk == NULL || blk->kind != VELO_AST_BLOCK) {
        return true;
    }
    for (size_t i = 0; i < blk->items.count; i++) {
        velo_ast_node_t *s = blk->items.items[i];
        if (!is_self_tail_return(t, s)) {
            if (!rewrite_children(t, s)) {
                return false;
            }
            continue;
        }
        velo_ast_list_t repl = {0};
        if (!lower_tail_call(t, s, &repl)) {
            for (size_t k = 0; k < repl.count; k++) {
                velo_ast_free(repl.items[k]);
            }
            free((void *)repl.items);
            if (t->oom) {
                return false;
            }
            continue; /* does not bind: the checker reports it as written */
        }
        /* Splice: items[i] becomes the replacement run. */
        size_t n = blk->items.count - 1 + repl.count;
        velo_ast_list_t merged = {0};
        bool ok = true;
        for (size_t k = 0; k < blk->items.count && ok; k++) {
            if (k != i) {
                ok = ast_items_append(&merged, blk->items.items[k]);
                continue;
            }
            for (size_t r = 0; r < repl.count && ok; r++) {
                ok = ast_items_append(&merged, repl.items[r]);
            }
        }
        if (!ok || merged.count != n) {
            free((void *)merged.items);
            for (size_t k = 0; k < repl.count; k++) {
                velo_ast_free(repl.items[k]);
            }
            free((void *)repl.items);
            t->oom = true;
            return false;
        }
        free((void *)blk->items.items);
        blk->items = merged;
        free((void *)repl.items);
        velo_ast_free(s); /* the RETURN and its emptied call */
        i += repl.count - 1;
        t->sites++;
    }
    return true;
}

typedef struct {
    const char *from;
    uint32_t from_len;
    const char *to;
    uint32_t to_len;
} rename_t;

/* Every read and write of the parameter names the local instead. A type
 * annotation holds no value. */
static velo_ast_visit_t
rename_visit(velo_ast_node_t **slot, void *ctx)
{
    const rename_t *r = ctx;
    velo_ast_node_t *n = *slot;
    if (n->kind == VELO_AST_TYPE || n->kind == VELO_AST_FUNC_TYPE ||
        n->kind == VELO_AST_OPTIONAL_TYPE) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_IDENT && same_text(n, r->from, r->from_len)) {
        n->text = r->to;
        n->text_len = r->to_len;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Each `str` / `bytes` parameter the loop rebinds lives in a local,
 * `<param>___I___cur`, bound before the loop (appended to @p outer) and read
 * and rebound in its place in @p body: the loop can carry a local across its
 * rewind, never a parameter, so a str built up over the passes would
 * otherwise keep every pass. false on OOM. */
static bool
locals_for_carried_params(tail_t *t, velo_ast_node_t *body,
                          velo_ast_node_t *outer)
{
    for (size_t j = 0; j < t->nparams; j++) {
        const velo_ast_node_t *p = t->task->items.items[j];
        if (!carried_kind_param(p)) {
            continue;
        }
        rename_t r = {.from = p->text, .from_len = p->text_len};
        r.to = tc_rewrite_mint(t->tc, p->text, p->text_len,
                               VELO_MANGLE_TAIL_LOCAL_SUFFIX, &r.to_len);
        if (r.to == NULL) {
            return false;
        }
        (void)velo_ast_visit_slots(&body, rename_visit, &r);
        velo_ast_node_t *let =
            derive_let(t->task, r.to, r.to_len, velo_ast_clone(p->a),
                       derive_ident(t->task, p->text, p->text_len), true);
        if (let != NULL) {
            /* The copy is the compiler's, not a line the source shows: with
             * no position a debugger step never stops on it. */
            let->line = 0;
            let->col = 0;
        }
        if (!derive_stmt(outer, let)) {
            return false;
        }
    }
    return true;
}

/* Rewrite one task. false on OOM only (reported). */
static bool
rewrite_task(tc_t *tc, velo_ast_node_t *task)
{
    tail_t t = {
        .tc = tc,
        .task = task,
        .nparams = task->items.count,
    };
    velo_ast_node_t *body = task->b;
    /* Decided on the body as written: a rewritten tail call's path ends in a
     * `continue`, which does not read as a return. */
    const bool falls_through = !tc_block_terminates(tc, task, body);
    if (!rewrite_block(&t, body)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return false;
    }
    if (t.sites == 0) {
        return true;
    }
    if (falls_through) {
        velo_ast_node_t *brk = derive_node(VELO_AST_BREAK, body);
        if (brk != NULL) {
            brk->text = t.label;
            brk->text_len = t.label_len;
        }
        if (!derive_stmt(body, brk)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
            return false;
        }
    }
    velo_ast_node_t *cond = derive_node(VELO_AST_BOOL, body);
    velo_ast_node_t *loop = derive_node(VELO_AST_WHILE, body);
    velo_ast_node_t *outer = derive_node(VELO_AST_BLOCK, body);
    if (outer != NULL && !locals_for_carried_params(&t, body, outer)) {
        velo_ast_free(outer);
        outer = NULL;
    }
    if (cond == NULL || loop == NULL || outer == NULL ||
        !ast_items_append(&outer->items, loop)) {
        /* No child is attached yet: each frees alone. */
        velo_ast_free(cond);
        velo_ast_free(loop);
        velo_ast_free(outer);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, task, "out of memory");
        return false;
    }
    loop->a = cond;
    loop->b = body;
    cond->flag = true;
    loop->label = t.label;
    loop->label_len = t.label_len;
    loop->tail_loop = true;
    task->b = outer;
    return true;
}

void
tc_rewrite_self_tail_calls(tc_t *tc)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    for (size_t i = 0; i < prog->items.count && !tc->failed; i++) {
        velo_ast_node_t *d = prog->items.items[i];
        if (task_rewritable(d)) {
            (void)rewrite_task(tc, d);
        }
    }
}
