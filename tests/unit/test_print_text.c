/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_print_text.c
 * @brief print's text: CRLF only once a process velo owns asked for it, and
 *        only on Windows.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/print_stream.h"
#include "velo/task_stdio.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Before velo_stdio_binary_streams, as for a host: the bytes themselves. Runs
 * before the next test, since nothing clears the flag. */
static void
test_a_host_gets_the_bytes(void)
{
    char scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *owned = NULL;
    size_t n = 0;
    const char *in = "a\nb\n";
    TEST_ASSERT_FALSE(velo_stdio_text_crlf());
    TEST_ASSERT_EQUAL_PTR(
        in, velo_lang_print_text(in, 4, scratch, sizeof(scratch), &owned, &n));
    TEST_ASSERT_NULL(owned);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_STRING("\n", velo_stdio_text_eol());
}

static void
test_an_owner_on_windows_gets_crlf(void)
{
    velo_stdio_binary_streams();
#if defined(_WIN32)
    bool crlf = true;
#else
    bool crlf = false;
#endif
    TEST_ASSERT_EQUAL(crlf, velo_stdio_text_crlf());
    TEST_ASSERT_EQUAL_STRING(crlf ? "\r\n" : "\n", velo_stdio_text_eol());

    char scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *owned = NULL;
    size_t n = 0;
    const char *text =
        velo_lang_print_text("a\nb\n", 4, scratch, sizeof(scratch), &owned, &n);
    TEST_ASSERT_NULL(owned); /* a short line fits the caller's room */
    if (crlf) {
        TEST_ASSERT_EQUAL_size_t(6, n);
        TEST_ASSERT_EQUAL_MEMORY("a\r\nb\r\n", text, 6);
    } else {
        TEST_ASSERT_EQUAL_size_t(4, n);
        TEST_ASSERT_EQUAL_MEMORY("a\nb\n", text, 4);
    }

    /* No newline, nothing to copy. */
    const char *plain = "abc";
    TEST_ASSERT_EQUAL_PTR(
        plain,
        velo_lang_print_text(plain, 3, scratch, sizeof(scratch), &owned, &n));
    TEST_ASSERT_NULL(owned);

    /* Longer than the room: a copy of its own. */
    static char big[600];
    memset(big, '\n', sizeof(big));
    text = velo_lang_print_text(big, sizeof(big), scratch, sizeof(scratch),
                                &owned, &n);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_EQUAL_size_t(crlf ? 2 * sizeof(big) : sizeof(big), n);
    TEST_ASSERT_TRUE(crlf ? owned != NULL : owned == NULL);
    if (crlf) {
        TEST_ASSERT_EQUAL_MEMORY("\r\n\r\n", text, 4);
        TEST_ASSERT_EQUAL_MEMORY("\r\n", text + n - 2, 2);
    }
    free(owned);

    /* Exactly the room: still no copy of its own. */
    static char edge[VELO_LANG_PRINT_TEXT_SCRATCH / 2];
    memset(edge, '\n', sizeof(edge));
    text = velo_lang_print_text(edge, sizeof(edge), scratch, sizeof(scratch),
                                &owned, &n);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NULL(owned);
    TEST_ASSERT_EQUAL_size_t(crlf ? sizeof(scratch) : sizeof(edge), n);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_host_gets_the_bytes);
    RUN_TEST(test_an_owner_on_windows_gets_crlf);
    return UNITY_END();
}
