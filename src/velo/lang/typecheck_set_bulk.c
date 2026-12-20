/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_set_bulk.c
 * @brief The Set algebra in the checker (velo/lang/typecheck_bulk_internal.h,
 *        naming.md R109): `a | b`, `a |= b` and `a.union(b)` reach both
 *        backends as one call kind. An operator takes two Sets of one element
 *        type; a method also takes a List of it; anything else is refused with
 *        the comprehension that builds one. A Dict takes `|`, `|=` and
 *        `update` the same way (a List of (key, value) tuples for `update`),
 *        as VELO_AST_CALL_BUILTIN_DICT_BULK. A mutating form on a `shared`
 *        receiver is VELO_AST_CALL_BUILTIN_SHARED_BULK (one commit); every
 *        other shared operand is read whole from one snapshot, wrapped in
 *        its copy (tc_shared_snapshot), so the form checks as the plain one.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cgkeyed_bulk.h" /* velo_cgkeyed_bulk_op */
#include "velo/lang/native.h" /* the list operators' reserved callee names */
#include "velo/lang/set_bulk.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_bulk_internal.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"

static const char *
op_text(velo_token_kind_t binop, bool in_place)
{
    switch (binop) {
    case VELO_TOK_PIPE:
        return in_place ? "|=" : "|";
    case VELO_TOK_AMP:
        return in_place ? "&=" : "&";
    case VELO_TOK_MINUS:
        return in_place ? "-=" : "-";
    default:
        return in_place ? "^=" : "^";
    }
}

/* An in-place operator or method (@p what, NULL for the operator) on the
 * shared @p l that cannot run as one commit (reported); false when it can. */
static bool
shared_aug_refused(tc_t *tc, const velo_ast_node_t *at, velo_token_kind_t binop,
                   type_t l)
{
    if (l.kind == TY_SHARED_SET && binop == VELO_TOK_CARET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'^=' is not defined for a shared Set (it has no one-commit "
                "form); use '-=' and '|='");
        return true;
    }
    return false;
}

/* Both operands of an operator on a Dict are Dicts of one key and value
 * type, and the operator is `|` (reported). */
static bool
dict_operands_ok(tc_t *tc, const velo_ast_node_t *at, velo_token_kind_t binop,
                 bool in_place, type_t l, type_t r)
{
    if (binop != VELO_TOK_PIPE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' is not defined for Dict; '%s' merges two Dicts (the "
                "right side wins)",
                op_text(binop, in_place), in_place ? "|=" : "|");
        return false;
    }
    if (r.kind == TY_LIST && l.kind == TY_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes a Dict on both sides, got %s; the method update() "
                "also takes a List of (key, value) tuples",
                op_text(binop, in_place), tn(r));
        return false;
    }
    if (l.kind != TY_DICT || r.kind != TY_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes a Dict on both sides, got %s and %s (build one "
                "with a comprehension: {k: v for ...})",
                op_text(binop, in_place), tn(l), tn(r));
        return false;
    }
    if (!assignable(r, l) || !assignable(l, r)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes two Dicts of one key and value type, got %s and %s",
                op_text(binop, in_place), tn(l), tn(r));
        return false;
    }
    return true;
}

/* Both operands of an operator are Sets of one element type (reported). */
static bool
operands_ok(tc_t *tc, const velo_ast_node_t *at, velo_token_kind_t binop,
            bool in_place, type_t l, type_t r)
{
    if (l.kind == TY_ANY || r.kind == TY_ANY) {
        return true;
    }
    /* A shared operand is read from one snapshot (tc_shared_snapshot), a
     * shared receiver updated in one commit: each checks as its plain twin. */
    if (in_place && shared_aug_refused(tc, at, binop, l)) {
        return false;
    }
    l = tc_shared_plain_twin(l);
    r = tc_shared_plain_twin(r);
    if (l.kind == TY_DICT || (r.kind == TY_DICT && l.kind != TY_SET)) {
        return dict_operands_ok(tc, at, binop, in_place, l, r);
    }
    const char *method = in_place && binop == VELO_TOK_PIPE
                             ? "update"
                             : velo_lang_set_bulk_name_of(binop, false);
    if (r.kind == TY_LIST && l.kind == TY_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes a Set on both sides, got %s; the method %s() "
                "also takes a List",
                op_text(binop, in_place), tn(r), method);
        return false;
    }
    if (l.kind != TY_SET || r.kind != TY_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes a Set on both sides, got %s and %s (build one "
                "with a comprehension: {v for v in ...})",
                op_text(binop, in_place), tn(l), tn(r));
        return false;
    }
    if (!assignable(r, l) || !assignable(l, r)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' takes two Sets of one element type, got %s and %s",
                op_text(binop, in_place), tn(l), tn(r));
        return false;
    }
    return true;
}

