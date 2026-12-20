/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_random_choices.c
 * @brief `random.choices(r, xs, weights=ws, k=1)` agrees on both backends
 *        and replays per seed: the absolute outputs below
 *        (tests/lang_cases/codegen/60_random_choices.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Seed 2026's draws: int and float weights, k, a zero weight never drawn,
 * k <= 0 draws nothing, and the generator's state after them. */
void
test_random_choices_draws(void)
{
    assert_codegen_loaded_pure_out(
        "random_choices_draws",
        "[\"c\", \"c\", \"c\", \"c\", \"c\", \"c\", \"c\", \"c\", \"c\", "
        "\"b\"]\n[20]\n20\n[1.5, 1.5, 1.5]\n[\"y\", \"y\", \"y\", \"y\"]\n"
        "[]\n[]\n-7672765440507556839\n");
}

/* One seed, one sequence (by-pointer elements too); the counts over 400
 * draws with weights 1:0:3. */
void
test_random_choices_replay(void)
{
    assert_codegen_loaded_pure_out(
        "random_choices_replay",
        "True\n[2, 1, 3, 3, 2, 1]\nTrue\n[102, 0, 298]\n");
}

/* A length mismatch either way, a zero total and an infinite one fault with
 * the reason as the message, on both backends; nothing more is printed (the
 * message and its position: test_lang_codegen_fault_msg). */
void
test_random_choices_faults(void)
{
    assert_codegen_loaded_pure_out("random_choices_fault_short_weights",
                                   "before\n");
    assert_codegen_loaded_pure_out("random_choices_fault_long_weights",
                                   "before\n");
    assert_codegen_loaded_pure_out("random_choices_fault_zero_total",
                                   "before\n");
    assert_codegen_loaded_pure_out("random_choices_fault_inf_total",
                                   "before\n");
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
    RUN_TEST(test_random_choices_draws);
    RUN_TEST(test_random_choices_replay);
    RUN_TEST(test_random_choices_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
