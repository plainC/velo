/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lang_limits.h
 * @brief The language's fixed limits: ONE table the checker enforces (a
 * message at the source position) and each backend's own constant is
 * `_Static_assert`ed equal to, so a program is accepted or refused the same
 * on both.
 *
 * Constants only (no system header): a backend or the checker includes it
 * for the numbers; the rule that reads them is typecheck_limits.c.
 */
#ifndef VELO_LANG_LIMITS_H
#define VELO_LANG_LIMITS_H

/** The limits table: X(id, value). */
#define VELO_LANG_LIMITS_TABLE(X)                                              \
    X(SELECT_ARMS, 32)                                                         \
    X(DEFERS, 32)                                                              \
    X(TASK_PARAMS, 16)                                                         \
    X(METHOD_PARAMS, 32)                                                       \
    X(CAPTURES, 32)                                                            \
    X(LOOP_DEPTH, 32)

/** One row's value: VELO_LANG_LIMIT_<id>. */
enum {
#define VELO_LANG_LIMIT_ROW(id, value) VELO_LANG_LIMIT_##id = (value),
    VELO_LANG_LIMITS_TABLE(VELO_LANG_LIMIT_ROW)
#undef VELO_LANG_LIMIT_ROW
};

#endif /* VELO_LANG_LIMITS_H */
