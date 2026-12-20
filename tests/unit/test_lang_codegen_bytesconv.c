/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_bytesconv.c
 * @brief bytes <-> Array (gitea #1709) on both backends:
 *        `a.to_le_bytes()`, `Array[fmt].from_le_bytes(b)`,
 *        `fs.read_into(f, pos, a)` and `write(f, b)`
 *        (tests/lang_cases/codegen/141_bytesconv.velo,
 *        142_bytesconv_shadow.velo), and the empty Array / Tensor
 *        (156_empty_arrays.velo).
 *
 * Both backends call ONE core (velo/lang/bytesconv.h), so a parity diff alone
 * runs it twice and compares it with itself (the bits-module lesson): every
 * stdout here is ABSOLUTE, its bit patterns computed outside velo (struct and
 * an exact-rational round-to-nearest-even; the case comments name the
 * values). One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <string.h>

#include "velo/lang/loader.h"
#include "velo/types.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every storage format's image of values stored through `a[i] = x`, the
 * F16/BF16 narrowing's ties-to-even and overflow edges included. */
void
test_bytesconv_to_le_bytes_exact(void)
{
    assert_codegen_out(
        "bytesconv_to_le_bytes_exact",
        "F64 000000000000f03f00000000000004c09c7500883ce4377e00000000000000"
        "800100000000000000\n"
        "F32 0000c03f000000c0cdcccc3dffff7f7f01000000000000800000807f\n"
        "F16 003c023c007cff7b0000010001000080fffb662e\n"
        "BF16 803f823f49400080807f010000000100cd3d\n"
        "I64 00000000000000c0ffffffffffffffffffffffffffffff7f\n"
        "I32 ffffffffffffff7f00000080409c0000\n"
        "I16 409cffffff7f\n"
        "I8 c8807f\n"
        "U8 ff00ffc8 4\n");
}

/* NaN payloads, infinities, -0.0 and subnormals come back bit for bit, and
 * read as the exact values the case comment names. */
void
test_bytesconv_from_le_bytes_exact(void)
{
    assert_codegen_out("bytesconv_from_le_bytes_exact",
                       "6 1.401298464324817e-45 -0 inf -inf True True\n"
                       "True 01000000000000800000807f000080ff0100807f4523c1"
                       "7f\n"
                       "3 True 2.225073858507201e-308 1e+300\n"
                       "True\n"
                       "5 5.9604644775390625e-08 65504 -inf True -0\n"
                       "True\n"
                       "4 3.140625 9.183549615799121e-41 -inf True\n"
                       "True\n"
                       "2 -4611686018427387904 9223372036854775807\n"
                       "2 -1 40000\n"
                       "2 -25536 32767\n"
                       "3 -56 127 -128\n"
                       "3 200 0 255\n");
}

/* A Tensor in row-major order, a view through its strides. */
void
test_bytesconv_views_and_tensors(void)
{
    assert_codegen_out("bytesconv_views_and_tensors",
                       "010002000300040005000600\n"
                       "010004000200050003000600\n"
                       "fd0003\n"
                       "feff00\n"
                       "6 3 6\n");
}

/* Bytes that make no whole Array fault, positioned, with one wording on both
 * backends; no bytes make an empty Array, and back (gitea #1844). */
void
test_bytesconv_from_le_bytes_faults(void)
{
    assert_fault_position_msg_after(
        "bytesconv_from_le_bytes_partial_faults",
        "a = Array[F32].from_le_bytes(b)", "2\n",
        "from_le_bytes(): 3 bytes is not a whole number of 4-byte F32 "
        "elements");
    assert_codegen_out("bytesconv_from_le_bytes_empty", "0 0\n");
    /* A fresh Array per call: a rewinding loop mints and drops them. */
    assert_codegen_out("bytesconv_from_le_bytes_rewind", "1502000 1 616 7 2\n");
}

/* write(f, bytes), then fs.read_into: whole elements only, the end of the
 * file, a strided view, a Tensor, and the File's offset left alone. */
void
test_bytesconv_write_and_read_into(void)
{
    assert_codegen_loaded_pure_out("bytesconv_write_bytes_and_read_into",
                                   "10\n"
                                   "8 1 -2 -1 -1\n"
                                   "6 63 0 -64\n"
                                   "0 0 7 0\n"
                                   "4 0000c000ff000000\n"
                                   "4 0 0 0 192\n"
                                   "True\n");
}

/* A struct method, a spawned task, a Domain body, a generator, a match arm
 * and a while loop. */
void
test_bytesconv_block_contexts(void)
{
    assert_codegen_loaded_pure_out("bytesconv_block_contexts",
                                   "0000204000000000\n"
                                   "kid 6\n"
                                   "dom 2.5\n"
                                   "gen 9\n"
                                   "loop 4 0102030400000000\n"
                                   "loop 0 0102030400000000\n");
}

/* A File with no position: the IoError half, built by the VM's row and the
 * emitted wrapper alike. */
void
test_bytesconv_read_into_ioerror(void)
{
    assert_codegen_loaded_pure_out("bytesconv_read_into_ioerror",
                                   "pipe 1410 0 0\n");
}

/* A row range of a `mut` Array is a view: every write through it lands in
 * the Array (gitea #1721). */
void
test_bytesconv_read_into_row_range(void)
{
    assert_codegen_loaded_pure_out("bytesconv_read_into_row_range",
                                   "4\n"
                                   "2\n"
                                   "090002030605\n");
}

/* A local named `Array` holding structs with their own `from_le_bytes`: the
 * method runs even where its receiver's declaration index equals the
 * builtin's call kind (142_bytesconv_shadow.velo). */
void
test_bytesconv_shadowed_array(void)
{
    assert_codegen_out("bytesconv_shadowed_array_calls_the_method", "112\n");
}

/* A negative position, a File not open for reading and a closed File are
 * programmer errors: faults worded as the fs rows' are. */
void
test_bytesconv_read_into_faults(void)
{
    assert_fault_position_msg(
        "bytesconv_read_into_negative_pos_faults",
        "n = fs.read_into(stdin(), p, a) !",
        "fs.read_into(): the position must not be negative");
    assert_fault_position_msg(
        "bytesconv_read_into_write_only_faults",
        "n = fs.read_into(stdout(), 0, a) !",
        "fs.read_into(): the File is not open for reading");
    assert_fault_position_msg("bytesconv_read_into_closed_faults",
                              "n = fs.read_into(f, 0, a) !",
                              "fs.read_into(): the File is closed");
}

/* A digit after a non-printable byte: legal C either way, but MSVC refuses
 * `"\0001"` under /WX (C4125), so the emitter splits the literal there.
 * Text pin, so a gcc-only box sees the MSVC failure. */
void
test_bytesconv_octal_then_digit(void)
{
    assert_codegen_out("bytesconv_octal_then_digit", "4 0 49 127 57\n");
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "bytesconv_octal_then_digit", &loaded, &diag),
        diag.msg);
    static char c[262144];
    emit_c_text(loaded.merged, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "\"\\000\" \"1\\177\" \"9\""),
                                 "the literal is not split after its escapes");
    velo_lang_loaded_free(&loaded);
}

