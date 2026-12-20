/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_launcher_faults.c
 * @brief Windows: the failures nothing outside can provoke. The Win32 calls the
 *        stop guarantee rests on are wrapped here and launcher_win.c is
 *        compiled into this file, so the real spawn path meets each one,
 *        under wine and on Windows alike.
 */

#include "unity.h"

#if defined(_WIN32)

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>

#include "velo/ipc.h"
#include "velo/launcher.h"

static bool g_fail_job;
static bool g_fail_limit;
static bool g_fail_assign;
static bool g_fail_event;
static bool g_fail_select;
static bool g_fail_read;
static bool g_fail_write;

static HANDLE WINAPI
fake_create_job(LPSECURITY_ATTRIBUTES attrs, LPCWSTR name)
{
    return g_fail_job ? NULL : CreateJobObjectW(attrs, name);
}

static BOOL WINAPI
fake_limit(HANDLE job, JOBOBJECTINFOCLASS kind, LPVOID info, DWORD size)
{
    return !g_fail_limit && SetInformationJobObject(job, kind, info, size);
}

static BOOL WINAPI
fake_assign(HANDLE job, HANDLE process)
{
    return !g_fail_assign && AssignProcessToJobObject(job, process);
}

static WSAEVENT WSAAPI
fake_event(void)
{
    return g_fail_event ? WSA_INVALID_EVENT : WSACreateEvent();
}

static int WSAAPI
fake_select(SOCKET s, WSAEVENT event, long mask)
{
    return g_fail_select && event != NULL ? SOCKET_ERROR
                                          : WSAEventSelect(s, event, mask);
}

static BOOL WINAPI
fake_read(HANDLE file, LPVOID buf, DWORD size, LPDWORD got, LPOVERLAPPED ov)
{
    if (g_fail_read) {
        SetLastError(ERROR_IO_DEVICE);
        return FALSE;
    }
    return ReadFile(file, buf, size, got, ov);
}

static BOOL WINAPI
fake_write(HANDLE file, LPCVOID buf, DWORD size, LPDWORD put, LPOVERLAPPED ov)
{
    if (g_fail_write) {
        SetLastError(ERROR_IO_DEVICE);
        return FALSE;
    }
    return WriteFile(file, buf, size, put, ov);
}

#define CreateJobObjectW fake_create_job
#define SetInformationJobObject fake_limit
#define AssignProcessToJobObject fake_assign
#define WSACreateEvent fake_event
#define WSAEventSelect fake_select
#define ReadFile fake_read
#define WriteFile fake_write

#include "../../src/velo/core/launcher_win.c"

#define CMD_ARGV(line) ("cmd\0/c\0" line)
#define CMD_ARGV_LEN(line) (sizeof("cmd\0/c\0" line))

void
setUp(void)
{
    g_fail_job = false;
    g_fail_limit = false;
    g_fail_assign = false;
    g_fail_event = false;
    g_fail_select = false;
    g_fail_read = false;
    g_fail_write = false;
}

void
tearDown(void)
{
}

/* The one line on a reply socket. A failed read stays visible as -1. */
static long long
reply_of(int fd)
{
    char line[32] = {0};
    size_t len = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(fd, 60000));
        uint32_t n = 0;
        if (velo_ipc_read(fd, line + len, (uint32_t)(sizeof(line) - 1 - len),
                          &n) != 0) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) {
                continue;
            }
            velo_ipc_close(fd);
            return -1;
        }
        if (n == 0) {
            break;
        }
        len += n;
    }
    velo_ipc_close(fd);
    TEST_ASSERT_TRUE(len > 0);
    return atoll(line);
}

/* A file only a child that ran can make. */
#define PROOF "velo_launcher_fault_proof.txt"

/* Asserts the spawn reports a start failure and that its child never ran. */
static void
assert_not_started(void)
{
    remove(PROOF);
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(CMD_ARGV("echo x> " PROOF),
                                                 CMD_ARGV_LEN("echo x> " PROOF),
                                                 0, fds));
    TEST_ASSERT_EQUAL_INT64(VELO_LAUNCHER_REPLY_SPAWN_ERROR + EINVAL,
                            reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_TRUE(remove(PROOF) != 0);
}

