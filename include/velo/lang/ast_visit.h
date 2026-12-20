/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_visit.h
 * @brief The AST walkers (velo_ast_visit, velo_ast_walk) and the recursion
 * bounds (velo/lang/ast.h includes it).
 */
#ifndef VELO_LANG_AST_VISIT_H
#define VELO_LANG_AST_VISIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"

/** @brief What a velo_ast_visit callback tells the walk to do next. */
typedef enum {
    VELO_AST_VISIT_DESCEND, /**< go on into the node's children */
    VELO_AST_VISIT_SKIP,    /**< do not visit this node's children */
    VELO_AST_VISIT_STOP     /**< end the whole walk now */
} velo_ast_visit_t;

/** @brief A velo_ast_visit callback: @p ctx is the walker's own state. */
typedef velo_ast_visit_t (*velo_ast_visit_fn)(const velo_ast_node_t *n,
                                              void *ctx);

/**
 * @brief Pre-order walk of @p root, with an explicit worklist instead of the
 *        C stack.
 *
 * Visits @p root, then the subtree of `a`, of `b`, of `c`, then each of
 * `items` -- the order the hand-written `walk(n->a); walk(n->b); walk(n->c);
 * for (items) walk(item)` recursion uses -- calling @p fn on every non-NULL
 * node. The walk is safe on any depth, so a pure subtree scan written against
 * it does not overflow on a long operator chain, however it is shaped.
 *
 * A worklist that cannot grow aborts the process: a walk cut short would
 * hand its caller a partial answer.
 *
 * @return true only when @p fn answered VELO_AST_VISIT_STOP; false when the
 *         walk ran to the end.
 */
bool velo_ast_visit(const velo_ast_node_t *root, velo_ast_visit_fn fn,
                    void *ctx);

/** @brief Extra child slots velo_ast_visit_ex follows (bit flags). */
enum {
    VELO_AST_VISIT_RESULT_TYPE = 1u << 0, /**< `result_type`, after `c` */
    VELO_AST_VISIT_METAS = 1u << 1        /**< `metas`, after `items` */
};

/**
 * @brief velo_ast_visit, also following the slots @p slots names: the order
 *        is `a`, `b`, `c`, `result_type`, `items`, `metas`, the one a walk
 *        that recursed into all of them used.
 */
bool velo_ast_visit_ex(const velo_ast_node_t *root, unsigned slots,
                       velo_ast_visit_fn fn, void *ctx);

/** @brief A velo_ast_visit_slots callback: @p slot holds a non-NULL node the
 *         callback may replace (freeing the old one); the walk then descends
 *         into whatever @p slot holds. */
typedef velo_ast_visit_t (*velo_ast_visit_slot_fn)(velo_ast_node_t **slot,
                                                   void *ctx);

/**
 * @brief velo_ast_visit for a walk that REWRITES the tree: the same pre-order
 *        (`a`, `b`, `c`, then `items`) over the child SLOTS, with an explicit
 *        worklist, so a substitution pass is safe on any depth.
 *
 * The callback may replace the node in the slot it is handed; it must not
 * grow or shrink an `items` list of a node the walk has already entered (the
 * worklist holds slot addresses inside those lists).
 *
 * @return true only when @p fn answered VELO_AST_VISIT_STOP; false when the
 *         walk ran to the end.
 */
bool velo_ast_visit_slots(velo_ast_node_t **root, velo_ast_visit_slot_fn fn,
                          void *ctx);

/** @brief velo_ast_visit_slots, also following the slots @p slots names (the
 *         velo_ast_visit_ex flags, in velo_ast_visit_ex's order). */
bool velo_ast_visit_slots_ex(velo_ast_node_t **root, unsigned slots,
                             velo_ast_visit_slot_fn fn, void *ctx);

/** @brief The state of one velo_ast_walk (opaque; lives inside the call). */
typedef struct velo_ast_walk velo_ast_walk_t;

/** @brief A velo_ast_walk callback: does @p n's own work and queues the
 *         children the walk should enter next, in visit order, each with its
 *         own @p tag (the context a recursive walker passed down). */
