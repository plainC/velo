/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_daemon.h
 * @brief bench_lang_eval's daemon section (docs/bench-method.md, "Daemon
 *        mode").
 */
#ifndef VELO_BENCH_DAEMON_H
#define VELO_BENCH_DAEMON_H

#include <stdbool.h>

/**
 * @brief Starts a daemon of the velo binary @p velo under a throwaway runtime
 *        directory, prints the section and stops it. With @p quick each
 *        figure is one request (the exit-status check).
 * @return 0, or 1 when a request failed (the harness's exit status). A
 *         missing binary, and Windows, print n/a and return 0.
 */
int bench_daemon_report(const char *velo, bool quick);

#endif /* VELO_BENCH_DAEMON_H */