/* Asserts the same command does make the proof when nothing fails, which is
 * what gives assert_not_started's missing file its meaning. */
static void
assert_starts(void)
{
    remove(PROOF);
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(CMD_ARGV("echo x> " PROOF),
                                                 CMD_ARGV_LEN("echo x> " PROOF),
                                                 0, fds));
    TEST_ASSERT_EQUAL_INT64(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_EQUAL_INT(0, remove(PROOF));
}

/* First in main: the job is made once, by the first spawn that succeeds. */
static void
test_no_job_object_refuses_the_spawn_until_there_is_one(void)
{
    g_fail_job = true;
    assert_not_started();
    g_fail_job = false;
    g_fail_limit = true;
    assert_not_started();
    g_fail_limit = false;
    assert_starts();
}

static void
test_a_child_outside_the_job_never_runs(void)
{
    g_fail_assign = true;
    assert_not_started();
}

static void
test_an_unwatchable_reply_socket_refuses_the_spawn(void)
{
    g_fail_event = true;
    assert_not_started();
    g_fail_event = false;
    g_fail_select = true;
    assert_not_started();
}

/* The reader must not take a lost pipe for the command's EOF. */
static void
test_a_failed_stream_read_is_no_eof(void)
{
    g_fail_read = true;
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("echo out"), CMD_ARGV_LEN("echo out"),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    int stream = fds[VELO_LAUNCHER_SLOT_STDOUT];
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(stream, 60000));
    char buf[64];
    uint32_t n = 0;
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_read(stream, buf, sizeof(buf), &n));
    velo_ipc_close(stream);
    /* A status, not a start failure: the read end `echo` wrote to has gone. */
    long long status = reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]);
    TEST_ASSERT_TRUE(status >= 0 && status < VELO_LAUNCHER_REPLY_SPAWN_ERROR);
}

/* Writes to @p stream until it fails, and returns what the failure says. */
static velo_error_code_t
write_until_failure(int stream)
{
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_out(stream, 60000));
        uint32_t sent = 0;
        if (velo_ipc_write_once(stream, "x\n", 2, &sent) != 0) {
            return velo_ipc_write_failure();
        }
    }
}

static void
test_a_failed_stdin_write_is_not_a_closed_reader(void)
{
    g_fail_write = true;
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("sort"), CMD_ARGV_LEN("sort"),
                               1u << VELO_LAUNCHER_SLOT_STDIN, fds));
    int stream = fds[VELO_LAUNCHER_SLOT_STDIN];
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE_FD,
                          write_until_failure(stream));
    velo_ipc_close(stream);
    (void)reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

static void
test_a_child_that_closed_stdin_is_a_closed_reader(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV("exit 0"), CMD_ARGV_LEN("exit 0"),
                               1u << VELO_LAUNCHER_SLOT_STDIN, fds));
    TEST_ASSERT_EQUAL_INT(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    int stream = fds[VELO_LAUNCHER_SLOT_STDIN];
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE, write_until_failure(stream));
    velo_ipc_close(stream);
}

/* A child that never reads its stdin and outlives the test. */
#define NEVER_READS "ping -n 60 127.0.0.1 >nul"
/* A child that writes far more than its stream's socket holds. */
#define FLOODS                                                                 \
    "for /L %i in (1,1,100000) do @echo 0123456789abcdef0123456789abcdef"

/* Starts FLOODS with its stdout and stderr captured and never read, and waits
 * until the bytes waiting on that socket stop growing: its pump is then blocked
 * sending to it. */
