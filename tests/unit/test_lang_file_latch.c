/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_file_latch.c
 * @brief The latched write error of a File from open() (gitea #1506 F5b,
 *        docs/file-api-design.md 4.3): a failed write is kept on the File,
 *        later writes are dropped, and close, fs.sync and fs.close_checked
 *        consume it, on every write path (in place, blocking, the offloaded
 *        drain). The failure is faked portably: the File's descriptor is
 *        swapped for a read-only one, so every write fails (EBADF), on
 *        Windows too, where no /dev/full exists.
 */

#include <stdio.h>
#include <string.h>

#include "velo/file.h"
#include "velo/lang/file.h"
#include "velo/lang/fslang.h"
#include "velo/types.h"

#include "test_helpers.h"
#include "unity.h"

#define LT_PATH "velo_test_latch.txt"

static velo_lang_file_pool_t g_pool;

void
setUp(void)
{
    memset(&g_pool, 0, sizeof g_pool);
}

void
tearDown(void)
{
    velo_lang_file_pool_free(&g_pool);
    (void)remove(LT_PATH);
}

/* A File opened "w" on LT_PATH whose descriptor every write fails on: it is
 * swapped for a read-only descriptor of the same file. */
static struct velo_lang_file *
lt_failing_writer(void)
{
    struct velo_lang_file *f = velo_lang_file_new(&g_pool);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(f, LT_PATH, VELO_LANG_OPEN_WRITE, 0644));
    TEST_ASSERT_TRUE(f->latches);
    struct velo_lang_file *r = velo_lang_file_new(&g_pool);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(r, LT_PATH, VELO_LANG_OPEN_READ, 0));
    velo_file_fd_close(f->writer.fd);
    f->writer.fd = r->reader.fd; /* f owns it now */
    r->reader.fd = -1;
    r->owns_fd = false;
    return f;
}

void
test_a_failed_write_latches_and_the_next_is_dropped(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "hello", 5));
    velo_error_code_t first = f->write_error;
    TEST_ASSERT_TRUE(first >= VELO_ERROR_FILE_OPEN &&
                     first <= VELO_ERROR_FILE_NOT_SEEKABLE);
    /* Dropped: nothing is staged, and the first error stays. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "world!", 6));
    TEST_ASSERT_EQUAL_size_t(6, f->writer.len);
    TEST_ASSERT_EQUAL_size_t(f->writer.len, f->writer.sent);
    TEST_ASSERT_EQUAL_INT(first, f->write_error);
    TEST_ASSERT_EQUAL_INT(first, velo_lang_file_take_write_error(f));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_file_take_write_error(f));
}

void
test_the_step_write_latches_too(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_file_write(f, "abc", 3));
    TEST_ASSERT_EQUAL_INT(VELO_FILE_DONE, velo_lang_file_write_step(f));
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, f->write_error);
}

void
test_the_offloaded_drain_latches(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_file_write(f, "xyz", 3));
    /* A regular file's drain under a park goes to a helper. */
    TEST_ASSERT_EQUAL_INT(VELO_FILE_WOULDBLOCK,
                          velo_lang_file_write_step_park(f));
    TEST_ASSERT_NOT_NULL(velo_lang_file_job_future(f));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, f->write_error);
    TEST_ASSERT_TRUE(velo_lang_file_settle(f));
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, f->write_error);
    TEST_ASSERT_NULL(velo_lang_file_job_future(f));
}

void
test_close_faults_once_for_an_unconsumed_latch(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "a", 1));
    TEST_ASSERT_TRUE(velo_lang_file_close_faults(f));
    TEST_ASSERT_TRUE(f->closed);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, f->write_error);
    TEST_ASSERT_FALSE(velo_lang_file_close_faults(f)); /* idempotent */
}

void
test_close_of_a_clean_file_does_not_fault(void)
{
    struct velo_lang_file *f = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(f, LT_PATH, VELO_LANG_OPEN_WRITE, 0644));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "ok\n", 3));
    TEST_ASSERT_FALSE(velo_lang_file_close_faults(f));
}

