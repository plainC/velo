/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_log.c
 * @brief Unit tests for the diagnostic logging framework.
 *
 * Tests cover: NULL-stream safety, message content and format, level
 * filtering via the VELO_LOG macro, per-severity convenience macros,
 * and velo_log_cleanup behaviour.
 *
 * Output is captured into a heap-allocated memory buffer via fmemopen
 * so no files are created on disk.
 */

#include <stdio.h>
#include <string.h>

#include "velo/utils/log.c"

#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                   */
/* ========================================================================== */

#define BUF_SIZE 1024
static char g_buf[BUF_SIZE];

#define MAX_MOCK_MESSAGES 16
#define MAX_MOCK_MSG_LEN 512

typedef struct {
    int priority;
    char msg[MAX_MOCK_MSG_LEN];
} mock_log_entry_t;

static mock_log_entry_t g_mock_entries[MAX_MOCK_MESSAGES];
static size_t g_mock_entry_count = 0;

static void
mock_syslog_sink(int priority, const char *msg)
{
    if (g_mock_entry_count < MAX_MOCK_MESSAGES) {
        g_mock_entries[g_mock_entry_count].priority = priority;
        strncpy(g_mock_entries[g_mock_entry_count].msg, msg,
                MAX_MOCK_MSG_LEN - 1);
        g_mock_entries[g_mock_entry_count].msg[MAX_MOCK_MSG_LEN - 1] = '\0';
        g_mock_entry_count++;
    }
}

static void
reset_mock_syslog(void)
{
    g_mock_entry_count = 0;
    memset(g_mock_entries, 0, sizeof(g_mock_entries));
}

/* Open a fresh memory stream and reset the capture buffer. */
static FILE *
open_capture(void)
{
    memset(g_buf, 0, BUF_SIZE);
    return fmemopen(g_buf, BUF_SIZE - 1, "w");
}

/* ========================================================================== */
/* setUp / tearDown — restore globals between tests                          */
/* ========================================================================== */

void
setUp(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    g_velo_log_stream = NULL;
}

void
tearDown(void)
{
    velo_log_set_syslog_sink_for_testing(NULL);
    velo_log_cleanup();
    if (g_velo_log_stream && g_velo_log_stream != stdout &&
        g_velo_log_stream != stderr) {
        fclose(g_velo_log_stream);
    }
    g_velo_log_stream = NULL;
    g_velo_log_level = VELO_LOG_LEVEL_INFO;
}

/* ========================================================================== */
/* velo_log_output — NULL stream                                             */
/* ========================================================================== */

void
test_log_output_null_stream_does_not_crash(void)
{
    g_velo_log_stream = NULL;
    velo_log_output("INFO", "file.c", 1, "hello");
    /* If we reach here, no crash occurred */
    TEST_PASS();
}

/* ========================================================================== */
/* velo_log_output — content checks                                         */
/* ========================================================================== */

void
test_log_output_contains_prefix(void)
{
    g_velo_log_stream = open_capture();
    velo_log_output("WARN", "foo.c", 42, "msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "WARN"));
}

void
test_log_output_contains_file_and_line(void)
{
    g_velo_log_stream = open_capture();
    velo_log_output("INFO", "bar.c", 99, "msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "bar.c"));
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "99"));
}

void
test_log_output_contains_message(void)
{
    g_velo_log_stream = open_capture();
    velo_log_output("INFO", "x.c", 1, "hello world");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "hello world"));
}

void
test_log_output_format_args(void)
{
    g_velo_log_stream = open_capture();
    velo_log_output("INFO", "x.c", 1, "val=%d", 42);
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "val=42"));
}

void
test_log_output_ends_with_newline(void)
{
    g_velo_log_stream = open_capture();
    velo_log_output("INFO", "x.c", 1, "msg");
    fflush(g_velo_log_stream);
    size_t len = strlen(g_buf);
    TEST_ASSERT_GREATER_THAN(0, len);
    TEST_ASSERT_EQUAL_CHAR('\n', g_buf[len - 1]);
}

