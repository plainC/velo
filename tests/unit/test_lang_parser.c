/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_parser.c
 * @brief Unit tests for the domain.velo parser + AST (parser.h, ast.h).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <pthread.h>
#endif

#include "velo/lang/ast.h"
#include "velo/lang/front_stack.h"
#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h" /* the comprehension joint (gitea #626) */
#include "velo/lang/parser.h"
#include "velo/lang/print_stream.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

#include "test_velo_case.h" /* velo_case: load a case from tests/lang_cases */
#include "unity.h"

/* Lex+parse @p src. On success returns the program (caller frees @p prog AND
 * @p toks; the AST borrows @p toks's source). Stores the diag. */
static velo_error_code_t
lex_parse(const char *src, velo_token_list_t *toks, velo_ast_node_t **prog,
          velo_parse_diag_t *diag)
{
    velo_error_code_t e = velo_lexer_run(src, strlen(src), toks);
    if (e != VELO_SUCCESS) {
        /* Still drive the parser so the lex-error passthrough is exercised. */
    }
    return velo_parse(toks, prog, diag);
}

/* Lex+parse a case from tests/lang_cases/<group>.velo. The token list owns a
 * copy of the source, so the loaded buffer is freed immediately; the caller
 * still frees @p toks + @p prog after inspecting them. */
static velo_error_code_t
lex_parse_case(const char *group, const char *name, velo_token_list_t *toks,
               velo_ast_node_t **prog, velo_parse_diag_t *diag)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t rc = lex_parse(src, toks, prog, diag);
    free(src);
    return rc;
}

/* Assert @p src is a parse error (any code), freeing everything. */
static void
assert_parse_error(const char *src)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = lex_parse(src, &toks, &prog, NULL);
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

/* Assert a file-backed case PARSES. The twin of assert_parse_error_case, for a
 * case whose whole point is that a former parse fence is GONE — keeping the
 * case named (cases_registered) and turning it from a rejection pin into an
 * acceptance pin, rather than deleting the evidence that the fence existed. */
static void
assert_parse_ok_case(const char *group, const char *name)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = lex_parse_case(group, name, &toks, &prog, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(prog, name);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* assert_parse_error over a file-backed case, ALSO asserting the diagnostic
 * contains @p want — for a rule with sibling rules that reject the same
 * neighbourhood, where a code-only assertion lets any of them mask the rest.
 * (The struct `where` clause has three: too early, too late, and twice.) */
static void
assert_parse_error_case_msg(const char *group, const char *name,
                            const char *want)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    velo_error_code_t rc = lex_parse(src, &toks, &prog, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NULL_MESSAGE(prog, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want), diag.error_msg);
    velo_token_list_destroy(&toks);
    free(src);
}

/* assert_parse_error over a file-backed case. */
static void
assert_parse_error_case(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    assert_parse_error(src);
    free(src);
}

