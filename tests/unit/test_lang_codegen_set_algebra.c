/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_set_algebra.c
 * @brief gitea #1064 S3: the Set algebra (`|` `&` `-` `^`, the in-place
 *        forms, the named methods, the subset tests) agrees on both backends
 *        and prints the ABSOLUTE outputs below
 *        (tests/lang_cases/codegen/62_set_algebra.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every form on Set[int]: the result orders, a List source with duplicates, the
 * operands unchanged. */
void
test_set_alg_int(void)
{
    assert_codegen_out(
        "set_alg_int",
        "{1, 2, 3, 4, 5} {3, 4} {1, 2} {1, 2, 5}\n{1, 2, 3, 4, 9} {1,"
        " 4} {1, 2} {2, 3, 4, 5}\nTrue True True False False\n{1, 8}"
        "\n{5}\n{5, 6, 7} {1, 2, 3, 4} {3, 4, 5}\n");
}

/* Set[str]: the operators and a List source. */
void
test_set_alg_str(void)
{
    assert_codegen_out(
        "set_alg_str",
        "{\"y\", \"z\"} {\"y\", \"z\", \"q\"} {\"z\"} {\"y\"} {\"y\","
        " \"w\"} True\n");
}

/* An alias sees an in-place change; `s |= s` / `s &= s` keep s, `s -= s` / `s
 * ^= s` empty it. */
void
test_set_alg_alias(void)
{
    assert_codegen_out(
        "set_alg_alias",
        "{1, 2, 3} {1, 2, 3}\n{1, 2, 3} {1, 2, 3} {1, 2, 3} set() set"
        "() True False\nset() set() {7} 0 0\n");
}

/* Empty operands through every operator, method and test. */
void
test_set_alg_empty(void)
{
    assert_codegen_out(
        "set_alg_empty",
        "set() {1} {1} set() set() set() {1} {1}\nTrue False True Tru"
        "e {1} set()\n{1}\n");
}

/* A struct set: the orders and every `__eq__` / `__hash__` call, which both
 * backends make through the one cgkeyed_bulk.h (a probe reuses the cached hash;
 * a List item is hashed once). */
void
test_set_alg_struct(void)
{
    assert_codegen_out(
        "set_alg_struct",
        "hash 1\nhash 2\nhash 3\neq 1 3\nhash 3\nhash 4\neq 1 3\neq 3"
        " 3\neq 2 4\nu 1,2,3,4,\neq 3 1\neq 4 2\neq 3 3\ni 3,\neq 3 1"
        "\neq 4 2\neq 3 3\nd 1,2,\neq 1 3\neq 3 3\neq 2 4\neq 3 1\neq"
        " 4 2\neq 3 3\nx 1,2,4,\neq 3 1\nhash 9\neq 9 1\neq 9 3\nFals"
        "e True\nhash 5\nhash 1\neq 5 1\neq 1 5\neq 3 5\neq 1 1\neq 3"
        " 1\neq 4 2\neq 3 3\neq 3 5\nc 1,2,5,\n");
}

/* In-place forms on a field, a List element and a Dict value. */
void
test_set_alg_targets(void)
{
    assert_codegen_out("set_alg_targets", "{2, 3} [{1, 4}, {7}] {6}\n");
}

/* A method body, a loop and if/else, a match arm, a Domain body and an async
 * body across a park. */
void
test_set_alg_contexts(void)
{
    assert_codegen_out("set_alg_contexts", "2 {2, 3, 0} {100, 2, 7} True\n");
}

/* Strings made in callees outlive them inside the caller's set (parity-asan
 * clean). */
void
test_set_alg_str_regions(void)
{
    assert_codegen_out(
        "set_alg_str_regions",
        "{\"z0\", \"l0\", \"z1\", \"l1\", \"z2\", \"l2\", \"k2\", \"z"
        "3\", \"l3\"} 9\n");
}

/* A bare `set()` argument takes the receiver's element type in every form. */
void
test_set_alg_empty_call_arg(void)
{
    assert_codegen_out("set_alg_empty_call_arg", "{1} {1} False {1} {1}\n");
}

/* A `__eq__` that faults part-way through `&=` leaves the set as it was
 * (every probe runs before the first change): the defer sees all four
 * members on both backends, then the fault reports at the dunder. */
void
test_set_alg_fault_keeps_set(void)
{
    assert_fault_position_msg_after("set_alg_fault_keeps_set",
                                    "return xs[5] == 0", "4 1,2,3,4, True\n",
                                    "index out of range");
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
    RUN_TEST(test_set_alg_int);
    RUN_TEST(test_set_alg_str);
    RUN_TEST(test_set_alg_alias);
    RUN_TEST(test_set_alg_empty);
    RUN_TEST(test_set_alg_struct);
    RUN_TEST(test_set_alg_targets);
    RUN_TEST(test_set_alg_contexts);
    RUN_TEST(test_set_alg_str_regions);
    RUN_TEST(test_set_alg_empty_call_arg);
    RUN_TEST(test_set_alg_fault_keeps_set);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
