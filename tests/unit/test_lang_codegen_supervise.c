/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_supervise.c
 * @brief The `supervise` stdlib module on both backends (gitea #74;
 *        tests/lang_cases/codegen/167_supervise.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation. The window's timing is pinned under
 * virtual time by the ctest supervise_tests. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Escalation: the third fault in the window gives up with the text. */
void
test_supervise_give_up(void)
{
    assert_codegen_out("supervise_give_up",
                       "fault: top: gave up (2 in 5000 ms): bomb\n"
                       "bomb\nbomb\nbomb\nonce\n");
}

/* A two-level tree: nested give-up texts, children stopped youngest first. */
void
test_supervise_tree_stop_order(void)
{
    assert_codegen_out("supervise_tree_stop_order",
                       "fault: top: gave up (1 in 5000 ms): inner: gave up "
                       "(1 in 5000 ms): bomb\n"
                       "bomb\nbomb\nstop c\nstop a\n"
                       "bomb\nbomb\nstop c\nstop a\nstop x\n");
}

/* PERMANENT, TRANSIENT and TEMPORARY. */
void
test_supervise_restart_types(void)
{
    assert_codegen_out("supervise_restart_types",
                       "fault: p: gave up (2 in 5000 ms): a normal exit\n"
                       "tr start 1\ntr start 2\ntr start 3\n"
                       "perm start 1\nperm start 2\nperm start 3\n"
                       "tmp start 1\n");
}

/* ONE_FOR_ONE, ONE_FOR_ALL and REST_FOR_ONE: start counts per child; a
 * TRANSIENT child that ended normally stays down in a group restart. */
void
test_supervise_group_starts(void)
{
    assert_codegen_out("supervise_group_starts",
                       "starts 1 1 3 1\nstarts 1 3 3 3\nstarts 1 1 3 3\n");
}

/* An outsider's exit during a REST_FOR_ONE drain is handled after it. */
void
test_supervise_rest_for_one_pending(void)
{
    assert_codegen_out("supervise_rest_for_one_pending", "starts 2 3 2\n");
}

/* A member's exit during a ONE_FOR_ALL drain joins the one group restart. */
void
test_supervise_one_for_all_absorb(void)
{
    assert_codegen_out("supervise_one_for_all_absorb", "starts 2 2 2\n");
}

/* A drain after a give-up must not wait on a child whose exit is pending. */
void
test_supervise_pending_give_up(void)
{
    assert_codegen_out("supervise_pending_give_up",
                       "fault: s: gave up (1 in 5000 ms): early\n");
}

/* The Control handle: counters while running, the ordered stop, gave_up. */
void
test_supervise_control(void)
{
    assert_codegen_out("supervise_control",
                       "restarts 2 2 0\nstop flaky\nstop flaky\nstop flaky\n"
                       "stop c\nstop a\nt ended 0\nu 1 1 1\n");
}

/* A watcher waits on its stop channel itself (a `select` recv arm): no
 * helper task per child, against a hand-written watcher of that shape. */
void
test_supervise_tasks_per_child(void)
{
    assert_codegen_out("supervise_tasks_per_child",
                       "extra tasks per child 0 True\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_supervise_give_up);
    RUN_TEST(test_supervise_tree_stop_order);
    RUN_TEST(test_supervise_restart_types);
    RUN_TEST(test_supervise_group_starts);
    RUN_TEST(test_supervise_rest_for_one_pending);
    RUN_TEST(test_supervise_one_for_all_absorb);
    RUN_TEST(test_supervise_pending_give_up);
    RUN_TEST(test_supervise_control);
    RUN_TEST(test_supervise_tasks_per_child);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
