/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_astvalue.c
 * @brief Unit tests for the ast-value marshaller (astvalue.h) -- macro
 * system S1 (docs/macros-design.md).
 *
 * Round-trips a `velo_ast_node_t` through reflect (node -> a value of the
 * curated `ast` module's Expr/Stmt sum) then reify (value -> a freshly
 * allocated node), and asserts the reified tree is structurally identical
 * to the original: same kind, text bytes, operator, boolean flags, and
 * children, recursively. A node kind outside the curated roster (Opaque)
 * round-trips too, but as a faithful CLONE (kind/text/children/POSITION all
 * preserved) rather than a value this file can inspect field-by-field.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/astvalue.h"
#include "velo/lang/lexer.h"
#include "velo/lang/list.h"
#include "velo/lang/loader.h"
#include "velo/lang/parser.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/type.h"      /* the layout kinds */
#include "velo/lang/typecheck.h" /* the recording check (live rtypes) */
#include "velo/lang/value.h"
#include "velo/scheduler.h"

#include "test_velo_load.h" /* velo_case_load_src: a real file through the loader */
#include "unity.h"

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
}

void
tearDown(void)
{
}

/* A harness whose only job is to `from ast import *` so the merged program
 * carries the curated module's struct decls -- see astvalue.h's
 * velo_astvalue_decls_collect contract. */
static const char *const k_harness_src =
    "\"\"\"harness: import ast so its struct decls exist in the merged "
    "program.\"\"\"\n"
    "from ast import *\n"
    "\n"
    "task main() -> int:\n"
    "    \"\"\"unused; the harness exists only to merge ast's decls in.\"\"\"\n"
    "    return 0\n";

static void
load_decls(velo_lang_loaded_t *loaded, velo_astvalue_decls_t *decls)
{
    velo_error_code_t e =
        velo_case_load_src(k_harness_src, "astvalue_harness", loaded, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_TRUE(velo_astvalue_decls_collect(loaded->merged, decls));
}

/* Parses `mut x = <src>` as a whole program's `main` body and returns the
 * LET statement's init expression (`->b`) -- a standalone way to get a real,
 * pre-check `velo_ast_node_t*` for an arbitrary expression fragment. The
 * whole returned *prog_out must be freed by the caller (velo_ast_free). */
static velo_ast_node_t *
parse_expr_fragment(const char *src, velo_token_list_t *toks,
                    velo_ast_node_t **prog_out)
{
    char buf[1024];
    int n = snprintf(buf, sizeof buf,
                     "\"\"\"m\"\"\"\n"
                     "task main() -> int:\n"
                     "    \"\"\"m\"\"\"\n"
                     "    mut x = %s\n"
                     "    return 0\n",
                     src);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof buf);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(buf, strlen(buf), toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(toks, prog_out, NULL));
    velo_ast_node_t *prog = *prog_out;
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_node_t *let_stmt = task->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let_stmt->kind);
    TEST_ASSERT_NOT_NULL(let_stmt->b);
    return let_stmt->b;
}

/* Parses a whole `task main():` BODY (a sequence of statements) and returns
 * its BLOCK node (`->b`). */
static velo_ast_node_t *
parse_stmt_fragment(const char *body_src, velo_token_list_t *toks,
                    velo_ast_node_t **prog_out)
{
    char buf[2048];
    int n = snprintf(buf, sizeof buf,
                     "\"\"\"m\"\"\"\n"
                     "task main() -> int:\n"
                     "    \"\"\"m\"\"\"\n%s"
                     "import time\n", /* after: items[0] stays the task */
                     body_src);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof buf);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(buf, strlen(buf), toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(toks, prog_out, NULL));
    velo_ast_node_t *prog = *prog_out;
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, task->b->kind);
    return task->b;
}

/* Parses `src` (a complete program body -- module docstring and all) as-is
 * and returns the PROGRAM node. gitea #323 S2's own tests use this to reach
 * shapes `parse_stmt_fragment`'s `task main()` wrapper cannot: a struct
 * method's `self` parameter, a `coop for`/`coop while` loop, a body-less
 * `@extern`-shaped task, a dotted/function-typed annotation. */
static velo_ast_node_t *
parse_program_src(const char *src, velo_token_list_t *toks)
{
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(src, strlen(src), toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(toks, &prog, NULL));
    return prog;
}

/* Structural equality: kind, text bytes (over the shorter side's declared
 * length -- a reified STRING/etc. is owned+NUL-terminated, the original is
 * a borrowed non-NUL-terminated slice, so only text_len bytes are ever
 * compared), flag, op, aux, and a/b/c/items recursively. `check_pos` also
 * requires line/col/mod_id to match -- true only for an Opaque clone, which
 * preserves the ORIGINAL's position; a curated reify instead stamps every
 * synthesized node at the anchor (`at`) passed to reify, by design (see
 * astvalue.h), so comparing position there would fail for a reason that has
 * nothing to do with a real defect. */
