/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file coop_tick.c
 * @brief The cooperative-loop yield rule (velo/lang/coop_tick.h).
 */

#include "velo/lang/coop_tick.h"

#include <stdbool.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/scheduler.h"
#include "velo/timer.h"

bool
velo_coop_tick_check(velo_coop_tick_t *s, uint64_t slice_ns, uint64_t now_ns)
{
    if (s->t0_ns == 0 || s->slice_ns != slice_ns) {
        /* The first check of a slice. The stride that just expired is
         * counted below even when it began in an earlier slice (the VM's
         * state outlives a slice): an overcount of at most one stride. */
        s->slice_ns = slice_ns;
        s->t0_ns = slice_ns != 0 ? slice_ns : now_ns;
        s->last_ns = s->t0_ns;
        s->ticks = 0;
    }
    /* left <= 0 here; below 0 when a jump charged skipped back-edges */
    s->ticks += s->stride - s->left;
    if (now_ns - s->t0_ns >= VELO_CONFIG_COOP_BUDGET_NS ||
        s->ticks >= VELO_CONFIG_COOP_TICKS) {
        *s = (velo_coop_tick_t)VELO_COOP_TICK_INIT;
        return true;
    }
    uint64_t span = now_ns - s->last_ns;
    s->last_ns = now_ns;
    if (span < VELO_CONFIG_COOP_CHECK_NS / 2 &&
        s->stride < VELO_CONFIG_COOP_TICKS) {
        s->stride *= 2;
    } else if (span > VELO_CONFIG_COOP_CHECK_NS * 2 && s->stride > 1) {
        s->stride /= 2;
    }
    /* Never past the tick ceiling: a cheap loop yields at exactly
     * VELO_CONFIG_COOP_TICKS back-edges. */
    if (s->stride > VELO_CONFIG_COOP_TICKS - s->ticks) {
        s->stride = VELO_CONFIG_COOP_TICKS - s->ticks;
    }
    s->left = s->stride;
    return false;
}

bool
velo_coop_tick_due(velo_coop_tick_t *s)
{
    return velo_coop_tick_check(s, velo_scheduler_slice_start_ns(),
                                velo_clock_host_ns());
}
