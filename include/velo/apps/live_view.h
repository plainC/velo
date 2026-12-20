/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file live_view.h
 * @brief The shell's `stats`: a live view of runtime state.
 *
 * `stats` prints the VELO_SCHEDSTATS / VELO_MEMSTATS histograms and peaks
 * recorded so far, in the at-exit report's own line format. It is a
 * @ref velo_apps_command_t handler; the C half of its row lives in builtins.c.
 * The info function exists only so `help stats` can pull its long-form text
 * from a VELO_TASK_INFO record (the `info_fn` seam); it is never scheduled.
 * `top` is the shell's own, in velo (modules/shell/vsh_top.velo).
 */
#ifndef VELO_APPS_LIVE_VIEW_H
#define VELO_APPS_LIVE_VIEW_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/task.h"

/**
 * @brief `stats`: print the live VELO_SCHEDSTATS and VELO_MEMSTATS reports.
 *
 * @param out            Stream to print to.
 * @param num_schedulers Unused.
 * @param args           Unused.
 * @return 0.
 */
int velo_apps_cmd_stats(FILE *out, uint32_t num_schedulers, const char *args);

/** @brief Info-query-only run_fn carrying `stats`' long-form help. Never run.
 */
velo_task_status_t velo_apps_stats_info(velo_task_header_t *self);

#endif /* VELO_APPS_LIVE_VIEW_H */
