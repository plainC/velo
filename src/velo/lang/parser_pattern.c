/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_pattern.c
 * @brief domain.velo parser: patterns and `match`.
 *
 * Pattern atoms and levels, the match case and the match statement.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/parser_internal.h"

static velo_ast_node_t *parse_pattern(parser_t *p);

/* At an IDENT: the number of dots in a run `IDENT ('.' IDENT)+` that a '('
 * follows (a dotted struct pattern `mod.Name(…)` / `pkg.mod.Name(…)`), or 0
 * when the run is not one. */
static size_t
dotted_struct_pattern_dots(const parser_t *p)
{
    size_t k = 1;
    size_t dots = 0;
    while (peek_at(p, k)->kind == VELO_TOK_DOT &&
           peek_at(p, k + 1)->kind == VELO_TOK_IDENT) {
        dots++;
        k += 2;
    }
    return dots > 0 && peek_at(p, k)->kind == VELO_TOK_LPAREN ? dots : 0;
}

/* One pattern with no top-level `|`: `_` (wildcard), a bare name (capture),
 * `Name(sub, …)` (struct destructure), an enum value `E.M`, or a literal
 * (int/float/str/true/false/None, optionally negated) — the last two are
 * VELO_AST_PAT_LITERAL matched by `==`. */
static velo_ast_node_t *
parse_pattern_atom(parser_t *p)
{
    const velo_token_t *t = cur(p);
    if (check(p, VELO_TOK_KW_TRUE_OLD) || check(p, VELO_TOK_KW_FALSE_OLD)) {
        /* The position the tombstone EXISTS for: as an identifier this was
         * a fresh capture that always matched (see parse_primary's arm). */
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "'true'/'false' were renamed — booleans are "
                    "`True`/`False` (CapWords, like `None`; the naming "
                    "freeze, docs/lang/naming.md R1)");
    }
    if (check(p, VELO_TOK_LBRACKET)) { /* [p0, p1, …] sequence pattern */
        parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->aux = VELO_AST_PAT_SEQUENCE;
        if (!check(p, VELO_TOK_RBRACKET)) {
            do {
                adopt(p, &n->items, parse_pattern(p));
            } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
                     !check(p, VELO_TOK_RBRACKET));
        }
        if (p->failed || !expect(p, VELO_TOK_RBRACKET, "']'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_LPAREN)) {
        /* `(p0, p1, …)` is a tuple pattern: the SAME node as `[p0, p1, …]`
         * (a sequence pattern), so each sub-pattern is checked against its
         * POSITION's element type (parsed as a literal tuple
         * EXPRESSION it carried no static type and failed on the VM). A
         * parenthesised single pattern with no comma is plain grouping. */
        parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->aux = VELO_AST_PAT_SEQUENCE;
        bool comma = false;
        if (!check(p, VELO_TOK_RPAREN)) {
            do {
                adopt(p, &n->items, parse_pattern(p));
            } while (!p->failed && (comma = parser_accept(p, VELO_TOK_COMMA)) &&
                     !check(p, VELO_TOK_RPAREN));
        }
        if (p->failed || !expect(p, VELO_TOK_RPAREN, "')'")) {
            velo_ast_free(n);
            return NULL;
        }
        if (!comma && n->items.count == 1) {
            velo_ast_node_t *inner = n->items.items[0];
            n->items.count = 0; /* hand the child over, free the shell */
            velo_ast_free(n);
            return inner;
        }
        return n;
    }
    if (check(p, VELO_TOK_LBRACE)) { /* {k0: p0, …} mapping pattern */
        parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->aux = VELO_AST_PAT_MAPPING;
        if (!check(p, VELO_TOK_RBRACE)) {
            do {
                adopt(p, &n->items, parse_unary(p)); /* the key (a literal) */
                if (!p->failed &&
                    expect(p, VELO_TOK_COLON, "':' after a mapping key")) {
                    adopt(p, &n->items,
                          parse_pattern(p)); /* the value pattern */
                }
            } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
                     !check(p, VELO_TOK_RBRACE));
        }
        if (p->failed || !expect(p, VELO_TOK_RBRACE, "'}'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_IDENT)) {
        if (t->length == 1 && t->lexeme[0] == '_') { /* wildcard */
            parser_advance(p);
            velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
            if (n != NULL) {
                n->aux = VELO_AST_PAT_WILDCARD;
            }
            return n;
        }
        /* `<Type> as <name>` — a REFINEMENT pattern: the
         * arm matches when the subject satisfies Type's predicate, and binds
         * it under `name` at the refinement type. `as` is already reserved
         * (import/with/except), so the lookahead is exact and conflicts with
         * nothing: a pattern is otherwise followed only by `if` or `:`.
         *
         * The type is parsed by parse_type, so a DOTTED `mod.Pos as p` costs
         * nothing here and resolves like any other annotation. Whether the
         * name IS a refinement is the checker's to say — the parser cannot
         * know, and a wrong answer wants a type error, not a parse error.
         *
         * Two shapes reach this: a bare `Pos as p` and a dotted `m.Pos as p`.
         * A generic `List[int] as p` deliberately does NOT, since a refinement
         * is always named — it falls through to the capture/struct arms and
         * fails there, which is where its diagnostic belongs. */
        if (peek2(p)->kind == VELO_TOK_KW_AS ||
            (peek2(p)->kind == VELO_TOK_DOT &&
             peek_at(p, 2)->kind == VELO_TOK_IDENT &&
             peek_at(p, 3)->kind == VELO_TOK_KW_AS)) {
            velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
            if (n == NULL) {
                return NULL;
            }
            n->aux = VELO_AST_PAT_REFINE;
            n->a = parse_type(p);
            if (p->failed || !expect(p, VELO_TOK_KW_AS, "'as'")) {
                velo_ast_free(n);
                return NULL;
            }
            if (!check(p, VELO_TOK_IDENT)) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "expected a name to bind after 'as'");
            }
            const velo_token_t *bind = parser_advance(p);
            n->text = bind->lexeme;
            n->text_len = bind->length;
            return n;
        }
        if (peek2(p)->kind == VELO_TOK_LPAREN) { /* Name(sub, …) */
            velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
            if (n == NULL) {
                return NULL;
            }
            n->aux = VELO_AST_PAT_STRUCT;
            const velo_token_t *name = parser_advance(p);
            n->text = name->lexeme;
            n->text_len = name->length;
            if (!expect(p, VELO_TOK_LPAREN,
                        "'(' after a struct pattern name")) {
                velo_ast_free(n);
                return NULL;
            }
            if (!check(p, VELO_TOK_RPAREN)) {
                do {
                    adopt(p, &n->items, parse_pattern(p));
                } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
                         !check(p, VELO_TOK_RPAREN));
            }
            if (p->failed || !expect(p, VELO_TOK_RPAREN, "')'")) {
                velo_ast_free(n);
                return NULL;
            }
            return n;
        }
        size_t dots = dotted_struct_pattern_dots(p);
        if (dots > 0) {
            /* `mod.Name(sub, …)` or `pkg.mod.Name(sub, …)` — a DOTTED struct
             * pattern (a sum variant from an imported module). The module path
             * rides in `a` (an IDENT spanning every segment but the last, which
             * the loader canonicalizes for a package path), the struct name in
             * `text`, like a dotted type annotation stores its module. A
             * double-dot `mod.Enum.MEMBER` (no '(' after the run) and a flat
             * `E.M` fall through to the enum-literal branch below. */
            velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
            if (n == NULL) {
                return NULL;
            }
            n->aux = VELO_AST_PAT_STRUCT;
            const velo_token_t *modt = parser_advance(p); /* first segment */
            const velo_token_t *modlast = modt;
            for (size_t k = 1; k < dots; k++) {
                parser_advance(p); /* '.' */
                modlast = parser_advance(p);
            }
            velo_ast_node_t *modn =
                new_node(p, VELO_AST_IDENT, modt->line, modt->col);
            if (modn == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            modn->text = modt->lexeme;
            modn->text_len =
                (uint32_t)(modlast->lexeme + modlast->length - modt->lexeme);
            n->a = modn;
            parser_advance(p);                            /* '.' */
            const velo_token_t *name = parser_advance(p); /* the struct name */
            n->text = name->lexeme;
            n->text_len = name->length;
            if (!expect(p, VELO_TOK_LPAREN,
                        "'(' after a struct pattern name")) {
                velo_ast_free(n);
                return NULL;
            }
            if (!check(p, VELO_TOK_RPAREN)) {
                do {
                    adopt(p, &n->items, parse_pattern(p));
                } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
                         !check(p, VELO_TOK_RPAREN));
            }
            if (p->failed || !expect(p, VELO_TOK_RPAREN, "')'")) {
                velo_ast_free(n);
                return NULL;
            }
            return n;
        }
        if (peek2(p)->kind == VELO_TOK_DOT) { /* enum value E.M -> literal */
            velo_ast_node_t *lit = parse_unary(p);
            if (p->failed) {
                velo_ast_free(lit);
                return NULL;
            }
            velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
            if (n == NULL) {
                velo_ast_free(lit);
                return NULL;
            }
            n->aux = VELO_AST_PAT_LITERAL;
            n->a = lit;
            return n;
        }
        const velo_token_t *name = parser_advance(p); /* bare name -> capture */
        velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->aux = VELO_AST_PAT_CAPTURE;
        n->text = name->lexeme;
        n->text_len = name->length;
        return n;
    }
    velo_ast_node_t *lit = parse_unary(p); /* int/float/str/true/false/None/- */
    if (p->failed) {
        velo_ast_free(lit);
        return NULL;
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, t->line, t->col);
    if (n == NULL) {
        velo_ast_free(lit);
        return NULL;
    }
    n->aux = VELO_AST_PAT_LITERAL;
    n->a = lit;
    return n;
}

