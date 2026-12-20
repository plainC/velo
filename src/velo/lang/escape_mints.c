/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_mints.c
 * @brief Does a scope provably mint nothing (escape.h's
 *        velo_lang_scope_mints_nothing, its CALL form
 *        velo_lang_call_scope_mints_nothing, its loop form
 *        velo_lang_loop_scope_mints_nothing and its comprehension-element
 *        form velo_lang_comp_elem_mints_only_comps)?
 *
 * A scope that mints nothing gets no mark and no rewind: the rewind would
 * reclaim nothing and costs a call per pass (natively an opaque call that
 * blocks register promotion and vectorisation, measured 2.7-3x on int
 * loops). The answer is a CLOSED allow-list, so a wrong "mints something"
 * only keeps a rewind; a wrong "mints nothing" only skips one (a leak, never
 * a free). The comprehension-element form inverts that: its yes ADMITS a
 * rewind, so there a wrong yes is a use-after-free (mq_t's @c comps).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* How deep the CALL form follows callees (a deeper chain answers "mints"). */
#define MINTS_MAX_CALLEES 8

typedef struct {
    velo_lang_type_resolve_fn resolve;
    /* The CALL and loop forms (velo_lang_call_scope_mints_nothing,
     * velo_lang_loop_scope_mints_nothing): the checked program, and the
     * callees on the path (a cycle leaves nothing). NULL for
     * velo_lang_scope_mints_nothing, where every user call mints. */
    const velo_ast_node_t *prog;
    const velo_ast_node_t *path[MINTS_MAX_CALLEES];
    int npath;
    /* The CALL form only: the task's RESULT may be its one mint (it is
     * the caller's to keep, so the call need not mark and carry it): a
     * `return` of a fresh str, or of @c result_let's name, the top-level
     * LET of one that nothing else writes. */
    bool result_mint;
    const velo_ast_node_t *result_let;
    /* The comprehension-element form
     * (velo_lang_comp_elem_mints_only_comps): a list or set comprehension's
     * own container counts as nothing when its parts mint nothing. There a
     * wrong yes is a use-after-free, not a leak: an entry added to the shared
     * allow-list must be judged for it too, or be refused under @c comps. */
    bool comps;
} mq_t;

static const velo_lang_type_t *
resolved(const mq_t *q, const velo_lang_type_t *t)
{
    return t != NULL && q->resolve != NULL ? q->resolve(t) : t;
}

/* A machine-word static type (int / float / bool / enum): a value of it
 * lives in a C scalar or a VM slot, never in the arena or the pools. */
static bool
is_word(const mq_t *q, const velo_lang_type_t *t)
{
    t = resolved(q, t);
    return t != NULL && (t->kind == VELO_LT_INT || t->kind == VELO_LT_FLOAT ||
                         t->kind == VELO_LT_BOOL || t->kind == VELO_LT_ENUM);
}

/* A list / Array: reading or storing a word element at an existing index
 * neither grows nor mints (a dict or set store inserts and may grow). */
static bool
is_indexed_store(const mq_t *q, const velo_lang_type_t *t)
{
    t = resolved(q, t);
    return t != NULL && (t->kind == VELO_LT_LIST || t->kind == VELO_LT_ARRAY);
}

/* A plain-name CALL the checker resolved to @p kind (its aux). The twins
 * are codegen.c's call_is and escape.c's call_is_kind. */
static bool
call_is(const velo_ast_node_t *n, velo_ast_call_kind_t kind)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->aux == (int32_t)kind;
}

/* A field read of a velo struct: a copy of the field's word, pointer, str
 * or record out of the object on both backends (GET_FIELD, a C member
 * read). Not an @extern view's field (its str read converts into the
 * arena), nor the other ATTR forms (aux < 0): a module-function value mints
 * a closure, a reflected `__name__` / `__doc__` a str. */
static bool
attr_is_field_read(const mq_t *q, const velo_ast_node_t *n)
{
    const velo_lang_type_t *bt = n->a != NULL ? resolved(q, n->a->rtype) : NULL;
    return n->aux >= 0 && bt != NULL && bt->kind == VELO_LT_STRUCT &&
           bt->sdecl != NULL && !bt->sdecl->flag;
}

