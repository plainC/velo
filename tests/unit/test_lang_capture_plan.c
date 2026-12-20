/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_capture_plan.c
 * @brief The shared capture plan's shape table (gitea #567 S0;
 *        capture_plan.h, docs/function-values-design.md §3.3).
 *
 * Each row loads a `tests/lang_cases/capture_plan.velo` case (or one of
 * `parity.velo`'s closures cases), builds the program's capture plan and
 * compares its printed form against a hand-written expectation -- THE RULE
 * as rows: a nested lambda's parameter shadows an enclosing local (gitea
 * #341), a comprehension's loop variable does too while its iterable is
 * outer, a keyword argument's name is not an expression, a task used as a
 * value is not a capture while a local closure is, captures come in
 * first-appearance order deduplicated. A second check compiles every case
 * for the VM and cross-checks each lambda chunk's leading locals against
 * the plan (compile_lambda reads the plan: this pins that it consumed every
 * entry in order, and that MAKE_CLOSURE's arity is the set's count plus the
 * parameters). The #341 class is pinned on the emitted C (the env struct no
 * longer carries the shadowed name) and the one capture cap on both
 * backends (DEC-567-8).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"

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
load_checked(const char *group, const char *name, checked_t *c)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load(group, name, &c->loaded, &diag), name);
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

/* The printed plan of @p name (in @p group) is exactly @p expect. */
static void
row(const char *group, const char *name, const char *expect)
{
    checked_t c;
    load_checked(group, name, &c);
    velo_lang_capture_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t rc =
        velo_lang_capture_plan_create(c.loaded.merged, &plan, &bad);
    char *got = NULL;
    if (rc == VELO_SUCCESS) {
        FILE *out = tmpfile();
        if (out != NULL) {
            velo_lang_capture_plan_print(plan, 0, out);
            got = slurp(out);
            fclose(out);
        }
    }
    velo_lang_capture_plan_destroy(plan);
    free_checked(&c);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(got, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, name);
    free(got);
}

/* gitea #341's reproducer: `q` is a local of main AND the inner lambda's
 * parameter; neither lambda captures it. */
static void
test_nested_param_shadows_local(void)
{
    row("capture_plan", "cp_nested_param_shadows_local",
        "capture-plan: main@6: 2 lambdas\n"
        "lambda: main@9:27 [0]\n"
        "lambda: main@9:43 [0]\n");
}

/* An inner lambda captures the OUTER lambda's parameter (an enclosing
 * local of its own frame) and the task's local, in first-appearance order;
 * the outer lambda's own parameter is never its capture. */
static void
test_nested_lambda_captures_outer_param(void)
{
    row("capture_plan", "cp_nested_lambda_captures_outer_param",
        "capture-plan: main@6: 2 lambdas\n"
        "lambda: main@9:27 [1]: a:int\n"
        "lambda: main@9:43 [2]: x:int, a:int\n");
}

/* The comprehension binder (the other half of #341): `e` is a local of
 * main and the loop variable -- not a capture; the iterable `ys` is read in
 * the outer scope (walked FIRST, hence first), `base` from the element and
 * the filter once. */
static void
test_comprehension_binder(void)
{
    row("capture_plan", "cp_comprehension_binder",
        "capture-plan: main@2: 1 lambda\n"
        "lambda: main@7:29 [2]: ys:List[int], base:int\n");
}

/* `scale(x, factor=factor)`: the KWARG's name is not an expression, its
 * value is -- one capture, not two, not zero. */
static void
test_kwarg_name_not_a_capture(void)
{
    row("capture_plan", "cp_kwarg_name_not_a_capture",
        "capture-plan: main@6: 1 lambda\n"
        "lambda: main@9:23 [1]: factor:int\n");
}

/* `apply(dbl, inc(x))`: the callee `apply` and the task value `dbl` carry
 * the checker's task stamps, never a capture; the local closure `inc` is. */
static void
test_task_value_not_a_capture(void)
{
    row("capture_plan", "cp_task_value_not_a_capture",
        "capture-plan: main@10: 2 lambdas\n"
        "lambda: main@12:25 [0]\n"
        "lambda: main@13:23 [1]: inc:func\n");
}

/* A method's lambda captures `self` (a parameter like any other); the
 * declaration prints as Struct.method. */
static void
test_method_lambda(void)
{
    row("capture_plan", "cp_method_lambda",
        "capture-plan: Scaler.scaled@4: 1 lambda\n"
        "lambda: Scaler.scaled@6:27 [1]: self:Scaler\n");
}

