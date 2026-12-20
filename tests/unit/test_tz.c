/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_tz.c
 * @brief Robustness tests for the TZif / POSIX-TZ reader (velo/lib/tz.c).
 *
 * The reader parses an UNTRUSTED binary file plus a POSIX-TZ footer string, so
 * a malformed footer must degrade gracefully (fall back to the table offset),
 * never read out of bounds. It includes the .c directly (like test_regex.c) to
 * reach the static footer parser, then covers the public API on real zones.
 *
 * It also defines VELO_TZ_ICU_SEAM before the include, which compiles the ICU
 * arm (otherwise Windows-only) here so it can be proved on Linux against the
 * TZif arm: CMake passes the host's libicui18n path + symbol suffix when ICU
 * is installed (VELO_TZ_TEST_ICU_LIB / VELO_TZ_TEST_ICU_SUFFIX), and on
 * Windows the test drives the real system icu.dll loader.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VELO_TZ_ICU_SEAM 1
#include "velo/lib/tz.c"

#include "test_helpers.h"
#include "unity.h"

#if defined(VELO_TZ_TEST_HAVE_ICU_H)
#include <unicode/ucal.h>
#include <unicode/udat.h>
/* The ICU ABI tz.c mirrors by hand (it opens the library at run time and
 * includes no ICU header): pinned against the real headers where they exist. */
_Static_assert(TZ_UCAL_GREGORIAN == (int)UCAL_GREGORIAN, "UCalendarType");
_Static_assert(TZ_UCAL_ZONE_OFFSET == (int)UCAL_ZONE_OFFSET, "ZONE_OFFSET");
_Static_assert(TZ_UCAL_DST_OFFSET == (int)UCAL_DST_OFFSET, "DST_OFFSET");
_Static_assert(TZ_UDAT_PATTERN == (int)UDAT_PATTERN, "UDAT_PATTERN");
_Static_assert(sizeof(tz_uchar_t) == sizeof(UChar), "UChar");
_Static_assert(sizeof(tz_ubool_t) == sizeof(UBool), "UBool");
_Static_assert(sizeof(tz_uerr_t) == sizeof(UErrorCode), "UErrorCode");
#endif

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The footer's day arithmetic floors toward minus infinity without ever
 * overflowing: INT64_MIN is refused (its year is no civil date), and the last
 * second before the epoch is still December 1969, in standard time. The
 * overflow itself shows only under -fsanitize=undefined. */
void
test_footer_extreme_instants(void)
{
    const unsigned char foot[] = "\nEST5EDT,M3.2.0,M11.1.0\n";
    int64_t off = 0;
    char abbr[8];
    TEST_ASSERT_FALSE(tz_footer(foot, 0, sizeof foot - 1, INT64_MIN, &off, abbr,
                                sizeof abbr));
    TEST_ASSERT_TRUE(
        tz_footer(foot, 0, sizeof foot - 1, -1, &off, abbr, sizeof abbr));
    TEST_ASSERT_EQUAL_INT64(-18000, off);
    TEST_ASSERT_EQUAL_STRING("EST", abbr);
}

/* A well-formed POSIX TZ string parses, with the WEST-positive offset inverted
 * to an east-of-UTC utoff and the DST offset defaulting to 1h ahead. */
void
test_posix_valid(void)
{
    tz_posix_t z;
    TEST_ASSERT_TRUE(tz_parse_posix("EST5EDT,M3.2.0,M11.1.0", &z));
    TEST_ASSERT_EQUAL_INT(-18000, z.std_off); /* EST = UTC-5 */
    TEST_ASSERT_TRUE(z.has_dst);
    TEST_ASSERT_EQUAL_INT(-14400, z.dst_off); /* EDT default = std + 1h */
    TEST_ASSERT_EQUAL_STRING("EST", z.std_name);
    TEST_ASSERT_EQUAL_STRING("EDT", z.dst_name);
    /* A fixed-offset (no-DST) footer, and a quoted numeric name. */
    TEST_ASSERT_TRUE(tz_parse_posix("UTC0", &z));
    TEST_ASSERT_FALSE(z.has_dst);
    TEST_ASSERT_EQUAL_INT(0, z.std_off);
    TEST_ASSERT_TRUE(tz_parse_posix("<+0530>-5:30", &z));
    TEST_ASSERT_EQUAL_INT(19800, z.std_off); /* +05:30 east */
}

