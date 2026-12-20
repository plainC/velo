/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_text_out.c
 * @brief velo/text_out.h: the bytes and the return values of a message, before
 *        a process takes its streams (a host) and after (CRLF on Windows).
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/task_stdio.h"
#include "velo/text_out.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* What @p f holds, from its start; @p cap bytes at most. */
static size_t
contents(FILE *f, char *buf, size_t cap)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(f));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    return fread(buf, 1, cap, f);
}

static FILE *
binary_tmpfile(void)
{
    FILE *f = tmpfile(); /* "w+b" */
    TEST_ASSERT_NOT_NULL(f);
    return f;
}

/* Before velo_stdio_binary_streams, as for a host: the stdio calls. Runs
 * first, since nothing clears the flag. */
static void
test_a_host_gets_its_stdio_calls(void)
{
    FILE *f = binary_tmpfile();
    TEST_ASSERT_EQUAL_INT(4, velo_text_printf(f, "a%s\n", "b\n"));
    TEST_ASSERT_TRUE(velo_text_puts("c\n", f) >= 0);
    TEST_ASSERT_EQUAL_INT('\n', velo_text_putc('\n', f));
    char buf[32];
    size_t n = contents(f, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_size_t(7, n);
    TEST_ASSERT_EQUAL_MEMORY("ab\n\nc\n\n", buf, n);
    (void)fclose(f);
}

static void
test_an_owner_on_windows_gets_crlf(void)
{
    velo_stdio_binary_streams();
#if defined(_WIN32)
    const bool crlf = true;
#else
    const bool crlf = false;
#endif
    FILE *f = binary_tmpfile();
    /* printf answers the length it formatted, before the line ends. */
    TEST_ASSERT_EQUAL_INT(4, velo_text_printf(f, "a%s\n", "b\n"));
    TEST_ASSERT_TRUE(velo_text_puts("c\n", f) >= 0);
    TEST_ASSERT_EQUAL_INT('\n', velo_text_putc('\n', f));
    TEST_ASSERT_EQUAL_INT('x', velo_text_putc('x', f));
    char buf[32];
    size_t n = contents(f, buf, sizeof(buf));
    if (crlf) {
        TEST_ASSERT_EQUAL_size_t(12, n);
        TEST_ASSERT_EQUAL_MEMORY("ab\r\n\r\nc\r\n\r\nx", buf, n);
    } else {
        TEST_ASSERT_EQUAL_size_t(8, n);
        TEST_ASSERT_EQUAL_MEMORY("ab\n\nc\n\nx", buf, n);
    }
    (void)fclose(f);

    /* Past the stack room, formatted and translated on the heap. */
    static char line[700];
    memset(line, 'y', sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';
    for (size_t i = 99; i < sizeof(line) - 1; i += 100) {
        line[i] = '\n';
    }
    size_t lines = 6;
    f = binary_tmpfile();
    TEST_ASSERT_EQUAL_INT((int)strlen(line) + 1,
                          velo_text_printf(f, "%s\n", line));
    static char got[1024];
    n = contents(f, got, sizeof(got));
    TEST_ASSERT_EQUAL_size_t(strlen(line) + 1 + (crlf ? lines + 1 : 0), n);
    TEST_ASSERT_EQUAL_MEMORY(crlf ? "\r\n" : "y\n", got + n - 2, 2);
    (void)fclose(f);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_host_gets_its_stdio_calls);
    RUN_TEST(test_an_owner_on_windows_gets_crlf);
    return UNITY_END();
}