static bool
start_a_flood(int fds[VELO_LAUNCHER_SLOTS])
{
    /* stderr too: once its stdout is gone, cmd reports every failed echo
     * there. */
    if (velo_launcher_spawn(CMD_ARGV(FLOODS), CMD_ARGV_LEN(FLOODS),
                            (1u << VELO_LAUNCHER_SLOT_STDOUT) |
                                (1u << VELO_LAUNCHER_SLOT_STDERR),
                            fds) != 0) {
        return false;
    }
    SOCKET stream = (SOCKET)(uintptr_t)(unsigned)fds[VELO_LAUNCHER_SLOT_STDOUT];
    u_long last = 0;
    for (int i = 0; i < 300; i++) {
        Sleep(100);
        u_long waiting = 0;
        if (ioctlsocket(stream, FIONREAD, &waiting) != 0) {
            return false;
        }
        if (waiting > 0 && waiting == last) {
            return true;
        }
        last = waiting;
    }
    return false;
}

/* Writes to @p stream until it stays full: the pump behind it is then blocked
 * in its WriteFile to a child that never reads. */
static bool
fill_until_blocked(int stream)
{
    static const char chunk[1024] = {'x'};
    for (;;) {
        int ready = velo_ipc_poll_out(stream, 500);
        if (ready == 0) {
            return true;
        }
        uint32_t sent = 0;
        if (ready < 0 ||
            velo_ipc_write_once(stream, chunk, sizeof(chunk), &sent) != 0) {
            return false;
        }
    }
}

#define EXIT_CHILD_FLAG "--exit-with-a-blocked-pump"

static ULONGLONG g_returned_at;

/* Registered before the first spawn, so it runs after the launcher's own exit
 * handler: what it prints reaches the parent only through the C runtime's last
 * flush, which is what a helper killed mid-call used to lose. */
static void
report_after_the_stop(void)
{
    printf("helpers=%d ms=%llu\n", g_helpers != NULL,
           (unsigned long long)(GetTickCount64() - g_returned_at));
}

/* The child's side: returns from main with its pump blocked. */
static int
exit_with_a_blocked_pump(void)
{
    (void)atexit(report_after_the_stop);
    int flood[VELO_LAUNCHER_SLOTS];
    int fds[VELO_LAUNCHER_SLOTS];
    if (!start_a_flood(flood) ||
        velo_launcher_spawn(CMD_ARGV(NEVER_READS), CMD_ARGV_LEN(NEVER_READS),
                            1u << VELO_LAUNCHER_SLOT_STDIN, fds) != 0 ||
        !fill_until_blocked(fds[VELO_LAUNCHER_SLOT_STDIN])) {
        return 2;
    }
    printf("filled\n");
    g_returned_at = GetTickCount64();
    return 0;
}

/* A program that returns while one pump is blocked on a child that never
 * reads and another on a flood it never read: its exit stops every helper
 * within the bound, and what it printed, after the stop too, reaches the
 * parent. */
static void
test_an_exit_with_a_blocked_pump_stops_its_helpers_within_the_bound(void)
{
    char self[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, self, sizeof(self));
    TEST_ASSERT_TRUE(len > 0 && len < sizeof(self));
    char argv[MAX_PATH + sizeof(EXIT_CHILD_FLAG)];
    memcpy(argv, self, len + 1);
    memcpy(argv + len + 1, EXIT_CHILD_FLAG, sizeof(EXIT_CHILD_FLAG));
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(argv, len + 1 + sizeof(EXIT_CHILD_FLAG),
                               1u << VELO_LAUNCHER_SLOT_STDOUT, fds));
    int stream = fds[VELO_LAUNCHER_SLOT_STDOUT];
    char out[256] = {0};
    size_t got = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(stream, 60000));
        uint32_t n = 0;
        if (velo_ipc_read(stream, out + got, (uint32_t)(sizeof(out) - 1 - got),
                          &n) != 0) {
            TEST_ASSERT_EQUAL_INT(WSAEWOULDBLOCK, WSAGetLastError());
            continue;
        }
        if (n == 0) {
            break;
        }
        got += n;
    }
    velo_ipc_close(stream);
    TEST_ASSERT_EQUAL_INT64(0, reply_of(fds[VELO_LAUNCHER_SLOT_REPLY]));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "filled"), out);
    const char *report = strstr(out, "helpers=");
    TEST_ASSERT_NOT_NULL_MESSAGE(report, out);
    int running = -1;
    unsigned long long ms = 0;
    TEST_ASSERT_EQUAL_INT(2,
                          sscanf(report, "helpers=%d ms=%llu", &running, &ms));
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, running, out);
    TEST_ASSERT_TRUE_MESSAGE(ms < LAUNCHER_STOP_MS, out);
}

