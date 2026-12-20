/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file linked_modules_stage1.c
 * @brief `velo_stage1`'s answer: it carries no velo-written module, because
 *        it is the binary that emits them (docs/two-stage-build.md). The shell
 *        and the module commands are therefore absent from it, and each entry
 *        point reports that as it reports any unregistered module.
 */

#include <stddef.h>

#include "velo/apps/linked_modules.h"

const velo_module_manifest_t *
velo_apps_linked_module(const char *name)
{
    (void)name;
    return NULL;
}
