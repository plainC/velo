/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file exit_restore.h
 * @brief What must be put back before the process ends without `atexit`.
 *
 * Every `_exit` and `_Exit` in the runtime runs @ref velo_exit_restore_run
 * first: the second stop signal, the stop deadline's hard exit, a broken
 * stdout's 141 and the emitted code's last-resort exits. A layer that changes
 * process state the next program would inherit (the terminal's modes,
 * velo/term.h) registers its undo here, since core cannot call it by name.
 * A normal exit runs `atexit` instead, which such a layer registers too.
 *
 * A registered function may run in a signal handler, on any thread, at most
 * once per call of the runner, and must be async-signal-safe.
 */
#ifndef VELO_EXIT_RESTORE_H
#define VELO_EXIT_RESTORE_H

#include <stdbool.h>

/** How many functions the table holds. */
#define VELO_EXIT_RESTORE_MAX 4

/** An undo the runner calls; async-signal-safe. */
typedef void (*velo_exit_restore_fn)(void);

/**
 * @brief Adds @p fn to the table, once: a function already there is not added
 *        again. Any thread.
 * @return false when the table is full.
 */
bool velo_exit_restore_add(velo_exit_restore_fn fn);

/** @brief Calls every registered function, the last added first.
 *         Async-signal-safe. */
void velo_exit_restore_run(void);

#endif /* VELO_EXIT_RESTORE_H */
