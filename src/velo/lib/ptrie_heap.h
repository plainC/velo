/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ptrie_heap.h
 * @brief The region heap under the ptrie node pool (private to velo_lib).
 *
 * The node pool (ptrie_pool.h) caches blocks in magazines and depots; what
 * it does not cache comes from, and goes back to, this heap instead of
 * malloc. The heap carries no per-block header: the caller passes a block's
 * size back when it frees it. Blocks are 8-byte aligned and come in whole
 * 8-byte granules of at least two.
 *
 * Its memory is a set of CHUNKS, each 2^VELO_PTRIE_HEAP_CHUNK_LOG bytes
 * aligned to its own size, reserved one at a time when a shard needs one and
 * committed in steps as it fills. Each scheduler has its own SHARD (its
 * chunks and free lists, no lock); threads that own no scheduler share one
 * shard under a lock. A block freed by a thread other than its chunk's owner
 * is pushed onto the owner's remote list (one CAS) and merged by the owner at
 * its next heap call. Memory goes back to the system when a shard's top
 * falls and when a whole chunk empties. The design and its measurements:
 * docs/ptrie/README.md "The region heap".
 *
 * Built with VELO_PTRIE_HEAP=0 the pool uses malloc and this file is unused.
 */
#ifndef VELO_LIB_PTRIE_HEAP_H
#define VELO_LIB_PTRIE_HEAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef VELO_PTRIE_HEAP
/** @brief 1: the pool's blocks come from the region heap; 0: from malloc. */
#define VELO_PTRIE_HEAP 1
#endif

#ifndef VELO_PTRIE_HEAP_CHUNK_LOG
/**
 * @brief log2 of a chunk's bytes: 26 (64 MiB). The small-chunk test builds
 *        pass 21 (2 MiB) so a test crosses chunk ends every few thousand
 *        blocks.
 */
#define VELO_PTRIE_HEAP_CHUNK_LOG 26
#endif

/**
 * @brief The first granule of a chunk a block can start at: the chunk's
 *        64-byte header and its free bitmap (a bit per granule) come first.
 */
#define VELO_PTRIE_HEAP_FIRST_GRANULE                                          \
    ((64u + ((size_t)1 << VELO_PTRIE_HEAP_CHUNK_LOG) / 64u) / 8u)

/** @brief Most chunks the heap maps (with 64 MiB chunks, 4 TiB). */
#define VELO_PTRIE_HEAP_MAX_CHUNKS 65536u

/** @brief The largest VELO_PTRIE_RESERVE_GB; include/velo/cli_options.spec
 *         holds the same ceiling for --ptrie-reserve-gb. */
#define VELO_PTRIE_HEAP_RESERVE_GB_MAX 4096u

/**
 * @brief Parses a VELO_PTRIE_RESERVE_GB value: decimal digits only, 0 to
 *        VELO_PTRIE_HEAP_RESERVE_GB_MAX.
 *
 * The heap reads the variable once, at its first chunk reservation, unless
 * velo_ptrie_reserve_node_space was asked for a range first.
 *
 * @return false (and @p gb untouched) for anything else: empty, a sign,
 *         a space, another character, or too large.
 */
bool velo_ptrie_heap_parse_reserve_gb(const char *text, uint32_t *gb);

/**
 * @brief A block of @p bytes from the calling thread's shard.
 * @param bytes A multiple of 8, from 8 to the pool's largest block; an
 *              8-byte request takes a 16-byte block.
 * @return The block, or NULL when no chunk can be mapped or committed.
 */
void *velo_ptrie_heap_alloc(size_t bytes);

/**
 * @brief Returns @p block, allocated with the same @p bytes, from any thread.
 */
void velo_ptrie_heap_free(void *block, size_t bytes);

/** @brief Heap counters; every field is a snapshot. */
typedef struct velo_ptrie_heap_stats {
    size_t chunks;       /**< chunks mapped, spare ones included */
    size_t spare_chunks; /**< empty chunks waiting for a shard */
    size_t committed;    /**< bytes committed in all chunks */
    size_t reserved;     /**< bytes of the up-front reservation, or 0 */
    size_t remote_bytes; /**< freed bytes on remote lists, not yet merged */
    /** free-list bytes of the calling thread's shard (its scheduler's,
     *  else the shared one) */
    size_t shard_listed;
} velo_ptrie_heap_stats_t;

/** @brief Fills @p out with the heap's counters (from any thread). */
void velo_ptrie_heap_stats(velo_ptrie_heap_stats_t *out);

/**
 * @brief Merges the calling thread's shard's remote list now and hands back
 *        what that frees (what the shard's next heap call would do).
 */
void velo_ptrie_heap_collect(void);

#endif /* VELO_LIB_PTRIE_HEAP_H */