static void
assert_ast_eq(const velo_ast_node_t *want, const velo_ast_node_t *got,
              bool check_pos)
{
    TEST_ASSERT_NOT_NULL(want);
    TEST_ASSERT_NOT_NULL(got);
    TEST_ASSERT_EQUAL_INT(want->kind, got->kind);
    /* a lowered `time.sleep(d)` park keeps its qualifier in `text`; `Sleep`
     * curates only the duration (ast_roundtrip.h) */
    if (want->kind != VELO_AST_SLEEP) {
        TEST_ASSERT_EQUAL_UINT32(want->text_len, got->text_len);
        if (want->text_len > 0) {
            TEST_ASSERT_EQUAL_MEMORY(want->text, got->text, want->text_len);
        }
    }
    TEST_ASSERT_EQUAL_INT(want->op, got->op);
    TEST_ASSERT_EQUAL_INT(want->flag, got->flag);
    TEST_ASSERT_EQUAL_INT(want->aux, got->aux);
    if (check_pos) {
        TEST_ASSERT_EQUAL_UINT32(want->line, got->line);
        TEST_ASSERT_EQUAL_UINT32(want->col, got->col);
        TEST_ASSERT_EQUAL_UINT16(want->mod_id, got->mod_id);
    }
    if (want->a != NULL || got->a != NULL) {
        assert_ast_eq(want->a, got->a, check_pos);
    }
    if (want->b != NULL || got->b != NULL) {
        assert_ast_eq(want->b, got->b, check_pos);
    }
    if (want->c != NULL || got->c != NULL) {
        assert_ast_eq(want->c, got->c, check_pos);
    }
    TEST_ASSERT_EQUAL_size_t(want->items.count, got->items.count);
    for (size_t i = 0; i < want->items.count; i++) {
        assert_ast_eq(want->items.items[i], got->items.items[i], check_pos);
    }
}

/* ---------------------------------------------------------------------- */

/* Binary(ADD, Int, Binary(MUL, Int, Call(Ident, [Ident, Ident]))): exercises
 * BINARY, INT, CALL + List[Expr] (two args), IDENT, in one nested expression.
 */
void
test_round_trip_binary_call(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig =
        parse_expr_fragment("1 + 2 * f(a, b)", &toks, &prog);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_BINARY],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* Every curated unary operator round-trips: `-a`, `+b` (UnOp.POS), `~c`, and
 * `not d` under one expression. */
