/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_diag.c
 * @brief Unit tests for the domain.velo diagnostic tiers (diag.h).
 *
 * The front end reports at three severities — error / warning / note — and only
 * an error rejects a program on its own. These assert the substrate: a list
 * accumulates (unlike the sticky first-error slot), the promotion policy
 * decides what a warning or a note is *reported* as, and the renderer spells
 * the severity out.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/diag.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A list starts empty and unallocated: a clean program pays nothing. */
static void
test_list_starts_empty(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    TEST_ASSERT_NULL(diags.items);
    velo_lang_diag_list_destroy(&diags);
}

/* Unlike an error (sticky, first-one-wins), warnings and notes accumulate in
 * source order, so one compile reports all of them. */
static void
test_diags_accumulate_in_order(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_TRUE(velo_lang_diag_add(
            &diags,
            i % 2 == 0 ? VELO_LANG_SEVERITY_WARNING : VELO_LANG_SEVERITY_NOTE,
            VELO_ERROR_LANG_TYPE, (uint32_t)i + 1, 1, "issue %d", i));
    }
    TEST_ASSERT_EQUAL_size_t(20, diags.count);
    TEST_ASSERT_EQUAL_STRING("issue 0", diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING("issue 19", diags.items[19].msg);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING, diags.items[0].severity);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[1].severity);
    TEST_ASSERT_EQUAL_UINT32(20, diags.items[19].line);
    velo_lang_diag_list_destroy(&diags);
}

/* A NULL list is a valid sink: a producer handed none simply drops its
 * warnings, so no call site needs to test for one. */
static void
test_null_list_drops_diagnostics(void)
{
    TEST_ASSERT_TRUE(velo_lang_diag_add(NULL, VELO_LANG_SEVERITY_WARNING,
                                        VELO_ERROR_LANG_TYPE, 1, 1, "dropped"));
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_diag_report(NULL, NULL, "x", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_diag_promoted_error(NULL, NULL));
}

/* Without a policy nothing is promoted; each severity reports as itself. */
static void
test_no_policy_promotes_nothing(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_TYPE,
                       3, 5, "deprecated");
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_NOTE, VELO_ERROR_LANG_TYPE, 7,
                       1, "no docstring");

    TEST_ASSERT_EQUAL_size_t(0, velo_lang_diag_report(&diags, NULL, "a", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_diag_promoted_error(&diags, NULL));

    const velo_lang_diag_policy_t none = {0};
    TEST_ASSERT_EQUAL_size_t(0,
                             velo_lang_diag_report(&diags, &none, "a", NULL));
    velo_lang_diag_list_destroy(&diags);
}

/* --warnings-as-errors promotes the warning and leaves the note alone; the
 * promoted code is what the caller fails the compile with. */
static void
test_warnings_as_errors(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_NOTE, VELO_ERROR_LANG_TYPE, 7,
                       1, "no docstring");
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_NAME,
                       3, 5, "deprecated");

    const velo_lang_diag_policy_t policy = {.warnings_as_errors = true};
    TEST_ASSERT_EQUAL_size_t(1,
                             velo_lang_diag_report(&diags, &policy, "a", NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_SEVERITY_NOTE,
        velo_lang_diag_severity(&diags.items[0], &policy)); /* untouched */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                          velo_lang_diag_severity(&diags.items[1], &policy));
    /* The failure code is the promoted diagnostic's own, not a generic one. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_diag_promoted_error(&diags, &policy));
    velo_lang_diag_list_destroy(&diags);
}

/* --notes-as-errors is independent: it promotes notes and not warnings. */
static void
test_notes_as_errors(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_NAME,
                       3, 5, "deprecated");
    velo_lang_diag_add(&diags, VELO_LANG_SEVERITY_NOTE, VELO_ERROR_LANG_TYPE, 7,
                       1, "no docstring");

    const velo_lang_diag_policy_t policy = {.notes_as_errors = true};
    TEST_ASSERT_EQUAL_size_t(1,
                             velo_lang_diag_report(&diags, &policy, "a", NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING,
                          velo_lang_diag_severity(&diags.items[0], &policy));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                          velo_lang_diag_severity(&diags.items[1], &policy));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_diag_promoted_error(&diags, &policy));

    const velo_lang_diag_policy_t both = {.warnings_as_errors = true,
                                          .notes_as_errors = true};
    TEST_ASSERT_EQUAL_size_t(2,
                             velo_lang_diag_report(&diags, &both, "a", NULL));
    velo_lang_diag_list_destroy(&diags);
}

static void
test_severity_names(void)
{
    TEST_ASSERT_EQUAL_STRING("error",
                             velo_lang_severity_name(VELO_LANG_SEVERITY_ERROR));
    TEST_ASSERT_EQUAL_STRING(
        "warning", velo_lang_severity_name(VELO_LANG_SEVERITY_WARNING));
    TEST_ASSERT_EQUAL_STRING("note",
                             velo_lang_severity_name(VELO_LANG_SEVERITY_NOTE));
}

/* The renderer names the severity, and drops the position when there is none
 * (a whole-file complaint). Rendered through a real temp file rather than
 * fmemopen, which MSVC's C runtime does not have. */
static void
test_render_shapes(void)
{
    const char *path = "test_lang_diag_render.txt";
    FILE *f = fopen(path, "w+");
    TEST_ASSERT_NOT_NULL(f);
    velo_lang_diag_print(f, "app.velo", VELO_LANG_SEVERITY_WARNING, 12, 5,
                         "task 'old' is deprecated");
    velo_lang_diag_print(f, "app.velo", VELO_LANG_SEVERITY_ERROR, 0, 0,
                         "cannot read file");
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char buf[256] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    remove(path);
    TEST_ASSERT_EQUAL_STRING(
        "velo: app.velo:12:5: warning: task 'old' is deprecated\n"
        "velo: app.velo: error: cannot read file\n",
        buf);
}

static void
fmt_into(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    velo_lang_diag_vformat(buf, cap, fmt, ap);
    va_end(ap);
}

/* A message that fits is untouched; one that does not is cut at a word
 * boundary and ends in `...`, never mid-word; a single over-long word is cut
 * where it must be. */
static void
test_vformat_cuts_at_a_word(void)
{
    char buf[16];
    fmt_into(buf, sizeof buf, "%s %d", "fits", 7);
    TEST_ASSERT_EQUAL_STRING("fits 7", buf);
    fmt_into(buf, sizeof buf, "%s", "a guard can fail here");
    TEST_ASSERT_EQUAL_STRING("a guard can...", buf);
    fmt_into(buf, sizeof buf, "%s", "abcdefghijklmnopqrstuvwxyz");
    TEST_ASSERT_EQUAL_STRING("abcdefghijkl...", buf);
    fmt_into(buf, sizeof buf, "%s", "exactly 15 char");
    TEST_ASSERT_EQUAL_STRING("exactly 15 char", buf);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_list_starts_empty);
    RUN_TEST(test_diags_accumulate_in_order);
    RUN_TEST(test_null_list_drops_diagnostics);
    RUN_TEST(test_no_policy_promotes_nothing);
    RUN_TEST(test_warnings_as_errors);
    RUN_TEST(test_notes_as_errors);
    RUN_TEST(test_severity_names);
    RUN_TEST(test_render_shapes);
    RUN_TEST(test_vformat_cuts_at_a_word);
    return UNITY_END();
}
