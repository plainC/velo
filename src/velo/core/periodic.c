/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file periodic.c
 * @brief Periodic (interval) task built on the one-shot timer (see periodic.h).
 *
 * Each tick re-arms a @ref velo_task_sleep_ms timer for the next absolute
 * deadline, so the schedule does not drift with the tick's own duration.
 */

#include "velo/periodic.h"

#include <stddef.h>

#include "velo/macros.h"
#include "velo/task.h"
#include "velo/timer.h"

#define VELO_NS_PER_MS 1000000ull

/* user_state values across the sleep/resume boundary. */
VELO_TASK_STATES_2(PER_ARM, PER_TICK);

static velo_task_status_t
velo_periodic_run(velo_task_header_t *self)
{
    velo_periodic_t *p = VELO_CONTAINER_OF(self, velo_periodic_t, header);

    VELO_TASK_INFO(0, 1, 0, "periodic", "Drift-free interval task",
                   .flags = VELO_TASK_FLAG_PERIODIC);

    /* The first run arrives in INIT (queued fresh, so velo_scheduler_queue_task
     * could bind the home scheduler); later runs arrive in READY after a timer
     * wake. Both fall through to the user_state dispatch; TERMINATING unwinds.
     */
    switch (self->sched_state) {
    case VELO_TASK_STATUS_INFO:
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    case VELO_TASK_STATUS_INIT:
    case VELO_TASK_STATUS_READY:
        break;
    case VELO_TASK_STATUS_TERMINATING:
        goto terminate;
    default:
        VELO_TASK_FAIL(self);
    }

    VELO_TASK_READY_ENTER_2(self, PER_ARM, PER_TICK);

PER_ARM_label:
    /* Anchor the schedule and park until the first deadline. */
    p->next_ns =
        velo_clock_now_ns() + (uint64_t)p->interval_ms * VELO_NS_PER_MS;
    self->user_state = PER_TICK;
    return velo_task_sleep_ms(self, p->interval_ms);

PER_TICK_label:
    if (!p->tick(p)) {
        VELO_TASK_SUCCEED(self);
    }

    {
        /* Advance to the next absolute deadline (drift-free), skipping any
         * deadline already in the past so a slow tick does not fire a burst. */
        uint64_t interval_ns = (uint64_t)p->interval_ms * VELO_NS_PER_MS;
        uint64_t now = velo_clock_now_ns();
        if (interval_ns == 0) {
            p->next_ns = now;
        } else {
            p->next_ns += interval_ns;
            while (p->next_ns <= now) {
                p->next_ns += interval_ns;
            }
        }
        uint64_t rel_ns = p->next_ns - now;
        uint32_t rel_ms =
            (uint32_t)((rel_ns + VELO_NS_PER_MS - 1) / VELO_NS_PER_MS);
        self->user_state = PER_TICK;
        return velo_task_sleep_ms(self, rel_ms);
    }

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
velo_periodic_init(velo_periodic_t *p, uint32_t interval_ms,
                   velo_periodic_fn tick, void *user_data)
{
    if (!p) {
        return;
    }
    velo_task_header_init(&p->header, VELO_PERIODIC_TASK_TYPE,
                          velo_periodic_run);
    p->interval_ms = interval_ms;
    p->tick = tick;
    p->user_data = user_data;
    p->next_ns = 0;
}
