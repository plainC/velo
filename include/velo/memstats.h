/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file memstats.h
 * @brief Opt-in memory high-water counters: `VELO_MEMSTATS=1`.
 *
 * The per-release memory report (tools/memory_report.sh) wants, besides the
 * process's peak RSS, how full the language runtime's arenas and pools got:
 * peak IN USE against RESERVED. This module is that one seam, shared by both
 * backends (the VM and emitted native C reach the same arena.c and the same
 * `velo_lang_<kind>_pool_*` functions) and printed by ONE function,
 * `velo_memstats_report` (static in memstats.c), registered with `atexit`.
 *
 * COST WHEN OFF: one relaxed atomic load of a flag that is only ever written
 * by @ref velo_memstats_init, at the top of a slow path (arena reset / rewind
 * / fini / chunk malloc, pool rewind / free). There is NO per-allocation
 * branch: the arena's inline bump path and the pools' append paths are
 * untouched. Peak-in-use is therefore a SAMPLE taken just before the used
 * extent shrinks (a reset, rewind or teardown), which is exactly when a
 * high-water is about to be lost; an arena or pool that is never rewound or
 * torn down before exit is not sampled.
 *
 * WHAT IS REPORTED (stderr, one `velo-memstats:` line per series, every field
 * `key=value`):
 *  - `arena`: `reserved_peak` = the process-wide peak of live chunk bytes
 *    summed over every arena; `used_peak` / `cap_at_peak` = the largest single
 *    arena's in-use bytes at a sampling point and its capacity then;
 *    `samples` = sampling points taken.
 *  - one line per pool kind: `count_peak` (items live at a sampling point,
 *    the maximum), `cap_peak` (largest backing-array capacity seen),
 *    `samples`. Per-INSTANCE maxima, not a sum across tasks. Since gitea
 *    #560 S4 `pool.struct` is an ARENA and reports BYTES: `count_peak` its
 *    position (bytes minted), `cap_peak` the bytes its chunks reserve.
 *
 * A forked child (the shell's server) returns through `main` too and prints
 * its own block, whose counters include the parent's pre-fork counts.
 */
#ifndef VELO_MEMSTATS_H
#define VELO_MEMSTATS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/** @brief The pool kinds the report breaks out. */
typedef enum {
    VELO_MEMSTATS_LIST,
    VELO_MEMSTATS_ARRAY,
    VELO_MEMSTATS_STRUCT,
    VELO_MEMSTATS_STRING,
    VELO_MEMSTATS_DICT,
    VELO_MEMSTATS_SET,
    VELO_MEMSTATS_RANGE,
    VELO_MEMSTATS_CLOSURE, /**< Retired: a function value
                              is minted in the STRUCT arena now, so this
                              row reads 0; kept so the report's rows and
                              their order do not move. */
    VELO_MEMSTATS_FUTURE,
    VELO_MEMSTATS_KINDS
} velo_memstats_kind_t;

/** @brief The on/off flag; written only by @ref velo_memstats_init. */
extern atomic_bool velo_memstats_on_;

/** @brief True when `VELO_MEMSTATS` asked for the counters. */
static inline bool
velo_memstats_enabled(void)
{
    return atomic_load_explicit(&velo_memstats_on_, memory_order_relaxed);
}

/**
 * @brief Read `VELO_MEMSTATS` once; when it is set to anything but empty or
 *        `0`, turn the counters on and register the exit report. Idempotent.
 *        Call it first thing in an executable's `main`, before any arena is
 *        created, so the reserved-bytes ledger sees every chunk.
 */
void velo_memstats_init(void);

/** @brief Record that an arena holds @p used bytes of @p capacity just before
 *         that extent shrinks (called from arena.c's reset / rewind / fini,
 *         behind @ref velo_memstats_enabled). */
void velo_memstats_arena_sample_(size_t used, size_t capacity);
/** @brief Slow half of @ref velo_memstats_pool_sample. */
void velo_memstats_pool_sample_(velo_memstats_kind_t kind, size_t count,
                                size_t cap);
/** @brief Slow half of @ref velo_memstats_arena_chunk. */
void velo_memstats_arena_chunk_(int64_t delta);

/** @brief Record a pool's @p count live items in a @p cap slot array. */
static inline void
velo_memstats_pool_sample(velo_memstats_kind_t kind, size_t count, size_t cap)
{
    if (velo_memstats_enabled()) {
        velo_memstats_pool_sample_(kind, count, cap);
    }
}

/** @brief Add (or, negative, remove) @p delta bytes to the reserved ledger. */
static inline void
velo_memstats_arena_chunk(int64_t delta)
{
    if (velo_memstats_enabled()) {
        velo_memstats_arena_chunk_(delta);
    }
}

/**
 * @brief Print the peaks recorded so far to @p out, in the at-exit report's
 *        line format (the shell's `stats` command). Every counter is an
 *        atomic, so this is callable mid-run from any thread.
 * @return false (printing nothing) when recording is off.
 */
bool velo_memstats_dump(FILE *out);

#endif /* VELO_MEMSTATS_H */