static bool
lexeme_eq(const velo_ast_node_t *n, const char *s)
{
    return n != NULL && n->text != NULL && n->text_len == strlen(s) &&
           memcmp(n->text, s, n->text_len) == 0;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Declarations                                                               */
/* ========================================================================== */

void
test_empty_program(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "empty_program", &toks, &prog, NULL));
    TEST_ASSERT_NOT_NULL(prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PROGRAM, prog->kind);
    TEST_ASSERT_EQUAL_size_t(0, prog->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_task_minimal(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "task_minimal",
                                                       &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_size_t(1, prog->items.count);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, task->kind);
    TEST_ASSERT_TRUE(lexeme_eq(task, "main"));
    TEST_ASSERT_FALSE(task->flag);                  /* not async */
    TEST_ASSERT_EQUAL_size_t(0, task->items.count); /* no params */
    TEST_ASSERT_NULL(task->a);                      /* no return type */
    TEST_ASSERT_NOT_NULL(task->b);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, task->b->kind);
    TEST_ASSERT_EQUAL_size_t(1, task->b->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_RETURN, task->b->items.items[0]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_task_docstring_lifted(void)
{
    /* A leading string literal is lifted out of the body into task->doc (the
     * lexeme, quotes included) so it is metadata, not an executed statement. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "task_docstring_lifted_1",
                                         &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(task->doc);
    /* The lexeme as written — triple-quoted, which every docstring must be. */
    TEST_ASSERT_EQUAL_size_t(strlen("\"\"\"the doc\"\"\""), task->doc_len);
    TEST_ASSERT_EQUAL_INT(
        0, memcmp(task->doc, "\"\"\"the doc\"\"\"", task->doc_len));
    /* The docstring is gone from the body — only the return remains. */
    TEST_ASSERT_EQUAL_size_t(1, task->b->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_RETURN, task->b->items.items[0]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* A task whose only statement is the docstring leaves an empty body. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "task_docstring_lifted_2",
                                         &toks, &prog, NULL));
    task = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(task->doc);
    TEST_ASSERT_EQUAL_size_t(0, task->b->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A struct can document itself the same way a task does: a leading string
 * literal, lifted out of the body into struct->doc so it is metadata and never
 * a field. Fully OPTIONAL — a struct without one is not even a note. */
void
test_struct_docstring_lifted(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "struct_docstring_lifted",
                                         &toks, &prog, NULL));
    velo_ast_node_t *sdecl = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sdecl->kind);
    TEST_ASSERT_NOT_NULL(sdecl->doc);
    /* The lexeme, quotes included — a `"""…"""` triple-quoted string. */
    TEST_ASSERT_EQUAL_INT(
        0, memcmp(sdecl->doc, "\"\"\"A point in the plane.", 23));
    /* Lifted OUT of the body: `items` stays a pure field list. */
    TEST_ASSERT_EQUAL_size_t(2, sdecl->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_FIELD, sdecl->items.items[0]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_FIELD, sdecl->items.items[1]->kind);
    /* …and the method, with its own docstring, is untouched in `b`. */
    TEST_ASSERT_NOT_NULL(sdecl->b);
    TEST_ASSERT_EQUAL_size_t(1, sdecl->b->items.count);
    TEST_ASSERT_NOT_NULL(sdecl->b->items.items[0]->doc);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* No docstring: doc is NULL, and the fields are still the fields. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "struct_docstring_absent",
                                         &toks, &prog, NULL));
    sdecl = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sdecl->kind);
    TEST_ASSERT_NULL(sdecl->doc);
    TEST_ASSERT_EQUAL_size_t(1, sdecl->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_FIELD, sdecl->items.items[0]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Every declaration that can be documented is, and the docstring lands in the
 * same `doc` slot however it was written. Two shapes: a declaration with a BODY
 * (enum, protocol — like a struct) opens it with the string; a ONE-LINE
 * declaration (a `type` sum, a `const`) has no body to open, so its docstring
 * is the indented block below it. */
void
test_docstring_on_every_decl_kind(void)
{
    static const struct {
        const char *case_name;
        velo_ast_kind_t kind;
        size_t index; /* which top-level item carries it */
        const char *opening;
    } cases[] = {
        {"enum_docstring_lifted", VELO_AST_ENUM_DECL, 0,
         "\"\"\"Color of a shape."},
        {"protocol_docstring_lifted", VELO_AST_PROTOCOL_DECL, 0,
         "\"\"\"Anything with an area.\"\"\""},
        {"sum_docstring_lifted", VELO_AST_SUM_DECL, 2,
         "\"\"\"Anything the renderer can draw.\"\"\""},
        /* A refinement shares `type` with the sum and is told apart by the
         * `where`. items is 0 — its base lives in `a` and its predicate in `b`,
         * not in the variant list — so this row also pins that the sum path's
         * "rewrite the parsed TYPE node back to IDENT" step did not swallow
         * the refinement. */
        {"refine_docstring_lifted", VELO_AST_REFINE_DECL, 0,
         "\"\"\"A positive integer.\"\"\""},
        {"const_docstring_lifted", VELO_AST_CONST_DECL, 0,
         "\"\"\"How many times bigger everything is drawn.\"\"\""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            lex_parse_case("parser", cases[i].case_name, &toks, &prog, NULL),
            cases[i].case_name);
        const velo_ast_node_t *d = prog->items.items[cases[i].index];
        TEST_ASSERT_EQUAL_INT_MESSAGE(cases[i].kind, d->kind,
                                      cases[i].case_name);
        TEST_ASSERT_NOT_NULL_MESSAGE(d->doc, cases[i].case_name);
        /* The lexeme, quotes included. */
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            0, memcmp(d->doc, cases[i].opening, strlen(cases[i].opening)),
            cases[i].case_name);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    /* The enum's members are untouched by the lift — `items` stays the member
     * list, so a docstring can never be mistaken for a member. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "enum_docstring_lifted", &toks, &prog, NULL));
    const velo_ast_node_t *e = prog->items.items[0];
    TEST_ASSERT_EQUAL_size_t(3, e->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, e->items.items[0]->kind);
    TEST_ASSERT_EQUAL_INT64(0, e->items.items[0]->ival);
    TEST_ASSERT_EQUAL_INT64(2, e->items.items[2]->ival);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* …and the protocol's method signatures likewise. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "protocol_docstring_lifted",
                                         &toks, &prog, NULL));
    const velo_ast_node_t *p = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(p->b);
    TEST_ASSERT_EQUAL_size_t(1, p->b->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* An indented block below a one-line declaration is its DOCSTRING SLOT and
 * nothing else — the block is not a body, so anything but a string in it is a
 * parse error that says so, rather than the "expected a 'task', 'struct', …"
 * the top level would report for a stray indent. */
void
test_trailing_block_holds_only_a_docstring(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED,
                          lex_parse_case("parser",
                                         "sum_indented_block_not_a_docstring",
                                         &toks, &prog, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "only its docstring"),
                                 diag.error_msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "'type'"),
                                 diag.error_msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* An `@extern` struct is body-less: an OPAQUE handle to a C type, parsed with
 * no ':' and no field list. flag marks the node body-less; items stays empty.
 */
void
test_extern_opaque_struct(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse("\"\"\"m\"\"\"\n"
                  "@extern[header=\"h.h\", name=\"C_H\"]\nstruct Handle\n",
                  &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_size_t(1, prog->items.count);
    velo_ast_node_t *sd = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sd->kind);
    TEST_ASSERT_TRUE(lexeme_eq(sd, "Handle"));
    TEST_ASSERT_TRUE(sd->flag);                   /* body-less */
    TEST_ASSERT_EQUAL_size_t(0, sd->items.count); /* no fields */
    TEST_ASSERT_NULL(sd->b);                      /* no methods */
    TEST_ASSERT_EQUAL_size_t(1, sd->metas.count); /* the @extern */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* An `@extern` task is body-less: a foreign function, parsed with its params
 * and return type but no ':' and no block. n->b stays NULL. */
void
test_extern_function_bodyless(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse("\"\"\"m\"\"\"\n"
                  "@extern[header=\"h.h\", name=\"mk\", lib=\"libx.so\"]\n"
                  "task mk(w: int, h: int) -> Handle\n",
                  &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_size_t(1, prog->items.count);
    velo_ast_node_t *fn = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, fn->kind);
    TEST_ASSERT_TRUE(lexeme_eq(fn, "mk"));
    TEST_ASSERT_EQUAL_size_t(2, fn->items.count); /* the two params */
    TEST_ASSERT_NOT_NULL(fn->a);                  /* -> Handle */
    TEST_ASSERT_NULL(fn->b);                      /* body-less */
    TEST_ASSERT_EQUAL_size_t(1, fn->metas.count); /* the @extern */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Body-less-ness is gated on `@extern`: without it, a task still needs its ':'
 * and a struct its field list, so a forgotten body is still a parse error and
 * not a silently-accepted empty declaration. */
void
test_bodyless_requires_extern(void)
{
    assert_parse_error("struct Foo\n");
    assert_parse_error("task f()\n");
    assert_parse_error("task g() -> int\n");
}

/* Trailing commas: every ELEMENT-LIST shape accepts one before its closing
 * bracket (dict/set/tuple always did; list, call args, params, patterns,
 * type args joined 2026-07-24 — a formatter emits them canonically in
 * multiline literals). A bare, doubled, or leading comma stays a parse
 * error: the tolerance is exactly one comma, immediately before the
 * closer. */
void
test_trailing_commas_accepted(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    const char *src = "\"\"\"m\"\"\"\n"
                      "task add(a: int, b: int,) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return a + b\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    xs: List[int,] = [1, 2,]\n"
                      "    match xs:\n"
                      "        case [a, b,]:\n"
                      "            return add(a, b,)\n"
                      "        case _:\n"
                      "            return 0\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse(src, &toks, &prog, &diag));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_malformed_commas_rejected(void)
{
    assert_parse_error("\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                       "    xs: List[int] = [,]\n    return 0\n");
    assert_parse_error("\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                       "    xs: List[int] = [1,,2]\n    return 0\n");
    assert_parse_error("\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                       "    xs: List[int] = [, 1]\n    return 0\n");
    assert_parse_error("\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                       "    print(,)\n    return 0\n");
    /* The keyword-only marker still promises a param: the trailing-comma
     * tolerance must not let a bare `*` end the list. */
    assert_parse_error("\"\"\"m\"\"\"\ntask f(*,) -> int:\n    \"\"\"d\"\"\"\n"
                       "    return 0\n");
    assert_parse_error("\"\"\"m\"\"\"\ntask f(a: int, *,) -> int:\n"
                       "    \"\"\"d\"\"\"\n    return a\n");
}

/* Generator tasks (`-> yields T`): the parser desugars at parse time (the
 * f-string precedent) — the annotation becomes List[T], `yield e` an append
 * on the minted accumulator, `yield from e` a for-append loop, a bare
 * `return` the accumulator. Nothing downstream sees a yield, so acceptance
 * = the desugared tree parses; the rejects are parse errors. */
void
test_generator_tasks_parse(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    const char *src = "\"\"\"m\"\"\"\n"
                      "task g(n: int) -> yields int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    yield 1\n"
                      "    yield from g(n - 1)\n"
                      "    if n > 0:\n"
                      "        return\n"
                      "    yield 2\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return len(g(1))\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse(src, &toks, &prog, &diag));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_generator_rejects(void)
{
    /* yield outside a generator */
    assert_parse_error("\"\"\"m\"\"\"\ntask main() -> int:\n"
                       "    \"\"\"d\"\"\"\n    yield 3\n    return 0\n");
    /* a valued return inside a generator */
    assert_parse_error("\"\"\"m\"\"\"\ntask g() -> yields int:\n"
                       "    \"\"\"d\"\"\"\n    yield 1\n    return 5\n");
    /* a body-less (extern-style) generator */
    assert_parse_error("\"\"\"m\"\"\"\n@extern[\"m\"]\n"
                       "task g() -> yields int\n");
}

/* A char literal '…' is exactly ONE Unicode code point — the parser enforces it
 * (like a docstring's triple-quote), so every VELO_AST_CHAR node is well-formed
 * and no backend re-validates. An empty '' or a multi-code-point 'ab' is a
 * parse error. A well-formed one (incl. an escape) parses. */
void
test_char_literal_one_code_point(void)
{
    assert_parse_error(
        "\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n    c: char = "
        "''\n    return 0\n");
    assert_parse_error(
        "\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n    c: char = "
        "'ab'\n    return 0\n");
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse(
            "\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n    c: "
            "char = '\\n'\n    return int(c)\n",
            &toks, &prog, NULL));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #356 S1: a bytes literal's BODY is validated by the parser through the
 * one decoder both backends re-run (velo_lang_bytes_unescape), like a char's
 * one-code-point rule — so every VELO_AST_BYTES node is well-formed. The body
 * is ASCII-only, the escape set is exactly `\n \t \r \0 \\ \" \xHH`, and
 * each rejection names its rule (docs/bytes-design.md DEC-B-2). */
static void
assert_bytes_parse_error(const char *body, const char *want)
{
    char src[256];
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n    "
             "a: bytes = b\"%s\"\n    return 0\n",
             body);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    velo_error_code_t rc = lex_parse(src, &toks, &prog, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, body);
    TEST_ASSERT_NULL_MESSAGE(prog, body);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want), diag.error_msg);
    velo_token_list_destroy(&toks);
}

void
test_bytes_literal_body(void)
{
    assert_bytes_parse_error("h\xc3\xa9", "a bytes literal is ASCII");
    assert_bytes_parse_error("\\q", "unknown escape in a bytes literal");
    assert_bytes_parse_error("\\'", "unknown escape in a bytes literal");
    assert_bytes_parse_error("\\x4", "exactly two hex digits");
    assert_bytes_parse_error("\\xZZ", "exactly two hex digits");
    assert_bytes_parse_error("\\x", "exactly two hex digits");
    /* Every legal escape, both hex cases, and an embedded NUL parse. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse("\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n    "
                  "a: bytes = b\"q\\\"\\\\\\n\\t\\r\\0\\x00\\xff\\xFF\\x7f\"\n"
                  "    return len(a)\n",
                  &toks, &prog, NULL));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The `shared` qualifier (DEC-68-24) sets its TYPE node's flag in a
 * parameter, a return and a generic argument, and is the callee of a
 * `shared T()` construction; `shared` alone stays an IDENT. */
void
test_shared_type_qualifier(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "shared_type_qualifier", &toks, &prog, NULL));
    const velo_ast_node_t *task = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        if (prog->items.items[i]->kind == VELO_AST_TASK_DECL) {
            task = prog->items.items[i];
        }
    }
    TEST_ASSERT_NOT_NULL(task);
    const velo_ast_node_t *pty = task->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, pty->kind);
    TEST_ASSERT_TRUE(pty->flag);
    TEST_ASSERT_TRUE(lexeme_eq(pty, "Dict"));
    TEST_ASSERT_EQUAL_size_t(2, pty->items.count);
    TEST_ASSERT_FALSE(pty->items.items[0]->flag);
    TEST_ASSERT_TRUE(task->a->flag);
    TEST_ASSERT_TRUE(lexeme_eq(task->a, "Set"));
    const velo_ast_node_t *body = task->b;
    const velo_ast_node_t *bind = body->items.items[0];
    TEST_ASSERT_TRUE(lexeme_eq(bind->a, "shared"));
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, bind->a->kind);
    const velo_ast_node_t *let = body->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let->kind);
    TEST_ASSERT_FALSE(let->a->flag);
    TEST_ASSERT_TRUE(let->a->items.items[0]->flag);
    const velo_ast_node_t *call = let->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, call->a->kind);
    TEST_ASSERT_TRUE(call->a->flag);
    TEST_ASSERT_EQUAL_size_t(0, call->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    assert_parse_error_case_msg("parser", "shared_type_qualifier_twice",
                                "`shared` written twice");
    assert_parse_error_case_msg("parser", "shared_type_qualifier_not_called",
                                "a `shared` type in an expression constructs "
                                "one");
}

/* EVERY docstring must be triple-quoted — a module's, a task's, a struct's, a
 * method's. A plain "…" string in a docstring position is a syntax error, and
 * the message has to say what to do about it, since the fix (wrap it in
 * `\"\"\"`) is not obvious from "unexpected string". */
void
test_docstring_must_be_triple_quoted(void)
{
    /* The EXACT position matters, and is the reason fail_at() exists: a task's
     * docstring is only inspected once the whole body has been parsed, so the
     * parser's "current token" is long past it. Asserting only "some line"
     * would pass even if the diagnostic pointed at the end of the task. */
    static const struct {
        const char *name;
        uint32_t line;
        uint32_t col;
    } cases[] = {
        {"docstring_must_be_triple_module", 1, 1},
        {"docstring_must_be_triple_task", 3, 5},
        {"docstring_must_be_triple_struct", 3, 5},
        {"docstring_must_be_triple_method", 6, 9},
        /* The two shapes a type declaration takes it in: opening an indented
         * BODY (enum), and the indented block below a ONE-LINER (type). */
        {"docstring_must_be_triple_enum", 3, 5},
        {"docstring_must_be_triple_sum", 5, 5},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_parse_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_SYNTAX,
            lex_parse_case("parser", cases[i].name, &toks, &prog, &diag),
            cases[i].name);
        /* The message names the form to use, and the one that was used. */
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "triple-quoted"),
                                     diag.error_msg);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "may span lines"),
                                     diag.error_msg);
        /* …and it points AT the offending string. */
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(cases[i].line, diag.error_line,
                                         cases[i].name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(cases[i].col, diag.error_col,
                                         cases[i].name);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* An f-string is not a docstring, and the reason is not the quoting: a
 * docstring is metadata, lifted out of the body and never evaluated, so there
 * is nothing for it to interpolate. Caught on the TOKEN — an f-string is
 * desugared into an expression tree over its own sub-token-list, so by the time
 * the lift would see it, it is neither recognisable as one nor at a source
 * position. */
void
test_docstring_cannot_be_an_fstring(void)
{
    static const char *const cases[] = {
        "docstring_fstring_task",
        "docstring_fstring_interpolating",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_parse_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_SYNTAX,
            lex_parse_case("parser", cases[i], &toks, &prog, &diag), cases[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "cannot be an "
                                                            "f-string"),
                                     diag.error_msg);
        /* The SOURCE position, not the desugar sub-lex's (which would be 1:2).
         */
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(3, diag.error_line, cases[i]);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(5, diag.error_col, cases[i]);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A docstring still takes ordinary escapes — `"""` is about how the literal is
 * DELIMITED, not about what may be in it. (This keeps the unescape path a
 * docstring goes through exercised, now that the corpus writes prose on real
 * lines instead of behind \n.) */
void
test_docstring_keeps_escapes(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "docstring_escaped_newline",
                                         &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(task->doc);
    TEST_ASSERT_NOT_NULL(strstr(task->doc, "\\nsecond line"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_import(void)
{
    /* `from util import a, b`: an IMPORT decl, text=module, items=names. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "import_1", &toks, &prog, NULL));
    velo_ast_node_t *imp = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_IMPORT, imp->kind);
    TEST_ASSERT_TRUE(lexeme_eq(imp, "util"));
    TEST_ASSERT_EQUAL_size_t(2, imp->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(imp->items.items[0], "twice"));
    TEST_ASSERT_TRUE(lexeme_eq(imp->items.items[1], "inc"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* `from util import *`: no names (items empty). */
    velo_token_list_t toks2;
    velo_ast_node_t *prog2 = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "import_2",
                                                       &toks2, &prog2, NULL));
    velo_ast_node_t *star = prog2->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_IMPORT, star->kind);
    TEST_ASSERT_EQUAL_size_t(0, star->items.count);
    velo_ast_free(prog2);
    velo_token_list_destroy(&toks2);

    /* Missing module name after 'from' is a parse error. */
    velo_token_list_t toks3;
    velo_ast_node_t *prog3 = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        lex_parse_case("parser", "import_3", &toks3, &prog3, NULL));
    velo_ast_free(prog3);
    velo_token_list_destroy(&toks3);
}

/* A decorator in an enum body is refused by name (gitea #1277): `@property`
 * decorates a struct's methods only. */
void
test_parse_enum_method_decorator_refused(void)
{
    assert_parse_error_case_msg("parser", "property_on_enum_method_rejected",
                                "a decorator in an enum body is not supported");
}

void
test_struct_method(void)
{
    /* A struct with a field + a method: fields stay in items, the method goes
     * into the b container (a TASK_DECL whose first param is self). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "struct_method", &toks, &prog, NULL));
    velo_ast_node_t *sd = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sd->kind);
    TEST_ASSERT_EQUAL_size_t(1, sd->items.count); /* just the field r */
    TEST_ASSERT_EQUAL_INT(VELO_AST_FIELD, sd->items.items[0]->kind);
    TEST_ASSERT_NOT_NULL(sd->b); /* method container */
    TEST_ASSERT_EQUAL_size_t(1, sd->b->items.count);
    velo_ast_node_t *m = sd->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, m->kind);
    TEST_ASSERT_TRUE(lexeme_eq(m, "area"));
    TEST_ASSERT_EQUAL_size_t(1, m->items.count); /* self */
    TEST_ASSERT_TRUE(lexeme_eq(m->items.items[0], "self"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_dict_literal(void)
{
    /* `{a: 1, b: 2}` -> VELO_AST_DICT with items = k0,v0,k1,v1 (4 items). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "dict_literal_1", &toks, &prog, NULL));
    velo_ast_node_t *let = prog->items.items[0]->b->items.items[0];
    velo_ast_node_t *lit = let->b; /* the dict literal (LET init) */
    TEST_ASSERT_EQUAL_INT(VELO_AST_DICT, lit->kind);
    TEST_ASSERT_EQUAL_size_t(4, lit->items.count); /* 2 key+value pairs */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* Empty `{}` is a dict with no items. */
    velo_token_list_t t2;
    velo_ast_node_t *p2 = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "dict_literal_2", &t2, &p2, NULL));
    velo_ast_node_t *empty = p2->items.items[0]->b->items.items[0]->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_DICT, empty->kind);
    TEST_ASSERT_EQUAL_size_t(0, empty->items.count);
    velo_ast_free(p2);
    velo_token_list_destroy(&t2);
}

