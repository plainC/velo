/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher_internal.h
 * @brief What launcher.c and launcher_win.c share; private to the two.
 */

#ifndef VELO_CORE_LAUNCHER_INTERNAL_H
#define VELO_CORE_LAUNCHER_INTERNAL_H

#include <stddef.h>

/** Checks @p argv and @p env for a launcher request: each of @p env's entries
 * has a name and an `=`, and the program's name is no mark.
 * @return 0 or an errno. */
int velo_launcher_env_check(const char *argv, size_t argv_len, const char *env,
                            size_t env_len);

#endif /* VELO_CORE_LAUNCHER_INTERNAL_H */
