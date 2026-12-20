/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_served.c
 * @brief The checker's `served Dict[K, V]` (docs/owner-dict-design.md §2): a
 *        Dict held by one owner task, every op a request and a reply.
 *
 * THE REWRITE. Every op on a served Dict becomes a flagged call of a
 * reserved name (VELO_NAT_SERVED_*), the handle at items[0]: `d[k]` ->
 * `get(d, k)`, `d[k] = v` -> the statement `set(d, k, v)`, `d[k] op= v` ->
 * `update(d, k, v, tok)` with an int literal of the augmented token last
 * (velo_lang_served_update_token), `del d[k]`,
 * `k in d` (handle first, then key), `len(d)` and `d.get(k, v)`. One call
 * node is one park position, so the waits census (typecheck_defer.c)
 * refuses one wherever a wait is refused (a defer body, a generator, a
 * dunder, a shared transaction), the native park hoist roots a nested one,
 * and both backends lower the one node kind. tc_served_call checks the
 * rewritten call, so a later check of the tree checks it again the same way.
 *
 * THE TYPE (R104's rules): `served` qualifies Dict only; keys and values are
 * a shared Dict's (tc_shared_key_ok / tc_shared_value_ok); a DISTINCT kind,
 * assignable neither to nor from `Dict` or `shared Dict`; the construction
 * is `{}` in a served slot, `served Dict[K, V]()` or `served Dict[K, V](d)`.
 */

#include "velo/lang/typecheck_served.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/native.h"       /* VELO_NAT_SERVED_* */
#include "velo/lang/shared_lower.h" /* velo_lang_served_update_token */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"          /* derive_named */
#include "velo/lang/typecheck_derive_internal.h" /* derive_int */
#include "velo/lang/typecheck_shared.h"          /* the key / value rules */

static type_t
served_dict_of(const type_t *key, const type_t *val)
{
    return (type_t){.kind = TY_SERVED_DICT, .elem = val, .key = key};
}

type_t
tc_served_annotation(tc_t *tc, const velo_ast_node_t *type_node)
{
    type_t none = served_dict_of(NULL, NULL);
    if (type_node->a != NULL || !name_eq(type_node, "Dict")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "`served` qualifies Dict for now, not %.*s",
                (int)type_node->text_len, type_node->text);
        return scalar(TY_ANY);
    }
    if (type_node->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "a served Dict takes a key and a value type "
                "(served Dict[K, V])");
        return none;
    }
    type_t kt = ty_from_annotation(tc, type_node->items.items[0]);
    if (tc->failed || !tc_shared_key_ok(tc, kt, type_node, "key")) {
        return none;
    }
    type_t vt = ty_from_annotation(tc, type_node->items.items[1]);
    if (tc->failed ||
        !tc_shared_value_ok(tc, vt, type_node, "served Dict", "value")) {
        return none;
    }
    return served_dict_of(elem_ptr(tc, kt), elem_ptr(tc, vt));
}

/* The rewritten `{}`: a pinned `served` callee, no arguments. */
static bool
is_pinned_served_new(const velo_ast_node_t *node)
{
    return node != NULL && node->kind == VELO_AST_CALL &&
           node->items.count == 0 &&
           velo_ast_callee_is_pinned_builtin(node->a) &&
           name_eq(node->a, "served");
}

bool
tc_served_ctor_expected(tc_t *tc, const velo_ast_node_t *node, type_t expected,
                        type_t *out)
{
    if (expected.kind != TY_SERVED_DICT || expected.key == NULL ||
        expected.elem == NULL ||
        !((node->kind == VELO_AST_DICT && node->items.count == 0) ||
          is_pinned_served_new(node))) {
        return false;
    }
    *out = expected;
    if (tc->in_default) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s cannot be a default value; mint one and pass it in",
                tc_a(tn(expected)));
        return true;
    }
    if (!tc->quiet && node->kind == VELO_AST_DICT) {
        velo_ast_node_t *callee =
            derive_named(VELO_AST_IDENT, node, "served", 6);
        if (callee == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            *out = scalar(TY_ANY);
            return true;
        }
        velo_ast_pin_builtin_callee(callee);
        velo_ast_node_t *call = (velo_ast_node_t *)node;
        call->kind = VELO_AST_CALL;
        call->a = callee;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SERVED_NEW);
    record_node_type(tc, node, expected);
    return true;
}