void
test_enum_decl(void)
{
    /* `enum` members are IDENT nodes with the (auto-numbered / explicit) value
     * baked into ival (64-bit, gitea #419). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "enum_decl",
                                                       &toks, &prog, NULL));
    velo_ast_node_t *e = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ENUM_DECL, e->kind);
    TEST_ASSERT_TRUE(lexeme_eq(e, "Status"));
    TEST_ASSERT_EQUAL_size_t(3, e->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(e->items.items[0], "OK"));
    TEST_ASSERT_EQUAL_INT64(0, e->items.items[0]->ival); /* auto from 0 */
    TEST_ASSERT_EQUAL_INT64(5, e->items.items[1]->ival); /* explicit */
    TEST_ASSERT_EQUAL_INT64(6, e->items.items[2]->ival); /* auto after 5 */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_enum_wide_values(void)
{
    /* gitea #419: member values are the full int range (ival is 64-bit);
     * auto-numbering continues from a wide value, and `@flags` numbers past
     * 2^31. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "enum_wide",
                                                       &toks, &prog, NULL));
    const velo_ast_node_t *e = prog->items.items[0];
    TEST_ASSERT_EQUAL_size_t(6, e->items.count);
    TEST_ASSERT_EQUAL_INT64(4294967296LL, e->items.items[0]->ival);
    TEST_ASSERT_EQUAL_INT64(4294967297LL, e->items.items[1]->ival);
    TEST_ASSERT_EQUAL_INT64(0xCAFEBABELL, e->items.items[2]->ival);
    TEST_ASSERT_EQUAL_INT64(-5000000000LL, e->items.items[3]->ival);
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, e->items.items[4]->ival);
    TEST_ASSERT_EQUAL_INT64(-1, e->items.items[5]->ival);
    TEST_ASSERT_EQUAL_PTR(e->items.items[0], velo_ast_enum_wide_member(e));
    const velo_ast_node_t *f = prog->items.items[1];
    TEST_ASSERT_EQUAL_INT64(1LL << 40, f->items.items[0]->ival);
    TEST_ASSERT_EQUAL_INT64(1LL << 41, f->items.items[1]->ival);
    TEST_ASSERT_EQUAL_INT64(1LL << 62, f->items.items[2]->ival);
    TEST_ASSERT_EQUAL_INT64((1LL << 62) | (1LL << 41) | (1LL << 40),
                            velo_ast_enum_mask(f));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_enum_auto_value_overflow(void)
{
    /* One past the top: a `@flags` auto member after bit 62 (bit 63 would be
     * negative), and a plain auto member after INT64_MAX, are clean parse
     * errors that say what to do. */
    static const char *const names[] = {"enum_flags_auto_overflow",
                                        "enum_auto_overflow"};
    for (size_t i = 0; i < 2; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_parse_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_UNEXPECTED,
            lex_parse_case("parser", names[i], &toks, &prog, &diag), names[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "auto value"),
                                     diag.error_msg);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, "overflows"),
                                     diag.error_msg);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

