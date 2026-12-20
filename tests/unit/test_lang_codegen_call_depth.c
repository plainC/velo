/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_call_depth.c
 * @brief gitea #1319: runaway recursion faults the task with `call depth
 *        exceeded` on both backends, at the same call
 *        (tests/lang_cases/codegen/107_call_depth.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdlib.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

static const char *const k_depth_msg = "call depth exceeded";

/* Under TSan a native recursion down to the stack floor overflows TSan's own
 * fixed-size shadow call stack first (a SEGV inside libtsan), so the cases
 * that recurse to the floor natively are ignored there; the rest still run.
 * GCC says TSan with __SANITIZE_THREAD__, clang with __has_feature. */
#if defined(__SANITIZE_THREAD__)
#define CALL_DEPTH_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define CALL_DEPTH_UNDER_TSAN 1
#endif
#endif
#if defined(CALL_DEPTH_UNDER_TSAN)
#define SKIP_FLOOR_UNDER_TSAN()                                                \
    TEST_IGNORE_MESSAGE("recursing to the stack floor overflows TSan's "       \
                        "shadow call stack first")
#else
#define SKIP_FLOOR_UNDER_TSAN()                                                \
    do {                                                                       \
    } while (0)
#endif

/* Self recursion and a method's: the fault names the recursive call's
 * statement in the innermost frame, the VM's position. */
void
test_call_depth_self_and_method(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_fault_position_msg_after("call_depth_self", "return deep(n + 1) + 1",
                                    "start\n", k_depth_msg);
    assert_fault_position_msg("call_depth_method",
                              "return self.down(n + 1) + 1", k_depth_msg);
}

/* A cycle through several tasks, or through a function value, faults at
 * the recursion plan's guard point on both backends: the call that closes
 * the cycle in a source-order walk, the call through the value. */
void
test_call_depth_cycles_fault_at_the_guard_point(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_fault_position_msg_after("call_depth_mutual", "return a(n + 1) + 1",
                                    "start\n", k_depth_msg);
    assert_fault_position_msg("call_depth_func_value", "return f(n) + 1",
                              k_depth_msg);
}

/* Recursion through a task or a method that PARKS: natively each call is a
 * hidden child the full task registry finally refuses, which reports the
 * VM's call depth too. */
void
test_call_depth_parking(void)
{
    assert_fault_position_msg_after(
        "call_depth_parking", "return rec(n + 1) + 1", "start\n", k_depth_msg);
    assert_fault_position_msg("call_depth_parking_method",
                              "return self.down(n + 1) + 1", k_depth_msg);
}

/* An isolated child that recurses away is contained like any fault: its
 * sibling's value comes back. */
void
test_call_depth_contained(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_codegen_value("call_depth_contained", 5);
}

/* Twenty thousand frames are well above the floor on both backends. */
void
test_call_depth_deep_recursion_runs(void)
{
    assert_codegen_value("call_depth_deep_ok", 20000 % 256);
}

/* How often @p needle occurs in case @p name's generated C. */
static int
case_count(const char *name, const char *needle)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    int n = count_occurrences(text, needle);
    free(text);
    return n;
}

/* Only a call inside a cycle of the call graph carries the guard: fact's
 * call of itself, not main's calls of fact and leaf. */
void
test_call_depth_guards_cycles_only(void)
{
    assert_codegen_value("call_depth_guards_cycles_only", 121);
    TEST_ASSERT_EQUAL_INT(
        1, case_count("call_depth_guards_cycles_only", "velo_cg_call_depth("));
}

/* An infallible program with nothing to unwind takes the fatal form: the
 * same fault line, the process ended at the guard, no latch (stdout and the
 * status through the real driver: the parity.sh rows in codegen_parity.py's
 * run_codegen_parity_tests). */
void
test_call_depth_fatal_form(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_codegen_exit_fault_line("call_depth_fatal_self",
                                   "return deep(n + 1) + 1", k_depth_msg);
    /* No exit path: the guard's end must read as a way out of the function
     * (-Werror=infinite-recursion), and the fault line is the same. */
    assert_codegen_exit_fault_line("call_depth_fatal_noexit",
                                   "return deep(n + 1) + 1", k_depth_msg);
    assert_codegen_exit_fault_line("call_depth_fatal_void", "vo(n + 1)",
                                   k_depth_msg);
    assert_codegen_exit_fault_line("call_depth_fatal_str",
                                   "return deep(n + 1) + \"x\"", k_depth_msg);
    assert_codegen_exit_fault_line("call_depth_fatal_mutual",
                                   "return a(n + 1) + 1", k_depth_msg);
    TEST_ASSERT_EQUAL_INT(
        1, case_count("call_depth_fatal_self", "velo_lang_call_depth_end("));
    TEST_ASSERT_EQUAL_INT(
        1, case_count("call_depth_fatal_self", "VELO_CG_MAIN_FALLIBLE 0"));
    assert_codegen_value("call_depth_fatal_unguarded_leaf", 121);
    TEST_ASSERT_EQUAL_INT(1, case_count("call_depth_fatal_unguarded_leaf",
                                        "velo_lang_call_depth_end("));
}

/* The fatal form's gate: a defer, a spawn or a `with` block makes the program
 * fallible instead, so the fault unwinds through them as on the VM. */
void
test_call_depth_unwind_surface_makes_it_fallible(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_fault_position_msg_after("call_depth_defer_unwinds",
                                    "return deep(n + 1) + 1",
                                    "start\ncleanup\n", k_depth_msg);
    TEST_ASSERT_EQUAL_INT(
        1, case_count("call_depth_defer_unwinds", "VELO_CG_MAIN_FALLIBLE 1"));
    TEST_ASSERT_EQUAL_INT(1, case_count("call_depth_defer_unwinds",
                                        "velo_cg_call_depth(velo__err)"));
    TEST_ASSERT_EQUAL_INT(
        0, case_count("call_depth_defer_unwinds", "velo_lang_call_depth_end("));
    assert_codegen_value("call_depth_spawn_unwinds", 5);
    TEST_ASSERT_EQUAL_INT(
        1, case_count("call_depth_spawn_unwinds", "VELO_CG_MAIN_FALLIBLE 1"));
}

/* A recursion through a dunder the runtime calls with no call in the
 * source (gitea #1466): the guarded dunder's entry faults, naming the
 * statement that rendered, hashed or compared, on both backends. The
 * __iter__ shape is an ordinary call and was bounded already. */
void
test_call_depth_implicit_dunders(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_fault_position_msg_after("call_depth_dunder_str_fstring",
                                    "return f\"<{self}>\"", "start\n",
                                    k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_str_list",
                                    "return str(xs)", "start\n", k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_hash_set",
                                    ".add(self.copy())", "start\n",
                                    k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_eq_dict",
                                    "return other in d", "start\n",
                                    k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_iter", "for x in self",
                                    "start\n", k_depth_msg);
    TEST_ASSERT_EQUAL_INT(1, case_count("call_depth_dunder_str_fstring",
                                        "    velo_cg_call_depth(velo__err);"));
}

/* A dunder cycle through a call the static graph cannot follow (a protocol
 * dispatch, a function value) faults at that guard point; one under a
 * derived dunder names the user's statement; a cycle mixing an explicit
 * dunder call and an implicit render has one check point per lap, so both
 * backends stop at the same one. */
void
test_call_depth_implicit_dunder_cycles_agree(void)
{
    SKIP_FLOOR_UNDER_TSAN();
    assert_fault_position_msg_after("call_depth_dunder_protocol",
                                    "return pick(self.n).show()", "start\n",
                                    k_depth_msg);
    /* no unwind surface and no guarded dunder: the fatal form */
    assert_codegen_exit_fault_line("call_depth_dunder_func_value", "return g()",
                                   k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_derived_str",
                                    "return str(S(Foo(self.n)))", "start\n",
                                    k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_derived_eq",
                                    "return S(Foo(self.n)) == S(Foo(other.n))",
                                    "start\n", k_depth_msg);
    assert_fault_position_msg_after("call_depth_dunder_mixed",
                                    "return t(A(self.n + 1))", "start\n",
                                    k_depth_msg);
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
    RUN_TEST(test_call_depth_self_and_method);
    RUN_TEST(test_call_depth_cycles_fault_at_the_guard_point);
    RUN_TEST(test_call_depth_parking);
    RUN_TEST(test_call_depth_contained);
    RUN_TEST(test_call_depth_deep_recursion_runs);
    RUN_TEST(test_call_depth_guards_cycles_only);
    RUN_TEST(test_call_depth_fatal_form);
    RUN_TEST(test_call_depth_unwind_surface_makes_it_fallible);
    RUN_TEST(test_call_depth_implicit_dunders);
    RUN_TEST(test_call_depth_implicit_dunder_cycles_agree);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
