/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_tensor_nn.c
 * @brief The neural-network tensor kernels' types: `softmax`, `layer_norm`,
 *        `rms_norm`, `take`, `max`, `argmax`, `top_k`, `normalize`
 *
 * Called from check_call_method (typecheck_call_method.c) after the views and
 * the elementwise kernels. Each records its call kind and its result type;
 * both backends read the operands back through velo_ast_call_kwarg
 * (ast.h), so the two cannot disagree about which argument is which. The
 * arithmetic is tensorkern_nn.h's.
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/dtype.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_internal.h"

/* Every argument of @p node must be a keyword named in @p allowed (a
 * NULL-terminated list), each at most once; reports the first that is not. */
static bool
nn_keywords_only(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *attr, const char *const *allowed)
{
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *it = node->items.items[i];
        bool ok = false;
        if (it->kind != VELO_AST_KWARG) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, it,
                    "%.*s() takes keyword arguments only", (int)attr->text_len,
                    attr->text);
            return false;
        }
        for (size_t k = 0; allowed[k] != NULL; k++) {
            if (it->text_len == strlen(allowed[k]) &&
                memcmp(it->text, allowed[k], it->text_len) == 0) {
                ok = true;
            }
        }
        for (size_t j = 0; ok && j < i; j++) {
            const velo_ast_node_t *prev = node->items.items[j];
            if (prev->text_len == it->text_len &&
                memcmp(prev->text, it->text, it->text_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, it,
                        "%.*s() got '%.*s=' twice", (int)attr->text_len,
                        attr->text, (int)it->text_len, it->text);
                return false;
            }
        }
        if (!ok) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, it,
                    "%.*s() has no keyword '%.*s'", (int)attr->text_len,
                    attr->text, (int)it->text_len, it->text);
            return false;
        }
    }
    return true;
}

/* An `axis=` operand: an int; a literal must name an axis of a rank-@p ndim
 * tensor. A run-time one is checked by the kernel (a positioned fault). */
static bool
nn_axis_ok(tc_t *tc, const velo_ast_node_t *axis_arg, uint8_t ndim)
{
    type_t at = check_expr(tc, axis_arg);
    int64_t lit = 0;
    if (tc->failed) {
        return false;
    }
    if (!is_int_like(at.kind) && at.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, axis_arg,
                "axis= must be an int, got %s", tn(at));
        return false;
    }
    if (fold_generic_value_arg(tc, axis_arg, &lit) &&
        (lit < 0 || lit >= (int64_t)ndim)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, axis_arg,
                "axis must be %s for a rank-%u tensor, got %lld",
                ndim == 1 ? "0" : "0 or 1", (unsigned)ndim, (long long)lit);
        return false;
    }
    return !tc->failed;
}

/* A `bool` operand named @p what. */
static bool
nn_bool_ok(tc_t *tc, const velo_ast_node_t *arg, const char *what)
{
    type_t bt = check_expr(tc, arg);
    if (tc->failed) {
        return false;
    }
    if (bt.kind != TY_BOOL && bt.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg, "%s= must be a bool, got %s",
                what, tn(bt));
        return false;
    }
    return true;
}

/* The float-storage rule every kernel here has. */
static bool
nn_float_ok(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *attr,
            type_t recv)
{
    if (velo_dtype_class(recv.dtype) == VELO_DTYPE_CLASS_FLOAT) {
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "'%.*s()' is not defined for %s: it needs a float-storage tensor "
            "(use a float dtype)",
            (int)attr->text_len, attr->text, tn(recv));
    return false;
}

/* `t.softmax()` (rank 1) / `t.softmax(axis=k[, causal=c])` (rank 2): a new
 * tensor of the receiver's type. */
static type_t
check_softmax(tc_t *tc, const velo_ast_node_t *node,
              const velo_ast_node_t *attr, type_t recv)
{
    static const char *const kws[] = {"axis", "causal", NULL};
    const velo_ast_node_t *axis_arg;
    const velo_ast_node_t *causal_arg;
    if (!nn_float_ok(tc, node, attr, recv) ||
        !nn_keywords_only(tc, node, attr, kws)) {
        return recv;
    }
    axis_arg = velo_ast_call_kwarg(node, "axis");
    causal_arg = velo_ast_call_kwarg(node, "causal");
    if (recv.ndim > 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "softmax() is rank 1 or 2, got %s", tn(recv));
        return recv;
    }
    if (recv.ndim == 2 && axis_arg == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "softmax() of %s needs 'axis=' (0: down each column, 1: "
                "along each row)",
                tn(recv));
        return recv;
    }
    if (axis_arg != NULL && !nn_axis_ok(tc, axis_arg, recv.ndim)) {
        return recv;
    }
    if (causal_arg != NULL) {
        int64_t lit = 0;
        if (recv.ndim != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, causal_arg,
                    "causal= masks a rank-2 score matrix, got %s", tn(recv));
            return recv;
        }
        if (fold_generic_value_arg(tc, axis_arg, &lit) && lit != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, causal_arg,
                    "causal= masks along each row: it needs axis=1");
            return recv;
        }
        if (tc->failed || !nn_bool_ok(tc, causal_arg, "causal")) {
            return recv;
        }
        if (recv.dims[0] >= 0 && recv.dims[1] >= 0 &&
            recv.dims[0] > recv.dims[1]) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a causal softmax needs no more rows than columns, got "
                    "%s",
                    tn(recv));
            return recv;
        }
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_SOFTMAX);
    return recv;
}

