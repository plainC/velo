/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_error_name.c
 * @brief `error` as a name after `.`, `task` and `def` (gitea #1452 L0): the
 *        parse, the two hints and the check. Cases in
 *        tests/lang_cases/error_name.velo; both backends run them in
 *        test_lang_codegen_error_name.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */

#include "test_velo_case.h" /* velo_case: load a case from tests/lang_cases */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Lex + parse the case @p name; the caller frees @p toks and @p prog. */
static velo_error_code_t
parse_case(const char *name, velo_token_list_t *toks, velo_ast_node_t **prog,
           velo_parse_diag_t *diag)
{
    char *src = velo_case("error_name", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    (void)velo_lexer_run(src, strlen(src), toks);
    free(src);
    return velo_parse(toks, prog, diag);
}

static bool
named(const velo_ast_node_t *n, const char *s)
{
    return n != NULL && n->text_len == strlen(s) &&
           memcmp(n->text, s, n->text_len) == 0;
}

/* A top-level declaration named @p name of kind @p kind, or NULL. */
static const velo_ast_node_t *
find_decl(const velo_ast_node_t *prog, velo_ast_kind_t kind, const char *name)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == kind && named(d, name)) {
            return d;
        }
    }
    return NULL;
}

/* `task error`, `def error` (struct and protocol), `x.error(...)`, and
 * `error struct` keeping its marker. */
void
test_error_names_parse(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, parse_case("names_parse", &toks, &prog, &diag),
        diag.error_msg);
    const velo_ast_node_t *bad = find_decl(prog, VELO_AST_STRUCT_DECL, "Bad");
    TEST_ASSERT_NOT_NULL(bad);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_KW_ERROR, bad->op);
    TEST_ASSERT_NOT_NULL(find_decl(prog, VELO_AST_TASK_DECL, "error"));
    const velo_ast_node_t *log = find_decl(prog, VELO_AST_STRUCT_DECL, "Log");
    TEST_ASSERT_NOT_NULL(log);
    TEST_ASSERT_NOT_NULL(log->b);
    TEST_ASSERT_TRUE(named(log->b->items.items[0], "error"));
    const velo_ast_node_t *main = find_decl(prog, VELO_AST_TASK_DECL, "main");
    TEST_ASSERT_NOT_NULL(main);
    /* return len(log.error("xy")): RETURN -> CALL len -> CALL -> ATTR */
    const velo_ast_node_t *ret = main->b->items.items[main->b->items.count - 1];
    const velo_ast_node_t *call = ret->a->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_ATTR, call->a->kind);
    TEST_ASSERT_TRUE(named(call->a, "error"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The keyword everywhere else: a bare call and a by-name import each name
 * the dotted form; a field named error is still the keyword. */
void
test_error_keyword_elsewhere(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"bare_call_rejected",
         "'error' is a keyword here: call a method named 'error' dotted, "
         "'log.error(...)', and a task named 'error' from an importing "
         "module, 'mod.error(...)'"},
        {"own_task_bare_call_rejected",
         "a task named 'error' from an importing module"},
        {"from_import_rejected",
         "'error' cannot be imported by name (a bare 'error' is a keyword); "
         "write 'import logging' and call 'logging.error(...)'"},
        {"field_named_error_rejected", "expected a field name"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_parse_diag_t diag = {0};
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, parse_case(rows[i].name, &toks, &prog, &diag),
            rows[i].name);
        TEST_ASSERT_NULL_MESSAGE(prog, rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, rows[i].want),
                                     diag.error_msg);
        velo_token_list_destroy(&toks);
    }
}

/* A method named error type-checks through self and a value. */
void
test_error_method_checks(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, parse_case("method_checks", &toks, &prog, &diag),
        diag.error_msg);
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                  velo_lang_typecheck(prog, &tdiag), tdiag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_error_names_parse);
    RUN_TEST(test_error_keyword_elsewhere);
    RUN_TEST(test_error_method_checks);
    return UNITY_END();
}