/* A plain local Dict whose values are machine words and whose keys are
 * words or strs (a struct key runs a user dunder, which can mint). */
static bool
is_word_dict(const mq_t *q, const velo_ast_node_t *e)
{
    const velo_lang_type_t *t =
        e != NULL && e->kind == VELO_AST_IDENT ? resolved(q, e->rtype) : NULL;
    const velo_lang_type_t *kt = t != NULL ? resolved(q, t->key) : NULL;
    return t != NULL && t->kind == VELO_LT_DICT && is_word(q, t->elem) &&
           kt != NULL && (is_word(q, kt) || kt->kind == VELO_LT_STRING);
}

/* A plain local List or Set whose elements are machine words. */
static bool
is_word_container(const mq_t *q, const velo_ast_node_t *e,
                  velo_lang_type_kind_t kind)
{
    const velo_lang_type_t *t =
        e != NULL && e->kind == VELO_AST_IDENT ? resolved(q, e->rtype) : NULL;
    return t != NULL && t->kind == kind && is_word(q, t->elem);
}

static bool mints_nothing(mq_t *q, const velo_ast_node_t *n);

/* A str made by one step over operands that mint nothing: an index of a
 * str (`s[i]`) or a two-operand concatenation (`a + b`). */
static bool
fresh_str(mq_t *q, const velo_ast_node_t *e)
{
    const velo_lang_type_t *t = e != NULL ? resolved(q, e->rtype) : NULL;
    if (t == NULL || t->kind != VELO_LT_STRING || velo_ast_is_chain(e)) {
        return false;
    }
    if (e->kind == VELO_AST_INDEX) {
        const velo_lang_type_t *bt =
            e->a != NULL ? resolved(q, e->a->rtype) : NULL;
        return bt != NULL && bt->kind == VELO_LT_STRING && e->c == NULL &&
               e->items.count == 0 && is_word(q, e->b->rtype) &&
               mints_nothing(q, e->a) && mints_nothing(q, e->b);
    }
    return e->kind == VELO_AST_BINARY && e->op == VELO_TOK_PLUS &&
           mints_nothing(q, e->a) && mints_nothing(q, e->b);
}

/* The CALL form's result rule (mq_t's result_mint), at the task itself
 * only: its callees' bodies are judged as ordinary scopes. */
static bool
result_return(mq_t *q, const velo_ast_node_t *ret)
{
    const velo_ast_node_t *v = ret->a;
    if (!q->result_mint || q->npath != 1 || v == NULL) {
        return false;
    }
    const velo_ast_node_t *l = q->result_let;
    if (l != NULL && v->kind == VELO_AST_IDENT && v->text_len == l->text_len &&
        memcmp(v->text, l->text, l->text_len) == 0) {
        return true;
    }
    return fresh_str(q, v);
}

/* `xs.append(v)`, `s.add(v)` or `d[k] = v` of a word (keyed by a word or a
 * str) into a named container: the container was made before the scope, so
 * its growth is kept whether or not the pass rewinds, or by the scope, whose
 * making already mints. The store itself leaves nothing a rewind reclaims. */
static bool
word_growth_store(mq_t *q, const velo_ast_node_t *n)
{
    if (q->comps) {
        /* The growth of a container made before the mark lands after it:
         * a rewind would free the grown storage the container still uses. */
        return false;
    }
    if (n->kind == VELO_AST_CALL) {
        bool append = call_is(n, VELO_AST_CALL_BUILTIN_APPEND);
        if ((!append && !call_is(n, VELO_AST_CALL_BUILTIN_SET_ADD)) ||
            n->items.count != 2 || n->resolved_decl != NULL ||
            !is_word_container(q, n->items.items[0],
                               append ? VELO_LT_LIST : VELO_LT_SET)) {
            return false;
        }
        return mints_nothing(q, n->items.items[1]);
    }
    const velo_ast_node_t *tgt = n->a;
    return n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
           tgt != NULL && tgt->kind == VELO_AST_INDEX && tgt->c == NULL &&
           tgt->items.count == 0 && is_word_dict(q, tgt->a) &&
           mints_nothing(q, tgt->b) && mints_nothing(q, n->b);
}

