/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_keyed.c
 * @brief The removing Set and Dict methods in the checker: `s.discard(x)`,
 *        `s.pop()`, `d.pop(k[, default])`, `d.popitem()` and the keyed forms
 *        of `clear()`. Each is a method that the method path rewrites to its
 *        free form, which these functions check and tag with a call kind both
 *        backends read. Every one mutates its receiver, so each asks
 *        check_mutation_root as `s.remove(x)` does.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"

/* discard(s, x) -> None: remove x from the set when it is a member; a miss
 * is no fault (remove's wording for the element type). */
type_t
check_call_set_discard(tc_t *tc, const velo_ast_node_t *node)
{
    if (node->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "discard() takes the element to discard");
        return scalar(TY_NONE);
    }
    type_t st = check_expr(tc, node->items.items[0]);
    type_t v = check_expr(tc, node->items.items[1]);
    if (st.kind != TY_ANY && st.kind != TY_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "discard() requires a set, got %s", tn(st));
    } else if (st.kind == TY_SET && st.elem != NULL &&
               !assignable(v, deref_or_any(st.elem))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot discard %s from a set of %s", tn(v),
                tn(deref_or_any(st.elem)));
    } else {
        check_mutation_root(tc, node->items.items[0], node); /* mut set */
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_DISCARD);
    return scalar(TY_NONE);
}

/* pop(s) -> T on a set, pop(d, k) / pop(d, k, default) -> V on a dict: the
 * element or value taken out. @p xs is the already-checked first operand. */
type_t
check_call_keyed_pop(tc_t *tc, const velo_ast_node_t *node, type_t xs)
{
    if (xs.kind == TY_SET) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a set's pop() takes no arguments");
            return scalar(TY_ANY);
        }
        check_mutation_root(tc, node->items.items[0], node); /* mut set */
        tc_key_readout(tc, node, xs, 0, false); /* the element taken */
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_POP);
        return deref_or_any(xs.elem);
    }
    if (node->items.count != 2 && node->items.count != 3) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a dict's pop() takes a key and an optional default");
        return scalar(TY_ANY);
    }
    type_t k = check_expr(tc, node->items.items[1]);
    type_t v = deref_or_any(xs.elem);
    if (xs.key != NULL && !assignable(k, deref_or_any(xs.key))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "pop() key expects %s, got %s",
                tn(deref_or_any(xs.key)), tn(k));
        return v;
    }
    if (node->items.count == 3) {
        /* the default is the result on a miss: typed from the value column,
         * as get()'s is, and widened like any other float-slot store */
        type_t dv =
            xs.elem != NULL
                ? check_expr_expected(tc, node->items.items[2], *xs.elem)
                : check_expr(tc, node->items.items[2]);
        if (!assignable(dv, v)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "pop() default expects %s, got %s", tn(v), tn(dv));
            return v;
        }
        mark_widen(node->items.items[2], dv, v);
    }
    check_mutation_root(tc, node->items.items[0], node); /* mut dict */
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_POP);
    return v;
}

/* popitem(d) -> Tuple[K, V]: the last entry in insertion order. */
type_t
check_call_dict_popitem(tc_t *tc, const velo_ast_node_t *node)
{
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "popitem() takes no arguments");
        return scalar(TY_ANY);
    }
    type_t d = check_expr(tc, node->items.items[0]);
    if (d.kind != TY_DICT || d.key == NULL || d.elem == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "popitem() requires a dict, got %s", tn(d));
        return scalar(TY_ANY);
    }
    check_mutation_root(tc, node->items.items[0], node); /* mut dict */
    /* the pair's key, its value asked with it: a PAIR read-out */
    tc_key_readout(tc, node, d, 1, true);
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_POPITEM);
    return dict_popitem_type(tc, d);
}

/* The (key, value) pair type `d.popitem()` returns. */
type_t
dict_popitem_type(tc_t *tc, type_t d)
{
    const type_t *pair[2] = {intern(tc, deref_or_any(d.key)),
                             intern(tc, deref_or_any(d.elem))};
    if (pair[0] == NULL || pair[1] == NULL) {
        return scalar(TY_ANY);
    }
    return tuple_of_n(tc, pair, 2);
}
