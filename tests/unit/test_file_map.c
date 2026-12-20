/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_map.c
 * @brief `fs.map_file`'s core (gitea #1506 M1): velo_file_map, _unmap,
 *        _map_flush and the guarded velo_file_map_copy. POSIX also pins the
 *        SIGBUS guard: a copy from a file truncated under its mapping
 *        answers an IoError on every thread at once, and a SIGBUS outside
 *        a copy still reaches the handler installed before the guard.
 */

#include <stdbool.h>
#include <stdint.h> /* intptr_t */
#include <stdlib.h> /* malloc, free */
#include <string.h>
#if defined(_WIN32)
#include <fcntl.h> /* _O_RDWR, _O_CREAT, _O_BINARY */
#include <io.h>    /* _open, _close, _write */
#include <sys/stat.h>
#else
#include <fcntl.h> /* open */
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h> /* waitpid */
#include <unistd.h>   /* close, write, ftruncate, fork, execv */
#endif

#include "velo/file.h"

#include "test_helpers.h"
#include "unity.h"

#define TM_PATH "velo_test_map.tmp"

void
setUp(void)
{
}

void
tearDown(void)
{
    (void)remove(TM_PATH);
}

/* A file of @p n bytes 'a'..'z' repeating, opened read-write. */
static int
tm_open(size_t n)
{
#if defined(_WIN32)
    int fd = _open(TM_PATH, _O_RDWR | _O_CREAT | _O_TRUNC | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
#else
    int fd = open(TM_PATH, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
#endif
    TEST_ASSERT_TRUE(fd >= 0);
    char chunk[256];
    for (size_t i = 0; i < sizeof chunk; i++) {
        chunk[i] = (char)('a' + i % 26);
    }
    for (size_t done = 0; done < n;) {
        size_t k = n - done < sizeof chunk ? n - done : sizeof chunk;
#if defined(_WIN32)
        TEST_ASSERT_EQUAL_INT((int)k, _write(fd, chunk, (unsigned)k));
#else
        TEST_ASSERT_EQUAL_INT((int)k, (int)write(fd, chunk, k));
#endif
        done += k;
    }
    return fd;
}

static void
tm_close(int fd)
{
#if defined(_WIN32)
    (void)_close(fd);
#else
    (void)close(fd);
#endif
}

/* A mapping reads the file, a writable one writes it, an empty file maps
 * nothing, and unmap takes NULL. */
void
test_map_reads_and_writes(void)
{
    int fd = tm_open(1000);
    void *base = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_map(fd, true, &base, &len));
    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_EQUAL_size_t(1000, len);
    char buf[4] = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_map_copy(buf, (char *)base + 27, 3, base, len));
    TEST_ASSERT_EQUAL_STRING("bcd", buf);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_map_copy((char *)base + 1, "XY", 2, base, len));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_map_flush(base, len));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_unmap(base, len));
    char back[4] = {0};
    TEST_ASSERT_EQUAL_INT(3, (int)velo_file_fd_read_at(fd, 0, back, 3));
    TEST_ASSERT_EQUAL_STRING("aXY", back);
    tm_close(fd);

    fd = tm_open(0);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_map(fd, false, &base, &len));
    TEST_ASSERT_NULL(base);
    TEST_ASSERT_EQUAL_size_t(0, len);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_unmap(NULL, 0));
    tm_close(fd);
}

#if !defined(_WIN32)

enum { TM_SIZE = 1 << 20, TM_THREADS = 4 };

static void *g_tm_base;

/* Each thread copies from the lost part on an alternate signal stack of
 * its own, then must still be able to put the one before back: macOS
 * refuses that (EPERM) while a catch has left the thread marked as on the
 * alternate stack (gitea #1794, ASan's thread exit). */
static void *
tm_copy_lost(void *arg)
{
    (void)arg;
    void *result = NULL;
    stack_t mine;
    stack_t before;
    memset(&mine, 0, sizeof mine);
    mine.ss_size = 1 << 16;
    mine.ss_sp = malloc(mine.ss_size);
    if (mine.ss_sp == NULL || sigaltstack(&mine, &before) != 0) {
        free(mine.ss_sp);
        return (void *)1;
    }
    char buf[64];
    for (int i = 0; i < 50; i++) {
        size_t at = (size_t)TM_SIZE / 2 + (size_t)i * 4096;
        if (velo_file_map_copy(buf, (char *)g_tm_base + at, sizeof buf,
                               g_tm_base, TM_SIZE) != VELO_ERROR_FILE_OPEN) {
            result = (void *)1;
            break;
        }
    }
    stack_t now;
    if (sigaltstack(NULL, &now) != 0 || (now.ss_flags & SS_ONSTACK) != 0) {
        return (void *)2; /* leaks mine: the thread may still run on it */
    }
    if ((before.ss_flags & SS_DISABLE) != 0) {
        /* macOS refuses a disable smaller than MINSIGSTKSZ (ENOMEM). */
        before.ss_sp = mine.ss_sp;
        before.ss_size = mine.ss_size;
    }
    if (sigaltstack(&before, NULL) != 0) {
        return (void *)3;
    }
    free(mine.ss_sp);
    return result;
}

