/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file reach.h
 * @brief The interprocedural reach walk: every node of every body a task can
 *        run, on a checked program.
 *
 * ONE copy of the fan-out rule for a whole-body property. From a root task
 * (or method) the walk enters, depth first and once each:
 *   - a resolved user task or method a CALL names, its parameter defaults
 *     included (they run on a call that omits them);
 *   - a constructor's field defaults;
 *   - a PROTOCOL dispatch: the method of that name on every struct that
 *     satisfies the protocol and the program can reach (prune.h's set);
 *   - a call through a FUNCTION VALUE: every task taken as a value and every
 *     lambda in the program;
 *   - the IMPLICIT dispatch: every dunder of every struct an expression's
 *     type holds (`print`, an f-string, `==`, `for`, `with` and sorting call
 *     them with no CALL node).
 * A body-less callee (an `@native` or `@extern` task) and a call the walk
 * resolves to no user code (a builtin) go to the caller's hooks. A callee it
 * cannot walk (a generic template, an unresolved name, a path too deep, OOM)
 * is a MISS: the caller decides what that costs, never the walk.
 *
 * Readers: the placement classification (typecheck_place.c), the `uses`
 * fact (uses.c) and the `touches` effect (touches.c). Run it only on a fully
 * checked tree: the edges are the checker's stamps (resolved_decl, rtype).
 */
#ifndef VELO_LANG_REACH_H
#define VELO_LANG_REACH_H

#include <stdbool.h>

#include "velo/lang/ast.h"

/** Why a callee could not be walked. */
typedef enum velo_lang_reach_miss {
    VELO_LANG_REACH_MISS_UNRESOLVED, /**< no callee, a generic template, or
                                        OOM */
    VELO_LANG_REACH_MISS_DEPTH       /**< the path is VELO_LANG_REACH_MAX_DEPTH
                                        calls deep */
} velo_lang_reach_miss_t;

/** How deep one call chain may run before the walk calls it a miss. */
#define VELO_LANG_REACH_MAX_DEPTH 64

/** A walker's hooks. Each answers true to STOP the whole walk. */
typedef struct velo_lang_reach_ops {
    /** Every node of every entered body, before the walk looks at it: answer
     *  VELO_AST_VISIT_SKIP to keep the walk out of its subtree, STOP to end
     *  the walk. NULL: DESCEND everywhere. */
    velo_ast_visit_t (*node)(void *ctx, const velo_ast_node_t *n);
    /** A body-less task entered (@p decl): `@native` or `@extern` code,
     *  through @p call (NULL for the root and an implicit dunder). */
    bool (*bodyless)(void *ctx, const velo_ast_node_t *decl,
                     const velo_ast_node_t *call);
    /** A CALL the walk resolved to no user code: a builtin function or a
     *  builtin method. A constructor reaches it after its field defaults. */
    bool (*builtin_call)(void *ctx, const velo_ast_node_t *call);
    /** A callee @p decl (NULL when unresolved) the walk cannot enter,
     *  through @p call (NULL as above). */
    bool (*miss)(void *ctx, velo_lang_reach_miss_t why,
                 const velo_ast_node_t *decl, const velo_ast_node_t *call);
    /** A call through a function value: when set, it answers INSTEAD of the
     *  fan-out to every possible target. NULL: fan out. */
    bool (*func_value)(void *ctx, const velo_ast_node_t *call);
} velo_lang_reach_ops_t;

/** One program's walker: its reachable set and function-value targets are
 *  computed once and shared by every walk. */
typedef struct velo_lang_reach velo_lang_reach_t;

/** @brief A walker over checked @p program; NULL on OOM. */
velo_lang_reach_t *velo_lang_reach_create(const velo_ast_node_t *program);

/** @brief Free @p r. NULL-safe. */
void velo_lang_reach_destroy(velo_lang_reach_t *r);

/** @brief Per program item, whether the main module can reach it (prune.h),
 *  or NULL when that set could not be computed (every satisfier then
 *  counts). Read by a caller's own type walks, so they fan out alike. */
const bool *velo_lang_reach_reached(const velo_lang_reach_t *r);

/**
 * @brief Walk everything @p root (a task or method decl) can run: its
 *        parameter defaults and body, and every callee's, each once.
 *
 * The visited set starts empty on each call, so one walk's answer does not
 * depend on an earlier one's. A body-less @p root goes to @c bodyless. Not
 * re-entrant: a hook must not start another walk on the same walker.
 * @return true when a hook stopped the walk.
 */
bool velo_lang_reach_walk(velo_lang_reach_t *r, const velo_ast_node_t *root,
                          const velo_lang_reach_ops_t *ops, void *ctx);

/**
 * @brief Walk everything the expression @p expr can run: its own nodes and
 *        every callee's body, each once, as velo_lang_reach_walk does from a
 *        task.
 * @return true when a hook stopped the walk.
 */
bool velo_lang_reach_walk_expr(velo_lang_reach_t *r,
                               const velo_ast_node_t *expr,
                               const velo_lang_reach_ops_t *ops, void *ctx);

#endif /* VELO_LANG_REACH_H */
