/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prelude_tokens.h
 * @brief The prelude's token stream, lexed once at generation time
 * (prelude_tokens.gen.c, written by tools/prelude_tokens_gen.c) so a compile
 * copies it instead of lexing the prelude again.
 *
 * Private to the loader, its test and the generator.
 */
#ifndef VELO_LANG_PRELUDE_TOKENS_H
#define VELO_LANG_PRELUDE_TOKENS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/lexer.h" /* velo_token_list_t */
#include "velo/lang/token.h" /* velo_token_kind_t */

/** A token's position in the prelude source; @c offset is
 * VELO_LANG_PRELUDE_NO_LEXEME for a token whose lexeme pointer is NULL. */
typedef struct {
    velo_token_kind_t kind;
    uint32_t offset;
    uint32_t length;
    uint32_t line;
    uint32_t col;
} velo_lang_prelude_tok_row_t;

/** A `#` comment's position in the prelude source. */
typedef struct {
    uint32_t offset;
    uint32_t len;
    uint32_t line;
    bool trailing;
} velo_lang_prelude_comment_row_t;

/** A top-level range [lo, hi) of the prelude's tokens and its last line
 * holding a token (prelude_select.h reads them). */
typedef struct {
    uint32_t lo;
    uint32_t hi;
    uint32_t last_line;
} velo_lang_prelude_range_row_t;

#define VELO_LANG_PRELUDE_NO_LEXEME UINT32_MAX

/* The generated table (prelude_tokens.gen.c). The comment array holds one
 * placeholder row when the count is 0; so does the range array. */
extern const velo_lang_prelude_tok_row_t velo_lang_prelude_toks[];
extern const size_t velo_lang_prelude_tok_count;
extern const velo_lang_prelude_comment_row_t velo_lang_prelude_comments[];
extern const size_t velo_lang_prelude_comment_count;
extern const velo_lang_prelude_range_row_t velo_lang_prelude_ranges[];
extern const size_t velo_lang_prelude_range_count;
extern const uint64_t velo_lang_prelude_tokens_source_hash;
extern const size_t velo_lang_prelude_tokens_source_len;

/** A 64-bit hash of @p len bytes at @p src: the table's freshness key. */
uint64_t velo_lang_prelude_tokens_hash(const char *src, size_t len);

/** Is @p src the source the table was generated from? */
bool velo_lang_prelude_tokens_fresh(const char *src, size_t len);

/**
 * Fill @p out with the generated token list of @p src, exactly what
 * velo_lexer_run would produce (a private source copy, lexemes into it). False,
 * with @p out zeroed, when @p src is not the source the table was generated
 * from (a stale table: the caller lexes) or on allocation failure.
 */
bool velo_lang_prelude_tokens_fill(const char *src, size_t len,
                                   velo_token_list_t *out);

/** How many fills of this process succeeded: a test's proof that the loader
 * took the table, not the lexer. */
size_t velo_lang_prelude_tokens_fill_count(void);

#endif /* VELO_LANG_PRELUDE_TOKENS_H */
