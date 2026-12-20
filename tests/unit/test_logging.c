/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_logging.c
 * @brief The `logging` channel of the log module (gitea #1452 L1,
 *        docs/logging-design.md sections 4-8): configuration, the format
 *        keys, levels, a file destination and many threads writing at once.
 *
 * Every case writes to a RELATIVE file in the cwd and reads it back (wine
 * resolves a relative path; the default stderr destination is pinned through
 * the language's system rows).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/utils/log.h"

#include "unity.h"

#define LOG_FILE "velo_test_logging.log"

void
setUp(void)
{
    velo_logging_reset();
    (void)remove(LOG_FILE);
}

void
tearDown(void)
{
    velo_logging_reset(); /* closes the file before it is removed */
    (void)remove(LOG_FILE);
}

/* The whole of LOG_FILE, NUL-terminated, in a static buffer the next call
 * reuses (the threaded cases write about 130 KB). */
static char g_text[1 << 18];

static char *
slurp(void)
{
    FILE *f = fopen(LOG_FILE, "rb");
    TEST_ASSERT_NOT_NULL(f);
    size_t got = fread(g_text, 1, sizeof g_text - 1, f);
    fclose(f);
    TEST_ASSERT_TRUE_MESSAGE(got < sizeof g_text - 1, "log file too big");
    g_text[got < sizeof g_text ? got : sizeof g_text - 1] = '\0';
    return g_text;
}

static void
configure_ok(int64_t level, const char *format, const char *mode, bool force)
{
    char err[256] = {0};
    TEST_ASSERT_TRUE_MESSAGE(
        velo_logging_configure(level, format, NULL, LOG_FILE, mode,
                               VELO_LOGGING_MAX_MESSAGE_DEFAULT, force, err,
                               sizeof err),
        err);
}

static void
record(int64_t level, const char *name, const char *msg)
{
    velo_logging_record(level, name, strlen(name), msg, strlen(msg));
}

/* velo's message writer ends a line CRLF on Windows; compare without CRs. */
static void
strip_cr(char *s)
{
    char *w = s;
    for (const char *r = s; *r != '\0'; r++) {
        if (*r != '\r') {
            *w++ = *r;
        }
    }
    *w = '\0';
}

static void
assert_file(const char *want)
{
    char *got = slurp();
    strip_cr(got);
    TEST_ASSERT_EQUAL_STRING(want, got);
}

/* Python's defaults: WARNING and above, `%(levelname)s:%(name)s:%(message)s`.
 */
void
test_default_format_and_level(void)
{
    configure_ok(VELO_LOGGING_UNSET, NULL, "a", false);
    record(VELO_LOGGING_DEBUG, "root", "d");
    record(VELO_LOGGING_INFO, "root", "i");
    record(VELO_LOGGING_WARNING, "root", "w");
    record(VELO_LOGGING_ERROR, "app", "e");
    record(VELO_LOGGING_CRITICAL, "app.db", "c");
    assert_file("WARNING:root:w\nERROR:app:e\nCRITICAL:app.db:c\n");
}

/* Every key, `-`, a width, `%(levelno)d`, `%%`, and a level with no name. */
void
test_format_keys(void)
{
    configure_ok(VELO_LOGGING_NOTSET,
                 "[%(levelname)-8s|%(levelno)3d|%(name)6s] %(message)s 100%%",
                 "a", false);
    record(VELO_LOGGING_INFO, "app", "hi");
    record(15, "x", "custom");
    record(VELO_LOGGING_NOTSET, "root", "zero");
    assert_file("[INFO    | 20|   app] hi 100%\n"
                "[Level 15| 15|     x] custom 100%\n"
                "[NOTSET  |  0|  root] zero 100%\n");
}

/* `%(asctime)s` is Python's `YYYY-MM-DD HH:MM:SS,mmm`. */
void
test_asctime_shape(void)
{
    configure_ok(VELO_LOGGING_UNSET, "%(asctime)s %(message)s", "a", false);
    record(VELO_LOGGING_WARNING, "root", "t");
    char *got = slurp();
    strip_cr(got);
    TEST_ASSERT_EQUAL_size_t(strlen("2026-11-21 16:58:40,123 t\n"),
                             strlen(got));
    static const char shape[] = "dddd-dd-dd dd:dd:dd,ddd t\n";
    for (size_t i = 0; i < sizeof shape - 1; i++) {
        if (shape[i] == 'd') {
            TEST_ASSERT_TRUE_MESSAGE(got[i] >= '0' && got[i] <= '9', got);
        } else {
            TEST_ASSERT_EQUAL_CHAR_MESSAGE(shape[i], got[i], got);
        }
    }
}

/* An unknown key, a malformed hole and a bad filemode fail and change
 * nothing: the next call still configures. */
void
test_bad_config_fails(void)
{
    static const struct {
        const char *format;
        const char *mode;
        const char *want;
    } rows[] = {
        {"%(lineno)d %(message)s", "a", "unknown format key 'lineno'"},
        {"%(message)", "a", "malformed format"},
        {"%(message", "a", "malformed format"},
        {"%d %(message)s", "a", "malformed format"},
        {"%(name)d", "a", "malformed format"},
        {"%(message).5s", "a", "malformed format"},
        {"%(message)s", "x", "filemode must be 'a' or 'w', not 'x'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char err[256] = {0};
        TEST_ASSERT_FALSE_MESSAGE(
            velo_logging_configure(VELO_LOGGING_UNSET, rows[i].format, NULL,
                                   LOG_FILE, rows[i].mode,
                                   VELO_LOGGING_MAX_MESSAGE_DEFAULT, false, err,
                                   sizeof err),
            rows[i].format);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, rows[i].want), err);
    }
    configure_ok(VELO_LOGGING_UNSET, "%(message)s", "a", false);
    record(VELO_LOGGING_ERROR, "root", "still configurable");
    assert_file("still configurable\n");
}