void
test_log_output_long_line_is_whole(void)
{
    /* gitea #469: a line past the 1024-byte stack buffer takes the heap path;
     * messages around the boundary and well past it come out whole, once,
     * with a single trailing newline. */
    static char big[8192];
    static char msg[4096];
    const size_t lens[] = {900, 980, 1000, 1010, 1024, 1100, 3000};
    for (size_t i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        memset(big, 0, sizeof big);
        memset(msg, 'a', lens[i]);
        msg[lens[i]] = '\0';
        g_velo_log_stream = fmemopen(big, sizeof big - 1, "w");
        TEST_ASSERT_NOT_NULL(g_velo_log_stream);
        velo_log_output("INFO", "x.c", 1, "%s", msg);
        fclose(g_velo_log_stream);
        g_velo_log_stream = NULL;
        size_t len = strlen(big);
        TEST_ASSERT_EQUAL_CHAR('\n', big[len - 1]);
        TEST_ASSERT_EQUAL_CHAR('a', big[len - 2]);
        TEST_ASSERT_NOT_NULL(strstr(big, msg));
        TEST_ASSERT_EQUAL_UINT(lens[i],
                               len - 1 - (size_t)(strstr(big, msg) - big));
    }
}

/* ========================================================================== */
/* VELO_LOG macro — level filtering                                         */
/* ========================================================================== */

void
test_velo_log_passes_when_level_matches(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_WARNING;
    g_velo_log_stream = open_capture();
    VELO_LOG(VELO_LOG_LEVEL_WARNING, "WARN", "should appear");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "should appear"));
}

void
test_velo_log_passes_when_level_above_threshold(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_WARNING;
    g_velo_log_stream = open_capture();
    VELO_LOG(VELO_LOG_LEVEL_ERROR, "ERROR", "should appear");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "should appear"));
}

void
test_velo_log_suppressed_when_level_below_threshold(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_WARNING;
    g_velo_log_stream = open_capture();
    VELO_LOG(VELO_LOG_LEVEL_DEBUG, "DEBUG", "should not appear");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NULL(strstr(g_buf, "should not appear"));
}

void
test_velo_log_info_suppressed_below_warning(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_WARNING;
    g_velo_log_stream = open_capture();
    VELO_INFO("should not appear");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NULL(strstr(g_buf, "should not appear"));
}

/* ========================================================================== */
/* Per-severity macros — prefix labels                                       */
/* ========================================================================== */

