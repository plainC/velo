/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_section_gc.c
 * @brief The helper GC's scanner and splitter (velo/lang/section_gc.h, gitea
 *        #1059): which names count as a reference, and which items of a span
 *        may be dropped.
 *
 * Each case lays out ROOT text, one marked SPAN and a TAIL, runs the GC and
 * asserts which helpers of the span survive. A name inside a comment, a
 * string literal or a char literal is no reference; a name that only shares
 * a prefix with a helper is none either.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/scratch_file.h"
#include "velo/lang/section_gc.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static char g_out[4096];

/* Run the GC over root + span + tail with the span marked; the kept text
 * lands in g_out. */
static void
gc_run(const char *root, const char *span, const char *tail)
{
    char text[4096];
    int n = snprintf(text, sizeof text, "%s%s%s", root, span, tail);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof text);
    velo_lang_gc_span_t s = {strlen(root), strlen(root) + strlen(span)};
    FILE *f = velo_lang_scratch_file();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(velo_lang_section_gc(f, text, (size_t)n, &s, 1));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    size_t got = fread(g_out, 1, sizeof g_out - 1, f);
    g_out[got] = '\0';
    fclose(f);
}

static bool
kept(const char *needle)
{
    return strstr(g_out, needle) != NULL;
}

static const char k_span[] = "static int\nhelper(void)\n{\n    return 1;\n}\n\n"
                             "static int helper2(void);\n"
                             "static int\nhelper2(void)\n{\n    return 2;\n}\n";

static void
test_a_called_helper_stays_and_an_uncalled_one_drops(void)
{
    gc_run("int f(void);\n", k_span, "int f(void) { return helper2(); }\n");
    TEST_ASSERT_TRUE(kept("helper2(void)\n{"));
    TEST_ASSERT_TRUE(kept("static int helper2(void);"));
    TEST_ASSERT_FALSE_MESSAGE(kept("helper(void)\n{"), g_out);
    TEST_ASSERT_TRUE(kept("int f(void) { return helper2(); }"));
}

static void
test_a_name_in_a_comment_is_no_reference(void)
{
    gc_run("/* helper helper2 */\n// helper2\n", k_span, "");
    TEST_ASSERT_FALSE_MESSAGE(kept("static int"), g_out);
    TEST_ASSERT_TRUE(kept("/* helper helper2 */"));
}

static void
test_a_name_in_a_string_literal_is_no_reference(void)
{
    gc_run("const char *s = \"helper \\\" helper2\";\n", k_span, "");
    TEST_ASSERT_FALSE_MESSAGE(kept("static int"), g_out);
}

static void
test_a_name_in_a_char_literal_is_no_reference(void)
{
    /* A `"` inside a char literal opens no string: the call after it is
     * still read, and the multi-character constant is not a name. */
    gc_run("int c = '\"'; int g(void) { return helper2(); }\n"
           "int d = 'helper';\n"
           "int e = '\\''; int h(void) { return helper2(); }\n",
           k_span, "");
    TEST_ASSERT_TRUE_MESSAGE(kept("helper2(void)\n{"), g_out);
    TEST_ASSERT_FALSE_MESSAGE(kept("helper(void)\n{"), g_out);
}

static void
test_a_prefix_sharing_name_is_no_reference(void)
{
    gc_run("int helper_x; int xhelper2; int helper22;\n", k_span, "");
    TEST_ASSERT_FALSE_MESSAGE(kept("static int"), g_out);
}

static void
test_a_kept_helper_keeps_what_it_calls_and_a_dropped_one_nothing(void)
{
    gc_run("int f(void) { return b(); }\n",
           "static int c(void) { return 3; }\n"
           "static int b(void) { return c(); }\n"
           "static int d(void) { return e(); }\n"
           "static int e(void) { return d(); }\n",
           "");
    TEST_ASSERT_TRUE(kept("static int b(void)"));
    TEST_ASSERT_TRUE(kept("static int c(void)"));
    TEST_ASSERT_FALSE_MESSAGE(kept("static int d(void)"), g_out);
    TEST_ASSERT_FALSE_MESSAGE(kept("static int e(void)"), g_out);
}

static void
test_what_is_not_a_static_function_is_never_dropped(void)
{
    gc_run("",
           "#define VELO_X 1\n"
           "typedef struct { int (*fp)(void); } t_t;\n"
           "int exported(void) { return 0; }\n"
           "static const int table[2] = {1, 2};\n"
           "static int gone(void) { return 0; }\n",
           "");
    TEST_ASSERT_TRUE(kept("#define VELO_X 1"));
    TEST_ASSERT_TRUE(kept("typedef struct { int (*fp)(void); } t_t;"));
    TEST_ASSERT_TRUE(kept("int exported(void)"));
    TEST_ASSERT_TRUE(kept("static const int table[2] = {1, 2};"));
    TEST_ASSERT_FALSE_MESSAGE(kept("gone"), g_out);
}

static void
test_a_static_variable_with_a_call_in_its_initializer_is_kept(void)
{
    /* Not a function: its first top-level `(` is the initializer's, so the
     * name before it (`f`, `sizeof`) is no key. */
    gc_run("int f(int);\nint use(void) { return g_x; }\n",
           "static int g_x = f(1);\n"
           "static const unsigned long g_k = sizeof(int);\n",
           "");
    TEST_ASSERT_TRUE_MESSAGE(kept("static int g_x = f(1);"), g_out);
    TEST_ASSERT_TRUE_MESSAGE(kept("g_k = sizeof(int);"), g_out);
}

static void
test_a_name_in_a_directive_is_a_reference(void)
{
    gc_run("#define CALL_IT helper()\n", k_span, "");
    TEST_ASSERT_TRUE(kept("helper(void)\n{"));
    TEST_ASSERT_FALSE_MESSAGE(kept("helper2(void)\n{"), g_out);
}

static void
test_an_unbalanced_span_is_kept_whole(void)
{
    gc_run("", "static int gone(void) { return 0; \n", "");
    TEST_ASSERT_TRUE(kept("static int gone(void) { return 0; "));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_called_helper_stays_and_an_uncalled_one_drops);
    RUN_TEST(test_a_name_in_a_comment_is_no_reference);
    RUN_TEST(test_a_name_in_a_string_literal_is_no_reference);
    RUN_TEST(test_a_name_in_a_char_literal_is_no_reference);
    RUN_TEST(test_a_prefix_sharing_name_is_no_reference);
    RUN_TEST(test_a_kept_helper_keeps_what_it_calls_and_a_dropped_one_nothing);
    RUN_TEST(test_what_is_not_a_static_function_is_never_dropped);
    RUN_TEST(test_a_static_variable_with_a_call_in_its_initializer_is_kept);
    RUN_TEST(test_a_name_in_a_directive_is_a_reference);
    RUN_TEST(test_an_unbalanced_span_is_kept_whole);
    return UNITY_END();
}
