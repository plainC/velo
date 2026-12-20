/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_recursion_plan.c
 * @brief The shared recursion plan (velo/lang/recursion_plan.h, gitea #1319):
 *        which calls are guard points, and that the VM faults a runaway
 *        recursion at one (tests/lang_cases/recursion_plan.velo).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/loader.h"
#include "velo/lang/recursion_plan.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h"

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
    const velo_lang_recursion_plan_t *plan;
    char lines[256];
    size_t len;
    size_t count;
} guard_lines_t;

static velo_ast_visit_t
guard_lines_visit(const velo_ast_node_t *n, void *ctx)
{
    guard_lines_t *g = ctx;
    if (n->kind == VELO_AST_CALL &&
        velo_lang_recursion_plan_guards(g->plan, n)) {
        int w = snprintf(g->lines + g->len, sizeof g->lines - g->len, "%s%u",
                         g->len > 0 ? "," : "", (unsigned)n->line);
        TEST_ASSERT_TRUE(w > 0 && (size_t)w < sizeof g->lines - g->len);
        g->len += (size_t)w;
        g->count++;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The source lines of case @p name's guard points, in walk order, are
 * exactly @p want (comma-separated, "" for none), read off the case's own
 * module; the plan holds @p prelude more in the prelude it is merged with. */
static void
assert_guard_lines_in(const char *name, const char *want, size_t prelude)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("recursion_plan", name, &loaded, &diag),
        name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_recursion_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_recursion_plan_create(loaded.merged, &plan));
    uint16_t mod = 0;
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 4 &&
            memcmp(d->text, "main", 4) == 0) {
            mod = d->mod_id;
        }
    }
    guard_lines_t g = {.plan = plan};
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->mod_id == mod && d->kind != VELO_AST_IMPORT) {
            (void)velo_ast_visit(d, guard_lines_visit, &g);
        }
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, g.lines, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(
        g.count + prelude, velo_lang_recursion_plan_count(plan), name);
    velo_lang_recursion_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* assert_guard_lines_in for a case that reaches no prelude guard point. */
static void
assert_guard_lines(const char *name, const char *want)
{
    assert_guard_lines_in(name, want, 0);
}

/* Case @p name faults on the VM with `call depth exceeded` at @p line:@p col,
 * a guard point's statement. */
static void
assert_vm_depth_fault(const char *name, uint32_t line, uint32_t col)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("recursion_plan", name, &loaded, &diag),
        name);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("call depth exceeded", diag.msg, name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(line, diag.line, name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(col, diag.col, name);
    velo_lang_loaded_free(&loaded);
}

/* The guarded dunders of case @p name, as `Owner.method` in program order,
 * are exactly @p want (comma-separated, "" for none). */
static void
assert_guarded_dunders(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("recursion_plan", name, &loaded, &diag),
        name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_recursion_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_recursion_plan_create(loaded.merged, &plan));
    char got[256] = "";
    size_t len = 0;
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || d->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < d->b->items.count; m++) {
            const velo_ast_node_t *md = d->b->items.items[m];
            if (!velo_lang_recursion_plan_guards_dunder(plan, md)) {
                continue;
            }
            int w = snprintf(got + len, sizeof got - len, "%s%.*s.%.*s",
                             len > 0 ? "," : "", (int)d->text_len, d->text,
                             (int)md->text_len, md->text);
            TEST_ASSERT_TRUE(w > 0 && (size_t)w < sizeof got - len);
            len += (size_t)w;
        }
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, got, name);
    velo_lang_recursion_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A call of the declaration itself is a back edge, each of them. */
void
test_self_recursion_guards_its_own_calls(void)
{
    assert_guard_lines("rp_self", "4");
    assert_guard_lines("rp_two_self_calls", "6,6");
    assert_guard_lines("rp_method", "8");
}

/* A cycle through several tasks is guarded once, at the call that closes it
 * in a walk from the first declared: wherever the VM's frame budget runs out
 * in the cycle, it faults there. */
void
test_a_cycle_is_guarded_where_the_walk_closes_it(void)
{
    assert_guard_lines("rp_mutual", "8");
    assert_guard_lines("rp_three_cycle", "12");
}

/* A call the static graph cannot follow is always a guard point. */
void
test_dynamic_calls_are_guard_points(void)
{
    assert_guard_lines("rp_func_value", "4");
    assert_guard_lines("rp_protocol", "16");
}

/* A default value's calls are guard points (they run in the frame of the
 * call that leaves the argument out). A function handed to `sorted` is called
 * back through the prelude's `key` parameter: that call is the guard point,
 * and the fault names the case's own statement. */
void
test_defaults_and_callbacks_are_guard_points(void)
{
    assert_guard_lines("rp_param_default", "2");
    assert_guard_lines("rp_field_default", "4");
    assert_guard_lines_in("rp_callback", "", 1);
    assert_vm_depth_fault("rp_param_default", 8, 5);
    assert_vm_depth_fault("rp_field_default", 8, 5);
    assert_vm_depth_fault("rp_callback", 4, 5);
}

/* No cycle, no guard point; a spawn of oneself starts a task. */
void
test_no_recursion_no_guard(void)
{
    assert_guard_lines("rp_none", "");
}

/* The VM checks its frame budget only at the guard points, so a runaway
 * recursion faults at one, whichever call of the cycle reached the budget
 * first. */
void
test_vm_faults_at_the_guard_point(void)
{
    assert_vm_depth_fault("rp_self", 4, 5);
    assert_vm_depth_fault("rp_method", 8, 9);
    assert_vm_depth_fault("rp_mutual", 8, 5);
    assert_vm_depth_fault("rp_three_cycle", 12, 5);
    assert_vm_depth_fault("rp_func_value", 4, 5);
}

/* A dunder the runtime calls (print, str(), a keyed container) is guarded
 * only on a cycle through its implicit edges, and every explicit call of
 * a guarded one is a guard point (gitea #1466). */
void
test_implicit_dunders_guarded_on_a_cycle_only(void)
{
    assert_guarded_dunders("rp_dunder_cycle", "Loop.__str__");
    assert_guard_lines("rp_dunder_cycle", "25");
    assert_guarded_dunders("rp_dunder_none", "");
    assert_guard_lines("rp_dunder_none", "");
    assert_vm_depth_fault("rp_dunder_cycle", 20, 5);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_self_recursion_guards_its_own_calls);
    RUN_TEST(test_a_cycle_is_guarded_where_the_walk_closes_it);
    RUN_TEST(test_dynamic_calls_are_guard_points);
    RUN_TEST(test_defaults_and_callbacks_are_guard_points);
    RUN_TEST(test_no_recursion_no_guard);
    RUN_TEST(test_vm_faults_at_the_guard_point);
    RUN_TEST(test_implicit_dunders_guarded_on_a_cycle_only);
    return UNITY_END();
}
