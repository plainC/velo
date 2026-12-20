/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file exit_kind.h
 * @brief The exit kinds alone: what the runtime's generator trace names
 *        without reaching the compiler's plan (velo/lang/exit_plan.h).
 */
#ifndef VELO_LANG_EXIT_KIND_H
#define VELO_LANG_EXIT_KIND_H

/** What kind of escape an exit is. */
typedef enum velo_lang_exit_kind {
    VELO_LANG_EXIT_RETURN,    /**< `return` (the RETURN node). */
    VELO_LANG_EXIT_FAIL,      /**< `fail e` (the FAIL node). */
    VELO_LANG_EXIT_PROPAGATE, /**< `<expr> !`'s error edge (the TRYPROP). */
    VELO_LANG_EXIT_BREAK,     /**< `break [label]` (the BREAK node). */
    VELO_LANG_EXIT_CONTINUE,  /**< `continue [label]` (the CONTINUE node). */
    /** A `with Domain()` body falling off its end (the WITH node), or a
     * `with d.transaction():` body reaching its commit (the TRANSACTION). */
    VELO_LANG_EXIT_FALL_THROUGH,
    VELO_LANG_EXIT_KIND_COUNT
} velo_lang_exit_kind_t;

#endif /* VELO_LANG_EXIT_KIND_H */
