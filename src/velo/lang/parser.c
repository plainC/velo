/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser.c
 * @brief domain.velo recursive-descent parser (see parser.h).
 *
 * A hand-written recursive descent over the token array. Each parse function
 * attaches children to its node as soon as they are built, so a single
 * velo_ast_free on the partial node cascades on failure (no leaked subtrees).
 * Errors are sticky: the first failure is recorded and every outer level just
 * unwinds. The cursor, diagnostics, node and list helpers and the public entry
 * live here; the grammar is split over parser_type.c, parser_fstring.c,
 * parser_expr.c, parser_stmt.c, parser_pattern.c, parser_select.c and
 * parser_decl.c (seam: parser_internal.h).
 */

#include "velo/lang/parser.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_lower_time_sleep */
#include "velo/lang/checkstats.h"
#include "velo/lang/front_stack.h"
#include "velo/lang/lexer.h" /* velo_lexer_run / velo_token_list_destroy */
#include "velo/lang/parser_internal.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_TASK_FAULT */

/* Take ownership of @p toks into @p p's aux list (by value; its heap source is
 * unmoved by a later realloc). Returns the stored slot, or NULL on OOM (@p toks
 * is destroyed). */
velo_token_list_t *
aux_take(parser_t *p, velo_token_list_t *toks)
{
    if (p->naux == p->aux_cap) {
        size_t newcap = p->aux_cap == 0 ? 4 : p->aux_cap * 2;
        velo_token_list_t *grown =
            realloc(p->aux, newcap * sizeof(velo_token_list_t));
        if (grown == NULL) {
            velo_token_list_destroy(toks);
            return NULL;
        }
        p->aux = grown;
        p->aux_cap = newcap;
    }
    p->aux[p->naux] = *toks; /* move the value; source pointer stays valid */
    return &p->aux[p->naux++];
}

static void
aux_free(parser_t *p)
{
    for (size_t i = 0; i < p->naux; i++) {
        velo_token_list_destroy(&p->aux[i]);
    }
    free(p->aux);
    p->aux = NULL;
    p->naux = 0;
    p->aux_cap = 0;
}

/* ---- token cursor ---- */

/* Current token (clamped to the last, which is always EOF). */
const velo_token_t *
cur(const parser_t *p)
{
    size_t i = p->pos < p->count ? p->pos : p->count - 1;
    return &p->toks[i];
}

const velo_token_t *
peek2(const parser_t *p)
{
    size_t i = p->pos + 1 < p->count ? p->pos + 1 : p->count - 1;
    return &p->toks[i];
}

/* The token @p k positions ahead (0 = current), clamped to the final token so a
 * lookahead never runs off the end. peek2 is peek_at(p, 1). */
const velo_token_t *
peek_at(const parser_t *p, size_t k)
{
    size_t i = p->pos + k < p->count ? p->pos + k : p->count - 1;
    return &p->toks[i];
}

bool
at_fault_view(const parser_t *p)
{
    const velo_token_t *t = peek2(p);
    return cur(p)->kind == VELO_TOK_BANG && t->kind == VELO_TOK_IDENT &&
           t->length == sizeof VELO_PRELUDE_TASK_FAULT - 1 &&
           memcmp(t->lexeme, VELO_PRELUDE_TASK_FAULT, t->length) == 0;
}

bool
check(const parser_t *p, velo_token_kind_t kind)
{
    return cur(p)->kind == kind;
}

const velo_token_t *
parser_advance(parser_t *p)
{
    const velo_token_t *t = cur(p);
    if (p->pos < p->count - 1) {
        p->pos++;
    }
    return t;
}

bool
parser_accept(parser_t *p, velo_token_kind_t kind)
{
    if (check(p, kind)) {
        parser_advance(p);
        return true;
    }
    return false;
}

static void
failv(parser_t *p, velo_error_code_t code, uint32_t line, uint32_t col,
      const char *fmt, va_list ap)
{
    if (p->failed) {
        return;
    }
    p->failed = true;
    p->diag.error = code;
    p->diag.error_line = line;
    p->diag.error_col = col;
    // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
    vsnprintf(p->diag.error_msg, sizeof(p->diag.error_msg), fmt, ap);
}