/* The `Tuple[K, V]` a List source of the Dict @p d holds. */
static type_t
dict_pair_type(tc_t *tc, type_t d)
{
    const type_t *kv[2] = {d.key, d.elem};
    return tuple_of_n(tc, kv, 2);
}

/* The argument (or binary right operand) @p arg of a Set/Dict bulk form on
 * @p a, checked against
 * the type it should have so an empty one takes the set's element type
 * (`s.union([])`, `s |= set()`), as an annotated binding's initialiser does:
 * a List literal against `List[T]`, anything else against `Set[T]`. A Dict
 * receiver's List literal is checked against `List[Tuple[K, V]]`, anything
 * else against `Dict[K, V]`. A shared receiver's source is a plain one. */
static type_t
check_bulk_arg(tc_t *tc, type_t a, const velo_ast_node_t *arg)
{
    a = tc_shared_plain_twin(a);
    if (a.kind == TY_DICT && a.key != NULL && a.elem != NULL) {
        if (arg->kind != VELO_AST_LIST) {
            return check_expr_expected(tc, arg, a);
        }
        type_t pair = dict_pair_type(tc, a);
        return check_expr_expected(tc, arg, list_of(elem_ptr(tc, pair)));
    }
    if (a.kind != TY_SET || a.elem == NULL) {
        return check_expr(tc, arg);
    }
    return arg->kind == VELO_AST_LIST
               ? check_expr_expected(tc, arg, list_of(a.elem))
               : check_expr_expected(tc, arg, a);
}

type_t
tc_set_bulk_operand(tc_t *tc, velo_token_kind_t op, type_t l,
                    const velo_ast_node_t *b)
{
    bool bulk_op = op == VELO_TOK_PIPE || op == VELO_TOK_AMP ||
                   op == VELO_TOK_CARET || op == VELO_TOK_MINUS;
    if (!bulk_op || (l.kind != TY_SET && l.kind != TY_DICT &&
                     !tc_kind_is_shared_keyed(l.kind))) {
        return check_expr(tc, b);
    }
    return check_bulk_arg(tc, l, b);
}

/* Is @p b a List of `Tuple[K, V]` for the Dict @p d (each position exactly
 * the Dict's type, as a Dict operand's must be)? */
static bool
dict_pairs_fit(type_t d, type_t b)
{
    if (b.kind != TY_LIST || b.elem == NULL) {
        return false;
    }
    type_t t = deref_or_any(b.elem);
    if (t.kind != TY_TUPLE || t.nelems != 2 || t.elems == NULL ||
        t.elems[0] == NULL || t.elems[1] == NULL) {
        return false;
    }
    type_t k = deref_or_any(d.key);
    type_t v = deref_or_any(d.elem);
    return assignable(*t.elems[0], k) && assignable(k, *t.elems[0]) &&
           assignable(*t.elems[1], v) && assignable(v, *t.elems[1]);
}

/* The Dict half of tc_set_bulk_call: `union(d, o)` (`d | o`, a new Dict)
 * or `update(d, o)` with @p a / @p b checked; records the call kind. */
static type_t
dict_bulk_call(tc_t *tc, const velo_ast_node_t *node,
               const velo_ast_node_t *callee, velo_lang_set_bulk_form_t form,
               type_t a, type_t b)
{
    bool fits = (b.kind == TY_DICT && assignable(b, a) && assignable(a, b)) ||
                (form == VELO_LANG_SET_BULK_UPDATE && dict_pairs_fit(a, b));
    if (!fits) {
        type_t pair = dict_pair_type(tc, a);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() takes a %s or a List of %s, got %s (build one with a "
                "comprehension: [(k, v) for ...])",
                (int)callee->text_len, callee->text, tn(a), tn(pair), tn(b));
    } else if (form == VELO_LANG_SET_BULK_UPDATE) {
        check_mutation_root(tc, node->items.items[0], node); /* mut dict */
        if (b.kind == TY_LIST) {
            /* the first of each pair of b becomes a key (the walk covers both
             * slots: a value that may be the key's type is asked too) */
            tc_check_key_insert(tc, node->items.items[1], deref_or_any(a.key),
                                2, false, node);
        }
        tc_check_store_frozen(tc, node->items.items[0], node->items.items[1],
                              deref_or_any(a.elem), &b,
                              node); /* each value of b */
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_BULK);
    return form == VELO_LANG_SET_BULK_NEW ? a : scalar(TY_NONE);
}

