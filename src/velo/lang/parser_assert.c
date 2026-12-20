/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_assert.c
 * @brief Parser: the `assert` statement and its desugar.
 *
 * `assert cond[, msg]` becomes `if not cond: fault(text)`. When `cond` is
 * one comparison the text carries a slot per operand (velo_ast_assert_slots),
 * filled here with the operand's source text and by the checker with its
 * value where it can.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_assert.h"
#include "velo/lang/parser_internal.h"
#include "velo/lang/token.h"

/* Is @p c a comparison an `assert` renders both sides of
 * (velo_ast_assert_slots)? */
static bool
assert_is_comparison(const velo_ast_node_t *c)
{
    if (c != NULL && c->kind == VELO_AST_UNARY && c->op == VELO_TOK_KW_NOT) {
        c = c->a; /* `not in` */
        return c != NULL && c->kind == VELO_AST_BINARY &&
               c->op == VELO_TOK_KW_IN;
    }
    if (c == NULL || c->kind != VELO_AST_BINARY) {
        return false;
    }
    switch (c->op) {
    case VELO_TOK_EQ:
    case VELO_TOK_NE:
    case VELO_TOK_LT:
    case VELO_TOK_LE:
    case VELO_TOK_GT:
    case VELO_TOK_GE:
    case VELO_TOK_KW_IN:
        return true;
    default:
        return false;
    }
}

/* The comparison operator of the condition in tokens [@p from, @p to): the
 * first one outside brackets (the left operand holds none, since a
 * comparison binds looser than any operand). Returns its index and sets
 * *@p after to the right operand's first token; @p to when there is none. */
static size_t
assert_split(const parser_t *p, size_t from, size_t to, size_t *after)
{
    int depth = 0;
    for (size_t i = from; i < to; i++) {
        const velo_token_t *t = &p->toks[i];
        velo_token_kind_t next =
            i + 1 < to ? p->toks[i + 1].kind : (velo_token_kind_t)0;
        switch (t->kind) {
        case VELO_TOK_LPAREN:
        case VELO_TOK_LBRACKET:
        case VELO_TOK_LBRACE:
            depth++;
            continue;
        case VELO_TOK_RPAREN:
        case VELO_TOK_RBRACKET:
        case VELO_TOK_RBRACE:
            depth--;
            continue;
        default:
            break;
        }
        if (depth != 0 || i == from) {
            continue;
        }
        if (t->kind == VELO_TOK_IDENT && t->length == 2 &&
            memcmp(t->lexeme, "is", 2) == 0) {
            *after = i + (next == VELO_TOK_KW_NOT ? 2 : 1); /* `is [not]` */
            return i;
        }
        if (t->kind == VELO_TOK_KW_NOT && next == VELO_TOK_KW_IN) {
            *after = i + 2;
            return i;
        }
        switch (t->kind) {
        case VELO_TOK_EQ:
        case VELO_TOK_NE:
        case VELO_TOK_LT:
        case VELO_TOK_LE:
        case VELO_TOK_GT:
        case VELO_TOK_GE:
        case VELO_TOK_KW_IN:
            *after = i + 1;
            return i;
        default:
            break;
        }
    }
    return to;
}

/* A STRING whose value is the source text of tokens [@p from, @p to): how a
 * rich assert renders an operand the checker cannot (velo_ast_assert_slots).
 * NULL on OOM (reported). */
