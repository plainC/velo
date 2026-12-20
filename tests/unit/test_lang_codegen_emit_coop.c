/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_emit_coop.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Named `break`/`continue` out of park-free loops, the `coop` loop's
 * reduction charge, and the emission-order pins of those jumps.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* gitea #394 — a labelled jump out of a PARK-FREE loop an async walker
 * meets. Each `label_escape_*` case is pinned by its ABSOLUTE VM answer and
 * by parity (assert_codegen_value); codegen_parity_asan runs them
 * instrumented. Before the fix every lowering case here hard-failed
 * `--emit-c` ("named break/continue target does not resolve to an enclosing
 * loop") — neither a decline nor a lowering. */
static void
test_codegen_label_escape_parity(void)
{
    assert_codegen_value("label_escape_defer_domain_continue", 97);
    assert_codegen_value("label_escape_defer_domain_break_depth3", 64);
    assert_codegen_value("label_escape_coop_indexed_for", 62);
    assert_codegen_value("label_escape_in_domain_body", 70);
    assert_codegen_value("label_escape_if_and_match_wrapped", 58);
    assert_codegen_value("label_escape_sync_task_gen_for", 100);
}

/* gitea #563 S6: a labelled jump out of a park-free loop whose head is NOT
 * resumable (a lazy generator pull) — the loop lowers SYNC and the jump is
 * the sync lowerer's goto into the walker's loop (lower_walker_outer_jump);
 * in a generator body, into the step walker's loop. Absolute answers (each
 * declined, named, from #394 until S6; the VM's answers are these). */
static void
test_codegen_label_escape_sync_outer_jump(void)
{
    assert_codegen_value("label_escape_async_gen_for", 38);
    assert_codegen_value("label_escape_generator_body", 50);
    assert_codegen_value("label_escape_branch_match_gen_for", 10);
    /* The jump really leaves the sync C loop: the lazy pull is a C
     * `for (;;)` and the `continue outer` inside it is a goto to the
     * walker loop's `_cont` label, not a C `continue;`. */
    char *t = scope_case_text("label_escape_async_gen_for");
    const char *pull = strstr(t, "for(;;){");
    TEST_ASSERT_NOT_NULL_MESSAGE(pull, "the lazy pull is a sync C loop");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(pull, "gotovelo__main_loop0_cont;"),
                                 "the jump is a goto into the walker loop");
    free(t);
}

/* DEC-63-5 / gitea #563 S6: a named jump past a `coop` loop charges the
 * crossed loop's reduction ON THE JUMP (its back-edge, where the budget
 * check sits, is skipped) — then jumps. */
static void
test_codegen_coop_crossing_charges_budget(void)
{
    char *t = scope_case_text("named_loop_coop_crossing");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_coop_tick_charge(&velo__coop,1);"
                  "gotovelo__main_loop0_done;"),
        "the crossing break charges one reduction before its goto");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "if(velo_coop_tick(&velo__coop)){"),
        "the back-edge asks the shared yield rule (velo/lang/coop_tick.h)");
    free(t);
}

/* gitea #563 S6: the class-B rows that lowered for the first time, each
 * against an ABSOLUTE stdout (assert_codegen_out compiles, runs, and checks
 * both backends against it) — a `return` in a `coop` loop, a named jump
 * crossing one, a generator's match-arm break and named jumps, a labelled
 * jump out of a sync-lowered loop, a buried escape in a Domain body. */
