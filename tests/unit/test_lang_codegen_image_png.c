/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_image_png.c
 * @brief The `image` module's PNG decode and encode (gitea #1653,
 *        docs/image-design.md IM2) and the AI bundle's read side (gitea
 *        #67, docs/ai-container-design.md AIC1) on both backends
 *        (tests/lang_cases/codegen/187_image_png.velo,
 *        190_image_bundle.velo; bundle fixtures by
 *        tools/make_bundle_fixtures.py).
 *
 * The cases read the checked-in fixtures under tests/fixtures/png/
 * (tools/make_png_fixtures.py: Pillow's files and hand-built bad ones),
 * passed as the first argument. Both backends decode and encode through one
 * C core, so every stdout here is ABSOLUTE: the pixel goldens are numpy's
 * over Pillow's decode, printed by the fixture script; the file lengths and
 * CRC-32s pin our own encoder's bytes. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The walker's err_corrupt message (image.velo `_png_error`). */
#define CORRUPT                                                                \
    "corrupt PNG data: a bad CRC, bad compressed data or a bad chunk order"

static char *const k_fixture_dir[] = {(char *)VELO_PNG_FIXTURE_DIR};

/* Every good fixture as it is stored: gray at 1, 2, 4, 8 and 16 bits, gray
 * with alpha and with tRNS, RGB, RGBA (8 and 16 bits), a palette with and
 * without tRNS, Adam7 (a 1024 x 1024 one past stb's first guess of its
 * stream: the budget's Adam7 term), the colour space of gAMA 1.0 and of
 * sRGB. */
void
test_png_decode_fixtures(void)
{
    assert_codegen_loaded_args_out(
        "png_decode_fixtures", k_fixture_dir, 1,
        "rgba 7 5 4 19059 127 85 138 122 / 2 191 59 110 0 0\n"
        "rgb 7 5 3 14528 127 85 138 / 2 191 59 0 0\n"
        "gray8 7 5 1 4729 127 / 2 0 0\n"
        "gray_alpha 7 5 2 9305 127 85 / 2 191 0 0\n"
        "gray1 7 5 1 4845 0 / 0 0 0\n"
        "gray2 7 5 1 4930 85 / 0 0 0\n"
        "gray4 7 5 1 4743 119 / 0 0 0\n"
        "palette 7 5 3 14390 151 83 168 / 60 181 80 0 0\n"
        "palette_trns 7 5 4 23060 151 83 168 255 / 60 181 80 255 0 0\n"
        "gray_trns 7 5 2 13399 127 0 / 2 255 0 0\n"
        "rgb_interlaced 7 5 3 14528 127 85 138 / 2 191 59 0 0\n"
        "gray16 6 4 1 797070 51404 / 37888 0 0 16-bit\n"
        "rgba16 2 3 4 885018 55291 43372 24577 47444 / 45884 52730 36722 "
        "18119 0 0 16-bit\n"
        "a1111 7 5 3 14528 127 85 138 / 2 191 59 0 1\n"
        "comfyui 7 5 3 14528 127 85 138 / 2 191 59 0 3\n"
        "linear 7 5 3 14528 127 85 138 / 2 191 59 1 0\n"
        "srgb 7 5 3 14528 127 85 138 / 2 191 59 0 0\n"
        "rgb_interlaced_1024 1024 1024 3 401080320 0 85 170 / 248 77 162 0 "
        "0\n");
}

/* AUTOMATIC1111's and ComfyUI's text chunks (tEXt Latin-1, zTXt, iTXt
 * UTF-8), empty compressed values, and `png_info` of each kind of file. */
void
test_png_metadata_and_info(void)
{
    assert_codegen_loaded_args_out(
        "png_metadata_and_info", k_fixture_dir, 1,
        "a cat, Steps: 20, Sampler: Euler a, CFG scale: 7, Seed: 1653, "
        "Size: 7x5, caf\xc3\xa9\n"
        "[\"Comment\", \"prompt\", \"workflow\"]\n"
        "{\"3\": {\"class_type\": \"KSampler\"}}\n"
        "2501 {\"nodes\": [{\"id\": 0}, {\"\n"
        "\xc3\xbcn\xc3\xaf"
        "c\xc3\xb6"
        "d\xc3\xa9 \xe2\x9c\x93\n"
        "[\"k\", \"k2\"] 0 0\n"
        "rgba 7 5 8 4 0 False 0\n"
        "gray1 7 5 1 1 0 False 0\n"
        "gray4 7 5 4 1 0 False 0\n"
        "palette 7 5 4 3 0 False 0\n"
        "palette_trns 7 5 4 4 0 False 0\n"
        "rgb_interlaced 7 5 8 3 0 True 0\n"
        "gray16 6 4 16 1 0 False 0\n"
        "rgba16 2 3 16 4 0 False 0\n"
        "linear 7 5 8 3 1 False 0\n"
        "srgb 7 5 8 3 0 False 0\n"
        "comfyui 7 5 8 3 0 False 3\n");
}

/* Eight format x channel pairs back equal, each file's length and CRC-32
 * (golden bytes), metadata sorted, the colour space, levels 0 and 9. */
void
test_png_roundtrip_golden(void)
{
    assert_codegen_loaded_pure_out(
        "png_roundtrip_golden",
        "u8 1 107 1051744379 True True\n"
        "u16 1 93 1411429656 True True\n"
        "u8 2 121 3186138881 True True\n"
        "u16 2 97 1859301189 True True\n"
        "u8 3 128 4005457332 True True\n"
        "u16 3 105 3838518746 True True\n"
        "u8 4 140 3084317127 True True\n"
        "u16 4 110 699389341 True True\n"
        "207 3071629551 [\"Author\", \"parameters\", \"zeta\"] velo "
        "\xc3\xa9 \xe2\x9c\x93 3000 1\n"
        "data reads back as 0\n"
        "12433 3727478077 407 1136820315\n"
        "True True\n");
}

/* `decode_png8`: 16 bits narrowed, every channel model converted (BT.601
 * luma, alpha added or dropped), each first and last pixel equal to the
 * fixture script's numpy. */
void
test_png_decode8_channels(void)
{
    assert_codegen_loaded_args_out("png_decode8_channels", k_fixture_dir, 1,
                                   "rgba16 1 174 / 190\n"
                                   "rgba16 2 174 185 / 190 71\n"
                                   "rgba16 3 215 169 96 / 179 205 143\n"
                                   "rgba16 4 215 169 96 185 / 179 205 143 71\n"
                                   "gray16 1 200 / 147\n"
                                   "gray16 2 200 255 / 147 255\n"
                                   "gray16 3 200 200 200 / 147 147 147\n"
                                   "gray16 4 200 200 200 255 / 147 147 147 "
                                   "255\n"
                                   "rgb 1 104 / 119\n"
                                   "rgb 2 104 255 / 119 255\n"
                                   "rgb 3 127 85 138 / 2 191 59\n"
                                   "rgb 4 127 85 138 255 / 2 191 59 255\n"
                                   "rgba 1 104 / 119\n"
                                   "rgba 2 104 122 / 119 110\n"
                                   "rgba 3 127 85 138 / 2 191 59\n"
                                   "rgba 4 127 85 138 122 / 2 191 59 110\n"
                                   "gray8 1 127 / 2\n"
                                   "gray8 2 127 255 / 2 255\n"
                                   "gray8 3 127 127 127 / 2 2 2\n"
                                   "gray8 4 127 127 127 255 / 2 2 2 255\n"
                                   "gray_alpha 1 127 / 2\n"
                                   "gray_alpha 2 127 85 / 2 191\n"
                                   "gray_alpha 3 127 127 127 / 2 2 2\n"
                                   "gray_alpha 4 127 127 127 85 / 2 2 2 191\n"
                                   "as stored 3\n");
}

/* Every err_* code from its own input (a header past a tensor's samples
 * whatever max_pixels allows), a missing file's IoError, and the encoder's
 * refusals (a NUL that would split one text entry into two). */
void
test_png_errors(void)
{
    assert_codegen_loaded_args_out(
        "png_errors", k_fixture_dir, 1,
        "not_png 1 0 not a PNG, or a PNG feature this decoder does not "
        "support\n"
        "unknown_critical 1 33 not a PNG, or a PNG feature this decoder does "
        "not support\n"
        "bad_crc 2 68 corrupt PNG data: a bad CRC, bad compressed data or a "
        "bad chunk order\n"
        "bad_idat 2 -1 corrupt PNG data: a bad CRC, bad compressed data or a "
        "bad chunk order\n"
        "no_iend 3 68 the PNG data ends inside the image\n"
        "truncated 3 33 the PNG data ends inside the image\n"
        "axis_huge 4 8 an image axis past 16777216 pixels, or PNG data past 2 "
        "GiB\n"
        "huge_ihdr 4 -1 a 65535 x 65535 image is 4294836225 pixels, past "
        "max_pixels 134217728\n"
        "tensor_cap 4 -1 a 11585 x 11585 image of 4 channels is past the "
        "268435456 samples a tensor holds\n"
        "idat_bomb 6 -1 the decode's memory budget ran out: the compressed "
        "data inflates past what the header implies\n"
        "text_flood 7 4531 a text chunk past its bounds, a bad keyword, or "
        "text that is not UTF-8\n"
        "text_total 7 8481 a text chunk past its bounds, a bad keyword, or "
        "text that is not UTF-8\n"
        "bad_keyword 7 33 a text chunk past its bounds, a bad keyword, or "
        "text that is not UTF-8\n"
        "ztxt_bomb 7 33 a text chunk past its bounds, a bad keyword, or text "
        "that is not UTF-8\n"
        "missing IoError 1403\n"
        "rgb 4 -1 a 7 x 5 image is 35 pixels, past max_pixels 34\n"
        "rgb decoded\n"
        "rgb decoded\n"
        "rgb 5 -1 file larger than 100 bytes\n"
        "float 1 -1 a float image has no PNG form: convert it to 8 or 16 "
        "bits first\n"
        "key 7 -1 a text chunk past its bounds, a bad keyword, or text that "
        "is not UTF-8\n"
        "long key 7 -1 a text chunk past its bounds, a bad keyword, or text "
        "that is not UTF-8\n"
        "nul 7 -1 a text entry's key or value holds a NUL\n"
        "nul inject 7 -1 a text entry's key or value holds a NUL\n"
        "latin-1 key encoded 104\n"
        "wide key 7 -1 a text chunk past its bounds, a bad keyword, or text "
        "that is not UTF-8\n");
}

/* `save_png` then `load_png` of a relative path; a directory refuses. */
void
test_png_save_load(void)
{
    (void)remove("velo_png_save_load.png");
    assert_codegen_loaded_pure_out("png_save_load", "2 1 velo 30002 65533\n"
                                                    "a directory: IoError "
                                                    "1407\n");
    (void)remove("velo_png_save_load.png");
}

/* A level outside 0..9 faults at image's own site. */
void
test_png_fault_level(void)
{
    const char *src = velo_lang_stdlib_source("image", 5);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(
        "png_fault_level", src, "<image>",
        "fault(f\"image.encode_png: level {level}: it is 0 to 9\")", "", true,
        "image.encode_png: level 10: it is 0 to 9");
}

/* A bundle of three layers whole, by `bundle_info` and one layer at a time;
 * a layer before IDAT; a layer of an unknown format skipped and listed; a
 * caBX store kept as provenance; a plain PNG as a bundle of no layers. The
 * main image's text is the bundle's, its own meta empty (DEC-AIC-5 (a)); a
 * layer's space is its header's (DATA, which a PNG cannot say). */
void
test_bundle_read(void)
{
    assert_codegen_loaded_args_out(
        "bundle_read", k_fixture_dir, 1,
        "bundle3 7x5 3 0 12303 168 0 [\"velo:prompt\", \"velo:seed\"] 0\n"
        "  depth 7x5 1 2 1197463 27980 0 16-bit []\n"
        "  mask 7x5 1 2 4335 255 0 []\n"
        "  pose 4x3 3 0 4886 52 1 [\"preprocessor\"]\n"
        "bundle_before 7x5 3 0 12303 168 0 [\"velo:prompt\", \"velo:seed\"] "
        "0\n"
        "  mask 7x5 1 2 4335 255 0 []\n"
        "bundle_unknown 7x5 3 0 12303 168 0 [\"velo:prompt\", \"velo:seed\"] "
        "0\n"
        "  mask 7x5 1 2 4335 255 0 []\n"
        "bundle_cabx 7x5 3 0 12303 168 0 [\"velo:prompt\", \"velo:seed\"] "
        "13\n"
        "  mask 7x5 1 2 4335 255 0 []\n"
        "rgb 7x5 3 0 14528 127 0 [] 0\n"
        "a red cube 67\n"
        "13 633270612d73746f72652d3637\n"
        "7 5 2\n"
        "  pose 4 3 8 3 0 1\n"
        "  depth 7 5 16 1 2 1\n"
        "  mask 7 5 8 1 2 1\n"
        "  mask 7 5 8 1 2 1\n"
        "  flow 0 0 0 1 2 2\n"
        "depth 7x5 1 2 1197463 27980 0 16-bit\n"
        "main 7x5 3 0 12303 168 2\n");
}

/* Every bound of the bundle read (docs/ai-container-design.md section 5):
 * the header checks at the veLY chunk's offset, depth 1, one store, the
 * layer and total pixel bounds, a nested error's offset moved into the
 * outer file (241 + 8), the nested IDAT bomb under stb's budget, and the
 * text count and bytes shared across the bundle (each file alone is within
 * its own; a value a repeated key replaces still spends the budget). */
void
test_bundle_errors(void)
{
    assert_codegen_loaded_args_out(
        "bundle_errors", k_fixture_dir, 1,
        "bundle_dup 2 -1 two layers named 'mask'\n"
        "bundle_nested 2 242 layer 'outer' holds a layer or a manifest store "
        "of its own\n"
        "bundle_nested_cabx 2 242 layer 'outer' holds a layer or a manifest "
        "store of its own\n"
        "bundle_two_cabx 2 -1 a PNG with more than one caBX manifest store\n"
        "bundle_bad_version 2 224 " CORRUPT "\n"
        "bundle_bad_flags 2 224 " CORRUPT "\n"
        "bundle_bad_space 2 224 " CORRUPT "\n"
        "bundle_bad_name 2 224 " CORRUPT "\n"
        "bundle_no_nul 2 224 " CORRUPT "\n"
        "bundle_flood 4 -1 a bundle of 65 layers, past max_layers 64\n"
        "bundle_truncated 3 249 layer 'mask': the PNG data ends inside the "
        "image\n"
        "bundle_bomb 6 -1 layer 'mask': the decode's memory budget ran out: "
        "the compressed data inflates past what the header implies\n"
        "bundle_text_total 7 7666 layer 'mask': a text chunk past its bounds, "
        "a bad keyword, or text that is not UTF-8\n"
        "bundle_text_dup 7 7674 layer 'mask': a text chunk past its bounds, "
        "a bad keyword, or text that is not UTF-8\n"
        "bundle_text_flood 7 -1 a bundle of 302 text chunks, past 256\n"
        "bundle_flood decoded 65\n"
        "bundle_flood decoded 65\n"
        "bundle3 decoded 3\n"
        "bundle3 4 -1 a bundle of 117 pixels, past max_total_pixels 116\n"
        "bundle3 decoded 3\n"
        "bundle3 nothing 8 -1 the bundle holds no layer named 'nothing'\n"
        "bundle_unknown flow 1 -1 layer 'flow' is of format 2, which this "
        "velo does not read\n"
        "bundle_flood m3 4 -1 a bundle of 65 layers, past max_layers 64\n"
        "bundle_truncated mask 3 249 layer 'mask': the PNG data ends inside "
        "the image\n");
}

/* `encode_bundle`: 24 layers (U8 and U16 x four channel models x three
 * colour spaces) decoded back equal, golden length and CRC-32, the store
 * never written, a fixed point after one encode; a float layer, a key that
 * differs between the bundle and its main image, a bad layer name and text
 * past the reader's one budget per bundle refused; `save_bundle` /
 * `load_bundle` of a relative path. */
void
test_bundle_write(void)
{
    (void)remove("velo_bundle_save.png");
    assert_codegen_loaded_pure_out(
        "bundle_write",
        "3089 1513109628\n"
        "u8 5x3 3 0 571189492 [] [\"velo:prompt\", \"velo:seed\"] 0 24\n"
        "layers equal: 24\n"
        "u8 5x3 3 0 571189492 [\"velo:prompt\", \"velo:seed\"]\n"
        "fixed point: True\n"
        "float 1 -1 layer 'depth': a float image has no PNG form: convert it "
        "to 8 or 16 bits first\n"
        "conflict 7 -1 the text key 'velo:seed' differs between the bundle "
        "and its main image\n"
        "name 7 -1 the layer name ' lead' is not a PNG keyword (1 to 79 "
        "Latin-1 characters, no leading, trailing or double space)\n"
        "text 7 -1 a bundle of 270 text entries and 287 bytes, past the 256 "
        "and 8388608 its reader allows\n"
        "saved 24 u16 3x2 4 2 499838804 []\n");
    (void)remove("velo_bundle_save.png");
}

/* The `velo:` keys (DEC-AIC-3 (b)) and AUTOMATIC1111's `parameters` text
 * both ways, read as A1111's own reader reads it: the IM2 fixture (no prompt
 * line, so no `velo:prompt`), the three-line form with a negative prompt and
 * a quoted value, the fields line only with three items or more, CRLF, a
 * stray, unclosed or unescaped quote, JSON escapes with a surrogate pair, a
 * later field replacing an earlier, an empty one dropped, a one-character
 * field name refused, a field name A1111 cannot read dropped on write; a
 * 1 MiB quoted value parsed in one pass (it took 21 s natively when the
 * items were built a character at a time). */
void
test_bundle_a1111(void)
{
    assert_codegen_loaded_args_out(
        "bundle_a1111", k_fixture_dir, 1,
        "  velo:a1111:Size = 7x5\n"
        "  velo:cfg_scale = 7\n"
        "  velo:sampler = Euler a\n"
        "  velo:seed = 1653\n"
        "  velo:steps = 20\n"
        "  velo:a1111:Lora hashes = cube: 3ff, light: \"x\"\n"
        "  velo:a1111:Size = 512x512\n"
        "  velo:a1111:Version = v1.10\n"
        "  velo:cfg_scale = 6.5\n"
        "  velo:model = sdxl_base\n"
        "  velo:model_hash = 0123456789\n"
        "  velo:negative_prompt = blurry, lowres\n"
        "  velo:prompt = a red cube, studio light\n"
        "second line\n"
        "  velo:sampler = DPM++ 2M\n"
        "  velo:scheduler = Karras\n"
        "  velo:seed = 67\n"
        "  velo:steps = 30\n"
        "a red cube, studio light\n"
        "second line\n"
        "Negative prompt: blurry, lowres\n"
        "Steps: 30, Sampler: DPM++ 2M, Schedule type: Karras, CFG scale: 6.5, "
        "Seed: 67, Model hash: 0123456789, Model: sdxl_base, Lora hashes: "
        "\"cube: 3ff, light: \\\"x\\\"\", Size: 512x512, Version: v1.10\n"
        "same keys: True\n"
        "a cat\n"
        "Steps: 20, Sampler: Euler, Seed: 1, Model hash: ababababab, Ctl: "
        "\"a\\bb\\fc\", Lead: \" \\\"abc\\\"\", Note: \"5\\\" tall\\ttab "
        "\xc3\xa9"
        "\"\n"
        "  velo:a1111:Ctl = a\x08"
        "b\x0c"
        "c\n"
        "  velo:a1111:Lead =  \"abc\"\n"
        "  velo:a1111:Note = 5\" tall\ttab \xc3\xa9"
        "\n"
        "  velo:model_hash = ababababab\n"
        "  velo:prompt = a cat\n"
        "  velo:sampler = Euler\n"
        "  velo:seed = 1\n"
        "  velo:steps = 20\n"
        "True True\n"
        "<<p\\nSteps: 20, Seed: 7, Sampler: x\\n>>\n"
        "  velo:prompt = p\n"
        "  velo:sampler = x\n"
        "  velo:seed = 7\n"
        "  velo:steps = 20\n"
        "<<Steps: 5>>\n"
        "  velo:prompt = Steps: 5\n"
        "<<text about Steps: 5 and more>>\n"
        "  velo:prompt = text about Steps: 5 and more\n"
        "<<a\\r\\nNegative prompt:x\\r\\nSteps: 1, Seed: 2, Sampler: s>>\n"
        "  velo:negative_prompt = x\n"
        "  velo:prompt = a\n"
        "  velo:sampler = s\n"
        "  velo:seed = 2\n"
        "  velo:steps = 1\n"
        "<<>>\n"
        "<<  \\n >>\n"
        "<<Note: 5\" tall, Seed: 7, Sampler: x>>\n"
        "  velo:a1111:Note = 5\" tall\n"
        "  velo:sampler = x\n"
        "  velo:seed = 7\n"
        "<<Lora: \"abc, Seed: 5, Sampler: y, Steps: 3>>\n"
        "  velo:a1111:Lora = \"abc\n"
        "  velo:sampler = y\n"
        "  velo:seed = 5\n"
        "  velo:steps = 3\n"
        "<<Esc: \"a\\tb\\u00e9\\ud83d\\ude00, c\", Seed:7, Steps: 1>>\n"
        "  velo:a1111:Esc = a\tb\xc3\xa9"
        "\xf0\x9f\x98\x80"
        ", c\n"
        "  velo:seed = 7\n"
        "  velo:steps = 1\n"
        "<<Bad: \"\\ud800\", Seed: 1, Steps: 2>>\n"
        "  velo:a1111:Bad = \"\\ud800\"\n"
        "  velo:seed = 1\n"
        "  velo:steps = 2\n"
        "<<Seed: 1, Seed: 2, Steps: 3, >>\n"
        "  velo:seed = 2\n"
        "  velo:steps = 3\n"
        "<<Negative prompt: only\\nSteps: 1, Seed: 2, Sampler: s>>\n"
        "  velo:negative_prompt = only\n"
        "  velo:sampler = s\n"
        "  velo:seed = 2\n"
        "  velo:steps = 1\n"
        "<<Note: \"a\" \"b\", Seed: 1, Steps: 2>>\n"
        "  velo:a1111:Note = \"a\" \"b\"\n"
        "  velo:seed = 1\n"
        "  velo:steps = 2\n"
        "<<Note: \"a\" b, Seed: 1, Steps: 2>>\n"
        "  velo:a1111:Note = \"a\" b\n"
        "  velo:seed = 1\n"
        "  velo:steps = 2\n"
        "<<Note: \"a\tb\", Seed: 1, Steps: 2>>\n"
        "  velo:a1111:Note = \"a\tb\"\n"
        "  velo:seed = 1\n"
        "  velo:steps = 2\n"
        "<<\xc3\xa9"
        ": x, Seed: 1, Steps: 2>>\n"
        "  velo:prompt = \xc3\xa9"
        ": x, Seed: 1, Steps: 2\n"
        "<<Empty: , Seed: 1, Steps: 2>>\n"
        "  velo:seed = 1\n"
        "  velo:steps = 2\n"
        "1048576 1\n"
        "velo:prompt velo:negative_prompt velo:model velo:model_hash velo:seed "
        "velo:steps velo:cfg_scale velo:sampler velo:scheduler velo:denoise "
        "velo:generator\n");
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
    RUN_TEST(test_png_decode_fixtures);
    RUN_TEST(test_png_metadata_and_info);
    RUN_TEST(test_png_roundtrip_golden);
    RUN_TEST(test_png_decode8_channels);
    RUN_TEST(test_png_errors);
    RUN_TEST(test_png_save_load);
    RUN_TEST(test_png_fault_level);
    RUN_TEST(test_bundle_read);
    RUN_TEST(test_bundle_errors);
    RUN_TEST(test_bundle_write);
    RUN_TEST(test_bundle_a1111);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