/* A failed forced call leaves the live configuration as it was: its format,
 * its file and its level. */
void
test_failed_force_keeps_config(void)
{
    configure_ok(VELO_LOGGING_INFO, "A %(message)s", "w", false);
    static const struct {
        const char *format;
        const char *path;
        const char *mode;
    } rows[] = {
        {"%(nope)s", LOG_FILE, "a"},
        {"%(message)s", LOG_FILE, "x"},
        {"%(message)s", "no_such_dir_velo/x.log", "a"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char err[256] = {0};
        TEST_ASSERT_FALSE(velo_logging_configure(
            VELO_LOGGING_ERROR, rows[i].format, NULL, rows[i].path,
            rows[i].mode, VELO_LOGGING_MAX_MESSAGE_DEFAULT, true, err,
            sizeof err));
    }
    record(VELO_LOGGING_INFO, "root", "x");
    assert_file("A x\n");
}

/* A NUL inside a message is written, and the line still ends: the next
 * record starts a line of its own. */
void
test_nul_in_message_keeps_lines(void)
{
    configure_ok(VELO_LOGGING_UNSET, "%(message)s", "w", false);
    velo_logging_record(VELO_LOGGING_WARNING, "root", 4, "a\0b", 3);
    record(VELO_LOGGING_WARNING, "root", "next");
    FILE *f = fopen(LOG_FILE, "rb");
    TEST_ASSERT_NOT_NULL(f);
    char got[32] = {0};
    size_t n = fread(got, 1, sizeof got, f);
    fclose(f);
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (got[i] != '\r') {
            got[w++] = got[i];
        }
    }
    TEST_ASSERT_EQUAL_size_t(9, w);
    TEST_ASSERT_EQUAL_MEMORY("a\0b\nnext\n", got, 9);
}

/* A file that cannot be opened fails with its path. */
void
test_unopenable_file_fails(void)
{
    char err[256] = {0};
    TEST_ASSERT_FALSE(velo_logging_configure(
        VELO_LOGGING_UNSET, NULL, NULL, "no_such_dir_velo/x.log", "a",
        VELO_LOGGING_MAX_MESSAGE_DEFAULT, false, err, sizeof err));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(err, "cannot open log file 'no_such_dir_velo/x.log'"), err);
}

/* The first configuration wins; `force` replaces it, and an omitted level
 * under `force` keeps the level set before. */
void
test_first_call_wins_force_replaces(void)
{
    configure_ok(VELO_LOGGING_INFO, "A %(message)s", "a", false);
    configure_ok(VELO_LOGGING_ERROR, "B %(message)s", "a", false);
    record(VELO_LOGGING_INFO, "root", "one");
    configure_ok(VELO_LOGGING_UNSET, "C %(message)s", "a", true);
    record(VELO_LOGGING_INFO, "root", "two");
    record(VELO_LOGGING_DEBUG, "root", "hidden");
    assert_file("A one\nC two\n");
}

/* `a` appends to what is there, `w` truncates it. */
void
test_filemode(void)
{
    FILE *f = fopen(LOG_FILE, "wb");
    TEST_ASSERT_NOT_NULL(f);
    fputs("before\n", f);
    fclose(f);
    configure_ok(VELO_LOGGING_UNSET, "%(message)s", "a", false);
    record(VELO_LOGGING_WARNING, "root", "appended");
    assert_file("before\nappended\n");
    configure_ok(VELO_LOGGING_UNSET, "%(message)s", "w", true);
    record(VELO_LOGGING_WARNING, "root", "fresh");
    assert_file("fresh\n");
}

