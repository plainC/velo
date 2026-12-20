/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_module_stage_echo.c
 * @brief A stage over the checked-in `echo` module, so that it also runs on
 *        Windows, on a CRT pipe: test_module_stage needs a native emitter.
 */

#include <string.h>

#include "velo/apps/module_stage.h"
#include "velo/module.h"

#include "test_helpers.h"
#include "unity.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#define STAGE_PIPE(p) _pipe((p), 4096, _O_BINARY)
#define STAGE_READ(fd, b, n) _read((fd), (b), (unsigned)(n))
#include <windows.h>
#define STAGE_CLOSE(fd) _close(fd)

#include "velo/ipc.h"
#else
#include <unistd.h>
#define STAGE_PIPE(p) pipe(p)
#define STAGE_READ(fd, b, n) read((fd), (b), (n))
#define STAGE_CLOSE(fd) close(fd)
#endif

extern const velo_module_manifest_t velo_module_echo;

void
setUp(void)
{
    velo_module_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_echo));
}

void
tearDown(void)
{
    velo_module_reset();
}

static void
test_a_stage_writes_its_pipe(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, STAGE_PIPE(p));
    int io[3] = {-1, p[1], -1};
    velo_apps_stage_t *stage =
        velo_apps_stage_start("echo", "main", "over a pipe", io, stderr);
    TEST_ASSERT_NOT_NULL(stage);
    STAGE_CLOSE(p[1]);
    char buf[64];
    size_t len = 0;
    for (;;) {
        int n = (int)STAGE_READ(p[0], buf + len, sizeof(buf) - 1 - len);
        if (n <= 0) {
            break;
        }
        len += (size_t)n;
    }
    buf[len] = '\0';
    STAGE_CLOSE(p[0]);
    TEST_ASSERT_EQUAL_INT(0, velo_apps_stage_join(stage));
    TEST_ASSERT_NOT_NULL(strstr(buf, "over a pipe"));
}

#if defined(_WIN32)
/* What a language task holds there: no CRT stream can sit on it. */
static void
test_a_stage_writes_a_task_pipe(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int io[3] = {-1, p[1], -1};
    velo_apps_stage_t *stage =
        velo_apps_stage_start("echo", "main", "over a socket", io, stderr);
    TEST_ASSERT_NOT_NULL(stage);
    velo_ipc_fd_close(p[1]);
    char buf[64];
    size_t len = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[0], 60000));
        long n = velo_ipc_pipe_read(p[0], buf + len, sizeof(buf) - 1 - len);
        if (n <= 0) {
            break;
        }
        len += (size_t)n;
    }
    buf[len] = '\0';
    velo_ipc_fd_close(p[0]);
    TEST_ASSERT_EQUAL_INT(0, velo_apps_stage_join(stage));
    TEST_ASSERT_EQUAL_STRING("over a socket\n", buf);
}

/* A refusal is a stage's diagnostic, which no `FILE *` can carry to a pipe end:
 * it waits in a temporary file for the stage's end. */
static void
test_a_stages_diagnostic_reaches_a_task_pipe(void)
{
    int err[2];
    int reply[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(err));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(reply));
    velo_apps_stage_spec_t spec = {
        .module = "no_such_module",
        .task = "main",
        .text = NULL,
        .args = NULL,
        .stdio = {-1, -1, err[1]},
        .num_schedulers = 1,
    };
    TEST_ASSERT_TRUE(velo_apps_stage_start_reply(&spec, reply[1]));
    velo_ipc_fd_close(err[1]);
    char buf[256];
    size_t len = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(err[0], 60000));
        long n = velo_ipc_pipe_read(err[0], buf + len, sizeof(buf) - len);
        if (n <= 0) {
            break;
        }
        len += (size_t)n;
    }
    velo_ipc_fd_close(err[0]);
    velo_ipc_close(reply[0]);
    TEST_ASSERT_TRUE_MESSAGE(len > 0, "the refusal reached the pipe");
}

/* In the directory TMP names: tmpfile() would ignore it, for a drive's root. */
static void
test_a_stages_temporary_file_follows_tmp(void)
{
    TEST_ASSERT_TRUE(SetEnvironmentVariableA("TMP", "no_such_stage_dir"));
    TEST_ASSERT_NULL(velo_apps_stage_tmpfile());

    TEST_ASSERT_TRUE(CreateDirectoryA("stage_tmp", NULL) ||
                     GetLastError() == ERROR_ALREADY_EXISTS);
    TEST_ASSERT_TRUE(SetEnvironmentVariableA("TMP", "stage_tmp"));
    FILE *file = velo_apps_stage_tmpfile();
    TEST_ASSERT_NOT_NULL(file);
    WIN32_FIND_DATAA found;
    HANDLE dir = FindFirstFileA("stage_tmp\\vsh*", &found);
    TEST_ASSERT_TRUE(dir != INVALID_HANDLE_VALUE);
    FindClose(dir);
    (void)fclose(file);
    dir = FindFirstFileA("stage_tmp\\vsh*", &found);
    TEST_ASSERT_TRUE_MESSAGE(dir == INVALID_HANDLE_VALUE, "deleted at close");
    TEST_ASSERT_TRUE(SetEnvironmentVariableA("TMP", NULL));
    TEST_ASSERT_TRUE(RemoveDirectoryA("stage_tmp"));
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_stage_writes_its_pipe);
#if defined(_WIN32)
    RUN_TEST(test_a_stage_writes_a_task_pipe);
    RUN_TEST(test_a_stages_diagnostic_reaches_a_task_pipe);
    RUN_TEST(test_a_stages_temporary_file_follows_tmp);
#endif
    return UNITY_END();
}
