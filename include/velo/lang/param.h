/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file param.h
 * @brief `@param`: a typed compile-time parameter, set by `velo --param`.
 *
 * `const N: int = @param("n", 1000)` declares a parameter named `n` with the
 * default 1000; `velo --param n=200000 prog.velo` sets it. The fold runs in
 * the front end, before the type check, and REWRITES the `@param` into ONE
 * literal of the const's declared type, so the checker, both backends and
 * the compiler queries only ever see an ordinary const.
 *
 * The value is never spliced into source. An int, float or bool value is
 * LEXED and must be exactly one literal of the declared type (an optional
 * leading `-` on a number); a str value is the text itself, escaped into a
 * string literal and read back. Anything else is a compile error naming the
 * parameter.
 *
 * @c meta.c owns the surface (the `g_attrs` row); this file owns the meaning.
 */

#ifndef VELO_LANG_PARAM_H
#define VELO_LANG_PARAM_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/** One `--param name=value`. Both strings BORROW the caller's argument. */
typedef struct {
    const char *name;  /**< The name, NOT NUL-terminated: see @c name_len. */
    size_t name_len;   /**< Length of @c name. */
    const char *value; /**< The text after the first `=`, NUL-terminated. */
    bool used;         /**< A `@param` of this name was folded. */
} velo_lang_param_t;

/** The `--param` values of one compile, in command-line order. */
typedef struct {
    velo_lang_param_t *items; /**< Owned array of @c count entries. */
    size_t count;             /**< Entries in use. */
    size_t cap;               /**< Allocated entries. */
} velo_lang_params_t;

/** @brief Initialize an empty set in place (allocates nothing). */
void velo_lang_params_init(velo_lang_params_t *params);

/** @brief Release the set's array. NULL-safe; leaves it empty. */
void velo_lang_params_destroy(velo_lang_params_t *params);

/**
 * @brief Add one `name=value` argument to @p params.
 *
 * @p arg is BORROWED and must outlive @p params (argv does). The name is the
 * text before the first `=` and must be an identifier; the value may be empty
 * (an empty str). A malformed argument or a name given twice is refused.
 *
 * @return VELO_SUCCESS; VELO_ERROR_INVALID_ARGUMENT with @p diag's message
 *         (line 0: the error is on the command line, not in a file);
 *         VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_params_add(velo_lang_params_t *params,
                                       const char *arg,
                                       velo_lang_eval_diag_t *diag);

/**
 * @brief Fold every `@param` of @p program into a literal.
 *
 * Each `@param` that is the whole value of a module-level const of the MAIN
 * module (mod_id 0) is rewritten in place: to the value @p params gives its
 * name, else to its default. Then every entry of @p params no `@param` used is
 * refused, so a misspelt name cannot silently leave the default in force.
 *
 * Idempotent: a folded program has no `@param` left, so the type checker
 * calls this again with @p params NULL (every default) and changes nothing.
 * A `@param` anywhere else is left for the checker, which refuses it.
 *
 * @param program The PROGRAM node (on a multi-file program, the loader's
 *                merged node); it owns the folded-away arguments.
 * @param params  The `--param` values, or NULL for none.
 * @param diag    On failure: the message, its position and file (@c path is
 *                NULL and @c line 0 for an unknown `--param` name).
 * @return VELO_SUCCESS, VELO_ERROR_LANG_TYPE, or VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_params_apply(velo_ast_node_t *program,
                                         velo_lang_params_t *params,
                                         velo_lang_eval_diag_t *diag);

#endif /* VELO_LANG_PARAM_H */