void
test_velo_debug_writes_debug_prefix(void)
{
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    g_velo_log_stream = open_capture();
    VELO_DEBUG("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "DEBUG"));
}

void
test_velo_info_writes_info_prefix(void)
{
    g_velo_log_stream = open_capture();
    VELO_INFO("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "INFO"));
}

void
test_velo_warning_writes_warn_prefix(void)
{
    g_velo_log_stream = open_capture();
    VELO_WARNING("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "WARN"));
}

void
test_velo_error_writes_error_prefix(void)
{
    g_velo_log_stream = open_capture();
    VELO_ERROR("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "ERROR"));
}

void
test_velo_critical_writes_crit_prefix(void)
{
    g_velo_log_stream = open_capture();
    VELO_CRITICAL("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "CRIT"));
}

void
test_velo_fatal_writes_fatal_prefix(void)
{
    g_velo_log_stream = open_capture();
    VELO_FATAL("msg");
    fflush(g_velo_log_stream);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "FATAL"));
}

/* ========================================================================== */
/* velo_log_cleanup                                                          */
/* ========================================================================== */

void
test_log_cleanup_sets_stream_to_null(void)
{
    g_velo_log_stream = open_capture();
    velo_log_cleanup();
    TEST_ASSERT_NULL(g_velo_log_stream);
}

void
test_log_cleanup_null_stream_does_not_crash(void)
{
    g_velo_log_stream = NULL;
    velo_log_cleanup();
    TEST_PASS();
}

void
test_log_cleanup_does_not_close_stderr(void)
{
    g_velo_log_stream = stderr;
    velo_log_cleanup();
    TEST_ASSERT_NULL(g_velo_log_stream);
    /* stderr must still be open — no error state */
    TEST_ASSERT_EQUAL_INT(0, ferror(stderr));
}

/* ========================================================================== */
/* Syslog redirection                                                        */
/* ========================================================================== */

void
test_syslog_redirects_raw_stderr(void)
{
    reset_mock_syslog();
    velo_log_set_syslog_sink_for_testing(mock_syslog_sink);

    TEST_ASSERT_TRUE(velo_log_enable_syslog());
    TEST_ASSERT_TRUE(velo_log_is_syslog_enabled());

    fprintf(stderr, "direct test error\n");
    fflush(stderr);

    velo_log_cleanup();

    TEST_ASSERT_FALSE(velo_log_is_syslog_enabled());
    TEST_ASSERT_EQUAL_UINT(1, g_mock_entry_count);
    TEST_ASSERT_EQUAL_INT(LOG_ERR, g_mock_entries[0].priority);
    TEST_ASSERT_EQUAL_STRING("direct test error", g_mock_entries[0].msg);
}

void
test_syslog_structured_log_mapping(void)
{
    reset_mock_syslog();
    velo_log_set_syslog_sink_for_testing(mock_syslog_sink);

    TEST_ASSERT_TRUE(velo_log_enable_syslog());
    g_velo_log_level = VELO_LOG_LEVEL_DEBUG;
    g_velo_log_stream = stderr;

    VELO_DEBUG("debug message");
    VELO_INFO("info message");
    VELO_WARNING("warn message");
    VELO_ERROR("error message");
    VELO_CRITICAL("crit message");
    VELO_FATAL("fatal message");

    velo_log_cleanup();

    TEST_ASSERT_EQUAL_UINT(6, g_mock_entry_count);
    TEST_ASSERT_EQUAL_INT(LOG_DEBUG, g_mock_entries[0].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[0].msg, "debug message"));

    TEST_ASSERT_EQUAL_INT(LOG_INFO, g_mock_entries[1].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[1].msg, "info message"));

    TEST_ASSERT_EQUAL_INT(LOG_WARNING, g_mock_entries[2].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[2].msg, "warn message"));

    TEST_ASSERT_EQUAL_INT(LOG_ERR, g_mock_entries[3].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[3].msg, "error message"));

    TEST_ASSERT_EQUAL_INT(LOG_CRIT, g_mock_entries[4].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[4].msg, "crit message"));

    TEST_ASSERT_EQUAL_INT(LOG_ALERT, g_mock_entries[5].priority);
    TEST_ASSERT_NOT_NULL(strstr(g_mock_entries[5].msg, "fatal message"));
}

void
test_syslog_multiline_stderr(void)
{
    reset_mock_syslog();
    velo_log_set_syslog_sink_for_testing(mock_syslog_sink);

    TEST_ASSERT_TRUE(velo_log_enable_syslog());

    fprintf(stderr, "line 1\nline 2\nline 3\n");
    fflush(stderr);

    velo_log_cleanup();

    TEST_ASSERT_EQUAL_UINT(3, g_mock_entry_count);
    TEST_ASSERT_EQUAL_STRING("line 1", g_mock_entries[0].msg);
    TEST_ASSERT_EQUAL_STRING("line 2", g_mock_entries[1].msg);
    TEST_ASSERT_EQUAL_STRING("line 3", g_mock_entries[2].msg);
}

void
test_syslog_enable_is_idempotent(void)
{
    reset_mock_syslog();
    velo_log_set_syslog_sink_for_testing(mock_syslog_sink);

    TEST_ASSERT_TRUE(velo_log_enable_syslog());
    TEST_ASSERT_TRUE(velo_log_enable_syslog());
    TEST_ASSERT_TRUE(velo_log_is_syslog_enabled());

    velo_log_cleanup();
    TEST_ASSERT_FALSE(velo_log_is_syslog_enabled());
}