/* A rule with an out-of-range date is REJECTED — this is the guard that keeps a
 * crafted month from indexing the month-length table out of bounds. */
void
test_posix_rejects_bad_rule(void)
{
    tz_posix_t z;
    TEST_ASSERT_FALSE(
        tz_parse_posix("GMT0BST,M13.5.0,M11.1.0", &z)); /* month 13 */
    TEST_ASSERT_FALSE(
        tz_parse_posix("GMT0BST,M0.5.0,M11.1.0", &z)); /* month 0 */
    TEST_ASSERT_FALSE(
        tz_parse_posix("GMT0BST,M3.9.9,M11.1.0", &z)); /* week/day OOR */
    TEST_ASSERT_FALSE(
        tz_parse_posix("GMT0BST,J400,M11.1.0", &z)); /* Julian > 365 */
    TEST_ASSERT_FALSE(tz_parse_posix("GMT0BST,999,M11.1.0", &z)); /* n > 365 */
    TEST_ASSERT_FALSE(tz_parse_posix("AB", &z));      /* name < 3 chars */
    TEST_ASSERT_FALSE(tz_parse_posix("GMT0BST", &z)); /* DST but no rules */
}

/* An absurdly long numeric field is clamped (no signed-overflow UB) and then
 * rejected by the range check — the parser must not overflow or loop. */
void
test_posix_overlong_no_ub(void)
{
    tz_posix_t z;
    TEST_ASSERT_FALSE(tz_parse_posix("GMT0BST,J99999999999999999,M11.1.0", &z));
    /* An over-long offset clamps rather than overflowing; the value is junk but
     * the call must return without UB (checked under -fsanitize=undefined). */
    (void)tz_parse_posix("GMT999999999999999BST,M3.2.0,M11.1.0", &z);
}

/* End to end on real system zoneinfo: a FAR-FUTURE instant (beyond the TZif
 * table) resolves via the POSIX footer, and path traversal is refused. Skips if
 * the host has no zoneinfo. */
void
test_lookup_real_zone_footer(void)
{
    int64_t off =
        velo_tz_offset("America/New_York", 2540246400LL); /* 2050-07 */
    if (off == VELO_TZ_UNKNOWN) {
        TEST_IGNORE_MESSAGE("no system zoneinfo");
    }
    TEST_ASSERT_EQUAL_INT(-14400, off); /* EDT via the footer, not frozen EST */
    TEST_ASSERT_EQUAL_STRING("EDT",
                             velo_tz_abbr("America/New_York", 2540246400LL));
    TEST_ASSERT_EQUAL_INT(VELO_TZ_UNKNOWN,
                          velo_tz_offset("../../etc/passwd", 0));
    TEST_ASSERT_EQUAL_INT(VELO_TZ_UNKNOWN, velo_tz_offset("/etc/passwd", 0));
}

/* ========================================================================== */
/* Data-source order (tz_source)                                              */
/* ========================================================================== */

/* A RELATIVE fixture (the Windows rule: wine does not reliably catch an
 * absolute POSIX path): a minimal v1 TZif file in the working directory, with
 * one local-time type +03:25 "VTZ" — a zone no real tree has. */
#define TZ_FIXTURE "velo_tz_fixture"
#define TZ_FIXTURE_OFF 12300

