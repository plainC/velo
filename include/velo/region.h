/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file region.h
 * @brief Transferable value region — an ownership-moving arena for a value that
 *        crosses a task boundary (Dream Engine epic, item #2).
 *
 * A @ref velo_region_t is a heap-owned bump allocator (the @ref velo_arena_t
 * mechanics) whose *ownership* can be handed from a PRODUCER task to a CONSUMER
 * task. Where @ref velo_arena_t is single-owner, single-thread, slice-scoped
 * and *no-escape*, a region is its escaping complement: exactly the memory that
 * must outlive its producer and be re-owned by a consumer — a `spawn`ed child's
 * by-reference result, a channel-sent value, a generator's yielded value.
 *
 * It exists to replace the current cross-boundary DEEP-COPY. Today a child
 * deep-copies its List/struct/str result *into the owner's arena* before
 * fulfilling — which writes a single-owner bump allocator from a (possibly
 * remote) producer thread: a data race the single-core engine merely hides
 * (two children fulfilling on two cores both bump one owner cursor). A region
 * moves OWNERSHIP, not bytes: the producer builds the value in the region, then
 * the region's lifetime transfers to the consumer. The pointers stay valid
 * because the memory never moves — only the responsibility to free it does. No
 * copy, no shared-arena write, no lock.
 *
 * # Lifetime contract (load-bearing — read before using)
 *
 * A region is a small state machine (debug-asserted; a release build trusts the
 * caller, like the arena's no-escape rule):
 *
 *   BUILDING --velo_region_detach--> SEALED --velo_region_adopt--> ADOPTED
 *
 * - **BUILDING** — the producer, and ONLY the producer's thread, allocates the
 *   value graph (@ref velo_region_alloc). No other thread may touch the region.
 * - **velo_region_detach** — the producer declares it is done writing
 *   (BUILDING -> SEALED). After this the producer must not allocate, and must
 *   PUBLISH the region pointer through a SYNCHRONISING transport (a future's
 *   release store, a channel send, a seq_cst handoff) — never a plain shared
 *   variable.
 * - **velo_region_adopt** — the consumer, after ACQUIRING the region pointer
 *   through the paired transport (a future's acquire load, a channel recv),
 *   takes ownership (SEALED -> ADOPTED). It may now read the value and, when
 * its own lifetime ends, @ref velo_region_destroy it.
 *
 * # Memory-safety contract
 *
 * The region carries **no internal synchronisation** — the TRANSPORT provides
 * the happens-before edge, exactly as `core/future.c`'s seq_cst store/load
 * does:
 *
 *     producer writes  --hb--> detach  --hb--> transport PUBLISH (release)
 *       --hb--> transport ACQUIRE (consumer)  --hb--> adopt  --hb--> reads
 *
 * Chaining these, every producer write is visible to the consumer with no race.
 * The region's ONLY job is to keep the memory alive across the handoff and to
 * make ownership single at every instant (producer owns until publish; consumer
 * owns after adopt; exactly one thread frees). It is the caller's job to use a
 * real synchronising transport for the pointer — the same trust the arena
 * places in "never straddle a yield".
 *
 * Modelled on @ref velo_arena_t (which supplies the bump mechanics); the region
 * type is OPAQUE (its ops are out of line) so its ownership discipline can
 * never be bypassed by poking the underlying arena.
 */
#ifndef VELO_REGION_H
#define VELO_REGION_H

#include <stdbool.h> /* bool */
#include <stddef.h>  /* size_t */

/* The region's backing bump allocator, exposed only by velo_region_arena for a
 * producer building INTO the region. Forward-declared (identical to types.h's)
 * so region.h stays light — the type is used only as an opaque pointer here. */
typedef struct velo_arena velo_arena_t;

/** @brief A transferable value region. Opaque: created on the heap by @ref
 *  velo_region_create, handed off producer -> consumer, freed by @ref
 *  velo_region_destroy. */
typedef struct velo_region velo_region_t;

/**
 * @brief Create a region on the heap in the BUILDING state, ready for the
 *        producer to allocate into.
 * @param chunk_size Backing-arena chunk payload; 0 selects
 *        @c VELO_CONFIG_REGION_CHUNK_SIZE — the REGION default, deliberately
 *        far smaller than the per-scheduler arena's, since a region holds one
 *        boundary-crossing value. Not a cap: a single larger allocation gets a
 *        chunk sized to fit, and many small ones chain.
 */
velo_region_t *velo_region_create(size_t chunk_size);

/**
 * @brief Bump-allocate @p size bytes from the region (BUILDING only).
 *
 * Aligned to the widest scalar (@c VELO_ARENA_ALIGN), like @ref
 * velo_arena_alloc, and shares its zero-size aliasing hazard: never lower a
 * value whose identity matters onto a zero-size allocation.
 *
 * @return Pointer valid for the region's whole life (it survives the ownership
 *         transfer — the memory never moves), or NULL on allocation failure.
 */
void *velo_region_alloc(velo_region_t *region, size_t size);

/**
 * @brief Bump-allocate @p size bytes from the region at @p align (BUILDING
 *        only) — the OVER-ALIGNED entry point @ref velo_region_alloc is not.
 *
 * @p align must be a power of two (asserted by @ref velo_arena_alloc_aligned,
 * which supplies the mechanics); an @p align at or below @c VELO_ARENA_ALIGN
 * is legal and simply costs nothing.
 *
 * WHY IT EXISTS, AND WHAT IT IS *NOT*. A `Tensor`/`Array` storage block is
 * @c VELO_ARRAY_ALIGN-aligned (64 bytes — the accel path's kernels are
 * specified against it, dtype.h says why), and @ref velo_region_alloc
 * hardcodes @c VELO_ARENA_ALIGN, so the region's OWN allocation entry point
 * could not produce one. Closing that hole is what this entry point is for.
 *
 * IT IS NOT, HOWEVER, WHAT THE CROSSING ACTUALLY CALLS, and claiming
 * otherwise is wrong. The emitted C reaches
 * the same memory through @ref velo_region_arena + @c velo_arena_alloc_aligned
 * (via cgarray.h's `velo_cgalloc_aligned`), and it does so for a reason worth
 * keeping: ONE `velo_cgarray_copy` then serves both the crossing copy and the
 * struct-field copy, which is handed a plain arena and no region at all. So
 * this entry point has NO production caller today — it exists so that a
 * caller holding only a region need not reach for the arena behind it, which
 * is exactly the opacity this header's own contract defends. Delete it if a
 * later slice makes that permanently moot; do not add a caller just to
 * justify it.
 *
 * @return Pointer valid for the region's whole life (the memory never moves
 *         across the ownership transfer), or NULL on allocation failure.
 */
void *velo_region_alloc_aligned(velo_region_t *region, size_t size,
                                size_t align);

/**
 * @brief The region's backing arena, for a PRODUCER that builds its value with
 *        an existing arena-based deep-copy helper
 *        (velo_cguser_<T>___I___copy et al.) rather than raw
 *        @ref velo_region_alloc. Valid only while BUILDING (the producer's
 *        own thread); the returned pointer must not outlive the region.
 *        NULL-safe (NULL). */
velo_arena_t *velo_region_arena(velo_region_t *region);

/**
 * @brief The producer declares it is done writing: BUILDING -> SEALED. After
 *        this the region is an immutable value container: the producer must not
 *        allocate from it, and hands it off by PUBLISHING the pointer through a
 *        synchronising transport. A producer that decides NOT to publish may
 *        still @ref velo_region_destroy a SEALED region (abandoning it); but
 * once published, ownership is the consumer's and only the consumer frees.
 *        NULL-safe.
 */
void velo_region_detach(velo_region_t *region);

/**
 * @brief The consumer takes ownership after acquiring the region pointer
 * through the transport: SEALED -> ADOPTED. The consumer may now read the value
 *        and is henceforth the sole owner responsible for @ref
 *        velo_region_destroy. NULL-safe.
 */
void velo_region_adopt(velo_region_t *region);

/**
 * @brief Free the region and its backing chunks. Called by the current OWNER —
 *        the consumer after adopt, or the producer if it abandons a region it
 *        never published. NULL-safe. */
void velo_region_destroy(velo_region_t *region);

/**
 * @brief Free @p region unless it has been ADOPTED. No-op on an adopted region,
 *        and NULL-safe. (Not "only if SEALED": a BUILDING region is freed too,
 *        which is unreachable today since a producer detaches before it
 *        publishes, but the test is ADOPTED-or-not.)
 *
 * For a TRANSPORT that is being torn down while still holding a value nobody
 * read: a consumer that took the value moved the region to ADOPTED and owns it
 * now, so this leaves it alone; one that never did leaves it SEALED, and the
 * region would otherwise be owned by nobody.
 *
 * THE CALLER MUST NOT RETAIN A RECORD OF A REGION IT HAS HANDED OVER. This test
 * is a backstop, not a substitute for tracking ownership: an adopter is free to
 * DESTROY its region at any time, so a transport still naming one it gave away
 * reads freed memory here. See @ref velo_future_take_region, which is how the
 * future drops a region its consumer took.
 *
 * The case that forced it (backlog #41): a multi-case `select`'s LOSING arm.
 * Its child still fulfils and still mints a result region, but the arm never
 * runs, so nothing ever adopts it. Reading the payload to recover the region
 * is not open to a generic sweep — its offset depends on the value type
 * (`void *`, `velo_cgproto`, an errunion, a tuple) — which is why the region
 * travels on the future itself and is reclaimed through this.
 */
void velo_region_destroy_if_unadopted(velo_region_t *region);

/** @brief Does @p p point into memory @p region has handed out? A read-only
 *        probe for an owner deciding whether a value survives destroying the
 *        region; valid in any state. NULL-safe (false). */
bool velo_region_contains(const velo_region_t *region, const void *p);

/** @brief Bytes handed out by the region so far. NULL-safe (0). */
size_t velo_region_used(const velo_region_t *region);

/** @brief Bytes the region's chunks can hold, allocated so far. NULL-safe (0).
 *
 * Companion to @ref velo_region_used, which is CURSOR-derived and so reports a
 * request even if the chunk behind it were too small. Only this can show that
 * an allocation larger than @ref VELO_CONFIG_REGION_CHUNK_SIZE really got a
 * chunk sized to fit. */
size_t velo_region_capacity(const velo_region_t *region);

#endif /* VELO_REGION_H */
