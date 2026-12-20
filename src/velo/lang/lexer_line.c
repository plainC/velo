/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file lexer_line.c
 * @brief The token rules (lexer_rules.h) and the lexer one line at a time
 *        (lexer_line.h). The compiler's lexer.c drives the same rules.
 */
#include "velo/lang/lexer_line.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/regex.h"
#include "velo/lang/lexer_rules.h"
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/token.h" /* velo_token_kind_name */
#include "velo/lang/utf8.h"  /* velo_utf8_decode */
#include "velo/types.h"      /* velo_error_code_t */

/* One scanner rule's token id is the velo_token_kind_t it produces. Order only
 * matters for exact-length ties (longest-match handles the rest); more specific
 * rules are listed first regardless. IDENT is re-classified to a keyword by the
 * driver, so keywords are not rules here. */
static const velo_regex_rule_t g_rules[] = {
    /* Scientific notation. An exponent makes a literal a FLOAT even with no
     * point, as in Python: 1e-10 is a float, not an int.
     *
     * The exponent form has to be its own rule, and the digits after [eE] are
     * NOT optional, because `e` is also a NAME here (the constant). Requiring
     * at least one digit is what keeps `1e` lexing as it always did — INT `1`
     * then IDENT `e` — while `1e-10` becomes one token. Longest-match picks
     * between them, so a bare `1` in `1 + e` is untouched.
     *
     * Hex/binary/octal are unaffected: `0x1e`'s `e` is a hex DIGIT, and these
     * rules cannot match it (they need `[0-9]+` immediately before the `e`, and
     * `0x…` has an `x` in the way). Longest-match hands `0x1e` to the hex rule
     * whole. */
    {VELO_TOK_FLOAT, "[0-9]+\\.[0-9]+[eE][-+]?[0-9]+", 0},
    {VELO_TOK_FLOAT, "[0-9]+[eE][-+]?[0-9]+", 0},
    {VELO_TOK_FLOAT, "[0-9]+\\.[0-9]+", 0},
    {VELO_TOK_DURATION, "[0-9]+(ms|us|ns|s)", 0},
    /* A size, powers of 1024 (velo_lang_size_suffix_shift). `0B1` stays
     * binary: the binary rule below matches the longer span. */
    {VELO_TOK_SIZE, "[0-9]+(B|KB|MB|GB|TB)", 0},
    /* Hex/binary/octal literals (longest-match beats the decimal rule). */
    {VELO_TOK_INT, "0[xX][0-9a-fA-F]+", 0},
    {VELO_TOK_INT, "0[bB][01]+", 0},
    {VELO_TOK_INT, "0[oO][0-7]+", 0},
    {VELO_TOK_INT, "[0-9]+", 0},
    /* Triple-quoted string: multi-line, may contain lone `"`/`""` and newlines
     * (the body never has three consecutive quotes). Listed before the single-
     * quoted rules so longest-match takes it. */
    {VELO_TOK_STRING, "\"\"\"([^\"]|\"[^\"]|\"\"[^\"])*\"\"\"", 0},
    /* Escape-aware: a body char is either `\<any>` or a non-quote non-backslash
     * byte, so an escaped quote `\"` does not end the string. A single-quoted
     * body never holds a raw newline (the driver says so at the opening
     * quote); `\<CR><LF>` is kept as an escape so a backslash before a line
     * break reaches the "does not continue the string" diagnostic. */
    {VELO_TOK_FSTRING, "f\"([^\"\\\\\\n]|\\\\\r\n|\\\\.)*\"", 0},
    /* Raw string r"…": same escape-AWARE body shape (so `\"` still does not
     * terminate), but the escapes are NOT decoded — the decoder copies the body
     * verbatim. Listed before the IDENT rule so longest-match takes `r"…"`
     * whole rather than the leading `r` as an identifier. */
    {VELO_TOK_RSTRING, "r\"([^\"\\\\\\n]|\\\\[^\r\n])*\"", 0},
    /* Bytes literal b"…": the same escape-aware shape as a raw
     * string, listed before IDENT for the same longest-match reason. The body
     * rules (ASCII-only, the fixed escape set, \xHH) belong to the DECODER —
     * velo_lang_bytes_unescape, run by the parser — as the one-code-point rule
     * for a char does; the rule only finds the token's extent. */
    {VELO_TOK_BYTES, "b\"([^\"\\\\\\n]|\\\\\r\n|\\\\.)*\"", 0},
    {VELO_TOK_STRING, "\"([^\"\\\\\\n]|\\\\\r\n|\\\\.)*\"", 0},
    /* Char literal '…': escape-aware body (so `\'` does not terminate), same
     * shape as a string. The lexer only matches the single-quoted form; the
     * one-code-point rule (and escape decode) is the parser's, via
     * velo_lang_parse_char_literal. */
    {VELO_TOK_CHAR, "'([^'\\\\\\n]|\\\\\r\n|\\\\.)*'", 0},
    {VELO_TOK_IDENT, "[A-Za-z_][A-Za-z0-9_]*", 0},
    {VELO_TOK_ARROW, "->", 0},
    {VELO_TOK_LE, "<=", 0},
    {VELO_TOK_GE, ">=", 0},
    {VELO_TOK_EQ, "==", 0},
    {VELO_TOK_NE, "!=", 0},
    {VELO_TOK_BANG, "!", 0},
    {VELO_TOK_PLUSEQ, "\\+=", 0},
    {VELO_TOK_MINUSEQ, "-=", 0},
    {VELO_TOK_STAREQ, "\\*=", 0},
    {VELO_TOK_SLASHEQ, "/=", 0},
    {VELO_TOK_SLASHSLASHEQ, "//=", 0},
    {VELO_TOK_PERCENTEQ, "%=", 0},
    {VELO_TOK_STARSTAREQ, "\\*\\*=", 0},
    {VELO_TOK_PIPEEQ, "\\|=", 0},
    {VELO_TOK_AMPEQ, "&=", 0},
    {VELO_TOK_CARETEQ, "\\^=", 0},
    {VELO_TOK_SHLEQ, "<<=", 0},
    {VELO_TOK_SHREQ, ">>=", 0},
    {VELO_TOK_SHL, "<<", 0},
    {VELO_TOK_SHR, ">>", 0},
    {VELO_TOK_STARSTAR, "\\*\\*", 0},
    {VELO_TOK_SLASHSLASH, "//", 0},
    {VELO_TOK_PLUS, "\\+", 0},
    {VELO_TOK_MINUS, "-", 0},
    {VELO_TOK_STAR, "\\*", 0},
    {VELO_TOK_SLASH, "/", 0},
    {VELO_TOK_PERCENT, "%", 0},
    {VELO_TOK_AMP, "&", 0},
    {VELO_TOK_PIPE, "\\|", 0},
    {VELO_TOK_CARET, "\\^", 0},
    {VELO_TOK_TILDE, "~", 0},
    {VELO_TOK_ASSIGN, "=", 0},
    {VELO_TOK_LT, "<", 0},
    {VELO_TOK_GT, ">", 0},
    {VELO_TOK_LPAREN, "\\(", 0},
    {VELO_TOK_RPAREN, "\\)", 0},
    {VELO_TOK_LBRACKET, "\\[", 0},
    {VELO_TOK_RBRACKET, "\\]", 0},
    {VELO_TOK_LBRACE, "\\{", 0},
    {VELO_TOK_RBRACE, "\\}", 0},
    {VELO_TOK_COLON, ":", 0},
    {VELO_TOK_COMMA, ",", 0},
    {VELO_TOK_DOT, "\\.", 0},
    {VELO_TOK_AT, "@", 0},
};
#define VELO_RULE_COUNT (sizeof(g_rules) / sizeof(g_rules[0]))