void
test_enum_value_out_of_range(void)
{
    /* gitea #440: an enum member value outside int64 is reported at the
     * LITERAL (line 4, col 9), in the range wording -- not "invalid enum
     * value" one token late. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        lex_parse_case("parser", "enum_value_over_max", &toks, &prog, &diag));
    TEST_ASSERT_EQUAL_STRING(
        "enum value 9223372036854775808 is out of range for int (64-bit)",
        diag.error_msg);
    TEST_ASSERT_EQUAL_UINT32(4, diag.error_line);
    TEST_ASSERT_EQUAL_UINT32(9, diag.error_col);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_sum_decl(void)
{
    /* `type Shape = Circle | Rect` -> a SUM_DECL whose items are the variant
     * IDENT nodes (each names an existing struct). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "sum_decl", &toks, &prog, NULL));
    /* The two struct decls come first, then the sum. */
    velo_ast_node_t *s = prog->items.items[2];
    TEST_ASSERT_EQUAL_INT(VELO_AST_SUM_DECL, s->kind);
    TEST_ASSERT_TRUE(lexeme_eq(s, "Shape"));
    TEST_ASSERT_EQUAL_size_t(2, s->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(s->items.items[0], "Circle"));
    TEST_ASSERT_TRUE(lexeme_eq(s->items.items[1], "Rect"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_set_literal(void)
{
    /* `{1, 2, 3}` (no colons) -> VELO_AST_SET; `{1: 2}` is still a DICT. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "set_literal_1", &toks, &prog, NULL));
    velo_ast_node_t *lit = prog->items.items[0]->b->items.items[0]->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_SET, lit->kind);
    TEST_ASSERT_EQUAL_size_t(3, lit->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* `{1: 2}` disambiguates to a DICT (the `:` after the first element). */
    velo_token_list_t t2;
    velo_ast_node_t *p2 = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "set_literal_2", &t2, &p2, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_AST_DICT,
                          p2->items.items[0]->b->items.items[0]->b->kind);
    velo_ast_free(p2);
    velo_token_list_destroy(&t2);
}

void
test_protocol(void)
{
    /* `protocol P:` with two method signatures: PROTOCOL_DECL, sigs in b, each
     * a bodyless TASK_DECL (b == NULL). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "protocol", &toks, &prog, NULL));
    velo_ast_node_t *pd = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_PROTOCOL_DECL, pd->kind);
    TEST_ASSERT_TRUE(lexeme_eq(pd, "Shape"));
    TEST_ASSERT_NOT_NULL(pd->b);
    TEST_ASSERT_EQUAL_size_t(2, pd->b->items.count);
    velo_ast_node_t *sig = pd->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, sig->kind);
    TEST_ASSERT_TRUE(lexeme_eq(sig, "area"));
    TEST_ASSERT_NULL(sig->b);                      /* a signature has no body */
    TEST_ASSERT_EQUAL_size_t(1, sig->items.count); /* self */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_task_flags_derived(void)
{
    /* The parser derives capability flags from what the body uses: `with
     * Domain()` / `spawn` set SPAWNS_TASKS|MESSAGING; a plain task gets none.
     */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "task_flags_derived_1", &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_UINT32(VELO_TASK_FLAG_SPAWNS_TASKS |
                                 VELO_TASK_FLAG_MESSAGING,
                             prog->items.items[0]->task_flags);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "task_flags_derived_2", &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_UINT32(0, prog->items.items[0]->task_flags);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_task_params_and_return_type(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "task_params_and_return_type",
                                     &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_size_t(2, task->items.count);
    velo_ast_node_t *pa = task->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_PARAM, pa->kind);
    TEST_ASSERT_TRUE(lexeme_eq(pa, "a"));
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, pa->a->kind);
    TEST_ASSERT_TRUE(lexeme_eq(pa->a, "int"));
    TEST_ASSERT_TRUE(lexeme_eq(task->items.items[1], "b"));
    TEST_ASSERT_NOT_NULL(task->a); /* return type */
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, task->a->kind);
    TEST_ASSERT_TRUE(lexeme_eq(task->a, "bool"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_task_return_type_none(void)
{
    /* `None` is a keyword (it doubles as the value literal), but in return-type
     * position it parses as an ordinary named type node with lexeme "None". */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "task_return_type_none", &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(task->a); /* return type present */
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, task->a->kind);
    TEST_ASSERT_TRUE(lexeme_eq(task->a, "None"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_async_task(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "async_task",
                                                       &toks, &prog, NULL));
    TEST_ASSERT_TRUE(prog->items.items[0]->flag); /* async */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_generic_type_args(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "generic_type_args", &toks, &prog, NULL));
    velo_ast_node_t *ty = prog->items.items[0]->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_TYPE, ty->kind);
    TEST_ASSERT_TRUE(lexeme_eq(ty, "List"));
    TEST_ASSERT_EQUAL_size_t(1, ty->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(ty->items.items[0], "float"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* ========================================================================== */
/* Statements                                                                 */
/* ========================================================================== */

void
test_let_and_compound_assign(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "let_and_compound_assign",
                                         &toks, &prog, NULL));
    velo_ast_node_t *block = prog->items.items[0]->b;
    TEST_ASSERT_EQUAL_size_t(2, block->items.count);

    velo_ast_node_t *let = block->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let->kind);
    TEST_ASSERT_TRUE(lexeme_eq(let, "total"));
    TEST_ASSERT_TRUE(lexeme_eq(let->a, "float")); /* type */
    TEST_ASSERT_EQUAL_INT(VELO_AST_FLOAT, let->b->kind);

    velo_ast_node_t *asn = block->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ASSIGN, asn->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_PLUSEQ, asn->op);
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, asn->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, asn->b->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_expression_precedence(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    /* a + b * c  ==>  (+ a (* b c)) */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "expression_precedence", &toks, &prog, NULL));
    velo_ast_node_t *ret = prog->items.items[0]->b->items.items[0];
    velo_ast_node_t *add = ret->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, add->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_PLUS, add->op);
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, add->a->kind); /* a */
    velo_ast_node_t *mul = add->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, mul->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_STAR, mul->op);
    TEST_ASSERT_TRUE(lexeme_eq(mul->a, "b"));
    TEST_ASSERT_TRUE(lexeme_eq(mul->b, "c"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #177: `a if c1 else b if c2 else d` is RIGHT-associative — the
 * second 'if' belongs to the first conditional's ELSE arm, never to an
 * already-closed 'else' of the first. */
void
test_cond_expr_right_associative(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser",
                                         "cond_expr_right_associative_chain",
                                         &toks, &prog, NULL));
    velo_ast_node_t *block = prog->items.items[0]->b;
    velo_ast_node_t *ret = block->items.items[block->items.count - 1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_RETURN, ret->kind);
    velo_ast_node_t *outer = ret->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_COND, outer->kind);
    TEST_ASSERT_TRUE(lexeme_eq(outer->a, "c1")); /* condition */
    TEST_ASSERT_TRUE(lexeme_eq(outer->b, "a"));  /* then */
    velo_ast_node_t *inner = outer->c; /* else -- nested VELO_AST_COND */
    TEST_ASSERT_EQUAL_INT(VELO_AST_COND, inner->kind);
    TEST_ASSERT_TRUE(lexeme_eq(inner->a, "c2"));
    TEST_ASSERT_TRUE(lexeme_eq(inner->b, "b"));
    TEST_ASSERT_TRUE(lexeme_eq(inner->c, "d"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #177: acceptance sweep over every context a conditional expression
 * must parse in without swallowing a NEIGHBOURING 'if' that belongs to a
 * different construct (a comprehension filter, a match guard) — see
 * parse_expr_nocond's doc (parser.c, DEC-TERN-2) for the trap this guards.
 * `cond_expr_missing_else_rejected` is the other half: at THIS precedence
 * level 'if' always demands an 'else', unlike a comprehension's bare
 * filter. */
void
test_cond_expr_parses(void)
{
    assert_parse_ok_case("parser", "cond_expr_precedence_vs_or_and_not");
    assert_parse_ok_case("parser",
                         "cond_expr_lambda_body_is_whole_conditional");
    assert_parse_ok_case("parser", "cond_expr_nested_in_call_arg");
    assert_parse_ok_case("parser",
                         "cond_expr_in_comprehension_element_and_filter");
    assert_parse_ok_case("parser", "cond_expr_comprehension_filter_alone");
    assert_parse_ok_case("parser", "cond_expr_in_match_guard");
    assert_parse_ok_case("parser", "cond_expr_in_fstring_hole");
    assert_parse_error_case("parser", "cond_expr_missing_else_rejected");
    assert_parse_error_case_msg("parser", "comp_tuple_target_twice_rejected",
                                "'a' is bound twice");
    assert_parse_error_case_msg("parser", "comp_tuple_target_nested_rejected",
                                "a nested target is not supported");
    assert_parse_error_case_msg("parser", "genexp_any_rejected",
                                "Python's lazy one never reaches");
    assert_parse_error_case_msg("parser", "genexp_other_callee_rejected",
                                "an argument only of sum, min, max, set");
    assert_parse_error_case_msg("parser", "genexp_keyword_rejected",
                                "must be the call's sole argument");
    assert_parse_error_case_msg("parser", "genexp_extra_arg_rejected",
                                "must be the call's sole argument");
    assert_parse_error_case_msg("parser", "genexp_trailing_comma_rejected",
                                "must be the call's sole argument");
    assert_parse_error_case_msg("parser", "genexp_second_arg_rejected",
                                "must be the call's sole argument");
    assert_parse_error_case_msg("parser", "comp_dict_multi_for_rejected",
                                "a dict comprehension takes one `for`");
    assert_parse_error_case_msg("parser", "comp_later_binder_filter_rejected",
                                "'y' is bound by a later `for`");
    assert_parse_error_case_msg("parser", "comp_later_binder_iterable_rejected",
                                "'z' is bound by a later `for`");
}

/* What the destructuring and chained-store desugar refuses (gitea #1269). */
void
test_unpack_refusals(void)
{
    assert_parse_error_case_msg("parser", "unpack_chain_mut_rejected",
                                "a chained assignment cannot declare");
    assert_parse_error_case_msg("parser", "unpack_chain_annotated_rejected",
                                "a chained assignment cannot declare");
    assert_parse_error_case_msg("parser", "unpack_target_call_rejected",
                                "an assignment target must be a name");
    assert_parse_error_case_msg("parser", "unpack_chain_target_call_rejected",
                                "an assignment target must be a name");
    assert_parse_error_case_msg("parser", "unpack_loop_nested_write_rejected",
                                "cannot change the loop variable 'a'");
    assert_parse_error_case_msg("parser",
                                "unpack_loop_nested_annotated_rejected",
                                "a destructuring loop target takes no "
                                "annotation");
    assert_parse_error_case_msg("parser",
                                "unpack_loop_nested_not_a_name_rejected",
                                "expected a loop variable");
    assert_parse_error_case_msg("parser", "unpack_star_twice_rejected",
                                "at most one starred target");
    assert_parse_error_case_msg("parser", "unpack_star_alone_rejected",
                                "a starred target must be in a target list");
    assert_parse_error_case_msg("parser", "unpack_star_nested_rejected",
                                "a starred target must be a name");
    assert_parse_error_case_msg("parser", "unpack_star_list_target_rejected",
                                "expected an expression but got STAR");
    assert_parse_error_case_msg("parser", "unpack_star_loop_target_rejected",
                                "expected a loop variable but got STAR");
}

void
test_call_and_division(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    /* total / len(data)  ==>  (/ total (call len data)) */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "call_and_division", &toks, &prog, NULL));
    velo_ast_node_t *div = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, div->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_SLASH, div->op);
    velo_ast_node_t *call = div->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->a, "len")); /* callee */
    TEST_ASSERT_EQUAL_size_t(1, call->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[0], "data"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_attr_and_index(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "attr_and_index", &toks, &prog, NULL));
    velo_ast_node_t *idx = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_INDEX, idx->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, idx->b->kind); /* [0] */
    velo_ast_node_t *attr = idx->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_ATTR, attr->kind);
    TEST_ASSERT_TRUE(lexeme_eq(attr, "field"));
    TEST_ASSERT_TRUE(lexeme_eq(attr->a, "obj"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_list_literal(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "list_literal",
                                                       &toks, &prog, NULL));
    velo_ast_node_t *lst = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_LIST, lst->kind);
    TEST_ASSERT_EQUAL_size_t(3, lst->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, lst->items.items[0]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_tuple_literal(void)
{
    /* `(a, b, c)` is a TUPLE; `(e)` is grouping (the inner expr); `(a,)` is a
     * one-tuple; `()` is an empty tuple. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "tuple_literal_1", &toks, &prog, NULL));
    velo_ast_node_t *tup = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_TUPLE, tup->kind);
    TEST_ASSERT_EQUAL_size_t(3, tup->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* `(e)` is grouping — the returned expr is the INT, not a tuple. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "tuple_literal_2", &toks, &prog, NULL));
    velo_ast_node_t *grp = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, grp->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* `(7,)` (trailing comma) is a one-tuple; `()` is an empty tuple. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "tuple_literal_3", &toks, &prog, NULL));
    velo_ast_node_t *one = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_TUPLE, one->kind);
    TEST_ASSERT_EQUAL_size_t(1, one->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "tuple_literal_4", &toks, &prog, NULL));
    velo_ast_node_t *empty = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_TUPLE, empty->kind);
    TEST_ASSERT_EQUAL_size_t(0, empty->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_for_loop(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "for_loop", &toks, &prog, NULL));
    velo_ast_node_t *fr = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_FOR, fr->kind);
    TEST_ASSERT_TRUE(lexeme_eq(fr, "val"));
    TEST_ASSERT_TRUE(lexeme_eq(fr->a, "float"));        /* loop var type */
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, fr->b->kind); /* iterable */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, fr->c->kind); /* body */
    TEST_ASSERT_EQUAL_size_t(1, fr->c->items.count);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_if_elif_else(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "if_elif_else",
                                                       &toks, &prog, NULL));
    velo_ast_node_t *iff = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_IF, iff->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, iff->a->kind); /* m == 0 */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, iff->b->kind);  /* then */
    /* elif chains as another VELO_AST_IF in c */
    velo_ast_node_t *elif = iff->c;
    TEST_ASSERT_EQUAL_INT(VELO_AST_IF, elif->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, elif->a->kind); /* n == 0 */
    /* else is a plain block in the elif's c */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, elif->c->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_if_without_else(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "if_without_else", &toks, &prog, NULL));
    velo_ast_node_t *iff = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_IF, iff->kind);
    TEST_ASSERT_NULL(iff->c); /* no else/elif */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_while_loop(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "while_loop",
                                                       &toks, &prog, NULL));
    velo_ast_node_t *wh = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WHILE, wh->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, wh->a->kind); /* condition */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, wh->b->kind);  /* body */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_boolean_operators_precedence(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    /* `a and b or not c` parses as `(a and b) or (not c)`. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "boolean_operators_precedence",
                                     &toks, &prog, NULL));
    velo_ast_node_t *e = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, e->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_KW_OR, e->op); /* or is the root */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, e->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_KW_AND, e->a->op); /* left = a and b */
    TEST_ASSERT_EQUAL_INT(VELO_AST_UNARY, e->b->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_KW_NOT, e->b->op); /* right = not c */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_sleep_statement(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "sleep_statement", &toks, &prog, NULL));
    velo_ast_node_t *slp = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_SLEEP, slp->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_DURATION, slp->a->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_with_domain_and_spawn(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "with_domain_and_spawn", &toks, &prog, NULL));
    velo_ast_node_t *w = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WITH, w->kind);
    TEST_ASSERT_TRUE(lexeme_eq(w, "d")); /* domain var name */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, w->b->kind);
    /* A bare spawn is a spawn-expression used for effect: an EXPR_STMT wrapping
     * the SPAWN (the spawn now yields a future the statement discards). */
    velo_ast_node_t *stmt = w->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_EXPR_STMT, stmt->kind);
    velo_ast_node_t *sp = stmt->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_SPAWN, sp->kind);
    TEST_ASSERT_TRUE(lexeme_eq(sp, "d")); /* inside domain name */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, sp->a->kind);
    TEST_ASSERT_TRUE(lexeme_eq(sp->a->a, "worker")); /* callee */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_spawn_bind_and_await(void)
{
    /* `a = spawn f() inside d` binds a future; `x: int = await a` reads it. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "spawn_bind_and_await", &toks, &prog, NULL));
    velo_ast_node_t *w = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WITH, w->kind);
    /* stmt 0: ASSIGN a = SPAWN */
    velo_ast_node_t *bind = w->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ASSIGN, bind->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_SPAWN, bind->b->kind);
    /* stmt 1: LET x = AWAIT a */
    velo_ast_node_t *let = w->b->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_AWAIT, let->b->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, let->b->a->kind); /* await a */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_select_case_and_timeout(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "select_case_and_timeout",
                                         &toks, &prog, NULL));
    velo_ast_node_t *w = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WITH, w->kind);
    velo_ast_node_t *sel = w->b->items.items[1]; /* after the spawn */
    TEST_ASSERT_EQUAL_INT(VELO_AST_SELECT, sel->kind);
    TEST_ASSERT_EQUAL_INT(2, (int)sel->items.count);
    /* arm 0: case x = await a */
    velo_ast_node_t *c0 = sel->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_CASE, c0->kind);
    TEST_ASSERT_TRUE(lexeme_eq(c0, "x"));               /* bind name */
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, c0->a->kind); /* the future */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, c0->b->kind); /* body */
    /* arm 1: timeout 10ms */
    velo_ast_node_t *c1 = sel->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TIMEOUT, c1->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_DURATION, c1->a->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_select_readable_arm(void)
{
    /* gitea #461: a READABLE arm (handle in a, body in b, no bind name)
     * beside a future arm whose capture is NAMED `readable` — the word is
     * contextual, recognised only before `(`. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "select_readable_arm", &toks, &prog, NULL));
    velo_ast_node_t *w = prog->items.items[0]->b->items.items[0];
    velo_ast_node_t *sel = w->b->items.items[1]; /* after the spawn */
    TEST_ASSERT_EQUAL_INT(VELO_AST_SELECT, sel->kind);
    TEST_ASSERT_EQUAL_INT(3, (int)sel->items.count);
    velo_ast_node_t *r0 = sel->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_READABLE, r0->kind);
    TEST_ASSERT_EQUAL_UINT32(0, r0->text_len); /* binds nothing */
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, r0->a->kind);
    TEST_ASSERT_TRUE(lexeme_eq(r0->a, "s"));
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, r0->b->kind);
    velo_ast_node_t *c1 = sel->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_CASE, c1->kind);
    TEST_ASSERT_TRUE(lexeme_eq(c1, "readable")); /* the capture's name */
    TEST_ASSERT_EQUAL_INT(VELO_AST_TIMEOUT, sel->items.items[2]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_select_readable_only(void)
{
    /* A readable arm alone is a case: the select waits on the socket. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "select_readable_only", &toks, &prog, NULL));
    velo_ast_node_t *sel = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_SELECT, sel->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_READABLE, sel->items.items[0]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_error_select_two_readables(void)
{
    /* DEC-461-2: at most one readable arm per select. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = lex_parse_case(
        "parser", "error_select_two_readables", &toks, &prog, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_struct(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "struct", &toks, &prog, NULL));
    velo_ast_node_t *st = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, st->kind);
    TEST_ASSERT_TRUE(lexeme_eq(st, "User"));
    TEST_ASSERT_EQUAL_size_t(2, st->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_FIELD, st->items.items[0]->kind);
    TEST_ASSERT_TRUE(lexeme_eq(st->items.items[0], "id"));
    TEST_ASSERT_TRUE(lexeme_eq(st->items.items[0]->a, "int"));
    TEST_ASSERT_TRUE(lexeme_eq(st->items.items[1], "name"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_compute_average_full(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "compute_average_full", &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_size_t(1, prog->items.count);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_TRUE(lexeme_eq(task, "compute_average"));
    TEST_ASSERT_EQUAL_size_t(3, task->b->items.count); /* let, for, return */

    /* Dump smoke test: produces non-empty output, no crash. */
    FILE *tmp = tmpfile();
    if (tmp != NULL) {
        velo_ast_dump(prog, tmp);
        TEST_ASSERT_GREATER_THAN(0, ftell(tmp));
        fclose(tmp);
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_operator_precedence_and_assoc(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    /* 1 | 2 & 3 ** 2  ->  1 | (2 & (3 ** 2)): | loosest, & tighter, **
     * tightest;
     * ** is right-associative so its own nesting is on the right. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "operator_precedence_and_assoc",
                                     &toks, &prog, NULL));
    velo_ast_node_t *bor = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, bor->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_PIPE, bor->op);
    velo_ast_node_t *band = bor->b; /* 2 & (3 ** 2 ** 1) */
    TEST_ASSERT_EQUAL_INT(VELO_TOK_AMP, band->op);
    velo_ast_node_t *pow1 = band->b; /* 3 ** (2 ** 1) */
    TEST_ASSERT_EQUAL_INT(VELO_TOK_STARSTAR, pow1->op);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, pow1->b->kind); /* right-assoc */
    TEST_ASSERT_EQUAL_INT(VELO_TOK_STARSTAR, pow1->b->op);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* ---- gitea #637: a flat operator chain is walked in a loop ----------------
 */

/* `return <chain of @p n terms>` in a one-task program. The caller frees
 * @p toks and @p prog; returns the parse code. */
static velo_error_code_t
parse_chain_program(size_t n, const char *term, const char *op,
                    velo_token_list_t *toks, velo_ast_node_t **prog,
                    velo_parse_diag_t *diag)
{
    const char *head = "\"\"\"m\"\"\"\n\n\ntask main() -> int:\n    "
                       "\"\"\"d\"\"\"\n    return ";
    size_t tl = strlen(term), ol = strlen(op);
    size_t cap = strlen(head) + n * (tl + ol + 2) + 8;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t at = (size_t)snprintf(src, cap, "%s", head);
    for (size_t i = 0; i < n; i++) {
        if (i > 0) {
            at += (size_t)snprintf(src + at, cap - at, " %s ", op);
        }
        at += (size_t)snprintf(src + at, cap - at, "%s", term);
    }
    snprintf(src + at, cap - at, "\n");
    velo_error_code_t rc = lex_parse(src, toks, prog, diag);
    free(src);
    return rc;
}

/* The chain's top: the RETURN's operand of the one task. */
static velo_ast_node_t *
chain_top_of(velo_ast_node_t *prog)
{
    return prog->items.items[0]->b->items.items[0]->a;
}

/* The recursive reference order the generic walkers visit in. */
typedef struct {
    const velo_ast_node_t **v;
    size_t n;
} order_t;

static void
ref_preorder(const velo_ast_node_t *n, order_t *o)
{
    if (n == NULL) {
        return;
    }
    o->v[o->n++] = n;
    ref_preorder(n->a, o);
    ref_preorder(n->b, o);
    ref_preorder(n->c, o);
    for (size_t i = 0; i < n->items.count; i++) {
        ref_preorder(n->items.items[i], o);
    }
}

static velo_ast_visit_t
collect_visit(const velo_ast_node_t *n, void *ctx)
{
    order_t *o = (order_t *)ctx;
    o->v[o->n++] = n;
    return VELO_AST_VISIT_DESCEND;
}

void
test_chain_helpers_match_the_recursion_order(void)
{
    /* A short mixed chain: calls (items), a nested right operand, an `and`. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse("\"\"\"m\"\"\"\n\n\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return 1 + f(2, 3) - (4 * 5) + g(6) + 7\n",
                  &toks, &prog, NULL));
    const velo_ast_node_t *top = chain_top_of(prog);
    TEST_ASSERT_TRUE(velo_ast_is_chain(top));

    /* spine_collect: top first, each next one the previous node's `a`. */
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    TEST_ASSERT_TRUE(velo_ast_spine_collect(top, &spine, &ns));
    TEST_ASSERT_EQUAL_UINT(4, ns);
    TEST_ASSERT_EQUAL_PTR(top, spine[0]);
    for (size_t i = 0; i + 1 < ns; i++) {
        TEST_ASSERT_EQUAL_PTR(spine[i]->a, spine[i + 1]);
    }
    TEST_ASSERT_NOT_EQUAL_INT(VELO_AST_BINARY, spine[ns - 1]->a->kind);
    free((void *)spine);

    /* visit == the recursive pre-order, node for node. */
    const velo_ast_node_t *want[64];
    const velo_ast_node_t *got[64];
    order_t ow = {want, 0};
    order_t og = {got, 0};
    ref_preorder(top, &ow);
    TEST_ASSERT_FALSE(velo_ast_visit(top, collect_visit, &og));
    TEST_ASSERT_EQUAL_UINT(ow.n, og.n);
    for (size_t i = 0; i < ow.n; i++) {
        TEST_ASSERT_EQUAL_PTR(want[i], got[i]);
    }

    /* chain_children == the recursion's children with the spine's own `a`
     * links dropped: the leftmost operand, then b / c / items bottom-up. */
    const velo_ast_node_t **kids = NULL;
    size_t nk = 0;
    TEST_ASSERT_TRUE(velo_ast_chain_children(top, &kids, &nk));
    TEST_ASSERT_EQUAL_PTR(kids[0], top->a->a->a->a); /* the leftmost `1` */
    TEST_ASSERT_EQUAL_PTR(kids[1], top->a->a->a->b); /* bottom node's b */
    TEST_ASSERT_EQUAL_PTR(kids[nk - 2], top->b);     /* the top node's b ... */
    TEST_ASSERT_NULL(kids[nk - 1]);                  /* ... then its (NULL) c */
    free((void *)kids);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The recursion velo_ast_visit_ex mirrors with both extra slots on: a, b, c,
 * result_type, items, metas. */
static void
ref_preorder_ex(const velo_ast_node_t *n, order_t *o)
{
    if (n == NULL) {
        return;
    }
    o->v[o->n++] = n;
    ref_preorder_ex(n->a, o);
    ref_preorder_ex(n->b, o);
    ref_preorder_ex(n->c, o);
    ref_preorder_ex(n->result_type, o);
    for (size_t i = 0; i < n->items.count; i++) {
        ref_preorder_ex(n->items.items[i], o);
    }
    for (size_t i = 0; i < n->metas.count; i++) {
        ref_preorder_ex(n->metas.items[i], o);
    }
}

/* Skips the subtree under `skip`, stops at `stop`. */
typedef struct {
    order_t o;
    const velo_ast_node_t *skip;
    const velo_ast_node_t *stop;
} prune_order_t;

static velo_ast_visit_t
prune_visit(const velo_ast_node_t *n, void *ctx)
{
    prune_order_t *p = (prune_order_t *)ctx;
    if (n == p->stop) {
        return VELO_AST_VISIT_STOP;
    }
    p->o.v[p->o.n++] = n;
    return n == p->skip ? VELO_AST_VISIT_SKIP : VELO_AST_VISIT_DESCEND;
}

/* A velo_ast_walk that queues b before a (a walker's own choice of order)
 * and tags each child with its depth. */
typedef struct {
    order_t o;
    uintptr_t tags[128];
    const velo_ast_node_t *stop;
} walk_order_t;

static void
reversed_walk(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
              void *ctx)
{
    walk_order_t *wo = (walk_order_t *)ctx;
    wo->tags[wo->o.n] = tag;
    wo->o.v[wo->o.n++] = n;
    if (n == wo->stop) {
        velo_ast_walk_stop(w);
        velo_ast_walk_push(w, n->a, tag + 1); /* dropped: the walk ended */
        return;
    }
    velo_ast_walk_push(w, n->b, tag + 1);
    velo_ast_walk_push(w, n->a, tag + 1);
    velo_ast_walk_push(w, n->c, tag + 1);
    for (size_t i = 0; i < n->items.count; i++) {
        velo_ast_walk_push(w, n->items.items[i], tag + 1);
    }
}

static void
ref_reversed(const velo_ast_node_t *n, uintptr_t depth, walk_order_t *wo)
{
    if (n == NULL) {
        return;
    }
    wo->tags[wo->o.n] = depth;
    wo->o.v[wo->o.n++] = n;
    ref_reversed(n->b, depth + 1, wo);
    ref_reversed(n->a, depth + 1, wo);
    ref_reversed(n->c, depth + 1, wo);
    for (size_t i = 0; i < n->items.count; i++) {
        ref_reversed(n->items.items[i], depth + 1, wo);
    }
}

/* Replaces the node `target` in its slot with `repl`, then visits on. */
typedef struct {
    order_t o;
    const velo_ast_node_t *target;
    velo_ast_node_t *repl;
    velo_ast_visit_t after;
} slot_swap_t;

static velo_ast_visit_t
slot_swap_visit(velo_ast_node_t **slot, void *ctx)
{
    slot_swap_t *s = (slot_swap_t *)ctx;
    if (*slot == s->target) {
        velo_ast_free(*slot);
        *slot = s->repl;
        s->target = NULL;
        return s->after;
    }
    s->o.v[s->o.n++] = *slot;
    return VELO_AST_VISIT_DESCEND;
}

void
test_walk_helpers_order_skip_stop_and_slots(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse(
            "\"\"\"m\"\"\"\n\n\n@derive[str]\nstruct P:\n    \"\"\"p\"\"\"\n"
            "    x: int\n\n\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
            "    return 1 + f(2, 3) - (4 * 5) + g(6) + 7\n"
            "    out: Array[I64] = parallel for k in range(4):\n"
            "        k * 2\n",
            &toks, &prog, NULL));
    const velo_ast_node_t *task = prog->items.items[1];
    const velo_ast_node_t *pfor = NULL;
    for (size_t i = 0; i < task->b->items.count; i++) {
        if (task->b->items.items[i]->result_type != NULL) {
            pfor = task->b->items.items[i];
        }
    }
    TEST_ASSERT_NOT_NULL(pfor);
    TEST_ASSERT_TRUE(prog->items.items[0]->metas.count > 0);
    const velo_ast_node_t *top = task->b->items.items[0]->a;
    TEST_ASSERT_TRUE(velo_ast_is_chain(top));

    /* visit_ex with both flags == the recursion over every slot, in its
     * order; plain visit never enters result_type or metas. */
    const velo_ast_node_t *want[128];
    const velo_ast_node_t *got[128];
    order_t ow = {want, 0};
    order_t og = {got, 0};
    ref_preorder_ex(prog, &ow);
    TEST_ASSERT_FALSE(velo_ast_visit_ex(
        prog, VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS, collect_visit,
        &og));
    TEST_ASSERT_EQUAL_UINT(ow.n, og.n);
    for (size_t i = 0; i < ow.n; i++) {
        TEST_ASSERT_EQUAL_PTR(want[i], got[i]);
    }
    order_t plain = {got, 0};
    TEST_ASSERT_FALSE(velo_ast_visit(prog, collect_visit, &plain));
    for (size_t i = 0; i < plain.n; i++) {
        TEST_ASSERT_TRUE(got[i] != pfor->result_type);
    }
    TEST_ASSERT_TRUE(plain.n < ow.n);

    /* SKIP prunes one subtree and the walk goes on; STOP ends it and is the
     * only `true`. */
    ow.n = 0;
    ref_preorder(top, &ow);
    prune_order_t pr = {{got, 0}, top->a, NULL};
    TEST_ASSERT_FALSE(velo_ast_visit(top, prune_visit, &pr));
    TEST_ASSERT_EQUAL_PTR(top, got[0]);
    TEST_ASSERT_EQUAL_PTR(top->a, got[1]);
    TEST_ASSERT_EQUAL_PTR(top->b, got[2]); /* top->a's subtree was skipped */
    prune_order_t ps = {{got, 0}, NULL, top->b};
    TEST_ASSERT_TRUE(velo_ast_visit(top, prune_visit, &ps));
    TEST_ASSERT_EQUAL_UINT(ow.n - 1, ps.o.n); /* everything before top->b */

    /* velo_ast_walk: the walker's own child order, each child's own tag. */
    walk_order_t ref = {{want, 0}, {0}, NULL};
    walk_order_t wk = {{got, 0}, {0}, NULL};
    ref_reversed(top, 7, &ref);
    TEST_ASSERT_FALSE(velo_ast_walk(top, 7, reversed_walk, &wk));
    TEST_ASSERT_EQUAL_UINT(ref.o.n, wk.o.n);
    for (size_t i = 0; i < ref.o.n; i++) {
        TEST_ASSERT_EQUAL_PTR(want[i], got[i]);
        TEST_ASSERT_EQUAL_UINT(ref.tags[i], wk.tags[i]);
    }
    walk_order_t ws = {{got, 0}, {0}, top->a};
    TEST_ASSERT_TRUE(velo_ast_walk(top, 0, reversed_walk, &ws));
    TEST_ASSERT_EQUAL_PTR(top->a, got[ws.o.n - 1]); /* nothing after it */

    /* visit_slots: a replaced node lands in the tree; SKIP leaves the
     * replacement unwalked, DESCEND walks into it. */
    velo_ast_node_t *chain = task->b->items.items[0]->a;
    velo_ast_node_t *call = chain->a->b; /* `g(6)` */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    slot_swap_t sk = {
        {got, 0}, call, velo_ast_clone(call), VELO_AST_VISIT_SKIP};
    velo_ast_node_t *repl = sk.repl;
    TEST_ASSERT_FALSE(velo_ast_visit_slots(&chain, slot_swap_visit, &sk));
    TEST_ASSERT_EQUAL_PTR(repl, chain->a->b);
    for (size_t i = 0; i < sk.o.n; i++) {
        TEST_ASSERT_TRUE(got[i] != repl && got[i] != repl->items.items[0]);
    }
    slot_swap_t sd = {
        {got, 0}, repl, velo_ast_clone(repl), VELO_AST_VISIT_DESCEND};
    velo_ast_node_t *repl2 = sd.repl;
    TEST_ASSERT_FALSE(velo_ast_visit_slots(&chain, slot_swap_visit, &sd));
    TEST_ASSERT_EQUAL_PTR(repl2, chain->a->b);
    bool saw_kid = false;
    for (size_t i = 0; i < sd.o.n; i++) {
        saw_kid = saw_kid || got[i] == repl2->items.items[0];
    }
    TEST_ASSERT_TRUE(saw_kid);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The deep-chain work: scan, clone, free. Split out so it can run on a SMALL
 * stack (below): a walk that recursed down the 20,000-node spine would need
 * megabytes, an iterative one a few frames. */
typedef struct {
    velo_ast_node_t *prog;
    size_t spine; /* operators in the chain */
    bool ok;
} deep_job_t;

static void
count_walk(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
           void *ctx)
{
    ++*(size_t *)ctx;
    velo_ast_walk_push_children(w, n, tag);
}

static velo_ast_visit_t
count_slot_visit(velo_ast_node_t **slot, void *ctx)
{
    (void)slot;
    ++*(size_t *)ctx;
    return VELO_AST_VISIT_DESCEND;
}

static void
deep_chain_job(deep_job_t *j)
{
    const velo_ast_node_t *top = j->prog->items.items[0]->b->items.items[0]->a;
    bool ok = !velo_ast_spine_longer_than(top, j->spine) &&
              velo_ast_spine_longer_than(top, j->spine - 1) &&
              velo_ast_depth_exceeds(j->prog, 1024) &&
              !velo_ast_depth_exceeds(j->prog, j->spine + 100);
    /* the native backend's measure: a spine longer than `charged` is free,
     * a shorter one costs a level a link */
    ok = ok && !velo_ast_nesting_exceeds(j->prog, 64, 64) &&
         velo_ast_nesting_exceeds(j->prog, 1024, j->spine);
    /* the one-pass fold of every spine node: `1 + 1 + ...` folds whole */
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    int64_t folded = 0;
    bool wrapped = true;
    ok = ok && velo_ast_spine_collect(top, &spine, &ns) && ns == j->spine &&
         velo_ast_fold_spine_prefix(spine, ns, &folded, &wrapped) == 0 &&
         folded == (int64_t)j->spine + 1 && !wrapped;
    free((void *)spine);
    size_t walked = 0;
    size_t slotted = 0;
    ok = ok && !velo_ast_walk(j->prog, 0, count_walk, &walked) &&
         !velo_ast_visit_slots(&j->prog, count_slot_visit, &slotted) &&
         walked == slotted && walked > 2 * j->spine;
    /* clone: an independent copy of the whole chain, then freed */
    velo_ast_node_t *copy = velo_ast_clone(j->prog->items.items[0]);
    ok = ok && copy != NULL;
    if (copy != NULL) {
        const velo_ast_node_t *ctop = copy->b->items.items[0]->a;
        ok = ok && ctop != top && !velo_ast_spine_longer_than(ctop, j->spine) &&
             velo_ast_spine_longer_than(ctop, j->spine - 1);
        velo_ast_free(copy);
    }
    velo_ast_free(j->prog);
    j->prog = NULL;
    j->ok = ok;
}

#ifndef _WIN32
static void *
deep_chain_thread(void *arg)
{
    deep_chain_job(arg);
    return NULL;
}
#endif

void
test_chain_deep_free_clone_and_scan(void)
{
    /* 20,000 terms, with the clone / free / scan run on a 256 KiB stack
     * (POSIX): a recursive walk of this spine needs several MB, an iterative
     * one O(1), so a regression is a crash, not a slow pass. */
    enum { TERMS = 20000 };
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, parse_chain_program(TERMS, "1", "+", &toks, &prog, NULL));
    deep_job_t job = {.prog = prog, .spine = TERMS - 1, .ok = false};
#ifndef _WIN32
    pthread_attr_t attr;
    TEST_ASSERT_EQUAL_INT(0, pthread_attr_init(&attr));
    TEST_ASSERT_EQUAL_INT(0,
                          pthread_attr_setstacksize(&attr, (size_t)256 * 1024));
    pthread_t th;
    TEST_ASSERT_EQUAL_INT(0,
                          pthread_create(&th, &attr, deep_chain_thread, &job));
    TEST_ASSERT_EQUAL_INT(0, pthread_join(th, NULL));
    pthread_attr_destroy(&attr);
#else
    deep_chain_job(&job);
#endif
    TEST_ASSERT_TRUE(job.ok);
    velo_token_list_destroy(&toks);
}

void
test_chain_limit_is_its_own_budget(void)
{
    /* A chain does not count on the 256-level nesting budget: 5,000 terms
     * parse (and a chain under 200 parens is fine too), while the chain's
     * own limit (VELO_LANG_MAX_CHAIN operators) is an error naming it. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, parse_chain_program(5000, "1", "+", &toks, &prog, &diag));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          parse_chain_program(VELO_LANG_MAX_CHAIN + 1, "1", "+",
                                              &toks, &prog, &diag));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    prog = NULL;
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              parse_chain_program(VELO_LANG_MAX_CHAIN + 2, "1",
                                                  "+", &toks, &prog, &diag));
    TEST_ASSERT_NULL(prog);
    TEST_ASSERT_NOT_NULL(strstr(diag.error_msg, "expression too deep"));
    velo_token_list_destroy(&toks);
}

void
test_fstring_desugars_to_concat(void)
{
    /* `f"a{x}b"` becomes the concat `("a" + str(x) + "b")` — a BINARY '+' whose
     * right operand is a str() call. The desugar sub-token-list is owned by the
     * program (freed by velo_ast_free without leaks, checked under valgrind).
     */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "fstring_desugars_to_concat",
                                         &toks, &prog, NULL));
    TEST_ASSERT_GREATER_THAN(0, prog->naux_tokens); /* aux owned by program */
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *let_s = task->b->items.items[1]; /* s: str = f"a{x}b" */
    /* Left-associative concat: (("a" + str(x)) + "b"). */
    velo_ast_node_t *rhs = let_s->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_PLUS, rhs->op);
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, rhs->b->kind);  /* … + "b" */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->a->kind);  /* "a" + str(x) */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, rhs->a->b->kind); /* str(x) */
    TEST_ASSERT_TRUE(lexeme_eq(rhs->a->b->a, "str"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_fstring_format_spec_desugars(void)
{
    /* `f"{x:.2f}"` — a hole with a top-level ':' — desugars to a call
     * `format(x, ".2f")` rather than `str(x)` (gitea #64 slice 1). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "fstring_format_spec_desugars",
                                     &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *ret = task->b->items.items[1]; /* return f"{x:.2f}" */
    TEST_ASSERT_EQUAL_INT(VELO_AST_RETURN, ret->kind);
    velo_ast_node_t *concat = ret->a; /* ("" + format(x, ".2f") + "") */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, concat->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, concat->a->kind);
    velo_ast_node_t *call = concat->a->b; /* format(x, ".2f") */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->a, "format"));
    TEST_ASSERT_EQUAL_size_t(2, call->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[0], "x"));
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, call->items.items[1]->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[1], "\".2f\""));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_fstring_self_doc_desugars(void)
{
    /* `f"{x=}"` (gitea #64 slice 2, DEC-64-3) desugars to `"x=" + str(x)`:
     * the label is a STRING literal carrying the hole's own raw source text
     * (here just "x") plus a literal '='. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "fstring_self_doc_desugars",
                                         &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *let_s = task->b->items.items[1]; /* s: str = f"{x=}" */
    velo_ast_node_t *rhs = let_s->b; /* (("x=" + str(x)) + "") */
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, rhs->a->a->kind); /* the label */
    TEST_ASSERT_TRUE(lexeme_eq(rhs->a->a, "\"x=\""));
    velo_ast_node_t *call = rhs->a->b; /* str(x) */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->a, "str"));
    TEST_ASSERT_EQUAL_size_t(1, call->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[0], "x"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_fstring_self_doc_with_spec_desugars(void)
{
    /* `f"{x=:.2f}"` combines both slice-2 features: the label is captured
     * before the `=`, and the value goes through format(), not str(). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser",
                                         "fstring_self_doc_with_spec_desugars",
                                         &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *ret = task->b->items.items[1]; /* return f"{x=:.2f}" */
    velo_ast_node_t *rhs = ret->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, rhs->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, rhs->a->a->kind); /* the label */
    TEST_ASSERT_TRUE(lexeme_eq(rhs->a->a, "\"x=\""));
    velo_ast_node_t *call = rhs->a->b; /* format(x, ".2f") */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->a, "format"));
    TEST_ASSERT_EQUAL_size_t(2, call->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[0], "x"));
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, call->items.items[1]->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->items.items[1], "\".2f\""));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_fstring_scanner_nested_braces(void)
{
    /* `f"{ {1:2} }"` — a hole containing its OWN nested braces (a dict
     * literal). The naive first-'}' scanner this replaces (DEC-64-5) matched
     * the dict's closing '}', not the hole's; the nesting-aware scanner finds
     * the real end and str()'s sole argument parses as the whole dict
     * literal. Whether `str(dict)` type-checks is a different question (it
     * does not, VELO_NAT_ARG_STRABLE excludes dict) — this pins the PARSE. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "fstring_scanner_nested_braces",
                                     &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *ret = task->b->items.items[0]; /* return f"{ {1:2} }" */
    velo_ast_node_t *concat = ret->a;
    velo_ast_node_t *call = concat->a->b; /* str({1: 2}) */
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_TRUE(lexeme_eq(call->a, "str"));
    TEST_ASSERT_EQUAL_size_t(1, call->items.count);
    velo_ast_node_t *dict = call->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_DICT, dict->kind);
    TEST_ASSERT_EQUAL_size_t(2, dict->items.count); /* key 1, value 2 */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* ========================================================================== */
