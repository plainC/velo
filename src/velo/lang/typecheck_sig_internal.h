/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_sig_internal.h
 * @brief Checker seam: the signature-call helpers shared by the
 * typecheck_sig*.c files.
 *
 * What the three files call across: constants, constructors and `@native`
 * calls (typecheck_sig.c), the generic instantiation records and type-shape
 * comparisons (typecheck_sig_inst.c), and the task-signature call binding,
 * method rewrites and generic-instantiation calls (typecheck_sig_call.c).
 */

#ifndef VELO_LANG_TYPECHECK_SIG_INTERNAL_H
#define VELO_LANG_TYPECHECK_SIG_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* Defined in typecheck_sig.c. */
bool arg_awaits_binding(const tc_t *tc, const velo_ast_node_t *a, int depth);
bool deferred_arg_ready(const velo_ast_node_t *a, const type_t *pt);

/* Defined in typecheck_sig_inst.c. */
bool type_holds_func_over_param(tc_t *tc, const type_t *t,
                                const velo_ast_node_t **seen, int *nseen);
int inst_tuple(const velo_ast_node_t *decl, const tvar_binding_t *b, int nb,
               const int64_t *vals, const bool *vset, tc_garg_t *tuple);
void record_call_site(tc_t *tc, velo_ast_node_t *call,
                      const velo_ast_node_t *decl, const tc_garg_t *tuple,
                      int nt);
void record_task_inst(tc_t *tc, const velo_ast_node_t *decl,
                      const tc_garg_t *tuple, int nt,
                      const velo_ast_node_t *site);
void record_dim_occurrences(type_t pat, type_t arg, int param,
                            const velo_ast_node_t *at, tc_dimocc_t *occ,
                            int *nocc);
type_t subst_dims(type_t t, const int64_t *vals, const bool *vset);
bool resolve_value_gargs(tc_t *tc, const velo_ast_node_t *node,
                         const tc_sig_t *sig, const tc_garg_t *explicit_args,
                         int nexplicit, const tc_dimocc_t *occ, int nocc,
                         int64_t *vals, bool *vset);
void check_extern_const_narrowing(tc_t *tc, const velo_ast_node_t *decl,
                                  const velo_bind_result_t *res);

#endif /* VELO_LANG_TYPECHECK_SIG_INTERNAL_H */
