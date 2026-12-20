/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_ipc_pipe.c
 * @brief Windows: a task's pipe over a socket keeps a pipe's rules, and a child
 *        process reaches one through a pump.
 */

#include "unity.h"

#if defined(_WIN32)

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "velo/ipc.h"
#include "velo/launcher.h"

#define WAIT_MS 60000

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Everything up to EOF, into @p buf; the bytes read. */
static size_t
read_to_eof(int fd, char *buf, size_t cap)
{
    size_t len = 0;
    for (;;) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(fd, WAIT_MS));
        long n = velo_ipc_pipe_read(fd, buf + len, cap - len);
        if (n == 0) {
            return len;
        }
        if (n < 0) {
            TEST_ASSERT_EQUAL_INT(EAGAIN, errno);
            continue;
        }
        len += (size_t)n;
        TEST_ASSERT_TRUE(len < cap);
    }
}

/* A fresh pipe, then what only a CRT descriptor could have answered. */
static void
test_a_pipe_end_is_not_a_crt_descriptor(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    TEST_ASSERT_TRUE(velo_ipc_fd_is_pipe(p[0]));
    TEST_ASSERT_TRUE(velo_ipc_fd_is_pipe(p[1]));
    TEST_ASSERT_FALSE(velo_ipc_fd_is_pipe(0));
    TEST_ASSERT_FALSE(velo_ipc_fd_is_pipe(-1));
    velo_ipc_fd_close(p[0]);
    velo_ipc_fd_close(p[1]);
}

static void
test_an_empty_pipe_says_wait_and_a_full_one_too(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    char byte;
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_pipe_read(p[0], &byte, 1));
    TEST_ASSERT_EQUAL_INT(EAGAIN, errno);

    static char chunk[4096];
    size_t held = 0;
    while (held < 64u * 1024 * 1024) {
        long n = velo_ipc_pipe_write(p[1], chunk, sizeof(chunk));
        if (n < 0) {
            break;
        }
        held += (size_t)n;
    }
    TEST_ASSERT_EQUAL_INT(EAGAIN, errno);
    TEST_ASSERT_TRUE(held > 0);
    char held_note[64];
    (void)snprintf(held_note, sizeof(held_note), "a full pipe held %zu", held);
    TEST_MESSAGE(held_note);
    /* The buffers, doubled as Linux does, and well short of any autotuning. */
    TEST_ASSERT_TRUE_MESSAGE(held < 512u * 1024, "a pipe has a bound");
    velo_ipc_fd_close(p[0]);
    velo_ipc_fd_close(p[1]);
}

static void
test_eof_comes_at_the_last_writer(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int second = velo_ipc_fd_dup(p[1]);
    TEST_ASSERT_TRUE(velo_ipc_fd_is_pipe(second));
    TEST_ASSERT_EQUAL_INT(2, velo_ipc_pipe_write(p[1], "ab", 2));
    velo_ipc_fd_close(p[1]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_pipe_write(second, "c", 1));

    char buf[8];
    size_t len = 0;
    while (len < 3) {
        TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[0], WAIT_MS));
        long n = velo_ipc_pipe_read(p[0], buf + len, sizeof(buf) - len);
        TEST_ASSERT_TRUE(n > 0);
        len += (size_t)n;
    }
    TEST_ASSERT_EQUAL_MEMORY("abc", buf, 3);
    /* A writer is still there, so this is a wait and not an EOF. */
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_poll_in(p[0], 50));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_pipe_read(p[0], buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT(EAGAIN, errno);

    velo_ipc_fd_close(second);
    TEST_ASSERT_EQUAL_INT(0, read_to_eof(p[0], buf, sizeof(buf)));
    velo_ipc_fd_close(p[0]);
}

/* TCP alone takes one more write without a word, and the bytes go nowhere. */
static void
test_the_first_write_after_the_last_reader_fails(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int second = velo_ipc_fd_dup(p[0]);
    velo_ipc_fd_close(p[0]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_pipe_write(p[1], "a", 1));
    /* Read first: a close over unread bytes is a reset, which any send sees. */
    char byte;
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(second, WAIT_MS));
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_pipe_read(second, &byte, 1));
    velo_ipc_fd_close(second);
    /* The close has to cross the loopback: the writer polls for it. */
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[1], WAIT_MS));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_pipe_write(p[1], "b", 1));
    TEST_ASSERT_EQUAL_INT(EPIPE, errno);
    velo_ipc_fd_close(p[1]);
}

static void
test_a_reader_that_failed_is_not_one_that_closed(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    velo_ipc_pipe_fail(p[0]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[1], WAIT_MS));
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_pipe_write(p[1], "b", 1));
    TEST_ASSERT_EQUAL_INT(EIO, errno);
    uint32_t sent = 0;
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_write_once(p[1], "b", 1, &sent));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE_FD, velo_ipc_write_failure());
    velo_ipc_fd_close(p[0]);
    velo_ipc_fd_close(p[1]);
}

