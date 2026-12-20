/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file token.h
 * @brief Token kinds and the token record for the domain.velo lexer.
 *
 * Passive data only (kinds enum + the token struct + a name lookup). The lexer
 * (lexer.h) produces a stream of these; the parser consumes them. See
 * docs/lang/README.md.
 */
#ifndef VELO_LANG_TOKEN_H
#define VELO_LANG_TOKEN_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @enum velo_token_kind_t
 * @brief Every token the Phase-1 lexer can emit.
 *
 * Keywords are recognised by the driver re-classifying an identifier against a
 * fixed table, so they are not separate scanner rules. INDENT/DEDENT/NEWLINE
 * are synthesised by the indentation driver, not matched by a regex rule.
 */
typedef enum velo_token_kind {
    /* Structural / layout. */
    VELO_TOK_EOF = 0, /**< End of input. */
    VELO_TOK_NEWLINE, /**< Logical end of a line. */
    VELO_TOK_INDENT,  /**< Indentation increased one level. */
    VELO_TOK_DEDENT,  /**< Indentation decreased one level. */

    /* Literals and names. */
    VELO_TOK_IDENT,    /**< Identifier (non-keyword). */
    VELO_TOK_INT,      /**< Integer literal, e.g. 42. */
    VELO_TOK_FLOAT,    /**< Float literal, e.g. 3.14. */
    VELO_TOK_STRING,   /**< String literal, "…". */
    VELO_TOK_FSTRING,  /**< Formatted string literal, f"…". */
    VELO_TOK_RSTRING,  /**< Raw string literal, r"…" (escapes not decoded). */
    VELO_TOK_CHAR,     /**< Char literal, '…' (one Unicode code point). */
    VELO_TOK_BYTES,    /**< Bytes literal, b"…" (ASCII body, \xHH escapes). */
    VELO_TOK_DURATION, /**< Duration literal, e.g. 50ms / 1s. */
    VELO_TOK_SIZE,     /**< Size literal, e.g. 300KB (an int of bytes). */

    /* Keywords. */
    VELO_TOK_KW_TASK,
    VELO_TOK_KW_ASYNC,
    VELO_TOK_KW_STRUCT,
    VELO_TOK_KW_PROTOCOL,
    VELO_TOK_KW_DEF,
    VELO_TOK_KW_RETURN,
    VELO_TOK_KW_IF,
    VELO_TOK_KW_ELIF,
    VELO_TOK_KW_ELSE,
    VELO_TOK_KW_FOR,
    VELO_TOK_KW_IN,
    VELO_TOK_KW_WHILE,
    VELO_TOK_KW_BREAK,
    VELO_TOK_KW_CONTINUE,
    VELO_TOK_KW_PASS,
    VELO_TOK_KW_SPAWN,
    VELO_TOK_KW_INSIDE,
    VELO_TOK_KW_WITH,
    VELO_TOK_KW_AS,
    VELO_TOK_KW_LAMBDA,
    VELO_TOK_KW_SELECT,
    VELO_TOK_KW_CASE,
    VELO_TOK_KW_MATCH,
    VELO_TOK_KW_TIMEOUT,
    VELO_TOK_KW_IMPORT,
    VELO_TOK_KW_TRUE,
    VELO_TOK_KW_FALSE,
    /** The pre-freeze lowercase bool spellings (naming.md R1, 2026-08-18).
     *  TOMBSTONED like try/except/raise: still lexed as their own kinds so
     *  the parser can say what replaced them in EVERY position — as plain
     *  identifiers a stale `case true:` silently became a capture-anything
     *  pattern (review-measured: both backends agreed on the wrong
     *  answer). */
    VELO_TOK_KW_TRUE_OLD,
    VELO_TOK_KW_FALSE_OLD,
    VELO_TOK_KW_NONE,
    VELO_TOK_KW_AND,
    VELO_TOK_KW_OR,
    VELO_TOK_KW_NOT,
    VELO_TOK_KW_AWAIT,
    VELO_TOK_KW_TRY,
    VELO_TOK_KW_EXCEPT,
    VELO_TOK_KW_FINALLY,
    VELO_TOK_KW_RAISE,
    VELO_TOK_KW_FROM,
    VELO_TOK_KW_ENUM,
    VELO_TOK_KW_TYPE,  /**< `type X = A | B` — a sum (tagged-union) declaration.
                        */
    VELO_TOK_KW_YIELD, /**< `yield e` / `yield from e` — only inside a
                             generator task; the parser desugars it. */
    VELO_TOK_KW_YIELDS, /**< `-> yields T` — marks a generator task; the
                              parser rewrites the annotation to list[T]. */
    VELO_TOK_KW_CONST,  /**< `const NAME: T = <literal>` — a module-level named
                           constant. NOT for a local: an ordinary binding is
                           already immutable unless declared `mut`. */
    VELO_TOK_KW_ERROR,  /**< `error struct Name:` — marks an error struct
                           (the variants of a `T ! E` error union). */
    VELO_TOK_KW_FAIL,   /**< `fail E(...)` — return an error value from a
                           fallible task. */
    VELO_TOK_KW_DEFER,  /**< `defer:` — a block run at every scope exit. */
    VELO_TOK_KW_ERRDEFER, /**< `errdefer:` — a block run only on the
                             error-propagation exits. */
    VELO_TOK_KW_DEL,      /**< `del d[k]` — remove a Dict entry. */

    /* Operators. */
    VELO_TOK_PLUS,         /**< + */
    VELO_TOK_MINUS,        /**< - */
    VELO_TOK_STAR,         /**< * */
    VELO_TOK_STARSTAR,     /**< ** (power) */
    VELO_TOK_SLASH,        /**< / */
    VELO_TOK_SLASHSLASH,   /**< // (floor division) */
    VELO_TOK_PERCENT,      /**< % */
    VELO_TOK_AMP,          /**< & (bitwise and) */
    VELO_TOK_PIPE,         /**< | (bitwise or) */
    VELO_TOK_CARET,        /**< ^ (bitwise xor) */
    VELO_TOK_TILDE,        /**< ~ (bitwise not) */
    VELO_TOK_SHL,          /**< << (left shift) */
    VELO_TOK_SHR,          /**< >> (right shift) */
    VELO_TOK_ASSIGN,       /**< = */
    VELO_TOK_EQ,           /**< == */
    VELO_TOK_NE,           /**< != */
    VELO_TOK_LT,           /**< < */
    VELO_TOK_LE,           /**< <= */
    VELO_TOK_GT,           /**< > */
    VELO_TOK_GE,           /**< >= */
    VELO_TOK_PLUSEQ,       /**< += */
    VELO_TOK_MINUSEQ,      /**< -= */
    VELO_TOK_STAREQ,       /**< *= */
    VELO_TOK_SLASHEQ,      /**< /= */
    VELO_TOK_SLASHSLASHEQ, /**< //= */
    VELO_TOK_PERCENTEQ,    /**< %= */
    VELO_TOK_STARSTAREQ,   /**< **= */
    VELO_TOK_PIPEEQ,       /**< |= */
    VELO_TOK_AMPEQ,        /**< &= */
    VELO_TOK_CARETEQ,      /**< ^= */
    VELO_TOK_SHLEQ,        /**< <<= */
    VELO_TOK_SHREQ,        /**< >>= */
    VELO_TOK_ARROW,        /**< -> */
    VELO_TOK_BANG,         /**< ! — the error-union type separator (`T ! E`)
                              and the postfix propagation operator (`expr !`).
                              Lexes only where `!=` does not (longest match). */

    /* Punctuation. */
    VELO_TOK_LPAREN,   /**< ( */
    VELO_TOK_RPAREN,   /**< ) */
    VELO_TOK_LBRACKET, /**< [ */
    VELO_TOK_RBRACKET, /**< ] */
    VELO_TOK_LBRACE,   /**< { */
    VELO_TOK_RBRACE,   /**< } */
    VELO_TOK_COLON,    /**< : */
    VELO_TOK_COMMA,    /**< , */
    VELO_TOK_DOT,      /**< . */
    VELO_TOK_AT,       /**< @ — introduces a compile-time meta attribute. */

    VELO_TOK_ERROR, /**< Lexing error (unrecognised byte / bad indent). */

    VELO_TOK_KIND_COUNT /**< Sentinel: number of kinds. */
} velo_token_kind_t;

