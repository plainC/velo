/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_nested_places.c
 * @brief A comprehension inside a dict comprehension's value and a store
 *        through a nested indexed receiver, on both backends (gitea #1814;
 *        tests/lang_cases/codegen/157_comp_in_dict_comp.velo and
 *        158_nested_index_store.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same
 * way still fails. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The inner comprehension is built ahead of the pair, each pass, and a
 * side-effecting inner element keeps the VM's order. */
void
test_comp_in_dict_comp(void)
{
    assert_codegen_out(
        "comp_in_dict_comp",
        "noisy 0\nnoisy 0\nnoisy 1\n{\"a\": 3, \"b\": 5} {\"a\": 2, \"b\": 2} "
        "{0: 0, 1: 0, 2: 1, 3: 5, 4: 14} {0: 0, 1: 1, 2: 2}\n");
}

/* The whole nested receiver is evaluated once, left to right, into a temp
 * (a dict of lists, a list of lists, a list of dicts of lists, a call's
 * result). */
void
test_nested_index_store(void)
{
    assert_codegen_out("nested_index_store",
                       "key o\nidx 0\npick\n50 77 8 9 101\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_comp_in_dict_comp);
    RUN_TEST(test_nested_index_store);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
