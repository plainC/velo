/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_dict_merge.c
 * @brief gitea #1064 S3: the Dict merge (`d | o`, `d |= o`, `d.update(o)`
 *        with a Dict or a List of pairs) agrees on both backends and prints
 *        the ABSOLUTE outputs below
 *        (tests/lang_cases/codegen/63_dict_merge.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdlib.h>

#include "velo/lang/mangle.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Dict[str, int]: `|` (the right side wins, the left's keys first), `|=`, a
 * List source with a repeated key (the later pair wins), and the operands
 * unchanged. */
void
test_dict_merge_str(void)
{
    assert_codegen_out(
        "dict_merge_str",
        "{\"x\": 1, \"y\": 20, \"z\": 30} {\"y\": 2, \"z\": 30, \"x\": 1} "
        "{\"x\": 1, \"y\": 2} {\"y\": 20, \"z\": 30}\n{\"x\": 9, \"y\": 20, "
        "\"z\": 30, \"w\": 5}\n{\"x\": 2, \"y\": 20, \"z\": 30, \"w\": 5, "
        "\"q\": 3} 5 3\n");
}

/* Int, bool and str keys with float, str, List and tuple values (a tuple is a
 * cell on both backends). */
void
test_dict_merge_values(void)
{
    assert_codegen_out(
        "dict_merge_values",
        "{1: 1.5, 2: 2.25, 3: 1e+300, 4: 0.1} {True: \"T\", False: \"f\"} "
        "{\"a\": [9], \"b\": [2, 3, 4]} {1: [11, \"eleven\"], 2: [2, \"two\"], "
        "3: [3, \"three\"]}\n{1: 1.5, 2: 2.25, 3: 1e+300, 4: 0.1, 9: 9} {1: "
        "[11, \"eleven\"], 2: [2, \"two\"], 3: [3, \"three\"], 4: [4, "
        "\"four\"]}\n");
}

/* An alias sees an in-place change; `d |= d`, `d.update(d)` and `d | d` keep d.
 */
void
test_dict_merge_alias(void)
{
    assert_codegen_out(
        "dict_merge_alias",
        "{\"a\": 1, \"b\": 2} {\"a\": 1, \"b\": 2}\n{\"a\": 1, \"b\": 2} "
        "{\"a\": 1, \"b\": 2} 2\n{1: 1, 2: 2} {1: 1, 2: 2}\n");
}

/* Empty operands through the operator, the in-place forms and a List source. */
void
test_dict_merge_empty(void)
{
    assert_codegen_out("dict_merge_empty",
                       "{} {\"k\": 1} {\"k\": 1}\n{} 0\n{\"k\": 1}\n");
}

/* Struct keys and values: the order and every `__eq__` / `__hash__` call, which
 * both backends make through the one cgkeyed_bulk.h (a probe reuses the cached
 * hash; a List pair is hashed once). */
void
test_dict_merge_struct(void)
{
    assert_codegen_out(
        "dict_merge_struct",
        "hash 1\nhash 2\nhash 2\nhash 3\neq 2 2\neq 1 3\nu "
        "1:10,2:200,3:300,\nhash 4\neq 2 4\nhash 1\nhash 5\neq 1 5\nhash 1\neq "
        "1 1\neq 1 1\neq 1 5\nc 1:12,2:20,4:40,5:50,\neq 2 2\neq 1 3\neq 5 "
        "3\nd 1:12,2:200,4:40,5:50,3:300,\n");
}

/* Sum values (a VM cell minted again in the destination's arena; a native {tag,
 * obj} cell) from a Dict and from a List of (str, Shape) pairs. */
void
test_dict_merge_sum_values(void)
{
    assert_codegen_out("dict_merge_sum_values",
                       "a S3\nb S2\nc C4\ne C5\n3 S3\n");
}

/* In-place forms on a field, a List element and a Dict value. */
void
test_dict_merge_targets(void)
{
    assert_codegen_out("dict_merge_targets",
                       "{\"a\": 3, \"b\": 2} [{1: 10}, {2: 2, 3: 3}] {\"k\": "
                       "{\"x\": 5, \"y\": 2}}\n");
}

/* A method body, a loop and if/else, a match arm, a Domain body and an async
 * body across a park. */
void
test_dict_merge_contexts(void)
{
    assert_codegen_out("dict_merge_contexts",
                       "3 {0: 3, 1: -1, 2: 2, 3: -3, 9: 9} {100: 1, 1: 7, 2: "
                       "3, 5: 5} {\"a\": 1, \"b\": 2, \"m\": 0}\n");
}

/* Keys and values made in callees outlive them inside the caller's dict
 * (parity-asan clean). */
void
test_dict_merge_str_regions(void)
{
    assert_codegen_out(
        "dict_merge_str_regions",
        "{\"z0\": \"w0\", \"k0\": \"v0\", \"l0\": \"m0\", \"z1\": \"w1\", "
        "\"l1\": \"m1\", \"k1\": \"v1\", \"z2\": \"w2\", \"l2\": \"m2\", "
        "\"k2\": \"v2\", \"z3\": \"w3\", \"l3\": \"m3\"} 11\n");
}

/* A bare `{}` or `[]` argument takes the receiver's types in every form. */
void
test_dict_merge_empty_call_arg(void)
{
    assert_codegen_out("dict_merge_empty_call_arg", "{\"a\": 1} {\"a\": 1}\n");
}

/* Sum values merged in from a callee's dicts outlive them: the VM mints each
 * value cell again in the destination's arena (an ASan VM catches a shared
 * cell). */
void
test_dict_merge_cell_lifetime(void)
{
    assert_codegen_out("dict_merge_cell_lifetime", "15 20 21 22\n");
}

/* gitea #1092: a literal right operand is checked against the left side's
 * type, so a literal of one variant joins a sum- or protocol-typed Dict
 * through `|`, `|=` and `update`, a lambda value infers its parameter, and an
 * empty literal joins a Set. */
void
test_dict_merge_literal_operand(void)
{
    assert_codegen_out("dict_merge_literal_operand",
                       "a C1\ne C5\nb S2\nf C6\ng S7\nh S8\n2 7\n2 20\n"
                       "{1, 2} {1, 2} set() {1, 2} {1, 2}\n{1, 2}\n");
}

/* How often the emitted C of case @p name defines a tuple shape's `pair`
 * helper. */
static int
pair_helper_count(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    int n =
        count_occurrences(text, VELO_MANGLE_JOINT_INTERNAL "pair(velo_arena_t");
    free(text);
    return n;
}

/* A tuple shape's `pair` helper is emitted only for a shape a Dict merge's
 * List source names (#1092): absent from a program with two-position tuples
 * and no merge, present (once) in one with a List source. */
void
test_dict_merge_pair_helper_only_for_a_source(void)
{
    assert_codegen_out("dict_merge_pair_helper_unused",
                       "a 1\nb 2\n[3, \"c\"]\n");
    TEST_ASSERT_EQUAL_INT(0,
                          pair_helper_count("dict_merge_pair_helper_unused"));
    TEST_ASSERT_EQUAL_INT(1, pair_helper_count("dict_merge_str"));
}

/* gitea #1092 (c), #1106: a comprehension written as the source of extend,
 * update and the in-place Set and Dict operators lowers natively (hoisted
 * into a temp before the call), in every block context. */
void
test_bulk_comprehension_source(void)
{
    assert_codegen_out(
        "bulk_comprehension_source",
        "{0: 0, 1: 2, 2: 4, 6: 6, 8: 8} [0, 1, 4, 9] {2, 20, 0, 10}\n7\n"
        "{0: 0, 1: 2, 2: 4, 6: 6, 8: 1, 7: 0} [0, 1, 4, 9, 2, 2, 2, -1] "
        "{2, 20, 0, 10, 100}\n10 8 8\n1\n2\n3\n5 {200, 201, 202}\n"
        "1 2 [5, 6, 0, 1]\n");
}

/* The hoisted comprehension faults part-way: the call never runs. */
void
test_bulk_comprehension_source_fault(void)
{
    assert_fault_position_msg_after("bulk_comprehension_source_fault",
                                    ".update([(k, ys[k])", "1 {1: 1}\n",
                                    "index out of range");
}

/* A `__eq__` that faults part-way through `update` leaves the dict as it was
 * (every probe runs before the first change): the defer sees the three
 * original entries on both backends, then the fault reports at the dunder. */
void
test_dict_merge_fault_keeps_dict(void)
{
    assert_fault_position_msg_after("dict_merge_fault_keeps_dict",
                                    "return xs[5] == 0", "3 1:1,2:2,3:3,\n",
                                    "index out of range");
}

/* gitea #1056: `d.setdefault(k, v)` on a plain Dict (66_setdefault.velo):
 * the counter idiom, every value kind, a struct key's probes (one hash on a
 * hit, two on a miss: the find, then the store), the stored value handed
 * back. */
void
test_setdefault_plain(void)
{
    assert_codegen_out(
        "setdefault_plain",
        "{\"a\": 3, \"b\": 1, \"c\": 1}\n0.5 3 {1: 0.5, 2: 3}\n"
        "{\"x\": [1, 2]}\nC1 C1\nhash 1\nhash 1\neq 1 1\nhash 2\n"
        "hash 2\none two 2\nv v {\"k\": \"v\"}\n");
    assert_codegen_out("setdefault_plain_contexts",
                       "False\n8 9\n0\n10\n2\n9\n{2: 2, 10: 0, 11: 1, 20: 20, "
                       "30: 30, 50: 9, 0: 0, 1: 10, 40: 4, 41: 5, 60: 6}\n");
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
    RUN_TEST(test_dict_merge_str);
    RUN_TEST(test_dict_merge_values);
    RUN_TEST(test_dict_merge_alias);
    RUN_TEST(test_dict_merge_empty);
    RUN_TEST(test_dict_merge_struct);
    RUN_TEST(test_dict_merge_sum_values);
    RUN_TEST(test_dict_merge_targets);
    RUN_TEST(test_dict_merge_contexts);
    RUN_TEST(test_dict_merge_str_regions);
    RUN_TEST(test_dict_merge_empty_call_arg);
    RUN_TEST(test_dict_merge_cell_lifetime);
    RUN_TEST(test_dict_merge_literal_operand);
    RUN_TEST(test_dict_merge_pair_helper_only_for_a_source);
    RUN_TEST(test_dict_merge_fault_keeps_dict);
    RUN_TEST(test_bulk_comprehension_source);
    RUN_TEST(test_bulk_comprehension_source_fault);
    RUN_TEST(test_setdefault_plain);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
