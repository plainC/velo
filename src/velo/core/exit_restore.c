/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file exit_restore.c
 * @brief The undo table every runtime `_exit` runs (see velo/exit_restore.h).
 */

#include "velo/exit_restore.h"

#include <stdatomic.h>
#include <stddef.h>

/* Slots fill in order and never empty, so the runner reads them lock-free. */
static _Atomic(velo_exit_restore_fn) g_fns[VELO_EXIT_RESTORE_MAX];

bool
velo_exit_restore_add(velo_exit_restore_fn fn)
{
    for (size_t i = 0; i < VELO_EXIT_RESTORE_MAX; i++) {
        velo_exit_restore_fn was = NULL;
        if (atomic_compare_exchange_strong(&g_fns[i], &was, fn) || was == fn) {
            return true;
        }
    }
    return false;
}

void
velo_exit_restore_run(void)
{
    for (size_t i = VELO_EXIT_RESTORE_MAX; i > 0; i--) {
        velo_exit_restore_fn fn = atomic_load(&g_fns[i - 1]);
        if (fn != NULL) {
            fn();
        }
    }
}
