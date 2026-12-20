/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lexer.c
 * @brief domain.velo lexer (see lexer.h).
 *
 * Token bodies are matched by the Velo regex scanner (one rule per token kind,
 * longest-match with ties broken by rule order). Layout — indentation,
 * NEWLINE, comments, inter-token spaces — is handled by the driver loop around
 * the scanner. Keywords are identifiers re-classified against a fixed table.
 */

#include "velo/lang/lexer.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/regex.h"
#include "velo/lang/checkstats.h"
#include "velo/lang/lexer_rules.h" /* the scanner, keywords, escapes */
#include "velo/lang/mangle.h"      /* VELO_MANGLE_JOINT_GENERIC (a message) */
#include "velo/lang/mangle_reserved.h" /* the reservations the lexer holds */
#include "velo/lang/utf8.h"            /* velo_utf8_decode (escape_text) */

/* Indentation: 4 spaces per level (docs/lang/README.md); the nesting bound
 * VELO_LANG_MAX_INDENT lives in lexer.h — it is the one copy every
 * per-nesting-level stack downstream is sized from. */
#define VELO_LANG_INDENT_UNIT 4

/* 1-based column of byte @p off within a line that started at @p ls. */
#define VELO_COL(off, ls) ((uint32_t)((off) - (ls)) + 1u)

/* Does a single-quoted literal (`"`, `'`, or an f/r/b prefix and `"`) start at
 * @p off? A triple-quoted opener does not: it may span lines. */
static bool
opens_single_quoted(const char *src, size_t length, size_t off)
{
    size_t q = off;
    char c = src[off];
    if ((c == 'f' || c == 'r' || c == 'b') && off + 1 < length &&
        src[off + 1] == '"') {
        q = off + 1;
    } else if (c != '"' && c != '\'') {
        return false;
    }
    return !(src[q] == '"' && q + 2 < length && src[q + 1] == '"' &&
             src[q + 2] == '"');
}

static bool
is_quoted_kind(velo_token_kind_t kind)
{
    return kind == VELO_TOK_STRING || kind == VELO_TOK_FSTRING ||
           kind == VELO_TOK_RSTRING || kind == VELO_TOK_BYTES ||
           kind == VELO_TOK_CHAR;
}

/* The two reservations — what the compiler MINTS out of your names (the joint,
 * `___`) and what it BRINGS alongside them (the runtime's `velo__` prefix) —
 * are velo_mangle_contains_sep / velo_mangle_has_runtime_prefix in
 * mangle_reserved.h, which owns the spelling that this rule and every minter
 * must agree on.
 *
 * What is the LEXER's, and belongs here: enforcing it makes the rule TOTAL.
 * Every identifier in every source passes through here, checker or no checker —
 * the same reason the docstring rule lives in the parser. It is also exactly
 * why the front end is unaffected by its own minting: a synthesized name comes
 * from velo_ast_own_text and never lexes.
 *
 * Between them the two rules close every SILENT case known, and they do NOT
 * make the emitted C namespace airtight — see mangle.h's leak list. Do not read
 * them as more than they are. */

