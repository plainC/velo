/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_type.c
 * @brief domain.velo parser: types and bracket keyword arguments.
 *
 * Type annotations (named, generic, function, error-union types) and the
 * `[name=value]` bracket keyword arguments that attributes and types take.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/parser_internal.h"
#include "velo/lang/type.h"

/* A BRACKET KEYWORD ARGUMENT — `device=host` (naming.md R14).
 *
 * True when the cursor sits on `IDENT '='` AND this is not the bracket's first
 * argument. Both halves are the minimality: the shape is admitted only where a
 * device tag can appear (never in position 0, which the dtype owns, and which
 * in an INDEX bracket is also the slice grammar's), and WHICH names take one
 * stays a CHECKER decision — the same layering the value-argument comment in
 * parse_type spells out, for the same reason (the parser must not learn the
 * builtin type names). A keyword in any other bracket therefore parses and is
 * refused with a message, rather than being a syntax error whose text cannot
 * say what was wrong.
 *
 * DELIBERATELY NOT GENERALIZED: no `**kwargs` collection, no defaults, no
 * ordering rule beyond "not first" — a tensor bracket has exactly one keyword
 * and this exists to carry it. */
bool
at_bracket_kwarg(parser_t *p, size_t argi)
{
    return argi > 0 && check(p, VELO_TOK_IDENT) &&
           peek2(p)->kind == VELO_TOK_ASSIGN;
}

/* Consume `name = <value>` into a VELO_AST_KWARG (text=name, a=value).
 *
 * The VALUE is an EXPRESSION in both brackets, deliberately — a device is a
 * bare name, not a type, so the type bracket's starts_type dispatch would only
 * make the two paths hand the checker different node kinds for the same word.
 * One kind (VELO_AST_IDENT) means one reader on the far side. */
