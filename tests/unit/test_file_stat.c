/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_file_stat.c
 * @brief `velo_file_stat` — the two-armed seam under the `path` module.
 *
 * The language-level parity case cannot cover this: both backends reach the
 * SAME C here, so a wrong answer is wrong identically on each side and their
 * diff stays silent. That is the same blindness `@native` introduced in gitea
 * issue #12, and the same answer — absolute assertions at the C level.
 *
 * Every path is RELATIVE and created by the test. Windows has no `/tmp`, so a
 * hardcoded absolute path would fail there while passing here; writing into the
 * CWD and removing it afterwards is the shape that works on both (the rule
 * CLAUDE.md records after issue #54).
 */

#include <stdio.h>
#include <string.h>

#include "velo/file.h"

#include "unity.h"

#define PROBE_FILE "velo_stat_probe.tmp"
#define PROBE_DIR "."

void
setUp(void)
{
    (void)remove(PROBE_FILE);
}

void
tearDown(void)
{
    (void)remove(PROBE_FILE);
}

static void
write_probe(const char *bytes)
{
    FILE *f = fopen(PROBE_FILE, "wb");
    TEST_ASSERT_NOT_NULL(f);
    if (bytes[0] != '\0') {
        TEST_ASSERT_EQUAL_size_t(strlen(bytes),
                                 fwrite(bytes, 1, strlen(bytes), f));
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

/* A MISSING path is an ANSWER, not an error — the property the whole velo API
 * rests on, since it is what makes exists()/size() infallible. */
void
test_missing_path_is_success_with_exists_false(void)
{
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat("velo_no_such_thing.tmp", &i));
    TEST_ASSERT_FALSE(i.exists);
    TEST_ASSERT_FALSE(i.is_file);
    TEST_ASSERT_FALSE(i.is_dir);
    TEST_ASSERT_EQUAL_INT64(0, i.size);
}

void
test_regular_file_is_file_with_size(void)
{
    write_probe("0123456789");
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(PROBE_FILE, &i));
    TEST_ASSERT_TRUE(i.exists);
    TEST_ASSERT_TRUE(i.is_file);
    TEST_ASSERT_FALSE(i.is_dir);
    TEST_ASSERT_EQUAL_INT64(10, i.size);
}

/* An EMPTY file exists and is a file — size 0 does not mean absent, which is
 * exactly the distinction velo's size() cannot make and documents. */
void
test_empty_file_exists_with_zero_size(void)
{
    write_probe("");
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(PROBE_FILE, &i));
    TEST_ASSERT_TRUE(i.exists);
    TEST_ASSERT_TRUE(i.is_file);
    TEST_ASSERT_EQUAL_INT64(0, i.size);
}

void
test_directory_is_dir_not_file(void)
{
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(PROBE_DIR, &i));
    TEST_ASSERT_TRUE(i.exists);
    TEST_ASSERT_TRUE(i.is_dir);
    TEST_ASSERT_FALSE(i.is_file);
    TEST_ASSERT_EQUAL_INT64(0, i.size);
}

/* A TRAILING SEPARATOR on a directory: POSIX's stat accepts it, Windows'
 * _stat64 rejects it with EINVAL, so the Windows arm strips it. Without that a
 * directory would report exists=false purely because the caller wrote a
 * separator the other platform tolerates — a divergence with no diagnostic. */
void
test_directory_with_trailing_separator(void)
{
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat("./", &i));
    TEST_ASSERT_TRUE(i.exists);
    TEST_ASSERT_TRUE(i.is_dir);
}

/* A TRAILING SEPARATOR ASSERTS "directory". POSIX enforces it (stat("file/")
 * is ENOTDIR); Windows' _stat64 would happily answer for the file after the
 * arm strips the separator, so the arm re-imposes the rule. Without that, one
 * path reported a 10-byte regular file on Windows and nothing on Linux — a
 * silent divergence reachable from velo through the verbatim `Path(...)`
 * constructor. This passes on POSIX for free, which is exactly what makes it a
 * one-platform pin worth having. */
void
test_trailing_separator_on_a_file_is_not_found(void)
{
    write_probe("0123456789");
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(PROBE_FILE "/", &i));
    TEST_ASSERT_FALSE(i.exists);
    TEST_ASSERT_FALSE(i.is_file);
    TEST_ASSERT_EQUAL_INT64(0, i.size);
}

/* An over-long path answers "does not exist" rather than erroring, and does so
 * on BOTH arms — one public API must not return two different codes for one
 * input depending on the platform. */
void
test_over_long_path_reports_absent(void)
{
    char big[VELO_FILE_PATH_MAX + 64];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_stat(big, &i));
    TEST_ASSERT_FALSE(i.exists);
}

void
test_null_arguments_are_rejected(void)
{
    velo_file_info_t i;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_stat(NULL, &i));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_file_stat(PROBE_DIR, NULL));
}

/* The out-struct is zeroed BEFORE the query, so a caller that ignores the
 * return code reads "does not exist" rather than uninitialised memory. */
void
test_out_is_zeroed_even_on_rejection(void)
{
    velo_file_info_t i;
    i.exists = true;
    i.is_dir = true;
    i.is_file = true;
    i.size = 12345;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_file_stat("velo_no_such_thing.tmp", &i));
    TEST_ASSERT_FALSE(i.exists);
    TEST_ASSERT_EQUAL_INT64(0, i.size);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_missing_path_is_success_with_exists_false);
    RUN_TEST(test_regular_file_is_file_with_size);
    RUN_TEST(test_empty_file_exists_with_zero_size);
    RUN_TEST(test_directory_is_dir_not_file);
    RUN_TEST(test_directory_with_trailing_separator);
    RUN_TEST(test_trailing_separator_on_a_file_is_not_found);
    RUN_TEST(test_over_long_path_reports_absent);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_out_is_zeroed_even_on_rejection);

    return UNITY_END();
}