static DWORD WINAPI
wait_for_release(LPVOID event)
{
    WaitForSingleObject(event, INFINITE);
    return 0;
}

/* Last in main: the stop is for good, as at exit. A pump blocked in its
 * WriteFile to a child that never reads, a pump blocked sending a flood its
 * program never reads and the watch threads all end, though a helper no
 * cancel reaches is first in line; that one is the only one left. */
static void
test_the_exit_stop_cancels_a_pump_its_child_never_reads(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn(CMD_ARGV(NEVER_READS), CMD_ARGV_LEN(NEVER_READS),
                               1u << VELO_LAUNCHER_SLOT_STDIN, fds));
    TEST_ASSERT_TRUE(fill_until_blocked(fds[VELO_LAUNCHER_SLOT_STDIN]));
    int flood[VELO_LAUNCHER_SLOTS];
    TEST_ASSERT_TRUE(start_a_flood(flood));
    HANDLE release = CreateEventW(NULL, TRUE, FALSE, NULL);
    TEST_ASSERT_NOT_NULL(release);
    TEST_ASSERT_TRUE(launcher_detach(wait_for_release, release));
    TEST_ASSERT_EQUAL_INT(1, launcher_stop_helpers(LAUNCHER_STOP_MS));
    AcquireSRWLockShared(&g_helpers_lock);
    bool only_the_stuck_one = g_helpers != NULL && g_helpers->next == NULL &&
                              g_helpers->arg == release;
    ReleaseSRWLockShared(&g_helpers_lock);
    TEST_ASSERT_TRUE(only_the_stuck_one);
    /* No helper starts after the stop. */
    TEST_ASSERT_FALSE(launcher_detach(wait_for_release, release));
    SetEvent(release);
    bool gone = false;
    for (int i = 0; i < 500 && !gone; i++) {
        AcquireSRWLockShared(&g_helpers_lock);
        gone = g_helpers == NULL;
        ReleaseSRWLockShared(&g_helpers_lock);
        Sleep(10);
    }
    TEST_ASSERT_TRUE(gone);
    CloseHandle(release);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_STDIN]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    velo_ipc_close(flood[VELO_LAUNCHER_SLOT_STDOUT]);
    velo_ipc_close(flood[VELO_LAUNCHER_SLOT_STDERR]);
    velo_ipc_close(flood[VELO_LAUNCHER_SLOT_REPLY]);
}

int
main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], EXIT_CHILD_FLAG) == 0) {
        return exit_with_a_blocked_pump();
    }
    UNITY_BEGIN();
    RUN_TEST(test_no_job_object_refuses_the_spawn_until_there_is_one);
    RUN_TEST(test_a_child_outside_the_job_never_runs);
    RUN_TEST(test_an_unwatchable_reply_socket_refuses_the_spawn);
    RUN_TEST(test_a_failed_stream_read_is_no_eof);
    RUN_TEST(test_a_failed_stdin_write_is_not_a_closed_reader);
    RUN_TEST(test_a_child_that_closed_stdin_is_a_closed_reader);
    RUN_TEST(
        test_an_exit_with_a_blocked_pump_stops_its_helpers_within_the_bound);
    RUN_TEST(test_the_exit_stop_cancels_a_pump_its_child_never_reads);
    return UNITY_END();
}

#else

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
test_windows_only(void)
{
    TEST_IGNORE_MESSAGE("the job object and the watch thread are Windows's");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_windows_only);
    return UNITY_END();
}

#endif
