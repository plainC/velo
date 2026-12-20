/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file lexer_rules.h
 * @brief What a velo token is: the scanner, the keyword table and the escape
 *        rule, shared by the compiler's lexer (lexer.h) and the line lexer
 *        (lexer_line.h), so the two cannot drift.
 *
 * Runtime side: a highlighter in an app reads the same rules as velo itself.
 */
#ifndef VELO_LANG_LEXER_RULES_H
#define VELO_LANG_LEXER_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/formats/regex.h" /* velo_regex_scanner_t */
#include "velo/lang/token.h"    /* velo_token_kind_t */
#include "velo/types.h"         /* velo_error_code_t */

/**
 * @brief The compiled token scanner, built on first use and shared by every
 *        thread; NULL with @p *rc_out set when it cannot be compiled.
 */
const velo_regex_scanner_t *velo_lexer_scanner(velo_error_code_t *rc_out);

/** @brief The keyword kind of identifier @p s (@p len bytes), or
 *         VELO_TOK_IDENT if it is none. */
velo_token_kind_t velo_lexer_keyword_kind(const char *s, uint32_t len);

/**
 * @brief The offset in literal token @p tok (@p len bytes) of the first
 *        backslash that starts an escape the decoders do not take, or
 *        SIZE_MAX; @p *hex gets a refused `\x`'s verdict, else 0. @p is_char
 *        for a char literal (no `{` `}` escape).
 */
size_t velo_lexer_unknown_escape(const char *tok, size_t len, bool is_char,
                                 int *hex);

/** @brief velo_lang_str_hex_escape: the digits after `\x` are not exactly
 *         two hex digits. */
#define VELO_LANG_STR_HEX_BAD_DIGITS (-1)

/**
 * @brief The value of a str / char literal's `\xHH` escape --
 * @p p points just past the `x`, @p avail bytes follow it. Exactly two hex
 * digits, either case; a third character is not part of it. The value is the
 * CODE POINT U+0000-U+00FF (Python's meaning), never a raw byte: both decoders
 * (velo_lang_string_unescape, velo_lang_parse_char_literal) encode it as UTF-8,
 * so a str stays valid UTF-8 (a bytes literal's `\xHH` IS a byte,
 * velo_lang_bytes_unescape). Returns VELO_LANG_STR_HEX_BAD_DIGITS when
 * malformed. The ONE rule: the lexer refuses what it refuses and the decoders
 * read the value through it. velo_lang_render_str_repr writes a control byte,
 * DEL and U+0080-U+00A0 in this spelling.
 */
int velo_lang_str_hex_escape(const char *p, size_t avail);

#endif /* VELO_LANG_LEXER_RULES_H */
