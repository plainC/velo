/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher_hook.h
 * @brief The launcher calls every run makes, through hooks
 *        velo_launcher_request installs.
 *
 * The language cluster boots a requested launcher before its threads, and
 * the stop signal stops it. Both reach it here rather than by name, so an
 * app that never requests a launcher (no `subprocess`) links no launcher.c
 * and no launcher IPC. Private to velo_core.
 */

#ifndef VELO_CORE_LAUNCHER_HOOK_H
#define VELO_CORE_LAUNCHER_HOOK_H

#include <stdbool.h>

/** @brief The launcher's boot and stop (velo_launcher_boot and
 *         velo_launcher_stop), both non-NULL. */
typedef struct {
    bool (*boot)(void);
    void (*stop)(void);
} velo_launcher_hooks_t;

/**
 * @brief Installs @p hooks, a table that lives as long as the process.
 *        Called by velo_launcher_request, before the run starts its
 *        threads. Idempotent.
 */
void velo_launcher_hook_install(const velo_launcher_hooks_t *hooks);

/**
 * @brief The installed boot (velo_launcher_boot), or true when no launcher
 *        was requested: there is nothing to start.
 */
bool velo_launcher_hook_boot(void);

/** @brief The installed stop (velo_launcher_stop), or nothing. */
void velo_launcher_hook_stop(void);

#endif /* VELO_CORE_LAUNCHER_HOOK_H */
