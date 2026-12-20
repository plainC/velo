/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_errunion.h
 * @brief Checker seam: the error-union rules shared across the checker's TUs
 * (a fallible result `T ! E1 | E2`, docs/lang/error-model.md).
 *
 * Private to the checker's TUs, like typecheck_internal.h (whose types every
 * declaration here uses); never included from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_ERRUNION_H
#define VELO_LANG_TYPECHECK_ERRUNION_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* (typecheck_annot.c) Can ok half @p ok hold the error struct @p edecl (the
 * error itself, a sum naming it, a protocol it satisfies, or an optional of
 * one)? Such a union is refused: a result could not tell its halves apart.
 * Read where a union is written and where a generic fallible task is
 * instantiated (check_task_sig_call). */
bool errunion_ok_holds_error(type_t ok, const velo_ast_node_t *edecl);
/* (typecheck_annot.c) The synthesized sum naming a multi-error union's error
 * set @p edecls (2..8 error struct decls); NULL on failure (tc->failed). */
const velo_ast_node_t *errunion_sum_decl(tc_t *tc, const velo_ast_node_t *at,
                                         const velo_ast_node_t **edecls,
                                         size_t ne);
/* Defined in typecheck_annot.c. */
bool eu_errs_subset(const velo_ast_node_t *sub, const velo_ast_node_t *sup);
const velo_ast_node_t *ambient_error_decl(tc_t *tc, const velo_ast_node_t *at,
                                          const char *name, const char *f0name);

/* (typecheck_types_diag.c) Is @p from one of error union @p to's errors (its
 * error struct, a member of its synthesized error sum, or that sum)? A stored
 * result may hold one; a `return` may not. */
bool errunion_holds_error(type_t from, type_t to);

/* Defined in typecheck_sig.c. */
/* Does @p t hold an error union at any depth (a function type's parameters
 * and return included)? No type parameter may be bound to one. */
bool type_holds_errunion(const type_t *t, int depth);
bool type_renders_errunion(type_t t);
bool type_holds_fallible_future(type_t t);
type_t native_ret_eu(tc_t *tc, const velo_ast_node_t *at, ty_kind_t ok,
                     const char *ename, const char *ef0);
/* native_ret_eu over any ok type @p ok (a channel's element for a timed
 * recv), not only a scalar kind. Defined in typecheck_sig.c. */
type_t native_ret_eu_of(tc_t *tc, const velo_ast_node_t *at, type_t ok,
                        const char *ename, const char *ef0);

/* Defined in typecheck_stmt_assign.c: the fallible-spawn handles no read of
 * their name mentions, once the program is folded. */
void tc_check_spawn_handles(tc_t *tc);

/* `await h ! TaskFault` (@p node: the AWAIT, or a select CASE's TYPE node
 * `TaskFault`; the future @p f already checked): the child's result with the
 * prelude's TaskFault added to its error set. Only on a CONTAINED future: in
 * a plain Domain the child's fault has already cancelled its siblings and
 * the join re-raises it. The decl rides @p node's named_decl for the
 * backends. Defined in typecheck_expr_errors.c. */
type_t await_fault_view(tc_t *tc, const velo_ast_node_t *node, type_t f);

/* The postfix `e !` (@p node: the TRYPROP): check the operand, require an
 * error union and a fallible enclosing task whose error set covers it, then
 * leave through the error exit; the ok type. Defined in
 * typecheck_expr_errors.c. */
type_t check_expr_tryprop(tc_t *tc, const velo_ast_node_t *node);

#endif /* VELO_LANG_TYPECHECK_ERRUNION_H */
