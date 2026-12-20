/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file linked_modules.c
 * @brief Registering a linked velo-written module on first use. The lookup
 *        itself is the binary's: a generated table in `velo`,
 *        linked_modules_stage1.c in `velo_stage1`.
 */

#include "velo/apps/linked_modules.h"

#include <stdbool.h>
#include <stddef.h>

#include "velo/module.h"

bool
velo_apps_linked_module_register(const char *name)
{
    if (velo_module_find(name) != NULL) {
        return true;
    }
    const velo_module_manifest_t *manifest = velo_apps_linked_module(name);
    return manifest != NULL && velo_module_register(manifest) == 0;
}