/* The file shrinks under the mapping: a copy from the lost part answers
 * VELO_ERROR_FILE_OPEN on every thread copying at once, one from what is
 * left still copies, and the guard keeps working after each catch. */
void
test_truncated_mapping_answers_an_error(void)
{
    int fd = tm_open(TM_SIZE);
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_map(fd, false, &g_tm_base, &len));
    TEST_ASSERT_EQUAL_INT(0, ftruncate(fd, 4096));
    pthread_t t[TM_THREADS];
    for (int i = 0; i < TM_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              pthread_create(&t[i], NULL, tm_copy_lost, NULL));
    }
    for (int i = 0; i < TM_THREADS; i++) {
        void *r = (void *)1;
        TEST_ASSERT_EQUAL_INT(0, pthread_join(t[i], &r));
        TEST_ASSERT_EQUAL_INT(0, (int)(intptr_t)r);
    }
    char buf[4] = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_file_map_copy(buf, g_tm_base, 3, g_tm_base, len));
    TEST_ASSERT_EQUAL_STRING("abc", buf);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_unmap(g_tm_base, len));
    tm_close(fd);
}

static volatile sig_atomic_t g_tm_prev_ran;

static void
tm_prev_handler(int sig)
{
    (void)sig;
    g_tm_prev_ran = 1;
}

/* A SIGBUS outside any copy reaches the handler installed before the
 * guard. Runs before any map in this process, so the guard is installed
 * after tm_prev_handler. */
void
test_foreign_sigbus_reaches_the_previous_handler(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = tm_prev_handler;
    sigemptyset(&sa.sa_mask);
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGBUS, &sa, NULL));
    int fd = tm_open(100);
    void *base = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_map(fd, false, &base, &len));
    TEST_ASSERT_EQUAL_INT(0, raise(SIGBUS));
    TEST_ASSERT_EQUAL_INT(1, g_tm_prev_ran);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_unmap(base, len));
    tm_close(fd);
}

static const char *g_tm_self;

/* A child, run as `test_file_map <mode>` so the guard installs over the
 * action the mode sets: "sent" (SIG_DFL, then raise) and "ignored"
 * (SIG_IGN, then a real fault outside any copy) must both die by SIGBUS,
 * as they would without the guard. */
static int
tm_child(const char *mode)
{
    bool sent = strcmp(mode, "sent") == 0;
    (void)signal(SIGBUS, sent ? SIG_DFL : SIG_IGN);
    (void)alarm(20); /* a fault that loops instead ends as SIGALRM */
    int fd = tm_open(TM_SIZE);
    void *base = NULL;
    size_t len = 0;
    if (velo_file_map(fd, false, &base, &len) != VELO_SUCCESS) {
        return 2;
    }
    if (sent) {
        (void)raise(SIGBUS);
        return 3; /* survived */
    }
    if (ftruncate(fd, 0) != 0) {
        return 2;
    }
    volatile const char *p = (const char *)base + TM_SIZE / 2;
    return *p == 0 ? 3 : 4; /* survived */
}

static void
tm_expect_child_dies_by_sigbus(const char *mode)
{
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        char *argv[] = {(char *)g_tm_self, (char *)mode, NULL};
        execv(g_tm_self, argv);
        _exit(5);
    }
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE_MESSAGE(WIFSIGNALED(status), mode);
    TEST_ASSERT_EQUAL_INT_MESSAGE(SIGBUS, WTERMSIG(status), mode);
}

/* The guard changes no answer the program had: a sent SIGBUS under the
 * default action and a real one under SIG_IGN still kill. */
void
test_unowned_sigbus_kills_as_before(void)
{
    tm_expect_child_dies_by_sigbus("sent");
    tm_expect_child_dies_by_sigbus("ignored");
}

#endif

int
main(int argc, char **argv)
{
#if !defined(_WIN32)
    g_tm_self = argv[0];
    if (argc > 1) {
        int rc = tm_child(argv[1]);
        (void)remove(TM_PATH);
        return rc;
    }
#else
    (void)argc;
    (void)argv;
#endif
    UNITY_BEGIN();
#if !defined(_WIN32)
    RUN_TEST(test_unowned_sigbus_kills_as_before);
    RUN_TEST(test_foreign_sigbus_reaches_the_previous_handler);
    RUN_TEST(test_truncated_mapping_answers_an_error);
#endif
    RUN_TEST(test_map_reads_and_writes);
    return UNITY_END();
}