/* Record the first error (sticky), at the token the parser is looking at.
 * Always returns NULL for convenient bail. */
velo_ast_node_t *
fail(parser_t *p, velo_error_code_t code, const char *fmt, ...)
{
    const velo_token_t *t = cur(p);
    va_list ap;
    va_start(ap, fmt);
    failv(p, code, t->line, t->col, fmt, ap);
    va_end(ap);
    return NULL;
}

/* Record the first error at a GIVEN position — for a fault the parser only
 * notices once it is past the token that caused it (a docstring is checked
 * after the whole body has been parsed, so `cur` is long gone). */
velo_ast_node_t *
fail_at(parser_t *p, velo_error_code_t code, uint32_t line, uint32_t col,
        const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    failv(p, code, line, col, fmt, ap);
    va_end(ap);
    return NULL;
}

/* Enter one nesting level: false (and the sticky error) past
 * VELO_LANG_MAX_NESTING. The caller returns NULL without calling nest_leave
 * on a false; on a true it MUST call nest_leave on every exit. */
bool
nest_enter_hint(parser_t *p, const char *hint)
{
    if (p->nest_depth >= VELO_LANG_MAX_NESTING) {
        /* parse_fstring keys on this message's prefix. */
        fail(p, VELO_ERROR_LANG_SYNTAX,
             "nesting too deep: more than %d levels (the limit on nested "
             "expressions, types and blocks%s)",
             VELO_LANG_MAX_NESTING, hint);
        return false;
    }
    p->nest_depth++;
    if (p->nest_depth > p->nest_peak) {
        p->nest_peak = p->nest_depth;
    }
    return true;
}

bool
nest_enter(parser_t *p)
{
    return nest_enter_hint(p, "");
}

void
nest_leave(parser_t *p)
{
    p->nest_depth--;
}

/* Every docstring — whatever declaration carries it: a module's, a task's, a
 * method's, a struct's, an enum's, a protocol's, a `type`'s, a `const`'s —
 * must be a
 * TRIPLE-QUOTED string. One form, everywhere: a docstring is prose about a
 * declaration, it grows, and `"""…"""` is the form that lets it grow without
 * the author having to rewrite it into escapes. A plain `"…"` is rejected here
 * rather than quietly accepted, so the rule is learned once.
 *
 * @p lexeme / @p len are the literal as written (quotes included). */
bool
docstring_ok(parser_t *p, const char *lexeme, uint32_t len, uint32_t line,
             uint32_t col)
{
    if (len >= 6 && lexeme[0] == '"' && lexeme[1] == '"' && lexeme[2] == '"') {
        return true;
    }
    /* An f-string reaches here too, and its problem is not the quoting: a
     * docstring is metadata, lifted out of the body and never evaluated, so
     * there is nothing for it to interpolate. Say that, rather than talk about
     * quotes. */
    if (len > 0 && lexeme[0] == 'f') {
        fail_at(
            p, VELO_ERROR_LANG_SYNTAX, line, col,
            "a docstring cannot be an f-string: it is never evaluated, so "
            "there is nothing to interpolate; use a \"\"\"...\"\"\" string");
        return false;
    }
    fail_at(p, VELO_ERROR_LANG_SYNTAX, line, col,
            "a docstring must be a triple-quoted \"\"\"...\"\"\" string, which "
            "may span lines; a plain \"...\" string is not one");
    return false;
}

/* Consume @p kind or fail with "expected @p what". Returns true on success. */
bool
expect(parser_t *p, velo_token_kind_t kind, const char *what)
{
    if (check(p, kind)) {
        parser_advance(p);
        return true;
    }
    fail(p, VELO_ERROR_LANG_UNEXPECTED, "expected %s but got %s", what,
         velo_token_kind_name(cur(p)->kind));
    return false;
}

