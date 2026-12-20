/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_image.c
 * @brief The `image` stdlib module (gitea #1653, docs/image-design.md): its
 *        types on both backends (tests/lang_cases/codegen/185_image_types.velo
 *        spells each case): `new*` shapes, pixels shared with the image,
 *        `AnyImage` matched, an image across a spawn and a channel, and the
 *        size check's fault at the module's own site; its conversions
 *        (186_image_convert.velo) and its ops (189_image_ops.velo).
 *
 * Every stdout is an ABSOLUTE expectation. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* `new`, `new16`, `new_f32`: zeros of H x W x C, the tags as asked; the
 * err_* codes, default bounds and Layout at their ruled values. */
void
test_image_new_shapes(void)
{
    assert_codegen_loaded_pure_out("image_new_shapes",
                                   "4 3 3 3 0 0 0\n"
                                   "2 5 1 2\n"
                                   "1 1 4 1\n"
                                   "2\n"
                                   "1 7 134217728 268435456 1\n");
}

/* A write through `img.pixels`, a tensor bound to it or a callee's
 * reference is a write to the image; U8 wraps, U16 keeps its range. */
void
test_image_pixels_are_shared(void)
{
    assert_codegen_loaded_pure_out("image_pixels_are_shared",
                                   "65535 40000 105535\n"
                                   "44\n"
                                   "seed 7\n");
}

/* `AnyImage` by variant; a spawn argument, a spawned result and a channel
 * copy the pixels, `meta` and the tags: a write on one side is not seen on
 * the other. */
void
test_image_any_crossings(void)
{
    assert_codegen_loaded_pure_out("image_any_crossings", "8 16 32\n"
                                                          "2310 1\n"
                                                          "1 v 2 2 65000\n"
                                                          "200 1 2 1 2 1 1\n");
}

/* An image of no pixels faults at image's one size check. */
void
test_image_new_faults_empty(void)
{
    const char *src = velo_lang_stdlib_source("image", 5);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(
        "image_new_faults_empty", src, "<image>",
        "fault(f\"image: {width} x {height}: an image is at least 1 x 1\")", "",
        true, "image: 0 x 3: an image is at least 1 x 1");
}

/* `to_tensor` per format and layout, normalised or not: every value is
 * numpy's `((a / scale - mean) / std).astype(np.float32)`
 * (186_image_convert.velo). */
void
test_image_to_tensor_golden(void)
{
    assert_codegen_loaded_pure_out(
        "image_to_tensor_golden",
        "3 2 3\n"
        "0 0.03921568766236305 0.0784313753247261\n"
        "0.3921568691730499 0.4313725531101227 0.47058823704719543\n"
        "0.003921568859368563 0.04313725605607033 0.08235294371843338\n"
        "0.3960784375667572 0.43529412150382996 0.4745098054409027\n"
        "0.007843137718737125 0.0470588244497776 0.08627451211214066\n"
        "0.4000000059604645 0.43921568989753723 0.47843137383461\n"
        "1 2 2\n"
        "-1 0.375 1.5259021893143654e-05 -0.12499237060546875\n"
        "-1.0262008905410767 4.660714149475098 -6.248888969421387 "
        "0.10000000149011612\n");
}

/* `from_tensor`'s clamp, NaN, infinities and ties to even, mean/std undone,
 * both layouts. */
void
test_image_from_tensor_clamp(void)
{
    assert_codegen_loaded_pure_out("image_from_tensor_clamp",
                                   "255 0 0 255 0 128 255 0  8 1\n"
                                   "126 128 2 1 1\n"
                                   "2 1 4 1 128 255 0 128\n");
}

/* Every 8-bit value through `to_tensor` and back, C 1..4, both layouts,
 * plain and normalised: no mismatch. */
void
test_image_roundtrip_every_u8(void)
{
    assert_codegen_loaded_pure_out("image_roundtrip_every_u8", "16 0\n");
}

/* `from_pixels*`: a compact block shared, a transpose or offset slice
 * copied, C picking the channel model. */
void
test_image_from_pixels_share_copy(void)
{
    assert_codegen_loaded_pure_out("image_from_pixels_share_copy",
                                   "7 4 2 3 2\n"
                                   "0 500 2 3 1\n"
                                   "0 0.75 2 2\n");
}

/* `stack` of three formats, both layouts, and `from_batch` back. */
void
test_image_stack_batches(void)
{
    assert_codegen_loaded_pure_out("image_stack_batches", "3 2 1 2\n"
                                                          "1 1 0.5 2.5\n"
                                                          "3 1 2 2\n"
                                                          "1 1 0 -1\n"
                                                          "128 0 2\n");
}

/* A converted tensor, a batch and an image made from a tensor across a
 * spawn and a channel. */
void
test_image_tensor_crossings(void)
{
    assert_codegen_loaded_pure_out("image_tensor_crossings",
                                   "2 0.20000000298023224\n"
                                   "26 0.20000000298023224\n"
                                   "51 255\n");
}

/* One conversion fault at its own site in image.velo. */
static void
assert_image_fault(const char *name, const char *needle, const char *msg)
{
    const char *src = velo_lang_stdlib_source("image", 5);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<image>", needle, "", true, msg);
}

/* Each conversion check faults at its site, naming what it refused. */
void
test_image_conv_faults(void)
{
    assert_image_fault("image_conv_fault_channels",
                       "fault(f\"image.{what}: {c} channels: an image has",
                       "image.from_tensor: 5 channels: an image has 1 to 4");
    assert_image_fault("image_conv_fault_mean",
                       "fault(f\"image.{what}: {len(mean)} means",
                       "image.to_tensor: 2 means for 3 channels");
    assert_image_fault("image_conv_fault_std",
                       "fault(f\"image.{what}: standard deviation {k} is 0\")",
                       "image.to_tensor: standard deviation 0 is 0");
    assert_image_fault("image_conv_fault_stack_size",
                       "fault(f\"image.stack: image {i} is",
                       "image.stack: image 2 is 3 x 2 x 3, image 0 2 x 2 x 3");
    assert_image_fault("image_conv_fault_batch_index",
                       "fault(f\"image.from_batch: image {i} of a batch",
                       "image.from_batch: image 2 of a batch of 2");
    assert_image_fault("image_conv_fault_model",
                       "fault(f\"image.{what}: {c} channels in the pixels",
                       "image.to_tensor: 3 channels in the pixels of a "
                       "Channels.RGBA image");
}

/* The geometric ops (189_image_ops.velo): crop, flips, every rotation
 * (numpy's rot90, k taken mod 4), swap_rb, on each format and on pixels
 * that are a transposed view. */
void
test_image_ops_geometry(void)
{
    assert_codegen_loaded_pure_out(
        "image_ops_geometry",
        "2x2: 10/13 20/23 110/113 120/123\n"
        "1x1: 120/123\n"
        "3x2: 20/23 10/13 0/3 120/123 110/113 100/103\n"
        "3x2: 100/103 110/113 120/123 0/3 10/13 20/23\n"
        "-1 2x3: 100/103 0/3 110/113 10/13 120/123 20/23\n"
        "0 3x2: 0/3 10/13 20/23 100/103 110/113 120/123\n"
        "1 2x3: 20/23 120/123 10/13 110/113 0/3 100/103\n"
        "2 3x2: 120/123 110/113 100/103 20/23 10/13 0/3\n"
        "3 2x3: 100/103 0/3 110/113 10/13 120/123 20/23\n"
        "4 3x2: 0/3 10/13 20/23 100/103 110/113 120/123\n"
        "5 2x3: 20/23 120/123 10/13 110/113 0/3 100/103\n"
        "2x3: 20/23 120/123 10/13 110/113 0/3 100/103\n"
        "122 121 120 123 True\n"
        "60000 70 2 2\n"
        "0.75 0.75 0.75\n"
        "2x1: 0/20 1/21 2x2: 11 10 21 20\n");
}

/* `convert` between the channel models (BT.601 luma, alpha added opaque
 * or kept) and the sample formats both ways (257, the rounded narrowing,
 * the clamp, NaN, ties to even). */
void
test_image_ops_convert_formats(void)
{
    assert_codegen_loaded_pure_out(
        "image_ops_convert_formats",
        "1: 124 124 124 255\n"
        "2: 124 7 124 124 7\n"
        "3: 200 100 50 200 50 255\n"
        "4: 200 100 50 7 200 50 7\n"
        "21589 65535\n"
        "0.621000 1.000000\n"
        "0 257 32896 65535\n"
        "0 0 1 128 255\n"
        "0 65535 0 32768 2 65535 128 255\n"
        "0.501960813999176 0.501960813999176 0.5 128 32896\n");
}

/* The sRGB curve each way per format, alpha untouched, the tag changed,
 * an image already in the space copied. */
void
test_image_ops_transfer(void)
{
    assert_codegen_loaded_pure_out("image_ops_transfer",
                                   "1: 0/0 1/10 1/11 55/128 147/200 255/255\n"
                                   "0: 0 13 13 128 200 255\n"
                                   "0 128 55\n"
                                   "14028 1000 65535 32768\n"
                                   "0.214041 0.001548 1.000000 0.500000\n");
}

/* `resize`: BILINEAR equal to Pillow 12 (gray, RGB, RGBA premultiplied),
 * NEAREST and AREA equal to numpy's, the 16-bit and float twins. */
void
test_image_ops_resize_golden(void)
{
    assert_codegen_loaded_pure_out(
        "image_ops_resize_golden",
        "3x2 789 57 165 12x9 13869 0 30\n"
        "4x3 4570 45 75 5x11 20926 13 100\n"
        "3x2 2866 41 192 8x7 27874 0 226\n"
        "3x2 858 60 226 11x4 5524 0 30\n"
        "3x2 770 46 152 3x2 2285 60 81 2x2 1941 42 196\n"
        "0 7x5 4592 99 30\n"
        "14576 42478 165\n"
        "0.180504 0.596863\n");
}

/* Every op answers a new image with the tags carried and `meta` copied;
 * a resize at exactly `max_pixels` and with no bound. */
void
test_image_ops_keep_tags(void)
{
    assert_codegen_loaded_pure_out("image_ops_keep_tags", "v 0 2 3\n"
                                                          "2 8 2 v\n"
                                                          "1 2 1\n"
                                                          "3 2 3\n");
}

/* Each op's check faults at its site in image.velo, before any row runs:
 * a resize past max_pixels or a tensor allocates nothing. */
void
test_image_ops_faults(void)
{
    assert_image_fault("image_ops_fault_crop",
                       "fault(f\"image.crop: {w} x {h} at ({x}, {y}) is not",
                       "image.crop: 3 x 1 at (2, 1) is not inside a 4 x 3 "
                       "image");
    assert_image_fault("image_ops_fault_swap",
                       "fault(f\"image.{what}: a {c}-channel image has no",
                       "image.swap_rb: a 2-channel image has no red and blue");
    assert_image_fault("image_ops_fault_resize_size",
                       "fault(f\"image.resize: {w} x {h}: an image is at",
                       "image.resize: 0 x 5: an image is at least 1 x 1");
    assert_image_fault("image_ops_fault_resize_bound",
                       "fault(f\"image.resize: a {w} x {h} image is past",
                       "image.resize: a 100000 x 100000 image is past "
                       "max_pixels 134217728");
    assert_image_fault("image_ops_fault_resize_tensor",
                       "fault(f\"image.{what}: a {w} x {h} image of {c} "
                       "channels is past",
                       "image.resize: a 1099511627776 x 1099511627776 image "
                       "of 4 channels is past the 268435456 samples a tensor "
                       "holds");
    assert_image_fault("image_ops_fault_data",
                       "fault(f\"image.{what}: a DATA image is not colour\")",
                       "image.to_linear: a DATA image is not colour");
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
    RUN_TEST(test_image_new_shapes);
    RUN_TEST(test_image_pixels_are_shared);
    RUN_TEST(test_image_any_crossings);
    RUN_TEST(test_image_new_faults_empty);
    RUN_TEST(test_image_to_tensor_golden);
    RUN_TEST(test_image_from_tensor_clamp);
    RUN_TEST(test_image_roundtrip_every_u8);
    RUN_TEST(test_image_from_pixels_share_copy);
    RUN_TEST(test_image_stack_batches);
    RUN_TEST(test_image_tensor_crossings);
    RUN_TEST(test_image_conv_faults);
    RUN_TEST(test_image_ops_geometry);
    RUN_TEST(test_image_ops_convert_formats);
    RUN_TEST(test_image_ops_transfer);
    RUN_TEST(test_image_ops_resize_golden);
    RUN_TEST(test_image_ops_keep_tags);
    RUN_TEST(test_image_ops_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
