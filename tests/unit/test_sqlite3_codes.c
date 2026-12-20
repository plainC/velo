/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_sqlite3_codes.c
 * @brief The `sqlite3` module's mirrored result codes, pinned to the header.
 *
 * `SQLITE_OK`, `SQLITE_ROW` and friends are MACROS, so `@extern` has nothing to
 * bind — the module re-declares them as velo consts, exactly as `math` does for
 * `M_PI`. A copied constant is a value that can drift from the thing it copies,
 * and the failure mode is the nastiest kind: nothing errors, a result code is
 * simply misread and a query silently reports the wrong outcome.
 *
 * So the copy is checked against the REAL header, at compile time. These are
 * `_Static_assert`s rather than runtime assertions on purpose: the numbers are
 * known to the compiler, so the build is the right place to fail, and this file
 * needs no test body to be doing its job.
 *
 * The velo side is the authority for what is claimed here — the literals below
 * must match src/velo/lang/stdlib/sqlite3.velo line for line. If sqlite3 ever
 * renumbered a code, this stops the build instead of letting the module read a
 * DONE as a BUSY.
 */

#include <sqlite3.h>

#include "unity.h"

/* --- result codes ---------------------------------------------------------
 * Each line pairs the module's `const` with the header's macro. */
_Static_assert(SQLITE_OK == 0, "sqlite3.velo: OK");
_Static_assert(SQLITE_ERROR == 1, "sqlite3.velo: ERROR");
_Static_assert(SQLITE_BUSY == 5, "sqlite3.velo: BUSY");
_Static_assert(SQLITE_MISUSE == 21, "sqlite3.velo: MISUSE");
_Static_assert(SQLITE_ROW == 100, "sqlite3.velo: ROW");
_Static_assert(SQLITE_DONE == 101, "sqlite3.velo: DONE");

/* --- column storage classes ----------------------------------------------- */
_Static_assert(SQLITE_INTEGER == 1, "sqlite3.velo: INTEGER");
_Static_assert(SQLITE_FLOAT == 2, "sqlite3.velo: FLOAT");
/* SQLITE3_TEXT, not SQLITE_TEXT: sqlite3.h #undefs the latter when anything
 * defined it first (the historical SQLite-2 / Obj-C collision its own comments
 * describe), which would turn this pin into an undeclared-identifier build
 * failure — a pin that breaks the build instead of reporting. The header's own
 * advice is to use the 3-suffixed spelling. */
_Static_assert(SQLITE3_TEXT == 3, "sqlite3.velo: TEXT");
_Static_assert(SQLITE_BLOB == 4, "sqlite3.velo: BLOB");
_Static_assert(SQLITE_NULL == 5, "sqlite3.velo: NULL");

/* Unity needs a case to report; the real work is above, at compile time. A
 * runtime re-check of the same constants would add nothing — if they were
 * wrong this file would not have compiled. */
void
test_sqlite3_codes_match_header(void)
{
    TEST_ASSERT_EQUAL_INT(0, SQLITE_OK);
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sqlite3_codes_match_header);
    return UNITY_END();
}