/* Append a token, growing the array (x2, 64 initial). false on OOM. */
static bool
list_push(velo_token_list_t *list, velo_token_kind_t kind, const char *lexeme,
          uint32_t length, uint32_t line, uint32_t col)
{
    if (list->count == list->cap) {
        size_t newcap = list->cap == 0 ? 64 : list->cap * 2;
        velo_token_t *grown = realloc(list->tokens, newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        list->tokens = grown;
        list->cap = newcap;
    }
    list->tokens[list->count++] = (velo_token_t){.kind = kind,
                                                 .lexeme = lexeme,
                                                 .length = length,
                                                 .line = line,
                                                 .col = col};
    return true;
}

/* Set aside a `#` comment (no token is emitted). false on OOM. */
static bool
comment_push(velo_token_list_t *list, const char *text, uint32_t length,
             uint32_t line, bool trailing)
{
    if (list->comment_count == list->comment_cap) {
        size_t newcap = list->comment_cap == 0 ? 8 : list->comment_cap * 2;
        velo_comment_t *grown =
            realloc(list->comments, newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        list->comments = grown;
        list->comment_cap = newcap;
    }
    list->comments[list->comment_count++] = (velo_comment_t){
        .text = text, .len = length, .line = line, .trailing = trailing};
    return true;
}

/* The text a diagnostic shows for the character after a refused backslash:
 * a line break is named, a non-ASCII character is
 * shown whole (never its first raw byte). @p buf holds >= 16 bytes. */
static const char *
escape_text(const char *p, size_t avail, char *buf)
{
    if (avail == 0) {
        return "";
    }
    unsigned char c = (unsigned char)p[0];
    if (c == '\n') {
        return "<newline>";
    }
    if (c == '\r') {
        return "<carriage return>";
    }
    if (c >= 0x80) {
        int64_t cp;
        int adv = velo_utf8_decode(p, avail, 0, &cp);
        if (adv > 0) {
            memcpy(buf, p, (size_t)adv);
            buf[adv] = '\0';
            return buf;
        }
        snprintf(buf, 16, "<byte 0x%02X>", c);
        return buf;
    }
    buf[0] = (char)c;
    buf[1] = '\0';
    return buf;
}

/* Record the first error + append an ERROR token. Returns @p code. */
static velo_error_code_t
set_error(velo_token_list_t *list, velo_error_code_t code, uint32_t line,
          uint32_t col, const char *fmt, ...)
{
    list->error = code;
    list->error_line = line;
    list->error_col = col;
    va_list ap;
    va_start(ap, fmt);
    /* False positive: va_start above initializes ap. The batched clang-tidy
     * target intermittently mis-models this (same as utils/log.c); per-file
     * runs are clean. Suppress the one flaky diagnostic. */
    // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
    vsnprintf(list->error_msg, sizeof(list->error_msg), fmt, ap);
    va_end(ap);
    list_push(list, VELO_TOK_ERROR, NULL, 0, line, col);
    return code;
}

static velo_error_code_t lexer_run_untimed(const char *source, size_t length,
                                           velo_token_list_t *out);

/* Timed under VELO_CHECK_STATS (checkstats.h). */
velo_error_code_t
velo_lexer_run(const char *source, size_t length, velo_token_list_t *out)
{
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_LEX);
    velo_error_code_t rc = lexer_run_untimed(source, length, out);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_LEX);
    return rc;
}

