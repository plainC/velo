/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prelude_select.h
 * @brief Which prelude declarations a program can reach, chosen from the
 * tokens of its modules before the prelude is parsed.
 *
 * A program pays for the prelude declarations it reaches, not the whole
 * module: the loader parses only the declarations a module names (`enumerate`,
 * `TaskFault`), those the checker or the parser can rewrite a module's code
 * into (the triggers of VELO_PRELUDE_HELPERS: `zip`, `<`, a slice
 * assignment), and what those declarations name in turn. The choice reads
 * spellings, so it over-approximates and never under-approximates for source
 * a module spells; code that is made at check time from something else (a
 * `@derive`, a `@macro`, a `Mock[P]`) and an explicit `prelude` reference
 * take the whole prelude. A helper the choice still missed is the checker's
 * loud "needs the prelude" error, never a silent change.
 *
 * Private to the loader and the token-table generator.
 */
#ifndef VELO_LANG_PRELUDE_SELECT_H
#define VELO_LANG_PRELUDE_SELECT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/lexer.h"          /* velo_token_list_t */
#include "velo/lang/prelude_tokens.h" /* velo_lang_prelude_tok_row_t */
#include "velo/lang/token.h"          /* velo_token_t */
#include "velo/types.h"               /* velo_error_code_t */

/** The prelude's tokens as the choice reads them: a lexed list, or the
 * generated table's rows over the embedded source (no copy made). */
typedef struct {
    const velo_token_t *toks; /**< a lexed prelude, or NULL for the rows */
    const velo_lang_prelude_tok_row_t *rows; /**< the table's rows */
    const char *source; /**< what the rows' offsets index */
    size_t count;       /**< tokens (or rows), the EOF included */
    /** The table's top-level ranges with the rows (NULL: computed). */
    const velo_lang_prelude_range_row_t *ranges;
    size_t nranges;
} velo_prelude_tokens_t;

/** What a program needs of the prelude. */
typedef enum {
    VELO_PRELUDE_NEEDS_NONE, /**< nothing: the prelude is not loaded */
    VELO_PRELUDE_NEEDS_SOME, /**< the ranges marked kept */
    VELO_PRELUDE_NEEDS_ALL,  /**< the whole module */
} velo_prelude_needs_t;

/** One top-level range [lo, hi) of the prelude's tokens. */
typedef struct {
    size_t lo;
    size_t hi;
    uint32_t last_line; /**< its last line holding a token */
    bool keep;
} velo_prelude_range_t;

/** The choice: what is needed and, for SOME, which ranges are kept. */
typedef struct {
    velo_prelude_needs_t needs;
    velo_prelude_range_t *ranges; /**< owned */
    size_t nranges;
} velo_prelude_choice_t;

/**
 * @brief The top-level ranges of @p pre (each starts at a token that begins a
 * line at indentation 0, a decorator run joining the declaration below it),
 * written to @p out when it is non-NULL, @c keep false.
 * @return How many there are.
 */
size_t velo_lang_prelude_split(const velo_prelude_tokens_t *pre,
                               velo_prelude_range_t *out);

/**
 * @brief Choose the prelude declarations the modules @p mods (@p nmods token
 * lists, the prelude's own excluded) can reach in the prelude @p pre.
 *
 * @param out     Filled on success; release with
 *                velo_lang_prelude_choice_destroy.
 * @param missing Set, with VELO_ERROR_LANG_NAME returned, to the `_<name>`
 *                of a VELO_PRELUDE_HELPERS row the prelude does not declare
 *                (a static string).
 * @return VELO_SUCCESS, VELO_ERROR_LANG_NAME (@p missing), or
 *         VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_prelude_choose(const velo_prelude_tokens_t *pre,
                                           const velo_token_list_t *const *mods,
                                           size_t nmods,
                                           velo_prelude_choice_t *out,
                                           const char **missing);

/**
 * @brief Cut @p list, the whole prelude as @p choice was made over (the same
 * tokens), down to its kept ranges, the EOF and their comments, in source
 * order. A choice of ALL leaves it whole.
 */
void velo_lang_prelude_choice_apply(const velo_prelude_choice_t *choice,
                                    velo_token_list_t *list);

/** @brief Release what @p choice owns (NULL-safe). */
void velo_lang_prelude_choice_destroy(velo_prelude_choice_t *choice);

#endif /* VELO_LANG_PRELUDE_SELECT_H */