/* The subscript of @p ix (an INDEX): `b` plus, for an Array/Tensor's
 * multi-axis bracket (`t[i, j]`), the extra axes in `items` — every one a
 * word that mints nothing. */
static bool
index_mints_nothing(mq_t *q, const velo_ast_node_t *ix)
{
    if (!mints_nothing(q, ix->b)) {
        return false;
    }
    for (size_t i = 0; i < ix->items.count; i++) {
        if (!is_word(q, ix->items.items[i]->rtype) ||
            !mints_nothing(q, ix->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* A builtin whose result is a machine word computed from machine-word
 * arguments only (`len` takes any container and reads its length). */
static bool
call_is_word_builtin(const mq_t *q, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_LEN) ||
        call_is(n, VELO_AST_CALL_BUILTIN_RANGE)) {
        return true;
    }
    if (!(call_is(n, VELO_AST_CALL_BUILTIN_INT) ||
          call_is(n, VELO_AST_CALL_BUILTIN_FLOAT) ||
          call_is(n, VELO_AST_CALL_BUILTIN_ABS) ||
          call_is(n, VELO_AST_CALL_BUILTIN_MIN) ||
          call_is(n, VELO_AST_CALL_BUILTIN_MAX)) ||
        !is_word(q, n->rtype)) {
        return false;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!is_word(q, n->items.items[i]->rtype)) {
            return false; /* e.g. int(str): a parse, kept conservative */
        }
    }
    return true;
}

/* The CALL and loop forms only: a call of a user task that leaves nothing in
 * the caller's storage. Its result is a word and every parameter gets a written
 * argument (a default could mint in the caller), and the callee gives back
 * all it makes (an eligible CALL scope of its own) or makes nothing. A cycle
 * answers yes: a callee that leaves nothing leaves nothing however deep it
 * recurses. A wrong yes only skips the caller's rewind (a leak). */
static bool
user_call_leaves_nothing(mq_t *q, const velo_ast_node_t *n)
{
    if (q->prog == NULL || !call_is(n, VELO_AST_CALL_USER_TASK) ||
        !is_word(q, n->rtype)) {
        return false;
    }
    const velo_ast_node_t *d = n->resolved_decl;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator || velo_ast_decl_is_generic(d) ||
        n->items.count != d->items.count) {
        return false;
    }
    for (int i = 0; i < q->npath; i++) {
        if (q->path[i] == d) {
            return true;
        }
    }
    if (q->npath == MINTS_MAX_CALLEES) {
        return false;
    }
    q->path[q->npath++] = d;
    bool r = mints_nothing(q, d->b) ||
             !velo_lang_call_scope_escapes(q->prog, d, NULL);
    q->npath--;
    return r;
}

/* A flat operator chain, in a loop rather than down its spine: every spine
 * node is a word-typed operator, and every operand mints nothing. */
static bool
chain_mints_nothing(mq_t *q, const velo_ast_node_t *top)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        return false; /* out of memory: keep the rewind */
    }
    bool ok = true;
    for (size_t i = 0; ok && i < ns; i++) {
        ok = is_word(q, spine[i]->rtype);
    }
    free((void *)spine);
    const velo_ast_node_t **kids = NULL;
    size_t nk = 0;
    if (!ok || !velo_ast_chain_children(top, &kids, &nk)) {
        return false;
    }
    for (size_t i = 0; ok && i < nk; i++) {
        ok = mints_nothing(q, kids[i]);
    }
    free((void *)kids);
    return ok;
}

