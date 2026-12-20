/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_shell_gaps.c
 * @brief What the velo shell needed from the language, on both backends
 *        (gitea #934, tests/lang_cases/codegen/46_shell_gaps.velo).
 *
 * Each case compiles and runs the generated C, diffs it against the VM and
 * holds stdout to an ABSOLUTE expectation, so both backends going wrong the
 * same way still fails. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/cgobj.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/int_ops.h"
#include "velo/lang/string.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_str_repeat(void)
{
    assert_codegen_out("str_repeat_counts_and_order",
                       "ababab 6\n[] [] [] [éé] [q]\nabab!\n"
                       "[\"\", \"-\", \"--\"]\nnn [\"n\", \"2\"]\n");
}

void
test_shell_root_around_a_domain(void)
{
    assert_codegen_out("shell_root_around_a_domain", "16\n");
    assert_codegen_out("shell_root_domain_block_contexts",
                       "8\n3\n116\noops -1\n2\nd\n5\n7\n");
}

void
test_shell_spawn_of_a_read(void)
{
    assert_codegen_out("shell_spawn_of_a_read_off_a_param", "4\n13\n2\n");
}

void
test_shell_ternary_over_parks(void)
{
    assert_codegen_out(
        "shell_ternary_over_parking_calls",
        "nap 1\n1\nnap 1\nnap 2\n1 2\nlit3\n1\nnap 0\n0\nnap 7\n7\nnap "
        "2\n4\nnap 0\nnap 1\nnap 4\n5\nnap 0\nyes\nnap 0\nnap 1\n2\n");
}

void
test_shell_parks_in_a_with_file(void)
{
    assert_codegen_out("shell_parks_in_a_with_file", "1\nx2 3\n1\n5\n2\n17\n");
}

void
test_shell_for_over_a_file(void)
{
    assert_codegen_out(
        "shell_for_over_a_pipe_parks",
        "[line 0]\n[line 1]\n[]\n[line 2]\n[no newline]\n8\n108\n2110\n");
    assert_codegen_out("shell_for_over_a_file_with_a_parking_body",
                       "task go\n6\n");
}

void
test_shell_channels_past_a_join(void)
{
    assert_codegen_out("shell_channels_past_a_join",
                       "5\nhello\n7\n5\n6\nmore [1, 2]\nhello\n");
}

void
test_shell_chan_capacity(void)
{
    assert_codegen_out("shell_chan_computed_capacity", "1\nx 0\n6\n");
    assert_codegen("shell_chan_capacity_zero_faults");
    assert_codegen("shell_chan_capacity_too_large_faults");
    assert_codegen("shell_chan_capacity_negative_faults");
}

void
test_shell_review_shapes(void)
{
    assert_codegen_out("shell_root_cancelled_with_defers",
                       "slow unwound\nbefore unwound\n1\nslow unwound\n"
                       "after unwound\n");
    assert_codegen_out("shell_chan_const_capacity", "3\n");
    assert_codegen("shell_chan_used_in_its_faulting_statement");
    assert_codegen("shell_for_head_fault_names_the_for");
    assert_codegen_out("shell_channel_from_a_call_past_a_join", "8\n");
    assert_codegen_out("shell_return_recv", "1 x [4]\n2 4\n");
    assert_codegen_out("shell_channel_from_a_ternary_over_calls_past_a_join",
                       "4\n");
    assert_codegen_out("shell_channel_from_a_field_of_a_call_past_a_join",
                       "4\n");
}

/* Loop variables sharing a long prefix still get distinct native loop
 * temporaries (sync, parking and comprehension loops). */
void
test_shell_long_loop_vars(void)
{
    assert_codegen_out("shell_long_loop_vars_distinct_temps", "138\n");
    assert_codegen_out("shell_long_loop_vars_distinct_temps_async", "138\n");
    assert_codegen_out("shell_long_comprehension_vars_distinct_temps",
                       "[0, 10, 11, 20, 21, 22]\n");
}

/* Two inline await-of-spawn bindings with long names compile and run (3*3*100
 * + 4*4 = 916): the end-to-end smoke of the binding-name clamp. */
void
test_shell_long_binding_names(void)
{
    assert_codegen_out("shell_long_binding_names_distinct_temps", "916\n");
    assert_codegen_out("shell_long_discarded_call_name", "7\n");
}

/* Every temp named from a binding clamps through one helper: two names that
 * share a 170-character prefix stay distinct in every role, a name that fits
 * is unchanged, and the result fits CG_FOR_TEMP_NAME_MAX. */
void
test_binding_temp_names_distinct(void)
{
    char a[171], b[171], x[CG_FOR_TEMP_NAME_MAX], y[CG_FOR_TEMP_NAME_MAX];
    memset(a, 'a', 170);
    memset(b, 'a', 170);
    a[170] = b[170] = '\0';
    a[169] = '1';
    b[169] = '2';
    int (*const namers[])(const char *, uint32_t, char *, size_t) = {
        inline_spawn_future_name, inline_tryprop_union_name,
        spawn_arg_region_name, binding_region_name, binding_chan_hold_name};
    for (size_t i = 0; i < sizeof namers / sizeof namers[0]; i++) {
        int m = namers[i](a, 170, x, sizeof x);
        int n = namers[i](b, 170, y, sizeof y);
        TEST_ASSERT_TRUE(m > 0 && (size_t)m < sizeof x);
        TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof y);
        TEST_ASSERT_TRUE(strcmp(x, y) != 0);
        TEST_ASSERT_EQUAL_INT(m, n);
        int k = namers[i]("short", 5, x, sizeof x);
        TEST_ASSERT_TRUE(k > 0 && strncmp(x, "short", 5) == 0);
    }
    char c[CG_FOR_TEMP_BASE_MAX];
    char d[CG_FOR_TEMP_BASE_MAX];
    TEST_ASSERT_EQUAL_INT(
        150, (int)cg_name_clamped_base(a, 150, NULL, 0, c, sizeof c));
    TEST_ASSERT_EQUAL_INT(0, memcmp(c, a, 150));
    TEST_ASSERT_EQUAL_INT(
        CG_FOR_TEMP_BASE_MAX - 1,
        (int)cg_name_clamped_base(a, 170, NULL, 0, c, sizeof c));
    (void)cg_name_clamped_base(b, 170, NULL, 0, d, sizeof d);
    TEST_ASSERT_TRUE(strcmp(c, d) != 0);
    const uint32_t s1[1] = {1}, s2[1] = {2};
    (void)cg_name_clamped_base(a, 170, s1, 1, c, sizeof c);
    (void)cg_name_clamped_base(a, 170, s2, 1, d, sizeof d);
    TEST_ASSERT_TRUE(strcmp(c, d) != 0);
}