void
test_sync_reports_the_latch_once(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "a", 1));
    int64_t rc = velo_fslang_sync(f);
    TEST_ASSERT_TRUE(rc >= VELO_ERROR_FILE_OPEN);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, f->write_error); /* consumed */
    /* A second sync syncs the (read-only) descriptor itself: Linux's fsync
     * takes one, Windows' _commit refuses it, so its answer is not pinned. */
    (void)velo_fslang_sync(f);
    TEST_ASSERT_FALSE(velo_lang_file_close_faults(f));
    TEST_ASSERT_EQUAL_INT64(VELO_FSLANG_CLOSED, velo_fslang_sync(f));
}

void
test_close_checked_reports_the_latch_and_closes(void)
{
    struct velo_lang_file *f = lt_failing_writer();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "a", 1));
    TEST_ASSERT_TRUE(velo_fslang_close_checked(f) >= VELO_ERROR_FILE_OPEN);
    TEST_ASSERT_TRUE(f->closed);
    TEST_ASSERT_EQUAL_INT64(0, velo_fslang_close_checked(f));
}

void
test_close_checked_of_a_clean_file_answers_nothing(void)
{
    struct velo_lang_file *f = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(f, LT_PATH, VELO_LANG_OPEN_WRITE, 0644));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "ok\n", 3));
    TEST_ASSERT_EQUAL_INT64(0, velo_fslang_sync(f));
    TEST_ASSERT_EQUAL_INT64(0, velo_fslang_close_checked(f));
    FILE *in = fopen(LT_PATH, "rb");
    TEST_ASSERT_NOT_NULL(in);
    char buf[8] = {0};
    TEST_ASSERT_EQUAL_size_t(3, fread(buf, 1, sizeof buf, in));
    fclose(in);
    TEST_ASSERT_EQUAL_STRING("ok\n", buf);
}

void
test_a_bound_descriptor_does_not_latch(void)
{
    struct velo_lang_file *r = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(r, LT_PATH, VELO_LANG_OPEN_WRITE, 0644));
    struct velo_lang_file *g = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(g, LT_PATH, VELO_LANG_OPEN_READ, 0));
    /* A descriptor bound as stdin() is: a failed write still fails. */
    struct velo_lang_file *b = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_bind_fd(b, g->reader.fd));
    TEST_ASSERT_FALSE(b->latches);
    b->write_mode = true;
    b->writer.fd = g->reader.fd;
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS,
                          velo_lang_file_write_blocking(b, "a", 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, b->write_error);
    b->writer.fd = -1; /* g owns it */
    b->write_mode = false;
}

#if defined(__linux__)
/* A full disk answers NO_SPACE, the code fs.error_kind names. */
void
test_a_full_disk_latches_no_space(void)
{
    struct velo_lang_file *f = velo_lang_file_new(&g_pool);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_file_open_as(f, "/dev/full", VELO_LANG_OPEN_WRITE, 0644));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_file_write_blocking(f, "x", 1));
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_FILE_NO_SPACE,
                            velo_fslang_close_checked(f));
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_failed_write_latches_and_the_next_is_dropped);
    RUN_TEST(test_the_step_write_latches_too);
    RUN_TEST(test_the_offloaded_drain_latches);
    RUN_TEST(test_close_faults_once_for_an_unconsumed_latch);
    RUN_TEST(test_close_of_a_clean_file_does_not_fault);
    RUN_TEST(test_sync_reports_the_latch_once);
    RUN_TEST(test_close_checked_reports_the_latch_and_closes);
    RUN_TEST(test_close_checked_of_a_clean_file_answers_nothing);
    RUN_TEST(test_a_bound_descriptor_does_not_latch);
#if defined(__linux__)
    RUN_TEST(test_a_full_disk_latches_no_space);
#endif
    return UNITY_END();
}