static bool
write_fixture(void)
{
    unsigned char b[54] = {'T', 'Z', 'i', 'f'}; /* version 0 = v1 only */
    b[39] = 1;                                  /* typecnt */
    b[43] = 4;                                  /* charcnt */
    b[44] = (unsigned char)((TZ_FIXTURE_OFF >> 24) & 0xff);
    b[45] = (unsigned char)((TZ_FIXTURE_OFF >> 16) & 0xff);
    b[46] = (unsigned char)((TZ_FIXTURE_OFF >> 8) & 0xff);
    b[47] = (unsigned char)(TZ_FIXTURE_OFF & 0xff);
    memcpy(b + 50, "VTZ", 4); /* isdst 0, desigidx 0, then "VTZ\0" */
    FILE *f = fopen(TZ_FIXTURE, "wb");
    if (f == NULL) {
        return false;
    }
    bool ok = fwrite(b, 1, sizeof b, f) == sizeof b;
    return fclose(f) == 0 && ok;
}

/* $TZDIR, when it names an existing directory, WINS outright (a zone missing
 * there is unknown, not looked up in the system tree); unset, empty, or not a
 * directory falls through to the platform default. */
void
test_source_tzdir_order(void)
{
    const char *had = getenv("TZDIR");
    char saved[512] = "";
    bool restore = had != NULL && strlen(had) < sizeof saved;
    if (restore) {
        (void)snprintf(saved, sizeof saved, "%s", had);
    }
    TEST_ASSERT_TRUE_MESSAGE(write_fixture(), "cannot write the fixture");

    char root[VELO_TZ_PATH_MAX];
    setenv("TZDIR", ".", 1);
    TEST_ASSERT_EQUAL_INT(TZ_SRC_TZIF, tz_source(root, sizeof root));
    TEST_ASSERT_EQUAL_STRING(".", root);
    TEST_ASSERT_EQUAL_STRING("tzif", velo_tz_source());
    TEST_ASSERT_EQUAL_INT(TZ_FIXTURE_OFF, velo_tz_offset(TZ_FIXTURE, 0));
    TEST_ASSERT_EQUAL_STRING("VTZ", velo_tz_abbr(TZ_FIXTURE, 0));
    /* It wins OUTRIGHT: a real zone absent from $TZDIR is unknown. */
    TEST_ASSERT_EQUAL_INT(VELO_TZ_UNKNOWN,
                          velo_tz_offset("America/New_York", 0));

    /* Not a directory, then empty, then unset: each falls through, so the
     * fixture (only under ".") is no longer found. */
    const char *fallthrough[] = {"velo_no_such_tzdir", "", NULL};
    for (int i = 0; i < 3; i++) {
        if (fallthrough[i] != NULL) {
            setenv("TZDIR", fallthrough[i], 1);
        } else {
            unsetenv("TZDIR");
        }
        tz_source_t src = tz_source(root, sizeof root);
        TEST_ASSERT_TRUE(src != TZ_SRC_TZIF || strcmp(root, ".") != 0);
        if (src == TZ_SRC_TZIF) {
            TEST_ASSERT_EQUAL_STRING(VELO_TZDIR, root);
        }
        TEST_ASSERT_EQUAL_INT(VELO_TZ_UNKNOWN, velo_tz_offset(TZ_FIXTURE, 0));
    }

    (void)remove(TZ_FIXTURE);
    if (restore) {
        setenv("TZDIR", saved, 1);
    }
}

/* ========================================================================== */
/* ICU arm                                                                    */
/* ========================================================================== */

/* DEC-TZWIN-1: a tz-style ICU name is kept, anything else becomes the IANA
 * numeric form of the offset, and a GMT/UTC name never labels a nonzero one. */
