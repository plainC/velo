/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_input.c
 * @brief Checker: `input(prompt="")`, one line of standard input.
 *
 * The call is rewritten to a task minted in the language (the minted source
 * below), so neither backend learns that `input` exists: the line read is the
 * `for line in f` head, which parks the task on the fd and, unlike `readline`,
 * tells the end of the stream from a blank line. The end of the stream is the
 * ambient `EOFError`.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_internal.h"

/* The helper's source. `input_line` is renamed to the minted name once parsed:
 * that name holds the reserved joint, so no source can spell it. */
static const char k_input_src[] =
    "\"\"\"The task behind input().\"\"\"\n"
    "task input_line(prompt: str) -> str ! EOFError:\n"
    "    \"\"\"One line of the task's standard input.\"\"\"\n"
    "    print(prompt, end=\"\", flush=True)\n"
    "    f = stdin()\n"
    "    for line in f:\n"
    "        return line\n"
    "    fail EOFError(\"EOF when reading a line\", 1800)\n";

/* The helper's lexeme, owned by the program. NULL on OOM. */
const char *
input_helper_lex(tc_t *tc)
{
    char buf[64];
    int n = velo_mangle_derived_task(buf, sizeof buf, "input", 5, 0, "line");
    if (n <= 0 || n >= (int)sizeof buf) {
        return NULL;
    }
    return velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n);
}

typedef struct {
    tc_t *tc;
    uint16_t mod;
    bool oom;
} input_own_t;

/* Make a parsed node independent of the token list it was lexed from. */
static velo_ast_visit_t
input_own_visit(const velo_ast_node_t *cn, void *ctx)
{
    input_own_t *c = ctx;
    velo_ast_node_t *n = (velo_ast_node_t *)cn;
    n->mod_id = c->mod;
    /* The helper's `print` and `stdin` are the builtins, whatever the module
     * the call is checked in declares. */
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT &&
        (name_eq(n->a, "print") || name_eq(n->a, "stdin"))) {
        velo_ast_pin_builtin_callee(n->a);
    }
    if (n->text != NULL && n->text_len == 0) {
        n->text = "";
    }
    if (n->text != NULL && n->text_len > 0) {
        n->text = velo_ast_own_text((velo_ast_node_t *)c->tc->program, n->text,
                                    n->text_len);
        c->oom = c->oom || n->text == NULL;
    }
    if (n->doc != NULL && n->doc_len > 0) {
        n->doc = velo_ast_own_text((velo_ast_node_t *)c->tc->program, n->doc,
                                   n->doc_len);
        c->oom = c->oom || n->doc == NULL;
    }
    return c->oom ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Mint the input helper once per program, for the first `input(` call @p at.
 * Scope-blind: a call that turns out to name a local or another module's
 * `input` leaves a helper nobody calls, which costs only dead code. */
static velo_error_code_t
mint_input_helper(tc_t *tc, const velo_ast_node_t *at)
{
    const char *minted = input_helper_lex(tc);
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (sig_lookup_any(tc, minted, (uint32_t)strlen(minted)) != NULL) {
        return VELO_SUCCESS; /* a previous check's injection */
    }
    if (ambient_error_decl(tc, at, "EOFError", "text") == NULL) {
        return VELO_ERROR_LANG_TYPE; /* diag set */
    }
    velo_token_list_t toks;
    if (velo_lexer_run(k_input_src, sizeof k_input_src - 1, &toks) !=
        VELO_SUCCESS) {
        velo_token_list_destroy(&toks);
        tc_fail(tc, VELO_ERROR_LANG_SYNTAX, at, "input(): helper did not lex");
        return VELO_ERROR_LANG_SYNTAX;
    }
    velo_ast_node_t *parsed = NULL;
    velo_error_code_t rc = velo_parse(&toks, &parsed, NULL);
    velo_ast_node_t *task = NULL;
    if (rc == VELO_SUCCESS && parsed != NULL && parsed->items.count == 1 &&
        parsed->items.items[0]->kind == VELO_AST_TASK_DECL) {
        task = parsed->items.items[0];
        parsed->items.count = 0; /* the task leaves with us */
    }
    if (task == NULL) {
        velo_ast_free(parsed);
        velo_token_list_destroy(&toks);
        tc_fail(tc, VELO_ERROR_LANG_SYNTAX, at,
                "input(): helper did not parse");
        return VELO_ERROR_LANG_SYNTAX;
    }
    input_own_t oc = {.tc = tc, .mod = at->mod_id, .oom = false};
    (void)velo_ast_visit(task, input_own_visit, &oc);
    velo_ast_free(parsed); /* after the visit: its pool may own lexemes */
    velo_token_list_destroy(&toks);
    if (oc.oom) {
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_ast_stamp_position(task, at->line, at->col);
    task->text = minted;
    task->text_len = (uint32_t)strlen(minted);
    task->derived = true;
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (!program_append(tc, prog, task)) {
        velo_ast_free(task);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (velo_ast_own(prog, task)) {
        task->prog_owned = true;
    }
    if (build_task_sig(tc, task) < 0) {
        return VELO_ERROR_LANG_TYPE; /* diag already set */
    }
    return VELO_SUCCESS;
}

static velo_ast_visit_t
mint_input_visit(const velo_ast_node_t *node, void *ctx)
{
    tc_t *tc = ctx;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT && name_eq(node->a, "input")) {
        (void)mint_input_helper(tc, node);
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
mint_input_walk(tc_t *tc, const velo_ast_node_t *decl)
{
    (void)velo_ast_visit(decl, mint_input_visit, tc);
}

/* Has the helper been minted (no user task `input`, a call was seen)? */
bool
input_helper_minted(tc_t *tc)
{
    const char *lex = input_helper_lex(tc);
    return lex != NULL &&
           sig_lookup_any(tc, lex, (uint32_t)strlen(lex)) != NULL;
}