/* `served Dict[K, V]()` / `served Dict[K, V](d)`: the callee is the
 * qualified TYPE node the parser built. */
static type_t
served_explicit_ctor(tc_t *tc, const velo_ast_node_t *node)
{
    type_t t = ty_from_annotation(tc, node->a);
    if (tc->failed || t.kind != TY_SERVED_DICT || t.key == NULL ||
        t.elem == NULL) {
        return scalar(TY_ANY);
    }
    if (tc->in_default) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s cannot be a default value; mint one and pass it in",
                tc_a(tn(t)));
        return t;
    }
    if (node->items.count == 0) {
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SERVED_NEW);
        return t;
    }
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s() takes no argument, or one Dict to copy", tn(t));
        return t;
    }
    type_t plain = dict_of(t.key, t.elem);
    type_t d = check_expr_expected(tc, node->items.items[0], plain);
    if (tc->failed) {
        return t;
    }
    if (d.kind != TY_DICT || !assignable(d, plain)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s(d) copies a %s, got %s",
                tn(t), tn(plain), tn(d));
        return t;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SERVED_OF);
    return t;
}

/* One reserved op name and what its call takes. */
typedef struct {
    const char *name;
    velo_ast_call_kind_t kind;
    size_t nargs; /* the handle included */
} served_op_row_t;

static const served_op_row_t g_ops[] = {
    {VELO_NAT_SERVED_GET, VELO_AST_CALL_BUILTIN_SERVED_GET, 2},
    {VELO_NAT_SERVED_GET_OR, VELO_AST_CALL_BUILTIN_SERVED_GET_OR, 3},
    {VELO_NAT_SERVED_HAS, VELO_AST_CALL_BUILTIN_SERVED_HAS, 2},
    {VELO_NAT_SERVED_LEN, VELO_AST_CALL_BUILTIN_SERVED_LEN, 1},
    {VELO_NAT_SERVED_SET, VELO_AST_CALL_BUILTIN_SERVED_SET, 3},
    {VELO_NAT_SERVED_DEL, VELO_AST_CALL_BUILTIN_SERVED_DEL, 2},
    {VELO_NAT_SERVED_UPDATE, VELO_AST_CALL_BUILTIN_SERVED_UPDATE, 4},
};

static const served_op_row_t *
served_op_row(const velo_ast_node_t *node)
{
    const velo_ast_node_t *callee = node->a;
    if (!node->flag || !velo_ast_callee_is_pinned_builtin(callee)) {
        return NULL;
    }
    for (size_t i = 0; i < sizeof g_ops / sizeof g_ops[0]; i++) {
        if (name_eq(callee, g_ops[i].name)) {
            return &g_ops[i];
        }
    }
    return NULL;
}

/* `d[k] op= v`: ONE update the owner applies, so only the operators
 * velo_lang_shared_apply_word computes (the shared Dict's rule). */
static void
served_aug_check(tc_t *tc, const velo_ast_node_t *call, velo_token_kind_t op,
                 type_t val, type_t rhs)
{
    if (val.kind != TY_INT && val.kind != TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "an augmented assignment on a served Dict needs int or float "
                "values, not %s",
                tn(val));
        return;
    }
    if (rhs.kind != TY_INT && rhs.kind != TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "augmented assignment requires numbers");
        return;
    }
    if (val.kind == TY_INT && rhs.kind == TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "cannot assign float to a served Dict of int values");
        return;
    }
    if (val.kind == TY_INT && op == VELO_TOK_SLASHEQ) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "cannot assign float to a served Dict of int values (`/` "
                "divides to a float; use `//=`)");
        return;
    }
    velo_token_kind_t binop = velo_token_augassign_binop(op);
    bool int_only = binop == VELO_TOK_PIPE || binop == VELO_TOK_AMP ||
                    binop == VELO_TOK_CARET || binop == VELO_TOK_SHL ||
                    binop == VELO_TOK_SHR;
    if (val.kind == TY_FLOAT && int_only) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "'%s' requires integer operands, got %s and %s",
                "bitwise operator", tn(val), tn(rhs));
        return;
    }
    mark_widen(call->items.items[2], rhs, val);
}