/* A flagged CALL `name(a, b)` built at @p at from two detached operands. */
static velo_ast_node_t *
bulk_call(tc_t *tc, velo_ast_node_t *call, const velo_ast_node_t *at,
          const char *name, velo_ast_node_t *a, velo_ast_node_t *b)
{
    velo_ast_node_t *callee =
        derive_named(VELO_AST_IDENT, at, name, (uint32_t)strlen(name));
    if (callee == NULL || !ast_items_append(&call->items, a) ||
        !ast_items_append(&call->items, b)) {
        velo_ast_free(callee);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    call->flag = true;
    return call;
}

type_t
tc_set_bulk_binary(tc_t *tc, velo_ast_node_t *node, type_t l, type_t r)
{
    velo_token_kind_t op = node->op;
    if (!operands_ok(tc, node, op, false, l, r)) {
        return scalar(TY_ANY);
    }
    if (tc->quiet || l.kind == TY_ANY || r.kind == TY_ANY) {
        /* the provisional pass must not mutate; the result is plain */
        return tc_shared_plain_twin(l);
    }
    velo_ast_node_t *a = node->a;
    velo_ast_node_t *b = node->b;
    node->a = NULL;
    node->b = NULL;
    node->kind = VELO_AST_CALL;
    node->op = VELO_TOK_EOF;
    if (bulk_call(tc, node, node, velo_lang_set_bulk_name_of(op, false), a,
                  b) == NULL) {
        return scalar(TY_ANY);
    }
    /* A shared operand: its copy from one snapshot. */
    if (tc_shared_snapshot(tc, node, 0, l, op_text(op, false)).kind == TY_ANY ||
        tc_shared_snapshot(tc, node, 1, r, op_text(op, false)).kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    return check_call(tc, node);
}

bool
tc_set_bulk_aug(tc_t *tc, velo_ast_node_t *stmt)
{
    velo_token_kind_t binop = velo_token_augassign_binop(stmt->op);
    if (velo_lang_set_bulk_name_of(binop, true) == NULL) {
        return false;
    }
    /* Before the probe below folds a const use into its value: the numeric
     * path refuses a const target the same way. */
    reject_const_mutation(tc, stmt->a, stmt);
    if (tc->failed) {
        return true;
    }
    /* Probe the target's type without a diagnostic: a non-Set target keeps
     * the numeric path, which checks (and reports on) it itself. */
    bool quiet = tc->quiet;
    tc->quiet = true;
    type_t t = check_expr(tc, stmt->a);
    tc->quiet = quiet;
    if (t.kind != TY_SET && t.kind != TY_DICT &&
        !tc_kind_is_shared_keyed(t.kind)) {
        return false;
    }
    type_t rhs = check_bulk_arg(tc, t, stmt->b);
    if (!operands_ok(tc, stmt, binop, true, t, rhs) || tc->quiet ||
        tc->failed) {
        return true;
    }
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    if (call == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return true;
    }
    if (bulk_call(tc, call, stmt, velo_lang_set_bulk_name_of(binop, true),
                  stmt->a, stmt->b) == NULL) {
        velo_ast_free(call);
        return true;
    }
    stmt->a = call;
    stmt->b = NULL;
    stmt->op = VELO_TOK_EOF;
    stmt->kind = VELO_AST_EXPR_STMT;
    /* A shared source: its copy from one snapshot, then the plain form. */
    (void)tc_shared_snapshot(tc, call, 1, rhs, op_text(binop, true));
    return true;
}

/* The shared half of tc_set_bulk_call: an in-place form on the shared
 * @p a with the plain source @p b (a shared one already copied), one commit
 * (VELO_AST_CALL_BUILTIN_SHARED_BULK). */
static type_t
shared_bulk_call(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *callee, int op, type_t a, type_t b)
{
    type_t none = scalar(TY_NONE);
    char what[48];
    (void)snprintf(what, sizeof what, "%.*s()", (int)callee->text_len,
                   callee->text);
    velo_token_kind_t binop = op == VELO_CGKEYED_BULK_INTERSECT ? VELO_TOK_AMP
                              : op == VELO_CGKEYED_BULK_DIFF    ? VELO_TOK_MINUS
                              : op == VELO_CGKEYED_BULK_UNION   ? VELO_TOK_PIPE
                                                              : VELO_TOK_CARET;
    if (shared_aug_refused(tc, node, binop, a)) {
        return none;
    }
    type_t plain = tc_shared_plain_twin(a);
    bool fits = false;
    if (plain.kind == TY_DICT) {
        fits = binop == VELO_TOK_PIPE &&
               ((b.kind == TY_DICT && assignable(b, plain) &&
                 assignable(plain, b)) ||
                dict_pairs_fit(plain, b));
    } else {
        type_t elem = deref_or_any(plain.elem);
        fits = (b.kind == TY_SET && assignable(b, plain) &&
                assignable(plain, b)) ||
               (b.kind == TY_LIST && assignable(deref_or_any(b.elem), elem) &&
                assignable(elem, deref_or_any(b.elem)));
    }
    if (!fits) {
        if (plain.kind == TY_DICT) {
            type_t pair = dict_pair_type(tc, plain);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s on %s takes a %s or a List of %s, got %s", what, tn(a),
                    tn(plain), tn(pair), tn(b));
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s on %s takes a %s or a List of %s, got %s", what, tn(a),
                    tn(plain), tn(deref_or_any(plain.elem)), tn(b));
        }
        return none;
    }
    if (!tc_shared_txn_op(tc, node->items.items[0], node)) {
        return none;
    }
    if (tc->txn != NULL && binop == VELO_TOK_AMP) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'&=' on %s in its transaction block reads every key: not "
                "supported yet; intersect before the block, or remove the "
                "keys you name with '-='",
                tn(a));
        return none;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_BULK);
    return none;
}