/* `t.layer_norm(g, b[, eps=e])` / `t.rms_norm(g[, eps=e])` over the last
 * axis of a rank-1 or rank-2 float tensor: @p g (and @p b) are rank-1 tensors
 * of the receiver's dtype and that axis's extent (a compile error when both
 * are static, a fault when one is not). `eps` is a float keyword. */
static type_t
check_norm(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *attr,
           type_t recv, bool layer)
{
    size_t want = layer ? 2 : 1;
    size_t npos = 0;
    int64_t d;
    if (!nn_float_ok(tc, node, attr, recv)) {
        return recv;
    }
    if (recv.ndim > 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() is rank 1 or 2, got %s",
                (int)attr->text_len, attr->text, tn(recv));
        return recv;
    }
    d = recv.dims[recv.ndim - 1];
    while (npos < node->items.count &&
           node->items.items[npos]->kind != VELO_AST_KWARG) {
        npos++;
    }
    if (npos != want) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                layer ? "layer_norm() takes the scale and the shift, "
                        "`layer_norm(g, b)`, then an optional 'eps='"
                      : "rms_norm() takes the scale, `rms_norm(g)`, then an "
                        "optional 'eps='");
        return recv;
    }
    for (size_t i = npos; i < node->items.count; i++) {
        const velo_ast_node_t *it = node->items.items[i];
        if (it->kind != VELO_AST_KWARG || it->text_len != 3 ||
            memcmp(it->text, "eps", 3) != 0 || i != npos) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, it,
                    "%.*s()'s only keyword is one 'eps='", (int)attr->text_len,
                    attr->text);
            return recv;
        }
    }
    for (size_t i = 0; i < npos; i++) {
        const velo_ast_node_t *arg = node->items.items[i];
        type_t at = check_expr(tc, arg);
        if (tc->failed) {
            return recv;
        }
        if (at.kind != TY_ARRAY || at.ndim != 1 || at.dtype != recv.dtype) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                    "%.*s()'s %s must be a rank-1 tensor of %s's storage "
                    "format, got %s",
                    (int)attr->text_len, attr->text, i == 0 ? "scale" : "shift",
                    tn(recv), tn(at));
            return recv;
        }
        if (at.dims[0] >= 0 && d >= 0 && at.dims[0] != d) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                    "%.*s()'s %s has %lld elements, the last axis of %s has "
                    "%lld",
                    (int)attr->text_len, attr->text, i == 0 ? "scale" : "shift",
                    (long long)at.dims[0], tn(recv), (long long)d);
            return recv;
        }
    }
    if (npos < node->items.count) {
        const velo_ast_node_t *e = node->items.items[npos]->a;
        type_t et = check_expr(tc, e);
        if (tc->failed) {
            return recv;
        }
        if (et.kind != TY_FLOAT && et.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, e, "eps= must be a float, got %s",
                    tn(et));
            return recv;
        }
    }
    record_call_kind(tc, node,
                     layer ? VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM
                           : VELO_AST_CALL_BUILTIN_TENSOR_RMS_NORM);
    return recv;
}

/* `t.take(ids)`: the elements (rank 1) or rows (rank 2) at a `List[int]` of
 * ids, a new tensor of the receiver's format with a run-time axis 0. Every
 * format: a gather copies, it computes nothing. */
static type_t
check_take(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *attr,
           type_t recv)
{
    const velo_ast_node_t *arg;
    type_t it;
    int64_t dims[2];
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "take() takes one List[int] of ids");
        return recv;
    }
    if (recv.ndim > 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() is rank 1 or 2, got %s",
                (int)attr->text_len, attr->text, tn(recv));
        return recv;
    }
    arg = node->items.items[0];
    /* Against List[int], so an empty literal `[]` takes its element. */
    it = check_expr_expected(tc, arg, list_of(elem_ptr(tc, scalar(TY_INT))));
    if (tc->failed) {
        return recv;
    }
    if (it.kind != TY_ANY &&
        (it.kind != TY_LIST || (deref_or_any(it.elem).kind != TY_INT &&
                                deref_or_any(it.elem).kind != TY_ANY))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "take()'s ids must be a List[int], got %s", tn(it));
        return recv;
    }
    dims[0] = VELO_LT_ARRAY_DYNAMIC;
    if (recv.ndim == 2) {
        dims[1] = recv.dims[1];
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_TAKE);
    return tensor_of(recv.dtype, dims, recv.ndim);
}