/* Errors                                                                     */
/* ========================================================================== */

void
test_error_const_decl(void)
{
    /* A const's value is now a constant EXPRESSION (`2 + 3` is legal), so the
     * grammar only insists there BE a value — an `=` with nothing after it is
     * a parse error. Whether the expression is genuinely constant is the
     * checker's job (require_const_expr), tested in test_lang_typecheck. */
    assert_parse_error_case("parser", "error_const_missing_value");
    /* And the type is required. A const is a module's exported surface; its
     * type should be readable without evaluating its initializer. */
    assert_parse_error_case("parser", "error_const_needs_a_type");
}

void
test_error_fstring_malformed(void)
{
    assert_parse_error_case("parser",
                            "error_fstring_malformed_1"); /* unterminated */
    assert_parse_error_case("parser",
                            "error_fstring_malformed_2"); /* empty hole */
    assert_parse_error_case("parser",
                            "error_fstring_malformed_3"); /* unmatched } */
}

void
test_error_fstring_bang_conversion(void)
{
    /* `f"{x!r}"` / `f"{x!s}"` (gitea #64 DEC-64-4): today's silent misparse
     * becomes a clean, honest rejection instead — asserted by MESSAGE, not
     * just by error code: without the scanner's bang-conversion detection,
     * this hole is still rejected (the sub-parse of `x!r` fails on its own,
     * a generic "invalid f-string interpolation"), which would let the whole
     * DEC-64-4 contribution go untested under a code-only assertion (a
     * review caught this — planted by reverting just the scanner's `!`
     * check and confirming both cases still "pass" on error code alone). */
    assert_parse_error_case_msg("parser", "error_fstring_bang_conversion_r",
                                "conversion flags");
    assert_parse_error_case_msg("parser", "error_fstring_bang_conversion_s",
                                "conversion flags");
}