/* A count whose product passes VELO_LANG_REPEAT_MAX_LEN (2^40 does not
 * overflow int64) faults out of memory on both backends, before allocating. */
void
test_repeat_huge_count_faults(void)
{
    assert_fault_position_msg("shell_repeat_list_huge_count_faults",
                              "xs: List[int] = [1, 2] * n", "out of memory");
    assert_fault_position_msg("shell_repeat_list_in_place_huge_count_faults",
                              "xs *= n", "out of memory");
    assert_fault_position_msg("shell_repeat_str_huge_count_faults",
                              "s: str = \"ab\" * n", "out of memory");
    assert_fault_position_msg("shell_repeat_list_left_huge_count_faults",
                              "xs: List[int] = n * [1, 2]", "out of memory");
    assert_fault_position_msg("shell_repeat_str_in_place_huge_count_faults",
                              "s *= n", "out of memory");
    assert_fault_position_msg("shell_repeat_str_left_huge_count_faults",
                              "s: str = n * \"ab\"", "out of memory");
}

/* A justify or zfill width past the length cap faults out of memory at its
 * statement on both backends, before allocating. */
void
test_justify_huge_width_faults(void)
{
    assert_fault_position_msg("shell_ljust_huge_width_faults",
                              "t: str = s.ljust(n)", "out of memory");
    assert_fault_position_msg("shell_rjust_huge_width_faults",
                              "t: str = s.rjust(n)", "out of memory");
    assert_fault_position_msg("shell_center_huge_width_faults",
                              "t: str = s.center(n)", "out of memory");
    assert_fault_position_msg("shell_zfill_huge_width_faults",
                              "t: str = s.zfill(n)", "out of memory");
}

