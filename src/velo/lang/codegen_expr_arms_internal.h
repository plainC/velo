/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_expr_arms_internal.h
 * @brief C backend seam: the arms of lower_native_expr across its files.
 *
 * Private to the codegen_expr*.c family; every other caller goes through
 * lower_native_expr (codegen_expr_internal.h). Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_EXPR_ARMS_INTERNAL_H
#define VELO_LANG_CODEGEN_EXPR_ARMS_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* Defined in codegen_expr.c. */
bool cg_fold_wrapped_int(const velo_ast_node_t *n, int64_t *out);

/* Defined in codegen_expr_aggregate.c. */
cx_node_t *emit_empty_set(cg_t *cg, const velo_ast_node_t *n);
cx_node_t *lower_expr_sequence_literal(cg_t *cg, uint16_t mod,
                                       const velo_ast_node_t *n);
cx_node_t *lower_expr_set_literal(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n);
cx_node_t *lower_expr_dict_literal(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *n);
cx_node_t *lower_expr_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
cx_node_t *lower_expr_slice(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* Defined in codegen_expr_binary.c. */
cx_node_t *lower_expr_binary(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* Defined in codegen_expr_call.c. */
cx_node_t *lower_expr_call(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* The tiers of lower_expr_call: each lowers the calls of one topic and returns
 * NULL for any other call. */

/* Defined in codegen_expr_tensor.c. */
cx_node_t *lower_call_tensor(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* Defined in codegen_expr_net.c. */
cx_node_t *lower_call_sockets(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
cx_node_t *lower_call_channels(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *n);

/* Defined in codegen_shared.c: a shared-collection builtin call (NULL when
 * @p n is not one), `d[k]` / `xs[i]` over the lowered @p base / @p key, the
 * key word of the lowered key @p val of node @p key (`k in d`'s too), and the
 * `d[k] [op]= v` / `del d[k]` / `xs[i] = v` statement. */
cx_node_t *lower_call_shared(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* Defined in codegen_served.c: a served Dict construction, or the op whose
 * statement emit_async_served_park lowers after its park (its answer); NULL
 * when @p n is neither. */
cx_node_t *lower_call_served(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* `xs[a:b]` on a shared List: the window of one snapshot; NULL when @p n is
 * not that shape. */
cx_node_t *lower_shared_list_slice(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *n);
/* `v in xs` over a shared List's one snapshot
 * (velo_lang_shared_list_in_handle), searched in place with an early stop; NULL
 * when @p n is not that shape. */
cx_node_t *lower_shared_list_has(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *n);
cx_node_t *lower_shared_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                              cx_node_t *base, cx_node_t *key);
cx_node_t *lower_shared_key(cg_t *cg, const velo_ast_node_t *key,
                            cx_node_t *val);
cx_node_t *lower_shared_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* `with d.transaction():` (codegen_shared.c). */
cx_node_t *lower_shared_txn(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* Defined in codegen_expr_builtin.c. */
cx_node_t *lower_call_copies(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
cx_node_t *lower_call_file_reads(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *n);
cx_node_t *lower_call_text(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
cx_node_t *lower_call_dict_reads(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *n);
cx_node_t *lower_call_file_handles(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *n);
cx_node_t *lower_call_collections(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n);
/* Defined in codegen_expr_keyed.c: the removing Set and Dict methods (NULL
 * when @p n is not one) and their gate. */
cx_node_t *lower_call_keyed_removers(cg_t *cg, uint16_t mod,
                                     const velo_ast_node_t *n);
cx_node_t *lower_call_strings(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
cx_node_t *lower_call_conversions(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n);
cx_node_t *lower_call_math(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

#endif /* VELO_LANG_CODEGEN_EXPR_ARMS_INTERNAL_H */
