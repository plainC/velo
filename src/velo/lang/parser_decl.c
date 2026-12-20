/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_decl.c
 * @brief domain.velo parser: declarations and the program.
 *
 * Parameters, the task/method tail, tasks, structs, constants, enums,
 * protocols, imports, sum types and parse_program.
 */

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/parser_internal.h"
#include "velo/lang/string.h" /* velo_lang_parse_int_literal (enum values) */

/* param := ['mut'] IDENT [':' type]. A `mut` param (flag = mutable) may be
 * mutated in place in the body; an ordinary param is immutable (a spawned child
 * still copy-on-writes a `mut` foreign arg). */
static velo_ast_node_t *
parse_param(parser_t *p)
{
    bool mutable = false;
    if (check_ident_kw(p, "mut")) {
        parser_advance(p); /* 'mut' */
        mutable = true;
    }
    /* `*args` collects extra positional arguments; `**kwargs` collects extra
     * keyword arguments (recorded in aux; both must be the trailing params). */
    velo_ast_param_kind_t pkind = VELO_AST_PARAM_NORMAL;
    if (parser_accept(p, VELO_TOK_STARSTAR)) {
        pkind = VELO_AST_PARAM_KWARGS;
    } else if (parser_accept(p, VELO_TOK_STAR)) {
        pkind = VELO_AST_PARAM_VARARG;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a parameter name")) {
        return NULL;
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_PARAM, name->line, name->col);
    if (n == NULL) {
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->flag = mutable;
    n->aux = pkind;
    if (parser_accept(p, VELO_TOK_COLON)) {
        n->a = parse_value_type(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (parser_accept(
            p, VELO_TOK_ASSIGN)) { /* an optional param's default value */
        n->b = parse_expr(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* One call argument: a keyword `name = value` (a VELO_AST_KWARG) if it is an
 * identifier immediately followed by `=`, else a positional expression.
 *
 * ALSO accepts the reserved word `timeout` here specifically (`sock_read(s,
 * n, timeout=<duration>)`): unlike `priority`/`isolate`/ `device` (R14/R50),
 * which were never added to the keyword table so they stay ordinary identifiers
 * everywhere and are recognised only by NAME at their one grammar position,
 * `timeout` already IS a hard keyword (VELO_TOK_KW_TIMEOUT, the `select …
 * timeout <dur>:` arm) — so it lexes to that token, never IDENT, and could not
 * otherwise spell a kwarg name at all. No ambiguity with the select arm's own
 * grammar: that spot never has
 * `=` immediately after `timeout` (a duration/expression follows, then
 * `:`), and a bare `timeout` was already a parse error everywhere outside
 * that one position (nothing regresses by widening what happens the ONE
 * place it is immediately followed by `=`). */
velo_ast_node_t *
parse_call_arg(parser_t *p)
{
    if (check(p, VELO_TOK_STARSTAR)) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "`**d` at a call site is dropped by design (a dict's "
                    "keys are not static): pass the values by keyword");
    }
    if (check(p, VELO_TOK_STAR)) {
        /* `f(*t)`: spread a tuple's positions as positional arguments. */
        const velo_token_t *st = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_UNARY, st->line, st->col);
        if (n == NULL) {
            return NULL;
        }
        n->op = VELO_TOK_STAR;
        n->a = parse_expr(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if ((check(p, VELO_TOK_IDENT) || check(p, VELO_TOK_KW_TIMEOUT)) &&
        peek2(p)->kind == VELO_TOK_ASSIGN) {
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
    return parse_expr(p);
}

/* Parse the shared tail of a task/method declaration into @p n (a TASK_DECL
 * with its name already set): '(' [params] ')' ['->' type] ':' block, then lift
 * a leading string-literal docstring out of the body into n->doc. Returns false
 * on a parse error (the caller frees @p n).
 *
 * When @p allow_bodyless (an `@extern` task), the ':' block is OPTIONAL: a
 * declaration that ends at the return type is body-less — n->b stays NULL, the
 * way a protocol method signature is — and the checker reads it as a foreign
 * function. A non-extern task never sets this, so it still requires its ':'. */
/* Parse a `! E1 | E2` error-union tail onto @p n's return annotation.
 *
 * ONE COPY for both return forms -- `-> T ! E` and a generator's
 * `-> yields T ! E` -- so the two cannot drift apart. A generic task may be
 * fallible: each monomorphized clone carries the union with its ok half
 * substituted. The `|` list is local to this site -- `|` in a general type
 * position stays the sum DECLARATION's. Returns false with p failed on any
 * error. */
static bool
parse_errunion_tail(parser_t *p, velo_ast_node_t *n)
{
    const velo_token_t *bt = parser_advance(p);
    velo_ast_node_t *eu =
        new_node(p, VELO_AST_ERRUNION_TYPE, bt->line, bt->col);
    if (eu == NULL) {
        return false;
    }
    eu->a = n->a;
    n->a = eu;
    do {
        adopt(p, &eu->items, parse_type(p));
        if (p->failed) {
            return false;
        }
    } while (parser_accept(p, VELO_TOK_PIPE));
    return true;
}

static bool
parse_fn_tail(parser_t *p, velo_ast_node_t *n, bool allow_bodyless)
{
    if (!expect(p, VELO_TOK_LPAREN, "'('")) {
        return false;
    }
    if (!check(p, VELO_TOK_RPAREN)) {
        bool kwonly = false;
        bool posonly = false;
        size_t kw_start = 0;
        do {
            /* A bare `/` separator (`/` followed by `,` or `)`) ends the
             * positional-only parameters: every parameter before it takes
             * its argument by position only. */
            if (check(p, VELO_TOK_SLASH) &&
                (peek2(p)->kind == VELO_TOK_COMMA ||
                 peek2(p)->kind == VELO_TOK_RPAREN)) {
                if (posonly || kwonly || n->items.count == 0) {
                    fail(p, VELO_ERROR_LANG_UNEXPECTED,
                         "a bare '/' must follow the positional-only "
                         "parameters, once, before any bare '*'");
                    return false;
                }
                for (size_t k = 0; k < n->items.count; k++) {
                    velo_ast_node_t *prev = n->items.items[k];
                    if (prev->aux == VELO_AST_PARAM_VARARG ||
                        prev->aux == VELO_AST_PARAM_KWARGS) {
                        fail(p, VELO_ERROR_LANG_UNEXPECTED,
                             "a bare '/' cannot follow *args or **kwargs");
                        return false;
                    }
                    prev->op = VELO_TOK_SLASH; /* mark positional-only */
                }
                parser_advance(p); /* consume the `/` */
                posonly = true;
                continue; /* the trailing comma is consumed by the while */
            }
            /* A bare `*` separator (`*` immediately followed by `,`) marks the
             * start of keyword-only parameters — every param after it must be
             * passed by keyword. It is not a parameter itself. (`*name` is a
             * `*args` param, handled by parse_param.) */
            if (check(p, VELO_TOK_STAR) && peek2(p)->kind == VELO_TOK_COMMA) {
                if (kwonly) {
                    fail(p, VELO_ERROR_LANG_UNEXPECTED,
                         "duplicate bare '*' in the parameter list");
                    return false;
                }
                parser_advance(p); /* consume the `*` */
                kwonly = true;
                kw_start = n->items.count;
                continue; /* the trailing comma is consumed by the while */
            }
            velo_ast_node_t *param = parse_param(p);
            if (param != NULL && kwonly) {
                param->op = VELO_TOK_STAR; /* mark keyword-only */
            }
            adopt(p, &n->items, param);
            if (p->failed) {
                return false;
            }
        } while (parser_accept(p, VELO_TOK_COMMA) &&
                 !check(p, VELO_TOK_RPAREN));
        /* The marker promises keyword-only params; `f(*,)` — where the
         * trailing-comma tolerance would otherwise let the loop exit right
         * after the marker — keeps its pre-tolerance diagnostic. */
        if (kwonly && n->items.count == kw_start) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "a bare '*' must be followed by at least one keyword-only "
                 "parameter");
            return false;
        }
    }
    if (!expect(p, VELO_TOK_RPAREN, "')'")) {
        return false;
    }
    bool generator = false;
    if (parser_accept(p, VELO_TOK_ARROW)) {
        if (parser_accept(p, VELO_TOK_KW_YIELDS)) {
            /* `-> yields T`: a GENERATOR task. The annotation is still
             * rewritten to List[T] (a collecting USE — a List bind, len() —
             * types as the list), but the body keeps its YIELD nodes and the
             * decl is MARKED is_generator (slice 1: both backends collect
             * eagerly from those nodes; the planned lazy slice keys the
             * per-use-site driver split on the marker). A body-less decl
             * (@extern / protocol sig) has nothing to yield from. */
            if (allow_bodyless) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED, "a generator needs a body");
                return false;
            }
            const velo_token_t *yt = cur(p);
            velo_ast_node_t *elem = parse_type(p);
            if (p->failed) {
                return false;
            }
            velo_ast_node_t *listty =
                new_node(p, VELO_AST_TYPE, yt->line, yt->col);
            if (listty == NULL) {
                velo_ast_free(elem);
                return false;
            }
            listty->text = "List";
            listty->text_len = 4;
            adopt(p, &listty->items, elem);
            n->a = listty;
            generator = true;
            if (check(p, VELO_TOK_BANG)) {
                /* `-> yields T ! E`: a FALLIBLE generator. The rewritten
                 * List[T] is wrapped in the SAME VELO_AST_ERRUNION_TYPE the
                 * ordinary `-> T ! E` branch below builds, which is what makes
                 * one type serve both drivers: the eager collect is
                 * `List[T] ! E` (the whole list, or the error), and the lazy
                 * pull propagates the error mid-iteration. The error belongs
                 * to the ITERATION, not to an element (DEC-FALLIBLE-GEN chose
                 * this over `yields (T ! E)` per pull, which would tax every
                 * consumer's match forever to express something that can
                 * happen only once, at the end).
                 *
                 * NOTE FOR ANY READER OF A GENERATOR'S ANNOTATION: task->a is
                 * now List[T] *or* an errunion wrapping it. A reader that digs
                 * out the element with task->a->items.items[0] gets the ERROR
                 * VARIANT unless it unwraps first -- that is not hypothetical,
                 * it is what the checker did until this landed. */
                if (!parse_errunion_tail(p, n)) {
                    return false;
                }
            }
        } else {
            n->a = parse_type(p); /* return type */
            if (p->failed) {
                return false;
            }
            if (check(p, VELO_TOK_BANG)) {
                /* `-> T ! E1 | E2`: a fallible task's error union
                 * (docs/lang/error-model.md). The `|` list is local to this
                 * site — `|` in a general type position stays the sum
                 * DECLARATION's. */
                if (!parse_errunion_tail(p, n)) {
                    return false;
                }
            }
        }
    }
    if (allow_bodyless && !check(p, VELO_TOK_COLON)) {
        /* Body-less `@extern` task: no ':' and no block, n->b left NULL. Only
         * reachable when the caller saw an `@extern`, so a plain task with a
         * forgotten body still hits the ':' error below. */
        return true;
    }
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        return false;
    }
    /* The docstring slot is checked on the TOKEN, before the body is parsed: an
     * f-string is desugared into an expression tree over its own
     * sub-token-list, so by the time the lift below sees it, it is not
     * recognisable as one and its position is the sub-lex's, not the source's.
     * Peek past the layout tokens to whatever the body's first statement starts
     * with. */
    for (size_t k = p->pos; k < p->count; k++) {
        velo_token_kind_t kind = p->toks[k].kind;
        if (kind == VELO_TOK_NEWLINE || kind == VELO_TOK_INDENT) {
            continue;
        }
        if (kind == VELO_TOK_FSTRING) {
            docstring_ok(p, p->toks[k].lexeme, p->toks[k].length,
                         p->toks[k].line, p->toks[k].col);
            return false;
        }
        break;
    }
    bool saved_gen = p->in_generator;
    p->in_generator = generator;
    n->b = parse_block(p);
    p->in_generator = saved_gen;
    if (p->failed) {
        return false;
    }
    /* The ONE rule (velo_ast_task_flags_of); the checker re-stamps it on
     * the final, macro-expanded tree. */
    n->task_flags = velo_ast_task_flags_of(n->b);
    /* Lift a leading docstring — the first body statement, if it is a bare
     * string literal — out of the body into the node (so it is metadata, not
     * executed). A MISSING docstring is not a parse error (a task's is a note,
     * a struct's is nothing at all); a malformed one is — see docstring_ok. */
    velo_ast_list_t *body = &n->b->items;
    if (body->count > 0 && body->items[0]->kind == VELO_AST_EXPR_STMT &&
        !body->items[0]->flag /* a discard `_ = "..."` is not a docstring */ &&
        body->items[0]->a != NULL &&
        body->items[0]->a->kind == VELO_AST_STRING) {
        const velo_ast_node_t *lit = body->items[0]->a;
        if (!docstring_ok(p, lit->text, lit->text_len, lit->line, lit->col)) {
            return false;
        }
        n->doc = lit->text;
        n->doc_len = lit->text_len;
        velo_ast_free(body->items[0]);
        for (size_t i = 1; i < body->count; i++) {
            body->items[i - 1] = body->items[i];
        }
        body->count--;
    }
    if (generator) {
        if (n->a == NULL) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "a generator needs `-> yields T`");
            return false;
        }
        n->is_generator = true;
    }
    return true;
}