static bool
mints_nothing(mq_t *q, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return true;
    }
    if (velo_ast_is_chain(n)) {
        return chain_mints_nothing(q, n);
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_IDENT: /* a read of any binding: a word or a pointer copy */
    case VELO_AST_CHAIN_REF: /* a chain operand's value, already evaluated */
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_PASS:
        return true;
    case VELO_AST_BINARY:
    case VELO_AST_UNARY:
    case VELO_AST_CHAIN:
    case VELO_AST_COND:
        if (!is_word(q, n->rtype)) {
            return false; /* str concat, a by-reference conditional, ... */
        }
        break;
    case VELO_AST_ATTR:
        if (!is_word(q, n->rtype) && !attr_is_field_read(q, n)) {
            return false;
        }
        break;
    case VELO_AST_MATCH:
    case VELO_AST_MATCH_CASE:
        /* The dispatch itself builds nothing: the subject, each guard and
         * each body are judged below. */
        break;
    case VELO_AST_PATTERN:
        /* A type test, a `==` against a literal (judged below) and captures
         * that copy a word or a reference. A sequence / mapping pattern
         * indexes its subject (kept conservative); a struct pattern over an
         * @extern view reads its fields as the ATTR arm's view read does. */
        if (n->aux < VELO_AST_PAT_WILDCARD || n->aux > VELO_AST_PAT_OR ||
            (n->aux == VELO_AST_PAT_STRUCT && n->resolved_decl != NULL &&
             n->resolved_decl->flag)) {
            return false;
        }
        break;
    case VELO_AST_INDEX:
        /* A word value of a Dict read by a word or str key: a miss faults
         * with a static message (the fault ends the task), so the read
         * mints nothing. */
        if (is_word_dict(q, n->a) && is_word(q, n->rtype) && n->c == NULL &&
            n->items.count == 0) {
            return mints_nothing(q, n->b);
        }
        /* A word element of a list / Array (a str index mints a 1-char
         * string). */
        if (!is_word(q, n->rtype) || n->a == NULL ||
            !is_indexed_store(q, n->a->rtype) || n->c != NULL) {
            return false;
        }
        return mints_nothing(q, n->a) && index_mints_nothing(q, n);
    case VELO_AST_CALL:
        if (word_growth_store(q, n)) {
            return true;
        }
        if (!call_is_word_builtin(q, n) && !user_call_leaves_nothing(q, n)) {
            return false;
        }
        break;
    case VELO_AST_LET:
    case VELO_AST_ASSIGN: {
        if (word_growth_store(q, n)) {
            return true;
        }
        if (n == q->result_let && q->npath == 1 && fresh_str(q, n->b)) {
            return true;
        }
        /* The target: a bare name, a word field, or a word element of a
         * list / Array at an existing index (nothing grows). A compound
         * assignment of a by-ref value (`s += t`) mints. */
        const velo_ast_node_t *tgt = n->kind == VELO_AST_ASSIGN ? n->a : NULL;
        if (tgt != NULL && tgt->kind != VELO_AST_IDENT &&
            !((tgt->kind == VELO_AST_INDEX || tgt->kind == VELO_AST_ATTR) &&
              is_word(q, tgt->rtype) &&
              (tgt->kind == VELO_AST_ATTR ||
               (tgt->a != NULL && is_indexed_store(q, tgt->a->rtype))))) {
            return false;
        }
        if (n->kind == VELO_AST_ASSIGN && n->op != VELO_TOK_ASSIGN &&
            tgt != NULL && !is_word(q, tgt->rtype)) {
            return false;
        }
        if (tgt != NULL && tgt->kind != VELO_AST_IDENT &&
            !(mints_nothing(q, tgt->a) &&
              (tgt->kind == VELO_AST_ATTR || index_mints_nothing(q, tgt)))) {
            return false;
        }
        return mints_nothing(q, n->b);
    }
    case VELO_AST_FOR:
        /* A materialised iterable only (a str / bytes / file / channel
         * iterable mints its loop variable per pass; a generator pull is a
         * call) and no extra unpacking targets. */
        if (n->flag || n->items.count != 0 || n->b == NULL) {
            return false;
        }
        if (!call_is(n->b, VELO_AST_CALL_BUILTIN_RANGE) &&
            !(n->b->kind == VELO_AST_IDENT && n->b->rtype != NULL &&
              is_indexed_store(q, n->b->rtype))) {
            return false;
        }
        break;
    case VELO_AST_WHILE:
        if (n->flag) {
            return false; /* coop: parks */
        }
        break;
    case VELO_AST_RETURN:
        if (result_return(q, n)) {
            return true;
        }
        if (n->a != NULL && !is_word(q, n->a->rtype)) {
            return false;
        }
        break;
    case VELO_AST_IF:
    case VELO_AST_BLOCK:
    case VELO_AST_EXPR_STMT:
    case VELO_AST_DEFER:
        break;
    case VELO_AST_COMPREHENSION:
        /* One target over a range or a list / Array read (a str iterable
         * mints its loop variable per pass, a generator pull is a call);
         * its element, filter and iterable are judged below. */
        if (!q->comps || n->aux == VELO_AST_COMP_DICT || n->flag ||
            n->ival != 0 || n->c == NULL ||
            !(call_is(n->c, VELO_AST_CALL_BUILTIN_RANGE) ||
              (n->c->kind == VELO_AST_IDENT &&
               is_indexed_store(q, n->c->rtype)))) {
            return false;
        }
        break;
    default:
        return false;
    }
    if (!mints_nothing(q, n->a) || !mints_nothing(q, n->b) ||
        !mints_nothing(q, n->c)) {
        return false;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!mints_nothing(q, n->items.items[i])) {
            return false;
        }
    }
    return true;
}

