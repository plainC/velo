/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_keyed_eq.c
 * @brief A `in` over a struct-keyed Dict / Set whose key `__eq__` itself does
 *        such a lookup, and `==` between tuples holding a mixed-type tuple,
 *        compile and agree on both backends (gitea #1472, #1409;
 *        tests/lang_cases/codegen/108_keyed_eq_membership.velo,
 *        135_nested_tuple_eq.velo; gitea #1803: `in` over a List by value;
 *        gitea #1834: a tuple key, 162_tuple_keys.velo; gitea #1830: an
 *        int-like `T | None` key, 163_optional_scalar_keys.velo).
 *
 * The stdout is an ABSOLUTE expectation. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The membership is the program's only fallible operation: the keyed-ops
 * prototypes and the `__eq__` / `__hash__` methods must agree on the latch. */
void
test_keyed_eq_membership(void)
{
    assert_codegen_out("keyed_eq_membership", "start\nFalse\n");
}

/* Set and Dict by struct key with no other fallible operation. */
void
test_keyed_struct_only(void)
{
    assert_codegen_out("keyed_set_literal_only", "1\n");
    assert_codegen_out("keyed_dict_get_only", "5\n");
}

/* gitea #1409: `==` / `!=` over a tuple with a mixed-type tuple position,
 * one and two levels deep and with an optional inner position, in a task
 * body, if/elif, a while condition, a for body, a struct method, a match
 * guard, a List and a Dict of them, a generator and a defer body; then
 * around a park, in a Domain body and a select arm. */
void
test_nested_tuple_eq(void)
{
    assert_codegen_out("nested_tuple_eq_sync_contexts",
                       "True False False True\nTrue False False\n"
                       "True True False\nif\nwhile 2\nfor False\nfor True\n"
                       "method True False\nguard\nlist True True\n"
                       "dict True False\ngen True\ngen False\n"
                       "defer True\n");
    assert_codegen_out("nested_tuple_eq_parking_contexts",
                       "True\ndomain True False\nselect False\n");
}

/* `x in xs` over a List of an enum, a struct with `__eq__`, a tuple and a
 * List compares each element with the element type's `==`. */
void
test_in_list_by_value_eq(void)
{
    assert_codegen_out("in_list_by_value_eq",
                       "True False True\nTrue False False\nTrue False\n"
                       "True False\n[Color.RED]\n");
}

/* gitea #1834: a tuple of keys is a Set element and a Dict key, keyed by
 * value position by position (docs/composite-keys-design.md): every keyed op,
 * a rehash, removes and clear, a mapping pattern across a park and in a
 * generator, struct fields, the Set algebra and merges
 * (tests/lang_cases/codegen/162_tuple_keys.velo). */
void
test_tuple_keys(void)
{
    assert_codegen_out(
        "tuple_keys",
        "{[1, \"a\"], [2, \"b\"], [3, \"c\"]} 3 True True False True\n"
        "{[2, \"b\"], [3, \"c\"]} 5\n"
        "{[1, 2], [2, 1]} 2\n"
        "{[0, 0]: \"o\", [1, 2]: \"y\", [3, 4]: \"z\"} y True none\n"
        "z gone s {[1, 2]: \"y\", [8, 8]: \"s\"}\n"
        "item [1, 2] 1 y\nitem [8, 8] 8 s\nkey [1, 2]\nkey [8, 8]\n"
        "[[1, 2], [8, 8]]\n"
        "{[[1, \"a\"], True], [[1, \"a\"], False]} 2\n"
        "2 {[Color.RED, \"r\"]: 1, [Color.GREEN, \"g\"]: 2}\n"
        "{[b\"x\", 1]}\n"
        "{[1, \"a\"], [2, \"b\"], [3, \"c\"]} {[2, \"b\"]} {[1, \"a\"]} "
        "{[1, \"a\"], [3, \"c\"]} True True\n"
        "{[1, \"a\"], [2, \"b\"]} {[1, 2]: \"y\", [8, 8]: \"s\"} True\n"
        "matched y\n100\n0\n"
        "{[1, 1], [2, 2]} {[1, \"k\"]: 1, [2, \"k\"]: 2}\n");
    assert_codegen_out("tuple_keys_grow_and_clear",
                       "300 120\n150 100 True False\nv265 v265\n0 0\n"
                       "100 20\n");
    assert_codegen_out("tuple_keys_park_and_generator", "7\n-5\n10\n-1\n12\n");
    assert_codegen_out("tuple_keys_fields_and_bulk",
                       "{[1, \"a\"], [2, \"b\"]} 2\n"
                       "{[5, \"e\"], [1, \"a\"], [2, \"b\"]} False True\n"
                       "{[1, \"a\"], [2, \"b\"], [9, \"z\"]} "
                       "{[0, 0]: 10, [1, 1]: 1, [2, 4]: 2, [3, 9]: 3}\n"
                       "{[0, 0]: 0, [1, 1]: 6, [2, 4]: 2, [7, 7]: 7} 6 None\n"
                       "[{[1, 1]}, {[2, 2]}]\n8\n0\n"
                       "[[2, 2], \"b\"] {[1, 1]: \"a\"}\n[1]\n");
    assert_codegen_out("tuple_keys_copy",
                       "{[2, \"b\"]} {[1, \"a\"], [2, \"b\"], [3, \"c\"]} "
                       "{[1, 2]: \"x\"} {[1, 2]: \"x\", [5, 5]: \"y\"} True "
                       "False\n");
    assert_codegen_out("tuple_keys_from_iterators",
                       "3 True True False\n{[1, True], [2, False]} True\n"
                       "{[1, \"x\"]: 1}\n");
    assert_codegen_out("tuple_keys_mixed_and_uniform_one_name",
                       "1 1 1 {[[1, 2], \"x\"]} True True\n");
    assert_codegen_out("tuple_keys_only_keyed_ops",
                       "2 True {[1, 1], [2, 2]}\n");
    assert_codegen_value("tuple_keys_cross", 21);
    assert_codegen_out("tuple_keys_cross_capture_field_nested",
                       "51\n2 True True Q P\n2 4\n3 True True\n1 1\n"
                       "2 1 2 1 True\n");
    assert_codegen_out("tuple_keys_cross_edges",
                       "43 x nine v39 True\n5\n3 True True\n10 20 2\n"
                       "2 False 2\n3 y 2\n3 2 x True False\n0 {}\n");
}