/* Optional generic parameter list `[T, U, …]` after a task/struct name, stored
 * in @p n->c (a container whose items are the parameter IDENTs). No `[` leaves
 * n->c NULL (non-generic). Returns false on a parse/OOM error (@p n freed by
 * the caller).
 *
 * A member may carry an ANNOTATION — `N: int` — which makes it a CONST-GENERIC
 * VALUE parameter rather than a type parameter; the annotation
 * lands on the IDENT's @c a. The bracket is the whole discriminator here, in
 * the grammar's usual style: WHICH annotations are admissible (only `int` in
 * v1), and whether the declaration may carry a value parameter at all (a task
 * may, a struct may not — DEC-49-T1-SPLIT), are the CHECKER's rules, the same
 * way every other annotation rule is. */
static bool
parse_type_params(parser_t *p, velo_ast_node_t *n)
{
    if (!parser_accept(p, VELO_TOK_LBRACKET)) {
        return true; /* not generic */
    }
    velo_ast_node_t *tp = new_node(p, VELO_AST_BLOCK, n->line, n->col);
    if (tp == NULL) {
        return false;
    }
    n->c = tp;
    do {
        const velo_token_t *name = cur(p);
        if (!expect(p, VELO_TOK_IDENT, "a type parameter name")) {
            return false;
        }
        velo_ast_node_t *id =
            new_node(p, VELO_AST_IDENT, name->line, name->col);
        if (id == NULL) {
            return false;
        }
        id->text = name->lexeme;
        id->text_len = name->length;
        adopt(p, &tp->items, id); /* adopt FIRST: the annotation below can
                                     fail, and an un-adopted node would leak */
        if (!p->failed && parser_accept(p, VELO_TOK_COLON)) {
            id->a = parse_type(p);
            if (p->failed) {
                return false;
            }
        }
    } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
             !check(p, VELO_TOK_RBRACKET));
    return !p->failed &&
           expect(p, VELO_TOK_RBRACKET, "']' after type parameters");
}

/* Does the argument starting at the cursor spell a FUNCTION TYPE — a `(`
 * whose MATCHING `)` is immediately followed by `->`? Pure lookahead over the
 * token list; the cursor does not move. Only that shape is a type in an
 * argument position: a `(` with anything else after its `)` is an ordinary
 * parenthesised (or tuple) expression. */
static bool
meta_arg_is_func_type(const parser_t *p)
{
    if (!check(p, VELO_TOK_LPAREN)) {
        return false;
    }
    size_t depth = 0;
    for (size_t i = p->pos; i < p->count; i++) {
        if (p->toks[i].kind == VELO_TOK_LPAREN) {
            depth++;
        } else if (p->toks[i].kind == VELO_TOK_RPAREN) {
            if (--depth == 0) {
                return i + 1 < p->count &&
                       p->toks[i + 1].kind == VELO_TOK_ARROW;
            }
        }
    }
    return false; /* unbalanced: let the expression parser report it */
}

/* meta := '@' IDENT ['[' [args] ']' | '(' [args] ')'] NEWLINE — one
 * compile-time meta attribute. The BRACKET picks which of the two `@` forms it
 * is, and that is the whole distinction the grammar draws:
 *
 *   - `@name` / `@name[args]` — a DECORATOR (flag=false): it parameterises the
 *     declaration it precedes, e.g. `@deprecated["use send_v2 instead"]`. The
 *     brackets are the language's existing compile-time bracket (`List[int]`,
 *     `Dict[str, int]`): they annotate, they do not evaluate.
 *   - `@name(args)` — an ACTION (flag=true): the compiler INVOKES it where it
 * is written, e.g. `@compile_error("not supported on this target")`. Parens are
 *     the language's call bracket, and an action is a call — of the compiler.
 *
 * The arguments are ordinary expressions (parsed, not evaluated) and may be
 * keyword arguments (`@extern[header="matrix.h"]`), reusing a call's argument
 * grammar and its VELO_AST_KWARG node — plus one form no expression grammar
 * has: a FUNCTION-TYPE literal, `(int) -> int` (the signature `@has_method`
 * matches), told apart by the `->` after its matching `)`. What an attribute's
 * arguments may BE is the meta layer's rule, not the grammar's — meta.c
 * validates each attribute's name, form, and arguments, so a new `@` form
 * needs no parser change. */
