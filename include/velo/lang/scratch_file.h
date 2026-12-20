/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file scratch_file.h
 * @brief A temporary read-write stream, deleted at its close, on both
 *        platforms.
 */
#ifndef VELO_LANG_SCRATCH_FILE_H
#define VELO_LANG_SCRATCH_FILE_H

#include <stdio.h>

/** @brief A temporary binary stream, deleted at its close; NULL when none can
 *  be made. On Windows it lives in the user's temporary directory, not a
 *  drive's root (msvcrt's tmpfile(), which a non-administrator cannot write).
 */
FILE *velo_lang_scratch_file(void);

#endif /* VELO_LANG_SCRATCH_FILE_H */
