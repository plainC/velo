/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file scaffold.h
 * @brief `velo --new`: start a Velo application in a directory.
 *
 * Writes a template's files (main.velo, README.md, CMakeLists.txt,
 * .gitignore) and the guide for AI assistants (CLAUDE.md and AGENTS.md, the
 * text of docs/velo-for-agents.md as it stood at build time). The templates
 * are real files under templates/new/, embedded by cmake/embed_templates.cmake.
 */
#ifndef VELO_APPS_SCAFFOLD_H
#define VELO_APPS_SCAFFOLD_H

#include <stdbool.h>
#include <stdio.h>

/** @brief The default template of `velo --new`. */
#define VELO_APPS_SCAFFOLD_DEFAULT_TEMPLATE "hello"

/** @brief Print the template names, one per line, to @p out. */
void velo_apps_scaffold_list(FILE *out);

/**
 * @brief Write template @p tmpl into directory @p dir.
 *
 * The directory is created (with its parents) when absent. An existing
 * non-empty directory is refused unless @p force; with @p force an existing
 * file of the same name is overwritten and other files are left alone. The
 * application's name, for the `@NAME@` placeholder in the files, is the last
 * component of @p dir with every character outside [A-Za-z0-9_-] turned into
 * '_' ("app" if nothing is left).
 *
 * @param dir   Directory to fill. Not NULL.
 * @param tmpl  Template name, or NULL for the default.
 * @param force Allow a non-empty directory.
 * @param err   Where diagnostics go. Not NULL.
 * @return 0 on success; 2 when the request is refused (unknown template,
 *         non-empty directory without @p force, @p dir not a directory);
 *         1 when a write fails.
 */
int velo_apps_scaffold_new(const char *dir, const char *tmpl, bool force,
                           FILE *err);

#endif /* VELO_APPS_SCAFFOLD_H */
