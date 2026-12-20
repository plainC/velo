/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_bind.h
 * @brief Binding a call's arguments to a callee's parameters (velo/lang/ast.h
 * includes it).
 */
#ifndef VELO_LANG_AST_BIND_H
#define VELO_LANG_AST_BIND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/lang_limits.h"

/** Upper bound on a call's bound fixed params / collected *args / **kwargs
 *  (bounds the @ref velo_bind_result_t scratch arrays). */
#define VELO_AST_BIND_MAX 32
_Static_assert(VELO_AST_BIND_MAX >= VELO_LANG_LIMIT_METHOD_PARAMS,
               "a bound call holds every parameter the checker admits");

/**
 * @brief The result of binding a call's arguments to a callee's parameters.
 *
 * @c fixed holds the bound expression for each of the callee's ordinary
 * parameters, in positional order (a supplied argument or the parameter's
 * default). If the callee declares a `*args` parameter (@c vararg_param), the
 * extra positional arguments are collected in @c extra_pos; if it declares a
 * `**kwargs` parameter (@c kwargs_param), the unmatched keyword arguments (the
 * VELO_AST_KWARG nodes, name + value) are collected in @c extra_kw. All node
 * pointers are borrowed from the AST.
 */
typedef struct velo_bind_result {
    const velo_ast_node_t *fixed[VELO_AST_BIND_MAX];
    int nfixed; /**< Entries of @c fixed: one per ordinary parameter, in
               declaration order (an out parameter's entry is NULL). */
    const velo_ast_node_t *extra_pos[VELO_AST_BIND_MAX];
    int nextra_pos; /**< Entries of @c extra_pos; 0 without a `*args`. */
    const velo_ast_node_t *extra_kw[VELO_AST_BIND_MAX];
    int nextra_kw; /**< Entries of @c extra_kw; 0 without a `**kwargs`. */
    const velo_ast_node_t *vararg_param; /**< the `*args` PARAM, or NULL. */
    const velo_ast_node_t *kwargs_param; /**< the `**kwargs` PARAM, or NULL. */
    /** Where each entry was WRITTEN: its index in the call's items, or -1
     *  for a default (and an out parameter's NULL entry). */
    int16_t fixed_src[VELO_AST_BIND_MAX];
    int16_t extra_pos_src[VELO_AST_BIND_MAX]; /**< as @c fixed_src */
    int16_t extra_kw_src[VELO_AST_BIND_MAX];  /**< as @c fixed_src */
    int ncall; /**< the call's item count (the defaults rank after it) */
} velo_bind_result_t;

/** Upper bound on a bound call's evaluation units (@ref
 *  velo_ast_bind_eval_order). */
#define VELO_AST_BIND_UNITS (3 * VELO_AST_BIND_MAX)

/**
 * @brief Resolve a call's arguments against a callee's parameters.
 *
 * Matches @p call's arguments (positional expressions, then VELO_AST_KWARG
 * `name=value` keyword args) against @p decl's parameters
 * (@c items[first_param..]; each a VELO_AST_PARAM with a name, an optional
 * default in @c b, and a kind in @c aux), filling @p res: each ordinary
 * parameter gets a bound argument or its default; extra positional args go to a
 * `*args` parameter and extra keyword args to a `**kwargs` parameter (an error
 * without one). @p first_param skips leading params (provisioned for a method's
 * `self` = 1; task and spawn calls pass 0). @p max_args caps the callee's
 * resulting parameter count (fixed + `*args` + `**kwargs`) — the caller's
 * per-call argument-buffer capacity — so a consumer can copy the result into a
 * fixed-size array without its own bounds check.
 *
 * @return 0 on success, or -1 on an arity/keyword error (too many positionals,
 * a positional after a keyword, an unknown or duplicated keyword, a missing
 *   required argument, or more parameters than @p max_args), writing a message
 *   into @p errbuf and the offending node (or @p call) into @p at.
 */
int velo_ast_bind_call(const velo_ast_node_t *call, const velo_ast_node_t *decl,
                       size_t first_param, size_t max_args,
                       velo_bind_result_t *res, char *errbuf, size_t errsz,
                       const velo_ast_node_t **at);

