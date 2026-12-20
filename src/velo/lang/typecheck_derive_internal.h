/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_internal.h
 * @brief Checker seam: the `@derive` synthesis helpers shared by the
 * typecheck_derive*.c files.
 *
 * The AST-building combinators and the few helpers the `@derive` families
 * call across files: the primitives and the `__str__` / `__eq__` / `__hash__`
 * synthesis (typecheck_derive.c), `@derive[iter]` (typecheck_derive_iter.c),
 * the parallel-for desugar (typecheck_derive_pfor.c) and refinement
 * constructors and conversions (typecheck_derive_refine.c). Map of the
 * checker seam: typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_DERIVE_INTERNAL_H
#define VELO_LANG_TYPECHECK_DERIVE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h"

/* Defined in typecheck_derive.c. */
velo_ast_node_t *derive_node(velo_ast_kind_t kind, const velo_ast_node_t *at);
velo_ast_node_t *derive_string(tc_t *tc, const velo_ast_node_t *at,
                               const char *raw, size_t raw_len);
velo_ast_node_t *derive_string3(tc_t *tc, const velo_ast_node_t *at,
                                const char *a, size_t alen, const char *b,
                                size_t blen, const char *c, size_t clen);
velo_ast_node_t *derive_field_access(const velo_ast_node_t *at,
                                     const char *recv_lex, uint32_t recv_len,
                                     const velo_ast_node_t *field);
velo_ast_node_t *derive_struct_type(const velo_ast_node_t *at,
                                    const velo_ast_node_t *sdecl);
velo_ast_node_t *derive_ident(const velo_ast_node_t *at, const char *lex,
                              uint32_t len);
velo_ast_node_t *derive_int(tc_t *tc, const velo_ast_node_t *at,
                            long long value);
velo_ast_node_t *derive_bin(const velo_ast_node_t *at, velo_token_kind_t op,
                            velo_ast_node_t *a, velo_ast_node_t *b);
velo_ast_node_t *derive_unary(const velo_ast_node_t *at, velo_token_kind_t op,
                              velo_ast_node_t *a);
velo_ast_node_t *derive_index(const velo_ast_node_t *at, velo_ast_node_t *base,
                              velo_ast_node_t *idx);
velo_ast_node_t *derive_index2(const velo_ast_node_t *at, velo_ast_node_t *base,
                               velo_ast_node_t *idx0, velo_ast_node_t *idx1);
velo_ast_node_t *derive_assign(const velo_ast_node_t *at,
                               velo_ast_node_t *target, velo_ast_node_t *value);
velo_ast_node_t *derive_call1(const velo_ast_node_t *at, const char *fn_lex,
                              uint32_t fn_len, velo_ast_node_t *arg, bool pin);
velo_ast_node_t *derive_builtin_call(const velo_ast_node_t *at,
                                     const char *fn_lex, uint32_t fn_len,
                                     velo_ast_node_t *arg);
velo_ast_node_t *derive_while(const velo_ast_node_t *at, velo_ast_node_t *cond,
                              velo_ast_node_t *body);
velo_ast_node_t *derive_if(const velo_ast_node_t *at, velo_ast_node_t *cond,
                           velo_ast_node_t *then_blk, velo_ast_node_t *else_blk,
                           bool has_else);
velo_ast_node_t *derive_let(const velo_ast_node_t *at, const char *name_lex,
                            uint32_t name_len, velo_ast_node_t *type,
                            velo_ast_node_t *init, bool is_mut);
velo_ast_node_t *derive_list_type(const velo_ast_node_t *at,
                                  const char *list_lex, velo_ast_node_t *elem);
velo_ast_node_t *derive_empty_list(const velo_ast_node_t *at);
velo_ast_node_t *derive_expr_stmt(const velo_ast_node_t *at,
                                  velo_ast_node_t *expr);
velo_ast_node_t *derive_return(const velo_ast_node_t *at,
                               velo_ast_node_t *expr);
bool derive_stmt(velo_ast_node_t *block, velo_ast_node_t *stmt);

/* Defined in typecheck_derive_json.c: `@derive[json]` on struct @p sdecl, on
 * enum @p edecl (its derive @p mask, for `@flags`), on sum @p sumdecl. */
velo_error_code_t synthesize_json_struct(tc_t *tc, velo_ast_node_t *sdecl);
velo_error_code_t synthesize_json_enum(tc_t *tc, velo_ast_node_t *edecl,
                                       uint32_t mask);
velo_error_code_t synthesize_json_sum(tc_t *tc, velo_ast_node_t *sumdecl);

/* Defined in typecheck_derive_toml.c: `@derive[toml]` on struct @p sdecl, on
 * enum @p edecl (its derive @p mask, for `@flags`), on sum @p sumdecl. */
velo_error_code_t synthesize_toml_struct(tc_t *tc, velo_ast_node_t *sdecl);
velo_error_code_t synthesize_toml_enum(tc_t *tc, velo_ast_node_t *edecl,
                                       uint32_t mask);
velo_error_code_t synthesize_toml_sum(tc_t *tc, velo_ast_node_t *sumdecl);

/* Defined in typecheck_derive_csv.c: `@derive[csv]` on struct @p sdecl, on
 * enum @p edecl (its derive @p mask, for `@flags` and a str enum). */
velo_error_code_t synthesize_csv_struct(tc_t *tc, velo_ast_node_t *sdecl);
velo_error_code_t synthesize_csv_enum(tc_t *tc, velo_ast_node_t *edecl,
                                      uint32_t mask);

/* Defined in typecheck_derive_iter.c. */
bool iter_edges_ok(tc_t *tc, const velo_ast_node_t *sdecl,
                   const velo_ast_node_t *edges);
velo_error_code_t synthesize_iter_method(tc_t *tc, velo_ast_node_t *sdecl,
                                         bool postorder, bool graph, bool bfs);

/* Enum iteration (typecheck_derive_enum_of.c): the enum a bare `E` / `mod.E`
 * in an iterable position names, or NULL; and the rewrite of that slot into
 * the list literal of the members `for m in E` visits. */
const velo_ast_node_t *enum_iterable_target(tc_t *tc, const velo_ast_node_t *n);
bool enum_iterable_rewrite(tc_t *tc, velo_ast_node_t **slot,
                           const velo_ast_node_t *ed);

/* Mark every enum @p t holds rendered (velo_ast_node_t.rendered): @p t is the
 * type of a `print` / `str` argument (typecheck_derive_enum_of.c). */
void enum_mark_rendered(type_t t);

/* The default enum text's tail (typecheck_derive_enum_of.c): appended to the
 * minted name task's body after its exact-member arms, it renders a value
 * that names no member (@p ident: its `.name`, without the `<Enum>.`
 * prefix, "" when nothing names it). false on OOM (nothing reported). */
bool enum_default_text_tail(tc_t *tc, const velo_ast_node_t *ed,
                            velo_ast_node_t *body, const char *v_lex,
                            bool ident);

/* `c.name` / `c.value` on an enum value (typecheck_derive_enum_of.c): whether
 * @p attr is one (an enum member or method of that name wins), and its
 * check, which rewrites @p node into the call that reads it. */
bool enum_name_value_attr(const velo_ast_node_t *ed,
                          const velo_ast_node_t *attr);
type_t check_enum_name_value(tc_t *tc, velo_ast_node_t *node,
                             const velo_ast_node_t *ed);

#endif /* VELO_LANG_TYPECHECK_DERIVE_INTERNAL_H */