velo_ast_node_t *
parse_bracket_kwarg(parser_t *p)
{
    const velo_token_t *name = parser_advance(p); /* the keyword name */
    parser_advance(p);                            /* '=' */
    velo_ast_node_t *n = new_node(p, VELO_AST_KWARG, name->line, name->col);
    if (n == NULL) {
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->a = parse_expr(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* The EFFECT words of a function type, between its `)` and `->`
 * (DEC-FX-1, docs/function-effects-design.md): `parks`, `mutates`, each at
 * most once, recorded as VELO_LANG_FX_* bits in the FUNC_TYPE's `ival`.
 * Contextual: only an identifier spelled so, and only here, so both stay
 * ordinary names everywhere else. False (failed) on a repeated word. */
static bool
parse_effect_words(parser_t *p, velo_ast_node_t *n)
{
    for (;;) {
        int64_t bit = 0;
        if (check_ident_kw(p, "parks")) {
            bit = VELO_LANG_FX_PARKS;
        } else if (check_ident_kw(p, "mutates")) {
            bit = VELO_LANG_FX_MUTATES;
        } else {
            return true;
        }
        const velo_token_t *w = parser_advance(p);
        if ((n->ival & bit) != 0) {
            fail_at(p, VELO_ERROR_LANG_SYNTAX, w->line, w->col,
                    "effect '%.*s' written twice in a function type",
                    (int)w->length, w->lexeme);
            return false;
        }
        n->ival |= bit;
    }
}

/* The `shared` and `served` TYPE QUALIFIERS (DEC-68-24, DEC-1189-2): the
 * word followed by a type name. Contextual: each stays an ordinary
 * identifier everywhere else, and two names in a row are no other construct,
 * in a type or in an expression (where `shared Dict[K, V]()` constructs
 * one). */
bool
at_shared_qualifier(const parser_t *p)
{
    return (check_ident_kw(p, "shared") || check_ident_kw(p, "served")) &&
           peek2(p)->kind == VELO_TOK_IDENT;
}

static velo_ast_node_t *parse_type_level(parser_t *p);

/* `shared T` / `served T`: the named type T, its TYPE node's `flag` set and,
 * for `served`, its `ival` VELO_AST_TYPE_SERVED. Which T a qualifier admits
 * is the checker's table (typecheck_shared.c, typecheck_served.c). */
static velo_ast_node_t *
parse_shared_type(parser_t *p)
{
    const velo_token_t *q = parser_advance(p); /* the qualifier */
    bool served = q->length == 6 && memcmp(q->lexeme, "served", 6) == 0;
    if (at_shared_qualifier(p)) {
        if (check_ident_kw(p, served ? "served" : "shared")) {
            return fail(p, VELO_ERROR_LANG_SYNTAX, "`%s` written twice",
                        served ? "served" : "shared");
        }
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "`shared` and `served` exclude each other: a served "
                    "Dict is already reached from every task");
    }
    velo_ast_node_t *n = parse_type_level(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    n->flag = true;
    n->ival = served ? VELO_AST_TYPE_SERVED : 0;
    n->line = q->line;
    n->col = q->col;
    return n;
}

/* type := ['shared'] IDENT [ '[' type (',' type)* [',' IDENT '=' expr] ']' ]
 *       | '(' [['mut'] type (',' ['mut'] type)*] ')' effect* '->' type
 * effect := 'parks' | 'mutates' */
static velo_ast_node_t *
parse_type_level(parser_t *p)
{
    const velo_token_t *t = cur(p);
    if (at_shared_qualifier(p)) {
        return parse_shared_type(p);
    }
    /* A function type: `( T0, T1, … ) -> R` (or `() -> R`). The leading `(`
     * disambiguates from a named type; a `)` not followed by `->` is an error
     * (a bare parenthesised type is not a type form). */
    if (check(p, VELO_TOK_LPAREN)) {
        parser_advance(p); /* '(' */
        velo_ast_node_t *n = new_node(p, VELO_AST_FUNC_TYPE, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        if (!check(p, VELO_TOK_RPAREN)) {
            do {
                /* `(mut List[int]) -> None` (DEC-802-8 (a)):
                 * a `mut` parameter position, recorded as a bit of the
                 * FUNC_TYPE's `aux` (position i = bit i; a type with no
                 * `mut` position keeps the unset -1, which the checker reads
                 * as none, so a reified copy of it compares equal). `mut`
                 * is a soft keyword, so it counts only when a type follows
                 * it. */
                if (check_ident_kw(p, "mut") &&
                    (peek2(p)->kind == VELO_TOK_IDENT ||
                     peek2(p)->kind == VELO_TOK_LPAREN ||
                     peek2(p)->kind == VELO_TOK_KW_NONE)) {
                    parser_advance(p); /* 'mut' */
                    if (n->aux < 0) {
                        n->aux = 0; /* -1 (no `mut` position) stays as is */
                    }
                    if (n->items.count < 31) {
                        n->aux |= (int32_t)(1u << n->items.count);
                    }
                }
                adopt(p, &n->items, parse_type(p));
                if (p->failed) {
                    velo_ast_free(n);
                    return NULL;
                }
            } while (parser_accept(p, VELO_TOK_COMMA) &&
                     !check(p, VELO_TOK_RPAREN));
        }
        if (!expect(p, VELO_TOK_RPAREN, "')'") || !parse_effect_words(p, n) ||
            !expect(p, VELO_TOK_ARROW, "'->' after parameter types")) {
            velo_ast_free(n);
            return NULL;
        }
        n->a = parse_type(p); /* the return type (may itself be a function) */
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    /* A COMPILE-TIME type: `@typeof(expr)` stands exactly where a type name
     * would, and the meta layer resolves it to one during the check (which is
     * also the only moment at which it CAN be resolved — it names the type of
     * an expression). Backends read a type annotation through its recorded
     * `rtype`, never through this node's kind, so nothing below the checker has
     * to know the form exists. */
    if (check(p, VELO_TOK_AT)) {
        return parse_meta_call(p);
    }
    /* `None` is a keyword (it doubles as the None value literal), so it is not
     * lexed as an identifier; accept it here in type position. Its lexeme is
     * "None", which the checker resolves to the None type. */
    if (!check(p, VELO_TOK_IDENT) && !check(p, VELO_TOK_KW_NONE)) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED, "expected a type name");
    }
    parser_advance(p);
    velo_ast_node_t *n = new_node(p, VELO_AST_TYPE, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->text = t->lexeme;
    n->text_len = t->length;
    /* A dotted type `module.Name` or `pkg.module.Name`: the LAST IDENT is the
     * type name and every segment before it the module path. Store the module
     * qualifier as a child TYPE node in `a` — free for a plain named type,
     * which the checker reads to resolve `Name` in that module (module.Name is
     * not flat-visible). Its text is the written span, which the loader
     * canonicalizes for a package path. `None` is a keyword, not an IDENT, so
     * it never reaches here as a dotted base. */
    if (t->kind == VELO_TOK_IDENT && check(p, VELO_TOK_DOT)) {
        const velo_token_t *qlast = t;
        const velo_token_t *nm = t;
        while (parser_accept(p, VELO_TOK_DOT)) {
            if (!check(p, VELO_TOK_IDENT)) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "expected a type name after 'module.'");
            }
            qlast = nm;
            nm = parser_advance(p);
        }
        velo_ast_node_t *q = new_node(p, VELO_AST_TYPE, t->line, t->col);
        if (q == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        q->text = t->lexeme; /* the module path */
        q->text_len = (uint32_t)(qlast->lexeme + qlast->length - t->lexeme);
        n->a = q;
        n->text = nm->lexeme; /* the type name */
        n->text_len = nm->length;
    }
    if (parser_accept(p, VELO_TOK_LBRACKET)) {
        size_t argi = 0;
        do {
            /* A bracket argument that cannot BEGIN a type is a compile-time
             * VALUE (`Array[F32, 8]`). The grammar admits one in
             * any type bracket and WHICH names take one stays a CHECKER
             * decision — the T1 call-site precedent, and the only layering
             * that works here: the parser would otherwise have to know the
             * builtin type names, and the checker would still have to reject
             * `List[3]` (which it does, from ty_from_annotation's non-TYPE
             * arm). A type begins with a name, `None`, `(` (a function type)
             * or `@` (a compile-time type); everything else is an
             * expression. */
            bool starts_type =
                check(p, VELO_TOK_IDENT) || check(p, VELO_TOK_KW_NONE) ||
                check(p, VELO_TOK_LPAREN) || check(p, VELO_TOK_AT);
            /* …and a KEYWORD argument (`device=host`) is told from all of
             * them by the `=`, which no type and no bracket expression can
             * contain. Same layering: parsed anywhere, meaningful only where
             * the checker says. */
            adopt(p, &n->items,
                  at_bracket_kwarg(p, argi) ? parse_bracket_kwarg(p)
                  : starts_type             ? parse_value_type(p)
                                            : parse_expr(p));
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            argi++;
        } while (parser_accept(p, VELO_TOK_COMMA) &&
                 !check(p, VELO_TOK_RBRACKET));
        if (!expect(p, VELO_TOK_RBRACKET, "']'")) {
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* value_type := type ['!' type ('|' type)*]: a type a value may hold, a
 * fallible result `T ! E` included (a List element, a field, a parameter, a
 * local). A task's return annotation parses its own tail (parse_fn_tail); a
 * function type's return is not fallible (its call ABI carries no latch). */
velo_ast_node_t *
parse_value_type(parser_t *p)
{
    velo_ast_node_t *t = parse_type(p);
    if (t == NULL || p->failed || !check(p, VELO_TOK_BANG)) {
        return t;
    }
    if (t->kind == VELO_AST_FUNC_TYPE) {
        velo_ast_free(t);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "a function type cannot be fallible ('(...) -> T ! E') "
                    "yet");
    }
    const velo_token_t *bt = parser_advance(p); /* '!' */
    velo_ast_node_t *eu =
        new_node(p, VELO_AST_ERRUNION_TYPE, bt->line, bt->col);
    if (eu == NULL) {
        velo_ast_free(t);
        return NULL;
    }
    eu->a = t;
    do {
        adopt(p, &eu->items, parse_type(p));
        if (p->failed) {
            velo_ast_free(eu);
            return NULL;
        }
    } while (parser_accept(p, VELO_TOK_PIPE));
    return eu;
}

/* One type level (counted): `List[List[int]]` is two. */
velo_ast_node_t *
parse_type(parser_t *p)
{
    if (!nest_enter(p)) {
        return NULL;
    }
    velo_ast_node_t *n = parse_type_level(p);
    nest_leave(p);
    if (n == NULL || p->failed) {
        return n;
    }
    /* `None | T`: one spelling (DEC-OPT-2). */
    if (n->kind == VELO_AST_TYPE && n->a == NULL && n->items.count == 0 &&
        n->text_len == 4 && memcmp(n->text, "None", 4) == 0 &&
        check(p, VELO_TOK_PIPE)) {
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "an optional type is spelled `T | None`, not `None | T`");
    }
    /* `T | None` (DEC-OPT-1): the `|` belongs to this type ONLY when `None`
     * follows it, so an error set's `! A | B` and a sum declaration's
     * `A | B` keep theirs. `T | None | None` flattens to one node. */
    while (check(p, VELO_TOK_PIPE) && peek2(p)->kind == VELO_TOK_KW_NONE) {
        parser_advance(p); /* '|' */
        parser_advance(p); /* 'None' */
        if (n->kind == VELO_AST_OPTIONAL_TYPE) {
            continue;
        }
        velo_ast_node_t *opt =
            new_node(p, VELO_AST_OPTIONAL_TYPE, n->line, n->col);
        if (opt == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        opt->a = n;
        n = opt;
    }
    return n;
}