#endif /* VELO_CG_RUNS */

/* The VM's answer to a count too large; native's is the same test on the same
 * limit, and a program that reaches it only ends in an out-of-memory fault. */
void
test_str_repeat_too_large(void)
{
    velo_lang_string_pool_t pool;
    memset(&pool, 0, sizeof pool);
    struct velo_lang_string *ab = velo_lang_string_new(&pool, "ab", 2);
    TEST_ASSERT_NOT_NULL(ab);
    TEST_ASSERT_NULL(velo_lang_string_repeat(&pool, ab, INT64_MAX / 2 + 1));
    TEST_ASSERT_NULL(velo_lang_string_repeat(&pool, ab, 1099511627776LL));
    TEST_ASSERT_TRUE(velo_lang_repeat_fits(1, INT32_MAX));
    TEST_ASSERT_FALSE(velo_lang_repeat_fits(2, INT32_MAX / 2 + 1));
    TEST_ASSERT_FALSE(velo_lang_repeat_fits((int64_t)INT32_MAX + 1, 1));
    TEST_ASSERT_TRUE(velo_lang_repeat_fits(0, INT64_MAX));
    TEST_ASSERT_TRUE(velo_lang_repeat_fits(5, -1));
    struct velo_lang_string *none = velo_lang_string_repeat(&pool, ab, -1);
    TEST_ASSERT_NOT_NULL(none);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_str_len(none));
    velo_lang_string_pool_free(&pool);
}

static void
assert_words(const char *line, const char *const *want, int64_t n)
{
    velo_arena_t arena;
    velo_arena_init(&arena, 4096);
    velo_list_i64 *got = velo_cg_tokenize_list(&arena, line);
    TEST_ASSERT_NOT_NULL(got);
    TEST_ASSERT_EQUAL_INT64(n, got->velo__len);
    if (n > 0) {
        TEST_ASSERT_NOT_NULL(got->velo__items);
    }
    for (int64_t i = 0; i < n && got->velo__items != NULL; i++) {
        velo_cgstr *s = (velo_cgstr *)(intptr_t)got->velo__items[i];
        TEST_ASSERT_EQUAL_INT64((int64_t)strlen(want[i]), s->velo__len);
        TEST_ASSERT_EQUAL_MEMORY(want[i], s->velo__bytes, strlen(want[i]) + 1);
    }
    velo_arena_fini(&arena);
}

void
test_module_args_quoting(void)
{
    const char *const plain[] = {"a", "bc"};
    assert_words("  a\t bc  ", plain, 2);
    assert_words("", plain, 0);
    assert_words("   ", plain, 0);
    const char *const blanks[] = {"b c", "", "d\"e\\f", "x y"};
    assert_words("'b c' \"\" \"d\\\"e\\\\f\" x' y'", blanks, 4);
    const char *const literal[] = {"it's", "C:\\dir\\f", "a\\\"b"};
    assert_words("\"it's\" C:\\dir\\f 'a\\\"b'", literal, 3);
    const char *const open_ended[] = {"tail of line "};
    assert_words("'tail of line ", open_ended, 1);
}

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_str_repeat);
    RUN_TEST(test_shell_root_around_a_domain);
    RUN_TEST(test_shell_spawn_of_a_read);
    RUN_TEST(test_shell_ternary_over_parks);
    RUN_TEST(test_shell_parks_in_a_with_file);
    RUN_TEST(test_shell_for_over_a_file);
    RUN_TEST(test_shell_channels_past_a_join);
    RUN_TEST(test_shell_chan_capacity);
    RUN_TEST(test_shell_review_shapes);
    RUN_TEST(test_repeat_huge_count_faults);
    RUN_TEST(test_justify_huge_width_faults);
    RUN_TEST(test_shell_long_loop_vars);
    RUN_TEST(test_shell_long_binding_names);
    RUN_TEST(test_binding_temp_names_distinct);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    RUN_TEST(test_str_repeat_too_large);
    RUN_TEST(test_module_args_quoting);
    /* The files the cases write in the working directory. */
    (void)remove("velo_shell_gaps_w.tmp");
    (void)remove("velo_shell_gaps_f.tmp");
    (void)remove("velo_shell_gaps_h.tmp");
    return UNITY_END();
}