velo_ast_node_t *
parse_meta_call(parser_t *p)
{
    const velo_token_t *at = parser_advance(p); /* '@' */
    velo_ast_node_t *n = new_node(p, VELO_AST_META, at->line, at->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "an attribute name after '@'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->flag = check(p, VELO_TOK_LPAREN); /* '(' => an invocation */
    if (n->flag || check(p, VELO_TOK_LBRACKET)) {
        velo_token_kind_t close = n->flag ? VELO_TOK_RPAREN : VELO_TOK_RBRACKET;
        parser_advance(p);      /* '(' or '[' */
        if (!check(p, close)) { /* `@name()` / `@name[]` is an empty arg list */
            do {
                /* A FUNCTION-TYPE literal as an argument — `(int) -> int`,
                 * the signature `@has_method` matches. A leading `(` is
                 * ambiguous with a parenthesised/tuple EXPRESSION until the
                 * matching `)`, so it is a type exactly when a `->` follows
                 * that. Which attributes accept one stays the meta layer's
                 * rule, like every other argument rule. */
                adopt(p, &n->items,
                      meta_arg_is_func_type(p) ? parse_type(p)
                                               : parse_call_arg(p));
            } while (!p->failed && parser_accept(p, VELO_TOK_COMMA) &&
                     !check(p, close));
        }
        if (p->failed ||
            !expect(p, close,
                    n->flag ? "')' after the attribute's arguments"
                            : "']' after the attribute's arguments")) {
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* An attribute in a DECLARATION position: the same `@name…`, and then the line
 * must end. In an expression or a type position there is no newline to expect —
 * the attribute is part of a larger construct — so those call parse_meta_call
 * directly. */
static velo_ast_node_t *
parse_meta(parser_t *p)
{
    velo_ast_node_t *n = parse_meta_call(p);
    if (n == NULL) {
        return NULL;
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline after the attribute")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* task_decl := ['async'] 'task' IDENT ['[' type-params ']'] '(' [params] ')'
 *              ['->' type] ':' block */
static velo_ast_node_t *
parse_task(parser_t *p, bool allow_bodyless)
{
    const velo_token_t *t = cur(p);
    bool is_async = parser_accept(p, VELO_TOK_KW_ASYNC);
    velo_ast_node_t *n = new_node(p, VELO_AST_TASK_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->flag = is_async;
    if (!expect(p, VELO_TOK_KW_TASK, "'task'")) {
        velo_ast_free(n);
        return NULL;
    }
    const velo_token_t *name = expect_name(p, "a task name");
    if (name == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    if (!parse_type_params(p, n) || /* optional `[T, …]` */
        !parse_fn_tail(p, n,
                       allow_bodyless)) { /* '(' params ')' ['->' t] ':' b */
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* method := 'def' IDENT '(' params ')' ['->' type] ':' block — a struct method.
 * A TASK_DECL node (its first param is `self`; the checker types self to the
 * owning struct and the compiler mints it as a global "Struct.method"). */
velo_ast_node_t *
parse_method(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'def' */
    velo_ast_node_t *n = new_node(p, VELO_AST_TASK_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = expect_name(p, "a method name");
    if (name == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    if (!parse_fn_tail(p, n, false)) { /* a method always has a body */
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* A struct method and the decorators above it (`@property`): each a
 * DECORATOR, held on the method's own metas for the checker (meta.c's
 * velo_lang_meta_method_attrs says which may stand there). */
static velo_ast_node_t *
parse_decorated_method(parser_t *p)
{
    velo_ast_list_t metas = {0};
    while (!p->failed && check(p, VELO_TOK_AT)) {
        velo_ast_node_t *meta = parse_meta(p);
        if (meta != NULL && meta->flag) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "an action ('@%.*s(...)') cannot stand in a struct body; a "
                 "method's decorator is written '@%.*s'",
                 (int)meta->text_len, meta->text, (int)meta->text_len,
                 meta->text);
            velo_ast_free(meta);
            break;
        }
        if (meta == NULL || !list_append(&metas, meta)) {
            velo_ast_free(meta);
            if (!p->failed) {
                fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            }
            break;
        }
        while (parser_accept(p, VELO_TOK_NEWLINE)) {
        }
    }
    if (!p->failed && !check(p, VELO_TOK_KW_DEF)) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "a decorator in a struct body must precede a method ('def'), "
             "but got %s",
             velo_token_kind_name(cur(p)->kind));
    }
    velo_ast_node_t *n = p->failed ? NULL : parse_method(p);
    if (n == NULL) {
        for (size_t i = 0; i < metas.count; i++) {
            velo_ast_free(metas.items[i]);
        }
        free((void *)metas.items);
        return NULL;
    }
    for (size_t i = 0; i < metas.count; i++) {
        if (!list_append(&n->metas, metas.items[i])) {
            for (size_t k = i; k < metas.count; k++) {
                velo_ast_free(metas.items[k]);
            }
            free((void *)metas.items);
            velo_ast_free(n);
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return NULL;
        }
    }
    free((void *)metas.items);
    return n;
}

/* The optional docstring at the TOP OF AN INDENTED BODY — a struct's, an
 * enum's, a protocol's: a leading string literal, taken out of the body into
 * @p n->doc so it is metadata rather than a member. The caller has consumed the
 * INDENT; on return the cursor is at the body's first real item.
 *
 * ONE COPY of the rule for every body-bearing declaration that has no
 * statements to lift one out of (a task's is lifted from its parsed BLOCK
 * instead, in parse_fn_tail). Fully optional everywhere it is used — a missing
 * one is not even a note; a MALFORMED one is a parse error (docstring_ok).
 *
 * Returns false with the parser failed; the caller frees its node. */
static bool
parse_body_docstring(parser_t *p, velo_ast_node_t *n)
{
    if (!check(p, VELO_TOK_STRING) && !check(p, VELO_TOK_FSTRING) &&
        !check(p, VELO_TOK_RSTRING)) {
        return true;
    }
    const velo_token_t *s = parser_advance(p);
    if (!docstring_ok(p, s->lexeme, s->length, s->line, s->col) ||
        !expect(p, VELO_TOK_NEWLINE, "a newline after the docstring")) {
        return false;
    }
    n->doc = s->lexeme;
    n->doc_len = s->length;
    return true;
}

/* The optional docstring of a ONE-LINE declaration — a `type` sum, a `const`:
 * an indented block below it holding nothing but the string.
 *
 *     type Shape = Circle | Rect
 *         """Anything the renderer can draw."""
 *
 * A one-liner has no body to open with a docstring, so the block IS the body,
 * and indentation is what keeps the docstring syntactically INSIDE the
 * declaration — a string on the line below at column 1 would be a free-floating
 * statement that could as easily attach to what comes next. @p what names the
 * declaration in the diagnostic for a block holding anything else. A blank line
 * before the block is allowed, as it is before a task's docstring: the lexer
 * emits no INDENT for one.
 *
 * Called after the declaration's terminating NEWLINE. Returns false with the
 * parser failed; the caller frees its node. */
static bool
parse_trailing_docstring(parser_t *p, velo_ast_node_t *n, const char *what)
{
    if (!parser_accept(p, VELO_TOK_INDENT)) {
        return true;
    }
    if (!check(p, VELO_TOK_STRING) && !check(p, VELO_TOK_FSTRING) &&
        !check(p, VELO_TOK_RSTRING)) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "an indented block below a '%s' holds only its docstring, but got "
             "%s",
             what, velo_token_kind_name(cur(p)->kind));
        return false;
    }
    return parse_body_docstring(p, n) &&
           expect(p, VELO_TOK_DEDENT, "a dedent ending the docstring");
}

/* An INVARIANT clause's `where` is CONTEXT-SENSITIVE, exactly as the
 * refinement form's is: `where` is a live identifier in
 * this language — a variable, a parameter and a struct FIELD may all be called
 * that — and reserving it would break those for a word the grammar needs in
 * one position.
 *
 * A struct body is the one place where the two readings actually collide, and
 * the token AFTER the name settles it with no lookahead beyond one: a field is
 * `where ':' <type>`, the clause is `where <expr>`. `where: int` therefore
 * still declares a field, and `where self.lo <= self.hi` still opens a clause
 * — pinned, since nothing else would fail if a later change made `where` a
 * keyword. */
static bool
at_invariant_clause(const parser_t *p)
{
    return check_ident_kw(p, "where") && peek2(p)->kind != VELO_TOK_COLON;
}

/* `where <expr>` -> a VELO_AST_INVARIANT node with the predicate in `b`. The
 * caller has already established that this is a clause and not a field, and
 * owns placing the result in the struct's `a`. NULL on a parse error (already
 * reported). */
static velo_ast_node_t *
parse_invariant_clause(parser_t *p, velo_ast_node_t *base_type)
{
    const velo_token_t *t = parser_advance(p); /* 'where' */
    velo_ast_node_t *n = new_node(p, VELO_AST_INVARIANT, t->line, t->col);
    if (n == NULL) {
        velo_ast_free(base_type);
        return NULL;
    }
    n->a = base_type;
    n->b = parse_expr(p);
    if (p->failed || n->b == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* struct_decl := 'struct' IDENT [type_params] ':' NEWLINE
 *               INDENT [STRING NEWLINE] field* [where_clause] method* DEDENT
 *             | 'struct' IDENT '=' IDENT where_clause NEWLINE
 *               [INDENT STRING NEWLINE DEDENT]
 *   STRING       := the struct's optional docstring (lifted into n->doc)
 *   field        := IDENT ':' type NEWLINE   (kept in n->items)
 *   method       := 'def' …                  (kept in n->b->items; first param
 * = self)
 *   where_clause := 'where' expr NEWLINE     (kept in n->a)
 *
 * THE CLAUSE'S POSITION IS STRICT — after every field, before any method — and
 * that is the tight end of a choice that can only be loosened later:
 * admitting a position now is permanent, refusing one is not. It also reads
 * the way it is checked: the fields are what the predicate may mention, so it
 * follows them.
 *
 * The DERIVED form (`struct X = Base where …`) declares X with a CLONE of
 * Base's fields and NOTHING else — velo has no inheritance, so Base's methods
 * do not transfer and X is nominally distinct from Base. The cloning happens
 * in the checker (a parser cannot resolve `Base`); here the base only has to
 * be recorded, in the clause's `a`.
 */
static velo_ast_node_t *
parse_struct(parser_t *p, bool allow_bodyless)
{
    const velo_token_t *t = parser_advance(p); /* 'struct' */
    velo_ast_node_t *n = new_node(p, VELO_AST_STRUCT_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a struct name")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    if (!parse_type_params(p, n)) { /* optional `[T, …]` */
        velo_ast_free(n);
        return NULL;
    }
    if (parser_accept(p, VELO_TOK_ASSIGN)) {
        /* The DERIVED form. The base is a BARE NAME on purpose: a variant of
         * it (`Base[int]`, `m.Base`) would each need a resolution rule this
         * slice has not settled, and "expected a struct name" here is a better
         * answer than a checker diagnostic about a struct nobody named. */
        const velo_token_t *bt = cur(p);
        if (!expect(p, VELO_TOK_IDENT, "a struct name to derive from")) {
            velo_ast_free(n);
            return NULL;
        }
        velo_ast_node_t *base = new_node(p, VELO_AST_TYPE, bt->line, bt->col);
        if (base == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        base->text = bt->lexeme;
        base->text_len = bt->length;
        if (!at_invariant_clause(p)) {
            velo_ast_free(base);
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "'struct %.*s = %.*s' must carry a 'where' clause — a "
                        "derived struct exists to add an invariant",
                        (int)name->length, name->lexeme, (int)bt->length,
                        bt->lexeme);
        }
        n->a = parse_invariant_clause(p, base);
        if (p->failed || n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        if (!expect(p, VELO_TOK_NEWLINE,
                    "a newline after the 'where' clause")) {
            velo_ast_free(n);
            return NULL;
        }
        if (!parse_trailing_docstring(p, n, "struct")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (allow_bodyless && !check(p, VELO_TOK_COLON)) {
        /* Body-less `@extern` struct: an OPAQUE handle to the named C type — no
         * ':' and no field list. flag marks the node body-less (n->items stays
         * empty, distinct from an empty-bodied struct); the checker reads it as
         * an opaque nominal type. Only reachable when the caller saw `@extern`.
         */
        n->flag = true;
        return n;
    }
    if (!expect(p, VELO_TOK_COLON, "':'") ||
        !expect(p, VELO_TOK_NEWLINE, "a newline") ||
        !expect(p, VELO_TOK_INDENT, "an indented field list")) {
        velo_ast_free(n);
        return NULL;
    }
    /* A struct's docstring: a leading string literal, lifted out of the body
     * into the node the same way a task's is (so it is metadata, never a
     * field). Fully OPTIONAL — unlike a task's, a missing one is not even a
     * note: a struct is often just a named record of typed fields, and there is
     * nothing to say about it that the fields do not already say. */
    if (!parse_body_docstring(p, n)) {
        velo_ast_free(n);
        return NULL;
    }
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        if (at_invariant_clause(p)) {
            if (n->a != NULL) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "a struct carries at most one 'where' clause — "
                            "combine the conditions with 'and'");
            }
            if (n->b != NULL) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "a struct's 'where' clause must come before its "
                            "methods");
            }
            n->a = parse_invariant_clause(p, NULL);
            if (p->failed || n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            if (!expect(p, VELO_TOK_NEWLINE,
                        "a newline after the 'where' clause")) {
                velo_ast_free(n);
                return NULL;
            }
            continue;
        }
        if (check(p, VELO_TOK_KW_DEF) || check(p, VELO_TOK_AT)) {
            /* Methods live in a separate container (n->b) so n->items stays a
             * pure field list — all field-index logic is unchanged. */
            if (n->b == NULL) {
                n->b = new_node(p, VELO_AST_BLOCK, cur(p)->line, cur(p)->col);
                if (n->b == NULL) {
                    velo_ast_free(n);
                    return NULL;
                }
            }
            adopt(p, &n->b->items, parse_decorated_method(p));
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            continue;
        }
        const velo_token_t *fname = cur(p);
        if (n->a != NULL) {
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "a struct's 'where' clause must come after ALL of its "
                        "fields");
        }
        if (!expect(p, VELO_TOK_IDENT, "a field name") ||
            !expect(p, VELO_TOK_COLON, "':' after the field name")) {
            velo_ast_free(n);
            return NULL;
        }
        velo_ast_node_t *field =
            new_node(p, VELO_AST_FIELD, fname->line, fname->col);
        if (field == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        field->text = fname->lexeme;
        field->text_len = fname->length;
        adopt(p, &n->items, field);
        /* adopt frees `field` on an OOM append, so confirm it is owned by `n`
         * before mutating it (otherwise field->a would be a use-after-free). */
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        field->a = parse_value_type(p);
        if (parser_accept(p, VELO_TOK_ASSIGN)) { /* a field's default value */
            field->b = parse_expr(p);
        }
        if (p->failed || !expect(p, VELO_TOK_NEWLINE, "a newline")) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the struct")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* const NAME: TYPE = <literal> [INDENT STRING NEWLINE DEDENT]
 *
 * A module-level named constant. The annotation is REQUIRED — a const is a
 * module's exported surface, and its type should be readable without evaluating
 * its initializer.
 *
 * The initializer is a LITERAL (optionally negated), not an expression: the
 * value has to be known to the front end, which folds every reference into it,
 * and a literal is the whole of "known" without a constant-expression
 * evaluator. `const tau: float = 6.283185307179586` is not worse than
 * `2.0 * pi` here; it is just spelled out.
 */
static velo_ast_node_t *
parse_const(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'const' */
    velo_ast_node_t *n = new_node(p, VELO_AST_CONST_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a constant name") ||
        !expect(p, VELO_TOK_COLON, "':' and a type (a const must be typed)")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->a = parse_type(p);
    if (n->a == NULL ||
        !expect(p, VELO_TOK_ASSIGN, "'=' and a constant value")) {
        velo_ast_free(n);
        return NULL;
    }
    /* The value is a full expression — a CONSTANT one, but the parser does not
     * police that: whether every leaf is compile-time-known needs the type
     * environment (an IDENT could be another const or a task), so the checker
     * enforces it (require_const_expr). Parsing it as an ordinary expression is
     * also what makes the fold-by-clone work: the checker replaces a reference
     * with a CLONE of this subtree and lowers it the ordinary way, so the
     * backends need no notion of "const" — `int_min = -9223372036854775807 - 1`
     * lowers as the same UNARY/BINARY any expression would. A literal keeps its
     * value in its TEXT, so this also sidesteps the int-min trap: the magnitude
     * 9223372036854775808 has no valid literal token, but the expression that
     * computes it does. */
    n->b = parse_expr(p);
    if (n->b == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline after the const")) {
        velo_ast_free(n);
        return NULL;
    }
    if (!parse_trailing_docstring(p, n, "const")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* enum_decl := 'enum' IDENT ':' NEWLINE INDENT [STRING NEWLINE]
 *   (member (',' member)* [','] NEWLINE)+ method* DEDENT
 *   where member := IDENT ['=' ['-'] INT], and STRING is the enum's optional
 *   docstring (lifted into node->doc).
 * Members are IDENT nodes; each member's int value (auto-numbered from 0,
 * reset after an explicit `= N`) is baked into node->aux. `= N` honours a
 * 0x/0b/0o base prefix (via velo_lang_parse_int_literal). Comma-grouping lets
 * a big kind enum read like data — several members per line, trailing comma
 * allowed like every other comma list.
 *
 * Under `@flags` auto-numbering is powers of two instead: the first auto
 * member is 1, and each later auto member takes the next power of two above
 * the HIGHEST value so far — so an explicit composite (`ALL = 7`, or `= 0`
 * for an empty NONE) never collides with what auto-numbering hands out
 * next.
 *
 * method := 'def' … — spelled and parsed IDENTICALLY to a struct
 * method (parse_method), kept in a separate container (node->b, mirroring
 * STRUCT_DECL's) so node->items stays a pure member list — every member-index
 * / auto-numbering rule above is unchanged. `def` may appear ANYWHERE after
 * the member list starts — members and methods may interleave, because the
 * `def` test sits at the top of the member loop and a `def` never touches the
 * member/auto-numbering counters; in practice this reads as "members, then
 * methods", the same shape a struct's fields-then-methods takes. */
static velo_ast_node_t *
parse_enum(parser_t *p, bool flags)
{
    const velo_token_t *t = parser_advance(p); /* 'enum' */
    velo_ast_node_t *n = new_node(p, VELO_AST_ENUM_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "an enum name") ||
        !expect(p, VELO_TOK_COLON, "':'") ||
        !expect(p, VELO_TOK_NEWLINE, "a newline") ||
        !expect(p, VELO_TOK_INDENT, "an indented member list")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    /* The enum's own docstring, the same optional leading string a struct
     * takes — an enum is a named set of constants, and what the set MEANS is
     * exactly what the member names cannot say. */
    if (!parse_body_docstring(p, n)) {
        velo_ast_free(n);
        return NULL;
    }
    /* Member values are the full velo `int` range: int64_t
     * throughout. `next_over` / `fnext_over` say the auto value would not
     * fit (an int64 +1 wrap, or 2^63 for @flags -- bits 0..62 are usable, a
     * flag being non-negative), so an auto member there is a clean error. */
    int64_t next = 0;
    bool next_over = false;
    int64_t fnext = 1; /* @flags: the next auto power of two */
    bool fnext_over = false;
    int64_t highest = 0; /* @flags: the highest value handed out so far */
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        if (check(p, VELO_TOK_AT)) {
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "a decorator in an enum body is not supported: "
                        "'@property' and '@staticmethod' decorate a "
                        "struct's methods");
        }
        if (check(p, VELO_TOK_KW_DEF)) {
            /* Methods live in a separate container (n->b), same as a
             * struct's — see parse_struct's identical arm. */
            if (n->b == NULL) {
                n->b = new_node(p, VELO_AST_BLOCK, cur(p)->line, cur(p)->col);
                if (n->b == NULL) {
                    velo_ast_free(n);
                    return NULL;
                }
            }
            adopt(p, &n->b->items, parse_method(p));
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            continue;
        }
        do {
            const velo_token_t *mname = cur(p);
            if (!expect(p, VELO_TOK_IDENT, "a member name")) {
                velo_ast_free(n);
                return NULL;
            }
            /* The member node is built and ADOPTED BEFORE its value is
             * parsed, so every failure path below frees through `n` — the
             * same discipline parse_struct's field loop uses, and the reason
             * it uses it: a string value held in a local leaked on the
             * `@flags` overflow error, which is a source-reachable path and
             * not merely an OOM one. */
            velo_ast_node_t *m =
                new_node(p, VELO_AST_IDENT, mname->line, mname->col);
            if (m == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            m->text = mname->lexeme;
            m->text_len = mname->length;
            adopt(p, &n->items, m);
            if (p->failed) { /* adopt freed `m` on an OOM append */
                velo_ast_free(n);
                return NULL;
            }
            bool ex = false;
            int64_t val = flags ? (fnext_over ? 0 : fnext) : next;
            if (check(p, VELO_TOK_ASSIGN) &&
                peek2(p)->kind == VELO_TOK_STRING) {
                /* `MEMBER = "text"` — a STRING-VALUED member (`@derive[str]`).
                 * The member keeps its auto-numbered ordinal as its runtime
                 * value: a str enum is still an int at run time, and the string
                 * is what str()/f-strings render. Which enums may carry one is
                 * the CHECKER's rule (the decorator), not the grammar's, so a
                 * string here parses anywhere and is refused with a message
                 * that names the decorator. */
                parser_advance(p); /* '=' */
                const velo_token_t *sv = parser_advance(p);
                m->a = new_node(p, VELO_AST_STRING, sv->line, sv->col);
                if (m->a == NULL) {
                    velo_ast_free(n);
                    return NULL;
                }
                m->a->text = sv->lexeme;
                m->a->text_len = sv->length;
            } else if (parser_accept(p, VELO_TOK_ASSIGN)) {
                ex = true;
                bool neg = parser_accept(p, VELO_TOK_MINUS);
                const velo_token_t *num = cur(p);
                if (!check(p, VELO_TOK_INT) && !check(p, VELO_TOK_MINUS)) {
                    /* Name the RULE, not just the token we wanted: the natural
                     * near misses here are `f"…"`, `r"…"` and `'c'`, and an
                     * author reaching for one of those is thinking about text,
                     * not integers. "expected an integer value but got RSTRING"
                     * answers a question they did not ask. */
                    fail(p, VELO_ERROR_LANG_UNEXPECTED,
                         "an enum member's value is an integer, or a plain "
                         "\"...\" string on a '@derive[str]' enum — got %s",
                         velo_token_kind_name(cur(p)->kind));
                    velo_ast_free(n);
                    return NULL;
                }
                if (!expect(p, VELO_TOK_INT, "an integer value")) {
                    velo_ast_free(n);
                    return NULL;
                }
                int64_t v = 0; /* honours 0x/0b/0o like any int literal */
                if (!velo_lang_parse_int_literal(num->lexeme, num->length,
                                                 &v)) {
                    /* Caret on the literal, not past it: `expect`
                     * has already consumed the token. The only way the
                     * decoder refuses an INT lexeme is range. */
                    bool dec = true;
                    for (uint32_t k = 0; k < num->length; k++) {
                        if (num->lexeme[k] < '0' || num->lexeme[k] > '9') {
                            dec = false;
                        }
                    }
                    fail_at(p, VELO_ERROR_LANG_UNEXPECTED, num->line, num->col,
                            dec ? "enum value %.*s is out of range for int "
                                  "(64-bit)"
                                : "enum value %.*s does not fit in 64 bits",
                            (int)num->length, num->lexeme);
                    velo_ast_free(n);
                    return NULL;
                }
                val = neg ? (int64_t)(0 - (uint64_t)v) : v;
            }
            if (!ex && (flags ? fnext_over : next_over)) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "the next %s auto value overflows the 64-bit int "
                     "range — give the member an explicit value",
                     flags ? "'@flags'" : "enum");
                velo_ast_free(n);
                return NULL;
            }
            next_over = val == INT64_MAX;
            next = next_over ? val : val + 1;
            if (val > highest) {
                highest = val;
            }
            while (!fnext_over && fnext <= highest) {
                if (fnext > INT64_MAX / 2) {
                    fnext_over = true; /* the next power would be 2^63 */
                } else {
                    fnext <<= 1;
                }
            }
            m->ival = val;
        } while (parser_accept(p, VELO_TOK_COMMA) &&
                 !check(p, VELO_TOK_NEWLINE));
        if (!expect(p, VELO_TOK_NEWLINE, "a newline")) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the enum")) {
        velo_ast_free(n);
        return NULL;
    }
    if (n->items.count == 0) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "an enum needs at least one member");
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* method_sig := 'def' IDENT '(' [params] ')'
 *               ['->' type ['!' type ('|' type)*]] NEWLINE
 * A protocol method signature (no body): a bodyless TASK_DECL (b == NULL). */
static velo_ast_node_t *
parse_method_sig(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'def' */
    velo_ast_node_t *n = new_node(p, VELO_AST_TASK_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = expect_name(p, "a method name");
    if (name == NULL || !expect(p, VELO_TOK_LPAREN, "'('")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    if (!check(p, VELO_TOK_RPAREN)) {
        do {
            adopt(p, &n->items, parse_param(p));
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
        } while (parser_accept(p, VELO_TOK_COMMA) &&
                 !check(p, VELO_TOK_RPAREN));
    }
    if (!expect(p, VELO_TOK_RPAREN, "')'")) {
        velo_ast_free(n);
        return NULL;
    }
    if (parser_accept(p, VELO_TOK_ARROW)) {
        n->a = parse_type(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        /* `-> T ! E`: a fallible slot, the same error union a method's
         * return carries; a satisfier spells the same one. */
        if (check(p, VELO_TOK_BANG) && !parse_errunion_tail(p, n)) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_NEWLINE,
                "a newline (a protocol method has no body)")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* protocol_decl := 'protocol' IDENT ':' NEWLINE
 *                  INDENT [STRING NEWLINE] (method_sig)+ DEDENT
 * text=name; b->items = the method signatures (bodyless TASK_DECLs); STRING is
 * the protocol's optional docstring (lifted into node->doc). */
static velo_ast_node_t *
parse_protocol(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'protocol' */
    velo_ast_node_t *n = new_node(p, VELO_AST_PROTOCOL_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a protocol name") ||
        !expect(p, VELO_TOK_COLON, "':'") ||
        !expect(p, VELO_TOK_NEWLINE, "a newline") ||
        !expect(p, VELO_TOK_INDENT, "an indented method list")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->b = new_node(p, VELO_AST_BLOCK, t->line, t->col); /* sig container */
    if (n->b == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    /* The protocol's own docstring — the contract in prose, above the method
     * signatures that state it in types. */
    if (!parse_body_docstring(p, n)) {
        velo_ast_free(n);
        return NULL;
    }
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        if (!check(p, VELO_TOK_KW_DEF)) {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "a protocol body holds only 'def' method signatures");
            velo_ast_free(n);
            return NULL;
        }
        adopt(p, &n->b->items, parse_method_sig(p));
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the protocol")) {
        velo_ast_free(n);
        return NULL;
    }
    if (n->b->items.count == 0) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "a protocol needs at least one method");
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* module_path := IDENT ('.' IDENT)*, at the cursor (an IDENT). Sets @p text /
 * @p len to the span from the first segment to the last: the WRITTEN path,
 * which the loader canonicalizes (docs/packages-design.md section 2). */
static void
parse_module_path(parser_t *p, const char **text, uint32_t *len)
{
    const velo_token_t *first = parser_advance(p);
    const velo_token_t *last = first;
    while (check(p, VELO_TOK_DOT) && peek2(p)->kind == VELO_TOK_IDENT) {
        parser_advance(p); /* '.' */
        last = parser_advance(p);
    }
    *text = first->lexeme;
    *len = (uint32_t)(last->lexeme + last->length - first->lexeme);
}

/* import := 'from' module_path 'import' ( '*' | IDENT (',' IDENT)* ) NEWLINE
 *         | 'import' module_path ['as' IDENT] NEWLINE
 * text=module path; items=imported-name IDENT nodes (empty => `import *`). */
static velo_ast_node_t *
parse_import(parser_t *p)
{
    /* Two forms share this. `from X import a, b` / `from X import *` binds the
     * named (or all) declarations into the FLAT scope. `import X` (flag set)
     * binds nothing flat — X's declarations are reached only as `X.member`.
     * The flag is what tells an empty `items` apart: a
     * `from X import *` and an `import X` both have no items, but the first is
     * a wildcard (every name visible) and the second a module qualifier (no
     * name visible). velo_ast_visible_from reads the flag to keep them
     * distinct. */
    const velo_token_t *kw = parser_advance(p); /* 'from' or 'import' */
    const bool dotted = kw->kind == VELO_TOK_KW_IMPORT;
    if (!check(p, VELO_TOK_IDENT)) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    dotted ? "expected a module name after 'import'"
                           : "expected a module name after 'from'");
    }
    const char *path = NULL;
    uint32_t path_len = 0;
    parse_module_path(p, &path, &path_len);
    velo_ast_node_t *n = new_node(p, VELO_AST_IMPORT, kw->line, kw->col);
    if (n == NULL) {
        return NULL;
    }
    n->text = path;
    n->text_len = path_len;
    n->flag = dotted;
    if (dotted) {
        /* `import X` — reached as `X.member`. `import X as Y` binds the ALIAS Y
         * as the qualifier instead: `n->text` stays the REAL module name (the
         * load target and the mangled prefix, so `import X as Y` and
         * `from X import …` produce the SAME symbol), and `n->a` holds the
         * alias IDENT that dotted access matches on. */
        if (parser_accept(p, VELO_TOK_KW_AS)) {
            if (!check(p, VELO_TOK_IDENT)) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "expected a module alias after 'as'");
                velo_ast_free(n);
                return NULL;
            }
            const velo_token_t *al = parser_advance(p);
            velo_ast_node_t *alias =
                new_node(p, VELO_AST_IDENT, al->line, al->col);
            if (alias == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            alias->text = al->lexeme;
            alias->text_len = al->length;
            n->a = alias;
        }
        if (!expect(p, VELO_TOK_NEWLINE, "a newline after 'import <module>'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (!expect(p, VELO_TOK_KW_IMPORT, "'import'")) {
        velo_ast_free(n);
        return NULL;
    }
    if (!parser_accept(
            p, VELO_TOK_STAR)) { /* `*` => import all (items stays empty) */
        do {
            if (check(p, VELO_TOK_KW_ERROR)) {
                /* A task named `error` is reachable only dotted: a bare
                 * `error(...)` is the keyword. */
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "'error' cannot be imported by name (a bare 'error' is "
                     "a keyword); write 'import %.*s' and call "
                     "'%.*s.error(...)'",
                     (int)n->text_len, n->text, (int)n->text_len, n->text);
                velo_ast_free(n);
                return NULL;
            }
            if (!check(p, VELO_TOK_IDENT)) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "expected an imported name or '*'");
                velo_ast_free(n);
                return NULL;
            }
            const velo_token_t *nm = parser_advance(p);
            velo_ast_node_t *id =
                new_node(p, VELO_AST_IDENT, nm->line, nm->col);
            if (id == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            id->text = nm->lexeme;
            id->text_len = nm->length;
            /* `y as z` binds the LOCAL name z: id->text stays the real name y
             * (which decl), id->a holds the alias IDENT z.
             * velo_ast_reachable_as maps a bare `z` back to y. (The item is
             * adopted, so ast_free frees id->a with it.) */
            if (parser_accept(p, VELO_TOK_KW_AS)) {
                if (!check(p, VELO_TOK_IDENT)) {
                    fail(p, VELO_ERROR_LANG_UNEXPECTED,
                         "expected a name after 'as'");
                    velo_ast_free(id); /* not yet adopted into n->items */
                    velo_ast_free(n);
                    return NULL;
                }
                const velo_token_t *al = parser_advance(p);
                velo_ast_node_t *alias =
                    new_node(p, VELO_AST_IDENT, al->line, al->col);
                if (alias == NULL) {
                    velo_ast_free(id); /* not yet adopted into n->items */
                    velo_ast_free(n);
                    return NULL;
                }
                alias->text = al->lexeme;
                alias->text_len = al->length;
                id->a = alias;
            }
            adopt(p, &n->items, id);
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
        } while (parser_accept(p, VELO_TOK_COMMA));
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline after the import")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* `type S = A | None` / `A | B | None` (docs/optional-design.md DEC-OPT-3). */
static const char k_none_not_a_variant[] =
    "`None` is not a sum variant: a sum is already nullable, and velo has no "
    "type aliases; write `T | None` where the type is used";

/* A later sum variant: IDENT ('.' IDENT)*. The last IDENT is the struct name;
 * any segments before it ride in `a` as a TYPE node spanning the written
 * module path, as parse_type stores a dotted annotation. (parse_type itself
 * would swallow a trailing `| None` as an optional.) */
static velo_ast_node_t *
parse_variant_name(parser_t *p)
{
    const velo_token_t *first = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a variant struct name")) {
        return NULL;
    }
    velo_ast_node_t *var = new_node(p, VELO_AST_IDENT, first->line, first->col);
    if (var == NULL) {
        return NULL;
    }
    const velo_token_t *qlast = first;
    const velo_token_t *nm = first;
    while (parser_accept(p, VELO_TOK_DOT)) {
        if (!check(p, VELO_TOK_IDENT)) {
            velo_ast_free(var);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "expected a variant struct name after 'module.'");
        }
        qlast = nm;
        nm = parser_advance(p);
    }
    if (nm != first) {
        velo_ast_node_t *q =
            new_node(p, VELO_AST_TYPE, first->line, first->col);
        if (q == NULL) {
            velo_ast_free(var);
            return NULL;
        }
        q->text = first->lexeme;
        q->text_len = (uint32_t)(qlast->lexeme + qlast->length - first->lexeme);
        var->a = q;
    }
    var->text = nm->lexeme;
    var->text_len = nm->length;
    return var;
}

/* sum_decl := 'type' IDENT '=' variant ('|' variant)* NEWLINE
 * variant := IDENT ('.' IDENT)*
 *             [INDENT STRING NEWLINE DEDENT]
 *
 * A nominal tagged union: each variant names an existing struct, bare or
 * module-qualified (`color.Color`: the module path rides in the IDENT's `a`,
 * as a dotted type annotation stores it). items holds the variant IDENT
 * nodes; the checker resolves them to struct decls. The
 * indented STRING is the sum's optional docstring — see
 * parse_trailing_docstring for why a one-line declaration takes it that way. */
static velo_ast_node_t *
parse_sum(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'type' */
    velo_ast_node_t *n = new_node(p, VELO_AST_SUM_DECL, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a type name") ||
        !expect(p, VELO_TOK_ASSIGN, "'=' after the type name")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;

    /* The first element decides which declaration this is, and it is parsed as
     * a TYPE so that a refinement may name any type (`int`, `List[int]`) rather
     * than only a bare identifier. A SUM's variants are plain struct names, so
     * the sum path rewrites this node's kind back to IDENT below — which keeps
     * every existing SUM consumer untouched. */
    velo_ast_node_t *first = parse_type(p);
    if (p->failed || first == NULL) {
        velo_ast_free(n);
        return NULL;
    }

    /* `where` IS CONTEXT-SENSITIVE, NOT A KEYWORD. It is a live identifier in
     * this language today — usable as a variable, a parameter and a struct
     * field (measured) — and reserving it would break those for a word this
     * grammar needs in exactly one position. Here the parser already knows it
     * has just read `type X = <type>`, so matching the LEXEME costs nothing and
     * keeps the name available everywhere else. */
    if (check_ident_kw(p, "where")) {
        parser_advance(p); /* 'where' */
        n->kind = VELO_AST_REFINE_DECL;
        n->a = first;
        n->b = parse_expr(p);
        if (p->failed || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        if (!expect(p, VELO_TOK_NEWLINE, "a newline after the refinement")) {
            velo_ast_free(n);
            return NULL;
        }
        if (!parse_trailing_docstring(p, n, "type")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }

    if (first->kind == VELO_AST_OPTIONAL_TYPE) {
        velo_ast_free(first);
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED, "%s", k_none_not_a_variant);
    }
    /* A SUM. Its variants name existing structs, so a parameterised
     * first element is not one — say so here rather than letting the checker
     * report something about a struct that was never named.
     *
     * NOTE the FIRST element and the later ones fail with different wording,
     * deliberately: at this token the declaration could still have been a
     * refinement, so parse_type's "expected a type name" is the honest answer
     * for `type X = 3 | B`. Only once a `|` has been seen is "a sum variant
     * names a struct" known to be the right advice. */
    if (first->kind != VELO_AST_TYPE || first->items.count != 0) {
        velo_ast_free(first);
        velo_ast_free(n);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "a sum variant names a struct");
    }
    first->kind = VELO_AST_IDENT;
    adopt(p, &n->items, first);
    while (!p->failed && parser_accept(p, VELO_TOK_PIPE)) {
        if (check(p, VELO_TOK_KW_NONE)) {
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED, "%s",
                        k_none_not_a_variant);
        }
        velo_ast_node_t *var = parse_variant_name(p);
        if (var == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        adopt(p, &n->items, var);
    }
    if (!p->failed &&
        !expect(p, VELO_TOK_NEWLINE, "a newline after the type")) {
        velo_ast_free(n);
        return NULL;
    }
    if (!p->failed && !parse_trailing_docstring(p, n, "type")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* Does @p metas (a decl's collected decorators) include an `@extern`? The
 * parser needs only the attribute's PRESENCE — to let the declaration below be
 * body-less — not whether it is well-formed, which is the checker's job. */
static bool
metas_allow_bodyless(const velo_ast_list_t *metas)
{
    for (size_t i = 0; i < metas->count; i++) {
        const velo_ast_node_t *m = metas->items[i];
        if (m == NULL || m->kind != VELO_AST_META) {
            continue;
        }
        /* BOTH attributes make a body-less declaration grammatical, and for
         * the same reason: the body lives in C. They differ only in WHERE —
         * `@extern` in a foreign library, `@native` in velo's own builtin
         * registry — which is the checker's business, not the grammar's. */
        if (m->text_len == 6 && (strncmp(m->text, "extern", 6) == 0 ||
                                 strncmp(m->text, "native", 6) == 0)) {
            return true;
        }
    }
    return false;
}

/* Does @p metas include a `@flags`? Mirrors metas_allow_bodyless: the parser
 * needs only the PRESENCE — it switches the enum below to powers-of-two
 * auto-numbering, which must happen where member values are baked. Whether
 * the attribute is well-formed stays the checker's job. */
static bool
metas_have_flags(const velo_ast_list_t *metas)
{
    for (size_t i = 0; i < metas->count; i++) {
        const velo_ast_node_t *m = metas->items[i];
        if (m != NULL && m->kind == VELO_AST_META && m->text_len == 5 &&
            strncmp(m->text, "flags", 5) == 0) {
            return true;
        }
    }
    return false;
}

/* The line an SPDX header may sit on at most: tools/check_spdx.sh's rule. */
#define SOURCE_LICENSE_LAST_LINE 5u

/* Stamp @p n with the license expression of the source's own header comment.
 * Only the comments above the first token count, and only an expression of
 * SPDX's own alphabet: the text lands inside a C comment, so a line that could
 * close that comment is treated as no license line at all. */
static void
take_source_license(parser_t *p, velo_ast_node_t *n)
{
    static const char tag[] = "SPDX-License-Identifier:";
    const size_t taglen = sizeof tag - 1;
    uint32_t first_code = cur(p)->line;
    for (size_t i = 0; i < p->ncomments; i++) {
        const velo_comment_t *c = &p->comments[i];
        if (c->line >= first_code || c->line > SOURCE_LICENSE_LAST_LINE) {
            return;
        }
        const char *s = c->text + 1; /* past the `#` */
        const char *end = c->text + c->len;
        while (s < end && (*s == ' ' || *s == '\t')) {
            s++;
        }
        if ((size_t)(end - s) <= taglen || memcmp(s, tag, taglen) != 0) {
            continue;
        }
        s += taglen;
        while (s < end && (*s == ' ' || *s == '\t')) {
            s++;
        }
        while (end > s &&
               (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
            end--;
        }
        for (const char *q = s; q < end; q++) {
            if (!isalnum((unsigned char)*q) && strchr(" .+-:()", *q) == NULL) {
                return;
            }
        }
        if (s < end) {
            n->spdx = s;
            n->spdx_len = (uint32_t)(end - s);
        }
        return;
    }
}

bool
velo_token_opens_decl(const velo_token_t *t)
{
    if (t->col != 1) {
        return false;
    }
    switch (t->kind) {
    case VELO_TOK_KW_TASK:
    case VELO_TOK_KW_ASYNC:
    case VELO_TOK_KW_STRUCT:
    case VELO_TOK_KW_ERROR:
    case VELO_TOK_KW_PROTOCOL:
    case VELO_TOK_KW_ENUM:
    case VELO_TOK_KW_TYPE:
    case VELO_TOK_KW_CONST:
    case VELO_TOK_KW_FROM:
    case VELO_TOK_KW_IMPORT:
    case VELO_TOK_AT:
        return true;
    default:
        return false;
    }
}

/* velo_parse_recovering, after a top-level failure: keep the first diagnostic,
 * clear the sticky state and skip to the next declaration past @p from, the
 * position the failed one started at (so a failure there cannot loop). False
 * when the parse must stop: not recovering, or out of memory. */
static bool
recover_top_level(parser_t *p, size_t from)
{
    if (!p->recover || p->diag.error == VELO_ERROR_OUT_OF_MEMORY) {
        return false;
    }
    if (!p->recovered) {
        p->first_diag = p->diag;
        p->recovered = true;
    }
    p->failed = false;
    walrus_free(p); /* the failed statement's pending bindings */
    p->nest_depth = 0;
    p->block_depth = 0;
    p->in_generator = false;
    p->in_defer = false;
    if (p->pos <= from) {
        p->pos = from + 1;
    }
    while (!check(p, VELO_TOK_EOF) && !velo_token_opens_decl(cur(p))) {
        (void)parser_advance(p);
    }
    return true;
}

/* program := (NEWLINE | task_decl | struct_decl | import)* EOF */
velo_ast_node_t *
parse_program(parser_t *p)
{
    velo_ast_node_t *n = new_node(p, VELO_AST_PROGRAM, 1, 1);
    if (n == NULL) {
        return NULL;
    }
    p->program = n; /* the owner of minted lexemes (see parser_t.program) */
    /* The MODULE's own `@attribute` lines: those written above the module
     * docstring, which is what they attach to (`@deprecated` on a whole file).
     * Anything after the docstring decorates a declaration instead — so the
     * docstring is the boundary between "this is about the module" and "this is
     * about the next task". Skip blank lines first. */
    while (parser_accept(p, VELO_TOK_NEWLINE)) {
    }
    take_source_license(p, n);
    /* An ACTION written up here is a mistake — this slot is defined by what it
     * decorates, and an action decorates nothing — but it is not the PARSER's
     * mistake to name: which attributes are actions is the meta layer's table,
     * not the grammar's. So take it as written and let meta.c say so, which is
     * also what lets it tell `@compile_error(...)` (an action in the wrong
     * place) from `@deprecated(...)` (a decorator in the wrong FORM). */
    while (!p->failed && check(p, VELO_TOK_AT)) {
        velo_ast_node_t *meta = parse_meta(p);
        if (meta == NULL || !list_append(&n->metas, meta)) {
            velo_ast_free(meta);
            if (!p->failed) {
                fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            }
            velo_ast_free(n);
            return NULL;
        }
        while (parser_accept(p, VELO_TOK_NEWLINE)) {
        }
    }
    /* Optional module docstring: a leading string literal (a checker error if
     * absent). */
    if (check(p, VELO_TOK_STRING) || check(p, VELO_TOK_FSTRING) ||
        check(p, VELO_TOK_RSTRING)) {
        const velo_token_t *s = parser_advance(p);
        if (!docstring_ok(p, s->lexeme, s->length, s->line, s->col) ||
            !expect(p, VELO_TOK_NEWLINE,
                    "a newline after the module docstring")) {
            if (!recover_top_level(p, p->pos)) {
                velo_ast_free(n);
                return NULL;
            }
        } else {
            n->doc = s->lexeme;
            n->doc_len = s->length;
        }
    }
    while (!check(p, VELO_TOK_EOF)) {
        if (parser_accept(p, VELO_TOK_NEWLINE)) {
            continue;
        }
        const size_t decl_start = p->pos;
        comment_attach_t c = take_comments(p, cur(p)->line);
        /* The `@attribute` lines here are of both forms, and they part ways:
         *
         *   - a DECORATOR (`@name` / `@name[…]`) parameterises the declaration
         *     below it, so it is held until that declaration is parsed and then
         *     handed to it. Only a task can carry one for now; anything else is
         *     rejected here, where the attribute is still in hand and the
         *     message can say what it may precede.
         *   - an ACTION (`@name(…)`) decorates nothing: it is a top-level
         *     compile-time directive that fires where it is written, so it goes
         *     straight onto the PROGRAM's action list, in source order.
         *
         * Blank lines between an attribute and its task are allowed. */
        velo_ast_list_t metas = {0};
        while (!p->failed && check(p, VELO_TOK_AT)) {
            velo_ast_node_t *meta = parse_meta(p);
            if (meta == NULL ||
                !list_append(meta->flag ? &n->actions : &metas, meta)) {
                velo_ast_free(meta);
                if (!p->failed) {
                    fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
                }
                break;
            }
            while (parser_accept(p, VELO_TOK_NEWLINE)) {
            }
        }
        if (!p->failed && metas.count == 0 && check(p, VELO_TOK_EOF)) {
            break; /* the file ended with an action — nothing follows to parse
                    */
        }
        if (!p->failed && metas.count > 0 && !check(p, VELO_TOK_KW_TASK) &&
            !check(p, VELO_TOK_KW_ASYNC) && !check(p, VELO_TOK_KW_STRUCT) &&
            !check(p, VELO_TOK_KW_ENUM) && !check(p, VELO_TOK_KW_TYPE)) {
            /* Name the attribute and both forms — the likeliest way to land
             * here is writing an ACTION in decorator brackets
             * (`@compile_error["…"]`), where "can only precede a task or a
             * struct" alone would not say what to fix.
             *
             * The message must NOT claim that `@name` *is* a decorator: which
             * names are decorators is the meta layer's table, not the
             * grammar's, and meta.c calls the very same mis-write an ACTION
             * when a task does happen to follow it. So speak about the BRACKET,
             * which is all the parser actually knows. */
            const velo_ast_node_t *m = metas.items[0];
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "an attribute in decorator brackets ('@%.*s[...]') can only "
                 "precede a task, a struct, an enum or a sum type, but got %s "
                 "— an action, which stands alone, is written '@%.*s(...)'",
                 (int)m->text_len, m->text, velo_token_kind_name(cur(p)->kind),
                 (int)m->text_len, m->text);
        }
        if (p->failed) {
            for (size_t i = 0; i < metas.count; i++) {
                velo_ast_free(metas.items[i]);
            }
            free((void *)metas.items);
            if (recover_top_level(p, decl_start)) {
                continue;
            }
            velo_ast_free(n);
            return NULL;
        }

        /* An `@extern` among the decorators lets the task/struct below be
         * body-less (a foreign function / an opaque handle). The parser gates
         * the grammar on the attribute's PRESENCE; whether it is well-formed,
         * and its keys, is the checker's (velo_lang_meta_extern's). */
        bool ext = metas_allow_bodyless(&metas);
        velo_ast_node_t *decl = NULL;
        if (check(p, VELO_TOK_KW_TASK) || check(p, VELO_TOK_KW_ASYNC)) {
            decl = parse_task(p, ext);
            if (decl != NULL) {
                decl->metas = metas; /* the task owns them now */
                metas = (velo_ast_list_t){0};
            }
        } else if (check(p, VELO_TOK_KW_STRUCT)) {
            decl = parse_struct(p, ext);
            if (decl != NULL) {
                decl->metas =
                    metas; /* the struct owns them now (e.g. @derive) */
                metas = (velo_ast_list_t){0};
            }
        } else if (check(p, VELO_TOK_KW_ERROR)) {
            /* `error struct Name:` — an ordinary struct carrying the error
             * marker (op = KW_ERROR): the only type admissible in the error
             * half of a `T ! E` union. A struct, not its own kind, so every
             * struct capability (methods, @derive, ctor) works unchanged. */
            parser_advance(p);
            if (!check(p, VELO_TOK_KW_STRUCT)) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "expected 'struct' after 'error'");
            } else {
                decl = parse_struct(p, ext);
                if (decl != NULL) {
                    decl->op = VELO_TOK_KW_ERROR;
                    decl->metas = metas;
                    metas = (velo_ast_list_t){0};
                }
            }
        } else if (check(p, VELO_TOK_KW_PROTOCOL)) {
            decl = parse_protocol(p);
        } else if (check(p, VELO_TOK_KW_ENUM)) {
            decl = parse_enum(p, metas_have_flags(&metas));
            if (decl != NULL) {
                decl->metas = metas; /* the enum owns them (e.g. @derive) */
                metas = (velo_ast_list_t){0};
            }
        } else if (check(p, VELO_TOK_KW_TYPE)) {
            decl = parse_sum(p);
            if (decl != NULL) {
                /* A sum's @derive; on a refinement the checker refuses them
                 * (synthesize_derived_methods). */
                decl->metas = metas;
                metas = (velo_ast_list_t){0};
            }
        } else if (check(p, VELO_TOK_KW_CONST)) {
            decl = parse_const(p);
        } else if (check(p, VELO_TOK_KW_FROM) || check(p, VELO_TOK_KW_IMPORT)) {
            decl = parse_import(p);
        } else {
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "expected a 'task', 'struct', 'protocol', 'enum', 'type', "
                 "'const', 'from', or 'import' but got %s",
                 velo_token_kind_name(cur(p)->kind));
        }
        apply_comments(decl, c);
        adopt(p, &n->items, decl);
        if (p->failed) {
            /* Attributes the failed declaration never took ownership of. */
            for (size_t i = 0; i < metas.count; i++) {
                velo_ast_free(metas.items[i]);
            }
            free((void *)metas.items);
            if (recover_top_level(p, decl_start)) {
                continue;
            }
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}
