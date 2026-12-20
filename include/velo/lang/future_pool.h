/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file future_pool.h
 * @brief Per-run pool of domain.velo futures (see future_pool.c).
 *
 * Internal to the lang layer, used by the bytecode VM and the C backend's
 * emitted code. A `spawn … inside d` expression mints a @ref velo_future_t that
 * the child task fulfills with its return value and `await` consumes. The pool
 * holds one reference per future, so future *values* (@ref VELO_LANG_FUTURE)
 * only borrow the pointer — copied freely with no per-value reference counting,
 * exactly like list values.
 *
 * The whole-run lifetime — the pool released once at the end of a run, after
 * every child has joined, so a borrowed pointer never outlives its cell — is
 * the VM model, and that path NEVER recycles; it does REWIND
 * (@ref velo_lang_future_pool_rewind, the VM's SCOPE_REWIND
 * and the C backend's loop-iteration rewind, both at an
 * eligible loop's pass end). The C backend
 * alone uses @ref velo_lang_future_recycle to release an awaited, consumed
 * cell early, under a compile-time gate that proves no other borrow of that
 * cell exists (see the emitter's future_binding_recyclable).
 */
#ifndef VELO_LANG_FUTURE_POOL_H
#define VELO_LANG_FUTURE_POOL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/types.h" /* velo_future_t */

struct velo_region;

/** Owns (one reference each) every future minted during one run. */
typedef struct velo_lang_future_pool {
    velo_future_t **items;
    size_t count;
    size_t cap;
} velo_lang_future_pool_t;

/**
 * @brief Mint a fresh pending future owned by @p pool. Returns NULL on
 *        allocation failure (leaving @p pool unchanged).
 */
velo_future_t *velo_lang_future_new(velo_lang_future_pool_t *pool);

/**
 * @brief Release ONE consumed future early, unpooling it: remove @p future
 *        from @p pool and drop the pool's reference. NULL-safe; a future not
 *        found in @p pool is left alone (no-op).
 *
 * The per-iteration reclaim seam: a loop that spawns and awaits each pass
 * would otherwise grow the pool by one cell per iteration until the end of
 * the run. Callable ONLY once no one who could FREE the cell remains but
 * the pool (a producer holding its own reference — the extern dispatch —
 * may still be mid-resolve; see the multi-core paragraph below) —
 * after `await` has copied the result out (the fulfilling child's last touch
 * is the promise fulfill/fail at its terminate, so a completed await
 * guarantees this) and only for a future no other binding aliases. The pool
 * is scanned from the tail (the common caller recycles its most recent mint)
 * and the entry swap-removed — release order is irrelevant to
 * @ref velo_lang_future_pool_free.
 *
 * THE PRODUCER HOLDS ITS OWN REFERENCE (the hold-and-drop of
 * docs/multicore-runtime-design.md §4.3). future_resolve reads the cell's
 * home_sched AFTER its state store, so an awaiter on another core that
 * freed the cell inside that window would be a use-after-free: the recycle
 * (and the rewind, and the pool free) drop only the POOL's reference, and
 * every producer that can run on another core holds one of its own across
 * the resolve — the S7b extern dispatch's job (a tier thread,
 * velo_extern_pool_dispatch_complex) since S7b, and since S2 EVERY spawned
 * child on both backends: the VM's SPAWN arm acquires it after the mint and
 * lang_vm_child_finish releases it after the settle; the native spawn
 * emitter emits the acquire after the mint and the child's terminate the
 * release after its settle (codegen_async.c). A rejected spawn gives the
 * reference back on both (the core frees the child with a plain free). So
 * the old SINGLE-CORE precondition ("the producer must have fully returned
 * from its resolve before the release") is discharged by the refcount
 * itself, whichever core the child ended on — and a widening that places a
 * bound child (S2's parking children) needs nothing further here.
 */
void velo_lang_future_recycle(velo_lang_future_pool_t *pool,
                              velo_future_t *future);

/**
 * @brief The scoped-pool rewind: release every SETTLED future
 *        minted at or after @p mark and KEEP every PENDING one, compacting the
 *        kept cells (in mint order) down to `[mark, mark + kept)`. NULL-safe;
 *        a no-op when `mark >= count`. After an intervening @ref
 *        velo_lang_future_pool_free (it resets `count` to 0) a rewind is a
 *        no-op, or — once `count` has grown past the stale mark again — a
 *        release confined to settled cells minted after the free, which are
 *        still inside the scope: never a wrong free.
 *
 * SETTLED = FULFILLED or FAILED (@ref velo_future_is_ready; a broken promise
 * is a FAILED). A PENDING cell is one its child still borrows — the child's
 * last touch is its terminate-time settle — so it is left above the mark for
 * a LATER rewind to the same mark (which re-examines it, and releases it once
 * it has settled) or for @ref velo_lang_future_pool_free. That re-examination
 * is the point of marking ONCE at loop entry and rewinding to that one mark on
 * every pass: a `select` loser settled two passes later is released at the
 * next rewind (docs/scoped-pools-design.md §2.1).
 *
 * This is the RUNTIME half of the soundness argument only — it guarantees the
 * CHILD never touches a released cell. That the OWNER holds no reference
 * past the scope is the caller's static proof (the scope predicate). Neither
 * half is sufficient alone.
 *
 * A producer that settled the cell may still be inside its resolve on
 * another core: it holds its own reference across it (the recycle's
 * paragraph above), so this release is never the one that
 * frees under it.
 *
 * Interaction with the recycle: its swap-remove can move the pool's LAST cell
 * into a freed slot BELOW a mark; the rewind then skips that cell — a bounded
 * leak until a lower rewind or the pool free, never a wrong release.
 */
void velo_lang_future_pool_rewind(velo_lang_future_pool_t *pool, size_t mark);

/**
 * @brief A CARRIED FUTURE's keep across a rewind (escape.h's
 *        velo_lang_scope_carry_t): take @p future out of the cells minted at
 *        or after @p mark, keeping the pool's reference, so the rewind to
 *        @p mark that follows cannot release it. Returns whether it was
 *        there; the caller then gives it back with
 *        @ref velo_lang_future_pool_track after the rewind, which puts it
 *        past the mark again for the next rewind to judge. Order among the
 *        others is kept. NULL-safe (false).
 */
bool velo_lang_future_pool_untrack_since(velo_lang_future_pool_t *pool,
                                         size_t mark, velo_future_t *future);

/**
 * @brief Append @p future, whose one reference the caller hands over, to
 *        @p pool. Returns false on allocation failure (the future then stays
 *        unpooled and is never released: a bounded leak). Cannot fail right
 *        after an untrack from the same pool, whose slot it reuses.
 */
bool velo_lang_future_pool_track(velo_lang_future_pool_t *pool,
                                 velo_future_t *future);

/**
 * @brief The region a C-backend by-reference result rides in: the
 *        `{value, region}` payload its child fulfilled @p future with
 *        (codegen_async_fulfill.c's region_fulfill_close), read whether or
 *        not an await has taken the region since. NULL for a future that is
 *        not FULFILLED or whose payload is no such pair.
 */
struct velo_region *velo_lang_future_result_region(const velo_future_t *future);

/**
 * @brief Release every future in @p pool and the pool's own array, then reset
 *        it. NULL-safe.
 */
void velo_lang_future_pool_free(velo_lang_future_pool_t *pool);

#endif /* VELO_LANG_FUTURE_POOL_H */