void
test_error_fstring_nested_spec(void)
{
    /* `f"{x:{w}}"` — a nested hole inside a format spec — is v1-forbidden
     * (DEC-64-2/§6.1), rejected rather than mis-parsed as a dict literal.
     * By MESSAGE (see test_error_fstring_bang_conversion's doc): without the
     * scanner's spec-mode '{' check, this still fails, just as a generic
     * "unmatched '}' in f-string". */
    assert_parse_error_case_msg("parser", "error_fstring_nested_spec",
                                "nested '{'");
}

void
test_error_kwonly_bad_star(void)
{
    /* A bare `*` with no parameter following it is a parse error. */
    assert_parse_error_case("parser", "error_kwonly_bad_star_1");
    /* A duplicate bare `*` separator is a parse error. */
    assert_parse_error_case("parser", "error_kwonly_bad_star_2");
}

void
test_error_oneline_nested_block(void)
{
    /* A one-line suite (`if x: <stmt>`) body must be a SIMPLE statement; a
     * nested compound (`if x: while y: …`) is a parse error rather than a
     * dangling-else block, matching Python. */
    assert_parse_error_case("parser", "error_oneline_nested_block");
    /* A generic task and a generic generator may be fallible (gitea
     * #1284): the case is kept as an acceptance, the one place that says the
     * fence is gone on purpose. Defer-INSIDE-defer is no longer a parse fence
     * (gitea #740): the parser accepts it and the CHECKER refuses a top-level
     * one (pinned in test_lang_typecheck: defer_in_defer_top_level). */
    assert_parse_ok_case("parser", "error_eu_generic_fallible");
    assert_parse_ok_case("parser", "error_eu_nested_defer");
    /* A GENERATOR CAN NOW BE FALLIBLE (FALLIBLE-GEN slice 1), so the case
     * that pinned that fence flips from a rejection to an ACCEPTANCE. Kept
     * rather than deleted: it is the one place that says the fence is gone
     * on purpose, and cases_registered requires it stay named. */
    assert_parse_ok_case("parser", "error_eu_yields_fallible");
    /* The removal (error-model slice 4): the old exception surface is a
     * parse error naming both replacements and the doc, pinned WHOLE so a
     * message outgrowing the diagnostic buffer (truncation) fails here. */
    assert_parse_error_case_msg(
        "parser", "error_removed_try",
        "try/except/finally was removed: fault(msg) for a fatal error, "
        "'-> T ! E' with fail/!/match for a recoverable one, defer for "
        "cleanup (docs/lang/error-model.md)");
    assert_parse_error_case_msg(
        "parser", "error_removed_raise",
        "'raise' was removed: fault(msg) for a fatal error, '-> T ! E' with "
        "fail/!/match for a recoverable one (docs/lang/error-model.md)");
    /* The naming freeze's bool tombstones (naming.md R1). The PATTERN case
     * is the one that matters: as an IDENT a stale `case true:` silently
     * captured (both backends agreed on the wrong answer — parity-blind by
     * construction), so the spellings are token-kind tombstones that fail
     * in every position. */
    assert_parse_error_case("parser", "error_renamed_bool_expr");
    assert_parse_error_case("parser", "error_renamed_bool_pattern");
}