/* Consume a NAME after `.`, `task` or `def`: an identifier, or the keyword
 * `error`, which is a name in these three positions only (`log.error(...)`,
 * `task error(...)`); everywhere else it marks an `error struct`. Returns the
 * name token, or NULL after failing with "expected @p what". */
const velo_token_t *
expect_name(parser_t *p, const char *what)
{
    const velo_token_t *t = cur(p);
    if (t->kind == VELO_TOK_IDENT || t->kind == VELO_TOK_KW_ERROR) {
        return parser_advance(p);
    }
    fail(p, VELO_ERROR_LANG_UNEXPECTED, "expected %s but got %s", what,
         velo_token_kind_name(t->kind));
    return NULL;
}

/* ---- node construction ---- */

velo_ast_node_t *
new_node(parser_t *p, velo_ast_kind_t kind, uint32_t line, uint32_t col)
{
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n == NULL) {
        fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return NULL;
    }
    n->kind = kind;
    n->line = line;
    n->col = col;
    n->aux = -1; /* unresolved until the type checker annotates it */
    switch (kind) {
    case VELO_AST_CALL:
    case VELO_AST_AWAIT:
    case VELO_AST_SPAWN:
    case VELO_AST_INDEX:
    case VELO_AST_SLICE:
    case VELO_AST_ATTR:
    case VELO_AST_TRYPROP:
        p->eff_seen = true; /* see parser_t.eff_seen */
        break;
    default:
        break;
    }
    return n;
}

/* Append @p child to @p list, growing x2. false on OOM. */
bool
list_append(velo_ast_list_t *list, velo_ast_node_t *child)
{
    if (list->count == list->cap) {
        size_t newcap = list->cap == 0 ? 4 : list->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions of the
         * realloc explicitly (clang-tidy flags multilevel void*<->T**) and size
         * by the element type rather than sizeof(*p) on a pointer. */
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, newcap * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = newcap;
    }
    list->items[list->count++] = child;
    return true;
}

/* Append, freeing @p child and flagging OOM if the list cannot grow. */
void
adopt(parser_t *p, velo_ast_list_t *list, velo_ast_node_t *child)
{
    if (child == NULL) {
        return; /* a child parse already failed */
    }
    if (!list_append(list, child)) {
        velo_ast_free(child);
        fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
}

/* Take the pending comments for a statement starting at @p line, advancing
 * p->comment_pos. Must run BEFORE parsing the statement: a compound statement
 * (or a task) consumes its body's comments as it parses, which would otherwise
 * swallow this statement's own lead comment. The contiguous own-line run ending
 * just above @p line becomes @c lead (a blank line — a line-number gap — or a
 * trailing comment ends the run); an inline comment on @p line becomes @c
 * trail. Unattached leaders (across a gap) are dropped. */
comment_attach_t
take_comments(parser_t *p, uint32_t line)
{
    comment_attach_t c = {0};
    size_t above_end = p->comment_pos;
    while (above_end < p->ncomments && p->comments[above_end].line < line) {
        above_end++;
    }
    if (above_end > p->comment_pos && !p->comments[above_end - 1].trailing &&
        p->comments[above_end - 1].line == line - 1) {
        size_t run = above_end - 1;
        while (run > p->comment_pos && !p->comments[run - 1].trailing &&
               p->comments[run - 1].line == p->comments[run].line - 1) {
            run--;
        }
        const velo_comment_t *last = &p->comments[above_end - 1];
        c.lead = p->comments[run].text;
        c.lead_len =
            (uint32_t)((last->text + last->len) - p->comments[run].text);
    }
    p->comment_pos = above_end; /* drop any comments not taken as lead */
    if (p->comment_pos < p->ncomments && p->comments[p->comment_pos].trailing &&
        p->comments[p->comment_pos].line == line) {
        c.trail = p->comments[p->comment_pos].text;
        c.trail_len = p->comments[p->comment_pos].len;
        p->comment_pos++;
    }
    return c;
}

/* Assign taken comments onto @p node once it has been parsed. NULL-safe. */
void
apply_comments(velo_ast_node_t *node, comment_attach_t c)
{
    if (node == NULL) {
        return;
    }
    node->lead_comment = c.lead;
    node->lead_comment_len = c.lead_len;
    node->trail_comment = c.trail;
    node->trail_comment_len = c.trail_len;
}

static velo_error_code_t parse_untimed(const velo_token_list_t *tokens,
                                       velo_ast_node_t **out_program,
                                       velo_parse_diag_t *diag, bool recover);

typedef struct {
    const velo_token_list_t *tokens;
    velo_ast_node_t **out_program;
    velo_parse_diag_t *diag;
    bool recover;
    velo_error_code_t rc;
} parse_call_t;

/* Timed under VELO_CHECK_STATS (checkstats.h). */
static void
parse_call(void *arg)
{
    parse_call_t *c = arg;
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_PARSE);
    c->rc = parse_untimed(c->tokens, c->out_program, c->diag, c->recover);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_PARSE);
}

