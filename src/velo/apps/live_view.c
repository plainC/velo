/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/live_view.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/memstats.h"
#include "velo/schedstats.h"
#include "velo/task.h"
#include "velo/text_out.h"

int
velo_apps_cmd_stats(FILE *out, uint32_t num_schedulers, const char *args)
{
    (void)num_schedulers;
    (void)args;
    bool sched = velo_schedstats_dump(out);
    bool mem = velo_memstats_dump(out);
    if (!sched && !mem) {
        velo_text_puts("stats: no recording is on; start the process with "
                       "VELO_SCHEDSTATS=1 and/or VELO_MEMSTATS=1\n",
                       out);
    } else if (!sched) {
        velo_text_puts("stats: scheduler latency recording is off "
                       "(VELO_SCHEDSTATS=1 enables it)\n",
                       out);
    } else if (!mem) {
        velo_text_puts(
            "stats: memory recording is off (VELO_MEMSTATS=1 enables it)\n",
            out);
    }
    return 0;
}

velo_task_status_t
velo_apps_stats_info(velo_task_header_t *self)
{
    VELO_TASK_INFO(
        0, 1, 0, "stats", "Live runtime statistics",
        .help = "stats  print what VELO_SCHEDSTATS=1 (slice length and "
                "ready-queue wait\n"
                "  histograms, per scheduler) and VELO_MEMSTATS=1 (arena and "
                "pool peaks)\n"
                "  have recorded so far, in the same lines the at-exit report "
                "writes\n"
                "  (tools/latency_report.sh and memory_report.sh parse them). "
                "Per-task\n"
                "  memory is not accounted yet.");
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    return VELO_TASK_STATUS_FAILURE; /* never scheduled */

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}