/* gitea #1830 (OK-2): an `int | None`, `bool | None`, `char | None` and
 * `enum | None` key, None a key of its own: every keyed op, a rehash,
 * removes and clear, the Set algebra, merges, copies, a mapping pattern
 * across a park and in a generator, a present key hashing as None's 0
 * (tests/lang_cases/codegen/163_optional_scalar_keys.velo). */
void
test_optional_scalar_keys(void)
{
    assert_codegen_out(
        "optional_scalar_keys",
        "{1, None, 2, 3} 4 True True False True True\n"
        "{2, 3} 2 False True\n"
        "{None: \"N\", 1: \"uno\", 2: \"two\"} N uno N True False\n"
        "N x N None\n"
        "{1: \"uno\", 2: \"two\"} None\n"
        "back gone sd {1: \"uno\", 2: \"two\", None: \"sd\"}\n"
        "item 1 uno\nitem 2 two\nitem None sd\nkey 1\nkey 2\nkey None\n"
        "{1: 2, None: 3, 2: 1} True True\n"
        "{True, None, False} {Color.RED: 1, None: 0} 0 1 False "
        "{\"a\", None} True\n"
        "{1, None, 3} {None} {1} {1, 3} True True\n"
        "none key sd\none 2\n"
        "{1, None} {1, None} {1: 0, None: 0} {1, None} {1: 0, None: 0}\n");
    assert_codegen_out("optional_scalar_keys_grow_and_clear",
                       "241 True 57 295 279\n121 True False 40 False -1\n"
                       "0 0 False\n26\n");
    assert_codegen_out("optional_scalar_keys_bulk_and_copy",
                       "[None, 2] [1, 2] {None: 1, 2: 2}\n"
                       "{1, None, 4, 7} {None, 4} 4 {None} False True\n"
                       "{3: 3, None: 1, 2: 2}\n"
                       "{3: 4, None: 6, 2: 2} True True\n"
                       "{3: 4, None: 6} {3: 4, None: 0, 2: 2}\n");
    assert_codegen_out("optional_scalar_keys_park_and_generator",
                       "7\n-5\n12\n110\n");
    assert_codegen_out("optional_scalar_keys_hash_zero",
                       "2 True True 2 2 1\n1 False True\n");
    assert_codegen_value("optional_scalar_keys_cross", 21);
    assert_codegen_out(
        "optional_scalar_keys_popitem",
        "None none 1\n[1, \"one\"] 0\n[\"y\", 3] [\"x\", None] 0\n"
        "[[2, \"b\"], 2] {[1, \"a\"]: 1}\n[\"p\", [5, True]]\n"
        "[Color.GREEN, 2] [None, 1]\n2 9\n[[1, 2], [3, True]]\n"
        "3 5 1\n");
    assert_codegen("optional_scalar_keys_popitem_empty");
    assert_codegen("optional_scalar_keys_popitem_empty_sum");
    assert_codegen_gate_declines(
        "optional_scalar_keys_popitem_errunion_declines", 1);
    assert_codegen_out("optional_scalar_keys_cross_capture_field_nested",
                       "125\n2 True 7 1\nn t\n2 m True\n1 1 False\nN n\n");
    assert_codegen_out("optional_scalar_keys_cross_edges",
                       "31 True True False\nrz+none\na n 2\n3 z 2\n"
                       "{1, 5} {None, 1}\n0 {}\n");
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
    RUN_TEST(test_keyed_eq_membership);
    RUN_TEST(test_keyed_struct_only);
    RUN_TEST(test_nested_tuple_eq);
    RUN_TEST(test_in_list_by_value_eq);
    RUN_TEST(test_tuple_keys);
    RUN_TEST(test_optional_scalar_keys);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