/* The rewritten op @p node of row @p row. */
static type_t
served_op_check(tc_t *tc, const velo_ast_node_t *node,
                const served_op_row_t *row)
{
    if (node->items.count != row->nargs) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: a served Dict op with %zu operands",
                node->items.count);
        return scalar(TY_ANY);
    }
    type_t h = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (h.kind != TY_SERVED_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: a served Dict op on %s", tn(h));
        return scalar(TY_ANY);
    }
    type_t key = deref_or_any(h.key);
    type_t val = deref_or_any(h.elem);
    if (row->nargs >= 2) {
        type_t k = check_expr_expected(tc, node->items.items[1], key);
        if (tc->failed) {
            return scalar(TY_ANY);
        }
        if (!assignable(k, key)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "served Dict key expects %s, got %s", tn(key), tn(k));
            return scalar(TY_ANY);
        }
        mark_widen(node->items.items[1], k, key);
    }
    if (row->nargs >= 3) {
        type_t v = check_expr_expected(tc, node->items.items[2], val);
        if (tc->failed) {
            return scalar(TY_ANY);
        }
        if (row->kind == VELO_AST_CALL_BUILTIN_SERVED_UPDATE) {
            velo_token_kind_t op = velo_lang_served_update_token(node);
            if (node->items.items[3]->kind != VELO_AST_INT ||
                !velo_token_is_augassign(op)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "internal: a served Dict update without its operator");
                return scalar(TY_ANY);
            }
            (void)check_expr(tc, node->items.items[3]);
            served_aug_check(tc, node, op, val, v);
        } else if (!assignable(v, val)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    row->kind == VELO_AST_CALL_BUILTIN_SERVED_SET
                        ? "cannot assign %s to a served Dict of %s values"
                        : "get() default expects %s, got %s",
                    row->kind == VELO_AST_CALL_BUILTIN_SERVED_SET ? tn(v)
                                                                  : tn(val),
                    row->kind == VELO_AST_CALL_BUILTIN_SERVED_SET ? tn(val)
                                                                  : tn(v));
            return scalar(TY_ANY);
        } else {
            mark_widen(node->items.items[2], v, val);
        }
        if (tc->failed) {
            return scalar(TY_ANY);
        }
    }
    record_call_kind(tc, node, row->kind);
    switch (row->kind) {
    case VELO_AST_CALL_BUILTIN_SERVED_GET:
    case VELO_AST_CALL_BUILTIN_SERVED_GET_OR:
        return val;
    case VELO_AST_CALL_BUILTIN_SERVED_HAS:
        return scalar(TY_BOOL);
    case VELO_AST_CALL_BUILTIN_SERVED_LEN:
        return scalar(TY_INT);
    default:
        return scalar(TY_NONE);
    }
}

