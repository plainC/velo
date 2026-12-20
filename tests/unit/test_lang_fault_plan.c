/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_fault_plan.c
 * @brief The shared fault-site plan's shape table (gitea #563 S5 = #544 S2;
 *        fault_plan.h, docs/convergence-root-cause-design.md §5).
 *
 * Each row loads a `tests/lang_cases/fault_plan.velo` case, builds the plan
 * of one declaration and compares its printed form — THE POSITION RULE's
 * corollaries as rows: a head blames its statement (never an arm, never the
 * caller), a chained `elif` is a statement of its own, a lambda blames
 * nothing of its own, a nested statement is its own site. A second check
 * walks every case's bodies independently of the plan's walker and asserts
 * that EVERY statement node has a row — the backends treat a missing row as
 * a loud internal error, so a statement the walk skipped would be a compile
 * failure, not a wrong position.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/fault_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_PATH */
#include "velo/lang/typecheck.h"

#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

typedef struct {
    velo_lang_loaded_t loaded;
    velo_lang_typeinfo_t *types;
} checked_t;

static void
load_checked(const char *name, checked_t *c)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("fault_plan", name, &c->loaded, &diag),
        name);
    c->types = NULL;
    if (velo_lang_typecheck_types(c->loaded.merged, &diag, &c->types) !=
        VELO_SUCCESS) {
        velo_lang_typeinfo_free(c->types);
        velo_lang_loaded_free(&c->loaded);
        char msg[600];
        snprintf(msg, sizeof msg, "%s: %s", name, diag.msg);
        TEST_FAIL_MESSAGE(msg);
    }
}

static void
free_checked(checked_t *c)
{
    velo_lang_typeinfo_free(c->types);
    velo_lang_loaded_free(&c->loaded);
}

static bool
text_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

static const velo_ast_node_t *
find_task(const velo_ast_node_t *prog, const char *name)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->mod_id == 0 && d->kind == VELO_AST_TASK_DECL &&
            text_is(d, name)) {
            return d;
        }
    }
    return NULL;
}