type_t
tc_set_bulk_call(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *callee, bool shadowed, bool *handled)
{
    int op = 0;
    velo_lang_set_bulk_form_t form =
        velo_lang_set_bulk_of(callee->text, callee->text_len, &op);
    *handled = false;
    if (form == VELO_LANG_SET_BULK_NONE || (shadowed && !node->flag)) {
        return scalar(TY_ANY);
    }
    *handled = true;
    if (!node->flag) {
        if (velo_lang_set_bulk_is_method(callee->text, callee->text_len)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is a method; call it as <set>.%.*s(...)",
                    (int)callee->text_len, callee->text, (int)callee->text_len,
                    callee->text);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is not a builtin; write the in-place operator "
                    "(`&=`, `-=` or `^=`)",
                    (int)callee->text_len, callee->text);
        }
        return scalar(TY_ANY);
    }
    type_t res = form == VELO_LANG_SET_BULK_NEW    ? scalar(TY_ANY)
                 : form == VELO_LANG_SET_BULK_TEST ? scalar(TY_BOOL)
                                                   : scalar(TY_NONE);
    if (node->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() takes one Set or List",
                (int)callee->text_len, callee->text);
        return res;
    }
    type_t a = check_expr(tc, node->items.items[0]);
    type_t b = check_bulk_arg(tc, a, node->items.items[1]);
    if (!tc->failed) {
        /* A shared operand the call reads whole: its copy from one
         * snapshot. A shared receiver of an in-place form stays a handle. */
        char what[48];
        (void)snprintf(what, sizeof what, "%.*s()", (int)callee->text_len,
                       callee->text);
        velo_ast_node_t *call = (velo_ast_node_t *)node;
        if (form != VELO_LANG_SET_BULK_UPDATE) {
            a = tc_shared_snapshot(tc, call, 0, a, what);
        }
        b = tc_shared_snapshot(tc, call, 1, b, what);
    }
    if (form == VELO_LANG_SET_BULK_NEW) {
        res = a;
    }
    if (!tc->failed && tc_kind_is_shared_keyed(a.kind)) {
        return shared_bulk_call(tc, node, callee, op, a, b);
    }
    if (a.kind == TY_DICT &&
        velo_lang_set_bulk_dict_ok(callee->text, callee->text_len)) {
        if (b.kind == TY_ANY) {
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_BULK);
            return res;
        }
        return dict_bulk_call(tc, node, callee, form, a, b);
    }
    if (a.kind == TY_ANY || b.kind == TY_ANY) {
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_BULK);
        return res;
    }
    type_t elem = deref_or_any(a.elem);
    bool fits = a.kind == TY_SET &&
                ((b.kind == TY_SET && assignable(b, a) && assignable(a, b)) ||
                 (b.kind == TY_LIST && assignable(deref_or_any(b.elem), elem)));
    if (a.kind != TY_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() requires a Set, got %s",
                (int)callee->text_len, callee->text, tn(a));
    } else if (!fits) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() takes a Set or a List of %s, got %s (build one with "
                "a comprehension: [v for v in ...])",
                (int)callee->text_len, callee->text, tn(elem), tn(b));
    } else if (form == VELO_LANG_SET_BULK_UPDATE) {
        check_mutation_root(tc, node->items.items[0], node); /* mut set */
        if (b.kind == TY_LIST) {
            /* DEC-1405: each element of b becomes a key. */
            tc_check_key_store(tc, node->items.items[0], node->items.items[1],
                               elem, &b, node);
        }
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_BULK);
    return res;
}