void
test_oneline_sleep_ok(void)
{
    /* `time.sleep(<expr>)` is a SIMPLE statement (no colon, no block), so it is
     * a valid one-line body — it must NOT be mistaken for a block-opener. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    velo_error_code_t rc =
        lex_parse_case("parser", "oneline_sleep", &toks, &prog, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_error_select_two_timeouts(void)
{
    /* A select may have at most one timeout arm. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = lex_parse_case("parser", "error_select_two_timeouts",
                                          &toks, &prog, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_error_select_only_timeout(void)
{
    /* A `timeout`-only select has no case to wait on, so it is a parse error —
     * the guard counts CASE arms, and a timeout arm is an item too, which is
     * why counting items let this through. Left admitted it parked the task on
     * its mailbox forever: a hang in `main`, and a free-at-park (measured under
     * ASan as a heap-use-after-free) in a spawned task, since a nursery child's
     * only reference is the ready queue's and BLOCKED_RECEIVE drops it. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = lex_parse_case("parser", "error_select_only_timeout",
                                          &toks, &prog, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_error_missing_colon(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    velo_error_code_t rc =
        lex_parse_case("parser", "error_missing_colon", &toks, &prog, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    TEST_ASSERT_EQUAL_UINT(1, diag.error_line);
    velo_token_list_destroy(&toks);
}

void
test_error_unexpected_toplevel(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    velo_error_code_t rc = lex_parse_case("parser", "error_unexpected_toplevel",
                                          &toks, &prog, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_error_bad_expression(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    velo_error_code_t rc =
        lex_parse_case("parser", "error_bad_expression", &toks, &prog, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED, rc);
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_lex_error_propagates(void)
{
    /* A 3-space indent is a lexing error; velo_parse must surface it. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag;
    velo_error_code_t rc =
        lex_parse_case("parser", "lex_error_propagates", &toks, &prog, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_INDENT, rc);
    TEST_ASSERT_NULL(prog);
    TEST_ASSERT_EQUAL_UINT(2, diag.error_line);
    velo_token_list_destroy(&toks);
}

void
test_null_args_rejected(void)
{
    velo_ast_node_t *prog = NULL;
    velo_token_list_t toks;
    velo_lexer_run("task f():\n    return 0\n", 21, &toks);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_parse(NULL, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_parse(&toks, NULL, NULL));
    velo_token_list_destroy(&toks);
}

void
test_generic_type_params(void)
{
    /* `task f[T, U](...)` and `struct Box[T]:` store the type-param IDENTs in
     * the decl's `c` container; a non-generic decl leaves c NULL. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "generic_type_params", &toks, &prog, NULL));
    velo_ast_node_t *box = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, box->kind);
    TEST_ASSERT_NOT_NULL(box->c); /* the type-param container */
    TEST_ASSERT_EQUAL_size_t(1, box->c->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(box->c->items.items[0], "T"));
    velo_ast_node_t *f = prog->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, f->kind);
    TEST_ASSERT_NOT_NULL(f->c);
    TEST_ASSERT_EQUAL_size_t(2, f->c->items.count);
    TEST_ASSERT_TRUE(lexeme_eq(f->c->items.items[0], "T"));
    TEST_ASSERT_TRUE(lexeme_eq(f->c->items.items[1], "U"));
    TEST_ASSERT_NULL(prog->items.items[2]->c); /* plain task: not generic */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_default_and_keyword_args(void)
{
    /* A parameter default is stored in PARAM->b; a call's `name=value` is a
     * VELO_AST_KWARG (text=name, a=value) in the call's items. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          lex_parse_case("parser", "default_and_keyword_args",
                                         &toks, &prog, NULL));
    const velo_ast_node_t *f = prog->items.items[0];
    const velo_ast_node_t *pa = f->items.items[0]; /* a: no default */
    const velo_ast_node_t *pb = f->items.items[1]; /* b: int = 10 */
    TEST_ASSERT_NULL(pa->b);
    TEST_ASSERT_NOT_NULL(pb->b);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, pb->b->kind);
    /* main's `return f(1, b=2)` -> the call's second arg is a KWARG. */
    const velo_ast_node_t *main_fn = prog->items.items[1];
    const velo_ast_node_t *ret = main_fn->b->items.items[0];
    const velo_ast_node_t *call = ret->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, call->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, call->items.items[0]->kind);
    const velo_ast_node_t *kw = call->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_KWARG, kw->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INT, kw->a->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_star_params(void)
{
    /* `*rest` / `**opts` parameters carry their kind in PARAM->aux. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse_case("parser", "star_params",
                                                       &toks, &prog, NULL));
    const velo_ast_node_t *f = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_PARAM_NORMAL, f->items.items[0]->aux);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PARAM_VARARG, f->items.items[1]->aux);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PARAM_KWARGS, f->items.items[2]->aux);
    /* the name excludes the stars; the annotation is the element/value type. */
    TEST_ASSERT_EQUAL_INT(4, f->items.items[1]->text_len); /* "rest" */
    TEST_ASSERT_NOT_NULL(f->items.items[1]->a);            /* : int */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_match_seq_map(void)
{
    /* Sequence + mapping patterns: `[p, …]` (aux=SEQUENCE, items=sub-patterns)
     * and `{k: p, …}` (aux=MAPPING, items = key expr, value pattern, …). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "match_seq_map", &toks, &prog, NULL));
    velo_ast_node_t *m = prog->items.items[0]->b->items.items[0];
    velo_ast_node_t *seq = m->items.items[0]->a; /* [a, b] */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_SEQUENCE, seq->aux);
    TEST_ASSERT_EQUAL_size_t(2, seq->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_CAPTURE, seq->items.items[0]->aux);
    velo_ast_node_t *map = m->items.items[1]->a; /* {"k": x} */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_MAPPING, map->aux);
    TEST_ASSERT_EQUAL_size_t(2,
                             map->items.count); /* key expr + value pattern */
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRING, map->items.items[0]->kind); /* key */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PATTERN, map->items.items[1]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_CAPTURE, map->items.items[1]->aux);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_match(void)
{
    /* `match subj:` -> a MATCH (a=subject, items=MATCH_CASE arms). Each arm:
     * a=pattern (VELO_AST_PATTERN, aux=kind), b=guard|NULL, c=body. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, lex_parse_case("parser", "match", &toks, &prog, NULL));
    velo_ast_node_t *m = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_MATCH, m->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, m->a->kind); /* subject n */
    TEST_ASSERT_EQUAL_size_t(5, m->items.count);       /* five arms */
    /* arm 0: literal 0. */
    velo_ast_node_t *a0 = m->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_MATCH_CASE, a0->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PATTERN, a0->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_LITERAL, a0->a->aux);
    TEST_ASSERT_NULL(a0->b); /* no guard */
    /* arm 1: struct Point(x, _) with a wildcard sub-pattern. */
    velo_ast_node_t *p1 = m->items.items[1]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_STRUCT, p1->aux);
    TEST_ASSERT_TRUE(lexeme_eq(p1, "Point"));
    TEST_ASSERT_EQUAL_size_t(2, p1->items.count);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_CAPTURE, p1->items.items[0]->aux);
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_WILDCARD, p1->items.items[1]->aux);
    /* arm 2: or-pattern with two alternatives. */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_OR, m->items.items[2]->a->aux);
    TEST_ASSERT_EQUAL_size_t(2, m->items.items[2]->a->items.count);
    /* arm 3: capture with a guard. */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_CAPTURE, m->items.items[3]->a->aux);
    TEST_ASSERT_NOT_NULL(m->items.items[3]->b); /* the guard */
    /* arm 4: wildcard. */
    TEST_ASSERT_EQUAL_INT(VELO_AST_PAT_WILDCARD, m->items.items[4]->a->aux);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_comprehension(void)
{
    /* `[e for x in it if c]`: a COMPREHENSION — a=element, c=iterable,
     * text=loop var, items[0]=filter, aux=kind (0 list). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "comprehension_1", &toks, &prog, NULL));
    velo_ast_node_t *comp = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_COMPREHENSION, comp->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_COMP_LIST, comp->aux);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BINARY, comp->a->kind); /* x * x */
    /* The loop var is scoped to the comprehension (gitea #626): the parser
     * renames it, and every read of it in the element and the filter, to a
     * spelling no source can write -- never the iterable's names. */
    const char *bound = "x" VELO_MANGLE_JOINT_COMPREHENSION "0";
    TEST_ASSERT_TRUE(lexeme_eq(comp, bound));
    TEST_ASSERT_TRUE(lexeme_eq(comp->a->a, bound));
    TEST_ASSERT_TRUE(lexeme_eq(comp->a->b, bound));
    TEST_ASSERT_TRUE(lexeme_eq(comp->items.items[0], bound));
    TEST_ASSERT_EQUAL_INT(VELO_AST_IDENT, comp->c->kind); /* iterable xs */
    TEST_ASSERT_TRUE(lexeme_eq(comp->c, "xs"));
    TEST_ASSERT_EQUAL_size_t(1, comp->items.count); /* the filter */
    TEST_ASSERT_NULL(comp->b);                      /* not a dict */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* A dict comprehension: aux=dict, b=value expr, no filter. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "comprehension_2", &toks, &prog, NULL));
    velo_ast_node_t *dc = prog->items.items[0]->b->items.items[0]->a;
    TEST_ASSERT_EQUAL_INT(VELO_AST_COMPREHENSION, dc->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_COMP_DICT, dc->aux);
    TEST_ASSERT_NOT_NULL(dc->b);                  /* the value expr */
    TEST_ASSERT_EQUAL_size_t(0, dc->items.count); /* no filter */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* A plain list literal is still a LIST, not a comprehension. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "comprehension_3", &toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_AST_LIST,
                          prog->items.items[0]->b->items.items[0]->a->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_break_continue(void)
{
    /* `break` / `continue` are keyword-only statements (no operands). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "break_continue", &toks, &prog, NULL));
    velo_ast_node_t *wh = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WHILE, wh->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BREAK, wh->b->items.items[0]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_CONTINUE, wh->b->items.items[1]->kind);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #63: `as name` on a FOR/WHILE header parses into the new
 * label/label_len slice (not a wrapper node — see ast.h), and a trailing
 * IDENT on break/continue parses into the existing (previously "no slots")
 * text/text_len, mirroring `d.cancel()`. */
void
test_named_loop_as_clause(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "named_loop_for_as", &toks, &prog, NULL));
    velo_ast_node_t *fr = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_FOR, fr->kind);
    TEST_ASSERT_NOT_NULL(fr->label);
    TEST_ASSERT_EQUAL_INT(5, (int)fr->label_len);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, memcmp(fr->label, "outer", 5),
                                  "the label, not the iterable's 'range'");
    velo_ast_node_t *brk = fr->c->items.items[0];
    velo_ast_node_t *cont = fr->c->items.items[1];
    TEST_ASSERT_EQUAL_INT(VELO_AST_BREAK, brk->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_CONTINUE, cont->kind);
    TEST_ASSERT_NOT_NULL(brk->text);
    TEST_ASSERT_EQUAL_INT(5, (int)brk->text_len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(brk->text, "outer", 5));
    TEST_ASSERT_NOT_NULL(cont->text);
    TEST_ASSERT_EQUAL_INT(0, memcmp(cont->text, "outer", 5));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* Same clause on WHILE — text/items are free there too, but the label
     * rides the SAME new field, not one of them (uniform FOR/WHILE
     * representation without touching either kind's existing slots). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "named_loop_while_as", &toks, &prog, NULL));
    velo_ast_node_t *wh = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WHILE, wh->kind);
    TEST_ASSERT_NOT_NULL(wh->label);
    TEST_ASSERT_EQUAL_INT(5, (int)wh->label_len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(wh->label, "outer", 5));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* `as` demands an IDENT right after it — a non-identifier is an ordinary
     * parse error, the same `expect()` shape as every other bare-IDENT
     * operand in this grammar. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNEXPECTED,
                          lex_parse_case("parser", "named_loop_as_needs_ident",
                                         &toks, &prog, NULL));
    TEST_ASSERT_NULL(prog);
    velo_token_list_destroy(&toks);
}

