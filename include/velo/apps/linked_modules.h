/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file linked_modules.h
 * @brief The velo-written modules this binary carries: the shell (`vsh`) and
 *        its command modules, by name.
 *
 * The build is two-stage (docs/two-stage-build.md): `velo_stage1` is the
 * whole compiler without these modules, and it emits their C for the final
 * `velo`. So whether a module is linked in is a property of the BINARY, and
 * the apps code asks here instead of naming a manifest symbol: in the final
 * binary the answer is a generated table (`VELO_APPS_VELO_MODULES`,
 * src/CMakeLists.txt), in stage 1 it is always NULL.
 */
#ifndef VELO_APPS_LINKED_MODULES_H
#define VELO_APPS_LINKED_MODULES_H

#include <stdbool.h>

#include "velo/module.h" /* velo_module_manifest_t */

/**
 * @brief The manifest of the linked velo-written module @p name, or NULL when
 *        this binary does not carry it (always NULL in stage 1).
 * @param name The module's name (its source's stem: `echo`, `vsh`). Not NULL.
 */
const velo_module_manifest_t *velo_apps_linked_module(const char *name);

/**
 * @brief Register the linked module @p name unless it is registered already.
 *
 * Not synchronised, like @ref velo_module_register: the caller serialises
 * (each caller's comment says how).
 * @param name The module's name. Not NULL.
 * @return true when @p name is registered on return; false when this binary
 *         does not carry it or the registry refused it.
 */
bool velo_apps_linked_module_register(const char *name);

#endif /* VELO_APPS_LINKED_MODULES_H */
