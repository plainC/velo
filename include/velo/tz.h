/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tz.h
 * @brief Named IANA time-zone lookup from the OS zoneinfo database, for the
 *        `datetime` stdlib module.
 *
 * One primitive: the UTC offset (and abbreviation) of a named zone at a given
 * instant, read from the OS time-zone database. The `datetime` module binds it
 * through builtin-registry `@native` rows (`in_zone`; velo/lang/tzlang.h adapts
 * the str spans), the same way `now()` binds the clock — so named zones + DST +
 * historical transitions match the OS (and Python) exactly, with no timezone
 * data shipped in velo.
 *
 * DATA SOURCE, in this order (one function decides it, every lookup):
 *  1. `$TZDIR`, when set to an existing directory (the glibc / Python
 *     convention) — a TZif tree, which then wins outright;
 *  2. the platform-default TZif tree `/usr/share/zoneinfo`, when it exists;
 *  3. Windows only: the system ICU (`icu.dll`, Windows 10 1903+), opened at
 *     run time — no link-time dependency. Offsets are exact; abbreviations
 *     are ICU's when they are tz-style ("EST", "GMT"), else the IANA numeric
 *     form ("+01", "+0530") — ICU has no "BST"/"IST" (DEC-TZWIN-1);
 *  4. none: every lookup reports "unknown" and `in_zone`/`to_zone` fail
 *     `TzError` (an older Windows without icu.dll, a POSIX box without
 *     tzdata).
 * @ref velo_tz_source names the source in use.
 *
 * Thread-safe: it parses the TZif file directly (no `setenv`/`tzset` global
 * state), and the ICU arm opens a private calendar per lookup, so concurrent
 * lookups on different scheduler threads do not race.
 */
#ifndef VELO_TZ_H
#define VELO_TZ_H

#include <stdint.h>

/** Returned by @ref velo_tz_offset for an unknown / unreadable / malformed
 * zone. A real offset is at most a couple of days of seconds, so this is
 * unambiguous; it matches the `_tz_unknown` sentinel the `datetime` module
 * checks. */
#define VELO_TZ_UNKNOWN ((int64_t)2147483647)

/**
 * @brief The UTC offset in SECONDS east of UTC for the IANA zone @p zone (e.g.
 *        "America/New_York", "Europe/London", "UTC") at the instant
 *        @p utc_seconds (Unix epoch seconds), accounting for DST and historical
 *        transitions per the OS zoneinfo database.
 *
 * @return the offset in seconds (e.g. -18000 for EST, -14400 for EDT), or
 *         @ref VELO_TZ_UNKNOWN if the zone name is invalid, the file is missing
 *         or unreadable, or the TZif data is malformed. Reads the file fresh
 *         each call (no global state) and never writes.
 */
int64_t velo_tz_offset(const char *zone, int64_t utc_seconds);

/**
 * @brief The zone ABBREVIATION for the IANA zone @p zone at @p utc_seconds
 * (e.g. "EST", "EDT", "GMT", "UTC", "IST"), from the same OS zoneinfo database.
 *
 * @return the NUL-terminated abbreviation, or "" for an unknown / unreadable /
 *         malformed zone. The pointer is a per-thread buffer valid until the
 * next call on the same thread (the caller copies it immediately), so it needs
 *         no free.
 */
const char *velo_tz_abbr(const char *zone, int64_t utc_seconds);

/**
 * @brief Which data source @ref velo_tz_offset / @ref velo_tz_abbr read right
 * now: "tzif" (`$TZDIR` or the platform zoneinfo tree), "icu" (Windows'
 * system `icu.dll`), or "none" (every zone unknown).
 *
 * A diagnostic (and the test harness's way to pick the abbreviation
 * expectations of the ICU arm, DEC-TZWIN-1). Re-evaluated per call, exactly
 * as a lookup would: it reads `$TZDIR` and, on Windows, may load `icu.dll` on
 * first use.
 *
 * @return a static string; never NULL.
 */
const char *velo_tz_source(void);

#endif /* VELO_TZ_H */
