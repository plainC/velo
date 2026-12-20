/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_session_env.c
 * @brief A session's environment table (velo/session.h, session_env.c): the
 *        startup copy, set/get/unset/clear, a new session's copy diverging,
 *        name order, and a change storm on eight threads beside getaddrinfo
 *        (the libc reader a moving `environ` would break; tools/tsan_cores.sh
 *        runs this binary under TSan).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <netdb.h>
#include <sys/socket.h>
#endif

#include "velo/core/thread.h"
#include "velo/session.h"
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

/* @p name's value in @p s, or "<unset>"; into @p out. */
static const char *
value_of(velo_session_t *s, const char *name, char *out, size_t cap)
{
    char *v = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_getenv(s, name, &v));
    snprintf(out, cap, "%s", v != NULL ? v : "<unset>");
    free(v);
    return out;
}

/* The table starts as the process's; velo never writes libc's after. */
static void
test_the_startup_table_is_the_process_environment(void)
{
    char buf[8192];
    velo_session_env_init();
    TEST_ASSERT_NOT_NULL(getenv("PATH"));
    TEST_ASSERT_EQUAL_STRING(getenv("PATH"),
                             value_of(NULL, "PATH", buf, sizeof buf));
    TEST_ASSERT_FALSE(velo_session_env_changed(NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_session_setenv(NULL, "VELO_SESSION_ENV_NEW", ""));
    TEST_ASSERT_TRUE(velo_session_env_changed(NULL));
    TEST_ASSERT_EQUAL_STRING(
        "", value_of(NULL, "VELO_SESSION_ENV_NEW", buf, sizeof buf));
    TEST_ASSERT_NULL(getenv("VELO_SESSION_ENV_NEW"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_unsetenv(NULL, "VELO_SESSION_ENV_NEW"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_unsetenv(NULL, "VELO_SESSION_ENV_NEW"));
    TEST_ASSERT_EQUAL_STRING(
        "<unset>", value_of(NULL, "VELO_SESSION_ENV_NEW", buf, sizeof buf));
}

static void
test_a_refused_name_changes_nothing(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_session_setenv(NULL, "", "x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_session_setenv(NULL, "A=B", "x"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_session_unsetenv(NULL, "A=B"));
    char *v = (char *)"sentinel";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_getenv(NULL, "A=B", &v));
    TEST_ASSERT_NULL(v);
}

/* A new session copies its parent's table; each then changes alone; a
 * cleared one is empty; environ() is in name order. */
static void
test_a_new_session_copies_then_diverges(void)
{
    char buf[256];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_setenv(NULL, "VELO_SE_A", "outer"));
    velo_session_t *s = velo_session_create(NULL);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_STRING("outer",
                             value_of(s, "VELO_SE_A", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_setenv(s, "VELO_SE_A", "inner"));
    TEST_ASSERT_EQUAL_STRING("inner",
                             value_of(s, "VELO_SE_A", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("outer",
                             value_of(NULL, "VELO_SE_A", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_clearenv(s));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_setenv(s, "B", "2"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_setenv(s, "C", "3"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_setenv(s, "A", "1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_setenv(s, "B", "two"));
    char *blob = NULL;
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_session_environ(s, &blob, &len));
    TEST_ASSERT_TRUE(velo_session_env_changed(s));
    TEST_ASSERT_EQUAL_size_t(sizeof("A=1\0B=two\0C=3"), len);
    TEST_ASSERT_EQUAL_MEMORY("A=1\0B=two\0C=3", blob, len);
    free(blob);
    velo_session_release(s);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_unsetenv(NULL, "VELO_SE_A"));
}

#if defined(_WIN32)
/* Windows names compare as the platform's do. */
static void
test_names_fold_case_on_windows(void)
{
    char buf[64];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_setenv(NULL, "Velo_Se_Case", "1"));
    TEST_ASSERT_EQUAL_STRING("1",
                             value_of(NULL, "VELO_SE_CASE", buf, sizeof buf));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_session_unsetenv(NULL, "velo_se_case"));
    TEST_ASSERT_EQUAL_STRING("<unset>",
                             value_of(NULL, "Velo_Se_Case", buf, sizeof buf));
}
#endif

typedef struct {
    velo_session_t *session;
    int id;
    atomic_int *bad;
} storm_arg_t;

/* Sets, reads back and unsets its own names on a shared session, and lets
 * libc read the process environment (getaddrinfo reads it) meanwhile. */
static void *
storm_main(void *arg)
{
    storm_arg_t *a = arg;
    char name[32];
    char want[32];
    for (int i = 0; i < 400; i++) {
        snprintf(name, sizeof name, "VELO_STORM_%d_%d", a->id, i % 7);
        snprintf(want, sizeof want, "%d", i);
        if (velo_session_setenv(a->session, name, want) != VELO_SUCCESS) {
            atomic_fetch_add(a->bad, 1);
        }
        char *v = NULL;
        if (velo_session_getenv(a->session, name, &v) != VELO_SUCCESS ||
            v == NULL || strcmp(v, want) != 0) {
            atomic_fetch_add(a->bad, 1);
        }
        free(v);
        if (i % 3 == 0) {
            (void)velo_session_unsetenv(a->session, name);
        }
#if !defined(_WIN32)
        if (i % 50 == 0) {
            struct addrinfo hints;
            struct addrinfo *res = NULL;
            memset(&hints, 0, sizeof hints);
            hints.ai_family = AF_INET;
            hints.ai_flags = AI_NUMERICHOST;
            if (getaddrinfo("127.0.0.1", NULL, &hints, &res) == 0) {
                freeaddrinfo(res);
            }
        }
#endif
    }
    return NULL;
}

/* Eight threads on one session: every write lands (none lost to a racing
 * swap), every read sees its own. */
static void
test_a_change_storm_on_eight_threads(void)
{
    velo_session_t *s = velo_session_create(NULL);
    atomic_int bad;
    atomic_init(&bad, 0);
    storm_arg_t args[8];
    velo_thread_t th[8];
    for (int i = 0; i < 8; i++) {
        args[i] = (storm_arg_t){s, i, &bad};
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[i], storm_main, &args[i]));
    }
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&bad));
    char buf[32];
    /* 399 % 7 = 0 last wrote "399"; 399 % 3 == 0 unset it after. */
    TEST_ASSERT_EQUAL_STRING("<unset>",
                             value_of(s, "VELO_STORM_3_0", buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("398",
                             value_of(s, "VELO_STORM_3_6", buf, sizeof buf));
    velo_session_release(s);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_startup_table_is_the_process_environment);
    RUN_TEST(test_a_refused_name_changes_nothing);
    RUN_TEST(test_a_new_session_copies_then_diverges);
#if defined(_WIN32)
    RUN_TEST(test_names_fold_case_on_windows);
#endif
    RUN_TEST(test_a_change_storm_on_eight_threads);
    return UNITY_END();
}
