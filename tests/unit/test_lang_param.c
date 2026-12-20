/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_param.c
 * @brief `@param` and the `--param` values (gitea #4,
 *        tests/lang_cases/param.velo).
 *
 * The fold rewrites a `@param` into ONE literal of the const's declared type
 * before the type check. These pins RUN the program (the claim is about the
 * value it carries), read the folded node (the claim is that it is a plain
 * literal), and refuse every value that is not exactly one literal of the
 * declared type: the injection rule.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/param.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h"

#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* A parsed case and the token list its lexemes borrow. */
typedef struct {
    velo_token_list_t toks;
    velo_ast_node_t *prog;
} parsed_t;

static void
parse_case(const char *name, parsed_t *p)
{
    char *src = velo_case("param", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    p->prog = NULL;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &p->toks);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    rc = velo_parse(&p->toks, &p->prog, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
}

static void
parsed_free(parsed_t *p)
{
    velo_ast_free(p->prog);
    velo_token_list_destroy(&p->toks);
}

/* Fold @p p's parameters with the `--param` arguments @p args. */
static velo_error_code_t
apply(parsed_t *p, const char *const *args, size_t nargs,
      velo_lang_eval_diag_t *diag)
{
    velo_lang_params_t params;
    velo_lang_params_init(&params);
    velo_error_code_t rc = VELO_SUCCESS;
    for (size_t i = 0; i < nargs && rc == VELO_SUCCESS; i++) {
        rc = velo_lang_params_add(&params, args[i], diag);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_params_apply(p->prog, &params, diag);
    }
    velo_lang_params_destroy(&params);
    return rc;
}

/* Fold @p args into the case @p name and run its main on the VM. */
static int64_t
run_with(const char *name, const char *const *args, size_t nargs)
{
    parsed_t p;
    parse_case(name, &p);
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, apply(&p, args, nargs, &diag),
                                  diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(p.prog, "main", &v, NULL, &diag),
        diag.msg);
    parsed_free(&p);
    return v.as.i;
}

/* The const declaration @p name of @p prog. */
static const velo_ast_node_t *
const_decl(const velo_ast_node_t *prog, const char *name)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_CONST_DECL && d->text_len == strlen(name) &&
            memcmp(d->text, name, d->text_len) == 0) {
            return d;
        }
    }
    TEST_FAIL_MESSAGE(name);
    return NULL;
}

/* Every default, with no `--param`: the checker's own fold (the program is
 * never handed to velo_lang_params_apply). 1000 - 5 + 25 + 3 * 100000. */
void
test_param_defaults(void)
{
    parsed_t p;
    parse_case("param_every_type", &p);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(p.prog, "main", &v, NULL, &diag),
        diag.msg);
    TEST_ASSERT_EQUAL_INT64(301020, v.as.i);
    parsed_free(&p);
}

/* A value of each type replaces its default: 7 - 9 - 100 + 6 * 100000 +
 * 1000000. The str holds every byte a lexeme must escape, and a brace that an
 * f-string would read: it is the text itself, so its length is 6. */
void
test_param_values(void)
{
    const char *const args[] = {"n=7", "neg=-9", "scale=-1e1", "name=a\"b\\{\n",
                                "loud=True"};
    TEST_ASSERT_EQUAL_INT64(1599898, run_with("param_every_type", args, 5));
}

/* The fold leaves a PLAIN literal: an INT whose lexeme is the value, a
 * negated number as the parser's UNARY `-`, a STRING lexeme with its quotes
 * and escapes, a BOOL with no lexeme. */
