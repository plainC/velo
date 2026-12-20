/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ptrie_pool.h
 * @brief The process-wide ptrie node pool (private to velo_lib).
 *
 * One pool for every trie in the process (a retired node may outlive its trie
 * in a scheduler's limbo): per-scheduler size-class magazines over a locked
 * per-class depot of full magazines, over the region heap (ptrie_heap.h;
 * malloc in a VELO_PTRIE_HEAP=0 build). A thread that owns a
 * scheduler (velo_scheduler_self_owned) allocates from and frees into that
 * scheduler's magazines with no atomic operation; any other thread uses one
 * shared magazine set under a lock. A block may be freed by any thread,
 * whichever allocated it. The pool keeps a bounded cache (the bounds are in
 * ptrie_pool.c) and hands the rest back to the heap. A cached block is never
 * written, and under AddressSanitizer it is poisoned whole, so a read through
 * a freed node is still reported.
 */
#ifndef VELO_LIB_PTRIE_POOL_H
#define VELO_LIB_PTRIE_POOL_H

#include <stddef.h>

/**
 * @brief Largest block the pool caches; a larger one is plain malloc.
 *
 * The largest WIDTH 6 node (ptrie_node.inc's PT_NODE_MAX_BYTES, asserted
 * equal there): a 16-byte header, a leading word and 64 two-word entries.
 */
#define VELO_PTRIE_POOL_MAX_BLOCK 1048u

/**
 * @brief Allocates a block of @p size bytes, 8-byte aligned.
 * @param size Bytes, at least 1. Up to @ref VELO_PTRIE_POOL_MAX_BLOCK the
 *             block comes from the pool, past it from malloc.
 * @return The block, or NULL when no memory can be had.
 */
void *velo_ptrie_pool_alloc(size_t size);

/**
 * @brief Returns @p block, allocated with the same @p size, to the pool.
 * NULL-safe.
 * @param block Block from @ref velo_ptrie_pool_alloc, or NULL.
 * @param size  The size it was allocated with.
 */
void velo_ptrie_pool_free(void *block, size_t size);

/**
 * @brief Blocks the pool holds for reuse: the calling thread's magazines (its
 * owned scheduler's, else the shared set) plus every depot.
 */
size_t velo_ptrie_pool_cached_blocks(void);

/**
 * @brief Blocks the depot of @p size's class holds (its full magazines);
 *        0 for a size the pool does not cache.
 */
size_t velo_ptrie_pool_depot_blocks(size_t size);

#ifdef VELO_PTRIE_POOL_STATS
/** @brief Adds @p bytes (negative: removes) to the node bytes in limbo. */
void velo_ptrie_pool_stats_limbo(ptrdiff_t bytes);
/** @brief Prints a snapshot labelled @p label now (a quiescent point only). */
void velo_ptrie_pool_stats_mark(const char *label);
/** @brief Forgets the recorded peak snapshot. */
void velo_ptrie_pool_stats_reset_peak(void);
#endif

#endif /* VELO_LIB_PTRIE_POOL_H */
