/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_sqlite3lang.c
 * @brief velo_sqlite3_bind_text (gitea #1355): SQLite COPIES the text, so the
 *        caller's buffer may change or go away before the statement steps, and
 *        quotes and `;` stay data.
 */

#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/sqlite3lang.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Binds @p text from a heap copy, scribbles over and frees the copy, then
 * steps: the row must hold @p text. A SQLITE_STATIC bind would read the
 * scribbled bytes. */
static void
insert_from_a_dying_buffer(sqlite3 *db, const char *text)
{
    sqlite3_stmt *st = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_prepare_v2(db,
                                                        "INSERT INTO t "
                                                        "VALUES (?)",
                                                        -1, &st, NULL));
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, text, n);
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, velo_sqlite3_bind_text(st, 1, copy));
    memset(copy, 'Z', n - 1);
    free(copy);
    TEST_ASSERT_EQUAL_INT(SQLITE_DONE, sqlite3_step(st));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_finalize(st));
}

void
test_bind_text_copies_and_stays_data(void)
{
    const char *const values[] = {"it's", "x'); DROP TABLE t; --", "",
                                  "h\xc3\xa9llo \xe2\x9c\x93"};
    const size_t count = sizeof values / sizeof values[0];
    sqlite3 *db = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_open(":memory:", &db));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(db, "CREATE TABLE t(v TEXT)",
                                                  NULL, NULL, NULL));
    for (size_t i = 0; i < count; i++) {
        insert_from_a_dying_buffer(db, values[i]);
    }
    sqlite3_stmt *q = NULL;
    TEST_ASSERT_EQUAL_INT(
        SQLITE_OK,
        sqlite3_prepare_v2(db, "SELECT v FROM t ORDER BY rowid", -1, &q, NULL));
    for (size_t i = 0; i < count; i++) {
        TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(q));
        TEST_ASSERT_EQUAL_STRING(values[i],
                                 (const char *)sqlite3_column_text(q, 0));
    }
    TEST_ASSERT_EQUAL_INT(SQLITE_DONE, sqlite3_step(q));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_finalize(q));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_close(db));
}

/* A bad index is SQLite's own answer, passed through. */
void
test_bind_text_reports_sqlite_errors(void)
{
    sqlite3 *db = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_open(":memory:", &db));
    sqlite3_stmt *st = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK,
                          sqlite3_prepare_v2(db, "SELECT ?", -1, &st, NULL));
    TEST_ASSERT_EQUAL_INT(SQLITE_RANGE, velo_sqlite3_bind_text(st, 2, "x"));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_finalize(st));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_close(db));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bind_text_copies_and_stays_data);
    RUN_TEST(test_bind_text_reports_sqlite_errors);
    return UNITY_END();
}