void
test_param_folds_to_literals(void)
{
    parsed_t p;
    parse_case("param_every_type", &p);
    const char *const args[] = {"n=0x10", "neg=-3", "name=q\"t", "loud=False"};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, apply(&p, args, 4, &diag),
                                  diag.msg);
    const velo_ast_node_t *n = const_decl(p.prog, "N")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, n->kind);
    TEST_ASSERT_EQUAL_INT(0, (int)n->items.count);
    TEST_ASSERT_EQUAL_STRING_LEN("0x10", n->text, n->text_len);
    const velo_ast_node_t *neg = const_decl(p.prog, "NEG")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_UNARY, neg->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_MINUS, neg->op);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, neg->a->kind);
    TEST_ASSERT_EQUAL_STRING_LEN("3", neg->a->text, neg->a->text_len);
    const velo_ast_node_t *s = const_decl(p.prog, "SCALE")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_FLOAT, s->kind); /* its default */
    TEST_ASSERT_EQUAL_STRING_LEN("2.5", s->text, s->text_len);
    const velo_ast_node_t *name = const_decl(p.prog, "NAME")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, name->kind);
    TEST_ASSERT_EQUAL_STRING_LEN("\"q\\\"t\"", name->text, name->text_len);
    const velo_ast_node_t *loud = const_decl(p.prog, "LOUD")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BOOL, loud->kind);
    TEST_ASSERT_FALSE(loud->flag);
    /* A folded program has nothing left to fold: the checker's own pass, and
     * a second apply, change nothing and refuse nothing. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(p.prog, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_params_apply(p.prog, NULL, &diag));
    TEST_ASSERT_EQUAL_STRING_LEN("0x10", n->text, n->text_len);
    parsed_free(&p);
}

/* THE INJECTION RULE. A value is exactly one literal of the declared type,
 * nothing before or after it: each of these is refused, and the message names
 * the `--param` and the `@param`. */
void
test_param_refuses_injection(void)
{
    static const struct {
        const char *arg;
        const char *needle;
    } cases[] = {
        {"n=1000; evil()", "--param n=1000; evil(): '@param(\"n\")' is "
                           "declared int, so the value must be one int "
                           "literal"},
        {"n=1000\nevil()", "--param n=1000?evil()"},
        {"n=1 + 1", "is declared int"},
        {"n=1 # comment", "is declared int"},
        {"n= 1", "is declared int"},
        {"n=1 ", "is declared int"},
        {"n=--1", "is declared int"},
        {"n=-", "is declared int"},
        {"n=", "is declared int"},
        {"n=N", "is declared int"},
        {"n=2.5", "is declared int"},
        {"n=10s", "is declared int"},
        {"n=99999999999999999999", "one int literal that fits in an int"},
        {"scale=1", "is declared float"},
        {"scale=1e400", "one float literal that fits in a float"},
        {"scale=nan", "is declared float"},
        {"loud=true", "is declared bool, so the value must be True or False"},
        {"loud=1", "is declared bool"},
        {"loud=True or False", "is declared bool"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        parsed_t p;
        parse_case("param_every_type", &p);
        velo_lang_eval_diag_t diag = {0};
        const char *const args[] = {cases[i].arg};
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE,
                                      apply(&p, args, 1, &diag), cases[i].arg);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, cases[i].needle),
                                     diag.msg);
        TEST_ASSERT_TRUE_MESSAGE(diag.line > 0, diag.msg);
        parsed_free(&p);
    }
}

/* A str value is the text as given, whatever it holds: velo source in it is
 * a string, never code. */
void
test_param_str_is_never_code(void)
{
    parsed_t p;
    parse_case("param_every_type", &p);
    const char *const args[] = {"name=\" + str(exit(1)) + \""};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, apply(&p, args, 1, &diag),
                                  diag.msg);
    const velo_ast_node_t *name = const_decl(p.prog, "NAME")->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, name->kind);
    TEST_ASSERT_EQUAL_STRING_LEN("\"\\\" + str(exit(1)) + \\\"\"", name->text,
                                 name->text_len);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(p.prog, "main", &v, NULL, &diag),
        diag.msg);
    TEST_ASSERT_EQUAL_INT64(1000 - 5 + 25 + 20 * 100000, v.as.i);
    parsed_free(&p);
}

/* The command line's own errors: a malformed argument, a name given twice, and
 * a name the program does not declare (a misspelling must not leave the
 * default silently in force). None has a position in the program. */
void
test_param_command_line_errors(void)
{
    static const struct {
        const char *a;
        const char *b;
        const char *needle;
    } cases[] = {
        {"n", NULL,
         "--param takes name=value, the name an identifier; got "
         "'n'"},
        {"=1", NULL, "--param takes name=value"},
        {"1n=1", NULL, "--param takes name=value"},
        {"n=1", "n=2", "--param n is given twice"},
        {"nn=1", NULL, "--param nn: the program declares no '@param(\"nn\")'"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        parsed_t p;
        parse_case("param_every_type", &p);
        velo_lang_eval_diag_t diag = {0};
        const char *const args[] = {cases[i].a, cases[i].b};
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, apply(&p, args, cases[i].b != NULL ? 2 : 1, &diag),
            cases[i].a);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, cases[i].needle),
                                     diag.msg);
        TEST_ASSERT_EQUAL_UINT32(0, diag.line);
        parsed_free(&p);
    }
}

