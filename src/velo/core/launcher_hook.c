/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher_hook.c
 * @brief The launcher hooks (see launcher_hook.h).
 */

#include "velo/core/launcher_hook.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

static _Atomic(const velo_launcher_hooks_t *) g_hooks;

void
velo_launcher_hook_install(const velo_launcher_hooks_t *hooks)
{
    atomic_store_explicit(&g_hooks, hooks, memory_order_release);
}

bool
velo_launcher_hook_boot(void)
{
    const velo_launcher_hooks_t *h =
        atomic_load_explicit(&g_hooks, memory_order_acquire);
    return h == NULL || h->boot();
}

void
velo_launcher_hook_stop(void)
{
    const velo_launcher_hooks_t *h =
        atomic_load_explicit(&g_hooks, memory_order_acquire);
    if (h != NULL) {
        h->stop();
    }
}
