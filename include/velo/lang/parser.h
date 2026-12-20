/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser.h
 * @brief domain.velo recursive-descent parser: token stream -> AST.
 *
 * Phase 1 grammar (docs/lang/README.md): a program of `task` and `struct`
 * declarations; typed params and return types; typed `let`, assignment,
 * `return`, `for … in`; arithmetic/comparison expressions with precedence;
 * calls, attribute and index access; int/float/string/f-string/duration/bool/
 * None literals. Type annotations are parsed, not yet checked. Concurrency
 * surface (`spawn`/`with`/`select`/`while`/`if`/`def`/`protocol`) is reserved
 * but not yet parsed.
 */
#ifndef VELO_LANG_PARSER_H
#define VELO_LANG_PARSER_H

#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/types.h" /* velo_error_code_t */

/** Size of the parser diagnostic message buffer. */
#define VELO_PARSER_ERROR_MAX 160

/**
 * The deepest a program may NEST: expressions (a bracket, a
 * paren, a call argument, a unary operator, a right-associative `**` or
 * conditional arm), type annotations and statement blocks share ONE counter,
 * and the parser rejects level @c VELO_LANG_MAX_NESTING + 1 with a syntax
 * error. The front end and both backends walk the tree recursively, so this
 * is what stands between a generated 10,000-deep literal and a C stack
 * overflow; past the limit the checker and the backends never see the tree.
 * A flat left-associative chain (`a + b + ...`) builds a tree as deep as it
 * is long but is NOT nesting: it has its own, much larger limit,
 * @ref VELO_LANG_MAX_CHAIN.
 * An f-string's desugared concat is still grouped 32 holes a
 * group, harmlessly.
 * Measured (Debug, 8 MB stack): a nested `-`/`not`/`**` overflowed at
 * ~2,000 levels, a nested list at ~4,500; under ASan a `-`/`not`/`**` chain
 * overflowed below 1,000 and an operator chain at ~700 -- hence 256, a margin
 * of ~2.7x under ASan and more on every other build.
 * A run of postfix trailers (`x.a.a...`, `f()()...`, `x[0][0]...`) and each
 * `elif` of a ladder (its else-arms nest) count one level apiece on the same
 * budget, so a generated tens-of-thousands run is a diagnostic,
 * never a stack overflow. The up to 15 comparison / `in` nodes over an operand
 * are part of the flat-chain rule above (counted by @ref VELO_LANG_MAX_CHAIN,
 * walked in a loop), not of this budget.
 * Stated in docs/lang/README.md.
 */
#define VELO_LANG_MAX_NESTING 256

/**
 * @def VELO_LANG_MAX_CHAIN
 * @brief The most operators in one flat chain (`a + b + c + ...`).
 *
 * A flat left-associative chain builds a left spine as deep as it is long.
 * The front end -- the parser's free, the checker (check_binary_spine), the
 * VM compiler (compile_expr_chain), the AST clone and the generic walkers of
 * the shared plans and passes -- follows that spine in a loop, so the bound
 * is memory (a node and an operand each: ~1.7 KB of heap a term in a Debug
 * build, ~3.5 KB under ASan), not the C stack. It counts spine nodes across
 * precedence levels and is independent of @ref VELO_LANG_MAX_NESTING. Past it
 * the parser refuses (`expression too deep: an operator chain ...`) before any
 * walk sees the tree.
 *
 * The native backend loops the spine too, and lowers a long chain to flat C
 * (one temp a spine node), so the C compiler meets no nesting either; only
 * a tree deeper than @ref VELO_AST_RECURSIVE_DEPTH_MAX levels apart from its
 * long chains' spines is DECLINED up front (`--emit-c` says it cannot
 * natively compile the program). Postfix trailers and `elif` ladders are NOT
 * chains in this sense: they count against @ref VELO_LANG_MAX_NESTING.
 */
#define VELO_LANG_MAX_CHAIN 100000

/**
 * @struct velo_parse_diag_t
 * @brief Where a parse failed. Populated only on a non-success return.
 */
typedef struct velo_parse_diag {
    velo_error_code_t error; /**< VELO_SUCCESS, or the failure code. */
    uint32_t error_line;     /**< 1-based line of the offending token. */
    uint32_t error_col;      /**< 1-based column of the offending token. */
    char error_msg[VELO_PARSER_ERROR_MAX]; /**< Human-readable detail. */
} velo_parse_diag_t;

/**
 * @brief Parses @p tokens into an AST program node.
 *
 * @p tokens must come from @ref velo_lexer_run and stay alive for the lifetime
 * of the returned AST (node text slices borrow its source copy). On success
 * @p *out_program receives a @ref VELO_AST_PROGRAM node (free it with
 * @ref velo_ast_free) and the call returns @ref VELO_SUCCESS. On failure
 * @p *out_program is set to NULL, @p diag (if non-NULL) describes the error,
 * and a @ref VELO_ERROR_LANG_UNEXPECTED / @ref VELO_ERROR_LANG_SYNTAX /
 * @ref VELO_ERROR_OUT_OF_MEMORY code is returned. If @p tokens already carries
 * a lexing error, that error is reported. @ref VELO_ERROR_INVALID_ARGUMENT if
 * @p tokens or @p out_program is NULL.
 *
 * @param tokens      Lexed token stream (must end with EOF).
 * @param out_program Receives the program node, or NULL on failure.
 * @param diag        Optional; receives error detail on failure (may be NULL).
 */
velo_error_code_t velo_parse(const velo_token_list_t *tokens,
                             velo_ast_node_t **out_program,
                             velo_parse_diag_t *diag);

/**
 * @brief Does @p t open a top-level declaration: a declaration keyword or an
 *        attribute, at column 1? @ref velo_parse_recovering resumes on one.
 */
bool velo_token_opens_decl(const velo_token_t *t);

/**
 * @brief @ref velo_parse that keeps what parses of a broken module.
 *
 * A top-level declaration that fails is dropped and parsing resumes at the
 * next line opening a declaration at column 1, so @p *out_program holds every
 * declaration that parsed. For the read-only queries only (`--outline`): the
 * tree is never checked or compiled.
 *
 * @return VELO_SUCCESS for a clean parse; on a recovered failure, the FIRST
 *         failure's code with @p diag describing it and @p *out_program still
 *         set (free it with @ref velo_ast_free). NULL @p *out_program: a
 *         lexing error, out of memory, or an invalid argument.
 */
velo_error_code_t velo_parse_recovering(const velo_token_list_t *tokens,
                                        velo_ast_node_t **out_program,
                                        velo_parse_diag_t *diag);

#endif /* VELO_LANG_PARSER_H */