/* A disabled level writes nothing and is cheap to ask about; reset restores
 * WARNING and lets the next configuration through. */
void
test_enabled_and_reset(void)
{
    TEST_ASSERT_FALSE(velo_logging_enabled(VELO_LOGGING_INFO));
    TEST_ASSERT_TRUE(velo_logging_enabled(VELO_LOGGING_WARNING));
    configure_ok(VELO_LOGGING_DEBUG, "%(message)s", "a", false);
    TEST_ASSERT_TRUE(velo_logging_enabled(VELO_LOGGING_DEBUG));
    TEST_ASSERT_FALSE(velo_logging_enabled(5));
    velo_logging_reset();
    TEST_ASSERT_FALSE(velo_logging_enabled(VELO_LOGGING_INFO));
    configure_ok(VELO_LOGGING_ERROR, "R %(message)s", "w", false);
    record(VELO_LOGGING_WARNING, "root", "below");
    record(VELO_LOGGING_ERROR, "root", "kept");
    assert_file("R kept\n");
}

/* A message past the stack buffer is written whole. */
void
test_long_message_is_whole(void)
{
    configure_ok(VELO_LOGGING_UNSET, "%(message)s|", "a", false);
    char msg[5000];
    memset(msg, 'm', sizeof msg - 1);
    msg[sizeof msg - 1] = '\0';
    record(VELO_LOGGING_WARNING, "root", msg);
    char want[sizeof msg + 2];
    memcpy(want, msg, sizeof msg - 1);
    memcpy(want + sizeof msg - 1, "|\n", 3);
    assert_file(want);
}

static void
configure_max(int64_t max_message)
{
    char err[256] = {0};
    TEST_ASSERT_TRUE_MESSAGE(velo_logging_configure(VELO_LOGGING_UNSET,
                                                    "%(message)s|", NULL,
                                                    LOG_FILE, "w", max_message,
                                                    true, err, sizeof err),
                             err);
}

/* docs/dos-census.md row L8: a message past the bound (16 KiB by default) is
 * cut at a character boundary and says how much went; 0 is no bound, and a
 * negative bound is refused. */
void
test_message_cap(void)
{
    static char msg[20001];
    memset(msg, 'm', sizeof msg - 1);
    configure_max(VELO_LOGGING_MAX_MESSAGE_DEFAULT);
    record(VELO_LOGGING_WARNING, "root", msg);
    char *got = slurp();
    strip_cr(got);
    TEST_ASSERT_EQUAL_size_t(16384 + strlen("... (3616 bytes cut)|\n"),
                             strlen(got));
    TEST_ASSERT_EQUAL_STRING("m... (3616 bytes cut)|\n", got + 16383);

    configure_max(10);
    record(VELO_LOGGING_WARNING, "root", "abcdefghijklmn");
    record(VELO_LOGGING_WARNING, "root", "abcdefghij");
    /* U+00E9 is two bytes, at 9 and 10: the cut backs off to 9 */
    record(VELO_LOGGING_WARNING, "root", "abcdefghi\xc3\xa9z");
    assert_file("abcdefghij... (4 bytes cut)|\nabcdefghij|\n"
                "abcdefghi... (3 bytes cut)|\n");

    configure_max(0);
    record(VELO_LOGGING_WARNING, "root", msg);
    got = slurp();
    TEST_ASSERT_EQUAL_size_t(sizeof msg - 1, strcspn(got, "|"));

    char err[256] = {0};
    TEST_ASSERT_FALSE(velo_logging_configure(VELO_LOGGING_UNSET, NULL, NULL,
                                             LOG_FILE, "w", -1, true, err,
                                             sizeof err));
    TEST_ASSERT_EQUAL_STRING("max_message_bytes must be 0 or more, not -1",
                             err);
}

#define THREADS 8
#define PER_THREAD 500

static void *
writer(void *arg)
{
    const char *name = arg;
    for (int i = 0; i < PER_THREAD; i++) {
        char msg[64];
        int n = snprintf(msg, sizeof msg, "record %04d of a whole line", i);
        velo_logging_record(VELO_LOGGING_WARNING, name, strlen(name), msg,
                            (size_t)n);
        (void)velo_logging_enabled_for(VELO_LOGGING_WARNING, name,
                                       strlen(name));
    }
    return NULL;
}