static void
test_codegen_s6_plan_edges(void)
{
    assert_codegen_out("s6_coop_while_return_defer", "ret\ndefer 4\n");
    assert_codegen_out("s6_coop_for_return_spawned", "f defer 15\n15\n");
    assert_codegen_out("s6_coop_return_in_domain", "leaving\ndom defer 6\n");
    assert_codegen_out("s6_coop_return_nested_match", "34\n");
    assert_codegen_out("s6_coop_crossing_continue_defer", "520\n");
    assert_codegen_out("s6_coop_crossing_domain", "23\n");
    assert_codegen_out("s6_gen_match_arm_break", "1\n2\n4\n5\n6\n18\n");
    assert_codegen_out("s6_gen_named_jumps",
                       "10\n11\n12\n13\n1\n2\n3\n20\n21\n30\n31\n32\n"
                       "33\n1\n2\n40\n41\n42\n345\n");
    assert_codegen_out("s6_label_escape_coop_dict", "4007\n");
    assert_codegen_out("s6_label_escape_park_lazy_rewind", "48\n");
    assert_codegen_out("s6_domain_if_return",
                       "outer defer\n3\nearly\nouter defer\n500\n");
    assert_codegen_value("s6_domain_if_return_unawaited", 99);
    assert_codegen_value("s6_domain_match_return", 99);
    assert_codegen_out("s6_recv_tail_fail_in_domain", "kid done\nbad 2\n");
    assert_codegen_out("s6_recv_tail_tryprop_in_domain", "kid done\nbad 2\n");
    assert_codegen_out("s6_domain_match_tryprop",
                       "dom defer\n13\ndom defer\nscan undo\nbad 3\n");
}

/* The sub-shape that stays a VM-only DECLINE (the VM answer, and a refused
 * --emit-c): a jump from a sync-lowered loop that leaves a `with Domain()`
 * owes its join, a park (gitea #563 S6). The decline's RULE TEXT is pinned
 * by the system suite's why_not_native_label_escape_domain_join row. */
static void
test_codegen_label_escape_declines(void)
{
    /* The gates' IF/MATCH escape terms (domain_branch_ok, async_branch_ok):
     * dropping one silently mislowered this instead of declining. */
    assert_codegen_declines("label_escape_declines_domain_if_gen_for", 21);
}

