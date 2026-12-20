/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_internal.h
 * @brief Parser seam: the parser state and the helpers shared by the parser_*.c
 * files.
 *
 * parser_t (the token cursor, the sticky diagnostic and the desugar counters)
 * and the functions the parser's files call across each other: the cursor,
 * diagnostics, node and list helpers (parser.c), types and bracket keyword
 * arguments (parser_type.c), f-strings (parser_fstring.c), expressions and
 * comprehensions (parser_expr.c), statements (parser_stmt.c), patterns and
 * `match` (parser_pattern.c), `select` (parser_select.c) and declarations
 * (parser_decl.c).
 */

#ifndef VELO_LANG_PARSER_INTERNAL_H
#define VELO_LANG_PARSER_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/token.h"
#include "velo/types.h"

/* Parser state: a cursor over the lexed tokens plus the sticky diagnostic. */
typedef struct {
    const velo_token_t *toks;
    size_t count;
    size_t pos;
    bool failed;
    velo_parse_diag_t diag;
    /* velo_parse_recovering: a failed top-level declaration is dropped and
     * parsing resumes at the next one; @c first_diag keeps the first failure
     * (a later declaration's failure must not replace it). */
    bool recover;
    bool recovered;
    velo_parse_diag_t first_diag;
    /* `#` comments from the lexer, in source order, plus a monotonic cursor
     * that drains them onto the AST nodes they document. */
    const velo_comment_t *comments;
    size_t ncomments;
    size_t comment_pos;
    /* Owned sub-token-lists from f-string desugaring; transferred to the
     * PROGRAM node on success (velo_parse) so the desugared subtrees' source
     * outlives them, or freed on failure. */
    velo_token_list_t *aux;
    size_t naux;
    size_t aux_cap;
    /* True while parsing a GENERATOR task's body (`-> yields T`): `yield`
     * desugars to an append on the synthesized accumulator, a bare `return`
     * substitutes it, and a valued `return` is a parse error. Tasks don't
     * nest, and a lambda body is an expression (no statements), so one flag
     * suffices — saved/restored around each fn tail defensively. */
    bool in_generator;
    /* Statement-block nesting depth (parse_block increments): 1 = a task /
     * method body's top level. The defer placement rule reads it — a parser
     * rule, like the docstring one, so it is total on every path. */
    int block_depth;
    /* The ONE nesting counter (VELO_LANG_MAX_NESTING): every
     * recursive descent into a nested expression, `not` operand, type or
     * block goes through nest_enter / nest_leave. */
    int nest_depth;
    /* The deepest nest_depth reached since the innermost enclosing postfix
     * run reset it: how a run of postfix trailers learns how deep its
     * arguments went. A flat operator chain does not publish
     * here -- it is walked in a loop, not counted. */
    int nest_peak;
    bool in_defer; /* parsing a defer/errdefer body: a yield in it
 is a parse error (total on every path);
                      a defer in it is the checker's rule */
    /* The PROGRAM node under construction (set at parse_program entry):
     * desugars that mint a lexeme existing in no source file own it here
     * (velo_ast_own_text), the @typename convention. */
    velo_ast_node_t *program;
    /* Per-site counter for minted destructuring temps (`unpack___I___<n>`)
     * — a STATIC name (the VELO_GEN_IT precedent) is not enough: two
     * unpacks at different tuple shapes would re-type one shared local,
     * and a nested use would trip the loop-var write rule. */
    unsigned unpack_seq;
    /* Per-parse counter for renamed comprehension binders (`x___C___<n>`,
     * comp_scope_binder). An f-string sub-parse shares it (and
     * the PROGRAM that owns the minted lexemes) so a hole's comprehension
     * never repeats an enclosing one's name. */
    unsigned comp_seq;
    /* An f-string sub-parse only: the byte offsets, within
     * @c pin_src (the sub-lex's owned source), of the `str`/`format` tokens
     * the desugar itself wrote. An IDENT made from one of those tokens is
     * pinned to the builtin (velo_ast_pin_builtin_callee); a same-named
     * token the user wrote inside a hole is not. */
    const char *pin_src;
    const size_t *pin_offs;
    size_t pin_n;
    /* Walrus bindings (`(n := e)`) parsed in the statement being read, in
     * evaluation order. The walrus itself leaves an IDENT `n` in the
     * expression; parse_stmt hoists the bindings before the statement (or
     * before the `while` body's condition). Each statement owns the entries
     * from its own base on. Owned until hoisted; freed by velo_parse. */
    struct walrus_item {
        const char *name;
        uint32_t name_len;
        uint32_t line;
        uint32_t col;
        velo_ast_node_t *value;
    } *wl;
    size_t wl_count;
    size_t wl_cap;
    /* Something that can run code or fault (a call, an index, an attribute
     * read, a division ...) was parsed earlier in this statement. A walrus
     * after it would be hoisted AHEAD of it, so it is refused. */
    bool eff_seen;
    /* The names read (IDENT primaries) so far in this statement: a walrus may
     * not bind a name the statement already read, since the binding would be
     * hoisted ahead of that read. */
    struct walrus_read {
        const char *name;
        uint32_t len;
    } *reads;
    size_t nreads;
    size_t reads_cap;
} parser_t;

