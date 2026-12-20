/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_task_fault.c
 * @brief `await h ! TaskFault`, a contained child's fault as a value (gitea
 *        #1318; tests/lang_cases/codegen/92_task_fault.velo spells each
 *        case). Each case runs on both backends through the loader (the
 *        prelude declares TaskFault) against an ABSOLUTE result.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h> /* remove (a case's file fixture) */

#include "lang_codegen_harness.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Return, typed fail and fault told apart by one match: 1 + 10 + 100. */
void
test_task_fault_crash_exit_error(void)
{
    assert_codegen_loaded_pure_value("task_fault_crash_exit_error", 111);
}

/* The fault's line (7) and the spawn's line (12): line * 1000 + spawn. */
void
test_task_fault_fields(void)
{
    assert_codegen_loaded_pure_value("task_fault_fields", 7012);
}

/* Two crashes then a result: 30 + 100 * 2. */
void
test_task_fault_restart(void)
{
    assert_codegen_loaded_pure_value("task_fault_restart", 230);
}

/* A child's own plain-Domain join fault carries the chained text. */
void
test_task_fault_nested_join(void)
{
    assert_codegen_loaded_pure_value("task_fault_nested_join", 1);
}

/* `!` on the view propagates the value to a caller. The C backend declines
 * an await inside an expression; the bound form below lowers. */
void
test_task_fault_propagates(void)
{
    assert_codegen_gate_declines("task_fault_propagates", 1);
}

/* `!` on a bound view propagates the value to a caller, on both backends. */
void
test_task_fault_propagates_bound(void)
{
    assert_codegen_loaded_pure_value("task_fault_propagates_bound", 1);
}

/* fault(msg) and assert carry their own words. */
void
test_task_fault_fault_and_assert_texts(void)
{
    assert_codegen_loaded_pure_value("task_fault_fault_and_assert_texts", 2);
}

/* A failed comparison's text names both values, on both backends. */
void
test_task_fault_assert_both_sides(void)
{
    assert_codegen_out("task_fault_assert_both_sides",
                       "31 AssertionError\n  left:  \"don't!\"\n"
                       "  right: \"don't\"\n"
                       "33 AssertionError: one call\n  left:  1\n"
                       "  right: 2\n"
                       "35 AssertionError\n  left:  4\n  right: 5\n"
                       "37 AssertionError\n  left:  [1, \"a\"]\n"
                       "  right: (1, \"b\")\n"
                       "39 AssertionError\n  left:  6\n  right: [4, 5]\n"
                       "41 AssertionError\n  left:  4\n  right: [4, 5]\n"
                       "44 AssertionError\n  left:  8\n  right: 9\n"
                       "46 AssertionError\n  left:  Tint.WARM\n"
                       "  right: Tint.COLD\n"
                       "48 AssertionError\n  left:  #Cell\n"
                       "  right: Cell(3)\n"
                       "51 AssertionError\n  left:  2\n  right: 2\n"
                       "54 AssertionError\n  left:  2\n  right: 3\n"
                       "56 AssertionError\n  left:  7\n  right: None\n"
                       "58 index out of range\n");
}

/* A 150-byte text is cut to the 104-byte carry: 100 bytes and the mark. */
void
test_task_fault_long_text_cut(void)
{
    assert_codegen_loaded_pure_value("task_fault_long_text_cut", 103);
}

/* A generic task's clone is named as written. */
void
test_task_fault_generic_name(void)
{
    assert_codegen_loaded_pure_value("task_fault_generic_name", 1);
}

/* A fault in the child's own defer is the fault the value carries. */
void
test_task_fault_defer_fault(void)
{
    assert_codegen_loaded_pure_value("task_fault_defer_fault", 1);
}

/* A child that returns gives the ok half. */
void
test_task_fault_ok_half(void)
{
    assert_codegen_loaded_pure_value("task_fault_ok_half", 42);
}

/* A cancelled child is not a fault: the view still raises, on both
 * backends. */
void
test_task_fault_cancelled_raises(void)
{
    assert_case_vm_fails("task_fault_cancelled_raises");
    assert_codegen_loaded_pure("task_fault_cancelled_raises");
}

/* A `-> None` child: one result (1) and one crash (10). */
void
test_task_fault_none_child(void)
{
    assert_codegen_loaded_pure_value("task_fault_none_child", 11);
}

/* A `-> str` child's ok half crosses by reference: len("hi!") + 10. */
void
test_task_fault_str_child(void)
{
    assert_codegen_loaded_pure_value("task_fault_str_child", 13);
}

/* A struct ok half: 3 * 4 + 100. */
void
test_task_fault_struct_child(void)
{
    assert_codegen_loaded_pure_value("task_fault_struct_child", 112);
}