/* Many threads at once: every line arrives whole, none lost. */
void
test_threads_lines_whole(void)
{
    configure_ok(VELO_LOGGING_UNSET, "<%(name)s %(message)s>", "w", false);
    static const char *names[THREADS] = {"t0", "t1", "t2", "t3",
                                         "t4", "t5", "t6", "t7"};
    velo_thread_t th[THREADS];
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[t], writer, (void *)names[t]));
    }
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[t]));
    }
    char *got = slurp();
    strip_cr(got);
    int lines = 0;
    for (char *line = got; *line != '\0';) {
        char *nl = strchr(line, '\n');
        TEST_ASSERT_NOT_NULL(nl);
        *nl = '\0';
        size_t len = strlen(line);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(
            strlen("<t0 record 0000 of a whole line>"), len, line);
        TEST_ASSERT_EQUAL_CHAR_MESSAGE('<', line[0], line);
        TEST_ASSERT_EQUAL_CHAR_MESSAGE('>', line[len - 1], line);
        lines++;
        line = nl + 1;
    }
    TEST_ASSERT_EQUAL_INT(THREADS * PER_THREAD, lines);
}

/* A forced reconfiguration while other threads write: no record is lost or
 * torn, and no stream is closed under a writer. */
void
test_force_while_writing(void)
{
    configure_ok(VELO_LOGGING_UNSET, "<%(name)s %(message)s>", "w", false);
    static const char *names[THREADS] = {"t0", "t1", "t2", "t3",
                                         "t4", "t5", "t6", "t7"};
    velo_thread_t th[THREADS];
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[t], writer, (void *)names[t]));
    }
    for (int k = 0; k < 50; k++) {
        configure_ok(VELO_LOGGING_UNSET, "<%(name)s %(message)s>", "a", true);
    }
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[t]));
    }
    char *got = slurp();
    strip_cr(got);
    int lines = 0;
    for (const char *p = got; *p != '\0'; p++) {
        lines += *p == '\n';
    }
    TEST_ASSERT_EQUAL_INT(THREADS * PER_THREAD, lines);
}

/* Loggers' own levels set and removed while other threads write and ask:
 * the table grows, shrinks and is read under the lock, and every record (a
 * WARNING clears DEBUG, and the root's WARNING once removed) arrives whole. */
void
test_levels_while_writing(void)
{
    configure_ok(VELO_LOGGING_UNSET, "<%(name)s %(message)s>", "w", false);
    static const char *names[THREADS] = {"t0", "t1", "t2", "t3",
                                         "t4", "t5", "t6", "t7"};
    velo_thread_t th[THREADS];
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&th[t], writer, (void *)names[t]));
    }
    for (int k = 0; k < 400; k++) {
        char name[16];
        int n = k % 2 == 0 ? snprintf(name, sizeof name, "t%d", k % THREADS)
                           : snprintf(name, sizeof name, "x%d", k % 24);
        TEST_ASSERT_TRUE(velo_logging_set_level(
            name, (size_t)n,
            (k / 24) % 2 == 0 ? VELO_LOGGING_DEBUG : VELO_LOGGING_NOTSET));
    }
    for (int t = 0; t < THREADS; t++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[t]));
    }
    char *got = slurp();
    strip_cr(got);
    int lines = 0;
    for (const char *p = got; *p != '\0'; p++) {
        lines += *p == '\n';
    }
    TEST_ASSERT_EQUAL_INT(THREADS * PER_THREAD, lines);
}

/* `datefmt` is the strftime pattern alone (Python's: no milliseconds); a
 * conversion outside C89's set or a lone `%` fails and changes nothing. */
