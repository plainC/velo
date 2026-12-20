/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sum_eq.c
 * @brief `==` on a sum whose every variant declares `__eq__` is structural on
 *        both backends (gitea #1663, tests/lang_cases/codegen/135_sum_eq.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every block context; a derived and a hand-written variant `__eq__`. */
void
test_sum_eq_contexts(void)
{
    assert_codegen_out("sum_eq_contexts",
                       "True False False True\nneg True\nzero True\n"
                       "pos True\nwhile 0\nmethod True False\narm True\n"
                       "select True True\ndom True\nbody\ndefer True\n"
                       "gen True\ngen False\ngen False\nlambda True False\n"
                       "[True, True, False]\n");
}

/* None equals only None; a variant operand either side; `in`. */
void
test_sum_eq_none_variant_in(void)
{
    assert_codegen_out("sum_eq_none_variant_in",
                       "True False True True False\nTrue False False\n"
                       "True True False True\nFalse False True\nTrue True\n"
                       "False\n");
}

/* A variant `__eq__` whose `other` is the sum itself. */
void
test_sum_eq_other_is_the_sum(void)
{
    assert_codegen_out("sum_eq_other_is_the_sum", "True False False True\n");
}

/* A derived `__eq__`'s sum field: structural, None, and identity. */
void
test_sum_eq_derived_field(void)
{
    assert_codegen_out("sum_eq_derived_field",
                       "True\nFalse\nTrue\nFalse\nTrue False\nTrue False\n");
}

/* A faulting variant `__eq__` faults at its own line. */
void
test_sum_eq_variant_faults(void)
{
    assert_fault_position_msg_after("sum_eq_variant_faults",
                                    "return 100 // self.v == 100 // other.v",
                                    "first True\n", "division by zero");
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
    RUN_TEST(test_sum_eq_contexts);
    RUN_TEST(test_sum_eq_none_variant_in);
    RUN_TEST(test_sum_eq_other_is_the_sum);
    RUN_TEST(test_sum_eq_derived_field);
    RUN_TEST(test_sum_eq_variant_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
