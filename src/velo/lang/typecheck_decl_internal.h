/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl_internal.h
 * @brief Checker seam: the declaration-checking helpers shared by the
 * typecheck_decl*.c files.
 *
 * The extern and task helpers the typecheck_decl*.c files share: the
 * `@extern` / `@native` / export boundary rules (typecheck_decl_extern.c)
 * and task signatures and bodies (typecheck_decl_task.c). Map of the checker
 * seam: typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_DECL_INTERNAL_H
#define VELO_LANG_TYPECHECK_DECL_INTERNAL_H

#include <stdbool.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* Defined in typecheck_decl_extern.c. */
bool extern_scalar_spelled(const velo_ast_node_t *ty, type_t t, unsigned pos,
                           bool alias_ok);
void check_native_task(tc_t *tc, const velo_ast_node_t *task,
                       const tc_sig_t *sig);
void check_extern_task(tc_t *tc, const velo_ast_node_t *task,
                       const tc_sig_t *sig);
bool main_return_cannot_escape(type_t t);

/* Defined in typecheck_decl_task.c. */
void gen_body_reject_parks(tc_t *tc, const velo_ast_node_t *n,
                           const char *what);
const velo_ast_node_t *gen_elem_annotation(const velo_ast_node_t *decl);
bool check_generator_shape(tc_t *tc, const velo_ast_node_t *decl);
void adopt_return_types(tc_t *tc, const velo_ast_node_t *n, type_t ret);
void reject_unnamed_container_return(tc_t *tc, const velo_ast_node_t *decl,
                                     type_t ret, const char *what);
void check_definite_return(tc_t *tc, const velo_ast_node_t *decl,
                           const char *what, const velo_ast_node_t *body,
                           type_t ret);
bool type_opens_mono_struct(const type_t *t);

#endif /* VELO_LANG_TYPECHECK_DECL_INTERNAL_H */
