/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_checkstats.c
 * @brief Unit tests for the front-end phase timings (checkstats.h, #525).
 *
 * Pins what the end-to-end report cannot: a nested phase's time is SELF time
 * (the outer phase does not count the inner one again), each pair counts one
 * call, nesting past the internal depth bound neither crashes nor unbalances
 * the stack, an unmatched end is a no-op, and the dump's line format (which
 * tools/compiler_report.sh parses).
 */
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/checkstats.h"
#include "velo/timer.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Spin for at least @p ns of wall time. */
static void
spin_ns(uint64_t ns)
{
    uint64_t t0 = velo_clock_now_ns();
    while (velo_clock_now_ns() - t0 < ns) {
    }
}

/* The dump's (n, ns) for @p phase; false when the phase has no line. */
static bool
read_phase(const char *phase, unsigned long long *n, unsigned long long *ns)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    (void)velo_checkstats_dump(f);
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char line[256];
    char want[64];
    snprintf(want, sizeof want, "VELO_CHECK_STATS phase=%s ", phase);
    bool found = false;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, want, strlen(want)) == 0) {
            found = sscanf(line + strlen(want), "n=%llu ns=%llu", n, ns) == 2;
            break;
        }
    }
    fclose(f);
    return found;
}

/* Off (the default): the dump prints nothing. Runs first. */
static void
test_off_prints_nothing(void)
{
    TEST_ASSERT_FALSE(velo_checkstats_enabled());
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_FALSE(velo_checkstats_dump(f));
    TEST_ASSERT_EQUAL_INT(0, (int)ftell(f));
    fclose(f);
}

/* A nested phase is SELF time: the outer phase's total excludes the inner
 * one's 2 ms, and each pair counts exactly one call. */
static void
test_nested_is_self_time(void)
{
    velo_checkstats_begin(VELO_CHECKSTATS_PARSE);
    velo_checkstats_begin(VELO_CHECKSTATS_LEX);
    spin_ns(2000000);
    velo_checkstats_end(VELO_CHECKSTATS_LEX);
    velo_checkstats_end(VELO_CHECKSTATS_PARSE);

    unsigned long long ln = 0, lns = 0, pn = 0, pns = 0;
    TEST_ASSERT_TRUE(read_phase("lex", &ln, &lns));
    TEST_ASSERT_TRUE(read_phase("parse", &pn, &pns));
    TEST_ASSERT_EQUAL_UINT64(1, ln);
    TEST_ASSERT_EQUAL_UINT64(1, pn);
    TEST_ASSERT_TRUE(lns >= 2000000ULL);
    TEST_ASSERT_TRUE(pns < 1000000ULL); /* inclusive would be >= 2 ms */
}

/* Nesting past the depth bound: no crash, and the stack is balanced after
 * (the next pair is counted normally, exactly once). */
static void
test_deep_nesting_stays_balanced(void)
{
    unsigned long long n0 = 0, ns0 = 0, n1 = 0, ns1 = 0;
    (void)read_phase("check", &n0, &ns0);
    for (int i = 0; i < 40; i++) {
        velo_checkstats_begin(VELO_CHECKSTATS_CHECK);
    }
    for (int i = 0; i < 40; i++) {
        velo_checkstats_end(VELO_CHECKSTATS_CHECK);
    }
    TEST_ASSERT_TRUE(read_phase("check", &n1, &ns1));
    TEST_ASSERT_TRUE(n1 > n0 && n1 <= n0 + 40); /* only the timed levels */

    unsigned long long a = 0, ans = 0, b = 0, bns = 0;
    TEST_ASSERT_TRUE(read_phase("lex", &a, &ans));
    velo_checkstats_begin(VELO_CHECKSTATS_LEX);
    velo_checkstats_end(VELO_CHECKSTATS_LEX);
    TEST_ASSERT_TRUE(read_phase("lex", &b, &bns));
    TEST_ASSERT_EQUAL_UINT64(a + 1, b);
}

/* An end with nothing open (recording switched on mid-phase) is a no-op. */
static void
test_unmatched_end_is_noop(void)
{
    unsigned long long a = 0, ans = 0, b = 0, bns = 0;
    TEST_ASSERT_TRUE(read_phase("lex", &a, &ans));
    velo_checkstats_end(VELO_CHECKSTATS_LEX);
    TEST_ASSERT_TRUE(read_phase("lex", &b, &bns));
    TEST_ASSERT_EQUAL_UINT64(a, b);
    TEST_ASSERT_EQUAL_UINT64(ans, bns);
}

/* The format compiler_report.sh parses, and a closing total line. */
static void
test_dump_format(void)
{
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(velo_checkstats_dump(f));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char line[256];
    char last[256] = "";
    bool lex = false;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "VELO_CHECK_STATS phase=lex n=", 29) == 0 &&
            strstr(line, " ns=") != NULL) {
            lex = true;
        }
        snprintf(last, sizeof last, "%s", line);
    }
    fclose(f);
    TEST_ASSERT_TRUE(lex);
    TEST_ASSERT_EQUAL_INT(0,
                          strncmp(last, "VELO_CHECK_STATS phase=total n=", 31));
}

/* gitea #743 S2: the loop fixpoint's pass histogram follows the phase
 * lines under its own first token (a phase reader skips it); passes at or
 * past the last bucket share it. */
static void
test_loop_histogram(void)
{
    velo_checkstats_loop(1);
    velo_checkstats_loop(3);
    velo_checkstats_loop(3);
    velo_checkstats_loop(42);
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(velo_checkstats_dump(f));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char line[256];
    bool total = false, one = false, three = false, last = false;
    bool loops_after_total = true;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "VELO_CHECK_STATS phase=total n=", 31) == 0) {
            total = true;
        } else if (strncmp(line, "VELO_CHECK_LOOPS ", 17) == 0) {
            loops_after_total = loops_after_total && total;
            one = one || strcmp(line, "VELO_CHECK_LOOPS passes=1 n=1\n") == 0;
            three =
                three || strcmp(line, "VELO_CHECK_LOOPS passes=3 n=2\n") == 0;
            last =
                last || strcmp(line, "VELO_CHECK_LOOPS passes=10+ n=1\n") == 0;
        }
    }
    fclose(f);
    TEST_ASSERT_TRUE(total);
    TEST_ASSERT_TRUE(loops_after_total);
    TEST_ASSERT_TRUE(one);
    TEST_ASSERT_TRUE(three);
    TEST_ASSERT_TRUE(last);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_off_prints_nothing);
    /* Recording on, as velo_checkstats_init does for VELO_CHECK_STATS=1
     * (set directly: no portable setenv in a test). */
    atomic_store_explicit(&velo_checkstats_on_, true, memory_order_relaxed);
    RUN_TEST(test_nested_is_self_time);
    RUN_TEST(test_deep_nesting_stays_balanced);
    RUN_TEST(test_unmatched_end_is_noop);
    RUN_TEST(test_dump_format);
    RUN_TEST(test_loop_histogram);
    return UNITY_END();
}