static velo_error_code_t
lexer_run_untimed(const char *source, size_t length, velo_token_list_t *out)
{
    if (source == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->source = malloc(length + 1);
    if (out->source == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    memcpy(out->source, source, length);
    out->source[length] = '\0';
    out->source_len = length;
    const char *src = out->source;

    velo_error_code_t rc = VELO_SUCCESS;
    const velo_regex_scanner_t *scanner = velo_lexer_scanner(&rc);
    if (scanner == NULL) {
        return rc; /* internal: the rule table (lexer_line.c) is constant.
                      list freed by destroy. */
    }

    int indents[VELO_LANG_MAX_INDENT];
    int indent_top = 0;
    indents[0] = 0;

    /* Implicit line joining (velofmt gap G2): inside an unclosed ( [ { the
     * physical line break is not a statement boundary — no NEWLINE token is
     * emitted and the next line's leading whitespace is insignificant (no
     * indent rules, no INDENT/DEDENT), so a call or collection literal can
     * span lines with free-form continuation indentation. Depth counts the
     * emitted bracket tokens only — brackets inside string/f-string lexemes
     * never reach here. Python's rule, minus backslash continuation. An
     * unclosed bracket at EOF is the PARSER's error (unexpected EOF), not
     * the lexer's. */
    int depth = 0;

    size_t off = 0;
    uint32_t line = 1;

    while (off < length) {
        /* ---- line start: leading indentation ---- */
        size_t ls = off;
        bool has_tab = false;
        /* A carriage return (CRLF source, e.g. a Windows checkout) is treated
         * as insignificant whitespace, so `\r\n` line endings lex the same as
         * `\n`. */
        while (off < length &&
               (src[off] == ' ' || src[off] == '\t' || src[off] == '\r')) {
            has_tab = has_tab || src[off] == '\t';
            off++;
        }
        int pk = (off < length) ? (unsigned char)src[off] : -1;
        if (pk == '\n') { /* blank line: no tokens */
            off++;
            line++;
            continue;
        }
        if (pk == '#') { /* comment-only line */
            uint32_t cstart = (uint32_t)off;
            while (off < length && src[off] != '\n') {
                off++;
            }
            uint32_t clen = (uint32_t)off - cstart;
            if (clen > 0 && src[cstart + clen - 1] == '\r') {
                clen--; /* drop a CRLF's carriage return */
            }
            if (!comment_push(out, src + cstart, clen, line, false)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            if (off < length) {
                off++;
                line++;
            }
            continue;
        }
        if (off >= length) { /* trailing blanks before EOF */
            break;
        }
        if (depth > 0) {
            goto line_tokens; /* a continuation line: indentation is free */
        }
        if (has_tab) {
            rc = set_error(out, VELO_ERROR_LANG_INDENT, line, 1,
                           "tab in indentation; use %d spaces per level",
                           VELO_LANG_INDENT_UNIT);
            goto done;
        }
        size_t width = off - ls;
        if (width % VELO_LANG_INDENT_UNIT != 0) {
            rc = set_error(out, VELO_ERROR_LANG_INDENT, line,
                           (uint32_t)width + 1,
                           "indentation must be a multiple of %d spaces",
                           VELO_LANG_INDENT_UNIT);
            goto done;
        }
        if ((int)width > indents[indent_top]) {
            if (indent_top + 1 >= VELO_LANG_MAX_INDENT) {
                rc = set_error(out, VELO_ERROR_LANG_INDENT, line, 1,
                               "indentation nested deeper than %d levels",
                               VELO_LANG_MAX_INDENT);
                goto done;
            }
            indents[++indent_top] = (int)width;
            if (!list_push(out, VELO_TOK_INDENT, src + off, 0, line,
                           VELO_COL(off, ls))) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
        } else {
            while ((int)width < indents[indent_top]) {
                indent_top--;
                if (!list_push(out, VELO_TOK_DEDENT, src + off, 0, line,
                               VELO_COL(off, ls))) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            if ((int)width != indents[indent_top]) {
                rc = set_error(out, VELO_ERROR_LANG_INDENT, line,
                               (uint32_t)width + 1,
                               "unindent does not match any outer level");
                goto done;
            }
        }

        /* ---- tokens on the line ---- */
    line_tokens:
        for (;;) {
            /* Skip spaces and a trailing '\r' (CRLF), so the '\n' below ends
             * the line normally instead of the '\r' being an unexpected
             * character. */
            while (off < length && (src[off] == ' ' || src[off] == '\r')) {
                off++;
            }
            if (off >= length || src[off] == '\n') {
                break;
            }
            if (src[off] == '#') { /* inline comment to end of line */
                uint32_t cstart = (uint32_t)off;
                while (off < length && src[off] != '\n') {
                    off++;
                }
                uint32_t clen = (uint32_t)off - cstart;
                if (clen > 0 && src[cstart + clen - 1] == '\r') {
                    clen--; /* drop a CRLF's carriage return */
                }
                if (!comment_push(out, src + cstart, clen, line, true)) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                break;
            }
            uint32_t col = VELO_COL(off, ls);
            velo_regex_token_t tok;
            if (velo_regex_scan(scanner, src, length, off, &tok) !=
                VELO_SUCCESS) {
                /* Surface scanner-internal failures as a language syntax error
                 * so velo_lexer_run's result stays in its documented set. */
                rc = set_error(out, VELO_ERROR_LANG_SYNTAX, line, col,
                               "scanner error at this token");
                goto done;
            }
            if (off >= 2 && src[off] == '"' && src[off - 1] == '"' &&
                src[off - 2] == '"') {
                /* `"""` the scanner could not close: it lexed the empty
                 * string `""` and met the third quote. */
                size_t start = off - 2;
                if (off >= 3 && (src[off - 3] == 'f' || src[off - 3] == 'r' ||
                                 src[off - 3] == 'b')) {
                    start = off - 3;
                }
                rc = set_error(out, VELO_ERROR_LANG_SYNTAX, line,
                               VELO_COL(start, ls),
                               "this triple-quoted string is never closed: "
                               "end it with \"\"\"");
                goto done;
            }
            if (opens_single_quoted(src, length, off) &&
                (!tok.matched || tok.length == 0 ||
                 !is_quoted_kind((velo_token_kind_t)tok.token))) {
                rc = set_error(out, VELO_ERROR_LANG_SYNTAX, line, col,
                               "this string literal is not closed on its "
                               "line; a raw newline is not allowed inside "
                               "\"...\" or '...': write \\n, or use a "
                               "triple-quoted \"\"\"...\"\"\" string");
                goto done;
            }
            if (!tok.matched || tok.length == 0) {
                rc = set_error(out, VELO_ERROR_LANG_SYNTAX, line, col,
                               "unexpected character '%c'", src[off]);
                goto done;
            }
            velo_token_kind_t kind = (velo_token_kind_t)tok.token;
            if (kind == VELO_TOK_IDENT) {
                if (velo_mangle_has_runtime_prefix(src + off,
                                                   (uint32_t)tok.length)) {
                    rc = set_error(
                        out, VELO_ERROR_LANG_SYNTAX, line, col,
                        "'%.*s' starts with '" VELO_MANGLE_RUNTIME_PREFIX
                        "', which is the runtime's own namespace in the "
                        "generated C (" VELO_MANGLE_RUNTIME_PREFIX
                        "t, " VELO_MANGLE_RUNTIME_PREFIX "result)",
                        (int)tok.length, src + off);
                    goto done;
                }
                if (velo_mangle_contains_sep(src + off, (uint32_t)tok.length)) {
                    /* One example, not two: every family's joint is built from
                     * the reserved run (mangle.h), so they all grew a marker
                     * and two of them do not fit the 160-byte cap beside the
                     * advice. The advice is what a reader acts on — it stays.
                     */
                    rc = set_error(
                        out, VELO_ERROR_LANG_SYNTAX, line, col,
                        "'%.*s' contains '" VELO_MANGLE_SEP
                        "', which the compiler reserves for the "
                        "names it mints (max" VELO_MANGLE_JOINT_GENERIC
                        "int). Two is fine: __str__, a__b",
                        (int)tok.length, src + off);
                    goto done;
                }
                kind = velo_lexer_keyword_kind(src + off, (uint32_t)tok.length);
            }
            if (kind == VELO_TOK_STRING || kind == VELO_TOK_FSTRING ||
                kind == VELO_TOK_CHAR) {
                int hex = 0;
                size_t bad = velo_lexer_unknown_escape(
                    src + off, tok.length, kind == VELO_TOK_CHAR, &hex);
                if (bad != SIZE_MAX) {
                    uint32_t bline = line;
                    size_t bls = ls;
                    for (size_t k = off; k < off + bad; k++) {
                        if (src[k] == '\n') {
                            bline++;
                            bls = k + 1;
                        }
                    }
                    if (hex == VELO_LANG_STR_HEX_BAD_DIGITS) {
                        rc = set_error(
                            out, VELO_ERROR_LANG_SYNTAX, bline,
                            VELO_COL(off + bad, bls),
                            "'\\x' takes exactly two hex digits (\\x00-"
                            "\\xff, e.g. \\x1b); write '\\\\x' for a "
                            "backslash, or a raw string r\"...\"");
                        goto done;
                    }
                    char ebuf[16];
                    size_t eoff = off + bad + 1; /* the byte after the '\\' */
                    size_t eavail = eoff < length ? length - eoff : 0;
                    if (eavail > tok.length - (bad + 1)) {
                        eavail = tok.length - (bad + 1);
                    }
                    const char *etxt = escape_text(src + eoff, eavail, ebuf);
                    if (kind == VELO_TOK_CHAR) {
                        rc = set_error(
                            out, VELO_ERROR_LANG_SYNTAX, bline,
                            VELO_COL(off + bad, bls),
                            "unknown escape '\\%s' in a char literal; write "
                            "'\\\\' for a backslash (the escapes are n t r "
                            "\\ ' \"), or char(n) for a code point",
                            etxt);
                        goto done;
                    }
                    const char *what =
                        kind == VELO_TOK_FSTRING ? "an f-string" : "a str";
                    char brk = '\0';
                    if (eavail > 0) {
                        brk = src[eoff];
                    }
                    if (brk == '\n' || brk == '\r') {
                        /* a backslash before a line break is no
                         * line continuation; "write '\\<newline>' for a
                         * backslash" would be nonsense advice. */
                        rc = set_error(
                            out, VELO_ERROR_LANG_SYNTAX, bline,
                            VELO_COL(off + bad, bls),
                            "unknown escape '\\%s' in %s literal; it "
                            "does not continue the string: use a "
                            "triple-quoted \"\"\"...\"\"\" or join with +",
                            etxt, what);
                        goto done;
                    }
                    rc = set_error(
                        out, VELO_ERROR_LANG_SYNTAX, bline,
                        VELO_COL(off + bad, bls),
                        "unknown escape '\\%s' in %s literal; write '\\\\%s' "
                        "for a backslash, use a raw string r\"...\", or a "
                        "bytes literal b\"...\" for raw bytes",
                        etxt, what, etxt);
                    goto done;
                }
            }
            if (!list_push(out, kind, src + off, (uint32_t)tok.length, line,
                           col)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            /* Implicit-joining depth (see its declaration). The floor at 0
             * keeps a stray closer harmless here — the parser rejects it. */
            if (kind == VELO_TOK_LPAREN || kind == VELO_TOK_LBRACKET ||
                kind == VELO_TOK_LBRACE) {
                depth++;
            } else if (depth > 0 &&
                       (kind == VELO_TOK_RPAREN || kind == VELO_TOK_RBRACKET ||
                        kind == VELO_TOK_RBRACE)) {
                depth--;
            }
            /* A multi-line token (a triple-quoted string) carries newlines:
             * keep the line counter and line-start (for column math) accurate
             * so the code after the string is not misreported. */
            for (size_t k = off; k < off + tok.length; k++) {
                if (src[k] == '\n') {
                    line++;
                    ls = k + 1;
                }
            }
            off += tok.length;
        }

        /* end of a content line — a statement boundary only OUTSIDE brackets.
         * Its column is the line terminator's first byte: a CRLF line's '\r',
         * so a position at the end of a line reads the same in either ending.
         */
        size_t eol = off;
        if (eol > ls && src[eol - 1] == '\r') {
            eol--;
        }
        if (depth == 0 && !list_push(out, VELO_TOK_NEWLINE, src + eol, 0, line,
                                     VELO_COL(eol, ls))) {
            rc = VELO_ERROR_OUT_OF_MEMORY;
            goto done;
        }
        if (off < length && src[off] == '\n') {
            off++;
            line++;
        } else {
            break; /* EOF with no trailing newline; NEWLINE already emitted */
        }
    }

done:
    if (rc == VELO_SUCCESS) {
        while (indent_top > 0) {
            indent_top--;
            if (!list_push(out, VELO_TOK_DEDENT, src + length, 0, line, 1)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                break;
            }
        }
    }
    /* The contract guarantees a trailing EOF; if even that push fails the
     * stream has no sentinel, so report OOM rather than a misleading success.
     */
    if (!list_push(out, VELO_TOK_EOF, src + length, 0, line, 1) &&
        rc == VELO_SUCCESS) {
        rc = VELO_ERROR_OUT_OF_MEMORY;
    }
    return rc;
}

void
velo_token_list_destroy(velo_token_list_t *list)
{
    if (list == NULL) {
        return;
    }
    free(list->tokens);
    free(list->source);
    free(list->comments);
    memset(list, 0, sizeof(*list));
}
