/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl.h
 * @brief Checker seam (typecheck_decl.c, typecheck_decl_task.c,
 * typecheck_decl_extern.c, typecheck_decl_struct.c): monomorphization, task
 * signatures, the boundary rules and struct declarations.
 *
 * Private to the checker's TUs, like typecheck_internal.h (whose types every
 * declaration here uses); never included from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_DECL_H
#define VELO_LANG_TYPECHECK_DECL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h" /* velo_token_kind_t */
#include "velo/lang/typecheck_internal.h"

/* ---- (defined in typecheck_decl.c and its satellites) ------------------- */

bool tc_task_is_generic(const velo_ast_node_t *decl);

bool struct_table_append(tc_t *tc, const velo_ast_node_t *sd);

void monomorphize(tc_t *tc, velo_ast_node_t *program);

void retarget_calls(tc_t *tc, velo_ast_node_t *program);

void retarget_struct_uses(tc_t *tc, velo_ast_node_t *program);

bool desc_type_same(const type_t *a, const type_t *b);

void normalize_struct_monos(tc_t *tc);

void repoint_struct_rtypes(tc_t *tc, const velo_ast_node_t *n);

void reannotate_method_calls(const velo_ast_node_t *program,
                             const velo_ast_node_t *n);

void drop_generics(velo_ast_node_t *program);

void drop_macro_decls(velo_ast_node_t *program);

bool generic_mentioned_outside(const velo_ast_node_t *program,
                               const velo_ast_node_t *decl);

const velo_ast_node_t *find_import_of(const velo_ast_node_t *program,
                                      const velo_ast_node_t *decl);

void drop_unused_refine_ctors(tc_t *tc);

int build_task_sig(tc_t *tc, const velo_ast_node_t *decl);

bool extern_fixed_width_type(const velo_ast_node_t *ty, type_t *out);

bool entry_args_param_ok(const velo_ast_node_t *decl, const tc_sig_t *sig);
bool tc_check_module_task(tc_t *tc, const velo_ast_node_t *decl,
                          const tc_sig_t *sig);

void check_export_task(tc_t *tc, const velo_ast_node_t *task);
bool tc_check_test_task(tc_t *tc, const velo_ast_node_t *decl,
                        const tc_sig_t *sig);

void check_task(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig);

/** fail on a repeated name among @p n parameters / type
 * parameters (@p what says which), naming both 1-based positions. */
void check_unique_names(tc_t *tc, const velo_ast_node_t *owner,
                        const velo_ast_node_t *const *items, size_t n,
                        const char *what);

bool has_extern_attr(const velo_ast_node_t *decl);

const velo_ast_node_t *enum_member_string(const velo_ast_node_t *mem);

/* (typecheck_decl_struct.c): ONE dunder table (g_dunders) derives all of
 * these and the file-static method_is_dunder (= every implicitly dispatched
 * method name, read only by check_method). method_is_readonly_dunder = all but
 * `__setitem__`; method_is_nowait_dunder = the rows that may not
 * suspend; method_has_dunder_contract = the annotation-required
 * subset (not `__neg__`/
 * `__setitem__`); dunder_of_binop = the operator column; dunder_is_dispatched
 * = membership by name (build_dunder_call's assert). */
bool method_is_readonly_dunder(const velo_ast_node_t *m);
/* (typecheck_decl_struct.c): `mut self`, or `__setitem__`. */
bool method_mutates_receiver(const velo_ast_node_t *m);
bool method_is_nowait_dunder(const velo_ast_node_t *m);
bool method_has_dunder_contract(const velo_ast_node_t *m);
const char *dunder_of_binop(velo_token_kind_t op);
bool dunder_is_dispatched(const char *name, size_t len);

void check_struct_fields(tc_t *tc, const velo_ast_node_t *sd);

void check_method(tc_t *tc, const velo_ast_node_t *sdecl,
                  const velo_ast_node_t *m);

/** Refuse a method or protocol slot named `copy` or `deepcopy` ; defined in
 * typecheck_decl_struct.c. */
void tc_check_method_name_not_copy(tc_t *tc, const velo_ast_node_t *m);

#endif /* VELO_LANG_TYPECHECK_DECL_H */