/* A run-time length of 0 is an EMPTY Array / Tensor (gitea #1844,
 * tests/lang_cases/codegen/156_empty_arrays.velo), on both backends: every
 * kernel answers numpy's value (a sum 0, a mean nan, an empty-inner matmul
 * zeros), it crosses a spawn, an index faults positioned, a run-time-shaped
 * `@grad` takes an empty axis 0, and an all-empty safetensors file round-trips.
 */
void
test_empty_arrays(void)
{
    assert_codegen_out("empty_array_ops", "0 0 nan 0\n"
                                          "0 0 0 0 0\n"
                                          "0 0 0\n"
                                          "0 3 0\n"
                                          "0 nan\n"
                                          "0 0 0 0\n"
                                          "0\n");
    assert_fault_position_after("empty_array_index_faults", "return int(a[0])",
                                "0\n");
    assert_codegen_loaded_pure_out("grad_dynamic_empty_axis0", "0 0 3\n");
    assert_codegen_loaded_pure_out("safetensors_empty_only_round_trip",
                                   "2 0 3 3 0\n");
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
    RUN_TEST(test_bytesconv_to_le_bytes_exact);
    RUN_TEST(test_bytesconv_from_le_bytes_exact);
    RUN_TEST(test_bytesconv_views_and_tensors);
    RUN_TEST(test_bytesconv_from_le_bytes_faults);
    RUN_TEST(test_bytesconv_write_and_read_into);
    RUN_TEST(test_bytesconv_block_contexts);
    RUN_TEST(test_bytesconv_read_into_ioerror);
    RUN_TEST(test_bytesconv_read_into_row_range);
    RUN_TEST(test_bytesconv_shadowed_array);
    RUN_TEST(test_bytesconv_read_into_faults);
    RUN_TEST(test_bytesconv_octal_then_digit);
    RUN_TEST(test_empty_arrays);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