typedef void (*velo_ast_walk_fn)(velo_ast_walk_t *w, const velo_ast_node_t *n,
                                 uintptr_t tag, void *ctx);

/**
 * @brief Pre-order walk of @p root with an explicit worklist, for a walker
 *        that CHOOSES which children it enters (velo_ast_visit always enters
 *        `a`, `b`, `c`, `items`).
 *
 * @p fn is called on @p root with @p tag, then on every node it queues with
 * velo_ast_walk_push / velo_ast_walk_push_children: a node's queued children
 * are walked in the order they were queued, each subtree finished before the
 * next starts -- the order of the recursion `fn(child_1); fn(child_2); ...`.
 * The walk is safe on any depth.
 *
 * @return true only when the callback called velo_ast_walk_stop; false when
 *         the walk ran to the end.
 */
bool velo_ast_walk(const velo_ast_node_t *root, uintptr_t tag,
                   velo_ast_walk_fn fn, void *ctx);

/** @brief Queue @p n (ignored when NULL) to be walked with @p tag after the
 *         children queued before it. Only from inside a velo_ast_walk_fn. */
void velo_ast_walk_push(velo_ast_walk_t *w, const velo_ast_node_t *n,
                        uintptr_t tag);

/** @brief Queue @p n's `a`, `b`, `c`, then `items`, all with @p tag. */
void velo_ast_walk_push_children(velo_ast_walk_t *w, const velo_ast_node_t *n,
                                 uintptr_t tag);

/** @brief End the walk once the current callback returns. */
void velo_ast_walk_stop(velo_ast_walk_t *w);

/** @brief A flat chain's operator count past which a walk that still
 *         recurses down the spine declines, rather than overflow the C
 *         stack; see @ref VELO_LANG_MAX_CHAIN. */
#define VELO_AST_RECURSIVE_CHAIN_MAX 256

/** @brief The operator count past which a chain over a struct's arithmetic
 *         dunders is refused. Each operator becomes a method call nested in
 *         the next one's receiver: the checker and the VM compiler walk that
 *         chain in a loop, but the other tree walkers recurse on it as on any
 *         nesting, so it gets the recursive walkers' bound (measured on a
 *         1 MB stack: about 1,000 operators run in both a Debug and an ASan
 *         build). */
#define VELO_AST_DUNDER_CHAIN_MAX VELO_AST_RECURSIVE_CHAIN_MAX

/** @brief True when the BINARY spine under @p n is longer than @p limit
 *         nodes. Walks at most @p limit + 1 of them. */
bool velo_ast_spine_longer_than(const velo_ast_node_t *n, size_t limit);

/** @brief The deepest tree (in nodes, along any a / b / c / items path, a
 *         long chain's spine links free: velo_ast_nesting_exceeds) the
 *         native gates, sequencer and emitters walk by recursion; a deeper
 *         tree is declined before the first gate. Measured: the native
 *         lowering costs ~4.4 KB of C stack a level in Debug and ~8-11 KB
 *         under ASan, and 512 levels is the most that stays inside an 8 MB
 *         stack under ASan across the shapes tried (calls nested 125
 *         deep). */
#define VELO_AST_RECURSIVE_DEPTH_MAX 512

/** @brief True when some path under @p root (inclusive) is longer than
 *         @p limit nodes. Walks with an explicit worklist carrying each
 *         node's depth, never the C stack, so it is safe on any shape. On
 *         allocation failure answers true (the conservative side: the caller
 *         declines the tree). */
bool velo_ast_depth_exceeds(const velo_ast_node_t *root, size_t limit);

/** @brief velo_ast_depth_exceeds for a walker that loops a long chain's
 *         spine: a flat operator chain whose spine is longer than
 *         @p charged nodes costs no level for its spine links (a BINARY
 *         node's `a` that is a BINARY node too), so it is about as deep as
 *         its deepest operand; a shorter one costs a level a link. */
bool velo_ast_nesting_exceeds(const velo_ast_node_t *root, size_t limit,
                              size_t charged);

#endif /* VELO_LANG_AST_VISIT_H */
