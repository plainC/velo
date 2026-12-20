/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_assert.c
 * @brief The `assert` desugar's shape (velo/lang/ast_assert.h).
 */

#include "velo/lang/ast_assert.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"

/* Is @p n a `+` whose right operand is the STRING @p lexeme? */
static bool
assert_concat_of(const velo_ast_node_t *n, const char *lexeme)
{
    size_t len = strlen(lexeme);
    return n != NULL && n->kind == VELO_AST_BINARY && n->op == VELO_TOK_PLUS &&
           n->b != NULL && n->b->kind == VELO_AST_STRING &&
           n->b->text_len == len && memcmp(n->b->text, lexeme, len) == 0;
}

/* The fault call's one argument when @p iff is an `assert`'s desugar
 * (`if not cond: fault(text)`, the `not` flagged by the parser), else NULL.
 * The one guard both readers below share. */
static velo_ast_node_t *
assert_text(const velo_ast_node_t *iff)
{
    if (iff == NULL || iff->kind != VELO_AST_IF || iff->c != NULL ||
        iff->a == NULL || iff->a->kind != VELO_AST_UNARY ||
        iff->a->op != VELO_TOK_KW_NOT || !iff->a->flag || iff->a->a == NULL ||
        iff->b == NULL || iff->b->kind != VELO_AST_BLOCK ||
        iff->b->items.count != 1) {
        return NULL;
    }
    const velo_ast_node_t *stmt = iff->b->items.items[0];
    if (stmt->kind != VELO_AST_EXPR_STMT || stmt->a == NULL ||
        stmt->a->kind != VELO_AST_CALL || stmt->a->items.count != 1 ||
        !velo_ast_callee_is_pinned_builtin(stmt->a->a)) {
        return NULL;
    }
    return stmt->a->items.items[0];
}

/* The `... + LEFT + ra` half of a rich text @p whole (`... + RIGHT + rb`),
 * or NULL when @p whole has no operand renderings. */
static velo_ast_node_t *
rich_left_half(velo_ast_node_t *whole)
{
    if (whole == NULL || whole->kind != VELO_AST_BINARY ||
        whole->op != VELO_TOK_PLUS ||
        !assert_concat_of(whole->a, VELO_AST_ASSERT_RIGHT_LEXEME)) {
        return NULL;
    }
    velo_ast_node_t *with_ra = whole->a->a;
    if (with_ra == NULL || with_ra->kind != VELO_AST_BINARY ||
        with_ra->op != VELO_TOK_PLUS ||
        !assert_concat_of(with_ra->a, VELO_AST_ASSERT_LEFT_LEXEME)) {
        return NULL;
    }
    return with_ra;
}

bool
velo_ast_assert_slots(velo_ast_node_t *iff, velo_ast_node_t **cmp,
                      velo_ast_node_t ***left, velo_ast_node_t ***right)
{
    velo_ast_node_t *whole = assert_text(iff);
    velo_ast_node_t *with_ra = rich_left_half(whole);
    if (with_ra == NULL) {
        return false;
    }
    velo_ast_node_t *c = iff->a->a;
    if (c->kind == VELO_AST_UNARY && c->op == VELO_TOK_KW_NOT) {
        c = c->a; /* `not in` */
        if (c == NULL || c->kind != VELO_AST_BINARY ||
            c->op != VELO_TOK_KW_IN) {
            return false;
        }
    }
    if (c->kind != VELO_AST_BINARY) {
        return false;
    }
    *cmp = c;
    *left = &with_ra->b;
    *right = &whole->b;
    return true;
}

const velo_ast_node_t *
velo_ast_assert_head(const velo_ast_node_t *iff)
{
    velo_ast_node_t *whole = assert_text(iff);
    velo_ast_node_t *with_ra = rich_left_half(whole);
    return with_ra != NULL ? with_ra->a->a : whole;
}