static void
test_a_closed_reader_is_a_peer_failure_to_a_socket_write(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    velo_ipc_fd_close(p[0]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[1], WAIT_MS));
    uint32_t sent = 0;
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_write_once(p[1], "b", 1, &sent));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE, velo_ipc_write_failure());
    velo_ipc_fd_close(p[1]);
}

/* A blocking write takes this path, on a socket a parked write left blocking:
 * the check of the reader must not wait. */
static void
test_a_blocking_write_hears_its_reader_too(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_set_blocking(p[1]));
    uint32_t sent = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(p[1], "a", 1, &sent));
    velo_ipc_pipe_fail(p[0]);
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(p[1], WAIT_MS));
    TEST_ASSERT_NOT_EQUAL(0, velo_ipc_write(p[1], "b", 1, &sent));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE_FD, velo_ipc_write_failure());
    velo_ipc_fd_close(p[0]);
    velo_ipc_fd_close(p[1]);
}

/* A stdin pump that outlived its child would take these bytes and lose them. */
static void
test_a_gone_childs_pump_leaves_the_pipe_alone(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int inherit[3] = {p[0], -1, -1};
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "cmd\0/c\0exit 0";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(argv, sizeof(argv), 0, inherit, fds));
    char line[32];
    uint32_t got = 0;
    TEST_ASSERT_EQUAL_INT(
        1, velo_ipc_poll_in(fds[VELO_LAUNCHER_SLOT_REPLY], WAIT_MS));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_read(fds[VELO_LAUNCHER_SLOT_REPLY], line,
                                           sizeof(line), &got));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    Sleep(200); /* Past the pump's own poll. */
    TEST_ASSERT_EQUAL_INT(2, velo_ipc_pipe_write(p[1], "hi", 2));
    velo_ipc_fd_close(p[1]);
    Sleep(200); /* Time for a pump still there to take them. */
    char buf[8];
    TEST_ASSERT_EQUAL_INT(2, read_to_eof(p[0], buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY("hi", buf, 2);
    velo_ipc_fd_close(p[0]);
}

/* A pump that never had a child must not read the pipe it was given. */
static void
test_a_refused_spawn_leaves_the_pipe_alone(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int inherit[3] = {p[0], -1, -1};
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "refused.bat";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(argv, sizeof(argv), 0, inherit, fds));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    TEST_ASSERT_EQUAL_INT(2, velo_ipc_pipe_write(p[1], "hi", 2));
    velo_ipc_fd_close(p[1]);
    Sleep(200); /* Time for a pump to take them. */
    char buf[8];
    TEST_ASSERT_EQUAL_INT(2, read_to_eof(p[0], buf, sizeof(buf)));
    velo_ipc_fd_close(p[0]);
}

static void
assert_stdin_closed(int stream)
{
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_poll_in(stream, WAIT_MS));
    uint32_t sent = 0;
    TEST_ASSERT_EQUAL_INT(-1, velo_ipc_write_once(stream, "x", 1, &sent));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_SOCKET_WRITE, velo_ipc_write_failure());
    velo_ipc_close(stream);
}

static void
test_a_captured_stdin_of_a_refused_spawn_is_closed(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "refused.bat";
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(argv, sizeof(argv),
                                                 1u << VELO_LAUNCHER_SLOT_STDIN,
                                                 fds));
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    assert_stdin_closed(fds[VELO_LAUNCHER_SLOT_STDIN]);
}