/* Two error types and the fault in one set: 1 + 10 + 700 + 1000. */
void
test_task_fault_multi_error(void)
{
    assert_codegen_loaded_pure_value("task_fault_multi_error", 1711);
}

/* bool, float, List and tuple payload reads: 1 + 5 + 45 + 702, then four
 * crashes. */
void
test_task_fault_scalar_list_children(void)
{
    assert_codegen_loaded_pure_value("task_fault_scalar_list_children", 4753);
}

/* An inline spawn's view and a view in a nested if: 0 + 100 + 10 + 100. */
void
test_task_fault_inline_nested(void)
{
    assert_codegen_loaded_pure_value("task_fault_inline_nested", 210);
}

/* `case r = await h ! TaskFault:` in a select: 0 + 100 + 6. */
void
test_task_fault_select_arm(void)
{
    assert_codegen_loaded_pure_value("task_fault_select_arm", 106);
}

/* The same over children that return None (gitea #1351): 1 + 100 + 1. */
void
test_task_fault_select_arm_none_child(void)
{
    assert_codegen_loaded_pure_value("task_fault_select_arm_none_child", 102);
}

/* The design note's Program 3: a select view over a child whose own plain
 * Domain faults carries the child's name. */
void
test_task_fault_select_nested(void)
{
    assert_codegen_loaded_pure_value("task_fault_select_nested", 1);
}

/* A cancelled child under a select view still raises, on both backends. */
void
test_task_fault_select_cancelled(void)
{
    assert_case_vm_fails("task_fault_select_cancelled");
    assert_codegen_loaded_pure("task_fault_select_cancelled");
}

/* A select view over a `str ! Busy` child: len("abc") + 10 + 100. */
void
test_task_fault_select_fallible(void)
{
    assert_codegen_loaded_pure_value("task_fault_select_fallible", 113);
}

/* One capture name at three types across two selects (a view arm beside a
 * plain `str` arm and a timeout arm, then a plain arm beside a view arm), in
 * a loop: (0 + 1000) + (100 + 2000) + (4 + 3000). */
void
test_task_fault_select_mixed(void)
{
    assert_codegen_loaded_pure_value("task_fault_select_mixed", 6104);
}

/* The view in every block context: if / elif / else and a while body
 * (306), a struct method body (33), a match arm and a select arm's body
 * (1100), and a `with <file>` block (3). */
void
test_task_fault_block_contexts(void)
{
    assert_codegen_loaded_pure_value("task_fault_ctx_branches", 306);
    assert_codegen_loaded_pure_value("task_fault_ctx_method", 33);
    assert_codegen_loaded_pure_value("task_fault_ctx_match_select", 1100);
}

/* The view inside a `with <file>` block: the child's name, written and read
 * back (3 bytes). The language has no file-delete: the fixture is removed
 * here, before too, in case an earlier failed run left it. */
void
test_task_fault_with_file(void)
{
    (void)remove("velo_task_fault_ctx.tmp");
    assert_codegen_loaded_pure_value("task_fault_ctx_with_file", 3);
    (void)remove("velo_task_fault_ctx.tmp");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_task_fault_crash_exit_error);
    RUN_TEST(test_task_fault_fields);
    RUN_TEST(test_task_fault_restart);
    RUN_TEST(test_task_fault_nested_join);
    RUN_TEST(test_task_fault_propagates);
    RUN_TEST(test_task_fault_propagates_bound);
    RUN_TEST(test_task_fault_fault_and_assert_texts);
    RUN_TEST(test_task_fault_assert_both_sides);
    RUN_TEST(test_task_fault_long_text_cut);
    RUN_TEST(test_task_fault_generic_name);
    RUN_TEST(test_task_fault_defer_fault);
    RUN_TEST(test_task_fault_ok_half);
    RUN_TEST(test_task_fault_cancelled_raises);
    RUN_TEST(test_task_fault_none_child);
    RUN_TEST(test_task_fault_str_child);
    RUN_TEST(test_task_fault_struct_child);
    RUN_TEST(test_task_fault_multi_error);
    RUN_TEST(test_task_fault_scalar_list_children);
    RUN_TEST(test_task_fault_inline_nested);
    RUN_TEST(test_task_fault_select_arm);
    RUN_TEST(test_task_fault_select_arm_none_child);
    RUN_TEST(test_task_fault_select_nested);
    RUN_TEST(test_task_fault_select_cancelled);
    RUN_TEST(test_task_fault_select_fallible);
    RUN_TEST(test_task_fault_select_mixed);
    RUN_TEST(test_task_fault_block_contexts);
    RUN_TEST(test_task_fault_with_file);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
