/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file region_pool.h
 * @brief Per-owner pool of adopted value regions (see region_pool.c).
 *
 * The owner side of the boundary transfer: when a task `await`s a by-reference
 * result, the child fulfilled the future with the value plus the @ref
 * velo_region_t it lives in; the owner ADOPTS that region and TRACKS it here.
 * A fan-out/gather loop adopts one region per iteration, so the pool
 * ACCUMULATES (growable, never overwrites). At the owner's terminate the pool
 * is freed once, destroying every adopted region — the owner-side free point,
 * so the result values (which only borrow pointers into the regions) never
 * outlive their storage. A loop pass whose values provably die with it (the
 * C backend's iteration scope) also marks the pool at its entry and rewinds
 * it at its exit, beside the arena (velo_lang_region_pool_mark / _rewind).
 * Mirrors @ref velo_lang_future_pool_t (the futures side).
 *
 * # This pool is the FALLBACK, not the default path
 *
 * Accumulating until terminate is unbounded in a server loop, so the C backend
 * gives a by-ref await/select/recv binding whose every use provably CONSUMES
 * the value a per-binding SLOT instead (`<name>___I___brgn`; the escape gate
 * is `binding_value_escapes`, codegen_gate_escape.c). The slot's adopt destroys
 * the previous crossing's region, bounding a binding at ONE live region. A
 * binding the gate declines keeps this pool — a bounded leak where a wrong
 * accept would be a use-after-free.
 *
 * MEASURED at that split (2026-08-28; bounded await/recv
 * loops at N = 100 / 1 000 / 10 000, peak RSS of the caged native run plus an
 * instrumented live-region count):
 *
 * - A gate-ACCEPTED binding is FLAT in N — 2 live regions at every N, peak
 *   RSS 1.7 / 2.0 / 2.2 MB, indistinguishable from a scalar-result control
 *   loop that adopts no region at all. Slot reclaim, not the pool.
 * - A gate-DECLINED binding is LINEAR in N — N live regions, peak RSS 1.7 /
 *   2.5 / 8.1 MB, i.e. ~590 B per crossing on top of the control. That is the
 *   pool doing exactly what it says above, and it is the price of a value the
 *   gate cannot prove dies at the next crossing.
 * - The VM adopts no regions at all (they are a native-backend mechanism); it
 *   is the no-growth baseline and stays 3.5-10.6 MB across every shape.
 *
 * So the growth is real but SCOPED to what the escape gate refuses. Two of
 * those refusals are the value genuinely escaping (an alias to a name outside
 * the loop, a store into a container) — the program is holding the values, and
 * no reclaim discipline may free them. The remaining residue is the gate being
 * conservative (option A: recurse into callee bodies).
 * A separate accumulation lives in the CHANNEL, not here: a producer that runs
 * ahead of its consumer leaves one region per in-flight element queued, which
 * is bounded by backpressure (`Chan(cap=N)`, docs/channel-lifetime.md) rather
 * than by any owner-side free point.
 */
#ifndef VELO_LANG_REGION_POOL_H
#define VELO_LANG_REGION_POOL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/region.h" /* velo_region_t */

/** Owns (via adopt) every region a task adopts from a by-ref await. */
typedef struct velo_lang_region_pool {
    velo_region_t **items;
    size_t count;
    size_t cap;
} velo_lang_region_pool_t;

/**
 * @brief Track an already-ADOPTED @p region so the owner frees it at terminate.
 *        A NULL region is a no-op (true). Returns false on allocation failure
 *        (the region then stays untracked and leaks — a best-effort OOM
 *        degradation, matching the spawn path).
 */
bool velo_lang_region_track(velo_lang_region_pool_t *pool,
                            velo_region_t *region);

/**
 * @brief Destroy every tracked region and the pool's own array, then reset it.
 *        The owner's single free point (run at terminate). NULL-safe.
 */
void velo_lang_region_pool_free(velo_lang_region_pool_t *pool);

/**
 * @brief A mark of @p pool: the regions tracked so far. A loop pass that adopts
 *        one region per crossing marks at the pass's entry and rewinds at its
 *        exit, so the pass's regions die with it, not at terminate. NULL-safe
 *        (0).
 */
size_t velo_lang_region_pool_mark(const velo_lang_region_pool_t *pool);

/**
 * @brief Destroy every region tracked since @p mark and forget it, keeping
 *        the earlier ones. Marks nest (rewind in reverse order of marking); a
 *        mark at or past the count is a no-op. NULL-safe.
 */
void velo_lang_region_pool_rewind(velo_lang_region_pool_t *pool, size_t mark);

/**
 * @brief A CARRIED FUTURE's result region kept across a rewind: take
 *        @p region out of the regions tracked since @p mark (the pool forgets
 *        it, nothing is destroyed) and say whether it was there; the caller
 *        tracks it again after the rewind (@ref velo_lang_region_track, which
 *        cannot fail then), past the mark for the next rewind to judge.
 *        Order among the others is kept. NULL-safe (false).
 */
bool velo_lang_region_pool_untrack_since(velo_lang_region_pool_t *pool,
                                         size_t mark, velo_region_t *region);

/**
 * @brief Does a rewind to @p mark destroy the memory @p p points into, i.e.
 *        does a region tracked since @p mark contain it? NULL-safe (false).
 */
bool velo_lang_region_pool_since(const velo_lang_region_pool_t *pool,
                                 size_t mark, const void *p);

#endif /* VELO_LANG_REGION_POOL_H */
