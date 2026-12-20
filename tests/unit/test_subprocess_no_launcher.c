/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_subprocess_no_launcher.c
 * @brief A host that started no launcher is refused, by name, and gets none
 *        forked behind it. Its own binary: nothing here may have booted one.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/ipc.h"
#include "velo/launcher.h"
#include "velo/subprocess.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static int64_t
start_a_command(void)
{
    int64_t id = velo_subprocess_new();
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "cmd"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "/c"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "exit 0"));
#else
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "true"));
#endif
    int64_t rc = velo_subprocess_start(id, 0);
    velo_subprocess_free(id);
    return rc;
}

#if defined(_WIN32)

/* No fork, so no launcher to start: CreateProcess runs in the caller. */
static void
test_windows_needs_no_launcher(void)
{
    TEST_ASSERT_EQUAL_INT64(0, start_a_command());
}

#else

static void
test_a_first_spawn_is_refused_by_name(void)
{
    int64_t rc = start_a_command();
    TEST_ASSERT_EQUAL_INT64(ECHILD, rc);
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_SUBPROCESS_NO_LAUNCHER,
                            velo_subprocess_code(rc));
    /* Still none: a retry is the same refusal, not a late fork. */
    TEST_ASSERT_EQUAL_INT64(ECHILD, start_a_command());
}

static void
test_a_booted_launcher_serves_the_same_host(void)
{
    velo_launcher_request();
    TEST_ASSERT_TRUE(velo_launcher_boot());
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "true"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_start(id, 0));
    int reply = velo_subprocess_take(id, VELO_LAUNCHER_SLOT_REPLY);
    velo_subprocess_free(id);
    TEST_ASSERT_TRUE(reply >= 0);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(reply, 60000));
    char line[32] = {0};
    uint32_t n = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(reply, line, sizeof(line) - 1, &n));
    velo_ipc_close(reply);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_INT(0, atoi(line));
    velo_launcher_stop();
}

static void
test_a_slot_with_no_descriptor_is_refused_by_name(void)
{
    char *text = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&text, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_stdio_stream_t *s = velo_stdio_stream_of_file(mem);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_TRUE(velo_stdio_set(VELO_STDIO_OUT, s));
    velo_stdio_stream_release(s);
    velo_launcher_request();
    TEST_ASSERT_TRUE(velo_launcher_boot());
    int64_t rc = start_a_command();
    TEST_ASSERT_TRUE(velo_stdio_set(VELO_STDIO_OUT, NULL));
    velo_launcher_stop();
    fclose(mem);
    free(text);
    TEST_ASSERT_EQUAL_INT64(EBADF, rc);
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_SUBPROCESS_NO_STREAM,
                            velo_subprocess_code(rc));
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if defined(_WIN32)
    RUN_TEST(test_windows_needs_no_launcher);
#else
    RUN_TEST(test_a_first_spawn_is_refused_by_name);
    RUN_TEST(test_a_booted_launcher_serves_the_same_host);
    RUN_TEST(test_a_slot_with_no_descriptor_is_refused_by_name);
#endif
    return UNITY_END();
}
