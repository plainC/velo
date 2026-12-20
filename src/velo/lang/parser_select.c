/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_select.c
 * @brief domain.velo parser: the `select` statement.
 *
 * The select arms (future, `readable`, `recv` and `timeout`) and the
 * statement that collects them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/parser_internal.h"

/* One select arm: `case NAME = await <future>:` block, `case
 * readable(<handle>):` block, or `timeout <dur>:` block. */
static velo_ast_node_t *
parse_select_arm(parser_t *p)
{
    if (check(p, VELO_TOK_KW_CASE) && peek_at(p, 1)->kind == VELO_TOK_IDENT &&
        peek_at(p, 1)->length == 8 &&
        memcmp(peek_at(p, 1)->lexeme, "readable", 8) == 0 &&
        peek_at(p, 2)->kind == VELO_TOK_LPAREN) {
        /* `case readable(<handle>):` — a CONTEXTUAL word, recognised only
         * here and only before `(`: `case readable = await f:` is still the
         * future arm binding a variable named `readable` (the `=` decides),
         * and `readable` stays an ordinary identifier everywhere else. The
         * handle's type (Socket / TlsConn) and the plain-name rule are the
         * checker's. */
        const velo_token_t *t = parser_advance(p); /* 'case' */
        velo_ast_node_t *n = new_node(p, VELO_AST_READABLE, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        parser_advance(p);    /* 'readable' */
        parser_advance(p);    /* '(' */
        n->a = parse_expr(p); /* the Socket / TlsConn */
        if (p->failed ||
            !expect(p, VELO_TOK_RPAREN, "')' closing readable(...)") ||
            !expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->b = parse_block(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_CASE) && peek_at(p, 1)->kind == VELO_TOK_IDENT &&
        peek_at(p, 2)->kind == VELO_TOK_ASSIGN &&
        peek_at(p, 3)->kind == VELO_TOK_IDENT && peek_at(p, 3)->length == 4 &&
        memcmp(peek_at(p, 3)->lexeme, "recv", 4) == 0 &&
        peek_at(p, 4)->kind == VELO_TOK_LPAREN) {
        /* `case <name> = recv(<channel>):`, told apart from the future arm by
         * the word after `=`. The channel's type and the plain-name rule are
         * the checker's. */
        const velo_token_t *t = parser_advance(p); /* 'case' */
        velo_ast_node_t *n = new_node(p, VELO_AST_RECV_ARM, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        const velo_token_t *name = parser_advance(p);
        n->text = name->lexeme;
        n->text_len = name->length;
        parser_advance(p);    /* '=' */
        parser_advance(p);    /* 'recv' */
        parser_advance(p);    /* '(' */
        n->a = parse_expr(p); /* the channel */
        if (p->failed || !expect(p, VELO_TOK_RPAREN, "')' closing recv(...)") ||
            !expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->b = parse_block(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_CASE)) {
        const velo_token_t *t = parser_advance(p); /* 'case' */
        velo_ast_node_t *n = new_node(p, VELO_AST_CASE, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        const velo_token_t *name = cur(p);
        if (!expect(p, VELO_TOK_IDENT, "a case variable name") ||
            !expect(p, VELO_TOK_ASSIGN, "'=' in a select case") ||
            !expect(p, VELO_TOK_KW_AWAIT, "'await' in a select case")) {
            velo_ast_free(n);
            return NULL;
        }
        n->text = name->lexeme;
        n->text_len = name->length;
        n->a = parse_expr(p); /* the awaited future */
        if (!p->failed && at_fault_view(p)) {
            /* `case r = await h ! TaskFault:`: the view's type rides a TYPE
             * node, so a name walk reaches its decl (text is the binding). */
            parser_advance(p); /* '!' */
            const velo_token_t *ty = parser_advance(p);
            n->c = new_node(p, VELO_AST_TYPE, ty->line, ty->col);
            if (n->c == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->c->text = ty->lexeme;
            n->c->text_len = ty->length;
        }
        if (p->failed || !expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->b = parse_block(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_TIMEOUT)) {
        const velo_token_t *t = parser_advance(p); /* 'timeout' */
        velo_ast_node_t *n = new_node(p, VELO_AST_TIMEOUT, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->a = parse_expr(p); /* duration */
        if (p->failed || !expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->b = parse_block(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    fail(p, VELO_ERROR_LANG_UNEXPECTED,
         "expected 'case' or 'timeout' in a select");
    return NULL;
}

/* select_stmt := 'select' ':' NEWLINE INDENT arm+ DEDENT — a select over
 * futures: run the first arm whose future is ready; a `timeout` arm fires if
 * none resolve in time. */
velo_ast_node_t *
parse_select(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'select' */
    velo_ast_node_t *n = new_node(p, VELO_AST_SELECT, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    if (!expect(p, VELO_TOK_COLON, "':' after select") ||
        !expect(p, VELO_TOK_NEWLINE, "a newline before the select body") ||
        !expect(p, VELO_TOK_INDENT, "an indented select body")) {
        velo_ast_free(n);
        return NULL;
    }
    bool saw_timeout = false;
    bool saw_readable = false;
    bool saw_recv = false;
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        velo_ast_node_t *arm = parse_select_arm(p);
        adopt(p, &n->items, arm);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        if (arm->kind == VELO_AST_TIMEOUT) {
            if (saw_timeout) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "a select may have at most one timeout arm");
                velo_ast_free(n);
                return NULL;
            }
            saw_timeout = true;
        }
        if (arm->kind == VELO_AST_RECV_ARM) {
            /* DEC-PT-30 (a): ONE recv arm per select, and none beside a
             * readable arm: the park waits on one channel's wake future and
             * no fd (velo_future_await_receive). TODO(#2073): several
             * channels, a channel beside a socket. */
            if (saw_recv) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "a select may have at most one recv arm");
                velo_ast_free(n);
                return NULL;
            }
            saw_recv = true;
        }
        if (arm->kind == VELO_AST_READABLE) {
            /* DEC-461-2: ONE readable arm per select. The runtime parks a
             * task on at most one fd at a time (velo__io_wait_receive's
             * registry entry is per task), so a second handle would need a
             * multi-fd park — filed, not faked by polling. */
            if (saw_readable) {
                fail(p, VELO_ERROR_LANG_UNEXPECTED,
                     "a select may have at most one readable arm");
                velo_ast_free(n);
                return NULL;
            }
            saw_readable = true;
        }
    }
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the select")) {
        velo_ast_free(n);
        return NULL;
    }
    if (saw_recv && saw_readable) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "a select may not have both a recv arm and a readable arm");
        velo_ast_free(n);
        return NULL;
    }
    /* Count the CASE (and readable) arms, not the items: a `timeout` arm is
     * an item too, so `items.count == 0` let a TIMEOUT-ONLY select through
     * while this very message says it should not. That is not a cosmetic gap —
     * such a select has nothing to wait ON, so SELECT_WAIT parks the task on
     * its mailbox with no child that could ever wake it. In `main` that is a
     * hang; in a SPAWNED task (which may own a Domain) the
     * mailbox park drops the child's last reference and FREES it mid-run — a
     * use-after-free reached from ordinary source, measured under ASan.
     * Rejecting it here is the fix at the right altitude: no backend can then
     * be handed the shape at all. */
    size_t ncases = 0;
    for (size_t i = 0; i < n->items.count; i++) {
        if (n->items.items[i]->kind != VELO_AST_TIMEOUT) {
            ncases++;
        }
    }
    if (ncases == 0) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED, "a select needs at least one case");
        velo_ast_free(n);
        return NULL;
    }
    return n;
}
