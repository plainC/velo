/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file shell_command.h
 * @brief Runs one shell command, given as a line, into a stream.
 *
 * The shell's own path is a stage (`vsh.velo`); a test that reads a command's
 * text from a stream runs it with @ref velo_apps_builtin_run instead. The line
 * splits as the commands always took it: the first word, and the rest after a
 * leading trim, or NULL when nothing follows.
 */
#ifndef VELO_TEST_SHELL_COMMAND_H
#define VELO_TEST_SHELL_COMMAND_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/apps/builtins.h"

static void
shell_command_run(FILE *out, uint32_t num_schedulers, const char *line)
{
    char name[64];
    const char *word = line + strspn(line, " \t");
    size_t len = strcspn(word, " \t");
    if (len >= sizeof(name)) {
        len = sizeof(name) - 1;
    }
    memcpy(name, word, len);
    name[len] = '\0';
    const char *args = word + len;
    args += strspn(args, " \t");
    if (!velo_apps_builtin_run(out, num_schedulers, name,
                               *args != '\0' ? args : NULL)) {
        fprintf(out, "velo: %s: command not found\n", name);
    }
}

#endif /* VELO_TEST_SHELL_COMMAND_H */