/* `t.maximum(u)` / `t.minimum(u)`: the elementwise larger / smaller of the
 * receiver and ONE operand — a tensor of the receiver's format (equal shapes,
 * or an extent of 1 to stretch: `+`'s own broadcast rule) or a number
 * (`+`'s own scalar rule). A NaN propagates. Both float and integer formats.
 * The rule is `+`'s: one copy, check_tensor_binary. */
static type_t
check_maximum(tc_t *tc, const velo_ast_node_t *node,
              const velo_ast_node_t *attr, type_t recv, bool is_max)
{
    type_t at;
    type_t out;
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() takes one tensor or number", (int)attr->text_len,
                attr->text);
        return recv;
    }
    at = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return recv;
    }
    out = check_tensor_binary(tc, node, VELO_TOK_PLUS, recv, at);
    if (tc->failed) {
        return recv;
    }
    record_call_kind(tc, node,
                     is_max ? VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM
                            : VELO_AST_CALL_BUILTIN_TENSOR_MINIMUM);
    return out;
}

/* `t.max()` / `t.argmax()`: no arguments, any rank and format; the max is
 * the receiver's element class, the position an `int`. */
static type_t
check_max(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *attr,
          type_t recv, bool arg)
{
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() takes no arguments",
                (int)attr->text_len, attr->text);
        return scalar(TY_INT);
    }
    record_call_kind(tc, node,
                     arg ? VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX
                         : VELO_AST_CALL_BUILTIN_TENSOR_MAX);
    if (arg || velo_dtype_class(recv.dtype) != VELO_DTYPE_CLASS_FLOAT) {
        return scalar(TY_INT);
    }
    return scalar(TY_FLOAT);
}

/* `t.top_k(k)`: one int, a rank-1 receiver of any format; a `List[int]`. */
static type_t
check_top_k(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *attr,
            type_t recv)
{
    type_t kt;
    type_t res = list_of(elem_ptr(tc, scalar(TY_INT)));
    (void)attr;
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "top_k() takes one int, the count");
        return res;
    }
    if (recv.ndim != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "top_k() ranks a rank-1 tensor, got %s", tn(recv));
        return res;
    }
    kt = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return res;
    }
    if (!is_int_like(kt.kind) && kt.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "top_k()'s count must be an int, got %s", tn(kt));
        return res;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_TOP_K);
    return res;
}

/* `t.normalize([eps=e])`: rank 1 or 2, float storage, a new tensor. */
static type_t
check_normalize(tc_t *tc, const velo_ast_node_t *node,
                const velo_ast_node_t *attr, type_t recv)
{
    static const char *const kws[] = {"eps", NULL};
    const velo_ast_node_t *eps;
    if (!nn_float_ok(tc, node, attr, recv) ||
        !nn_keywords_only(tc, node, attr, kws)) {
        return recv;
    }
    if (recv.ndim > 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "normalize() is rank 1 or 2, got %s", tn(recv));
        return recv;
    }
    eps = velo_ast_call_kwarg(node, "eps");
    if (eps != NULL) {
        type_t et = check_expr(tc, eps);
        if (tc->failed) {
            return recv;
        }
        if (et.kind != TY_FLOAT && et.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, eps,
                    "eps= must be a float, got %s", tn(et));
            return recv;
        }
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE);
    return recv;
}

/* The neural-network kernels, by name. Sets @p handled false when @p attr
 * names none of them. */
type_t
check_tensor_nn(tc_t *tc, const velo_ast_node_t *node,
                const velo_ast_node_t *attr, type_t recv, bool *handled)
{
    *handled = true;
    if (name_eq(attr, "softmax")) {
        return check_softmax(tc, node, attr, recv);
    }
    if (name_eq(attr, "layer_norm")) {
        return check_norm(tc, node, attr, recv, true);
    }
    if (name_eq(attr, "rms_norm")) {
        return check_norm(tc, node, attr, recv, false);
    }
    if (name_eq(attr, "take")) {
        return check_take(tc, node, attr, recv);
    }
    if (name_eq(attr, "max") || name_eq(attr, "argmax")) {
        return check_max(tc, node, attr, recv, name_eq(attr, "argmax"));
    }
    if (name_eq(attr, "maximum") || name_eq(attr, "minimum")) {
        return check_maximum(tc, node, attr, recv, name_eq(attr, "maximum"));
    }
    if (name_eq(attr, "top_k")) {
        return check_top_k(tc, node, attr, recv);
    }
    if (name_eq(attr, "normalize")) {
        return check_normalize(tc, node, attr, recv);
    }
    *handled = false;
    return scalar(TY_ANY);
}