void
test_datefmt(void)
{
    static const struct {
        const char *datefmt;
        const char *want;
    } rows[] = {
        {"%Q", "unknown datefmt directive '%Q' in '%Q'"},
        {"%f", "unknown datefmt directive '%f' in '%f'"},
        {"%Y %", "datefmt '%Y %' ends in a lone '%'"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char err[256] = {0};
        TEST_ASSERT_FALSE_MESSAGE(
            velo_logging_configure(
                VELO_LOGGING_UNSET, NULL, rows[i].datefmt, LOG_FILE, "w",
                VELO_LOGGING_MAX_MESSAGE_DEFAULT, false, err, sizeof err),
            rows[i].datefmt);
        TEST_ASSERT_EQUAL_STRING(rows[i].want, err);
    }
    char err[256] = {0};
    TEST_ASSERT_TRUE_MESSAGE(
        velo_logging_configure(
            VELO_LOGGING_UNSET, "%(asctime)s|%(message)s", "at %% %Y", LOG_FILE,
            "w", VELO_LOGGING_MAX_MESSAGE_DEFAULT, false, err, sizeof err),
        err);
    record(VELO_LOGGING_WARNING, "root", "t");
    configure_ok(VELO_LOGGING_UNSET, "[%(asctime)-6s] %(message)s", "a", true);
    record(VELO_LOGGING_WARNING, "root", "default again");
    char *got = slurp();
    strip_cr(got);
    static const char shape[] = "at % dddd|t\n";
    for (size_t i = 0; i < sizeof shape - 1; i++) {
        if (shape[i] == 'd') {
            TEST_ASSERT_TRUE_MESSAGE(got[i] >= '0' && got[i] <= '9', got);
        } else {
            TEST_ASSERT_EQUAL_CHAR_MESSAGE(shape[i], got[i], got);
        }
    }
    /* force without a datefmt is Python's default asctime again */
    const char *second = got + sizeof shape - 1;
    TEST_ASSERT_EQUAL_size_t(
        strlen("[2026-11-21 16:58:40,123] default again\n"), strlen(second));
}

/* A logger's own level, keyed by its exact name with no hierarchy: its
 * records clear it, else the root's; NOTSET removes it; the logger named
 * `root` is the root; reset forgets them all. */
void
test_logger_levels(void)
{
    configure_ok(VELO_LOGGING_UNSET, "%(name)s %(message)s", "w", false);
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_NOTSET, velo_logging_level("app", 3));
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_WARNING,
                            velo_logging_level("root", 4));
    TEST_ASSERT_TRUE(velo_logging_set_level("app", 3, VELO_LOGGING_DEBUG));
    TEST_ASSERT_TRUE(velo_logging_set_level("app.db", 6, VELO_LOGGING_ERROR));
    TEST_ASSERT_TRUE(velo_logging_set_level("app.db", 6, VELO_LOGGING_ERROR));
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_DEBUG, velo_logging_level("app", 3));
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_NOTSET, velo_logging_level("ap", 2));
    TEST_ASSERT_TRUE(velo_logging_enabled_for(VELO_LOGGING_DEBUG, "app", 3));
    TEST_ASSERT_FALSE(velo_logging_enabled_for(VELO_LOGGING_DEBUG, "ap", 2));
    TEST_ASSERT_FALSE(
        velo_logging_enabled_for(VELO_LOGGING_WARNING, "app.db", 6));
    TEST_ASSERT_FALSE(velo_logging_enabled(VELO_LOGGING_DEBUG));
    record(VELO_LOGGING_DEBUG, "app", "a d");
    record(VELO_LOGGING_DEBUG, "other", "o d");
    record(VELO_LOGGING_WARNING, "app.db", "db w");
    record(VELO_LOGGING_ERROR, "app.db", "db e");
    record(VELO_LOGGING_WARNING, "other", "o w");
    TEST_ASSERT_TRUE(velo_logging_set_level("app", 3, VELO_LOGGING_NOTSET));
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_NOTSET, velo_logging_level("app", 3));
    record(VELO_LOGGING_DEBUG, "app", "hidden");
    TEST_ASSERT_TRUE(velo_logging_set_level("root", 4, VELO_LOGGING_DEBUG));
    TEST_ASSERT_TRUE(velo_logging_enabled(VELO_LOGGING_DEBUG));
    record(VELO_LOGGING_DEBUG, "other", "o d2");
    record(VELO_LOGGING_DEBUG, "app.db", "hidden by its own");
    assert_file("app a d\napp.db db e\nother o w\nother o d2\n");
    velo_logging_reset();
    TEST_ASSERT_EQUAL_INT64(VELO_LOGGING_NOTSET,
                            velo_logging_level("app.db", 6));
    TEST_ASSERT_FALSE(velo_logging_enabled(VELO_LOGGING_DEBUG));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_default_format_and_level);
    RUN_TEST(test_format_keys);
    RUN_TEST(test_asctime_shape);
    RUN_TEST(test_datefmt);
    RUN_TEST(test_logger_levels);
    RUN_TEST(test_bad_config_fails);
    RUN_TEST(test_unopenable_file_fails);
    RUN_TEST(test_failed_force_keeps_config);
    RUN_TEST(test_nul_in_message_keeps_lines);
    RUN_TEST(test_first_call_wins_force_replaces);
    RUN_TEST(test_filemode);
    RUN_TEST(test_enabled_and_reset);
    RUN_TEST(test_long_message_is_whole);
    RUN_TEST(test_message_cap);
    RUN_TEST(test_threads_lines_whole);
    RUN_TEST(test_force_while_writing);
    RUN_TEST(test_levels_while_writing);
    return UNITY_END();
}
