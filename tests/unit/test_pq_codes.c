/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_pq_codes.c
 * @brief The `pq` module's mirrored status enums, pinned to libpq-fe.h.
 *
 * `CONNECTION_OK` and the `PGRES_*` values are C ENUM members, so `@extern`
 * has nothing to bind — the module re-declares them as velo enums, exactly as
 * `sqlite3` does for its macro codes and `math` for `M_PI`. A copied constant
 * can drift from the thing it copies, and the failure mode is the nastiest
 * kind: nothing errors, a status is misread and a query silently reports the
 * wrong outcome.
 *
 * So the copy is checked against the REAL header at compile time
 * (`_Static_assert` — the build is the right place to fail; this file needs no
 * test body to be doing its job). The velo side is the authority for what is
 * claimed here: the literals below must match
 * src/velo/lang/stdlib/pq.velo line for line. libpq's enums are POSITIONAL
 * (no explicit initializers past the first), which is exactly why the pin
 * matters — an inserted member would renumber everything after it.
 */

#include <libpq-fe.h>

#include "unity.h"

/* --- ConnStatusType --------------------------------------------------------
 * Only the two states a SYNCHRONOUS PQconnectdb can land on; the rest
 * describe a nonblocking connect in progress and the module does not mirror
 * them. */
_Static_assert(CONNECTION_OK == 0, "pq.velo: ConnStatus.OK");
_Static_assert(CONNECTION_BAD == 1, "pq.velo: ConnStatus.BAD");

/* --- ExecStatusType --------------------------------------------------------
 */
_Static_assert(PGRES_EMPTY_QUERY == 0, "pq.velo: ExecStatus.EMPTY_QUERY");
_Static_assert(PGRES_COMMAND_OK == 1, "pq.velo: ExecStatus.COMMAND_OK");
_Static_assert(PGRES_TUPLES_OK == 2, "pq.velo: ExecStatus.TUPLES_OK");
_Static_assert(PGRES_COPY_OUT == 3, "pq.velo: ExecStatus.COPY_OUT");
_Static_assert(PGRES_COPY_IN == 4, "pq.velo: ExecStatus.COPY_IN");
_Static_assert(PGRES_BAD_RESPONSE == 5, "pq.velo: ExecStatus.BAD_RESPONSE");
_Static_assert(PGRES_NONFATAL_ERROR == 6, "pq.velo: ExecStatus.NONFATAL_ERROR");
_Static_assert(PGRES_FATAL_ERROR == 7, "pq.velo: ExecStatus.FATAL_ERROR");
_Static_assert(PGRES_SINGLE_TUPLE == 9, "pq.velo: ExecStatus.SINGLE_TUPLE");

/* Unity needs a case to report; the real work is above, at compile time. */
void
test_pq_codes_match_header(void)
{
    TEST_ASSERT_EQUAL_INT(0, CONNECTION_OK);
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
    RUN_TEST(test_pq_codes_match_header);
    return UNITY_END();
}