/**
 * @brief Whether evaluating @p n can neither have an effect nor observe one:
 *        a literal or a plain name. Such an argument needs no temp to keep
 *        its place in the evaluation order (@ref velo_ast_bind_eval_order).
 *        A KWARG node answers for its value.
 */
bool velo_ast_arg_is_inert(const velo_ast_node_t *n);

/**
 * @brief The order a bound call evaluates its arguments in: every WRITTEN
 *        argument left to right as written, then each omitted parameter's
 *        default in parameter order (docs/lang/README.md, "Optional
 *        parameters + keyword arguments").
 *
 * A UNIT numbers one entry of @p res in the order a backend lays the
 * arguments out: @c fixed[0..nfixed), then @c extra_pos, then @c extra_kw
 * (an out parameter's NULL entry is no unit). Writes the units in
 * evaluation order into @p order and returns their count. Sets @p *reorder
 * when evaluating in layout order would be observably different: two units
 * the orders swap where neither is inert (@ref velo_ast_arg_is_inert). Only
 * then must a backend evaluate ahead into temps; otherwise the layout order
 * is the evaluation order as far as any program can tell.
 */
int velo_ast_bind_eval_order(const velo_bind_result_t *res,
                             int order[VELO_AST_BIND_UNITS], bool *reorder);

/**
 * @brief Which copied arguments of a task-crossing call would see a later
 *        argument's effect if copied where @p order puts them.
 *
 * A spawn argument's value is fixed when it is evaluated: the child's copy
 * of a by-reference argument is taken there, so a later argument's effect on
 * the same object does not reach it. A sync call to an async task shares its
 * arguments as any call does, so a stand-in copy is taken after every
 * argument has run. A backend that copies in some other order asks this with
 * the order it copies in: a copy there is observably misplaced only when a
 * unit after it could change an object: a written argument that may run user
 * code (a call, an await, an operator over a struct's dunders; a name, a
 * literal, a field read or arithmetic over plain values may not). An omitted
 * default names none of the caller's objects. @p order holds @p n units (@ref
 * velo_ast_bind_eval_order's numbering); @p copied[u] says whether unit @p u
 * crosses by copy. Sets @p shows[u] for each copied unit some non-inert unit
 * follows in @p order, clears the rest, and returns whether any is set.
 */
bool velo_ast_bind_copy_shows(const velo_bind_result_t *res,
                              const int order[VELO_AST_BIND_UNITS], int n,
                              const bool copied[VELO_AST_BIND_UNITS],
                              bool shows[VELO_AST_BIND_UNITS]);

/**
 * @brief Whether copying each argument in layout order (unit number order)
 *        would put a copy on the other side of an effect than evaluation
 *        order @p order does: some copied unit and some unit that could
 *        have an effect (as for @ref velo_ast_bind_copy_shows) are ordered
 *        differently by the two. A backend that takes each copy where it
 *        evaluates the argument must then evaluate in @p order.
 */
bool velo_ast_bind_copy_moves(const velo_bind_result_t *res,
                              const int order[VELO_AST_BIND_UNITS], int n,
                              const bool copied[VELO_AST_BIND_UNITS]);

/**
 * @brief Whether a builtin's keyword values @p vals, @p n of them in the order
 *        the builtin lays them out (NULL where absent), each the value of a
 *        KWARG item of @p call, would be observably reordered by evaluating
 *        them in that order rather than as written: the rule of @ref
 *        velo_ast_bind_eval_order for a call with no binding (print's sep=,
 *        end=, file=, flush=).
 */
bool velo_ast_kw_values_reorder(const velo_ast_node_t *call,
                                const velo_ast_node_t *const *vals, size_t n);

/**
 * @brief The node of unit @p u (@ref velo_ast_bind_eval_order): a fixed
 *        entry, a `*args` extra, or a `**kwargs` extra's KWARG node.
 */
const velo_ast_node_t *velo_ast_bind_unit(const velo_bind_result_t *res, int u);

#endif /* VELO_LANG_AST_BIND_H */
