/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_iter_mutation.c
 * @brief A Dict or Set that changes size while a `for` walks it faults at
 *        the loop on both backends (gitea #1030,
 *        tests/lang_cases/codegen/53_iter_mutation.velo).
 *
 * Each fault row runs the case on the VM and natively and pins the stdout
 * before the fault, the fault's line and column (the `for`, or the statement
 * holding a comprehension) and its message on both. The unchanged row's
 * stdout is an ABSOLUTE expectation. One of the test_lang_codegen_* binaries:
 * the shared harness is lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

#define DICT_CHANGED "dictionary changed size during iteration"
#define SET_CHANGED "Set changed size during iteration"

/* A value update, an add of a present element, the keys() / values()
 * snapshots, and continue / break / a labelled break / a return / a
 * comprehension over a dict or set: no size change, no fault. */
void
test_iter_unchanged_ok(void)
{
    assert_codegen_out("iter_unchanged_ok",
                       "{\"a\": 11, \"b\": 21, \"c\": 31}\n"
                       "{\"b\": 21, \"z\": 21}\n{1, 2, 3}\n200\n22\n2\n"
                       "[4, 6]\n");
}

/* The resumable loops (a parking loop with value updates, a coop loop adding
 * present elements, a generator pulled to the end, a Domain body) keep their
 * entry version across each resume: no size change, no fault. */
void
test_iter_unchanged_resumable_ok(void)
{
    assert_codegen_out("iter_unchanged_resumable_ok",
                       "63\n15\n7\n8\n{7: 7, 8: 8}\n");
}

/* A struct method body and a match arm. */
void
test_iter_block_context_faults(void)
{
    assert_fault_position_msg_after("iter_method_faults",
                                    "for k in self.d:", "1\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_match_arm_faults",
                                    "for k in d:", "a\n", DICT_CHANGED);
}

/* A del, an insert (on the last pass too) and a del plus an insert that
 * keeps the size each fault at the loop's next step. */
void
test_iter_dict_mutation_faults(void)
{
    assert_fault_position_msg_after("iter_del_faults", "for k in e:", "1\n2\n",
                                    DICT_CHANGED);
    assert_fault_position_msg_after("iter_insert_faults",
                                    "for k, v in d:", "a 1\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_same_size_faults",
                                    "for k in d:", "1\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_struct_key_faults",
                                    "for k in d:", "1\n", DICT_CHANGED);
}

/* The check runs at the step, so a mutation in a called task faults too. */
void
test_iter_called_task_faults(void)
{
    assert_fault_position_msg_after("iter_called_task_faults",
                                    "for k in e:", "1\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_comprehension_faults",
                                    "l = [bump(s, x) for x in s]", "built\n",
                                    SET_CHANGED);
}

/* A Set[str] that gains an element and a struct set that loses one. */
void
test_iter_set_faults(void)
{
    assert_fault_position_msg_after("iter_set_faults", "for w in s:", "x\n",
                                    SET_CHANGED);
    assert_fault_position_msg_after("iter_struct_set_faults",
                                    "for k in s:", "1\n", SET_CHANGED);
}

/* Six adds in one step regrow the index: the version carries across the
 * regrowth, so the loop still faults. */
void
test_iter_regrow_faults(void)
{
    assert_fault_position_msg_after("iter_regrow_faults", "for x in s:", "0\n",
                                    SET_CHANGED);
}

/* The resumable loops: a parking loop, a coop loop, a generator body and a
 * Domain body. */
void
test_iter_resumable_faults(void)
{
    assert_fault_position_msg_after("iter_parking_faults",
                                    "for k in e:", "parked\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_coop_faults", "for x in s:", "1\n3\n",
                                    SET_CHANGED);
    assert_fault_position_msg_after("iter_generator_faults",
                                    "for k in d:", "1\n", DICT_CHANGED);
    assert_fault_position_msg_after("iter_domain_faults", "for k in e:", "1\n",
                                    DICT_CHANGED);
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
    RUN_TEST(test_iter_unchanged_ok);
    RUN_TEST(test_iter_unchanged_resumable_ok);
    RUN_TEST(test_iter_block_context_faults);
    RUN_TEST(test_iter_dict_mutation_faults);
    RUN_TEST(test_iter_called_task_faults);
    RUN_TEST(test_iter_set_faults);
    RUN_TEST(test_iter_regrow_faults);
    RUN_TEST(test_iter_resumable_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
