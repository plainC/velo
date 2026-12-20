/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sum.c
 * @brief The `sum(it[, start])` builtin agrees on both backends and prints the
 *        absolute outputs below (tests/lang_cases/codegen/58_sum.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A List, a Set (each element once) and a range; start given or 0; empty. */
void
test_sum_shapes(void)
{
    assert_codegen_out("sum_shapes",
                       "6\n16\n0\n-4\n9\n45\n21\n0\n0\n110\n12\n");
}

/* Left to right from start, Neumaier-compensated: 0.1 + 0.2 + 0.3 is 0.6
 * where the plain loop's answer is 0.6000000000000001; an int start widened. */
void
test_sum_float_order(void)
{
    assert_codegen_out("sum_float_order",
                       "0.6\n0.6000000000000001\nFalse\n1.6\n1.1\n0\n2\n0\n"
                       "-0\n1\n");
}

/* Compensation changes the answer where a plain sum loses the 1.0 (the
 * values CPython 3.12+ prints); a non-finite error term is dropped, so an
 * overflowing or infinite run keeps the plain sum's inf / nan. */
void
test_sum_compensated(void)
{
    assert_codegen_out("sum_compensated",
                       "1\n1\n2\n4\n1\n0\ninf\ninf\nnan\ninf\n-inf\n");
}

/* A float start over int elements is a float sum, each element converted:
 * List, Set, range (element by element, not in closed form). */
void
test_sum_mixed(void)
{
    assert_codegen_out("sum_mixed",
                       "6.5\n9.5\n6.5\n38.5\n0.25\n0.25\n"
                       "1.0000000000000004e+16\n1.000000000000001e+16\n"
                       "9007199254740994\n3.25\n5\n");
}

/* `start=` is the positional start, in every shape. */
void
test_sum_start_kw(void)
{
    assert_codegen_out("sum_start_kw", "16\n1.75\n1.25\n106\n6.5\n16\n1\n0\n");
}

/* An int sum wraps as `+` does; a range's closed form is the wrapping
 * loop's answer, also past 2^63 in the middle of the range. */
void
test_sum_int_wrap(void)
{
    assert_codegen_out("sum_int_wrap",
                       "-9223372036854775808\n9223372036854775807\n"
                       "-9223372036854775804\n-5946744076209551616\nTrue\n");
}

/* A method, a generator, a parking task, a while condition, a match subject,
 * a Domain body, a lambda, and a local named sum. */
void
test_sum_block_contexts(void)
{
    assert_codegen_out("sum_block_contexts",
                       "6\n0.5\n0.75\n11\n[0, 1, 2, 3, 4]\nten\n"
                       "[0, 11, 22] 33\n9\n6\n");
}

/* A range that is only ever an argument (`sum(range(n))`, `len(range(4))`)
 * is a range VALUE: the emitted C must still pull in the range runtime. */
void
test_sum_range_only(void)
{
    assert_codegen_out("sum_range_only", "10\n4\n");
    assert_codegen_out("sum_range_negative_step",
                       "22\n23.5\n122\n7\n0\n2.5\n-49.75\n");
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
    RUN_TEST(test_sum_shapes);
    RUN_TEST(test_sum_float_order);
    RUN_TEST(test_sum_compensated);
    RUN_TEST(test_sum_mixed);
    RUN_TEST(test_sum_start_kw);
    RUN_TEST(test_sum_int_wrap);
    RUN_TEST(test_sum_block_contexts);
    RUN_TEST(test_sum_range_only);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