/* pattern := pattern_atom ('|' pattern_atom)*  — a top-level `|` makes an
 * or-pattern (the checker requires its alternatives not to bind). */
static velo_ast_node_t *
parse_pattern_level(parser_t *p)
{
    velo_ast_node_t *first = parse_pattern_atom(p);
    if (p->failed) {
        velo_ast_free(first);
        return NULL;
    }
    if (!check(p, VELO_TOK_PIPE)) {
        return first;
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_PATTERN, first->line, first->col);
    if (n == NULL) {
        velo_ast_free(first);
        return NULL;
    }
    n->aux = VELO_AST_PAT_OR;
    adopt(p, &n->items, first);
    while (!p->failed && parser_accept(p, VELO_TOK_PIPE)) {
        adopt(p, &n->items, parse_pattern_atom(p));
    }
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* One pattern level (counted): `case A(B(C()))` nests three. */
static velo_ast_node_t *
parse_pattern(parser_t *p)
{
    if (!nest_enter(p)) {
        return NULL;
    }
    velo_ast_node_t *n = parse_pattern_level(p);
    nest_leave(p);
    return n;
}

/* case_arm := 'case' pattern ['if' expr] ':' block */
static velo_ast_node_t *
parse_match_case(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'case' */
    velo_ast_node_t *n = new_node(p, VELO_AST_MATCH_CASE, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->a = parse_pattern(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (parser_accept(p, VELO_TOK_KW_IF)) { /* an optional guard */
        size_t wl0 = p->wl_count;
        p->eff_seen = false; /* refused by name below */
        n->b = parse_expr(p);
        if (p->failed || walrus_refuse_since(p, wl0, "a `case` guard")) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_COLON, "':' after a case pattern")) {
        velo_ast_free(n);
        return NULL;
    }
    n->c = parse_block(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* match_stmt := 'match' expr ':' NEWLINE INDENT case_arm+ DEDENT */
velo_ast_node_t *
parse_match(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'match' */
    velo_ast_node_t *n = new_node(p, VELO_AST_MATCH, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->a = parse_expr(p); /* the subject */
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (!expect(p, VELO_TOK_COLON, "':' after the match subject") ||
        !expect(p, VELO_TOK_NEWLINE, "a newline before the match body") ||
        !expect(p, VELO_TOK_INDENT, "an indented match body")) {
        velo_ast_free(n);
        return NULL;
    }
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        if (!check(p, VELO_TOK_KW_CASE)) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "a match body contains only 'case' arms");
            velo_ast_free(n);
            return NULL;
        }
        adopt(p, &n->items, parse_match_case(p));
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the match")) {
        velo_ast_free(n);
        return NULL;
    }
    if (n->items.count == 0) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED, "a match needs at least one case");
        velo_ast_free(n);
        return NULL;
    }
    return n;
}