void
test_mut_binding_and_param(void)
{
    /* `mut` sets the LET's + PARAM's flag (mutable); a plain binding leaves it
     * false. `mut x = e` is an inferred (untyped) LET. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        lex_parse_case("parser", "mut_binding_and_param", &toks, &prog, NULL));
    velo_ast_node_t *fn = prog->items.items[0];  /* task f */
    TEST_ASSERT_TRUE(fn->items.items[0]->flag);  /* param a: mut */
    TEST_ASSERT_FALSE(fn->items.items[1]->flag); /* param b: not mut */
    velo_ast_node_t *body = fn->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, body->items.items[0]->kind);
    TEST_ASSERT_TRUE(body->items.items[0]->flag);  /* mut xs */
    TEST_ASSERT_FALSE(body->items.items[1]->flag); /* y: not mut */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A `#` comment above a node attaches as its lead; an inline one as its trail.
 */
void
test_comments_attached(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "# task lead\n"
                      "task main():\n"
                      "    \"\"\"d\"\"\"\n"
                      "    y = 2  # y trail\n"
                      "    return y\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse(src, &toks, &prog, NULL));
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_NOT_NULL(task->lead_comment);
    TEST_ASSERT_EQUAL_size_t(strlen("# task lead"), task->lead_comment_len);
    TEST_ASSERT_EQUAL_INT(
        0, memcmp(task->lead_comment, "# task lead", task->lead_comment_len));
    /* body[0] is the `y = 2` assignment (the docstring was lifted). */
    velo_ast_node_t *assign = task->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ASSIGN, assign->kind);
    TEST_ASSERT_NOT_NULL(assign->trail_comment);
    TEST_ASSERT_EQUAL_size_t(strlen("# y trail"), assign->trail_comment_len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(assign->trail_comment, "# y trail",
                                    assign->trail_comment_len));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A blank line between a comment and the statement breaks the lead run. */
void
test_comment_blank_gap_drops_lead(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task main():\n"
                      "    \"\"\"d\"\"\"\n"
                      "    # far above\n"
                      "\n"
                      "    y = 2\n"
                      "    return y\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lex_parse(src, &toks, &prog, NULL));
    velo_ast_node_t *assign = prog->items.items[0]->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ASSIGN, assign->kind);
    TEST_ASSERT_NULL(assign->lead_comment); /* dropped across the blank gap */
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/**
 * @brief `case <Type> as <name>:` parses, and needs a NAME after `as`.
 *
 * Two rows, and the rejection is the one that earns its place: the arm is
 * entered on a lookahead (an IDENT followed by `as`, or a dotted one), so a
 * malformed tail must report itself rather than backtrack into the capture arm
 * and blame something else.
 */
static void
test_refine_pattern_parses(void)
{
    assert_parse_ok_case("parser", "refine_pattern_parses");
    assert_parse_error_case("parser", "refine_pattern_needs_a_name");
}

/**
 * @brief A struct INVARIANT's `where` clause (gitea #44 slice 4b).
 *
 * ITS POSITION IS STRICT — after every field, before any method — because
 * admitting a position is permanent and refusing one is not; and it also reads
 * the way it is checked, the fields first and then the condition over them.
 * Three rules hold that, and each row below pins a DIFFERENT one by message:
 * with a code-only assertion any of the three could quietly cover the others.
 *
 * The soft-keyword row is the one with no obvious failure mode, which is why
 * it is here: `where` is a live identifier and stays one, so a struct may have
 * a FIELD named `where` and a `where` clause at once. Nothing else in the
 * suite would fail if someone added `where` to the lexer's keyword table.
 */
/* gitea #79 slice 2a: `mut` on a parallel-for result is a misleading no-op
 * (the result is produced once by the loop, immutable), rejected at parse. */
static void
test_parse_parallel_for_mut_result(void)
{
    assert_parse_error_case_msg("parser", "parallel_for_mut_result",
                                "a parallel for result is immutable");
}

static void
test_struct_invariant_parses(void)
{
    assert_parse_ok_case("parser", "invariant_where_is_still_a_field_name");
    assert_parse_error_case_msg("parser", "invariant_where_before_a_field",
                                "must come after ALL of its fields");
    assert_parse_error_case_msg("parser", "invariant_where_after_a_method",
                                "must come before its methods");
    assert_parse_error_case_msg("parser", "invariant_two_where_clauses",
                                "at most one 'where' clause");
    assert_parse_error_case_msg("parser", "invariant_derived_needs_a_where",
                                "must carry a 'where' clause");
}

/* The subscript bracket was widened to a comma-separated list so that an
 * explicit const-generic instantiation can be written (`f[8, 4](x)`, gitea #49
 * T1). A comma there COMMITS to another argument: `xs[0,]` is a parse error at
 * HEAD, and a widening that quietly legalises a neighbouring spelling is the
 * kind of grammar drift nothing else would notice. */
void
test_parse_trailing_comma_in_a_subscript_is_refused(void)
{
    assert_parse_error_case_msg("parser", "constgen_trailing_comma_subscript",
                                "expected another argument after ','");
}

static VELO_THREAD_LOCAL int tl_front_stack_mark;

typedef struct {
    FILE *seen_stream;
    int mark_on_entry;
    int mark_nested;
} front_stack_probe_t;

static void
front_stack_probe_nested(void *arg)
{
    ((front_stack_probe_t *)arg)->mark_nested = tl_front_stack_mark;
}

static void
front_stack_probe(void *arg)
{
    front_stack_probe_t *p = arg;
    p->seen_stream = velo_lang_print_stream();
    p->mark_on_entry = tl_front_stack_mark;
    tl_front_stack_mark = 2;
    velo_lang_front_stack_call(front_stack_probe_nested, p);
}

/* The call runs on another thread, a nested call on that same thread, and the
 * print stream is the one thread-local that crosses. */
void
test_front_stack_hops_once_and_carries_the_print_stream(void)
{
    front_stack_probe_t p = {NULL, -1, -1};
    tl_front_stack_mark = 1;
    FILE *prev = velo_lang_set_print_stream(stderr);
    velo_lang_front_stack_call(front_stack_probe, &p);
    (void)velo_lang_set_print_stream(prev);
    TEST_ASSERT_EQUAL_PTR(stderr, p.seen_stream);
    TEST_ASSERT_EQUAL_INT(0, p.mark_on_entry);
    TEST_ASSERT_EQUAL_INT(2, p.mark_nested);
    TEST_ASSERT_EQUAL_INT(1, tl_front_stack_mark);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_empty_program);
    RUN_TEST(test_task_minimal);
    RUN_TEST(test_task_docstring_lifted);
    RUN_TEST(test_struct_docstring_lifted);
    RUN_TEST(test_docstring_on_every_decl_kind);
    RUN_TEST(test_trailing_block_holds_only_a_docstring);
    RUN_TEST(test_docstring_must_be_triple_quoted);
    RUN_TEST(test_docstring_cannot_be_an_fstring);
    RUN_TEST(test_docstring_keeps_escapes);
    RUN_TEST(test_comments_attached);
    RUN_TEST(test_comment_blank_gap_drops_lead);
    RUN_TEST(test_import);
    RUN_TEST(test_protocol);
    RUN_TEST(test_dict_literal);
    RUN_TEST(test_set_literal);
    RUN_TEST(test_enum_decl);
    RUN_TEST(test_enum_wide_values);
    RUN_TEST(test_enum_auto_value_overflow);
    RUN_TEST(test_enum_value_out_of_range);
    RUN_TEST(test_sum_decl);
    RUN_TEST(test_struct_method);
    RUN_TEST(test_task_flags_derived);
    RUN_TEST(test_task_params_and_return_type);
    RUN_TEST(test_task_return_type_none);
    RUN_TEST(test_async_task);
    RUN_TEST(test_generic_type_args);

    RUN_TEST(test_generic_type_params);
    RUN_TEST(test_match);
    RUN_TEST(test_default_and_keyword_args);
    RUN_TEST(test_star_params);
    RUN_TEST(test_match_seq_map);
    RUN_TEST(test_comprehension);
    RUN_TEST(test_break_continue);
    RUN_TEST(test_named_loop_as_clause);
    RUN_TEST(test_mut_binding_and_param);
    RUN_TEST(test_let_and_compound_assign);
    RUN_TEST(test_expression_precedence);
    RUN_TEST(test_cond_expr_right_associative);
    RUN_TEST(test_cond_expr_parses);
    RUN_TEST(test_unpack_refusals);
    RUN_TEST(test_call_and_division);
    RUN_TEST(test_attr_and_index);
    RUN_TEST(test_list_literal);
    RUN_TEST(test_tuple_literal);
    RUN_TEST(test_for_loop);
    RUN_TEST(test_if_elif_else);
    RUN_TEST(test_if_without_else);
    RUN_TEST(test_while_loop);
    RUN_TEST(test_boolean_operators_precedence);
    RUN_TEST(test_sleep_statement);
    RUN_TEST(test_with_domain_and_spawn);
    RUN_TEST(test_spawn_bind_and_await);
    RUN_TEST(test_select_case_and_timeout);
    RUN_TEST(test_select_readable_arm);
    RUN_TEST(test_select_readable_only);
    RUN_TEST(test_struct);
    RUN_TEST(test_extern_opaque_struct);
    RUN_TEST(test_extern_function_bodyless);
    RUN_TEST(test_bodyless_requires_extern);
    RUN_TEST(test_char_literal_one_code_point);
    RUN_TEST(test_operator_precedence_and_assoc);
    RUN_TEST(test_chain_helpers_match_the_recursion_order);
    RUN_TEST(test_walk_helpers_order_skip_stop_and_slots);
    RUN_TEST(test_chain_deep_free_clone_and_scan);
    RUN_TEST(test_chain_limit_is_its_own_budget);
    RUN_TEST(test_fstring_desugars_to_concat);
    RUN_TEST(test_fstring_format_spec_desugars);
    RUN_TEST(test_fstring_self_doc_desugars);
    RUN_TEST(test_fstring_self_doc_with_spec_desugars);
    RUN_TEST(test_fstring_scanner_nested_braces);
    RUN_TEST(test_compute_average_full);

    RUN_TEST(test_error_const_decl);
    RUN_TEST(test_error_fstring_malformed);
    RUN_TEST(test_error_fstring_bang_conversion);
    RUN_TEST(test_error_fstring_nested_spec);
    RUN_TEST(test_error_kwonly_bad_star);
    RUN_TEST(test_error_oneline_nested_block);
    RUN_TEST(test_oneline_sleep_ok);
    RUN_TEST(test_error_select_two_timeouts);
    RUN_TEST(test_error_select_only_timeout);
    RUN_TEST(test_error_select_two_readables);
    RUN_TEST(test_error_missing_colon);
    RUN_TEST(test_error_unexpected_toplevel);
    RUN_TEST(test_error_bad_expression);
    RUN_TEST(test_lex_error_propagates);
    RUN_TEST(test_null_args_rejected);
    RUN_TEST(test_trailing_commas_accepted);
    RUN_TEST(test_malformed_commas_rejected);
    RUN_TEST(test_generator_tasks_parse);
    RUN_TEST(test_generator_rejects);
    RUN_TEST(test_refine_pattern_parses);
    RUN_TEST(test_parse_parallel_for_mut_result);
    RUN_TEST(test_front_stack_hops_once_and_carries_the_print_stream);
    RUN_TEST(test_struct_invariant_parses);
    RUN_TEST(test_bytes_literal_body);
    RUN_TEST(test_shared_type_qualifier);

    RUN_TEST(test_parse_trailing_comma_in_a_subscript_is_refused);
    RUN_TEST(test_parse_enum_method_decorator_refused);
    return UNITY_END();
}