static char *
slurp(FILE *f)
{
    if (fseek(f, 0, SEEK_END) != 0) {
        return NULL;
    }
    long len = ftell(f);
    if (len < 0 || fseek(f, 0, SEEK_SET) != 0) {
        return NULL;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (buf == NULL) {
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    buf[got] = '\0';
    return buf;
}

/* ------------------------------------------------- the shape table --- */

static void
row(const char *name, const char *decl_name, const char *expect)
{
    checked_t c;
    load_checked(name, &c);
    const velo_ast_node_t *decl = find_task(c.loaded.merged, decl_name);
    velo_lang_fault_plan_t *plan = NULL;
    velo_error_code_t rc =
        decl == NULL
            ? VELO_ERROR_INVALID_ARGUMENT
            : velo_lang_fault_plan_create(c.loaded.merged, decl, &plan);
    char *got = NULL;
    if (rc == VELO_SUCCESS) {
        FILE *out = tmpfile();
        if (out != NULL) {
            velo_lang_fault_plan_print(plan, NULL, out);
            got = slurp(out);
            fclose(out);
        }
    }
    velo_lang_fault_plan_destroy(plan);
    free_checked(&c);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(got, name);
    if (strcmp(expect, got) != 0) {
        char msg[200];
        snprintf(msg, sizeof msg, "%s / %s", name, decl_name);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, msg);
    }
    free(got);
}

static void
test_fault_plan_heads_blame_statement(void)
{
    /* Corollary 1: the `if` condition (6:10), the `elif`'s (8:12 — the
     * elif at 8:5 is a statement of its own, not the `if`'s), the `while`'s
     * (12:13), the `match` scrutinee (14:13) AND its arm's guard (15:21),
     * the `for` iterable (19:14): each blames its statement's start. */
    row("fp_heads_blame_statement", "main",
        "fault-plan: main@3: 19 sites\n"
        "site: main@5:5 stmt: 5:5\n"
        "site: main@6:5 stmt: 6:5\n"
        "site: main@6:10 head of 6:5: 6:5\n"
        "site: main@7:9 stmt: 7:9\n"
        "site: main@8:5 stmt: 8:5\n"
        "site: main@8:12 head of 8:5: 8:5\n"
        "site: main@9:9 stmt: 9:9\n"
        "site: main@11:9 stmt: 11:9\n"
        "site: main@12:5 stmt: 12:5\n"
        "site: main@12:13 head of 12:5: 12:5\n"
        "site: main@13:9 stmt: 13:9\n"
        "site: main@14:5 stmt: 14:5\n"
        "site: main@14:13 head of 14:5: 14:5\n"
        "site: main@15:21 head of 14:5: 14:5\n"
        "site: main@16:13 stmt: 16:13\n"
        "site: main@18:13 stmt: 18:13\n"
        "site: main@19:5 stmt: 19:5\n"
        "site: main@19:14 head of 19:5: 19:5\n"
        "site: main@20:9 stmt: 20:9\n");
}

static void
test_fault_plan_lambda_blames_nothing(void)
{
    /* Corollary 2: the lambda row is `none` — the calling statement is
     * found at run time (the VM's caller-frame fallback, native's calling
     * statement's edge); the statement it is written in keeps its own. */
    row("fp_lambda_none", "main",
        "fault-plan: main@4: 3 sites\n"
        "site: main@6:5 stmt: 6:5\n"
        "site: main@6:23 lambda: none\n"
        "site: main@7:5 stmt: 7:5\n");
}

static void
test_fault_plan_nested_statements_own_sites(void)
{
    /* A defer body's statement (11:9) and a Domain body's (13:9) are their
     * own sites; the Domain's deadline (12:17) is the `with`'s head. */
    row("fp_nested_owner", "main",
        "fault-plan: main@8: 5 sites\n"
        "site: main@10:5 stmt: 10:5\n"
        "site: main@11:9 stmt: 11:9\n"
        "site: main@12:5 stmt: 12:5\n"
        "site: main@12:17 head of 12:5: 12:5\n"
        "site: main@13:9 stmt: 13:9\n");
}

static void
test_fault_plan_select_arm_is_the_selects_head(void)
{
    /* Corollary 1 for `select`: each arm's awaited future (15:28, 17:28)
     * is a head of the `select` at 14:9, reported before the arm bodies
     * (the walk's evaluation order: every arm's operand, then the one
     * wait, then a body); an arm body's statement is its own site. */
    row("fp_select_arm_head", "main",
        "fault-plan: main@8: 10 sites\n"
        "site: main@10:5 stmt: 10:5\n"
        "site: main@11:9 stmt: 11:9\n"
        "site: main@12:9 stmt: 12:9\n"
        "site: main@13:13 stmt: 13:13\n"
        "site: main@14:9 stmt: 14:9\n"
        "site: main@15:28 head of 14:9: 14:9\n"
        "site: main@17:28 head of 14:9: 14:9\n"
        "site: main@16:17 stmt: 16:17\n"
        "site: main@18:17 stmt: 18:17\n"
        "site: main@19:9 stmt: 19:9\n");
}

static void
test_fault_plan_park_operand_heads(void)
{
    /* gitea #712 (DEC-546-4 (a)): a park operand names its own statement.
     * A Domain deadline (11:17, nested 14:21) is its `with`'s head and
     * blames the `with`; a select TIMEOUT duration (20:21) is still the
     * `select`'s head (of 17:9) but blames its own `timeout` arm (20:13),
     * while a case arm's future (18:28) keeps the `select`. */
    row("fp_park_operand_heads", "main",
        "fault-plan: main@8: 15 sites\n"
        "site: main@10:5 stmt: 10:5\n"
        "site: main@11:5 stmt: 11:5\n"
        "site: main@11:17 head of 11:5: 11:5\n"
        "site: main@12:9 stmt: 12:9\n"
        "site: main@13:13 stmt: 13:13\n"
        "site: main@14:9 stmt: 14:9\n"
        "site: main@14:21 head of 14:9: 14:9\n"
        "site: main@15:13 stmt: 15:13\n"
        "site: main@16:13 stmt: 16:13\n"
        "site: main@17:9 stmt: 17:9\n"
        "site: main@18:28 head of 17:9: 17:9\n"
        "site: main@20:21 head of 17:9: 20:13\n"
        "site: main@19:17 stmt: 19:17\n"
        "site: main@21:17 stmt: 21:17\n"
        "site: main@22:9 stmt: 22:9\n");
}

static void
test_fault_plan_macro_expansion_names_the_invocation(void)
{
    /* Corollary 6: both expanded statements (the macro body's `print` and
     * `return`) carry the `@use()` invocation's position, 18:5, so their
     * rows blame it — the stamped node IS the rule's input. */
    row("fp_macro_names_invocation", "main",
        "fault-plan: main@16: 3 sites\n"
        "site: main@18:5 stmt: 18:5\n"
        "site: main@18:5 stmt: 18:5\n"
        "site: main@19:5 stmt: 19:5\n");
}

static void
test_fault_plan_generator_body_is_its_own_frame(void)
{
    /* Corollary 4's generator half: the generator's own statements and
     * loop head have rows in ITS plan; the consumer's lazy pull (11:14)
     * is the consumer's `for` head. */
    row("fp_generator_body", "gen",
        "fault-plan: gen@4: 3 sites\n"
        "site: gen@6:5 stmt: 6:5\n"
        "site: gen@6:14 head of 6:5: 6:5\n"
        "site: gen@7:9 stmt: 7:9\n");
    row("fp_generator_body", "main",
        "fault-plan: main@9: 3 sites\n"
        "site: main@11:5 stmt: 11:5\n"
        "site: main@11:14 head of 11:5: 11:5\n"
        "site: main@12:9 stmt: 12:9\n");
}

static void
test_fault_plan_positionless_statement_blames_its_owner(void)
{
    /* Corollary 3: a statement with no position of its own (a synthesized
     * node) reports the statement the source shows — its owner's start.
     * The plan is purely lexical, so the fixture's `print("done")` (11:9,
     * inside the `defer:` at 10:5) is given line 0 by hand and the plan
     * rebuilt: its row blames 10:5. The nested statement's own position
     * is restored before the tree is freed. */
    checked_t c;
    load_checked("fp_nested_owner", &c);
    const velo_ast_node_t *decl = find_task(c.loaded.merged, "main");
    TEST_ASSERT_NOT_NULL(decl);
    const velo_ast_node_t *defer_stmt = decl->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_DEFER, defer_stmt->kind);
    velo_ast_node_t *inner = (velo_ast_node_t *)defer_stmt->b->items.items[0];
    TEST_ASSERT_EQUAL_UINT32(11, inner->line);
    uint32_t line = inner->line;
    uint32_t col = inner->col;
    inner->line = 0;
    inner->col = 0;
    velo_lang_fault_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_fault_plan_create(
                                            c.loaded.merged, decl, &plan));
    const velo_lang_fault_site_t *s = velo_lang_fault_plan_find(plan, inner);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_SITE_STMT, s->kind);
    TEST_ASSERT_EQUAL_PTR(defer_stmt, s->owner);
    TEST_ASSERT_EQUAL_PTR(defer_stmt, s->blame);
    TEST_ASSERT_EQUAL_UINT32(10, s->blame->line);
    TEST_ASSERT_EQUAL_UINT32(5, s->blame->col);
    velo_lang_fault_plan_destroy(plan);
    inner->line = line;
    inner->col = col;
    free_checked(&c);
}