void
test_round_trip_unary(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig =
        parse_expr_fragment("(-a) * (+b) + (~c) * (not d)", &toks, &prog);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_BINARY],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A Block of [Let, If(cond, then, elif-normalized-else), Return]: exercises
 * LET, IF (with an `elif`, normalizing per ast.velo's documented rule),
 * RETURN, BLOCK + List[Stmt], and the has_type/has_init/has_value/has_else
 * flags. */
void
test_round_trip_stmt_block(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    mut n: int = 0\n"
                                                "    if n > 0:\n"
                                                "        n = n - 1\n"
                                                "    elif n < 0:\n"
                                                "        n = n + 1\n"
                                                "    return n\n",
                                                &toks, &prog);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, body, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_BLOCK],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_stmt(&ctx, &decls, prog, v, body);
    TEST_ASSERT_NOT_NULL(back);
    /* `elif` normalizes to an explicit BLOCK-wrapped else on reify (the
     * documented, deliberate simplification in ast.velo's `If` doc) -- so
     * compare against the SAME source re-parsed with `elif` spelled out as
     * `else:` + `if`, which is the shape reify always produces, rather than
     * against the original's own bare-IF-under-`c` elif shape. */
    velo_token_list_t toks2;
    velo_ast_node_t *prog2 = NULL;
    velo_ast_node_t *want = parse_stmt_fragment("    mut n: int = 0\n"
                                                "    if n > 0:\n"
                                                "        n = n - 1\n"
                                                "    else:\n"
                                                "        if n < 0:\n"
                                                "            n = n + 1\n"
                                                "    return n\n",
                                                &toks2, &prog2);
    assert_ast_eq(want, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_ast_free(prog2);
    velo_token_list_destroy(&toks2);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A `fail E("boom")` statement: exercises the curated Fail row (macro
 * codegen MC-S1, DEC-MC-2) end to end. Review-caught gap: every MC-S1 pin
 * in tests/lang_cases/{codegen,typecheck}.velo drives only the REIFY
 * direction (a macro building a Fail node), so nothing exercised
 * reflect_stmt's VELO_AST_FAIL arm -- deleting it left the whole ladder
 * green. `velo_astvalue_reflect_stmt` also has no production caller of its
 * own today (typecheck.c reaches only reflect_expr), so this round-trip is
 * the ONLY thing that runs the FAIL reflect arm at all. */
void
test_round_trip_fail(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body =
        parse_stmt_fragment("    fail E(\"boom\")\n", &toks, &prog);
    velo_ast_node_t *orig = body->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_FAIL, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_FAIL],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_stmt(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A `f()!` postfix try-propagate expression: exercises the curated
 * Propagate row (macro codegen MC-S1, DEC-MC-3) end to end -- the same
 * review-caught reflect-direction gap as test_round_trip_fail above,
 * applied to reflect_expr's VELO_AST_TRYPROP arm. */
void
test_round_trip_propagate(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig = parse_expr_fragment("f()!", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_TRYPROP, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_PROPAGATE],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A `t[i, j]` multi-axis subscript: exercises the curated MultiIndex row
 * (tensor macro TM-S2, docs/tensor-macro-design.md DEC-TM-5) end to end --
 * the same review-caught reflect-direction gap test_round_trip_fail/
 * test_round_trip_propagate above close for their own rows, applied to
 * reflect_expr's widened VELO_AST_INDEX arm (items.count > 0, no kwarg). */
void
test_round_trip_multiindex(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig = parse_expr_fragment("t[i, j]", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INDEX, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_MULTIINDEX],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A node kind outside the curated roster (a dict literal, VELO_AST_DICT)
 * reflects as Opaque and reifies to a faithful CLONE -- kind, text,
 * children, and POSITION all preserved (unlike a curated reify, which
 * stamps the anchor's position instead). */
void
test_round_trip_opaque(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    /* A list COMPREHENSION remains uncurated (gitea #323 S3's own scope --
     * this slice curated Set/Dict literals, which can no longer stand in
     * here, see their own round-trip test below). */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig =
        parse_expr_fragment("[x for x in xs]", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_COMPREHENSION, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, v.tag);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_OPAQUE],
                          velo_lang_struct_decl(v.as.strct));
    TEST_ASSERT_EQUAL_INT64(
        0, velo_lang_struct_get_cell(v.as.strct, 0).as.i); /* first handle */

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, true); /* Opaque preserves position too */

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A CALL with a keyword argument is now curated (gitea #184/#323 S3):
 * `kwargs: List[KwArg]`, a separate field from the positional `args`,
 * threaded out of the parser's own interleaved `items`. Round-trips with
 * a fresh reify (not a clone), so position is NOT preserved
 * (check_pos=false, same as every other curated shape). */
void
test_round_trip_call_kwargs(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig = parse_expr_fragment("f(a, b=2, c=d)", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_CALL, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_CALL],
                          velo_lang_struct_decl(v.as.strct));
    /* field 1 = args (positional only: just `a`); field 2 = kwargs
     * (`b=2`, `c=d`, in source order). */
    velo_lang_cell_t args_f = velo_lang_struct_get_cell(v.as.strct, 1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LIST, args_f.tag);
    TEST_ASSERT_EQUAL_size_t(1, velo_lang_list_len(args_f.as.list));
    velo_lang_cell_t kwargs_f = velo_lang_struct_get_cell(v.as.strct, 2);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_LIST, kwargs_f.tag);
    TEST_ASSERT_EQUAL_size_t(2, velo_lang_list_len(kwargs_f.as.list));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A multi-argument BRACKET with a keyword argument (`Tensor[F32, [2,3],
 * device=host]`'s shape) is a curated NODE KIND (INDEX) used in an
 * uncurated SHAPE -- still Opaque, NOT MultiIndex, and still a lossless
 * clone on reify. tensor macro TM-S2's own review flagged this guard
 * (astvalue.c's `goto opaque` on a VELO_AST_KWARG among `items`) as
 * completely unpinned: deleting the guard left every other ladder case
 * green. */
void
test_round_trip_opaque_kwarg_bracket(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig = parse_expr_fragment("t[i, j=2]", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_INDEX, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_OPAQUE],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, true);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* Two Opaque values reflected in the same ctx get DISTINCT handles, and
 * each resolves back to its OWN original node -- the registry does not
 * conflate two different uncurated nodes. */
void
test_opaque_handles_are_distinct(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    /* LAMBDA remains uncurated (gitea #323 S3's own scope -- this slice
     * curated Set/Dict literals, so they can no longer stand in here: see
     * their own round-trip tests below). Two lambdas of differing SHAPE
     * (param count) keep the two Opaque handles trivially tellable apart
     * by `items.count` at the end, the same way the two dicts used to. */
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body =
        parse_stmt_fragment("    mut d1 = lambda x: x\n"
                            "    mut d2 = lambda y, z: y + z\n"
                            "    return 0\n",
                            &toks, &prog);
    velo_ast_node_t *let1 = body->items.items[0];
    velo_ast_node_t *let2 = body->items.items[1];

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v1, v2;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, let1->b, &v1));
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, let2->b, &v2));
    TEST_ASSERT_NOT_EQUAL(velo_lang_struct_get_cell(v1.as.strct, 0).as.i,
                          velo_lang_struct_get_cell(v2.as.strct, 0).as.i);

    velo_ast_node_t *back1 =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v1, let1->b);
    velo_ast_node_t *back2 =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v2, let2->b);
    assert_ast_eq(let1->b, back1, true);
    assert_ast_eq(let2->b, back2, true);
    /* back1 must NOT equal let2->b's shape (2 params vs 1) -- confirms the
     * handles were not swapped/aliased. */
    TEST_ASSERT_NOT_EQUAL(let1->b->items.count, let2->b->items.count);

    velo_ast_free(back1);
    velo_ast_free(back2);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* Reflects `task` as a TaskDecl, reifies it back via a singleton
 * List[TaskDecl] (the same shape `velo_astvalue_reify_decl_list`'s real
 * caller -- an item macro's output -- always uses), and returns the ONE
 * reified node. Asserts the plumbing itself never fails; the caller still
 * does its own `assert_ast_eq`. */
static velo_ast_node_t *
round_trip_task(velo_ast_node_t *prog, velo_ast_node_t *task,
                const velo_astvalue_decls_t *decls)
{
    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_taskdecl(&ctx, decls, &spool, &lpool,
                                                    &strpool, task, &v));
    struct velo_lang_list *one =
        velo_lang_list_new(&lpool, 0, VELO_LT_STRUCT); /* List[TaskDecl] */
    TEST_ASSERT_NOT_NULL(one);
    TEST_ASSERT_TRUE(velo_lang_list_append_cell(one, v));

    velo_ast_list_t out = {0};
    TEST_ASSERT_TRUE(
        velo_astvalue_reify_decl_list(&ctx, decls, prog, one, task, &out));
    TEST_ASSERT_EQUAL_size_t(1, out.count);
    velo_ast_node_t *back = out.items[0];
    free((void *)out.items);

    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    return back;
}