bool
tc_served_call(tc_t *tc, const velo_ast_node_t *node, type_t *out)
{
    const velo_ast_node_t *callee = node->a;
    if (callee != NULL && callee->kind == VELO_AST_TYPE && callee->flag &&
        callee->ival == VELO_AST_TYPE_SERVED) {
        *out = served_explicit_ctor(tc, node);
        return true;
    }
    if (is_pinned_served_new(node)) {
        /* Reached only without the expected type that minted it. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "an empty served Dict takes its type from its slot");
        *out = scalar(TY_ANY);
        return true;
    }
    const served_op_row_t *row = served_op_row(node);
    if (row == NULL) {
        return false;
    }
    *out = served_op_check(tc, node, row);
    return true;
}

/* Make @p call (already a CALL node, its items empty) `name(h, a, b)`: a
 * flagged call of the pinned reserved @p name; @p b may be NULL. False on
 * OOM, the operands then still the caller's. */
static bool
served_make_call(tc_t *tc, velo_ast_node_t *call, const velo_ast_node_t *at,
                 const char *name, velo_ast_node_t *h, velo_ast_node_t *a,
                 velo_ast_node_t *b)
{
    velo_ast_node_t *callee =
        derive_named(VELO_AST_IDENT, at, name, (uint32_t)strlen(name));
    if (callee == NULL || !ast_items_append(&call->items, h) ||
        (a != NULL && !ast_items_append(&call->items, a)) ||
        (b != NULL && !ast_items_append(&call->items, b))) {
        velo_ast_free(callee);
        call->items.count = 0;
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return false;
    }
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    call->flag = true;
    return true;
}

/* Check the rewritten @p call, its handle already typed @p ht and, when
 * @p kt is not NULL, its key already typed *@p kt: the call reads them
 * armed, so neither is checked twice. */
static type_t
served_check_rewritten(tc_t *tc, const velo_ast_node_t *call, type_t ht,
                       const type_t *kt)
{
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, call->items.items[0], ht);
    if (kt != NULL) {
        tc_arm_checked_arg(tc, call->items.items[1], *kt);
    }
    type_t t = check_call(tc, call);
    tc->narmed = mark;
    if (!tc->failed) {
        record_node_type(tc, call, t); /* a statement's call: no check_expr */
    }
    return t;
}

type_t
tc_served_index(tc_t *tc, const velo_ast_node_t *node, type_t base, type_t idx)
{
    if (tc->quiet) { /* the provisional pass must not mutate */
        return deref_or_any(base.elem);
    }
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    velo_ast_node_t *h = n->a;
    velo_ast_node_t *k = n->b;
    n->a = NULL;
    n->b = NULL;
    n->kind = VELO_AST_CALL;
    n->op = VELO_TOK_EOF;
    if (!served_make_call(tc, n, node, VELO_NAT_SERVED_GET, h, k, NULL)) {
        n->a = h; /* the tree stays freeable */
        n->b = k;
        n->kind = VELO_AST_INDEX;
        return scalar(TY_ANY);
    }
    return served_check_rewritten(tc, n, base, &idx);
}

/* Whether @p e reads the served Dict the IDENT @p h names (a rewritten
 * get / get_or / has / len, the handle at items[0]): the second operation of
 * `d[k] = d.get(k, 0) + 1`, two requests with a reply between them. */
static bool
served_reads_handle(const velo_ast_node_t *e, const velo_ast_node_t *h)
{
    if (e == NULL) {
        return false;
    }
    const served_op_row_t *row = e->kind == VELO_AST_CALL && e->items.count > 0
                                     ? served_op_row(e)
                                     : NULL;
    if (row != NULL && (row->kind == VELO_AST_CALL_BUILTIN_SERVED_GET ||
                        row->kind == VELO_AST_CALL_BUILTIN_SERVED_GET_OR ||
                        row->kind == VELO_AST_CALL_BUILTIN_SERVED_HAS ||
                        row->kind == VELO_AST_CALL_BUILTIN_SERVED_LEN)) {
        const velo_ast_node_t *base = e->items.items[0];
        if (base->kind == VELO_AST_IDENT && base->text_len == h->text_len &&
            memcmp(base->text, h->text, h->text_len) == 0) {
            return true;
        }
    }
    if (served_reads_handle(e->a, h) || served_reads_handle(e->b, h) ||
        served_reads_handle(e->c, h)) {
        return true;
    }
    for (size_t i = 0; i < e->items.count; i++) {
        if (served_reads_handle(e->items.items[i], h)) {
            return true;
        }
    }
    return false;
}

void
tc_served_assign(tc_t *tc, velo_ast_node_t *stmt, type_t xs)
{
    velo_ast_node_t *target = stmt->a;
    if (tc->quiet) {
        return;
    }
    bool aug = velo_token_is_augassign(stmt->op);
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    if (call == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    velo_ast_node_t *tok =
        aug ? derive_int(tc, stmt, (long long)stmt->op) : NULL;
    if ((aug && tok == NULL) ||
        !served_make_call(tc, call, stmt,
                          aug ? VELO_NAT_SERVED_UPDATE : VELO_NAT_SERVED_SET,
                          target->a, target->b, stmt->b)) {
        velo_ast_free(tok);
        velo_ast_free(call);
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        }
        return;
    }
    if (tok != NULL && !ast_items_append(&call->items, tok)) {
        velo_ast_free(tok);
        call->items.count = 0; /* the operands are still the target's */
        velo_ast_free(call);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    target->a = NULL;
    target->b = NULL;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, target)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
    }
    stmt->a = call;
    stmt->b = NULL;
    stmt->op = VELO_TOK_EOF;
    stmt->kind = VELO_AST_EXPR_STMT;
    (void)served_check_rewritten(tc, call, xs, NULL);
    if (!aug && !tc->failed && call->items.items[0]->kind == VELO_AST_IDENT &&
        served_reads_handle(call->items.items[2], call->items.items[0])) {
        tc_warning(tc, VELO_ERROR_LANG_TYPE, stmt, "%s", TC_RMW_SERVED_MSG);
    }
}

