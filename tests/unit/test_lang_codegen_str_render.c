/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_str_render.c
 * @brief `str()` of a List / Set / Dict is the text `print` writes for it, on
 *        both backends (gitea #1303, tests/lang_cases/codegen/95_str_render),
 *        and so is `str()` of a sum value, which renders the held variant
 *        (gitea #1663, 134_sum_str).
 *
 * Each case prints a value and then its `str()` (or an f-string hole), so a
 * pair of adjacent lines is identical, and its stdout is an ABSOLUTE
 * expectation: both backends going wrong the same way still fails. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Ints, quoted strs, floats, nested lists, dicts, sets, structs (opaque),
 * enums, bools, chars and an f-string hole. */
void
test_str_render_kinds(void)
{
    assert_codegen_out(
        "str_render_kinds",
        "[1, 2, 3]\n[1, 2, 3]\n[\"a\", \"b\\\"c\"]\n[\"a\", \"b\\\"c\"]\n"
        "[1.5, 2]\n[1.5, 2]\n[[1], [2, 3]]\n[[1], [2, 3]]\n{\"k\": 1}\n"
        "{\"k\": 1}\n{1, 2}\n{1, 2}\n[#P]\n[#P]\n"
        "[Color.RED, Color.GREEN]\n[Color.RED, Color.GREEN]\n"
        "[True, False]\n[True, False]\n[\"a\", \"b\"]\n[\"a\", \"b\"]\n"
        "[1, 2, 3]\n[1, 2, 3] and {\"k\": 1}\n");
}

/* A `List | None` (a value and None) and a struct field of one under
 * @derive[str]. */
void
test_str_render_optional_derive(void)
{
    assert_codegen_out("str_render_optional_derive",
                       "[1, 2]\nNone\nS(1, [1, 2], {\"a\": 1})\n"
                       "S(2, None, {})\nS(2, None, {})\n");
}

/* A parking task renders a container through the same helper. */
void
test_str_render_async(void)
{
    assert_codegen_out("str_render_async",
                       "[3, 4]{\"k\": [3, 4]}\n[1, 2]|{1: 2}\n");
}

/* Struct elements render through their `__str__`. */
void
test_str_render_struct_str(void)
{
    assert_codegen_out("str_render_struct_str",
                       "[Q1, Q2]\n[Q1, Q2]\n{\"a\": Q3}\n{\"a\": Q3}\n"
                       "[Q1, Q2]\n");
}

/* A sum value's str(), f-string hole and print, in every block context:
 * the held variant's `__str__`, derived or hand-written, else `#Name`. */
void
test_sum_str_contexts(void)
{
    assert_codegen_out("sum_str_contexts",
                       "Num(3) [<z>] #Blank\nneg #Blank\nzero <z>\n"
                       "pos Num(1)\nw2 Num(2)\nw1 Num(1)\nH <z>\n"
                       "arm #Blank\nchild Num(5) <z>\ndom Num(6)\nbody\n"
                       "defer Num(7)\ngen #Blank\ngen <z>\ngen Num(1)\n"
                       "Num(8)\n[\"#Blank\", \"<z>\", \"Num(1)\"]\n");
}

/* A None sum is `None`; print of a sum and of a List of them. */
void
test_sum_str_none_and_print(void)
{
    assert_codegen_out("sum_str_none_and_print",
                       "None\n<None>\nNone\n[Num(1), #Blank]\n"
                       "Num(1)#Blank\n");
}

/* A `@derive[str]` struct's sum field, concrete and generic, None too. */
void
test_sum_str_derived_field(void)
{
    assert_codegen_out("sum_str_derived_field",
                       "Row(1, Num(2), 3)\nRow(4, <q>, 5)\n"
                       "Row(6, #Blank, 8)\nRow(9, None, 10)\nBox(<box>)\n");
}

/* A variant `__str__` that answers a call renders through its plain render
 * symbol: str() of the sum lowers (gitea #1800). */
void
test_sum_str_reply_in_variant(void)
{
    assert_codegen_value("sum_str_reply_in_variant", 3);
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
    RUN_TEST(test_str_render_kinds);
    RUN_TEST(test_str_render_optional_derive);
    RUN_TEST(test_str_render_async);
    RUN_TEST(test_str_render_struct_str);
    RUN_TEST(test_sum_str_contexts);
    RUN_TEST(test_sum_str_none_and_print);
    RUN_TEST(test_sum_str_derived_field);
    RUN_TEST(test_sum_str_reply_in_variant);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
