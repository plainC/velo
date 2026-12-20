/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file lexer_line.h
 * @brief The lexer one line at a time, for a highlighter.
 *
 * velo_lexer_run lexes a whole source and stops at its first error; an editor
 * colours one line at a time, keeps going past an error, and needs the blanks
 * and comments the lexer drops. This entry reads the SAME scanner rules,
 * keyword table and escape check as velo_lexer_run (lexer_rules.h), so a
 * colouring cannot drift from the language. The only state a line carries
 * into the next is whether a triple-quoted string is still open. Indentation
 * and bracket depth are layout, not tokens, and are not tracked.
 *
 * A single-quoted literal ("…", '…', f/r/b"…") ends on its line in both: a
 * quote with no closer on the line is an error in velo_lexer_run and shows
 * here as VELO_TOK_ERROR.
 *
 * Runtime side, so a highlighter in an app links it (the standard module
 * velo.syntax, through an `@extern`); the VM's binding resolves it in the
 * executable.
 */
#ifndef VELO_LANG_LEXER_LINE_H
#define VELO_LANG_LEXER_LINE_H

#include <stdint.h>

#include "velo/lang/token.h" /* VELO_TOK_KIND_COUNT */

/** Line state: between tokens. */
#define VELO_LEXER_LINE_CODE 0
/** Line state: inside a triple-quoted string still open at the line's end. */
#define VELO_LEXER_LINE_STRING 1

/** Kind code: the end of the line (no token). */
#define VELO_LEXER_LINE_END (-1)
/** Kind code: a run of blanks, which the lexer skips. */
#define VELO_LEXER_LINE_SPACE ((int64_t)VELO_TOK_KIND_COUNT)
/** Kind code: a `#` comment to the end of the line, which the lexer sets
 *  aside. */
#define VELO_LEXER_LINE_COMMENT ((int64_t)VELO_TOK_KIND_COUNT + 1)

/**
 * @brief The token that starts at byte @p from of @p line.
 *
 * @p line is one line of @p length bytes, without its newline (a carriage
 * return before it is a blank). @p state is the state at @p from
 * (@ref VELO_LEXER_LINE_CODE, or @ref VELO_LEXER_LINE_STRING to go on with an
 * open triple-quoted string). Returns the token's kind code: a
 * velo_token_kind_t, @ref VELO_LEXER_LINE_SPACE, @ref VELO_LEXER_LINE_COMMENT,
 * or @ref VELO_LEXER_LINE_END at or past the end of the line (and for a NULL
 * @p line). VELO_TOK_ERROR is a byte no rule matches, or a token
 * velo_lexer_run refuses (an unknown escape, a reserved identifier); the line
 * goes on after it. velo_lexer_line_kind_name names a code.
 *
 * @p *end receives the byte after the token, @p *state_after the state there:
 * STRING only when an open triple-quoted string runs to the end of the line.
 * Either may be NULL.
 */
int64_t velo_lexer_line_token(const char *line, int64_t length, int64_t from,
                              int64_t state, int64_t *end,
                              int64_t *state_after);

/**
 * @brief The name of kind code @p code: velo_token_kind_name's spelling for a
 *        token ("KW_TASK", "IDENT", "STRING", "ERROR", ...), "SPACE",
 *        "COMMENT", or "" for @ref VELO_LEXER_LINE_END and any other code.
 *        A static string.
 */
const char *velo_lexer_line_kind_name(int64_t code);

#endif /* VELO_LANG_LEXER_LINE_H */