/**
 * @struct velo_token_t
 * @brief One lexed token.
 *
 * @c lexeme points into the lexer-owned source copy (see @ref velo_lexer_run);
 * it is NOT NUL-terminated — use @c length. @c line / @c col are 1-based and
 * mark the token's first byte. For INDENT/DEDENT/NEWLINE/EOF the lexeme is
 * empty
 * (@c length 0).
 */
typedef struct velo_token {
    velo_token_kind_t kind; /**< What the token is. */
    const char *lexeme;     /**< First byte (into the source copy), or NULL. */
    uint32_t length;        /**< Byte length of the lexeme. */
    uint32_t line;          /**< 1-based source line of the first byte. */
    uint32_t col;           /**< 1-based column of the first byte. */
} velo_token_t;

/**
 * @brief Returns a stable human-readable name for @p kind (e.g. "IDENT",
 *        "KW_TASK", "ARROW"). Never NULL; an out-of-range kind yields "?".
 */
const char *velo_token_kind_name(velo_token_kind_t kind);

/**
 * @brief Is @p kind an augmented-assignment operator (`+= -= *= /= //= %=
 *        **= |= &= ^= <<= >>=`)? The plain `=` is not one. The ONE list every
 * pass that recognises a compound store asks (parser, checker, both backends).
 */
bool velo_token_is_augassign(velo_token_kind_t kind);

/**
 * @brief The binary operator an augmented-assignment @p kind applies
 *        (`+=` -> VELO_TOK_PLUS, `//=` -> VELO_TOK_SLASHSLASH, ...), or
 *        VELO_TOK_EOF when @p kind is not an augmented assignment.
 */
velo_token_kind_t velo_token_augassign_binop(velo_token_kind_t kind);

/**
 * @brief Is @p kind `&`, `|` or `^` -- the operators that keep two bools a
 *        bool (`True & False` is False, as in Python)?
 */
bool velo_token_is_bool_bitop(velo_token_kind_t kind);

#endif /* VELO_LANG_TOKEN_H */