bool
velo_lang_scope_mints_nothing(const velo_ast_node_t *n,
                              velo_lang_type_resolve_fn resolve)
{
    mq_t q = {.resolve = resolve, .prog = NULL, .npath = 0};
    return mints_nothing(&q, n);
}

bool
velo_lang_comp_elem_mints_only_comps(const velo_ast_node_t *elem,
                                     velo_lang_type_resolve_fn resolve)
{
    mq_t q = {.resolve = resolve, .prog = NULL, .npath = 0, .comps = true};
    return elem != NULL && is_word(&q, elem->rtype) && mints_nothing(&q, elem);
}

/* The top-level LET of body @p b that its last statement returns by name,
 * when no other statement writes that name; NULL otherwise. */
static const velo_ast_node_t *
result_let_of(const velo_ast_node_t *b)
{
    if (b == NULL || b->kind != VELO_AST_BLOCK || b->items.count < 2) {
        return NULL;
    }
    const velo_ast_node_t *ret = b->items.items[b->items.count - 1];
    const velo_ast_node_t *v =
        ret != NULL && ret->kind == VELO_AST_RETURN ? ret->a : NULL;
    if (v == NULL || v->kind != VELO_AST_IDENT) {
        return NULL;
    }
    const velo_ast_node_t *let = NULL;
    for (size_t i = 0; i + 1 < b->items.count; i++) {
        const velo_ast_node_t *s = b->items.items[i];
        if (let == NULL && s != NULL && s->kind == VELO_AST_LET &&
            s->text_len == v->text_len &&
            memcmp(s->text, v->text, v->text_len) == 0) {
            let = s;
        } else if (velo_ast_subtree_writes_name(s, v->text, v->text_len)) {
            return NULL;
        }
    }
    return let;
}

bool
velo_lang_call_scope_mints_nothing(const velo_ast_node_t *program,
                                   const velo_ast_node_t *task)
{
    if (program == NULL || task == NULL || task->b == NULL) {
        return false;
    }
    mq_t q = {.resolve = NULL,
              .prog = program,
              .npath = 1,
              .result_mint = true,
              .result_let = result_let_of(task->b)};
    q.path[0] = task;
    return mints_nothing(&q, task->b);
}

bool
velo_lang_loop_scope_mints_nothing(const velo_ast_node_t *program,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *loop)
{
    if (program == NULL || task == NULL || loop == NULL) {
        return false;
    }
    /* Nothing on the path: a call back into @p task is judged like any
     * callee, its whole body (only the loop is judged here). */
    mq_t q = {.resolve = NULL, .prog = program, .npath = 0};
    return mints_nothing(&q, loop) &&
           !velo_lang_task_may_park_beyond_coop(program, task);
}