/* gitea #323 S2: a struct method's `self` parameter is legitimately
 * UNANNOTATED (`p->a == NULL`) -- before `Param.has_type` existed, reify
 * always minted a type node for it regardless, so `self` reified with a
 * spurious empty-named annotation. Caught on every `def` method in the
 * corpus; this pins the specific shape. */
void
test_round_trip_self_param(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog =
        parse_program_src("\"\"\"m\"\"\"\n"
                          "struct Foo:\n"
                          "    \"\"\"m\"\"\"\n"
                          "    def bar(self, x: int) -> int:\n"
                          "        \"\"\"m\"\"\"\n"
                          "        return x\n",
                          &toks);
    velo_ast_node_t *sd = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sd->kind);
    velo_ast_node_t *method = sd->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, method->kind);
    TEST_ASSERT_NULL(method->items.items[0]->a); /* self: no annotation */

    velo_ast_node_t *back = round_trip_task(prog, method, &decls);
    assert_ast_eq(method, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2: a `coop for`/`coop while` loop is the ordinary FOR/WHILE
 * node with `node->flag` set (parser.c's own comment) -- before
 * `For`/`While.is_coop` existed, `flag` was never reflected at all, so a
 * `coop for` reified as an ordinary, non-cooperative loop: a real semantic
 * change, not a lost diagnostic. */
void
test_round_trip_coop_for(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    coop for i in [1, 2, 3]:\n"
                                                "        pass\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *loop = body->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_FOR, loop->kind);
    TEST_ASSERT_TRUE(loop->flag);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, loop, &v));
    velo_ast_node_t *back =
        velo_astvalue_reify_stmt(&ctx, &decls, prog, v, loop);
    TEST_ASSERT_NOT_NULL(back);
    TEST_ASSERT_TRUE(back->flag);
    assert_ast_eq(loop, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #1453: the discard `_ = e` is the expression statement `e` with
 * `flag` set. It reflects as the Assign it is written as and reifies back to
 * the flagged statement, plain and as a destructuring target. */
void
test_round_trip_discard(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    _ = len([1, 2])\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *st = body->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_EXPR_STMT, st->kind);
    TEST_ASSERT_TRUE(st->flag);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, st, &v));
    velo_ast_node_t *back = velo_astvalue_reify_stmt(&ctx, &decls, prog, v, st);
    TEST_ASSERT_NOT_NULL(back);
    TEST_ASSERT_EQUAL_INT(VELO_AST_EXPR_STMT, back->kind);
    TEST_ASSERT_TRUE(back->flag);
    assert_ast_eq(st, back, false);
    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    prog = parse_program_src("\"\"\"m\"\"\"\n"
                             "task foo() -> int:\n"
                             "    \"\"\"m\"\"\"\n"
                             "    a, _ = (1, 2)\n"
                             "    _ = a\n"
                             "    return a\n",
                             &toks);
    velo_ast_node_t *task = prog->items.items[0];
    back = round_trip_task(prog, task, &decls);
    assert_ast_eq(task, back, false);
    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2: a BODY-LESS task (`node->b == NULL`, an `@extern`/`@native`
 * binding's shape) must reify with `n->b == NULL` too -- before
 * `TaskDecl.has_body` existed, `body: List[Stmt]` alone could not tell that
 * apart from a genuinely EMPTY body (`[]` either way), so a body-less task
 * reified with a spurious `{}`. The test builds the shape directly (an
 * `@extern` task also needs a META attribute this marshaller does not
 * curate -- see ast.velo's own `has_body` doc -- so this pins the FIELD,
 * not a full round-trippable `@extern` declaration). */
void
test_round_trip_body_less_task(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = parse_program_src("\"\"\"m\"\"\"\n"
                                              "task foo(x: int) -> int:\n"
                                              "    \"\"\"m\"\"\"\n"
                                              "    return x\n",
                                              &toks);
    velo_ast_node_t *task = prog->items.items[0];
    velo_ast_free(task->b);
    task->b = NULL; /* simulate the body-less @extern shape */

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    TEST_ASSERT_NULL(back->b);
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2: a FALLIBLE, DOTTED return type (`-> pq.Conn ! E`) combines
 * two Type-shape gaps at once -- ERRUNION_TYPE (`T ! E`) and a dotted
 * `module.Name` qualifier, both reflected via `node->a` for UNRELATED
 * reasons at two different kinds. Before `Type.errors`/`Type.qualifier`
 * existed, reflect_type read either shape's own (empty) text/items as if it
 * were an ordinary type, dropping the real annotation. */
void
test_round_trip_fallible_dotted_return(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog =
        parse_program_src("\"\"\"m\"\"\"\n"
                          "task foo() -> pq.Conn ! ValueError:\n"
                          "    \"\"\"m\"\"\"\n"
                          "    return pq.connect()\n",
                          &toks);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ERRUNION_TYPE, task->a->kind);
    TEST_ASSERT_NOT_NULL(
        task->a->a->a); /* the ok type's own module qualifier */

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2: a function-typed parameter (`h: (Request) -> Response`) is
 * a VELO_AST_FUNC_TYPE, not a VELO_AST_TYPE -- before `Type.is_func`/
 * `func_ret` existed, reflect_type misread its parameter types as generic
 * `args` of a nameless type and dropped the return type entirely. */
void
test_round_trip_func_type_param(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog =
        parse_program_src("\"\"\"m\"\"\"\n"
                          "task apply(h: (int) -> int, x: int) -> int:\n"
                          "    \"\"\"m\"\"\"\n"
                          "    return h(x)\n",
                          &toks);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_FUNC_TYPE, task->items.items[0]->a->kind);

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2 (review follow-up): a FALLIBLE function-typed return
 * (`-> (int) -> int ! E`) combines `is_func` and `errors` on the SAME
 * `Type` value -- reify_type's `is_func` arm used to `return` immediately
 * after converting to FUNC_TYPE, before the `errors` wrap ran, silently
 * dropping the error set on exactly this combination. */
void
test_round_trip_fallible_func_type_return(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog =
        parse_program_src("\"\"\"m\"\"\"\n"
                          "task apply(h: (int) -> int) -> (int) -> int ! "
                          "ValueError:\n"
                          "    \"\"\"m\"\"\"\n"
                          "    return h\n",
                          &toks);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_ERRUNION_TYPE, task->a->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_FUNC_TYPE, task->a->a->kind);

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2 (review follow-up): `While.is_coop` mirrors `For.is_coop`
 * exactly (test_round_trip_coop_for above pins the FOR half; only the
 * corpus-wide sweep ever exercised the WHILE half, since `coop for` and
 * `coop while` share one parser arm and one field but this suite had only
 * one of the two shapes pinned by hand) -- a `coop while` loop is the
 * ordinary WHILE node with `node->flag` set. */
void
test_round_trip_coop_while(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    coop while True:\n"
                                                "        pass\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *loop = body->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_WHILE, loop->kind);
    TEST_ASSERT_TRUE(loop->flag);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, loop, &v));
    velo_ast_node_t *back =
        velo_astvalue_reify_stmt(&ctx, &decls, prog, v, loop);
    TEST_ASSERT_NOT_NULL(back);
    TEST_ASSERT_TRUE(back->flag);
    assert_ast_eq(loop, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S2 (review follow-up): `TaskDecl.is_generator` -- before this
 * field existed, reify always produced an ORDINARY (non-generator) task,
 * silently dropping the marker; only the corpus-wide sweep ever caught it,
 * since no hand-written unit test exercised a `-> yields T` task. */
void
test_round_trip_generator_task(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog =
        parse_program_src("\"\"\"m\"\"\"\n"
                          "task counter(n: int) -> yields int:\n"
                          "    \"\"\"m\"\"\"\n"
                          "    mut i: int = 0\n"
                          "    while i < n:\n"
                          "        yield i\n"
                          "        i = i + 1\n",
                          &toks);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, task->kind);
    TEST_ASSERT_TRUE(task->is_generator);

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    TEST_ASSERT_TRUE(back->is_generator);
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Break`/`Continue`, each with and without a loop label --
 * `has_label`/`label` tell an explicit `break name`/`continue name` apart
 * from the unlabeled form (`node->text == NULL`). Parsed as bare top-level
 * statements (no enclosing loop): this marshaller operates PRE-check, and
 * a label is never a binding (ast.h's own doc), so neither needs one to
 * exist structurally. */
void
test_round_trip_break_continue(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    break outer\n"
                                                "    continue inner\n"
                                                "    break\n"
                                                "    continue\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *nodes[4] = {
        body->items.items[0],
        body->items.items[1],
        body->items.items[2],
        body->items.items[3],
    };
    TEST_ASSERT_EQUAL_INT(VELO_AST_BREAK, nodes[0]->kind);
    TEST_ASSERT_NOT_NULL(nodes[0]->text);
    TEST_ASSERT_EQUAL_INT(VELO_AST_CONTINUE, nodes[1]->kind);
    TEST_ASSERT_NOT_NULL(nodes[1]->text);
    TEST_ASSERT_EQUAL_INT(VELO_AST_BREAK, nodes[2]->kind);
    TEST_ASSERT_NULL(nodes[2]->text);
    TEST_ASSERT_EQUAL_INT(VELO_AST_CONTINUE, nodes[3]->kind);
    TEST_ASSERT_NULL(nodes[3]->text);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    for (int i = 0; i < 4; i++) {
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(
            &ctx, &decls, &spool, &lpool, &strpool, nodes[i], &v));
        velo_ast_node_t *back =
            velo_astvalue_reify_stmt(&ctx, &decls, prog, v, nodes[i]);
        TEST_ASSERT_NOT_NULL(back);
        assert_ast_eq(nodes[i], back, false);
        velo_ast_free(back);
    }

    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Sleep.duration` is itself a curated `Duration` literal
 * (found live: before `Duration` existed, curating `Sleep` alone exposed
 * its duration child to the census as a NEW Opaque occurrence -- `Sleep`
 * used to swallow the whole statement, duration included, into one
 * Opaque clone). */
void
test_round_trip_sleep(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    time.sleep(50ms)\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *orig = body->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_SLEEP, orig->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_DURATION, orig->a->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_SLEEP],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_stmt(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #372: `With` (deadline + isolate, and the bare form) and `Match`
 * (struct/capture/wildcard/or/literal patterns, a guard) round-trip; a
 * `match` with an uncurated (sequence) pattern reflects whole as Opaque;
 * a Pattern whose kind is outside PatKind, or a nameless capture, is a
 * reify error. */
void
test_round_trip_with_match(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body =
        parse_stmt_fragment("    with Domain(100, isolate=True) as d:\n"
                            "        f(1)\n"
                            "    with Domain() as e:\n"
                            "        pass\n"
                            "    match x:\n"
                            "        case Some(v, _) if v > 0:\n"
                            "            return v\n"
                            "        case 1 | 2:\n"
                            "            pass\n"
                            "        case y:\n"
                            "            return y\n"
                            "    match xs:\n"
                            "        case [a, b]:\n"
                            "            pass\n"
                            "    match x:\n"
                            "        case m.Some(v, _):\n"
                            "            pass\n"
                            "        case a.b.Pair(y) | _:\n"
                            "            pass\n"
                            "    return 0\n",
                            &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_WITH, body->items.items[0]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_WITH, body->items.items[1]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_MATCH, body->items.items[2]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_MATCH, body->items.items[3]->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_MATCH, body->items.items[4]->kind);
    /* the last match carries module-qualified struct patterns: curated */
    const velo_astvalue_kind_t want[5] = {VELO_ASTVAL_WITH, VELO_ASTVAL_WITH,
                                          VELO_ASTVAL_MATCH, VELO_ASTVAL_OPAQUE,
                                          VELO_ASTVAL_MATCH};

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t match_v = {0};
    for (int i = 0; i < 5; i++) {
        velo_ast_node_t *orig = body->items.items[i];
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(
            &ctx, &decls, &spool, &lpool, &strpool, orig, &v));
        TEST_ASSERT_EQUAL_PTR(decls.decl[want[i]],
                              velo_lang_struct_decl(v.as.strct));
        if (i == 2) {
            match_v = v;
        }
        velo_ast_node_t *back =
            velo_astvalue_reify_stmt(&ctx, &decls, prog, v, orig);
        TEST_ASSERT_NOT_NULL(back);
        /* Position is compared only for the Opaque (a byte clone); a
         * curated reify mints the body BLOCKs at the anchor. */
        assert_ast_eq(orig, back, want[i] == VELO_ASTVAL_OPAQUE);
        velo_ast_free(back);
    }

    /* Plant: the first arm's pattern kind -> 9 (no such PatKind). */
    velo_lang_cell_t arms = velo_lang_struct_get_cell(match_v.as.strct, 1);
    velo_lang_cell_t arm0 = velo_lang_list_get_cell(arms.as.list, 0);
    velo_lang_cell_t pat0 = velo_lang_struct_get_cell(arm0.as.strct, 0);
    velo_lang_struct_set_cell(
        pat0.as.strct, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(9)));
    TEST_ASSERT_NULL(velo_astvalue_reify_stmt(&ctx, &decls, prog, match_v,
                                              body->items.items[2]));
    /* Plant: a CAPTURE pattern (the third arm, `case y:`) with no name. */
    velo_lang_struct_set_cell(
        pat0.as.strct, 0,
        velo_lang_cell_make(VELO_LANG_INT,
                            velo_lang_int(VELO_AST_PAT_STRUCT))); /* restore */
    velo_lang_cell_t arm2 = velo_lang_list_get_cell(arms.as.list, 2);
    velo_lang_cell_t pat2 = velo_lang_struct_get_cell(arm2.as.strct, 0);
    struct velo_lang_string *empty = velo_lang_string_new(&strpool, "", 0);
    TEST_ASSERT_NOT_NULL(empty);
    velo_lang_struct_set_cell(
        pat2.as.strct, 1,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(empty)));
    TEST_ASSERT_NULL(velo_astvalue_reify_stmt(&ctx, &decls, prog, match_v,
                                              body->items.items[2]));

    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Defer`, plain and `errdefer` -- `on_error_only` tells the
 * two apart (`node->flag`, ast.h's own "flag = errdefer" doc). */
void
test_round_trip_defer(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    defer:\n"
                                                "        close(f)\n"
                                                "    errdefer:\n"
                                                "        cleanup()\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *nodes[2] = {body->items.items[0], body->items.items[1]};
    TEST_ASSERT_EQUAL_INT(VELO_AST_DEFER, nodes[0]->kind);
    TEST_ASSERT_FALSE(nodes[0]->flag);
    TEST_ASSERT_EQUAL_INT(VELO_AST_DEFER, nodes[1]->kind);
    TEST_ASSERT_TRUE(nodes[1]->flag);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    for (int i = 0; i < 2; i++) {
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_stmt(
            &ctx, &decls, &spool, &lpool, &strpool, nodes[i], &v));
        TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_DEFER],
                              velo_lang_struct_decl(v.as.strct));
        velo_ast_node_t *back =
            velo_astvalue_reify_stmt(&ctx, &decls, prog, v, nodes[i]);
        TEST_ASSERT_NOT_NULL(back);
        TEST_ASSERT_EQUAL_INT(nodes[i]->flag, back->flag);
        assert_ast_eq(nodes[i], back, false);
        velo_ast_free(back);
    }

    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Char`/`Bytes`/`Duration` -- the "raw source text,
 * nothing parsed" literal group, joining `Int`/`Float`/`Str`. */
void
test_round_trip_char_bytes_duration(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    static const char *const srcs[3] = {"'a'", "b\"hi\"", "50ms"};
    static const velo_ast_kind_t kinds[3] = {
        VELO_AST_CHAR,
        VELO_AST_BYTES,
        VELO_AST_DURATION,
    };
    static const velo_astvalue_kind_t astval[3] = {
        VELO_ASTVAL_CHAR,
        VELO_ASTVAL_BYTES,
        VELO_ASTVAL_DURATION,
    };

    for (int i = 0; i < 3; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *orig = parse_expr_fragment(srcs[i], &toks, &prog);
        TEST_ASSERT_EQUAL_INT(kinds[i], orig->kind);

        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};

        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(
            &ctx, &decls, &spool, &lpool, &strpool, orig, &v));
        TEST_ASSERT_EQUAL_PTR(decls.decl[astval[i]],
                              velo_lang_struct_decl(v.as.strct));

        velo_ast_node_t *back =
            velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
        TEST_ASSERT_NOT_NULL(back);
        assert_ast_eq(orig, back, false);

        velo_ast_free(back);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Cond` (`then if cond else else`, gitea #177) -- the
 * expression-shaped twin of `If`. */
void
test_round_trip_cond(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig = parse_expr_fragment("1 if c else 2", &toks, &prog);
    TEST_ASSERT_EQUAL_INT(VELO_AST_COND, orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t v;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, orig, &v));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_COND],
                          velo_lang_struct_decl(v.as.strct));

    velo_ast_node_t *back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
    TEST_ASSERT_NOT_NULL(back);
    assert_ast_eq(orig, back, false);

    velo_ast_free(back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `SetLit`/`DictLit` -- `{1, 2, 3}` and `{1: 2, 3: 4}`,
 * told apart by the grammar itself (DICT has colons, SET does not; an
 * empty `{}` is always a DICT -- `set()` is the empty SET's own
 * spelling). `DictLit.keys`/`values` are parallel lists. */
void
test_round_trip_set_dict(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *body = parse_stmt_fragment("    mut s = {1, 2, 3}\n"
                                                "    mut d = {1: 2, 3: 4}\n"
                                                "    return 0\n",
                                                &toks, &prog);
    velo_ast_node_t *set_orig = body->items.items[0]->b;
    velo_ast_node_t *dict_orig = body->items.items[1]->b;
    TEST_ASSERT_EQUAL_INT(VELO_AST_SET, set_orig->kind);
    TEST_ASSERT_EQUAL_INT(VELO_AST_DICT, dict_orig->kind);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t sv;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, set_orig, &sv));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_SETLIT],
                          velo_lang_struct_decl(sv.as.strct));
    velo_ast_node_t *set_back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, sv, set_orig);
    TEST_ASSERT_NOT_NULL(set_back);
    assert_ast_eq(set_orig, set_back, false);

    velo_lang_cell_t dv;
    TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(&ctx, &decls, &spool, &lpool,
                                                &strpool, dict_orig, &dv));
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_DICTLIT],
                          velo_lang_struct_decl(dv.as.strct));
    TEST_ASSERT_EQUAL_size_t(
        2,
        velo_lang_list_len(velo_lang_struct_get_cell(dv.as.strct, 0).as.list));
    TEST_ASSERT_EQUAL_size_t(
        2,
        velo_lang_list_len(velo_lang_struct_get_cell(dv.as.strct, 1).as.list));
    velo_ast_node_t *dict_back =
        velo_astvalue_reify_expr(&ctx, &decls, prog, dv, dict_orig);
    TEST_ASSERT_NOT_NULL(dict_back);
    assert_ast_eq(dict_orig, dict_back, false);

    velo_ast_free(set_back);
    velo_ast_free(dict_back);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: `Slice` -- a full `a[1:2:3]` and the all-omitted `a[:]`,
 * each tested through its own fresh ctx/pools (mirrors
 * test_round_trip_char_bytes_duration's per-case loop shape). */
void
test_round_trip_slice(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    static const char *const srcs[2] = {"a[1:2:3]", "a[:]"};

    for (int i = 0; i < 2; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *orig = parse_expr_fragment(srcs[i], &toks, &prog);
        TEST_ASSERT_EQUAL_INT(VELO_AST_SLICE, orig->kind);

        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};

        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_expr(
            &ctx, &decls, &spool, &lpool, &strpool, orig, &v));
        TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_SLICE],
                              velo_lang_struct_decl(v.as.strct));

        velo_ast_node_t *back =
            velo_astvalue_reify_expr(&ctx, &decls, prog, v, orig);
        TEST_ASSERT_NOT_NULL(back);
        assert_ast_eq(orig, back, false);

        velo_ast_free(back);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #323 S3: a DECORATED task now round-trips instead of being a
 * documented DECLINE -- `TaskDecl.metas` curates the decorator list.
 * `assert_ast_eq` itself never reaches `metas` (it only walks kind/text/
 * op/flag/aux/a/b/c/items), so each meta is compared explicitly, by the
 * same helper, over its OWN kind/text/items (a META's positional args and
 * VELO_AST_KWARG children all live in `items`). */
void
test_round_trip_decorated_task(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);

    velo_token_list_t toks;
    velo_ast_node_t *prog = parse_program_src("\"\"\"m\"\"\"\n"
                                              "@bare\n"
                                              "@fancy[1, flag=True]\n"
                                              "task foo() -> int:\n"
                                              "    \"\"\"m\"\"\"\n"
                                              "    return 0\n",
                                              &toks);
    velo_ast_node_t *task = prog->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, task->kind);
    TEST_ASSERT_EQUAL_size_t(2, task->metas.count);

    velo_ast_node_t *back = round_trip_task(prog, task, &decls);
    TEST_ASSERT_EQUAL_size_t(task->metas.count, back->metas.count);
    for (size_t i = 0; i < task->metas.count; i++) {
        assert_ast_eq(task->metas.items[i], back->metas.items[i], false);
    }
    assert_ast_eq(task, back, false);

    velo_ast_free(back);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* gitea #635 (DEC-635-1): the curated `ast` layouts are TYPED, their kinds
 * resolved from the field annotations -- and those kinds are exactly the
 * checker's. Checked here over the harness with LIVE recorded types (the
 * compiler's rule, velo_lang_struct_layouts_intern over each FIELD rtype);
 * plus the shape the bridge relies on: a `str` field is bare, an `Expr`
 * field (a sum) is a cell, an enum field is an ENUM, a `List[...]` a LIST. */
void
test_decls_layouts_are_the_checkers(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_struct_layouts_t typed = {0};
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        TEST_ASSERT_NOT_NULL(
            velo_lang_struct_layouts_intern(&typed, decls.decl[k], NULL, 0));
    }
    TEST_ASSERT_TRUE(velo_astvalue_decls_kinds_agree(&decls, &typed));
    const velo_lang_struct_layout_t *bin = decls.layout[VELO_ASTVAL_BINARY];
    TEST_ASSERT_TRUE(bin->typed);
    TEST_ASSERT_EQUAL_INT(VELO_LT_ENUM, bin->kinds[0]); /* op: BinOp */
    TEST_ASSERT_EQUAL_INT(VELO_LT_SUM, bin->kinds[1]);  /* lhs: Expr */
    TEST_ASSERT_EQUAL_INT(VELO_LT_LIST, bin->kinds[3]); /* pos */
    const velo_lang_struct_layout_t *let = decls.layout[VELO_ASTVAL_LET];
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, let->kinds[0]); /* name: str */
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, let->kinds[1]);   /* mutable */
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRUCT, let->kinds[3]); /* type_ann: Type */
    /* A layout that disagrees is reported: the compiler's table without
     * one of the decls cannot vouch for it. */
    velo_lang_struct_layouts_t partial = {0};
    TEST_ASSERT_NOT_NULL(velo_lang_struct_layouts_intern(
        &partial, decls.decl[VELO_ASTVAL_TYPE], NULL, 0));
    TEST_ASSERT_FALSE(velo_astvalue_decls_kinds_agree(&decls, &partial));
    velo_lang_struct_layouts_free(&partial);
    /* ...and so is one whose kinds differ: every decl as the checker has it,
     * except `Binary.lhs` laid out bare. */
    velo_lang_struct_layouts_t wrong = {0};
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        const velo_lang_struct_layout_t *L =
            velo_lang_struct_layouts_find(&typed, decls.decl[k]);
        velo_lang_type_kind_t kinds[32];
        TEST_ASSERT_TRUE(L->nfields <= 32);
        memcpy(kinds, L->kinds, L->nfields * sizeof(kinds[0]));
        if (k == VELO_ASTVAL_BINARY) {
            kinds[1] = VELO_LT_STRUCT;
        }
        TEST_ASSERT_NOT_NULL(velo_lang_struct_layouts_intern_kinds(
            &wrong, decls.decl[k], kinds));
    }
    TEST_ASSERT_FALSE(velo_astvalue_decls_kinds_agree(&decls, &wrong));
    velo_lang_struct_layouts_free(&wrong);
    velo_lang_struct_layouts_free(&typed);
    velo_lang_typeinfo_free(types);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_round_trip_binary_call);
    RUN_TEST(test_round_trip_unary);
    RUN_TEST(test_round_trip_stmt_block);
    RUN_TEST(test_round_trip_fail);
    RUN_TEST(test_round_trip_propagate);
    RUN_TEST(test_round_trip_multiindex);
    RUN_TEST(test_round_trip_opaque);
    RUN_TEST(test_round_trip_call_kwargs);
    RUN_TEST(test_round_trip_opaque_kwarg_bracket);
    RUN_TEST(test_opaque_handles_are_distinct);
    RUN_TEST(test_round_trip_self_param);
    RUN_TEST(test_round_trip_coop_for);
    RUN_TEST(test_round_trip_discard);
    RUN_TEST(test_round_trip_coop_while);
    RUN_TEST(test_round_trip_body_less_task);
    RUN_TEST(test_round_trip_fallible_dotted_return);
    RUN_TEST(test_round_trip_func_type_param);
    RUN_TEST(test_round_trip_fallible_func_type_return);
    RUN_TEST(test_round_trip_generator_task);
    RUN_TEST(test_round_trip_break_continue);
    RUN_TEST(test_round_trip_sleep);
    RUN_TEST(test_round_trip_defer);
    RUN_TEST(test_round_trip_with_match);
    RUN_TEST(test_round_trip_char_bytes_duration);
    RUN_TEST(test_round_trip_cond);
    RUN_TEST(test_round_trip_set_dict);
    RUN_TEST(test_round_trip_slice);
    RUN_TEST(test_round_trip_decorated_task);
    RUN_TEST(test_decls_layouts_are_the_checkers);
    return UNITY_END();
}