/* ------------------------------------- every statement has a row --- */

/* An INDEPENDENT statement walk (not plan_walk.h's): every node a backend's
 * statement walker would dispatch. Counts the statements and those with a
 * STMT row in @p plan. */
static void count_stmts(const velo_lang_fault_plan_t *plan,
                        const velo_ast_node_t *n, size_t *stmts,
                        size_t *planned);

static void
count_block(const velo_lang_fault_plan_t *plan, const velo_ast_node_t *b,
            size_t *stmts, size_t *planned)
{
    if (b == NULL) {
        return;
    }
    if (b->kind != VELO_AST_BLOCK) {
        count_stmts(plan, b, stmts, planned);
        return;
    }
    for (size_t i = 0; i < b->items.count; i++) {
        count_stmts(plan, b->items.items[i], stmts, planned);
    }
}

static void
count_stmts(const velo_lang_fault_plan_t *plan, const velo_ast_node_t *n,
            size_t *stmts, size_t *planned)
{
    if (n == NULL) {
        return;
    }
    (*stmts)++;
    const velo_lang_fault_site_t *s = velo_lang_fault_plan_find(plan, n);
    if (s != NULL && s->kind == VELO_LANG_FAULT_SITE_STMT) {
        (*planned)++;
    }
    switch (n->kind) {
    case VELO_AST_BLOCK:
        for (size_t i = 0; i < n->items.count; i++) {
            count_stmts(plan, n->items.items[i], stmts, planned);
        }
        break;
    case VELO_AST_IF:
        count_block(plan, n->b, stmts, planned);
        count_block(plan, n->c, stmts, planned);
        break;
    case VELO_AST_WHILE:
    case VELO_AST_WITH:
    case VELO_AST_DEFER:
        count_block(plan, n->b, stmts, planned);
        break;
    case VELO_AST_FOR:
        count_block(plan, n->c, stmts, planned);
        break;
    case VELO_AST_MATCH:
        for (size_t i = 0; i < n->items.count; i++) {
            count_block(plan, n->items.items[i]->c, stmts, planned);
        }
        break;
    case VELO_AST_SELECT:
        for (size_t i = 0; i < n->items.count; i++) {
            count_block(plan, n->items.items[i]->b, stmts, planned);
        }
        break;
    default:
        break;
    }
}