void
test_icu_abbr_policy(void)
{
    char out[32];
    const tz_uchar_t est[] = {'E', 'S', 'T'};
    tz_icu_abbr_policy(est, 3, -18000, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("EST", out);
    const tz_uchar_t gmt1[] = {'G', 'M', 'T', '+', '1'};
    tz_icu_abbr_policy(gmt1, 5, 3600, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("+01", out);
    const tz_uchar_t ist[] = {'G', 'M', 'T', '+', '5', ':', '3', '0'};
    tz_icu_abbr_policy(ist, 8, 19800, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("+0530", out);
    const tz_uchar_t num[] = {'-', '0', '3'};
    tz_icu_abbr_policy(num, 3, -10800, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("-03", out);
    const tz_uchar_t gmt[] = {'G', 'M', 'T'};
    tz_icu_abbr_policy(gmt, 3, -75, out, sizeof out); /* London LMT */
    TEST_ASSERT_EQUAL_STRING("-000115", out);
    tz_icu_abbr_policy(gmt, 3, 0, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("GMT", out);
    tz_icu_abbr_policy(NULL, 0, -34200, out, sizeof out); /* no ICU name */
    TEST_ASSERT_EQUAL_STRING("-0930", out);
    const tz_uchar_t two[] = {'A', 'B'}; /* < 3 letters is not tz-style */
    tz_icu_abbr_policy(two, 2, 0, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("+00", out);
}

/* The ICU table under test, loaded ONCE and kept for the process (never
 * dlclose'd: ICU caches allocations in its own statics, which must stay
 * reachable). NULL when this host has no ICU to drive. */
static const tz_icu_t *
test_icu(void)
{
    static const tz_icu_t *icu;
    static bool tried;
    if (!tried) {
        tried = true;
#if defined(_WIN32)
        icu = tz_icu_system();
#elif defined(VELO_TZ_TEST_ICU_LIB)
        icu = tz_icu_load(VELO_TZ_TEST_ICU_LIB, VELO_TZ_TEST_ICU_SUFFIX);
        if (icu == NULL) { /* a distro built with U_DISABLE_RENAMING */
            icu = tz_icu_load(VELO_TZ_TEST_ICU_LIB, "");
        }
        if (icu == NULL) {
            /* CMake FOUND ICU: a failed load is a broken loader (a misspelt
             * or missing entry point), never "no ICU" — fail, don't IGNORE. */
            TEST_FAIL_MESSAGE(
                "CMake found ICU but tz_icu_load(" VELO_TZ_TEST_ICU_LIB
                ") failed");
        }
#endif
    }
    return icu;
}

/* The parity cases' zones through the ICU arm: exact offsets, DEC-TZWIN-1
 * names, and an unknown zone stays UNKNOWN (never a silent GMT). On real
 * Windows this is the system icu.dll — PASS here means the arm is live. */
void
test_icu_arm_known_zones(void)
{
    const tz_icu_t *icu = test_icu();
    if (icu == NULL) {
        TEST_IGNORE_MESSAGE("no ICU on this host (Windows: no system icu.dll)");
    }
    static const struct {
        const char *zone;
        int64_t t;
        int64_t off;
        const char *abbr;
    } rows[] = {
        {"America/New_York", 1752969600, -14400, "EDT"},
        {"America/New_York", 1735689600, -18000, "EST"},
        {"Europe/London", 1752969600, 3600, "+01"},
        {"Europe/London", 1735689600, 0, "GMT"},
        {"UTC", 1752969600, 0, "UTC"},
        {"Asia/Kolkata", 1752969600, 19800, "+0530"},
        {"Europe/London", -3898756800LL, -75, "-000115"},
        {"Australia/Sydney", 2524608000LL, 39600, "+11"},
        {"Australia/Sydney", 1712421000, 36000, "+10"},
        {"America/New_York", 2540246400LL, -14400, "EDT"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        int64_t off = 0;
        char abbr[32];
        TEST_ASSERT_TRUE_MESSAGE(tz_lookup_icu(icu, rows[i].zone, rows[i].t,
                                               &off, abbr, sizeof abbr),
                                 rows[i].zone);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(rows[i].off, off, rows[i].zone);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(rows[i].abbr, abbr, rows[i].zone);
    }
    int64_t off = 0;
    TEST_ASSERT_FALSE(tz_lookup_icu(icu, "Not/AZone", 0, &off, NULL, 0));
    TEST_ASSERT_FALSE(tz_lookup_icu(icu, "GMT+5", 0, &off, NULL, 0));
}

#if !defined(_WIN32)
/* The ICU arm agrees with the TZif arm to the SECOND over a grid of stable
 * zones, monthly 1990..2020 plus both sides of every transition found there.
 * Bounded to years no tzdata release has revised, so a distro whose libicu
 * bundles an older tzdata than its zoneinfo cannot flake it (measured: the
 * only whole-tree disagreements are 2022+ data changes). */
void
test_icu_arm_matches_tzif(void)
{
    const tz_icu_t *icu = test_icu();
    int64_t probe = 0;
    if (icu == NULL ||
        !tz_lookup_tzif(VELO_TZDIR, "America/New_York", 0, &probe, NULL, 0)) {
        TEST_IGNORE_MESSAGE("needs both ICU and a system zoneinfo tree");
    }
    static const char *const zones[] = {
        "America/New_York",   "America/Los_Angeles", "America/Sao_Paulo",
        "Europe/London",      "Europe/Berlin",       "Asia/Kolkata",
        "Asia/Tokyo",         "Australia/Sydney",    "Pacific/Auckland",
        "Africa/Johannesburg"};
    const int64_t step = 30 * 86400 + 7 * 3600; /* ~monthly, drifting hour */
    long points = 0;
    for (size_t z = 0; z < sizeof zones / sizeof zones[0]; z++) {
        int64_t prev = 0;
        for (int64_t t = 631152000; t < 1577836800; t += step) {
            int64_t a = 0;
            int64_t b = 0;
            TEST_ASSERT_TRUE(
                tz_lookup_tzif(VELO_TZDIR, zones[z], t, &a, NULL, 0));
            TEST_ASSERT_TRUE(tz_lookup_icu(icu, zones[z], t, &b, NULL, 0));
            TEST_ASSERT_EQUAL_INT64_MESSAGE(a, b, zones[z]);
            points++;
            if (t != 631152000 && a != prev) {
                /* Bisect the transition, then check both sides of it. */
                int64_t lo = t - step;
                int64_t hi = t;
                while (hi - lo > 1) {
                    int64_t mid = lo + (hi - lo) / 2;
                    int64_t m = 0;
                    (void)tz_lookup_tzif(VELO_TZDIR, zones[z], mid, &m, NULL,
                                         0);
                    if (m == prev) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                for (int64_t s = hi - 1; s <= hi; s++) {
                    (void)tz_lookup_tzif(VELO_TZDIR, zones[z], s, &a, NULL, 0);
                    TEST_ASSERT_TRUE(
                        tz_lookup_icu(icu, zones[z], s, &b, NULL, 0));
                    TEST_ASSERT_EQUAL_INT64_MESSAGE(a, b, zones[z]);
                    points++;
                }
                (void)tz_lookup_tzif(VELO_TZDIR, zones[z], t, &a, NULL, 0);
            }
            prev = a;
        }
    }
    TEST_ASSERT_TRUE(points > 3000);
}

#endif /* the TZif-vs-ICU grid needs a POSIX zoneinfo tree */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_posix_valid);
    RUN_TEST(test_footer_extreme_instants);
    RUN_TEST(test_posix_rejects_bad_rule);
    RUN_TEST(test_posix_overlong_no_ub);
    RUN_TEST(test_lookup_real_zone_footer);
    RUN_TEST(test_source_tzdir_order);
    RUN_TEST(test_icu_abbr_policy);
    RUN_TEST(test_icu_arm_known_zones);
#if !defined(_WIN32)
    RUN_TEST(test_icu_arm_matches_tzif);
#endif
    return UNITY_END();
}
