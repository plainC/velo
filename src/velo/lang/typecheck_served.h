/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_served.h
 * @brief The checker's `served Dict[K, V]` (typecheck_served.c): the
 *        annotation, the construction and the rewrite of every op into a
 *        flagged call of a reserved name.
 */
#ifndef VELO_LANG_TYPECHECK_SERVED_H
#define VELO_LANG_TYPECHECK_SERVED_H

#include <stdbool.h>

#include "velo/lang/typecheck_internal.h"

/* The type a `served`-qualified TYPE node names, or TY_ANY after a refusal. */
type_t tc_served_annotation(tc_t *tc, const velo_ast_node_t *type_node);

/* `{}` in a slot of the served type @p expected: a new handle (the node is
 * rewritten to a pinned `served()` call). False when @p node is not one. */
bool tc_served_ctor_expected(tc_t *tc, const velo_ast_node_t *node,
                             type_t expected, type_t *out);

/* The explicit construction (a `served` TYPE callee) or a rewritten op (a
 * reserved callee name): checked, the result in @p out. False when
 * @p node is neither. */
bool tc_served_call(tc_t *tc, const velo_ast_node_t *node, type_t *out);

/* `d[k]` read, @p base the served Dict's type and @p idx the key's (both
 * already checked): rewritten to the get call, its result returned. */
type_t tc_served_index(tc_t *tc, const velo_ast_node_t *node, type_t base,
                       type_t idx);

/* `d[k] = v` / `d[k] op= v`, @p xs the handle's type (checked): the
 * statement becomes the set / update call statement. */
void tc_served_assign(tc_t *tc, velo_ast_node_t *stmt, type_t xs);

/* `del d[k]`, @p base the handle's type (checked). */
void tc_served_del(tc_t *tc, velo_ast_node_t *stmt, type_t base);

/* `k in d`, @p l the key's type and @p r the handle's (both checked). */
type_t tc_served_in(tc_t *tc, const velo_ast_node_t *node, type_t l, type_t r);

/* `len(d)` with @p a its operand's type (checked): true when @p a is a
 * served Dict, the call then renamed to the reserved len. */
bool tc_served_len(tc_t *tc, const velo_ast_node_t *node, type_t a);

/* A method call on a served Dict: `get(k, default)`, everything else
 * refused by name. */
type_t tc_served_method(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee, type_t recv);

#endif /* VELO_LANG_TYPECHECK_SERVED_H */
