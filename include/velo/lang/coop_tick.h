/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file coop_tick.h
 * @brief When a cooperative loop yields: the one rule both backends call.
 *
 * A `coop for` / `coop while` back-edge calls velo_coop_tick(): the VM's
 * COOP_TICK op and the C backend's emitted back-edge alike, so the two cannot
 * yield by different rules. A loop yields once its slice has run
 * VELO_CONFIG_COOP_BUDGET_NS or VELO_CONFIG_COOP_TICKS back-edges, whichever
 * comes first.
 *
 * The clock is read only when a countdown of back-edges expires; the next
 * countdown (the stride) doubles while a stride takes well under
 * VELO_CONFIG_COOP_CHECK_NS and halves while it takes well over, so a heavy
 * body is checked at every iteration and a cheap one about once per check
 * interval (docs/parallel-for.md section 14.1). A body that turns heavy after
 * a cheap run may still run one stride (at most VELO_CONFIG_COOP_TICKS / 2
 * back-edges) before the next clock read.
 *
 * A state belongs to one slice. The C backend declares a fresh one per slice;
 * the VM keeps one per task, and a check made in a later slice than the one
 * the state counted starts it again (the scheduler's slice start, read through
 * velo_scheduler_slice_start_ns(), tells the slices apart). A task driven
 * step by step inside another task's slice (velo_task_drive) sees that
 * slice's start, so past the budget each step runs one iteration.
 */
#ifndef VELO_LANG_COOP_TICK_H
#define VELO_LANG_COOP_TICK_H

#include <stdbool.h>
#include <stdint.h>

/** One slice's cooperative-loop accounting. Initialise with
 *  @ref VELO_COOP_TICK_INIT; touch it only through the functions below. */
typedef struct velo_coop_tick {
    int64_t left;      /**< back-edges until the next check */
    int64_t stride;    /**< the countdown the last check set */
    int64_t ticks;     /**< back-edges this slice, as of the last check */
    uint64_t slice_ns; /**< the slice start the state counts (0: none) */
    uint64_t t0_ns;    /**< the time origin of the slice (0: not begun) */
    uint64_t last_ns;  /**< the clock at the last check */
} velo_coop_tick_t;

/** A state whose first back-edge checks the clock. */
#define VELO_COOP_TICK_INIT {1, 1, 0, 0, 0, 0}

/**
 * The check behind velo_coop_tick(), with the clock injected (a unit test
 * drives it with made-up times).
 * @param s        The slice state.
 * @param slice_ns The running slice's start (velo_scheduler_slice_start_ns()),
 *                 or 0 off a scheduler: the first check then starts the clock.
 * @param now_ns   The clock now, on the same clock as @p slice_ns.
 * @return true when the loop must yield now (the state is then reset for the
 *         next slice); false with the next countdown set.
 */
bool velo_coop_tick_check(velo_coop_tick_t *s, uint64_t slice_ns,
                          uint64_t now_ns);

/** velo_coop_tick_check() on the running slice's start and the host clock. */
bool velo_coop_tick_due(velo_coop_tick_t *s);

/**
 * Charge one back-edge.
 * @return true when the loop must yield before its next iteration.
 */
static inline bool
velo_coop_tick(velo_coop_tick_t *s)
{
    if (--s->left > 0) {
        return false;
    }
    return velo_coop_tick_due(s);
}

/** Charge @p n back-edges a jump skipped (a named `break`/`continue` out of
 *  @p n inner coop loops); the yield comes at the next back-edge. */
static inline void
velo_coop_tick_charge(velo_coop_tick_t *s, int64_t n)
{
    s->left -= n;
}

#endif /* VELO_LANG_COOP_TICK_H */
