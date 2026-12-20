/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_served.c
 * @brief `served Dict[K, V]` on both backends (gitea #1189 S1:
 *        tests/lang_cases/codegen/120_served_dict.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. Every op is one request to the owner task and one reply, so
 * every op parks; a missing key and an update's operator fault come back from
 * the owner and fault at the op on both. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_call_kind.h" /* VELO_AST_CALL_BUILTIN_SERVED_UPDATE */
#include "velo/lang/loader.h"        /* velo_lang_loaded_t */
#include "velo/lang/vm.h"            /* velo_lang_run_vm */
#include "velo/scheduler.h"          /* velo_scheduler_reset_ids */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h" /* velo_case_load */
#include "unity.h"

#if VELO_CG_RUNS

/* The VM run of @p name fails, its error text holding @p want (the native
 * side's is assert_codegen_stderr_needle_count's). */
static void
assert_vm_fails_with(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    velo_lang_loaded_free(&loaded);
}

/* The native run of @p name writes @p want to its stderr exactly once. */
static void
assert_native_stderr_holds(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    char err[4096] = {0};
    codegen_compile_run_capture_stderr(loaded.merged, err, sizeof err);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, count_occurrences(err, want), err);
    velo_lang_loaded_free(&loaded);
}

/* Every op on int keys, the augmented operators each once, float and bool
 * values. */
void
test_served_ops_int(void)
{
    assert_codegen_out("served_ops_int", "11 20 2 True False True\n11 -1\n"
                                         "0 12\n1 False\n0.125 2.5\n"
                                         "True False True\n");
}

/* str keys and values are copied in and out: an overwrite after a read
 * leaves the read's string intact; bytes keys too. */
void
test_served_ops_str(void)
{
    assert_codegen_out("served_ops_str",
                       "5 v45 v49\nv46 changed none True False\n4 False\n"
                       "42 1\n15 False\n");
}

/* Every block context: if/elif/else, for, while (its body and its
 * condition), a method, a match arm and a match subject, a Domain body, a
 * select arm, an f-string and reads nested in an expression. */
void
test_served_block_contexts(void)
{
    assert_codegen_out("served_block_contexts",
                       "four 104\nrect 3\none is 99\n2 3 1\ngot 71 71\n"
                       "9 -9 5\nsum 680\nf-string 99 and 9\n365\n");
}

/* Eight workers' updates: none is lost, the owner applies one at a time. */
void
test_served_workers(void)
{
    assert_codegen_out("served_workers", "8000 18 999 999\n");
}

/* The copy-in takes a Dict's entries, not the Dict; `served` is still an
 * ordinary name. */
void
test_served_copy_in(void)
{
    assert_codegen_out("served_copy_in", "2 a B False b\n11 2 2\n8\n");
}

/* A cancel landing on a worker parked on its op abandons the request; the
 * Dict keeps serving (codegen_parity_asan runs it instrumented). */
void
test_served_cancel_parked(void)
{
    assert_codegen_out("served_cancel_parked", "True 2\n");
}

/* The owner's answers that are faults fault at the op on both backends. */
void
test_served_faults(void)
{
    assert_fault_position_msg_after("served_get_missing", "print(d[2])",
                                    "before\n", "key not found");
    assert_fault_position_msg_after("served_del_missing", "del d[\"b\"]",
                                    "before\n", "key not found");
    assert_fault_position_msg_after("served_update_missing", "[5] += 1",
                                    "before\n", "key not found");
    assert_fault_position_msg_after("served_update_div_zero", "[1] //= 0",
                                    "before\n", "division by zero");
}

/* An owner parked on its doorbell is no task the run waits for: a program
 * that deadlocks with a served Dict live still reports the deadlock, after
 * draining the parked task's defer. */
void
test_served_deadlock_reported(void)
{
    static const char want[] =
        "deadlock: every task is waiting and nothing can wake one";
    assert_codegen_out("served_deadlock_reported", "before 1\nmain cleanup\n");
    assert_vm_fails_with("served_deadlock_reported", want);
    /* Native: the driver's one report line. */
    assert_native_stderr_holds("served_deadlock_reported", want);
}

/* A method call whose receiver's struct index equals a served op's kind is a
 * method call: the program lowers natively and agrees with the VM. */
/* The case's 192 structs reach past every served and shared kind. The case is
 * generated: raise --structs in tools/gen_served_op_case.py, rerun it, and
 * update the expected sum below (the sum of 0..N-1). */
_Static_assert(VELO_AST_CALL_BUILTIN_SERVED_UPDATE < 192 &&
                   VELO_AST_CALL_BUILTIN_SHARED_GET < 192,
               "raise --structs in tools/gen_served_op_case.py, regenerate "
               "120_served_op_method_call.velo, update the expected sum");

void
test_served_op_is_never_a_method_call(void)
{
    assert_codegen_out("served_op_is_never_a_method_call", "18336\n");
}

/* A served op in a recv loop's tail is a second park in the loop body. */
void
test_served_recv_loop_tail(void)
{
    assert_codegen_out("served_recv_loop_tail", "3 4\n");
}

/* The run's stop sweep never shows a running task a stopped owner: when a
 * child's fault ends the run while its siblings update the Dict, the one
 * fault line is the child's on both backends, and the defer drains after
 * it. */
void
test_served_fault_ends_run(void)
{
    assert_codegen_out("served_fault_ends_run", "main cleanup\n");
    assert_vm_fails_with("served_fault_ends_run", "key not found");
    assert_native_stderr_holds("served_fault_ends_run", "key not found");
    assert_codegen_stderr_needle_count("served_fault_ends_run",
                                       "its owner task has stopped", 0);
}

/* Method calls on structs 100 to 139, made inside a shared Dict's
 * transaction: each is the method call on both backends, never the served
 * or shared op its receiver's struct index equals by value
 * (velo_ast_call_kind_applies; tests/lang_cases/codegen/
 * 139_method_index_kind.velo). */
void
test_method_index_not_a_call_kind(void)
{
    assert_codegen_out("method_index_not_a_call_kind", "4780\n");
}

/* A statement-position method call on the struct whose index equals the
 * builtin `fault` or `exit` kind is a method call: it does not divert. The
 * case's 140 structs reach past both kinds. */
_Static_assert(VELO_AST_CALL_BUILTIN_FAULT < 140 &&
                   VELO_AST_CALL_BUILTIN_EXIT < 140,
               "grow method_index_not_a_fault_kind's struct count");

void
test_method_index_not_a_fault_kind(void)
{
    assert_codegen_out("method_index_not_a_fault_kind", "done\n");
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
    RUN_TEST(test_served_ops_int);
    RUN_TEST(test_served_ops_str);
    RUN_TEST(test_served_block_contexts);
    RUN_TEST(test_served_workers);
    RUN_TEST(test_served_copy_in);
    RUN_TEST(test_served_cancel_parked);
    RUN_TEST(test_served_faults);
    RUN_TEST(test_served_deadlock_reported);
    RUN_TEST(test_served_recv_loop_tail);
    RUN_TEST(test_served_fault_ends_run);
    RUN_TEST(test_served_op_is_never_a_method_call);
    RUN_TEST(test_method_index_not_a_call_kind);
    RUN_TEST(test_method_index_not_a_fault_kind);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
