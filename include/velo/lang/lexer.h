/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lexer.h
 * @brief domain.velo lexer: source bytes -> token stream.
 *
 * The lexer drives the Velo regex scanner (velo_regex_scanner_t) over the
 * source for the token bodies, and layers Python-style indentation
 * (INDENT/DEDENT/NEWLINE, 4-space unit) on top as a driver pass. The produced
 * token list owns a private copy of the source, so token lexemes (pointers into
 * that copy) stay valid for the list's lifetime. See docs/lang/README.md.
 */
#ifndef VELO_LANG_LEXER_H
#define VELO_LANG_LEXER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/token.h"
#include "velo/types.h" /* velo_error_code_t */

/** Size of the human-readable error buffer in a token list. */
#define VELO_LEXER_ERROR_MAX 160

/**
 * The lexer's indentation cap — the ONE bound on lexical block nesting, and
 * the size a downstream per-nesting-level stack derives from WHEN its
 * argument is "the lexer refuses first" (each block costs an indentation
 * level, so such a stack cannot overflow before the lexer errors). Derivers
 * today: the lexer's own indent stack, the VM compiler's Domain-name stack
 * (VELO_LANG_MAX_DOMAIN_DEPTH) and the checker's (tc_t.domains) — each
 * keeps a loud overflow arm anyway, as defence-in-depth rather than trust.
 * Two per-nesting bounds deliberately do NOT derive from this: the VM's
 * VELO_VM_MAX_DOMAIN_DEPTH (vm.c — a DYNAMIC recursion ceiling with no
 * lexical bound) and codegen's VELO_CG_MAX_DOMAIN_DEPTH
 * (codegen_internal.h — a decline threshold, far below this). A copy of 64
 * that is only cross-referenced by comment
 * could drift and turn the "lexer refuses
 * first" argument false silently (measured false once already, at 16 — see
 * compiler.c's VELO_LANG_MAX_DOMAIN_DEPTH note).
 */
#define VELO_LANG_MAX_INDENT 64

/**
 * @struct velo_comment_t
 * @brief A `#` comment the lexer set aside (it emits no token).
 *
 * @c text points into the token list's owned source copy (like a token lexeme),
 * so it stays valid for the list's lifetime. The parser drains these onto the
 * AST nodes they document (lead / trailing), and the C backend folds them into
 * the generated source.
 */
typedef struct velo_comment {
    const char *text; /**< From the `#` to end-of-line; not NUL-terminated. */
    uint32_t len;     /**< Byte length (excludes the newline). */
    uint32_t line;    /**< 1-based source line. */
    bool trailing;    /**< true = inline after code; false = own-line. */
} velo_comment_t;

/**
 * @struct velo_token_list_t
 * @brief A lexed token stream plus the source copy its lexemes point into.
 *
 * Always terminated by a @ref VELO_TOK_EOF token. On a lexing error the stream
 * ends with a @ref VELO_TOK_ERROR token and @c error / @c error_line / @c
 * error_col / @c error_msg describe it. Release with @ref
 * velo_token_list_destroy.
 */
typedef struct velo_token_list {
    velo_token_t *tokens; /**< Growable token array (ends with EOF). */
    size_t count;         /**< Number of tokens. */
    size_t cap;           /**< Allocated slots. */

    char *source;      /**< Owned NUL-terminated copy of the source. */
    size_t source_len; /**< Length of @c source (excluding the NUL). */

    velo_comment_t
        *comments;        /**< `#` comments, in source order (may be NULL). */
    size_t comment_count; /**< Number of comments. */
    size_t comment_cap;   /**< Allocated comment slots. */

    velo_error_code_t error; /**< VELO_SUCCESS, or the first lexing error. */
    uint32_t error_line;     /**< 1-based line of the error (0 if none). */
    uint32_t error_col;      /**< 1-based column of the error (0 if none). */
    char error_msg[VELO_LEXER_ERROR_MAX]; /**< Human-readable detail. */
} velo_token_list_t;

/**
 * @brief Lexes @p source (@p length bytes) into @p out.
 *
 * @p out is fully initialised by this call (no prior init needed); it takes a
 * private copy of @p source, so the caller's buffer need not outlive it. Always
 * appends a trailing @ref VELO_TOK_EOF. Returns @ref VELO_SUCCESS on a clean
 * lex, or @ref VELO_ERROR_LANG_SYNTAX / @ref VELO_ERROR_LANG_INDENT on a lexing
 * error (the partial stream + error fields are still populated and must be
 * freed). @ref VELO_ERROR_INVALID_ARGUMENT if @p source or @p out is NULL;
 * @ref VELO_ERROR_OUT_OF_MEMORY on allocation failure.
 *
 * @param source Source bytes (need not be NUL-terminated).
 * @param length Byte count.
 * @param out    Receives the token list; release with velo_token_list_destroy.
 */
velo_error_code_t velo_lexer_run(const char *source, size_t length,
                                 velo_token_list_t *out);

/**
 * @brief Releases a token list (its token array and source copy). NULL-safe;
 *        leaves the struct zeroed so a re-run or double-destroy is safe.
 */
void velo_token_list_destroy(velo_token_list_t *list);

#endif /* VELO_LANG_LEXER_H */