/* Re-classify an identifier lexeme to its keyword kind, or IDENT if none. */
velo_token_kind_t
velo_lexer_keyword_kind(const char *s, uint32_t len)
{
    static const struct {
        const char *kw;
        velo_token_kind_t kind;
    } kws[] = {
        {"task", VELO_TOK_KW_TASK},
        {"async", VELO_TOK_KW_ASYNC},
        {"struct", VELO_TOK_KW_STRUCT},
        {"protocol", VELO_TOK_KW_PROTOCOL},
        {"def", VELO_TOK_KW_DEF},
        {"return", VELO_TOK_KW_RETURN},
        {"if", VELO_TOK_KW_IF},
        {"elif", VELO_TOK_KW_ELIF},
        {"else", VELO_TOK_KW_ELSE},
        {"for", VELO_TOK_KW_FOR},
        {"in", VELO_TOK_KW_IN},
        {"while", VELO_TOK_KW_WHILE},
        {"break", VELO_TOK_KW_BREAK},
        {"continue", VELO_TOK_KW_CONTINUE},
        {"pass", VELO_TOK_KW_PASS},
        {"spawn", VELO_TOK_KW_SPAWN},
        {"inside", VELO_TOK_KW_INSIDE},
        {"with", VELO_TOK_KW_WITH},
        {"as", VELO_TOK_KW_AS},
        {"lambda", VELO_TOK_KW_LAMBDA},
        {"select", VELO_TOK_KW_SELECT},
        {"case", VELO_TOK_KW_CASE},
        {"match", VELO_TOK_KW_MATCH},
        {"timeout", VELO_TOK_KW_TIMEOUT},
        {"import", VELO_TOK_KW_IMPORT},
        {"True", VELO_TOK_KW_TRUE},
        {"False", VELO_TOK_KW_FALSE},
        {"None", VELO_TOK_KW_NONE},
        /* Tombstones (naming freeze R1): a stale lowercase bool must fail
         * LOUDLY in every position — as an IDENT, `case true:` silently
         * captured. */
        {"true", VELO_TOK_KW_TRUE_OLD},
        {"false", VELO_TOK_KW_FALSE_OLD},
        {"and", VELO_TOK_KW_AND},
        {"or", VELO_TOK_KW_OR},
        {"not", VELO_TOK_KW_NOT},
        {"await", VELO_TOK_KW_AWAIT},
        {"try", VELO_TOK_KW_TRY},
        {"except", VELO_TOK_KW_EXCEPT},
        {"finally", VELO_TOK_KW_FINALLY},
        {"raise", VELO_TOK_KW_RAISE},
        {"from", VELO_TOK_KW_FROM},
        {"enum", VELO_TOK_KW_ENUM},
        {"type", VELO_TOK_KW_TYPE},
        {"const", VELO_TOK_KW_CONST},
        {"yield", VELO_TOK_KW_YIELD},
        {"yields", VELO_TOK_KW_YIELDS},
        {"error", VELO_TOK_KW_ERROR},
        {"fail", VELO_TOK_KW_FAIL},
        {"defer", VELO_TOK_KW_DEFER},
        {"errdefer", VELO_TOK_KW_ERRDEFER},
        {"del", VELO_TOK_KW_DEL},
    };
    for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); i++) {
        if (strlen(kws[i].kw) == len && memcmp(s, kws[i].kw, len) == 0) {
            return kws[i].kind;
        }
    }
    return VELO_TOK_IDENT;
}