void
test_syslog_destination_selection(void)
{
    reset_mock_syslog();
    velo_log_set_syslog_sink_for_testing(mock_syslog_sink);

    velo_log_set_destination("syslog");
    TEST_ASSERT_TRUE(velo_log_is_syslog_enabled());
    TEST_ASSERT_EQUAL_PTR(stderr, g_velo_log_stream);

    velo_log_cleanup();
    TEST_ASSERT_FALSE(velo_log_is_syslog_enabled());
}

/* ========================================================================== */
/* The hold (a full-screen program's terminal, gitea #1362)                  */
/* ========================================================================== */

void
test_log_hold_keeps_lines_until_it_ends(void)
{
    g_velo_log_stream = open_capture();
    TEST_ASSERT_FALSE(velo_log_hold_begin(0));
    TEST_ASSERT_TRUE(velo_log_hold_begin(VELO_LOG_HOLD_MAX));
    TEST_ASSERT_FALSE(velo_log_hold_begin(VELO_LOG_HOLD_MAX));
    VELO_WARNING("first held");
    VELO_ERROR("second held");
    fflush(g_velo_log_stream);
    TEST_ASSERT_EQUAL_STRING("", g_buf);
    velo_log_hold_end();
    VELO_WARNING("written");
    velo_log_hold_end(); /* not holding: nothing */
    fflush(g_velo_log_stream);
    const char *a = strstr(g_buf, "[WARN] ");
    const char *b = strstr(g_buf, "[ERROR] ");
    const char *c = strstr(g_buf, "written\n");
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(strstr(a, "first held\n"));
    TEST_ASSERT_TRUE(a < b && b < c);
    TEST_ASSERT_NULL(strstr(g_buf, "dropped"));
}

void
test_log_hold_drops_the_oldest_lines_and_counts_them(void)
{
    g_velo_log_stream = open_capture();
    /* Ten lines of one length L ("[<time>] [WARN] [x.c:1] line N\n"); 200
     * bytes keep the last 200 / L of them. */
    TEST_ASSERT_TRUE(velo_log_hold_begin(200));
    for (int i = 0; i < 10; i++) {
        velo_log_output("WARN", "x.c", 1, "line %d", i);
    }
    velo_log_hold_end();
    fflush(g_velo_log_stream);
    const char *first = strchr(g_buf, '\n');
    TEST_ASSERT_NOT_NULL(first);
    const char *kept = first + 1;
    size_t len = (size_t)(strchr(kept, '\n') - kept) + 1;
    int keep = (int)(200 / len);
    char want[96];
    (void)snprintf(want, sizeof want,
                   "velo: %d log line(s) dropped while the terminal was held\n",
                   10 - keep);
    TEST_ASSERT_EQUAL_UINT(strlen(want), (size_t)(kept - g_buf));
    TEST_ASSERT_EQUAL_INT(0, strncmp(g_buf, want, strlen(want)));
    TEST_ASSERT_EQUAL_UINT(len * (size_t)keep, strlen(kept));
    char name[16];
    (void)snprintf(name, sizeof name, "line %d\n", 10 - keep - 1);
    TEST_ASSERT_NULL(strstr(g_buf, name));
    (void)snprintf(name, sizeof name, "line %d\n", 10 - keep);
    TEST_ASSERT_NOT_NULL(strstr(g_buf, name));
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "line 9\n"));
}

void
test_log_hold_cuts_a_line_longer_than_itself(void)
{
    g_velo_log_stream = open_capture();
    TEST_ASSERT_TRUE(velo_log_hold_begin(16));
    velo_log_output("WARN", "x.c", 1, "a long message");
    velo_log_hold_end();
    fflush(g_velo_log_stream);
    TEST_ASSERT_EQUAL_UINT(16, strlen(g_buf));
    TEST_ASSERT_EQUAL_CHAR('[', g_buf[0]);
    TEST_ASSERT_EQUAL_CHAR('\n', g_buf[15]);
}

