/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file periodic.h
 * @brief A reusable periodic (interval) task built on the one-shot timer.
 *
 * @ref velo_periodic_t is a ready-made task that invokes a callback every
 * @c interval_ms. Between ticks it parks on a @ref velo_task_sleep_ms timer, so
 * it costs nothing while idle and participates in the same wake machinery as
 * any other timer. This is Phase 3 of the timer subsystem (see timer.h); it
 * adds the one thing a naive `sleep` loop gets wrong — **drift-free**
 * scheduling.
 *
 * The schedule is anchored to absolute deadlines (`base + n·interval`), not to
 * "now + interval" measured after each tick, so the tick's own duration does
 * not accumulate lag. A deadline already missed (a slow tick or a coarse wake)
 * is skipped rather than fired as a catch-up burst.
 *
 * Usage: embed @ref velo_task_header_t first (it does), init, queue it, and the
 * runtime drives it:
 * @code
 *   velo_periodic_t ticker;
 *   velo_periodic_init(&ticker, 100, on_tick, ctx);
 *   velo_scheduler_queue_task(sched, &ticker.header);  // queue while INIT
 * @endcode
 *
 * Stops when the callback returns false, or when the task is terminated
 * (@ref velo_task_signal with @c VELO_TASK_SIGNAL_TERMINATE — register the task
 * first to make it a signal target; the terminate path cancels the pending
 * timer).
 *
 * The struct is **caller-owned**. The runtime never frees it: its creation
 * reference stays with the caller, so on completion the scheduler only drops
 * the queue/timer references. Do NOT call @ref velo_task_destroy / drop the
 * reference yourself; once the task has completed, reclaim the storage directly
 * (e.g. @c free it if heap-allocated). There is no @c destroy because the
 * struct owns no resources of its own.
 */

#ifndef VELO_PERIODIC_H
#define VELO_PERIODIC_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

/** @brief Task @c type tag for a periodic task (see @ref velo_task_header_t).
 */
#define VELO_PERIODIC_TASK_TYPE 0x50 /* 'P' */

typedef struct velo_periodic velo_periodic_t;

/**
 * @brief Per-interval callback, invoked on the task's scheduler thread.
 *
 * Return true to keep ticking, false to stop (the task then completes). The
 * callback may read or adjust @c self->interval_ms (the new value applies from
 * the next tick) and @c self->user_data.
 */
typedef bool (*velo_periodic_fn)(velo_periodic_t *self);

/**
 * @brief A periodic task. Embed nothing — this *is* the task; @c header is
 * first so a @c velo_task_header_t* recovered from it works with @c
 * VELO_CONTAINER_OF.
 */
struct velo_periodic {
    velo_task_header_t header; /**< MUST be first. */
    uint32_t interval_ms;  /**< Tick period; may be changed from the tick. */
    velo_periodic_fn tick; /**< Invoked each interval. */
    void *user_data;       /**< Opaque context for @c tick. */
    uint64_t next_ns;      /**< Internal: absolute deadline of the next tick. */
};

/**
 * @brief Initialise a periodic task that invokes @p tick every @p interval_ms.
 *
 * Leaves the task in @c INIT so a subsequent @ref velo_scheduler_queue_task
 * binds its home scheduler. An @p interval_ms of 0 ticks once per scheduler
 * pass.
 *
 * @param p           Storage for the task (caller-owned).
 * @param interval_ms Milliseconds between ticks.
 * @param tick        Per-interval callback (must not be NULL).
 * @param user_data   Opaque context passed through @c self->user_data.
 */
void velo_periodic_init(velo_periodic_t *p, uint32_t interval_ms,
                        velo_periodic_fn tick, void *user_data);

#endif /* VELO_PERIODIC_H */
