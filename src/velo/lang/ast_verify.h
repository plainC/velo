/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_verify.h
 * @brief Enforcement for the "resolved AST" contract.
 *
 * The checker's recording check (@ref velo_lang_typecheck_types /
 * @ref velo_lang_typecheck_diags with a non-NULL @c out_types) stamps a
 * documented set of @c velo_ast_node fields -- @c rtype, @c resolved_decl,
 * @c aux, a match PATTERN's own @c rtype/@c resolved_decl, and more -- so a
 * backend can READ a fact the checker already resolved instead of
 * re-deriving it (which is exactly the bug class a drifted
 * re-derivation produced: a local closure shadowing a same-named task
 * resolved one way by the checker and another way by a backend's own
 * by-name lookup).
 *
 * That contract lived only in doc comments until now -- nothing checked that
 * a node the contract promises a stamp on actually carries it. This is the
 * enforcement: a post-pass over a SUCCESSFULLY, RECORDING-checked PROGRAM
 * that walks every live (reachable) node and reports every violation of the
 * table in docs/lang/resolved-ast.md, which is this file's normative
 * source -- keep the two in lockstep when either changes.
 *
 * Private to the lang family: never include this from a public header or
 * from emitted C.
 */

#ifndef VELO_LANG_AST_VERIFY_H
#define VELO_LANG_AST_VERIFY_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"

/** @brief One contract violation the verifier found. */
typedef struct velo_ast_verify_violation {
    const velo_ast_node_t *node; /**< The offending node (never NULL). */
    const char *rule; /**< A short, static (never freed) description of which
                         contract rule failed. */
} velo_ast_verify_violation_t;

/** @brief A growable list of violations, in walk order. Zero-init before use
 *         (`= {0}` or @ref velo_ast_verify_result_destroy on an
 *         already-zeroed value). */
typedef struct velo_ast_verify_result {
    velo_ast_verify_violation_t *items; /**< Owned; NULL while empty. */
    size_t count;                       /**< Number of violations found. */
    size_t cap;                         /**< Allocated slots. */
} velo_ast_verify_result_t;

/**
 * @brief Walk @p program and check the resolved-AST contract
 *        (docs/lang/resolved-ast.md).
 *
 * @p program MUST be the result of a SUCCESSFUL, RECORDING check (the
 * @c out_types-bearing @ref velo_lang_typecheck_types /
 * @ref velo_lang_typecheck_diags returned @ref VELO_SUCCESS with a non-NULL
 * type arena). Calling this on a tree whose check's arena was not kept, or
 * after a FAILED check, is meaningless -- the contract makes no promise in
 * either case, and this function does not try to detect either condition on
 * its own (there is no reliable signal on the node itself): it simply walks
 * and reports what it finds, so a caller that violates the precondition gets
 * a pile of false "no rtype" violations on perfectly ordinary nodes, not a
 * clean error.
 *
 * Deliberately conservative: it walks the LIVE tree shape (statement and
 * expression positions an ordinary program reaches -- see the .c file's own
 * walker for the exact per-kind dispatch) rather than blindly recursing
 * through every node's @c a/@c b/@c c/@c items, which would walk into
 * side-channel slots that are NOT ordinary code (a STRUCT_DECL's @c a is an
 * INVARIANT clause holder, not a sub-expression; a CONST_DECL's body is
 * folded away and no backend ever reads it) and misreport them. A kind this
 * walker does not recurse into is left unchecked, not flagged -- see
 * docs/lang/resolved-ast.md for what is and is not covered.
 *
 * @param program The checked PROGRAM node.
 * @param out      Collects every violation found, in walk order. May be
 *                 NULL to get only the bool. Caller-owned; release with
 *                 @ref velo_ast_verify_result_destroy.
 * @return true iff no violation was found (@c out->count == 0, when @p out
 *         is non-NULL). Also true, vacuously, for a NULL @p program.
 */
bool velo_ast_verify_resolved(const velo_ast_node_t *program,
                              velo_ast_verify_result_t *out);

/** @brief Release @p out's storage and reset it to empty. NULL-safe. */
void velo_ast_verify_result_destroy(velo_ast_verify_result_t *out);

#endif /* VELO_LANG_AST_VERIFY_H */
