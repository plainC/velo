/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_fstring.c
 * @brief domain.velo parser: f-string desugaring.
 *
 * The hole scanner and parse_fstring, which sub-lexes each `{...}` hole and
 * desugars the f-string into a concatenation of parsed expressions.
 */

#include <stdbool.h>
#include <stdint.h> /* SIZE_MAX (parse_fstring's hole scanner) */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h" /* velo_lexer_run / velo_token_list_destroy */
#include "velo/lang/parser_internal.h"

/* ---- f-string desugaring ---- */

/* Growable byte buffer for building the f-string rewrite source. */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool oom;
} strbuf_t;

static void
sb_putn(strbuf_t *sb, const char *s, size_t n)
{
    if (sb->oom) {
        return;
    }
    if (sb->len + n + 1 > sb->cap) {
        size_t newcap = sb->cap == 0 ? 64 : sb->cap * 2;
        while (newcap < sb->len + n + 1) {
            newcap *= 2;
        }
        char *grown = realloc(sb->data, newcap);
        if (grown == NULL) {
            sb->oom = true;
            return;
        }
        sb->data = grown;
        sb->cap = newcap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void
sb_putc(strbuf_t *sb, char c)
{
    sb_putn(sb, &c, 1);
}

/* The result of scanning one f-string hole. */
typedef struct {
    size_t end;     /* index (into `body`) of the hole's closing '}' */
    size_t colon;   /* index of the top-level ':' spec separator, or SIZE_MAX */
    bool bang_conv; /* saw a `!x` conversion-flag ATTEMPT (unsupported) */
    bool nested_spec; /* saw '{' inside the spec portion (unsupported) */
} hole_scan_t;

/* Scan one f-string hole starting at `body[start]` (the character right after
 * the opening '{') for its matching closing '}', tracking `()[]{}` NESTING and
 * skipping `"`/`'`-quoted literals so a `:`/`}`/`!` inside them is never
 * mistaken for the hole's own syntax (the naive
 * first-unescaped-'}' scan this replaces broke on `f"{ {1:2} }"`, matching the
 * dict's OWN closing '}' instead of the hole's).
 *
 * Finds the FIRST top-level ':' (depth 0, outside any quote) as the
 * expr/spec separator — exactly Python's own rule, including that a
 * top-level `:` from some other construct (e.g. a lambda) needs parens to
 * hide it from this scan, same as Python requires. Once a separator is
 * found, the remainder is spec text: any '{' there is a nested hole in the
 * spec (`{x:{w}}`), v1-forbidden (see the module doc / DEC-64-2) and reported
 * via `nested_spec` rather than mis-parsed as a dict literal.
 *
 * Also flags a conversion-flag ATTEMPT (`{x!r}`/`{x!s}`): a bare
 * postfix `!` (the fallible-result propagation operator, VELO_TOK_BANG) can
 * legitimately end an expression with nothing after it, so only a `!`
 * immediately followed by exactly one letter and then the top-level `:` or
 * the hole's closing '}' is flagged — that shape is not otherwise valid velo
 * syntax (a bare identifier cannot follow a postfix operator with no
 * connecting operator), so it is unambiguously a conversion-flag attempt, not
 * a false positive on `!=` (excluded up front) or on a genuine trailing `!`.
 *
 * Returns false (with the relevant flag set, or neither for a plain
 * unterminated hole) if no matching top-level '}' is found. */
static bool
scan_hole(const char *body, size_t blen, size_t start, hole_scan_t *out)
{
    out->colon = SIZE_MAX;
    out->bang_conv = false;
    out->nested_spec = false;
    bool in_spec = false;
    int depth = 0;
    size_t i = start;
    while (i < blen) {
        char c = body[i];
        if (!in_spec && (c == '"' || c == '\'')) {
            char q = c;
            i++;
            while (i < blen && body[i] != q) {
                i += (body[i] == '\\' && i + 1 < blen) ? 2 : 1;
            }
            if (i >= blen) {
                return false; /* unterminated quote inside the hole */
            }
            i++; /* consume the closing quote */
            continue;
        }
        if (in_spec) {
            if (c == '{') {
                out->nested_spec = true;
                return false;
            }
            if (c == '}') {
                out->end = i;
                return true;
            }
            i++;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            depth++;
        } else if (c == ')' || c == ']') {
            if (depth > 0) {
                depth--;
            }
        } else if (c == '}') {
            if (depth == 0) {
                out->end = i;
                return true;
            }
            depth--;
        } else if (c == ':' && depth == 0) {
            out->colon = i;
            in_spec = true;
        } else if (c == '!' && depth == 0 &&
                   (i + 1 >= blen || body[i + 1] != '=') && i + 2 < blen &&
                   ((body[i + 1] >= 'a' && body[i + 1] <= 'z') ||
                    (body[i + 1] >= 'A' && body[i + 1] <= 'Z')) &&
                   (body[i + 2] == ':' || body[i + 2] == '}')) {
            out->bang_conv = true;
            return false;
        }
        i++;
    }
    return false; /* unterminated: no matching '}' */
}

/* Remember that the NEXT byte @p sb receives starts a synthesised builtin
 * callee token (`str`/`format`) — see parser_t.pin_offs. OOM poisons @p sb. */
static void
fstring_note_pin(size_t **pins, size_t *n, size_t *cap, strbuf_t *sb)
{
    if (*n == *cap) {
        size_t ncap = *cap == 0 ? 8 : *cap * 2;
        size_t *grown = realloc(*pins, ncap * sizeof **pins);
        if (grown == NULL) {
            sb->oom = true;
            return;
        }
        *pins = grown;
        *cap = ncap;
    }
    (*pins)[(*n)++] = sb->len;
}

/* Holes per parenthesised group of an f-string's concat (parse_fstring). */
#define FSTRING_HOLE_GROUP 32

/* Close a hole's call and reopen the next literal chunk: ` + "`, or every
 * FSTRING_HOLE_GROUP holes `)) + ("` -- the group closes and a new one
 * opens. */
static void
fstring_next_chunk(strbuf_t *sb, size_t *nholes)
{
    if (++*nholes % FSTRING_HOLE_GROUP == 0) {
        sb_putn(sb, ")) + (\"", 7);
    } else {
        sb_putn(sb, ") + \"", 5);
    }
}

/* f-string: desugar `f"a{expr}b"` into the expression `("a" + str(expr) +
 * "b")`, sub-lex+parse that, and return the resulting concat AST. A hole
 * carrying a top-level `:spec` (`f"a{expr:spec}"`) desugars to
 * `format(expr, "spec")` instead of `str(expr)` — the spec is compile-time
 * literal text (DEC-64-2/§6.1), lifted verbatim into a new string literal in
 * the rewrite buffer. A hole ending in a top-level `=` (`f"{x=}"`,
 * `f"{x=:.2f}"`) desugars to `"x=" + str(x)` /
 * `"x=" + format(x, ".2f")` — the label is the hole's own raw source text
 * before the `=`. The sub-token-list is owned by the parser (transferred
 * to the PROGRAM node), so the returned subtree borrows a source that
 * outlives it. Any expression is allowed in `{…}`; `{{` /
 * `}}` (and `\{` / `\}`) yield literal braces. */
velo_ast_node_t *
parse_fstring(parser_t *p)
{
    const velo_token_t *t = cur(p);
    /* lexeme is f"…": the body runs from index 2 to the closing quote. */
    const char *body = t->lexeme + 2;
    size_t blen = t->length >= 3 ? (size_t)t->length - 3 : 0;
    parser_advance(p);

    strbuf_t sb = {0};
    /* Offsets of the synthesised `str`/`format` callee tokens:
     * two per hole at most is plenty per site, but holes are unbounded, so
     * the list grows. */
    size_t *pins = NULL;
    size_t npins = 0;
    size_t cap_pins = 0;
    /* Open the outer group, the first hole group and the first chunk. The
     * concat is GROUPED: a flat `"a" + str(x) + "b" + ...`
     * chain costs two levels of the nesting budget per hole, so every
     * FSTRING_HOLE_GROUP holes close one parenthesised group and open the
     * next -- `(("a" + str(x) + ...) + ("..." + ...))` -- and the depth grows
     * with holes / FSTRING_HOLE_GROUP instead. */
    size_t nholes = 0;
    sb_putn(&sb, "((\"", 3);
    size_t i = 0;
    while (i < blen) {
        char c = body[i];
        if (c == '\\' && i + 1 < blen) {
            /* Keep an escape (incl. \{ \} \") intact inside the chunk literal.
             */
            sb_putc(&sb, '\\');
            sb_putc(&sb, body[i + 1]);
            i += 2;
        } else if (c == '{' && i + 1 < blen && body[i + 1] == '{') {
            sb_putc(&sb, '{');
            i += 2;
        } else if (c == '}' && i + 1 < blen && body[i + 1] == '}') {
            sb_putc(&sb, '}');
            i += 2;
        } else if (c == '{') {
            hole_scan_t hs;
            if (!scan_hole(body, blen, i + 1, &hs)) {
                free(sb.data);
                free(pins);
                if (hs.bang_conv) {
                    return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                                "conversion flags '!r'/'!s' are not supported "
                                "yet in an f-string hole");
                }
                if (hs.nested_spec) {
                    return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                                "a nested '{' in a format spec is not "
                                "supported yet");
                }
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "unterminated '{' in f-string");
            }
            size_t j = hs.end;
            if (j == i + 1) {
                free(sb.data);
                free(pins);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "empty '{}' in f-string");
            }
            size_t expr_start = i + 1;
            size_t expr_end = hs.colon != SIZE_MAX ? hs.colon : j;

            /* Self-documenting `{x=}`: a
             * trailing '=' at the top level of the expr portion (before an
             * optional ':spec' or the closing '}'), not part of a
             * comparison operator (`==`/`!=`/`<=`/`>=` — excluded by
             * checking the character immediately before it). The label
             * PRESERVES the raw source text before the '=', including any
             * whitespace an author wrote (`{x = }` labels as "x "), and
             * that same substring is reused as the expression to evaluate —
             * trailing whitespace there is harmless to the sub-parser. */
            bool self_doc = false;
            size_t eq_pos = 0;
            {
                size_t k = expr_end;
                while (k > expr_start &&
                       (body[k - 1] == ' ' || body[k - 1] == '\t')) {
                    k--;
                }
                if (k > expr_start && body[k - 1] == '=') {
                    size_t eq_idx = k - 1;
                    if (eq_idx > expr_start) {
                        char prev = body[eq_idx - 1];
                        if (prev != '<' && prev != '>' && prev != '!' &&
                            prev != '=') {
                            self_doc = true;
                            eq_pos = eq_idx;
                        }
                    }
                }
            }
            if (self_doc) {
                expr_end = eq_pos;
            }
            if (expr_end == expr_start) {
                free(sb.data);
                free(pins);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "empty expression before ':' in f-string hole");
            }
            if (self_doc) {
                /* Emit the label (escaped as string-literal content) plus a
                 * literal '=' into the currently-open chunk; the str()/
                 * format() call emitted below appends the value right after
                 * it, matching Python's `f"{x=}"`. */
                for (size_t k = expr_start; k < expr_end; k++) {
                    char sc = body[k];
                    if (sc == '"' || sc == '\\') {
                        sb_putc(&sb, '\\');
                    }
                    sb_putc(&sb, sc);
                }
                sb_putc(&sb, '=');
            }
            if (hs.colon != SIZE_MAX) {
                /* {expr:spec} -> format(expr, "spec"): the spec is lifted
                 * verbatim into a new string literal, escaping only what a
                 * string literal itself requires (DEC-64-2/§6.1 — the spec is
                 * compile-time literal text). */
                size_t spec_start = hs.colon + 1;
                size_t spec_len = j - spec_start;
                sb_putn(&sb, "\" + ", 4);
                fstring_note_pin(&pins, &npins, &cap_pins, &sb);
                sb_putn(&sb, "format(", 7);
                sb_putn(&sb, body + expr_start, expr_end - expr_start);
                sb_putn(&sb, ", \"", 3);
                for (size_t k = 0; k < spec_len; k++) {
                    char sc = body[spec_start + k];
                    if (sc == '"' || sc == '\\') {
                        sb_putc(&sb, '\\');
                    }
                    sb_putc(&sb, sc);
                }
                sb_putc(&sb, '"');
                fstring_next_chunk(&sb, &nholes);
            } else {
                /* close chunk, wrap the hole in str(), reopen the next chunk
                 */
                sb_putn(&sb, "\" + ", 4);
                fstring_note_pin(&pins, &npins, &cap_pins, &sb);
                sb_putn(&sb, "str(", 4);
                sb_putn(&sb, body + expr_start, expr_end - expr_start);
                fstring_next_chunk(&sb, &nholes);
            }
            i = j + 1;
        } else if (c == '}') {
            free(sb.data);
            free(pins);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "unmatched '}' in f-string");
        } else {
            sb_putc(&sb, c);
            i++;
        }
    }
    sb_putn(&sb, "\"))", 3); /* close the last chunk + both groups */
    if (sb.oom) {
        free(sb.data);
        free(pins);
        return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }

    /* Sub-lex the rewrite; the token list (owning a copy of the rewrite) is
     * kept alive via the parser's aux list. Free the transient rewrite buffer.
     */
    velo_token_list_t subtoks;
    velo_error_code_t lrc = velo_lexer_run(sb.data, sb.len, &subtoks);
    free(sb.data);
    if (lrc != VELO_SUCCESS) {
        free(pins);
        velo_token_list_destroy(&subtoks);
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "invalid f-string interpolation");
    }
    velo_token_list_t *owned = aux_take(p, &subtoks);
    if (owned == NULL) {
        free(pins);
        return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }

    parser_t subp = {.toks = owned->tokens,
                     .count = owned->count,
                     .pos = 0,
                     .pin_src = owned->source,
                     .pin_offs = pins,
                     .pin_n = npins,
                     /* A hole nests inside the f-string. */
                     .nest_depth = p->nest_depth,
                     .nest_peak = p->nest_depth,
                     .program = p->program,
                     .comp_seq = p->comp_seq};
    velo_ast_node_t *expr = parse_expr(&subp);
    if (subp.nest_peak > p->nest_peak) {
        p->nest_peak = subp.nest_peak;
    }
    p->comp_seq = subp.comp_seq;
    free(pins);
    /* The rewrite is a single parenthesised expression; only NEWLINE/EOF may
     * follow it. */
    if (!subp.failed && !check(&subp, VELO_TOK_NEWLINE) &&
        !check(&subp, VELO_TOK_EOF)) {
        subp.failed = true;
    }
    /* Lift any nested-f-string aux the sub-parse produced up to this parser. */
    for (size_t k = 0; k < subp.naux; k++) {
        if (aux_take(p, &subp.aux[k]) == NULL) {
            subp.failed = true; /* the rest leak only under OOM */
        }
    }
    free(subp.aux);
    p->eff_seen = true; /* a hole can call a `__str__` */
    bool walrus_in_hole = subp.wl_count > 0;
    walrus_free(&subp);
    if (walrus_in_hole && !subp.failed) {
        velo_ast_free(expr);
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "a walrus `:=` cannot bind inside an f-string hole");
    }
    if (subp.failed) {
        velo_ast_free(expr);
        /* A hole too deep for the nesting budget says so;
         * anything else in a hole is reported as the f-string's. KEYED ON
         * THE MESSAGE PREFIXES of nest_enter's, parse_binary's and
         * parse_postfix's depth errors -- change any wording and change it
         * here too. */
        if (subp.diag.error == VELO_ERROR_LANG_SYNTAX &&
            (strncmp(subp.diag.error_msg, "nesting too deep", 16) == 0 ||
             strncmp(subp.diag.error_msg, "expression too deep", 19) == 0)) {
            return fail(p, VELO_ERROR_LANG_SYNTAX, "%s", subp.diag.error_msg);
        }
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "invalid f-string interpolation");
    }
    /* The desugared tree came out of the SUB-LEX, so EVERY node in it carries a
     * position inside that synthesized buffer (`("…"` begins at 1:2) rather
     * than in the real source. Those coordinates are not merely imprecise, they
     * are meaningless — they index a string the author never wrote — so a
     * diagnostic anywhere in the tree (an unbound name in a hole, say) reported
     * itself against line 1 of the file. Stamp the whole subtree with the
     * f-string's own position: the f-string is the honest location for anything
     * inside it.
     */
    velo_ast_stamp_position(expr, t->line, t->col);
    /* `flag` marks the ROOT as f-string-ORIGIN: a hole-less f-string desugars
     * to a plain STRING, indistinguishable from a written one. A consumer that
     * must tell them apart reads this — the dead-string lint does, because an
     * f-string cannot become a docstring and so must not advise that. */
    expr->flag = true;
    return expr;
}