/* @p needles must each occur in @p from, strictly in order, before @p to. */
static void
assert_in_order(const char *from, const char *to, const char *const *needles,
                size_t n, const char *msg)
{
    TEST_ASSERT_NOT_NULL_MESSAGE(from, msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(to, msg);
    const char *p = from;
    for (size_t i = 0; i < n; i++) {
        const char *q = strstr(p, needles[i]);
        TEST_ASSERT_TRUE_MESSAGE(q != NULL && q < to, needles[i]);
        p = q + strlen(needles[i]);
    }
}

static void
test_codegen_label_escape_emission(void)
{
    /* ASYNC, crossing a Domain: `break outer` from the (now resumable)
     * inner loop inside the Domain body runs the Domain's own defer, JOINS
     * the Domain, runs the outer pass's defer, rewinds every level it
     * leaves innermost first (the inner loop's future mark, then the outer
     * loop's arena and future marks), and only then jumps. */
    char *t = scope_case_text("label_escape_in_domain_body");
    const char *brk =
        strstr(t, "if(!(((j==((int64_t)3))&&(i==((int64_t)5))))){");
    const char *bgo =
        brk != NULL ? strstr(brk, "gotovelo__main_loop0_done;") : NULL;
    static const char *const brk_order[] = {
        "total=velo_lang_iadd(total,((int64_t)1000));",
        "velo_nursery_drain(&velo__t->velo__nursery[0]",
        "velo_nursery_fini(&velo__t->velo__nursery[0]);",
        "((s)->velo__len)",
        "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
        "velo__t->velo__scope1_fmark);"
        "velo_arena_rewind(velo__arena,velo__t->velo__scope0_amark);"
        "velo_lang_region_pool_rewind(velo__regions,"
        "velo__t->velo__scope0_rmark);velo_lang_future_pool_rewind("
        "&velo__t->velo__futures,velo__t->velo__scope0_fmark);"
        "gotovelo__main_loop0_done;",
    };
    if (brk == NULL || bgo == NULL) {
        free(t);
        TEST_FAIL_MESSAGE("the jump's guarding `if` or its goto is missing");
        return;
    }
    assert_in_order(brk, bgo + 1, brk_order,
                    sizeof brk_order / sizeof brk_order[0],
                    "break outer: defer, join, defer, rewinds, goto");
    /* `continue outer`: the same order, but the TARGET's own rewind is left
     * to its `_cont` label — only the inner level rewinds before the goto. */
    const char *cnt =
        strstr(t, "if(!(((j==((int64_t)2))&&(i==((int64_t)3))))){");
    const char *cgo =
        cnt != NULL ? strstr(cnt, "gotovelo__main_loop0_cont;") : NULL;
    static const char *const cnt_order[] = {
        "total=velo_lang_iadd(total,((int64_t)1000));",
        "velo_nursery_drain(&velo__t->velo__nursery[0]",
        "((s)->velo__len)",
        "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
        "velo__t->velo__scope1_fmark);gotovelo__main_loop0_cont;",
    };
    if (cnt == NULL || cgo == NULL) {
        free(t);
        TEST_FAIL_MESSAGE("the jump's guarding `if` or its goto is missing");
        return;
    }
    assert_in_order(cnt, cgo + 1, cnt_order,
                    sizeof cnt_order / sizeof cnt_order[0],
                    "continue outer: defer, join, defer, inner rewind, goto");
    free(t);

    /* gitea #394's own shape: no Domain on the edge (the Domain is a sibling
     * statement) — the outer pass's defer, then the inner level's rewind,
     * then the goto to the outer loop's `_cont` label. */
    t = scope_case_text("label_escape_defer_domain_continue");
    cnt = strstr(t, "if(!(((j==((int64_t)2))&&(i==((int64_t)3))))){");
    cgo = cnt != NULL ? strstr(cnt, "gotovelo__main_loop0_cont;") : NULL;
    static const char *const issue_order[] = {
        "((s)->velo__len)",
        "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
        "velo__t->velo__scope1_fmark);gotovelo__main_loop0_cont;",
    };
    if (cnt == NULL || cgo == NULL) {
        free(t);
        TEST_FAIL_MESSAGE("the jump's guarding `if` or its goto is missing");
        return;
    }
    assert_in_order(cnt, cgo + 1, issue_order,
                    sizeof issue_order / sizeof issue_order[0],
                    "continue outer: defer, inner rewind, goto");
    const char *join = strstr(cnt, "velo_nursery_drain");
    TEST_ASSERT_TRUE_MESSAGE(join == NULL || join > cgo,
                             "an edge that crosses no Domain joins nothing");
    free(t);

    /* SYNC task: the lazy generator `for` stays a real C loop, and its
     * `continue outer` keeps the sync multi-level edge — the defer, then
     * the instance's rewind, then the goto. */
    t = scope_case_text("label_escape_sync_task_gen_for");
    cnt = strstr(t,
                 "if((j==velo_lang_iadd(i,((int64_t)2)))&&(i==((int64_t)3))){");
    cgo = cnt != NULL ? strstr(cnt, "gotovelo__loop0_cont;") : NULL;
    static const char *const sync_order[] = {
        "((s)->velo__len)",
        "velo_arena_rewind(velo__arena,velo__amark1);gotovelo__loop0_cont;",
    };
    if (cnt == NULL || cgo == NULL) {
        free(t);
        TEST_FAIL_MESSAGE("the jump's guarding `if` or its goto is missing");
        return;
    }
    assert_in_order(cnt, cgo + 1, sync_order,
                    sizeof sync_order / sizeof sync_order[0],
                    "sync continue outer: defer, instance rewind, goto");
    free(t);
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_codegen_label_escape_parity);
    RUN_TEST(test_codegen_label_escape_declines);
    RUN_TEST(test_codegen_label_escape_sync_outer_jump);
    RUN_TEST(test_codegen_coop_crossing_charges_budget);
    RUN_TEST(test_codegen_s6_plan_edges);
    RUN_TEST(test_codegen_label_escape_emission);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