/* The `#` comments taken for a statement about to be parsed. */
typedef struct {
    const char *lead;
    uint32_t lead_len;
    const char *trail;
    uint32_t trail_len;
} comment_attach_t;

/* Defined in parser.c. */
velo_token_list_t *aux_take(parser_t *p, velo_token_list_t *toks);
const velo_token_t *cur(const parser_t *p);
const velo_token_t *peek2(const parser_t *p);
const velo_token_t *peek_at(const parser_t *p, size_t k);
bool check(const parser_t *p, velo_token_kind_t kind);
/* At `! TaskFault`, the fault view that follows an `await`'s operand? */
bool at_fault_view(const parser_t *p);
const velo_token_t *parser_advance(parser_t *p);
bool parser_accept(parser_t *p, velo_token_kind_t kind);
velo_ast_node_t *fail(parser_t *p, velo_error_code_t code, const char *fmt,
                      ...);
velo_ast_node_t *fail_at(parser_t *p, velo_error_code_t code, uint32_t line,
                         uint32_t col, const char *fmt, ...);
bool nest_enter_hint(parser_t *p, const char *hint);
bool nest_enter(parser_t *p);
void nest_leave(parser_t *p);
/* Walrus support (parser_expr.c / parser_stmt.c). */
bool walrus_ahead(const parser_t *p);
velo_ast_node_t *parse_walrus(parser_t *p);
velo_ast_node_t *parse_expr_or_walrus(parser_t *p);
bool walrus_refuse_since(parser_t *p, size_t base, const char *where);
void walrus_note_read(parser_t *p, const velo_token_t *t);
void walrus_free(parser_t *p);
bool docstring_ok(parser_t *p, const char *lexeme, uint32_t len, uint32_t line,
                  uint32_t col);
bool expect(parser_t *p, velo_token_kind_t kind, const char *what);
const velo_token_t *expect_name(parser_t *p, const char *what);
velo_ast_node_t *new_node(parser_t *p, velo_ast_kind_t kind, uint32_t line,
                          uint32_t col);
bool list_append(velo_ast_list_t *list, velo_ast_node_t *child);
void adopt(parser_t *p, velo_ast_list_t *list, velo_ast_node_t *child);
comment_attach_t take_comments(parser_t *p, uint32_t line);
void apply_comments(velo_ast_node_t *node, comment_attach_t c);

/* Defined in parser_type.c. */
bool at_bracket_kwarg(parser_t *p, size_t argi);
velo_ast_node_t *parse_bracket_kwarg(parser_t *p);
velo_ast_node_t *parse_type(parser_t *p);
velo_ast_node_t *parse_value_type(parser_t *p);
bool at_shared_qualifier(const parser_t *p);

/* Defined in parser_fstring.c. */
velo_ast_node_t *parse_fstring(parser_t *p);

/* Defined in parser_expr.c. */
velo_ast_node_t *parse_unary(parser_t *p);
velo_ast_node_t *parse_expr(parser_t *p);
/* Defined in parser_assert.c: `assert cond[, msg]` NEWLINE, desugared, the
 * cursor on the `assert`. */
velo_ast_node_t *parse_assert(parser_t *p);

/* Defined in parser_stmt.c. */
bool is_quote_ident(const velo_token_t *tok);
velo_ast_node_t *parse_meta_quote_expr(parser_t *p);
bool check_ident_kw(const parser_t *p, const char *kw);
velo_ast_node_t *parse_spawn_expr(parser_t *p);
velo_ast_node_t *parse_block(parser_t *p);

/* Defined in parser_pattern.c. */
velo_ast_node_t *parse_match(parser_t *p);

/* Defined in parser_select.c. */
velo_ast_node_t *parse_select(parser_t *p);

/* Defined in parser_decl.c. */
velo_ast_node_t *parse_call_arg(parser_t *p);
velo_ast_node_t *parse_meta_call(parser_t *p);
velo_ast_node_t *parse_method(parser_t *p);
velo_ast_node_t *parse_program(parser_t *p);

#endif /* VELO_LANG_PARSER_INTERNAL_H */
