/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_color.c
 * @brief The `color` stdlib module (gitea #1691): both backends answer the
 *        ABSOLUTE text below (tests/lang_cases/codegen/139_color.velo spells
 *        each case), and every fault lands at color's own site with its
 *        message.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every hex form and rgb() land on the same 8-bit channels; the render is
 * lowercase #rrggbb, #rrggbbaa only when not opaque; a struct literal's
 * alpha defaults to opaque; the builtin hex() is untouched outside the
 * module. */
void
test_color_canonical(void)
{
    assert_codegen_loaded_pure_out("color_canonical", "#1f6feb\n"
                                                      "#09aaff\n"
                                                      "#cccccc\n"
                                                      "#aabbccdd\n"
                                                      "#1f6feb14\n"
                                                      "#000000\n"
                                                      "#112233\n"
                                                      "#00ff8000\n"
                                                      "170 187 204 221\n"
                                                      "#010203 255\n"
                                                      "0xff\n");
}

/* A fault at color's own site, with its message. A case that faults at
 * construction prints "built" only if it got past it, so the expected
 * output before the fault leaves it out. */
static void
assert_color_fault(const char *name, const char *needle, const char *before,
                   const char *msg)
{
    const char *src = velo_lang_stdlib_source("color", 5);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<color>", needle, before, true, msg);
}

void
test_color_rgb_range_faults(void)
{
    assert_color_fault("color_rgb_range_faults", "fault(f\"color: {what}",
                       "#0000ff\n",
                       "color: green channel 256 is outside 0..255");
}

void
test_color_hex_length_faults(void)
{
    assert_color_fault("color_hex_length_faults",
                       "fault(f\"color: '{text}' is not", "#ffffff\n",
                       "color: '#ff' is not #rgb, #rgba, #rrggbb or "
                       "#rrggbbaa");
}

void
test_color_hex_hash_faults(void)
{
    assert_color_fault("color_hex_hash_faults",
                       "fault(f\"color: '{text}' is not", "#ffffff\n",
                       "color: 'abcd' is not #rgb, #rgba, #rrggbb or "
                       "#rrggbbaa");
}

void
test_color_hex_digit_faults(void)
{
    assert_color_fault("color_hex_digit_faults",
                       "fault(f\"color: '{text}' holds", "#ffffff\n",
                       "color: '#ffg' holds a character that is not a hex "
                       "digit");
}

/* A struct literal skips the constructor; the render checks it. */
void
test_color_render_checks_channels(void)
{
    assert_color_fault("color_render_checks_channels", "fault(f\"color: {what}",
                       "before\n", "color: alpha channel -1 is outside 0..255");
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
    RUN_TEST(test_color_canonical);
    RUN_TEST(test_color_rgb_range_faults);
    RUN_TEST(test_color_hex_length_faults);
    RUN_TEST(test_color_hex_hash_faults);
    RUN_TEST(test_color_hex_digit_faults);
    RUN_TEST(test_color_render_checks_channels);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
