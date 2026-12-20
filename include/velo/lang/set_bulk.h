/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file set_bulk.h
 * @brief The names of the Set algebra calls (`union`, `update`, `issubset`,
 *        ...) and what each runs (velo/lang/cgkeyed_bulk.h): one table the
 *        checker, the VM compiler and natives, and the C generator read.
 *
 * `a | b` and `a.union(b)` reach both backends as the call `union(a, b)`;
 * `a |= b` as `update(a, b)`; `&=` `-=` `^=` as the internal names
 * `intersection_update`, `difference_update` and
 * `symmetric_difference_update`, which no program may call (naming.md R109).
 * A Dict takes `union` (`d | o`) and `update` (`d |= o`, `d.update(o)`).
 */
#ifndef VELO_LANG_SET_BULK_H
#define VELO_LANG_SET_BULK_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/token.h" /* velo_token_kind_t */

/** The shape of a Set algebra call. */
typedef enum velo_lang_set_bulk_form {
    VELO_LANG_SET_BULK_NONE,   /**< not a Set algebra name */
    VELO_LANG_SET_BULK_NEW,    /**< a new Set (`union`, ...) */
    VELO_LANG_SET_BULK_UPDATE, /**< in place, returns None (`update`, ...) */
    VELO_LANG_SET_BULK_TEST    /**< a bool (`issubset`, ...) */
} velo_lang_set_bulk_form_t;

/** The form of the call named @p name, and in @p op its
 *  velo_cgkeyed_bulk_op (NEW / UPDATE) or velo_cgkeyed_bulk_test_op (TEST). */
velo_lang_set_bulk_form_t velo_lang_set_bulk_of(const char *name, uint32_t len,
                                                int *op);

/** Is @p name one a program may call as a Set method (the internal
 *  `*_update` names are not)? */
bool velo_lang_set_bulk_is_method(const char *name, uint32_t len);

/** Does the call named @p name also apply to a Dict (`union` is `d | o`,
 *  `update` is `d |= o` and `d.update(o)`; only `update` is a Dict method)? */
bool velo_lang_set_bulk_dict_ok(const char *name, uint32_t len);

/** The call a Set operator lowers to: `|` -> "union" (or, @p in_place,
 *  "update"), `&` `-` `^` likewise; NULL for any other operator. */
const char *velo_lang_set_bulk_name_of(velo_token_kind_t binop, bool in_place);

#endif /* VELO_LANG_SET_BULK_H */
