/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_safetensors.c
 * @brief The `safetensors` module (gitea #1707) on both backends
 *        (tests/lang_cases/codegen/143_safetensors.velo).
 *
 * Every case reads the checked-in fixtures under tests/fixtures/safetensors/
 * (tools/make_safetensors_fixtures.py, cross-checked byte for byte against
 * the Python `safetensors` library), passed as the first argument. Both
 * backends read tensors through one fs.read_into core, so every stdout here
 * is ABSOLUTE: the hex images and the golden outputs were computed by the
 * fixture script, outside velo. One of the test_lang_codegen_* binaries: the
 * shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

static char *const k_fixture_dir[] = {(char *)VELO_SAFETENSORS_FIXTURE_DIR};

/* A 2-layer MLP's forward pass over loaded weights, against golden outputs
 * computed in f64 by the fixture script. */
void
test_model_formats(void)
{
    assert_codegen_loaded_pure("model_vtm_compat_read");
    assert_case_vm_int("model_vtm_compat_read", 0);
    assert_codegen_loaded_pure("model_safetensors_layout");
    assert_case_vm_int("model_safetensors_layout", 0);
    assert_codegen_loaded_pure("model_safetensors_refusals");
    assert_case_vm_int("model_safetensors_refusals", 0);
    (void)remove("velo_model_vc.tmp");
    (void)remove("velo_model_sl.safetensors");
    (void)remove("velo_model_refuse.safetensors");
    (void)remove("velo_model_refuse_junk.tmp");
}

void
test_safetensors_mlp_forward(void)
{
    assert_codegen_loaded_args_out(
        "safetensors_mlp_forward", k_fixture_dir, 1,
        "{\"format\": \"pt\"} [\"fc1.bias\", \"fc1.weight\", \"fc2.bias\", "
        "\"fc2.weight\"]\n"
        "[2, 3]\n"
        "-0.989896\n"
        "0.492206\n"
        "-2.011444\n"
        "-1.181106\n"
        "1.027317\n"
        "-0.368829\n"
        "within 1e-5: True\n");
}

/* Each supported dtype decoded exactly, a rank-0 scalar, the metadata. */
void
test_safetensors_dtypes_exact(void)
{
    assert_codegen_loaded_args_out(
        "safetensors_dtypes_exact", k_fixture_dir, 1,
        "{\"source\": \"make_safetensors_fixtures.py\"}\n"
        "a_f32 F32 [2, 2] [1, -2.5, 3.25, 0.125] "
        "0000803f000020c0000050400000003e\n"
        "b_f16 F16 [3] [1, 0.5, -65504] 003c0038fffb\n"
        "c_bf16 BF16 [2] [1, 3.140625] 803f4940\n"
        "d_f64 F64 [2] [3.141592653589793, -1e+300] "
        "182d4454fb2109409c7500883ce437fe\n"
        "e_i64 I64 [2, 3] [0, 1, -1, 1099511627776, -4611686018427387904, 7] "
        "00000000000000000100000000000000ffffffffffffffff0000000000010000"
        "00000000000000c00700000000000000\n"
        "s_f32 F32 [] [42.5] 00002a42\n");
}

/* save writes the reference writer's bytes; velo-made tensors (NaN payload,
 * -0.0, infinities, a subnormal) survive save -> load bit for bit. */
void
test_safetensors_round_trip_exact(void)
{
    assert_codegen_loaded_args_out("safetensors_round_trip_exact",
                                   k_fixture_dir, 1,
                                   "same file: True\n"
                                   "True 6\n"
                                   "b True BF16 [1, 2] c17f80ff\n"
                                   "d True F64 [1, 1, 1] 0100000000000000\n"
                                   "e True F32 [0, 3] \n"
                                   "h True F16 [3] 017e0080007c\n"
                                   "i True I64 [] ffffffffffffff7f\n"
                                   "nan_negzero_inf_sub True F32 [2, 2] "
                                   "0100c07f00000080000080ff01000000\n"
                                   "empty matrix 0 3\n"
                                   "16 0\n");
}

/* Every malformed fixture refused with its own message and position. */
void
test_safetensors_malformed_refused(void)
{
    assert_codegen_loaded_args_out(
        "safetensors_malformed_refused", k_fixture_dir, 1,
        "bad_short: file is 5 bytes, shorter than its 8-byte header length "
        "@ 0\n"
        "bad_header_len: header length 1099511627776 out of range for a "
        "518-byte file @ 0\n"
        "bad_truncated: b_f16: data ends at byte 94 of a 89-byte data "
        "section (a truncated file?) @ 8\n"
        "bad_json: header is not JSON: unexpected end of input @ 16\n"
        "bad_dtype: x: dtype C64 is not supported (F32, F16, BF16, F64, I64) "
        "@ 8\n"
        "bad_overlap: y overlaps x @ 124\n"
        "bad_offsets: x: data_offsets [8, 0] end before they start @ 8\n"
        "bad_shape: x: shape [3] of F32 is 12 bytes, data_offsets span 8 "
        "@ 8\n"
        "bad_gap: bytes 4..8 of the data section are in no tensor @ 124\n"
        "bad_tail: the last 4 bytes of the data section are in no tensor "
        "@ 72\n"
        "bad_duplicate: duplicate entry x @ 8\n"
        "bad_utf8: header is not UTF-8: invalid UTF-8 @ 10\n"
        "bad_brace: header does not start with '{' @ 8\n"
        "bad_missing_key: x: entry needs dtype, shape and data_offsets @ 8\n"
        "empty_extent: loaded [\"x\"] empty\n"
        "bad_fraction: x: shape[0]: 2.0 is not a non-negative integer @ 8\n"
        "bad_huge_shape: x: shape [2147483648, 2147483648, 4] holds more "
        "elements than the data section @ 8\n"
        "bad_metadata: __metadata__: k is not a string @ 8\n"
        "bad_deep: header nests deeper than 3 @ 15\n"
        "bad_dup_key: x: duplicate key dtype @ 8\n"
        "bad_entry: x: entry is not a JSON object @ 8\n"
        "bad_dtype_type: x: dtype is not a string @ 8\n"
        "bad_offsets_len: x: data_offsets needs 2 entries, has 3 @ 8\n"
        "bad_metadata_obj: __metadata__ is not a JSON object @ 8\n"
        "bad_metadata_dup: __metadata__: duplicate key k @ 8\n"
        "extra_key: loaded [\"x\"] 1 2\n"
        "no_such_file: IoError\n");
}

/* save and the two accessors refuse what they cannot represent. */
void
test_safetensors_save_and_accessors_refuse(void)
{
    assert_codegen_loaded_pure_out(
        "safetensors_save_and_accessors_refuse",
        "matrix: no tensor named nope -1\n"
        "matrix: v: rank 1, a matrix needs 2 -1\n"
        "matrix: h is F16, not F32 -1\n"
        "matrix: lie: shape [4, 2] does not hold its 6 elements -1\n"
        "matrix m 2 3\n"
        "vector: no tensor named nope -1\n"
        "vector: m: rank 2, a vector needs 1 -1\n"
        "vector: h is F16, not F32 -1\n"
        "vector: lie1: shape [5] does not hold its 6 elements -1\n"
        "vector v 3\n"
        "refused: x: shape [4, 2] holds 8 elements, its data 6 -1\n"
        "refused: z: extent -1 in shape [1, -1] -1\n"
        "refused: a tensor cannot be named __metadata__ -1\n"
        "nothing written\n");
}

/* A failed write is save's IoError, not a fault (Linux's /dev/full; the
 * case reports its absence elsewhere). */
void
test_safetensors_save_write_error_is_ioerror(void)
{
#if defined(__linux__)
    const char *want = "IoError ErrorKind.NO_SPACE\n";
#else
    const char *want = "no /dev/full\n";
#endif
    assert_codegen_loaded_pure_out("safetensors_save_write_error_is_ioerror",
                                   want);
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
    RUN_TEST(test_safetensors_mlp_forward);
    RUN_TEST(test_model_formats);
    RUN_TEST(test_safetensors_dtypes_exact);
    RUN_TEST(test_safetensors_round_trip_exact);
    RUN_TEST(test_safetensors_malformed_refused);
    RUN_TEST(test_safetensors_save_and_accessors_refuse);
    RUN_TEST(test_safetensors_save_write_error_is_ioerror);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