const char *
tc_set_bulk_assign_hint(const velo_ast_node_t *rhs,
                        const velo_ast_node_t *target, type_t from, type_t to,
                        char *buf, size_t cap)
{
    int op = 0;
    if (!tc_kind_is_shared_keyed(to.kind) || rhs == NULL ||
        rhs->kind != VELO_AST_CALL || !rhs->flag || rhs->a == NULL ||
        rhs->items.count != 2 || target == NULL ||
        target->kind != VELO_AST_IDENT ||
        velo_lang_set_bulk_of(rhs->a->text, rhs->a->text_len, &op) !=
            VELO_LANG_SET_BULK_NEW ||
        op == VELO_CGKEYED_BULK_SYMDIFF) {
        return protocol_receiver_hint(from, to, buf, cap);
    }
    const velo_ast_node_t *copy = rhs->items.items[0];
    const velo_ast_node_t *x =
        copy->kind == VELO_AST_CALL && copy->items.count == 1
            ? copy->items.items[0]
            : NULL;
    if (x == NULL || x->kind != VELO_AST_IDENT ||
        x->text_len != target->text_len ||
        memcmp(x->text, target->text, x->text_len) != 0) {
        return protocol_receiver_hint(from, to, buf, cap);
    }
    velo_token_kind_t binop = op == VELO_CGKEYED_BULK_INTERSECT ? VELO_TOK_AMP
                              : op == VELO_CGKEYED_BULK_DIFF    ? VELO_TOK_MINUS
                                                                : VELO_TOK_PIPE;
    (void)snprintf(buf, cap, "; '%s' updates it in one commit",
                   op_text(binop, true));
    return buf;
}

/* ---- List operators -------------------------------------------------------
 * `xs + ys`, `xs * n`, `n * xs` and `xs *= n`, rewritten (as the Set operators
 * are) to a flagged call of a reserved name, which tc_list_ops_call checks and
 * both backends lower. `xs += ys` is `extend`. */

/* A List type whose element is still unresolved (an unannotated `[]`). */
static bool
list_elem_unresolved(type_t t)
{
    return t.kind == TY_LIST &&
           (t.elem == NULL || deref_or_any(t.elem).kind == TY_ANY);
}

type_t
tc_list_binary(tc_t *tc, velo_ast_node_t *node, type_t l, type_t r)
{
    velo_token_kind_t op = node->op;
    type_t lst = l.kind == TY_LIST ? l : r;
    if (op == VELO_TOK_PLUS && (!assignable(r, l) || !assignable(l, r) ||
                                l.kind != TY_LIST || r.kind != TY_LIST)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'+' takes two Lists of one element type, got %s and %s", tn(l),
                tn(r));
        return scalar(TY_ANY);
    }
    if (list_elem_unresolved(l) || list_elem_unresolved(r)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%s' cannot tell the element type of an empty list literal: "
                "bind it with an annotation (`e: List[int] = []`) first",
                op == VELO_TOK_PLUS ? "+" : "*");
        return scalar(TY_ANY);
    }
    type_t fresh = list_of(elem_ptr(tc, deref_or_any(lst.elem)));
    if (tc->quiet) { /* the provisional pass must not mutate */
        return fresh;
    }
    const char *name = op == VELO_TOK_PLUS ? VELO_NAT_LIST_CONCAT
                       : l.kind == TY_LIST ? VELO_NAT_LIST_REPEAT
                                           : VELO_NAT_LIST_REPEAT_LEFT;
    velo_ast_node_t *a = node->a;
    velo_ast_node_t *b = node->b;
    node->a = NULL;
    node->b = NULL;
    node->kind = VELO_AST_CALL;
    node->op = VELO_TOK_EOF;
    if (bulk_call(tc, node, node, name, a, b) == NULL) {
        return scalar(TY_ANY);
    }
    /* Both operands are typed: the call reads them armed. */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, a, l);
    tc_arm_checked_arg(tc, b, r);
    type_t t = check_call(tc, node);
    tc->narmed = mark;
    return t;
}

