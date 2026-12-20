/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file astvalue_internal.h
 * @brief Marshalling seam: the field accessors and builders shared by the
 * reflect and reify halves of the `ast` bridge.
 *
 * The typed accessors over a curated struct's slots, the value builders and
 * the module-path helpers (astvalue.c), which astvalue_reflect.c
 * (velo_ast_node_t -> `ast` values) and astvalue_reify.c (`ast` values ->
 * velo_ast_node_t) both call. The public contract is astvalue.h.
 */

#ifndef VELO_LANG_ASTVALUE_INTERNAL_H
#define VELO_LANG_ASTVALUE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"

/* The element stamps of the curated lists: `List[Expr]` /
 * `List[Stmt]` hold a SUM (a cell kind), every other curated list
 * (`List[Type]`, `List[Field]`, `List[Param]`, `List[Meta]`, `List[KwArg]`,
 * `List[SourcePos]`, `List[TaskDecl]`) an ordinary STRUCT. */
#define ASTVAL_LIST_OF_SUM VELO_LT_SUM
#define ASTVAL_LIST_OF_STRUCT VELO_LT_STRUCT

/* Defined in astvalue.c. */
velo_astvalue_kind_t astval_decl_lookup(const velo_astvalue_decls_t *decls,
                                        const velo_ast_node_t *decl);
int64_t astval_opaque_register(velo_astvalue_ctx_t *ctx,
                               const velo_ast_node_t *node);
const velo_ast_node_t *astval_opaque_resolve(const velo_astvalue_ctx_t *ctx,
                                             int64_t handle);
int64_t astval_binop_from_token(velo_token_kind_t op);
int64_t astval_unop_from_token(velo_token_kind_t op);
velo_token_kind_t astval_token_from_binop(int64_t ordinal);
velo_token_kind_t astval_token_from_unop(int64_t ordinal);
velo_token_kind_t astval_token_from_assignop(int64_t ordinal);
int64_t astval_assignop_from_token(velo_token_kind_t op);
velo_astvalue_kind_t astval_text_literal_astval(velo_ast_kind_t k);
velo_ast_kind_t astval_ast_kind_from_text_literal(velo_astvalue_kind_t k);
struct velo_lang_string *astval_fget_str(const struct velo_lang_struct *s,
                                         size_t i);
int64_t astval_fget_int(const struct velo_lang_struct *s, size_t i);
bool astval_fget_bool(const struct velo_lang_struct *s, size_t i);
struct velo_lang_list *astval_fget_list(const struct velo_lang_struct *s,
                                        size_t i);
struct velo_lang_struct *astval_fget_struct(const struct velo_lang_struct *s,
                                            size_t i);
velo_lang_cell_t astval_fget_sum(const struct velo_lang_struct *s, size_t i);
void astval_fset_str(struct velo_lang_struct *s, size_t i,
                     struct velo_lang_string *v);
void astval_fset_int(struct velo_lang_struct *s, size_t i, int64_t v);
void astval_fset_bool(struct velo_lang_struct *s, size_t i, bool v);
void astval_fset_list(struct velo_lang_struct *s, size_t i,
                      struct velo_lang_list *v);
void astval_fset_struct(struct velo_lang_struct *s, size_t i,
                        struct velo_lang_struct *v);
void astval_fset_sum(struct velo_lang_struct *s, size_t i, velo_lang_cell_t v);
velo_lang_cell_t astval_sum_of(struct velo_lang_struct *s);
struct velo_lang_struct *astval_sum_struct(velo_lang_cell_t c);
struct velo_lang_struct *astval_list_struct_at(const struct velo_lang_list *l,
                                               size_t i);
bool astval_mk_struct_value(struct velo_lang_struct_pool *spool,
                            const velo_astvalue_decls_t *decls,
                            velo_astvalue_kind_t kind, size_t nfields,
                            struct velo_lang_struct **out);
bool astval_mk_str_value(struct velo_lang_string_pool *strpool,
                         const char *bytes, size_t len,
                         struct velo_lang_string **out);
bool astval_mk_empty_list_value(struct velo_lang_list_pool *lpool,
                                velo_lang_type_kind_t elem_kind,
                                struct velo_lang_list **out);
uint16_t astval_mod_id_from_path(const velo_ast_node_t *owner_program,
                                 const char *path, size_t len);
bool astval_reflect_pos(velo_astvalue_ctx_t *ctx,
                        const velo_astvalue_decls_t *decls,
                        struct velo_lang_struct_pool *spool,
                        struct velo_lang_list_pool *lpool,
                        struct velo_lang_string_pool *strpool,
                        const velo_ast_node_t *node,
                        struct velo_lang_list **out);
bool astval_mk_struct_value_pos(
    velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
    struct velo_lang_struct_pool *spool, struct velo_lang_list_pool *lpool,
    struct velo_lang_string_pool *strpool, const velo_ast_node_t *node,
    velo_astvalue_kind_t kind, size_t nfields, struct velo_lang_struct **out);

#endif /* VELO_LANG_ASTVALUE_INTERNAL_H */