/* Every captured type is the checker's, spelled; a name read twice is
 * captured once. */
static void
test_capture_types(void)
{
    row("capture_plan", "cp_capture_types",
        "capture-plan: main@6: 1 lambda\n"
        "lambda: main@12:23 [4]: s:str, xs:List[int], w:float, p:Pt\n");
}

/* parity.velo's closures cases, the corpus the VM's collector was written
 * against: the plan reproduces its sets (closures_3 checks since `Func` was
 * spelled out, gitea #621; closures_6 since the expected return types its
 * inner lambda, gitea #622 -- the outer lambda captures `a` only to hand it
 * to the inner one, which captures the outer's param `x` and `a`).
 * closures_5 captures a local closure
 * and an int; closures_7's comprehension var `e` is bound, `xs` is the
 * lambda's own parameter. */
static void
test_parity_closures_cases(void)
{
    row("parity", "closures_1",
        "capture-plan: main@2: 1 lambda\n"
        "lambda: main@5:25 [1]: n:int\n");
    row("parity", "closures_2",
        "capture-plan: make_adder@2: 1 lambda\n"
        "lambda: make_adder@4:12 [1]: n:int\n");
    row("parity", "closures_3",
        "capture-plan: main@8: 1 lambda\n"
        "lambda: main@11:24 [0]\n");
    row("parity", "closures_4",
        "capture-plan: main@2: 1 lambda\n"
        "lambda: main@5:9 [1]: k:int\n");
    row("parity", "closures_5",
        "capture-plan: main@2: 2 lambdas\n"
        "lambda: main@5:25 [0]\n"
        "lambda: main@6:30 [2]: inc:func, base:int\n");
    row("parity", "closures_6",
        "capture-plan: main@2: 2 lambdas\n"
        "lambda: main@5:36 [1]: a:int\n"
        "lambda: main@5:47 [2]: x:int, a:int\n");
    row("parity", "closures_7",
        "capture-plan: main@2: 1 lambda\n"
        "lambda: main@5:35 [1]: base:int\n");
}

/* --------------------------------- the VM cross-check, every lambda --- */

/* Compile @p name for the VM and check every lambda chunk against the
 * plan: its leading locals are the set's names in the set's order, then
 * the parameters; its arity (what MAKE_CLOSURE / CALL_VALUE fill) is the
 * set's count plus the parameter count. Returns the number of lambdas
 * checked. */
static size_t
cross_check_vm(const char *group, const char *name)
{
    checked_t c;
    load_checked(group, name, &c);
    velo_lang_capture_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_capture_plan_create(c.loaded.merged, &plan, NULL), name);
    velo_lang_program_t prog;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_compile_program(c.loaded.merged, &prog, &diag);
    if (rc != VELO_SUCCESS) {
        char msg[600];
        snprintf(msg, sizeof msg, "%s: %s", name, diag.msg);
        velo_lang_capture_plan_destroy(plan);
        free_checked(&c);
        TEST_FAIL_MESSAGE(msg);
    }
    size_t checked = 0;
    for (size_t i = 0; i < prog.count; i++) {
        const velo_lang_function_t *fn = &prog.functions[i];
        if (fn->decl == NULL || fn->decl->kind != VELO_AST_LAMBDA) {
            continue;
        }
        const velo_lang_capture_set_t *cs =
            velo_lang_capture_plan_find(plan, fn->decl);
        TEST_ASSERT_NOT_NULL_MESSAGE(cs, name);
        size_t np = fn->decl->items.count;
        TEST_ASSERT_EQUAL_INT_MESSAGE((int)(cs->count + np), fn->arity, name);
        TEST_ASSERT_TRUE_MESSAGE(fn->chunk.nlocals >= cs->count + np, name);
        for (uint32_t j = 0; j < cs->count; j++) {
            const velo_local_entry_t *l = &fn->chunk.locals[j];
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(cs->caps[j].name_len, l->len,
                                             name);
            TEST_ASSERT_EQUAL_MEMORY_MESSAGE(cs->caps[j].name, l->name, l->len,
                                             name);
        }
        checked++;
    }
    velo_lang_program_free(&prog);
    velo_lang_capture_plan_destroy(plan);
    free_checked(&c);
    return checked;
}