velo_error_code_t
velo_parse(const velo_token_list_t *tokens, velo_ast_node_t **out_program,
           velo_parse_diag_t *diag)
{
    parse_call_t c = {tokens, out_program, diag, false, VELO_SUCCESS};
    velo_lang_front_stack_call(parse_call, &c);
    return c.rc;
}

velo_error_code_t
velo_parse_recovering(const velo_token_list_t *tokens,
                      velo_ast_node_t **out_program, velo_parse_diag_t *diag)
{
    parse_call_t c = {tokens, out_program, diag, true, VELO_SUCCESS};
    velo_lang_front_stack_call(parse_call, &c);
    return c.rc;
}

static velo_error_code_t
parse_untimed(const velo_token_list_t *tokens, velo_ast_node_t **out_program,
              velo_parse_diag_t *diag, bool recover)
{
    if (tokens == NULL || out_program == NULL || tokens->count == 0) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_program = NULL;

    /* A lexing error already poisoned the stream; surface it. */
    if (tokens->error != VELO_SUCCESS) {
        if (diag != NULL) {
            diag->error = tokens->error;
            diag->error_line = tokens->error_line;
            diag->error_col = tokens->error_col;
            snprintf(diag->error_msg, sizeof(diag->error_msg), "%s",
                     tokens->error_msg);
        }
        return tokens->error;
    }

    parser_t p = {.toks = tokens->tokens,
                  .count = tokens->count,
                  .pos = 0,
                  .comments = tokens->comments,
                  .ncomments = tokens->comment_count,
                  .comment_pos = 0,
                  .recover = recover};
    velo_ast_node_t *program = parse_program(&p);
    if (!p.failed && p.wl_count > 0 && program != NULL) {
        /* A walrus outside a statement (a default value, a field ...). */
        velo_ast_free(program);
        program = NULL;
        fail_at(&p, VELO_ERROR_LANG_SYNTAX, p.wl[0].line, p.wl[0].col,
                "a walrus `:=` can only bind inside a statement");
    }
    walrus_free(&p);
    if (program != NULL && !p.failed) {
        velo_ast_lower_time_sleep(&program, program, -1);
    }
    if (p.recovered && program != NULL) {
        if (diag != NULL) {
            *diag = p.first_diag;
        }
        program->aux_tokens = p.aux;
        program->naux_tokens = p.naux;
        *out_program = program;
        return p.first_diag.error;
    }
    if (p.failed || program == NULL) {
        if (diag != NULL) {
            *diag = p.diag;
        }
        velo_ast_free(program); /* NULL on failure, but be defensive */
        aux_free(&p);           /* subtrees are gone; drop their sources */
        return p.diag.error;
    }
    /* Transfer ownership of the f-string desugar sub-token-lists to the PROGRAM
     * node, whose subtrees borrow their source; freed by velo_ast_free. */
    program->aux_tokens = p.aux;
    program->naux_tokens = p.naux;
    *out_program = program;
    return VELO_SUCCESS;
}