/* With nothing written: only the pump's own check of the child can say this. */
static void
test_a_captured_stdin_closes_at_the_childs_exit(void)
{
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "cmd\0/c\0exit 0";
    TEST_ASSERT_EQUAL_INT(0, velo_launcher_spawn(argv, sizeof(argv),
                                                 1u << VELO_LAUNCHER_SLOT_STDIN,
                                                 fds));
    assert_stdin_closed(fds[VELO_LAUNCHER_SLOT_STDIN]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

static int g_big_writer;
static char g_big[131072];

static DWORD WINAPI
big_writer_main(LPVOID arg)
{
    (void)arg;
    for (size_t off = 0; off < sizeof(g_big); off += 65536) {
        if (velo_ipc_pipe_write_all(g_big_writer, g_big + off, 65536) != 0) {
            break;
        }
    }
    velo_ipc_fd_close(g_big_writer);
    return 0;
}

/* Writes past the socket's buffer, from another thread, while a child starts:
 * the shape of a module stage feeding a program. Its EOF must still come. */
static void
big_writes_into_a_child(void)
{
    for (size_t i = 0; i < sizeof(g_big); i++) {
        g_big[i] = i % 64 == 63 ? '\n' : 'x';
    }
    int in[2];
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(in));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(out));
    g_big_writer = velo_ipc_fd_dup(in[1]);
    velo_ipc_fd_close(in[1]);
    HANDLE writer = CreateThread(NULL, 0, big_writer_main, NULL, 0, NULL);
    TEST_ASSERT_NOT_NULL(writer);
    int inherit[3] = {in[0], out[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "findstr\0/r\0^";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(argv, sizeof(argv), 0, inherit, fds));
    velo_ipc_fd_close(in[0]);
    velo_ipc_fd_close(out[1]);
    static char buf[65536];
    size_t got = 0;
    DWORD start = GetTickCount();
    bool ended = false;
    while (!ended && GetTickCount() - start < 20000) {
        (void)velo_ipc_poll_in(out[0], 200);
        long n = velo_ipc_pipe_read(out[0], buf, sizeof(buf));
        ended = n == 0;
        if (n > 0) {
            got += (size_t)n;
        }
    }
    /* Closing the reply socket ends the child's job, stuck or not. */
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
    velo_ipc_fd_close(out[0]);
    DWORD joined = WaitForSingleObject(writer, 5000);
    CloseHandle(writer);
    TEST_ASSERT_TRUE_MESSAGE(ended, "the child never saw its stdin end");
    TEST_ASSERT_EQUAL_UINT(sizeof(g_big), got);
    TEST_ASSERT_EQUAL_UINT(WAIT_OBJECT_0, joined);
}

/* The loss is timing-dependent: with the send cap removed, 4 of 5 runs of
 * three shapes failed. Five make it more likely still. */
static void
test_a_childs_stdin_ends_after_big_writes(void)
{
    for (int i = 0; i < 5; i++) {
        big_writes_into_a_child();
    }
}

/* A child cannot hold a socket as a stream, so a pump stands between. */
static void
test_a_child_writes_a_task_pipe(void)
{
    int p[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(p));
    int inherit[3] = {-1, p[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "cmd\0/c\0echo slot";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(argv, sizeof(argv), 0, inherit, fds));
    velo_ipc_fd_close(p[1]);
    char buf[64];
    size_t len = read_to_eof(p[0], buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(6, len); /* "slot\r\n" */
    TEST_ASSERT_EQUAL_MEMORY("slot", buf, 4);
    velo_ipc_fd_close(p[0]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

static void
test_a_child_reads_a_task_pipe(void)
{
    int in[2];
    int out[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(in));
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe(out));
    int inherit[3] = {in[0], out[1], -1};
    int fds[VELO_LAUNCHER_SLOTS];
    static const char argv[] = "cmd\0/c\0findstr a";
    TEST_ASSERT_EQUAL_INT(
        0, velo_launcher_spawn_stdio(argv, sizeof(argv), 0, inherit, fds));
    velo_ipc_fd_close(in[0]);
    velo_ipc_fd_close(out[1]);
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pipe_write_all(in[1], "b\na\n", 4));
    velo_ipc_fd_close(in[1]);
    char buf[64];
    size_t len = read_to_eof(out[0], buf, sizeof(buf));
    TEST_ASSERT_TRUE(len >= 2);
    TEST_ASSERT_EQUAL_CHAR('a', buf[0]);
    velo_ipc_fd_close(out[0]);
    velo_ipc_close(fds[VELO_LAUNCHER_SLOT_REPLY]);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_pipe_end_is_not_a_crt_descriptor);
    RUN_TEST(test_an_empty_pipe_says_wait_and_a_full_one_too);
    RUN_TEST(test_eof_comes_at_the_last_writer);
    RUN_TEST(test_the_first_write_after_the_last_reader_fails);
    RUN_TEST(test_a_reader_that_failed_is_not_one_that_closed);
    RUN_TEST(test_a_closed_reader_is_a_peer_failure_to_a_socket_write);
    RUN_TEST(test_a_blocking_write_hears_its_reader_too);
    RUN_TEST(test_a_gone_childs_pump_leaves_the_pipe_alone);
    RUN_TEST(test_a_refused_spawn_leaves_the_pipe_alone);
    RUN_TEST(test_a_captured_stdin_of_a_refused_spawn_is_closed);
    RUN_TEST(test_a_captured_stdin_closes_at_the_childs_exit);
    RUN_TEST(test_a_childs_stdin_ends_after_big_writes);
    RUN_TEST(test_a_child_writes_a_task_pipe);
    RUN_TEST(test_a_child_reads_a_task_pipe);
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
    TEST_IGNORE_MESSAGE("POSIX has a kernel pipe");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_windows_only);
    return UNITY_END();
}

#endif