/* The value of one hex digit, or -1. */
static int
hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int
velo_lang_str_hex_escape(const char *p, size_t avail)
{
    if (avail < 2) {
        return VELO_LANG_STR_HEX_BAD_DIGITS;
    }
    int hi = hex_digit(p[0]);
    int lo = hex_digit(p[1]);
    if (hi < 0 || lo < 0) {
        return VELO_LANG_STR_HEX_BAD_DIGITS;
    }
    return (hi << 4) | lo;
}

/* The escapes a str / f-string literal body decodes: n t r \\ " '
 * plus `{` `}` (the f-string brace escape; harmless in a plain str) and `\xHH`
 * (exactly two hex digits, the code point U+00HH --
 * velo_lang_str_hex_escape, the one rule both decoders read). Returns the
 * offset (into @p tok) of the first backslash that begins any OTHER escape, or
 * a malformed `\x`, or SIZE_MAX; @p *hex gets the `\x` verdict
 * (velo_lang_str_hex_escape's negative code) for a refused `\x`, else 0. @p
 * is_char drops `{` `}` from the set (a char literal has no f-string form). The
 * decoder (velo_lang_string_unescape) keeps an unknown escape's char and drops
 * the backslash, so "\\q" would silently be the char q; the lexer refuses it
 * instead. */