static void
every_stmt_planned(const char *name)
{
    checked_t c;
    load_checked(name, &c);
    const velo_ast_node_t *prog = c.loaded.merged;
    size_t stmts = 0;
    size_t planned = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->mod_id != 0 || d->kind != VELO_AST_TASK_DECL || d->b == NULL) {
            continue;
        }
        velo_lang_fault_plan_t *plan = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_fault_plan_create(prog, d, &plan), name);
        count_block(plan, d->b, &stmts, &planned);
        velo_lang_fault_plan_destroy(plan);
    }
    free_checked(&c);
    TEST_ASSERT_TRUE_MESSAGE(stmts > 0, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(stmts, planned, name);
}

static void
test_fault_plan_every_statement_has_a_row(void)
{
    every_stmt_planned("fp_heads_blame_statement");
    every_stmt_planned("fp_lambda_none");
    every_stmt_planned("fp_nested_owner");
    every_stmt_planned("fp_select_arm_head");
    every_stmt_planned("fp_macro_names_invocation");
    every_stmt_planned("fp_generator_body");
    every_stmt_planned("fp_park_operand_heads");
}

/* A PRELUDE body's plan is frameless (gitea #1287): a fault in `divmod`'s
 * helper names the user's calling statement, found at run time, while its
 * rows keep their own blames for the debugger. The same decl planned
 * without the program (no module table) is not frameless, so the rule is
 * the module's, not the body's. */
static void
test_fault_plan_prelude_body_is_frameless(void)
{
    checked_t c;
    load_checked("fp_prelude_frameless", &c);
    const velo_ast_node_t *prog = c.loaded.merged;
    const velo_ast_node_t *decl = NULL;
    for (size_t i = 0; i < prog->items.count && decl == NULL; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
            !velo_ast_decl_is_generic(d) && d->mod_id < prog->nmod_paths &&
            strcmp(prog->mod_paths[d->mod_id], VELO_PRELUDE_PATH) == 0) {
            decl = d;
        }
    }
    TEST_ASSERT_NOT_NULL(decl);
    velo_lang_fault_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_fault_plan_create(prog, decl, &plan));
    TEST_ASSERT_TRUE(plan->frameless);
    TEST_ASSERT_TRUE(plan->n_sites > 0);
    TEST_ASSERT_NOT_NULL(plan->sites[0].blame);
    velo_lang_fault_plan_destroy(plan);
    plan = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_fault_plan_create(NULL, decl, &plan));
    TEST_ASSERT_FALSE(plan->frameless);
    TEST_ASSERT_NOT_NULL(plan->sites[0].blame);
    velo_lang_fault_plan_destroy(plan);
    free_checked(&c);
}

static void
test_fault_plan_rejects_bodyless(void)
{
    velo_lang_fault_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_fault_plan_create(NULL, NULL, &plan));
    TEST_ASSERT_NULL(plan);
    TEST_ASSERT_NULL(velo_lang_fault_plan_find(NULL, NULL));
    velo_lang_fault_plan_destroy(NULL);
    TEST_ASSERT_EQUAL_STRING(
        "head", velo_lang_fault_site_kind_id(VELO_LANG_FAULT_SITE_HEAD));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fault_plan_heads_blame_statement);
    RUN_TEST(test_fault_plan_lambda_blames_nothing);
    RUN_TEST(test_fault_plan_nested_statements_own_sites);
    RUN_TEST(test_fault_plan_select_arm_is_the_selects_head);
    RUN_TEST(test_fault_plan_park_operand_heads);
    RUN_TEST(test_fault_plan_macro_expansion_names_the_invocation);
    RUN_TEST(test_fault_plan_generator_body_is_its_own_frame);
    RUN_TEST(test_fault_plan_positionless_statement_blames_its_owner);
    RUN_TEST(test_fault_plan_every_statement_has_a_row);
    RUN_TEST(test_fault_plan_prelude_body_is_frameless);
    RUN_TEST(test_fault_plan_rejects_bodyless);
    return UNITY_END();
}
