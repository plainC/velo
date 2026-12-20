/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_bit_aug_ops.c
 * @brief gitea #1087: the bitwise augmented assignments `|= &= ^= <<= >>=`
 *        agree on both backends and return the ABSOLUTE values below
 *        (tests/lang_cases/codegen/61_bit_aug_ops.velo spells each encoding).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* All five on an int local, the floored `>>` of a negative and the wrap of
 * `<<` into the sign bit. */
void
test_bit_aug_int_local(void)
{
    assert_codegen_value("bit_aug_int_local", 806044);
}

/* A field, List / Dict (int and str keys) / Array elements and a shared Dict
 * value. */
void
test_bit_aug_targets(void)
{
    assert_codegen_value("bit_aug_targets", 732141231126LL);
}

/* The target's index, key and receiver are evaluated once per store. */
void
test_bit_aug_target_once(void)
{
    assert_codegen_value("bit_aug_target_once", 45612065);
}

/* `g |= Fl.B` on a `@flags` local is `g = g | Fl.B`. */
void
test_bit_aug_flags_local(void)
{
    assert_codegen_value("bit_aug_flags_local", 24);
}

/* A method body, a loop / if, a match arm, a Domain body and an async body
 * across a park. */
void
test_bit_aug_contexts(void)
{
    assert_codegen_value("bit_aug_contexts", 39952111);
}

/* A procedural macro reifies every new ast.AssignOp member. */
void
test_bit_aug_macro(void)
{
    assert_codegen_loaded_pure_out("bit_aug_macro", "3\n");
}

/* A bitwise compound over a park runs on the VM and declines natively. */
void
test_bit_aug_park_declines(void)
{
    assert_codegen_declines("bit_aug_park_declines", 7);
}

/* A shift count outside [0, 63] faults at the store on every target kind,
 * with the plain operator's message and the statement's own position. */
void
test_bit_aug_shift_faults(void)
{
    static const char *const msg = "shift amount out of range [0, 63]";
    assert_fault_position_msg("bit_aug_fault_shl_local", "a <<= id(64)", msg);
    assert_fault_position_msg("bit_aug_fault_shr_field", ".v >>= id(0 - 1)",
                              msg);
    assert_fault_position_msg("bit_aug_fault_shl_list", "[1] <<= id(70)", msg);
    assert_fault_position_msg("bit_aug_fault_shr_dict", "[\"a\"] >>= id(64)",
                              msg);
    assert_fault_position_msg("bit_aug_fault_shl_array", "[0] <<= id(64)", msg);
    assert_fault_position_msg("bit_aug_fault_shl_shared", "[1] <<= id(64)",
                              msg);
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
    RUN_TEST(test_bit_aug_int_local);
    RUN_TEST(test_bit_aug_targets);
    RUN_TEST(test_bit_aug_target_once);
    RUN_TEST(test_bit_aug_flags_local);
    RUN_TEST(test_bit_aug_contexts);
    RUN_TEST(test_bit_aug_macro);
    RUN_TEST(test_bit_aug_park_declines);
    RUN_TEST(test_bit_aug_shift_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
