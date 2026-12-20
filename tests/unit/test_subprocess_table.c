/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_subprocess_table.c
 * @brief The host side of `subprocess`. Its own binary: the sandbox case needs
 *        a process that has opened no file yet.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "velo/launcher.h"
#include "velo/subprocess.h"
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

static void
test_ids_are_reused_and_unknown_ones_refused(void)
{
    int64_t a = velo_subprocess_new();
    int64_t b = velo_subprocess_new();
    TEST_ASSERT_NOT_EQUAL(a, b);
    velo_subprocess_free(a);
    int64_t a2 = velo_subprocess_new();
    TEST_ASSERT_NOT_EQUAL(a, a2); /* the slot is reused, the id is not */
    /* The freed id is stale: it neither reaches the new owner of its slot nor
     * frees it. */
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_arg(a, "x"));
    TEST_ASSERT_EQUAL_INT(-1, velo_subprocess_take(a, 0));
    velo_subprocess_free(a);
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(a2, "x"));
    velo_subprocess_free(a2);
    velo_subprocess_free(b);
    velo_subprocess_free(-1);
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_arg(99, "x"));
    TEST_ASSERT_EQUAL_INT(-1, velo_subprocess_take(99, 0));
}

static void
test_an_empty_spawn_is_refused(void)
{
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_NOT_EQUAL(0, velo_subprocess_start(id, 0));
    velo_subprocess_free(id);
}

/* An entry needs a name and an `=`; a refused one leaves the spawn usable. */
static void
test_an_environment_entry_is_checked(void)
{
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_env(id, "=x"));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_env(id, "x"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_env(id, ""));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_env(id, "A=b=c"));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_env(99, "A=b"));
    velo_subprocess_free(id);
}

/* A change names a variable: not empty, no `=`; a value is any string. A
 * refused one leaves the spawn usable, and a dead id refuses every change. */
static void
test_an_environment_change_is_checked(void)
{
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_setenv(id, "", "x"));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_setenv(id, "A=B", "x"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_setenv(id, "A", "b=c"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_setenv(id, "E", ""));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_unsetenv(id, ""));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_unsetenv(id, "A=B"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_unsetenv(id, "A"));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_clear_env(id));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_setenv(99, "A", "b"));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_unsetenv(99, "A"));
    TEST_ASSERT_EQUAL_INT64(EINVAL, velo_subprocess_clear_env(99));
    velo_subprocess_free(id);
}

/* The launcher's limit holds for the changes as they are given. */
static void
test_an_environment_change_past_the_limit_is_refused(void)
{
    static char big[VELO_LAUNCHER_MAX_ENV_BYTES];
    memset(big, 'v', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(E2BIG, velo_subprocess_setenv(id, "B", big));
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_setenv(id, "B", "small"));
    velo_subprocess_free(id);
    /* A whole environment has the same limit, past the arguments' 65000. */
    static char entry[70000];
    memset(entry, 'v', sizeof entry - 1);
    entry[0] = 'W';
    entry[1] = '=';
    entry[sizeof entry - 1] = '\0';
    id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_env(id, entry));
    velo_subprocess_free(id);
}

#if !defined(_WIN32)
/* Under the root no directory is opened at all: the child would walk out of
 * it. (The root variable is set by the first test and stays.) */
static void
test_a_working_directory_is_refused_under_the_root(void)
{
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_FILE_DENIED,
                            velo_subprocess_cwd(id, "."));
    velo_subprocess_free(id);
}
#endif

static void
test_error_codes(void)
{
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_SUBPROCESS_NOT_FOUND,
                            velo_subprocess_code(ENOENT));
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_FILE_DENIED,
                            velo_subprocess_code(EACCES));
    TEST_ASSERT_EQUAL_INT64(VELO_ERROR_SUBPROCESS_START,
                            velo_subprocess_code(EINVAL));
}

#if !defined(_WIN32)
/* No open has run, so nothing but the start itself can read the variable: a
 * compiled program's first act may be a spawn. It must run first: the check
 * happens once. */
static void
test_the_root_variable_refuses_a_first_spawn(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_FILE_ROOT", ".", 1));
    int64_t id = velo_subprocess_new();
    TEST_ASSERT_EQUAL_INT64(0, velo_subprocess_arg(id, "true"));
    TEST_ASSERT_EQUAL_INT64(EACCES, velo_subprocess_start(id, 0));
    velo_subprocess_free(id);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
#if !defined(_WIN32)
    RUN_TEST(test_the_root_variable_refuses_a_first_spawn);
#endif
    RUN_TEST(test_ids_are_reused_and_unknown_ones_refused);
    RUN_TEST(test_an_empty_spawn_is_refused);
    RUN_TEST(test_an_environment_entry_is_checked);
    RUN_TEST(test_an_environment_change_is_checked);
    RUN_TEST(test_an_environment_change_past_the_limit_is_refused);
#if !defined(_WIN32)
    RUN_TEST(test_a_working_directory_is_refused_under_the_root);
#endif
    RUN_TEST(test_error_codes);
    return UNITY_END();
}
