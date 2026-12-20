/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_del.c
 * @brief `del d[k]` on both backends (gitea #1022,
 *        tests/lang_cases/codegen/52_del.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. A missing key faults "key not found" at the `del` on both. One
 * of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every key kind a native Dict has (str, int-like, struct by value): the
 * entry goes, insertion order closes over it, and a re-insert appends. */
void
test_del_key_kinds(void)
{
    assert_codegen_out("del_key_kinds",
                       "3\n[\"a\", \"c\", \"d\"]\n[1, 3, 4]\n"
                       "{\"a\": 1, \"c\": 3, \"d\": 4, \"b\": 20}\n"
                       "{\"c\": 3, \"b\": 20}\n{2: 2.5, 3: 3.5}\n3.5\n"
                       "{False: \"f\"}\n2\n3\n2\n30\nFalse\n22\n14\n39\n"
                       "False\n");
}

/* The sync block contexts: if/elif/else, a nested if, while, for, a match
 * arm, a defer body, a struct method and a `mut` parameter. */
void
test_del_block_contexts(void)
{
    assert_codegen_out("del_block_contexts",
                       "{\"a\": 1, \"d\": 4, \"e\": 5, \"f\": 6}\n"
                       "[\"a\", \"f\"]\n1\n1\n{\"q\": 2}\n1\n{\"y\": 2}\n2\n"
                       "{\"n\": 2}\n");
}

/* The parking contexts: a parking task, a generator, park-bearing
 * if/match/while, a coop loop, a Domain body, a select arm and a `with
 * <file>` body. */
void
test_del_parking_contexts(void)
{
    assert_codegen_out("del_parking_contexts",
                       "130\n4\n3\n2\n1\n5\n{\"c\": 3}\n{8: 2, 9: 3}\n");
    assert_codegen_out("del_with_file", "12\n");
}

/* keys() is a snapshot, the way to delete while iterating; a del inside a
 * loop over the dict itself faults at the loop's next step (#1030, the full
 * set in test_lang_codegen_iter_mutation.c). */
void
test_del_while_iterating(void)
{
    assert_fault_position_msg_after("del_while_iterating",
                                    "for k in e:", "{\"c\": 3}\n1\n2\n",
                                    "dictionary changed size during iteration");
}

/* Draining a Dict and a Set from the front, from the back and from the
 * middle (gitea #1048: a remove moves the shorter side of the gap and
 * re-stores only its index entries), with every key's lookup checked after
 * each step, a re-insert, the order a loop then sees, int, str and struct
 * keys (struct keys sharing hashes, so chains hold equal hashes); and a del
 * in a loop over the drained dict still faults (#1030). */
void
test_del_drain_order(void)
{
    assert_codegen_out("del_drain_order",
                       "0 50 50\n0\n[201, 208, 209, 215] [0, 1, 2]\n"
                       "0 0 {} set()\n{7: 1, 5: 2} {9, 8}\n"
                       "{\"b\": 2, \"d\": 4, \"a\": 6} True False 4\n"
                       "[4, 5, 6, 7, 0] 5 False 100\n");
    assert_fault_position_msg_after("del_drain_then_iterate", "for k in e:",
                                    "{4: 4, 5: 5, 6: 6, 7: 7, 8: 8, 9: 9}\n4\n"
                                    "5\n6\n",
                                    "dictionary changed size during iteration");
}

/* `d[k] += f(d)` where f dels from d: native found k's position before the
 * call, and stored through it after the entries had moved. */
void
test_del_aug_store_refinds(void)
{
    assert_codegen_out("del_aug_store_refinds",
                       "{\"b\": 2, \"c\": 103}\n{\"c\": 103, \"b\": 102}\n"
                       "{2: 2, 3: 2.5}\n");
    assert_codegen_out("del_nested_targets",
                       "{\"o\": {\"j\": 2}}\n[{1: 1}, {}]\n");
}

/* A missing key faults at the `del`, with the read's "key not found", on
 * both backends; a key that faults while it is evaluated removes nothing. */
void
test_del_missing_key_faults(void)
{
    assert_fault_position_msg_after("del_missing_key", "del d[\"zz\"]", "1\n",
                                    "key not found");
    assert_fault_position_msg_after("del_missing_key_parked", "del d[2]",
                                    "parked\n", "key not found");
    assert_fault_position_msg_after("del_missing_key_domain_struct",
                                    "del d[K(v + 1)]", "1\n", "key not found");
    assert_fault_position_msg_after("del_missing_key_generator", "del d[9]",
                                    "1\n", "key not found");
    assert_fault_position_msg_after("del_key_faults_first", "del d[xs[5]]",
                                    "1\n", "index out of range");
}

/* Shapes the native backend declines (a `!` in the key, an awaited or parking
 * key): the VM runs them. */
void
test_del_vm_only_keys(void)
{
    assert_codegen_declines("del_fallible_key_vm", 1);
    assert_codegen_declines("del_parking_key_vm", 13);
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
    RUN_TEST(test_del_key_kinds);
    RUN_TEST(test_del_block_contexts);
    RUN_TEST(test_del_parking_contexts);
    RUN_TEST(test_del_while_iterating);
    RUN_TEST(test_del_drain_order);
    RUN_TEST(test_del_aug_store_refinds);
    RUN_TEST(test_del_missing_key_faults);
    RUN_TEST(test_del_vm_only_keys);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