void
test_log_hold_writes_a_line_for_another_stream_at_once(void)
{
    g_velo_log_stream = open_capture();
    FILE *held = g_velo_log_stream;
    static char other_buf[256];
    memset(other_buf, 0, sizeof other_buf);
    FILE *other = fmemopen(other_buf, sizeof other_buf - 1, "w");
    TEST_ASSERT_NOT_NULL(other);
    TEST_ASSERT_TRUE(velo_log_hold_begin(VELO_LOG_HOLD_MAX));
    g_velo_log_stream = other;
    VELO_WARNING("to the other");
    fflush(other);
    TEST_ASSERT_NOT_NULL(strstr(other_buf, "to the other\n"));
    g_velo_log_stream = held;
    velo_log_hold_end();
    fclose(other);
    fflush(held);
    TEST_ASSERT_EQUAL_STRING("", g_buf);
}

void
test_log_hold_bounded_end_gives_up_on_a_taken_lock(void)
{
    g_velo_log_stream = open_capture();
    TEST_ASSERT_TRUE(velo_log_hold_begin(VELO_LOG_HOLD_MAX));
    VELO_WARNING("kept");
    /* A signal stopped the thread appending: the lock is never let go. */
    TEST_ASSERT_FALSE(atomic_flag_test_and_set(&g_hold_lock));
    velo_log_hold_end_bounded();
    TEST_ASSERT_TRUE(atomic_load(&g_holding));
    atomic_flag_clear(&g_hold_lock);
    fflush(g_velo_log_stream);
    TEST_ASSERT_EQUAL_STRING("", g_buf);
    velo_log_hold_end_bounded();
    fflush(g_velo_log_stream);
    TEST_ASSERT_FALSE(atomic_load(&g_holding));
    TEST_ASSERT_NOT_NULL(strstr(g_buf, "kept\n"));
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_log_output_null_stream_does_not_crash);
    RUN_TEST(test_log_output_contains_prefix);
    RUN_TEST(test_log_output_contains_file_and_line);
    RUN_TEST(test_log_output_contains_message);
    RUN_TEST(test_log_output_format_args);
    RUN_TEST(test_log_output_ends_with_newline);
    RUN_TEST(test_log_output_long_line_is_whole);
    RUN_TEST(test_log_hold_keeps_lines_until_it_ends);
    RUN_TEST(test_log_hold_drops_the_oldest_lines_and_counts_them);
    RUN_TEST(test_log_hold_cuts_a_line_longer_than_itself);
    RUN_TEST(test_log_hold_writes_a_line_for_another_stream_at_once);
    RUN_TEST(test_log_hold_bounded_end_gives_up_on_a_taken_lock);

    RUN_TEST(test_velo_log_passes_when_level_matches);
    RUN_TEST(test_velo_log_passes_when_level_above_threshold);
    RUN_TEST(test_velo_log_suppressed_when_level_below_threshold);
    RUN_TEST(test_velo_log_info_suppressed_below_warning);

    RUN_TEST(test_velo_debug_writes_debug_prefix);
    RUN_TEST(test_velo_info_writes_info_prefix);
    RUN_TEST(test_velo_warning_writes_warn_prefix);
    RUN_TEST(test_velo_error_writes_error_prefix);
    RUN_TEST(test_velo_critical_writes_crit_prefix);
    RUN_TEST(test_velo_fatal_writes_fatal_prefix);

    RUN_TEST(test_log_cleanup_sets_stream_to_null);
    RUN_TEST(test_log_cleanup_null_stream_does_not_crash);
    RUN_TEST(test_log_cleanup_does_not_close_stderr);

    RUN_TEST(test_syslog_redirects_raw_stderr);
    RUN_TEST(test_syslog_structured_log_mapping);
    RUN_TEST(test_syslog_multiline_stderr);
    RUN_TEST(test_syslog_enable_is_idempotent);
    RUN_TEST(test_syslog_destination_selection);

    return UNITY_END();
}
