/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_refusal_walk_internal.h
 * @brief C backend seam between the boundary-copy walk and the refusal walk.
 *
 * codegen_native_boundary.c owns the copy walk and the refusal mode it reads;
 * codegen_refusal_walk.c asks that walk under a mode (DEC-ND-6). The entry
 * points the emitters call stay in codegen_copy_internal.h. Map of every
 * seam: codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_REFUSAL_WALK_INTERNAL_H
#define VELO_LANG_CODEGEN_REFUSAL_WALK_INTERNAL_H

#include <stdbool.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* The copy walk's refusal mode. @c handles: a File / Socket field is carried
 * bitwise (its value is refused before the copy); @c edge: the edge under
 * query delivers the refusal (cg_refuse_edge_set); @c conduits: with
 * @c handles, a Chan / shared / served field is carried bitwise too. */
typedef struct {
    bool handles;
    bool edge;
    bool conduits;
} cg_refuse_walk_t;

/* The refusal mode the copy walk runs under now. */
cg_refuse_walk_t cg_refuse_walk_get(void);
/* Set the copy walk's refusal mode; returns the previous one to restore. */
cg_refuse_walk_t cg_refuse_walk_set(cg_refuse_walk_t mode);
/* Does the edge under query also reject the conduits
 * (cg_refuse_conduits_set)? */
bool cg_refuse_edge_conduits(void);
/* True if @p node already appears in the cycle-guard stack
 * @p path[0..depth). */
bool path_contains(const velo_ast_node_t **path, int depth,
                   const velo_ast_node_t *node);
/* struct_decl_boundary_copyable on the shared cycle-guard stack: every
 * instantiation of a generic @p sdecl must copy. */
bool struct_decl_boundary_copyable_insts_rec(const cg_t *cg,
                                             const velo_ast_node_t *sdecl,
                                             const velo_ast_node_t **path,
                                             int depth);
/* Satisfier @p s copies only through the run-time refusal on the edge under
 * query; @p path / @p depth are the protocol walk's stack. */
bool satisfier_refusal_copyable(const cg_t *cg, const velo_ast_node_t *s,
                                const velo_ast_node_t **path, int depth);
/* Free the refusal memo (struct_decl_refusal_capable); cg_copy_walk_fini
 * calls it at the end of an emit. */
void cg_refusal_walk_fini(void);

#endif /* VELO_LANG_CODEGEN_REFUSAL_WALK_INTERNAL_H */