static void
test_vm_consumes_every_entry_in_order(void)
{
    static const char *const cases[] = {
        "cp_nested_param_shadows_local",
        "cp_nested_lambda_captures_outer_param",
        "cp_comprehension_binder",
        "cp_kwarg_name_not_a_capture",
        "cp_task_value_not_a_capture",
        "cp_method_lambda",
        "cp_capture_types",
        "cp_exactly_max_captures",
    };
    size_t total = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        total += cross_check_vm("capture_plan", cases[i]);
    }
    static const char *const parity[] = {
        "closures_1", "closures_2", "closures_3", "closures_4",
        "closures_5", "closures_6", "closures_7"};
    for (size_t i = 0; i < sizeof parity / sizeof parity[0]; i++) {
        total += cross_check_vm("parity", parity[i]);
    }
    /* 11 lambdas across the capture_plan cases + 9 across parity's. */
    TEST_ASSERT_EQUAL_size_t(20, total);
}

/* ------------------------------------------ the #341 pin on the C --- */

/* Emit @p name natively into a string (NULL when the backend refuses). */
static char *
emit_c(const char *name, velo_error_code_t *rc_out)
{
    checked_t c;
    load_checked("capture_plan", name, &c);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(c.loaded.merged, out, &diag);
    char *text = rc == VELO_SUCCESS ? slurp(out) : NULL;
    fclose(out);
    free_checked(&c);
    *rc_out = rc;
    return text;
}

/* gitea #341 on the emitted C: with the flat collector the outer lambda's
 * env struct carried `q` (main's local, read nowhere in the outer body)
 * and the helper re-materialised it -- `-Werror=unused-variable`, parity
 * exit 4. The plan's bound threading leaves both lambdas capture-less: no
 * env struct at all. This pins the TEXT; the run is the codegen case
 * native_lambda_nested_param_shadows_local (S1's prototype block made the
 * nested shape compile). */
static void
test_341_shadowed_name_leaves_the_env(void)
{
    velo_error_code_t rc;
    char *text = emit_c("cp_nested_param_shadows_local", &rc);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo__env->q"),
                             "the shadowed q is still captured");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "struct velo_cgenv_"),
                             "a capture-less lambda got an env struct");
    /* The lambdas themselves ARE there: a capture-less outer and inner. */
    TEST_ASSERT_NOT_NULL(strstr(text, "velo_cglambda_0_make(velo__arena)"));
    TEST_ASSERT_NOT_NULL(strstr(text, "velo_cglambda_1_make(velo__arena)"));
    free(text);
}

/* The one cap, both backends (DEC-567-8): 33 captures are refused by the
 * CHECKER at the lambda (lang_limits.h), so neither backend sees the program;
 * 32 are accepted by both (the VM cross-check above covers the compile; here
 * the emit). */
static void
test_one_capture_cap_fails_closed_on_both(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("capture_plan", "cp_too_many_captures", &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_types(loaded.merged, &diag, &types));
    TEST_ASSERT_EQUAL_UINT32(37, diag.line);
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "a lambda captures at most 32"));
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);

    velo_error_code_t rc;
    char *text = emit_c("cp_exactly_max_captures", &rc);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NOT_NULL(strstr(text, "int64_t a31 = velo__env->a31;"));
    free(text);
}

/* An UNCHECKED program (no stamps) is refused, never planned as "no
 * captures": the plan reads the checker's stamps and says so. */
static void
test_unchecked_program_is_refused(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("capture_plan", "cp_capture_types", &loaded, &diag));
    velo_lang_capture_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_INVALID_ARGUMENT,
        velo_lang_capture_plan_create(loaded.merged, &plan, &bad));
    TEST_ASSERT_NULL(plan);
    TEST_ASSERT_NOT_NULL(bad);
    TEST_ASSERT_EQUAL_INT(VELO_AST_LAMBDA, bad->kind);
    velo_lang_loaded_free(&loaded);
    /* And the NULL-safety of the API. */
    velo_lang_capture_plan_destroy(NULL);
    TEST_ASSERT_NULL(velo_lang_capture_plan_find(NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_capture_plan_create(NULL, &plan, NULL));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nested_param_shadows_local);
    RUN_TEST(test_nested_lambda_captures_outer_param);
    RUN_TEST(test_comprehension_binder);
    RUN_TEST(test_kwarg_name_not_a_capture);
    RUN_TEST(test_task_value_not_a_capture);
    RUN_TEST(test_method_lambda);
    RUN_TEST(test_capture_types);
    RUN_TEST(test_parity_closures_cases);
    RUN_TEST(test_vm_consumes_every_entry_in_order);
    RUN_TEST(test_341_shadowed_name_leaves_the_env);
    RUN_TEST(test_one_capture_cap_fails_closed_on_both);
    RUN_TEST(test_unchecked_program_is_refused);
    return UNITY_END();
}