size_t
velo_lexer_unknown_escape(const char *tok, size_t len, bool is_char, int *hex)
{
    *hex = 0;
    for (size_t i = 0; i + 1 < len; i++) {
        if (tok[i] != '\\') {
            continue;
        }
        char e = tok[i + 1];
        if (e == 'x') {
            /* The closing quote is outside the body: never a digit. */
            int v = velo_lang_str_hex_escape(tok + i + 2, len - (i + 2));
            if (v < 0) {
                *hex = v;
                return i;
            }
            i += 3;
            continue;
        }
        if (e != 'n' && e != 't' && e != 'r' && e != '\\' && e != '"' &&
            e != '\'' && (is_char || (e != '{' && e != '}'))) {
            return i;
        }
        i++;
    }
    return SIZE_MAX;
}

/* The compiled scanner is a process-wide, read-only object:
 * built on first use and published with a CAS; every matching buffer lives on
 * the stack of velo_regex_scan, so concurrent lexes share it safely. It is
 * never freed (process lifetime; reachable from this static, so LSan stays
 * quiet). A thread that loses the publication race destroys its own copy. */
static _Atomic(velo_regex_scanner_t *) g_scanner;

const velo_regex_scanner_t *
velo_lexer_scanner(velo_error_code_t *rc_out)
{
    velo_regex_scanner_t *cur =
        atomic_load_explicit(&g_scanner, memory_order_acquire);
    if (cur != NULL) {
        return cur;
    }
    /* g_rules carries pattern_len 0 (can't strlen at static-init time); fill
     * the lengths into a local copy before compiling. */
    velo_regex_rule_t rules[VELO_RULE_COUNT];
    for (size_t i = 0; i < VELO_RULE_COUNT; i++) {
        rules[i] = g_rules[i];
        rules[i].pattern_len = strlen(g_rules[i].pattern);
    }
    velo_regex_scanner_t *fresh = NULL;
    velo_error_code_t crc =
        velo_regex_scanner_compile(rules, VELO_RULE_COUNT, &fresh);
    if (crc != VELO_SUCCESS) {
        *rc_out = crc;
        return NULL;
    }
    velo_regex_scanner_t *expected = NULL;
    if (atomic_compare_exchange_strong_explicit(&g_scanner, &expected, fresh,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return fresh;
    }
    velo_regex_scanner_destroy(fresh);
    return expected;
}

/* The quotes that open and close a triple-quoted string. */
#define TRIPLE_QUOTE "\"\"\""

/* True when @p tok (scanned at @p p) is a whole triple-quoted string: the
 * STRING rule's triple form matched its closing quotes too. */
static bool
is_closed_triple(const velo_regex_token_t *tok, const char *p)
{
    return tok->matched && (velo_token_kind_t)tok->token == VELO_TOK_STRING &&
           tok->length >= 6 && memcmp(p, TRIPLE_QUOTE, 3) == 0;
}

/* The kind velo_lexer_run would emit for the token at @p p (@p kind, @p len
 * bytes), or VELO_TOK_ERROR for one it refuses there. */
static velo_token_kind_t
line_token_kind(velo_token_kind_t kind, const char *p, size_t len)
{
    if (kind == VELO_TOK_IDENT) {
        if (velo_mangle_has_runtime_prefix(p, (uint32_t)len) ||
            velo_mangle_contains_sep(p, (uint32_t)len)) {
            return VELO_TOK_ERROR;
        }
        return velo_lexer_keyword_kind(p, (uint32_t)len);
    }
    if (kind == VELO_TOK_STRING || kind == VELO_TOK_FSTRING ||
        kind == VELO_TOK_CHAR) {
        int hex = 0;
        if (velo_lexer_unknown_escape(p, len, kind == VELO_TOK_CHAR, &hex) !=
            SIZE_MAX) {
            return VELO_TOK_ERROR;
        }
    }
    return kind;
}

/* The rest of an open triple-quoted string from @p from: the scanner runs
 * over the bytes behind an opener of its own, so the triple rule itself
 * decides where the string closes (a body resumes alike after the opener and
 * after a newline). */
static int64_t
line_string_rest(const velo_regex_scanner_t *scanner, const char *line,
                 size_t len, size_t from, int64_t *end, int64_t *state_after)
{
    size_t rest = len - from;
    char stack_buf[256];
    char *buf = rest + 3 <= sizeof(stack_buf) ? stack_buf : malloc(rest + 3);
    *end = (int64_t)len;
    *state_after = VELO_LEXER_LINE_STRING;
    if (buf == NULL) {
        return VELO_TOK_STRING;
    }
    buf[0] = '"';
    buf[1] = '"';
    buf[2] = '"';
    memcpy(buf + 3, line + from, rest);
    velo_regex_token_t tok;
    if (velo_regex_scan(scanner, buf, rest + 3, 0, &tok) == VELO_SUCCESS &&
        is_closed_triple(&tok, buf)) {
        *end = (int64_t)(from + tok.length - 3);
        *state_after = VELO_LEXER_LINE_CODE;
    }
    if (buf != stack_buf) {
        free(buf);
    }
    return line_token_kind(VELO_TOK_STRING, line + from, (size_t)*end - from);
}

int64_t
velo_lexer_line_token(const char *line, int64_t length, int64_t from,
                      int64_t state, int64_t *end, int64_t *state_after)
{
    int64_t end_local = from;
    int64_t state_local = state;
    if (end == NULL) {
        end = &end_local;
    }
    if (state_after == NULL) {
        state_after = &state_local;
    }
    *end = from;
    *state_after = state;
    size_t len = line != NULL && length > 0 ? (size_t)length : 0;
    if (line == NULL || from < 0 || (uint64_t)from >= len) {
        return VELO_LEXER_LINE_END;
    }
    size_t off = (size_t)from;
    velo_error_code_t rc = VELO_SUCCESS;
    const velo_regex_scanner_t *scanner = velo_lexer_scanner(&rc);
    if (scanner == NULL) {
        *end = (int64_t)len;
        return VELO_TOK_ERROR;
    }
    if (state == VELO_LEXER_LINE_STRING) {
        return line_string_rest(scanner, line, len, off, end, state_after);
    }
    *state_after = VELO_LEXER_LINE_CODE;
    /* A tab is a blank only in the indentation (the lexer refuses one
     * between tokens); indentation rules are layout, not tokens. */
    size_t at = off;
    while (at < len && (line[at] == ' ' || line[at] == '\r' ||
                        (off == 0 && line[at] == '\t'))) {
        at++;
    }
    if (at > off) {
        *end = (int64_t)at;
        return VELO_LEXER_LINE_SPACE;
    }
    if (line[off] == '#') {
        /* A CRLF's carriage return is not the comment's, as in the lexer. */
        *end = (int64_t)(line[len - 1] == '\r' ? len - 1 : len);
        return VELO_LEXER_LINE_COMMENT;
    }
    velo_regex_token_t tok;
    bool hit = velo_regex_scan(scanner, line, len, off, &tok) == VELO_SUCCESS &&
               tok.matched && tok.length > 0;
    if (len - off >= 3 && memcmp(line + off, TRIPLE_QUOTE, 3) == 0 &&
        !(hit && is_closed_triple(&tok, line + off))) {
        /* An opener with no closer on this line: the string goes on. */
        *end = (int64_t)len;
        *state_after = VELO_LEXER_LINE_STRING;
        return line_token_kind(VELO_TOK_STRING, line + off, len - off);
    }
    if (!hit) {
        int64_t cp;
        int adv = velo_utf8_decode(line + off, len - off, 0, &cp);
        *end = (int64_t)off + (adv > 0 ? adv : 1);
        return VELO_TOK_ERROR;
    }
    *end = (int64_t)off + (int64_t)tok.length;
    return line_token_kind((velo_token_kind_t)tok.token, line + off,
                           tok.length);
}

const char *
velo_lexer_line_kind_name(int64_t code)
{
    if (code == VELO_LEXER_LINE_SPACE) {
        return "SPACE";
    }
    if (code == VELO_LEXER_LINE_COMMENT) {
        return "COMMENT";
    }
    if (code < 0 || code >= (int64_t)VELO_TOK_KIND_COUNT) {
        return "";
    }
    return velo_token_kind_name((velo_token_kind_t)code);
}