/* The declaration's own errors, raised by the type check (no `--param` at
 * all), each at the `@param`. */
void
test_param_declaration_errors(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"param_no_default",
         "'@param(\"n\")' has no default, so it needs '--param n=<int>'"},
        {"param_in_a_body", "'@param' stands only as the whole value of a "
                            "module-level const"},
        {"param_inside_an_expression", "'@param' stands only as the whole "
                                       "value of a module-level const"},
        {"param_declared_a_list",
         "const 'N' must be declared int, float, str or bool"},
        {"param_default_of_another_type", "the default must be an int literal"},
        {"param_default_not_a_literal", "the default must be an int literal"},
        {"param_declared_twice",
         "'@param(\"n\")' is declared twice (first on line 3)"},
        {"param_name_not_a_string", "takes the parameter's name first"},
        {"param_name_not_an_identifier", "takes the parameter's name first"},
        {"param_too_many_arguments", "'@param' takes 1 to 2 arguments"},
        {"param_decorator_form", "write '@param(...)'"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        parsed_t p;
        parse_case(cases[i].case_name, &p);
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            velo_lang_typecheck_diags(p.prog, NULL, &diags, NULL, NULL),
            cases[i].case_name);
        TEST_ASSERT_TRUE_MESSAGE(diags.count > 0, cases[i].case_name);
        const char *msg = diags.items[0].msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        TEST_ASSERT_TRUE_MESSAGE(diags.items[0].line > 0, msg);
        velo_lang_diag_list_destroy(&diags);
        parsed_free(&p);
    }
}

/* A no-default parameter given a value runs with it. */
void
test_param_no_default_given(void)
{
    const char *const args[] = {"n=42"};
    TEST_ASSERT_EQUAL_INT64(42, run_with("param_no_default", args, 1));
}

/* Only the main module takes parameters, and the error names the module's
 * own file. */
void
test_param_only_in_the_main_module(void)
{
    char *lib = velo_case("param", "param_lib");
    TEST_ASSERT_NOT_NULL(lib);
    FILE *fp = fopen("velo_case_param_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(fp);
    size_t len = strlen(lib);
    size_t nw = fwrite(lib, 1, len, fp);
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
    free(lib);
    TEST_ASSERT_EQUAL_size_t(len, nw);
    char *src = velo_case("param", "param_from_an_imported_module");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src(src, "param_main", &loaded, &diag);
    free(src);
    (void)remove("velo_case_param_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    rc = velo_lang_params_apply(loaded.merged, NULL, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "'@param(\"k\")' stands only in the program's main "
                         "module"),
        diag.msg);
    TEST_ASSERT_NOT_NULL(diag.path);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.path, "velo_case_param_lib"),
                                 diag.path);
    velo_lang_loaded_free(&loaded);
}

#if !defined(_WIN32)
/* `--emit-c` BAKES the value: the generated C holds the given literal, and
 * not the default. */
void
test_param_emit_c_bakes_the_value(void)
{
    parsed_t p;
    parse_case("param_every_type", &p);
    const char *const args[] = {"n=424242", "name=baked-param-value"};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, apply(&p, args, 2, &diag),
                                  diag.msg);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(p.prog, out, &diag), diag.msg);
    long size = ftell(out);
    TEST_ASSERT_TRUE(size > 0);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    char *c = malloc((size_t)size + 1);
    TEST_ASSERT_NOT_NULL(c);
    size_t got = fread(c, 1, (size_t)size, out);
    c[got] = '\0';
    (void)fclose(out);
    bool has_value = strstr(c, "(int64_t)424242)") != NULL;
    bool has_str = strstr(c, "\"baked-param-value\"") != NULL;
    bool has_default = strstr(c, "(int64_t)1000)") != NULL;
    free(c);
    parsed_free(&p);
    TEST_ASSERT_TRUE(has_value);
    TEST_ASSERT_TRUE(has_str);
    TEST_ASSERT_FALSE(has_default);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_param_defaults);
    RUN_TEST(test_param_values);
    RUN_TEST(test_param_folds_to_literals);
    RUN_TEST(test_param_refuses_injection);
    RUN_TEST(test_param_str_is_never_code);
    RUN_TEST(test_param_command_line_errors);
    RUN_TEST(test_param_declaration_errors);
    RUN_TEST(test_param_no_default_given);
    RUN_TEST(test_param_only_in_the_main_module);
#if !defined(_WIN32)
    RUN_TEST(test_param_emit_c_bakes_the_value);
#endif
    return UNITY_END();
}
