/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_bulk_internal.h
 * @brief The checker's seam for the Set algebra (typecheck_set_bulk.c): the
 *        operator, augmented and call forms all become ONE call kind,
 *        VELO_AST_CALL_BUILTIN_SET_BULK (velo/lang/set_bulk.h names it).
 *        Private to the checker's `*.c` files.
 */
#ifndef VELO_LANG_TYPECHECK_BULK_INTERNAL_H
#define VELO_LANG_TYPECHECK_BULK_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"              /* velo_token_kind_t */
#include "velo/lang/typecheck_internal.h" /* tc_t, type_t */

/** `a | b`, `a & b`, `a - b`, `a ^ b` with a Set operand (@p l, @p r
 *  already checked): refused unless both are Sets of one element type, else
 *  rewritten to the call `union(a, b)` (...) and checked as one. */
type_t tc_set_bulk_binary(tc_t *tc, velo_ast_node_t *node, type_t l, type_t r);

/** The right operand @p b of the binary @p op with the left operand's type
 *  @p l: against @p l (a shared one's plain twin) when @p op is a Set or Dict
 *  operator on a Set or Dict, as the in-place and method forms check their
 *  source, so `d | {"e": Circle(5)}` types the literal as d's type; else
 *  check_expr's. */
type_t tc_set_bulk_operand(tc_t *tc, velo_token_kind_t op, type_t l,
                           const velo_ast_node_t *b);

/** `t |= e` (and `&=` `-=` `^=`): when @p stmt's target is a Set, refuse or
 *  rewrite the statement to the call statement `update(t, e)` (...) and
 *  return true; false leaves @p stmt to the numeric rules. */
bool tc_set_bulk_aug(tc_t *tc, velo_ast_node_t *stmt);

/** `xs + ys` / `xs * n` / `n * xs` over a List: refuse a mixed element type, or
 *  rewrite @p node in place to the flagged call of the reserved callee names
 *  (VELO_NAT_LIST_CONCAT ...), whose result is a fresh List. */
type_t tc_list_binary(tc_t *tc, velo_ast_node_t *node, type_t l, type_t r);

/** `xs += ys` / `xs *= n` on a List target: rewrite @p stmt to the call
 *  statement `extend(xs, ys)` / the in-place repeat and return true; false
 *  leaves @p stmt to the numeric rules. */
bool tc_list_aug(tc_t *tc, velo_ast_node_t *stmt);

/** The free form of the list operators a rewrite produced (@p node->flag), or
 *  sets *@p handled when @p callee names one. */
type_t tc_list_ops_call(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee, bool *handled);

/** The free form `union(a, b)` (...) a rewrite produced (@p node->flag), or
 *  NULL-handled: sets *@p handled when @p callee names the Set algebra. */
type_t tc_set_bulk_call(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee, bool shadowed,
                        bool *handled);

/** The hint closing "cannot assign @p from to '<target>' of type @p to",
 *  in @p buf: for a non-mutating op @p rhs reading the shared slot
 *  @p target itself (`d = d | o`), the in-place form that updates it in one
 *  commit; else protocol_receiver_hint's. */
const char *tc_set_bulk_assign_hint(const velo_ast_node_t *rhs,
                                    const velo_ast_node_t *target, type_t from,
                                    type_t to, char *buf, size_t cap);

#endif /* VELO_LANG_TYPECHECK_BULK_INTERNAL_H */
