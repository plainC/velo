/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_assert.h
 * @brief The `assert` desugar's shape on the AST: where a failed
 * comparison's fault text renders each operand, read by the parser that
 * builds it, the checker that fills it and the query matcher. Implemented in
 * ast_assert.c.
 */

#ifndef VELO_LANG_AST_ASSERT_H
#define VELO_LANG_AST_ASSERT_H

#include <stdbool.h>

#include "velo/lang/ast.h" /* velo_ast_node_t */

/** The lexeme of the STRING a failed comparison's fault text puts before its
 *  left operand's rendering (`assert a == b`, parser_assert.c). */
#define VELO_AST_ASSERT_LEFT_LEXEME "\"\\n  left:  \""
/** The lexeme of the STRING before its right operand's rendering. */
#define VELO_AST_ASSERT_RIGHT_LEXEME "\"\\n  right: \""

/**
 * @brief The comparison and the two rendering slots of an `assert` whose
 * condition is one comparison.
 *
 * The parser desugars `assert a <op> b[, msg]` to `if not (a <op> b):
 * fault(head + LEFT + ra + RIGHT + rb)`, where `head` is the
 * `"AssertionError[: msg]"` text, LEFT and RIGHT are the STRINGs above, and
 * `ra` / `rb` render the operands: each starts as a STRING of the operand's
 * source text, and the checker replaces it with the value's text where it can
 * (typecheck_assert.c). `<op>` is `==`, `!=`, `<`, `<=`, `>`, `>=`, `in`,
 * `not in` or `is [not] None`.
 *
 * @param iff   An IF statement.
 * @param cmp   Set to the comparison (a BINARY) when the shape matches.
 * @param left  Set to the slot holding `ra`, to replace in place.
 * @param right Set to the slot holding `rb`.
 * @return False (outputs untouched) unless @p iff is that desugar.
 */
bool velo_ast_assert_slots(velo_ast_node_t *iff, velo_ast_node_t **cmp,
                           velo_ast_node_t ***left, velo_ast_node_t ***right);

/**
 * @brief The head of an `assert` desugar's fault text: `"AssertionError"` or
 * `"AssertionError: " + str(msg)`, without the operands' renderings.
 *
 * What the source wrote, for a tool that compares asserts by their source
 * (`velo --match`).
 *
 * @param iff An IF statement.
 * @return The head, or NULL unless @p iff is an `assert`'s desugar.
 */
const velo_ast_node_t *velo_ast_assert_head(const velo_ast_node_t *iff);

#endif /* VELO_LANG_AST_ASSERT_H */
