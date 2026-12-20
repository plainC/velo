/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file builtin_names.h
 * @brief The one predicate for "is this a BUILTIN name of domain.velo".
 */
#ifndef VELO_LANG_BUILTIN_NAMES_H
#define VELO_LANG_BUILTIN_NAMES_H

#include <stdbool.h>
#include <stddef.h>

/**
 * @brief Is @p name (@p len bytes) a name the front end may PIN to a builtin?
 *
 * True for a bare-name row of the native registry, and for the builtins the
 * checker, the f-string / `with` / `@derive` / parallel-for desugars and the
 * method-to-free-call splice resolve by name without a registry row (`str`,
 * `format`, `Array`, `Tensor`, the container methods, ...). Read by
 * velo_ast_pin_builtin_callee and by the `ast` reify, so a hand-built
 * `Ident(name, pos, True)` on a user name cannot opt it out of the shadow
 * checks.
 */
bool velo_lang_is_builtin_name(const char *name, size_t len);

/**
 * @brief The capability class of the builtin @p name (@p len bytes): its
 *        bare-name registry row's (velo_lang_native_t::uses), else its
 *        by-name entry's; 0 when @p name is no builtin.
 */
unsigned velo_lang_builtin_uses(const char *name, size_t len);

/**
 * @brief The first registry row or by-name builtin with NO capability class,
 *        or a by-name entry a bare registry row shadows; NULL when there is
 *        none. The `native_uses_classified` gate.
 */
const char *velo_lang_builtin_first_unclassified(void);

#endif /* VELO_LANG_BUILTIN_NAMES_H */