void
tc_served_del(tc_t *tc, velo_ast_node_t *stmt, type_t base)
{
    velo_ast_node_t *target = stmt->a;
    if (tc->quiet) {
        return;
    }
    if (target->kind != VELO_AST_INDEX) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del this expression: a served Dict deletes a key "
                "(`del d[k]`)");
        return;
    }
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    if (call == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    if (!served_make_call(tc, call, stmt, VELO_NAT_SERVED_DEL, target->a,
                          target->b, NULL)) {
        velo_ast_free(call);
        return;
    }
    target->a = NULL;
    target->b = NULL;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, target)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
    }
    stmt->a = call;
    stmt->kind = VELO_AST_EXPR_STMT;
    (void)served_check_rewritten(tc, call, base, NULL);
}

type_t
tc_served_in(tc_t *tc, const velo_ast_node_t *node, type_t l, type_t r)
{
    if (tc->quiet) {
        return scalar(TY_BOOL);
    }
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    velo_ast_node_t *k = n->a;
    velo_ast_node_t *h = n->b;
    n->a = NULL;
    n->b = NULL;
    n->kind = VELO_AST_CALL;
    n->op = VELO_TOK_EOF;
    if (!served_make_call(tc, n, node, VELO_NAT_SERVED_HAS, h, k, NULL)) {
        n->a = k;
        n->b = h;
        n->kind = VELO_AST_BINARY;
        n->op = VELO_TOK_KW_IN;
        return scalar(TY_BOOL);
    }
    return served_check_rewritten(tc, n, r, &l);
}

bool
tc_served_len(tc_t *tc, const velo_ast_node_t *node, type_t a)
{
    if (a.kind != TY_SERVED_DICT) {
        return false;
    }
    if (!tc->quiet) {
        velo_ast_node_t *callee = node->a;
        callee->text = VELO_NAT_SERVED_LEN;
        callee->text_len = (uint32_t)strlen(VELO_NAT_SERVED_LEN);
        velo_ast_pin_builtin_callee(callee);
        ((velo_ast_node_t *)node)->flag = true;
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SERVED_LEN);
    }
    return true;
}

type_t
tc_served_method(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *callee, type_t recv)
{
    if (!name_eq(callee, "get")) {
        const char *later =
            name_eq(callee, "keys") || name_eq(callee, "values") ||
                    name_eq(callee, "items")
                ? "iteration"
            : name_eq(callee, "copy")        ? "a copy out"
            : name_eq(callee, "transaction") ? "a multi-key message"
                                             : NULL;
        if (later != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "served Dict.%.*s() is not supported yet (it needs %s)",
                    (int)callee->text_len, callee->text, later);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "served Dict has no method '%.*s' (it has get)",
                    (int)callee->text_len, callee->text);
        }
        return scalar(TY_ANY);
    }
    if (node->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "get() takes a key and a default value");
        return scalar(TY_ANY);
    }
    if (tc->quiet) { /* the provisional pass must not splice */
        for (size_t i = 0; i < node->items.count; i++) {
            check_expr(tc, node->items.items[i]);
        }
        return deref_or_any(recv.elem);
    }
    const size_t mark = tc->narmed;
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    if (!splice_method_receiver(tc, n, recv)) {
        tc->narmed = mark;
        return scalar(TY_ANY);
    }
    n->a->text = VELO_NAT_SERVED_GET_OR;
    n->a->text_len = (uint32_t)strlen(VELO_NAT_SERVED_GET_OR);
    type_t r = check_call(tc, node);
    tc->narmed = mark;
    return r;
}