bool
tc_list_aug(tc_t *tc, velo_ast_node_t *stmt)
{
    velo_token_kind_t binop = velo_token_augassign_binop(stmt->op);
    if (binop != VELO_TOK_PLUS && binop != VELO_TOK_STAR) {
        return false;
    }
    /* Before the probe below folds a const use into its value: the numeric
     * path refuses a const target the same way. */
    reject_const_mutation(tc, stmt->a, stmt);
    if (tc->failed) {
        return true;
    }
    /* Probe the target's type without a diagnostic: a non-List target keeps
     * the numeric path, which checks (and reports on) it itself. */
    bool quiet = tc->quiet;
    tc->quiet = true;
    type_t t = check_expr(tc, stmt->a);
    tc->quiet = quiet;
    if (t.kind != TY_LIST || tc->quiet || tc->failed) {
        return t.kind == TY_LIST;
    }
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    if (call == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return true;
    }
    if (bulk_call(tc, call, stmt,
                  binop == VELO_TOK_PLUS ? "extend" : VELO_NAT_LIST_REPEAT_IN,
                  stmt->a, stmt->b) == NULL) {
        velo_ast_free(call);
        return true;
    }
    stmt->a = call;
    stmt->b = NULL;
    stmt->op = VELO_TOK_EOF;
    stmt->kind = VELO_AST_EXPR_STMT;
    return true;
}

type_t
tc_list_ops_call(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *callee, bool *handled)
{
    bool concat =
        callee->text_len == sizeof(VELO_NAT_LIST_CONCAT) - 1 &&
        memcmp(callee->text, VELO_NAT_LIST_CONCAT, callee->text_len) == 0;
    bool rep =
        callee->text_len == sizeof(VELO_NAT_LIST_REPEAT) - 1 &&
        memcmp(callee->text, VELO_NAT_LIST_REPEAT, callee->text_len) == 0;
    bool left =
        callee->text_len == sizeof(VELO_NAT_LIST_REPEAT_LEFT) - 1 &&
        memcmp(callee->text, VELO_NAT_LIST_REPEAT_LEFT, callee->text_len) == 0;
    bool in_place =
        callee->text_len == sizeof(VELO_NAT_LIST_REPEAT_IN) - 1 &&
        memcmp(callee->text, VELO_NAT_LIST_REPEAT_IN, callee->text_len) == 0;
    *handled = node->flag && (concat || rep || left || in_place);
    if (!*handled) {
        return scalar(TY_ANY);
    }
    type_t a = check_expr(tc, node->items.items[0]);
    type_t b = check_expr(tc, node->items.items[1]);
    type_t lst = left ? b : a;
    type_t cnt = left ? a : b;
    if (!concat && cnt.kind != TY_ANY && cnt.kind != TY_INT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a list repeat count must be an int, got %s", tn(cnt));
        return scalar(TY_ANY);
    }
    if (lst.kind != TY_ANY && lst.kind != TY_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "expected a list, got %s",
                tn(lst));
        return scalar(TY_ANY);
    }
    if (in_place) {
        check_mutation_root(tc, node->items.items[0], node); /* mut list */
    }
    record_call_kind(tc, node,
                     concat     ? VELO_AST_CALL_BUILTIN_LIST_CONCAT
                     : in_place ? VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN
                     : left     ? VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT
                                : VELO_AST_CALL_BUILTIN_LIST_REPEAT);
    if (in_place) {
        return scalar(TY_NONE);
    }
    return list_of(elem_ptr(tc, deref_or_any(lst.elem)));
}
