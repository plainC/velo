/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_lock.c
 * @brief The advisory whole-file lock of velo/file.h (gitea #1506 L1):
 *        velo_file_fd_try_lock and velo_file_fd_unlock on two descriptors
 *        of one file, on both platforms (Windows: LockFileEx on one byte far
 *        past the data, so reads and writes are never blocked).
 */

#include <stdbool.h>
#include <string.h>
#if defined(_WIN32)
#include <fcntl.h> /* _O_RDWR, _O_CREAT, _O_BINARY */
#include <io.h>    /* _open, _close, _read, _write */
#include <sys/stat.h>
#else
#include <fcntl.h>  /* open */
#include <unistd.h> /* close, read, write */
#endif

#include "velo/file.h"

#include "test_helpers.h"
#include "unity.h"

#define TL_PATH "velo_test_lock.tmp"

void
setUp(void)
{
}

void
tearDown(void)
{
    (void)velo_file_remove_file_at(NULL, TL_PATH);
}

static int
tl_open(void)
{
#if defined(_WIN32)
    int fd =
        _open(TL_PATH, _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    int fd = open(TL_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
#endif
    TEST_ASSERT_TRUE(fd >= 0);
    return fd;
}

static void
tl_close(int fd)
{
#if defined(_WIN32)
    (void)_close(fd);
#else
    (void)close(fd);
#endif
}

/* Takes the lock on @p fd: true when taken, false when busy. */
static bool
tl_try(int fd, bool shared)
{
    bool busy = true;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_fd_try_lock(fd, shared, &busy));
    return !busy;
}

/* Two opens of one file exclude each other; shared locks share; an unlock
 * or a close frees the file; an unlock with none held is quiet. */
void
test_two_opens_exclude_each_other(void)
{
    int a = tl_open();
    int b = tl_open();
    TEST_ASSERT_TRUE(tl_try(a, false));
    TEST_ASSERT_FALSE(tl_try(b, false));
    TEST_ASSERT_FALSE(tl_try(b, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_unlock(a));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_unlock(a));
    TEST_ASSERT_TRUE(tl_try(b, true));
    TEST_ASSERT_TRUE(tl_try(a, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_unlock(a));
    TEST_ASSERT_FALSE(tl_try(a, false));
    tl_close(b);
    TEST_ASSERT_TRUE(tl_try(a, false));
    tl_close(a);
}

/* The conversion fs's lock makes: the held lock goes first, then the other
 * kind is taken on the same descriptor, which Windows needs (LockFileEx
 * does not convert) and every platform allows. */
void
test_a_conversion_unlocks_first(void)
{
    int a = tl_open();
    TEST_ASSERT_TRUE(tl_try(a, true));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_unlock(a));
    TEST_ASSERT_TRUE(tl_try(a, false));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_fd_unlock(a));
    TEST_ASSERT_TRUE(tl_try(a, true));
    tl_close(a);
}

/* The lock covers no data: a holder's file still reads and writes from
 * another descriptor (Windows' LockFileEx is mandatory on its range). */
void
test_a_lock_blocks_no_read_or_write(void)
{
    int a = tl_open();
    int b = tl_open();
    TEST_ASSERT_TRUE(tl_try(a, false));
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(3, _write(b, "abc", 3));
    TEST_ASSERT_EQUAL_INT64(0, _lseeki64(b, 0, SEEK_SET));
    char buf[4] = {0};
    TEST_ASSERT_EQUAL_INT(3, _read(b, buf, 3));
#else
    TEST_ASSERT_EQUAL_INT(3, (int)write(b, "abc", 3));
    TEST_ASSERT_EQUAL_INT(0, (int)lseek(b, 0, SEEK_SET));
    char buf[4] = {0};
    TEST_ASSERT_EQUAL_INT(3, (int)read(b, buf, 3));
#endif
    TEST_ASSERT_EQUAL_STRING("abc", buf);
    tl_close(a);
    tl_close(b);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_two_opens_exclude_each_other);
    RUN_TEST(test_a_conversion_unlocks_first);
    RUN_TEST(test_a_lock_blocks_no_read_or_write);
    return UNITY_END();
}