static velo_ast_node_t *
assert_source_string(parser_t *p, size_t from, size_t to, uint32_t ln,
                     uint32_t col)
{
    const char *src = p->toks[from].lexeme;
    const velo_token_t *last = &p->toks[to - 1];
    size_t n = (size_t)(last->lexeme + last->length - src);
    char *buf = malloc(2 * n + 3);
    const char *text = NULL;
    size_t k = 0;
    if (buf != NULL) {
        buf[k++] = '"';
        for (size_t i = 0; i < n; i++) {
            const char *esc = NULL; /* the escape a literal spells it by */
            switch (src[i]) {
            case '"':
                esc = "\\\"";
                break;
            case '\\':
                esc = "\\\\";
                break;
            case '\n':
                esc = "\\n";
                break;
            case '\t':
                esc = "\\t";
                break;
            case '\r':
                esc = "\\r";
                break;
            default:
                break;
            }
            if (esc != NULL) {
                buf[k++] = esc[0];
                buf[k++] = esc[1];
            } else {
                buf[k++] = src[i];
            }
        }
        buf[k++] = '"';
        text = velo_ast_own_text(p->program, buf, k);
        free(buf);
    }
    velo_ast_node_t *s =
        text != NULL ? new_node(p, VELO_AST_STRING, ln, col) : NULL;
    if (s == NULL) {
        return p->failed ? NULL
                         : fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    s->text = text;
    s->text_len = (uint32_t)k;
    return s;
}

/* A STRING node for the static lexeme @p lexeme; NULL on OOM (reported). */
static velo_ast_node_t *
assert_lexeme(parser_t *p, const char *lexeme, uint32_t ln, uint32_t col)
{
    velo_ast_node_t *s = new_node(p, VELO_AST_STRING, ln, col);
    if (s != NULL) {
        s->text = lexeme;
        s->text_len = (uint32_t)strlen(lexeme);
    }
    return s;
}

/* `@p l + @p r`, taking both; NULL on OOM (reported). */
static velo_ast_node_t *
assert_concat(parser_t *p, velo_ast_node_t *l, velo_ast_node_t *r, uint32_t ln,
              uint32_t col)
{
    velo_ast_node_t *cat =
        l != NULL && r != NULL ? new_node(p, VELO_AST_BINARY, ln, col) : NULL;
    if (cat == NULL) {
        velo_ast_free(l);
        velo_ast_free(r);
        return p->failed ? NULL
                         : fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    cat->op = VELO_TOK_PLUS;
    cat->a = l;
    cat->b = r;
    return cat;
}

/* @p head followed by both operands of the comparison in the condition's
 * tokens [@p from, @p to), in the shape velo_ast_assert_slots reads. Takes
 * @p head; returns it as it is when no operator is found; NULL on OOM. */
static velo_ast_node_t *
assert_rich_text(parser_t *p, velo_ast_node_t *head, size_t from, size_t to,
                 uint32_t ln, uint32_t col)
{
    size_t after = to;
    size_t op = assert_split(p, from, to, &after);
    if (op == to || after >= to) {
        return head;
    }
    velo_ast_node_t *t = assert_concat(
        p, head, assert_lexeme(p, VELO_AST_ASSERT_LEFT_LEXEME, ln, col), ln,
        col);
    t = assert_concat(p, t, assert_source_string(p, from, op, ln, col), ln,
                      col);
    t = assert_concat(
        p, t, assert_lexeme(p, VELO_AST_ASSERT_RIGHT_LEXEME, ln, col), ln, col);
    return assert_concat(p, t, assert_source_string(p, after, to, ln, col), ln,
                         col);
}

/* assert_stmt := 'assert' expr [',' expr] NEWLINE, desugared (see the caller).
 */
velo_ast_node_t *
parse_assert(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'assert' */
    uint32_t ln = t->line;
    uint32_t col = t->col;
    size_t cond_from = p->pos;
    velo_ast_node_t *cond = parse_expr(p);
    size_t cond_to = p->pos;
    velo_ast_node_t *msg = NULL;
    size_t wl0 = p->wl_count;
    if (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
        msg = parse_expr(p);
    }
    if (!p->failed && walrus_refuse_since(p, wl0, "an `assert` message")) {
        velo_ast_free(cond);
        velo_ast_free(msg);
        return NULL;
    }
    if (p->failed ||
        !expect(p, VELO_TOK_NEWLINE, "a newline after the statement")) {
        velo_ast_free(cond);
        velo_ast_free(msg);
        return NULL;
    }
    /* Each node is freed by the cleanup below until it is linked under
     * another (its pointer is then cleared), so OOM never frees twice. */
    velo_ast_node_t *iff = new_node(p, VELO_AST_IF, ln, col);
    velo_ast_node_t *neg = new_node(p, VELO_AST_UNARY, ln, col);
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, ln, col);
    velo_ast_node_t *stmt = new_node(p, VELO_AST_EXPR_STMT, ln, col);
    velo_ast_node_t *call = new_node(p, VELO_AST_CALL, ln, col);
    velo_ast_node_t *callee = new_node(p, VELO_AST_IDENT, ln, col);
    velo_ast_node_t *head = new_node(p, VELO_AST_STRING, ln, col);
    velo_ast_node_t *cat =
        msg != NULL ? new_node(p, VELO_AST_BINARY, ln, col) : NULL;
    velo_ast_node_t *scall =
        msg != NULL ? new_node(p, VELO_AST_CALL, ln, col) : NULL;
    velo_ast_node_t *sname =
        msg != NULL ? new_node(p, VELO_AST_IDENT, ln, col) : NULL;
    if (!(iff && neg && blk && stmt && call && callee && head) ||
        (msg != NULL && !(cat && scall && sname))) {
        goto oom;
    }
    static const char k_plain[] = "\"AssertionError\"";
    static const char k_head[] = "\"AssertionError: \"";
    head->text = msg != NULL ? k_head : k_plain;
    head->text_len =
        (uint32_t)(msg != NULL ? sizeof k_head - 1 : sizeof k_plain - 1);
    velo_ast_node_t *arg = head;
    if (msg != NULL) {
        sname->text = "str";
        sname->text_len = 3;
        velo_ast_pin_builtin_callee(sname);
        scall->a = sname;
        sname = NULL;
        if (!list_append(&scall->items, msg)) {
            goto oom;
        }
        cat->op = VELO_TOK_PLUS;
        cat->a = head;
        cat->b = scall;
        msg = NULL;
        scall = NULL;
        head = NULL;
        arg = cat;
    }
    if (assert_is_comparison(cond)) {
        /* `assert a == b` names both values in its fault text */
        head = NULL;
        cat = assert_rich_text(p, arg, cond_from, cond_to, ln, col);
        arg = cat;
        if (arg == NULL) {
            goto oom;
        }
    }
    callee->text = "fault";
    callee->text_len = 5;
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    callee = NULL;
    if (!list_append(&call->items, arg)) {
        goto oom;
    }
    cat = NULL;
    head = NULL;
    stmt->a = call;
    call = NULL;
    if (!list_append(&blk->items, stmt)) {
        goto oom;
    }
    stmt = NULL;
    neg->op = VELO_TOK_KW_NOT;
    neg->flag = true; /* an assert's condition, named so by the checker */
    neg->a = cond;
    cond = NULL;
    iff->a = neg;
    iff->b = blk;
    return iff;
oom:
    velo_ast_free(iff);
    velo_ast_free(neg);
    velo_ast_free(blk);
    velo_ast_free(stmt);
    velo_ast_free(call);
    velo_ast_free(callee);
    velo_ast_free(head);
    velo_ast_free(cat);
    velo_ast_free(scall);
    velo_ast_free(sname);
    velo_ast_free(cond);
    velo_ast_free(msg);
    return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
}
