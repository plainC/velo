/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_regex_run.c
 * @brief Unit tests for the one-shot `velo_regex_run*` entries: modes, step
 *        budgets, stepped runs and NUL-carrying texts.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h> /* clock */

#include "velo/lib/regex.c"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* velo_regex_run: every mode under a budget; a leftmost search spends one
 * budget across its starts (gitea #1929). */
void
test_run_budget(void)
{
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = -1;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_regex_run("(b+)", "aabbc", VELO_REGEX_RUN_LEFTMOST,
                                     0, 0, 0, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(2, groups);
    TEST_ASSERT_EQUAL_INT64(2, spans[0]);
    TEST_ASSERT_EQUAL_INT64(4, spans[1]);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run("b", "aab", VELO_REGEX_RUN_SEARCH, 0,
                                         0, 0, NULL, 0, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run("a+", "aab", VELO_REGEX_RUN_FULL, 0, 0,
                                         0, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_run("a(", "a", VELO_REGEX_RUN_MATCH, 0, 0,
                                         0, spans, 32, &groups));
    char text[4001];
    memset(text, 'a', 4000);
    text[4000] = '\0';
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_STEP_BUDGET,
                          velo_regex_run("(a|aa)*b", text,
                                         VELO_REGEX_RUN_LEFTMOST, 0, 0, 5000,
                                         spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_regex_run("(a|aa)*b", text, VELO_REGEX_RUN_LEFTMOST,
                                     0, 0, 10000000, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
    /* A text with no match costs one linear pass, not a scan of its starts:
     * 400 bytes fit 5000 steps once, not 400 times. */
    text[400] = '\0';
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_regex_run("(a|aa)*b", text, VELO_REGEX_RUN_LEFTMOST,
                                     0, 0, 5000, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
}

/* velo_regex_run_n reads text_len bytes: a NUL is a byte, `.` and the negated
 * classes match it, `$` fires only at text_len, and a text without a
 * terminator is read to its length (gitea #1961). */
void
test_run_n_reads_nul_as_a_byte(void)
{
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = -1;
    const char text[] = {'a', '\0', 'b', '\0'};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_regex_run_n("a.b", text, 3, VELO_REGEX_RUN_LEFTMOST,
                                       0, 0, 0, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT64(3, spans[1]);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_regex_run_n("a\\Db", text, 3, VELO_REGEX_RUN_FULL, 0,
                                       0, 0, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run_n("a.", text, 1, VELO_REGEX_RUN_SEARCH,
                                           0, 0, 0, NULL, 0, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups); /* nothing past the length */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run_n("b$", text, 4, VELO_REGEX_RUN_SEARCH,
                                           0, 0, 0, NULL, 0, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups); /* the trailing NUL is the last byte */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run_n("$", NULL, 0, VELO_REGEX_RUN_SEARCH,
                                           0, 0, 0, NULL, 0, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run("a.b", "a", VELO_REGEX_RUN_SEARCH, 0,
                                         0, 0, NULL, 0, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
}

/* velo_regex_run_budget is max_steps (0: the default) plus 8 a byte, or
 * exactly -max_steps when negative; velo_regex_run_left_n reports what a run
 * left, and a negative max_steps feeds that back as one budget over several
 * runs: the second of two runs the budget holds singly fails. */
void
test_run_left_carries_one_budget(void)
{
    TEST_ASSERT_EQUAL_INT64(1000 + 8 * 10, velo_regex_run_budget(1000, 10));
    TEST_ASSERT_EQUAL_INT64(VELO_CONFIG_REGEX_MAX_STEPS + 8 * 3,
                            velo_regex_run_budget(0, 3));
    TEST_ASSERT_EQUAL_INT64(777, velo_regex_run_budget(-777, 5000));
    TEST_ASSERT_EQUAL_INT64(1000 + VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE * 10,
                            velo_regex_run_line_budget(1000, 10));
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = 0;
    int64_t left = -1;
    const char *text = "aaaaaaaaaaaaaaaaaaaab";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run_left_n("(a|aa)*b", text, strlen(text),
                                                VELO_REGEX_RUN_LEFTMOST, 0, 0,
                                                -100000, spans, 32, &groups,
                                                &left));
    TEST_ASSERT_EQUAL_INT64(2, groups);
    int64_t spent = 100000 - left;
    TEST_ASSERT_TRUE(spent > 0);
    int64_t carried = spent + spent / 2;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run_left_n("(a|aa)*b", text, strlen(text),
                                                VELO_REGEX_RUN_LEFTMOST, 0, 0,
                                                -carried, spans, 32, &groups,
                                                &left));
    TEST_ASSERT_EQUAL_INT64(carried - spent, left);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_STEP_BUDGET,
                          velo_regex_run_left_n("(a|aa)*b", text, strlen(text),
                                                VELO_REGEX_RUN_LEFTMOST, 0, 0,
                                                -left, spans, 32, &groups,
                                                &left));
    TEST_ASSERT_EQUAL_INT64(0, left);
    /* a search that starts past the end spends nothing */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_regex_run_left_n("b", text, strlen(text), VELO_REGEX_RUN_LEFTMOST,
                              99, 0, -5000, spans, 32, &groups, &left));
    TEST_ASSERT_EQUAL_INT64(5000, left);
}

/* A global substitution's calls (a leftmost match from each offset of a long
 * text) cost the work between the offset and the match, not the text: 100k
 * calls over 16 MB. A strlen of the text per call is 1.6 TB of
 * memory traffic (about 14 s) and fails the clock. */
void
test_run_n_calls_do_not_read_the_whole_text(void)
{
    size_t n = (size_t)16 * 1024 * 1024;
    char *text = malloc(n);
    TEST_ASSERT_NOT_NULL(text);
    memset(text, 'a', n);
    for (size_t i = 0; i < n; i += 20) {
        text[i] = 'x';
    }
    clock_t t0 = clock();
    int64_t from = 0;
    int calls = 0;
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = 0;
    while (calls < 100000) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_regex_run_n("x", text, n,
                                               VELO_REGEX_RUN_LEFTMOST, from, 0,
                                               0, spans, 32, &groups));
        TEST_ASSERT_EQUAL_INT64(1, groups);
        from = spans[1];
        calls++;
    }
    TEST_ASSERT_EQUAL_INT64(20 * 100000 - 19, from);
    TEST_ASSERT_TRUE((double)(clock() - t0) / CLOCKS_PER_SEC < 5.0);
    free(text);
}

/* A stepped run's verdict under a budget of @p steps, in quanta of 64. */
static velo_error_code_t
run_stepped(const char *pat, const char *text, velo_regex_run_mode_t mode,
            int64_t steps, int64_t *spans, int64_t *groups, int *quanta)
{
    velo_regex_run_t *r = NULL;
    velo_error_code_t e =
        velo_regex_run_create(pat, text, mode, 0, 0, steps, &r);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    *quanta = 1;
    while (!velo_regex_run_step(r, 64)) {
        (*quanta)++;
    }
    e = velo_regex_run_result(r, spans, 32, groups);
    velo_regex_run_destroy(r);
    return e;
}

/* The smallest max_steps under which velo_regex_run answers @p mode. */
static int64_t
least_budget(const char *pat, const char *text, velo_regex_run_mode_t mode)
{
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = 0;
    int64_t lo = 1;
    int64_t hi = 1 << 24;
    while (lo < hi) {
        int64_t mid = lo + (hi - lo) / 2;
        if (velo_regex_run(pat, text, mode, 0, 0, mid, spans, 32, &groups) ==
            VELO_SUCCESS) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return lo;
}

/* A match run in quanta (velo_regex_run_create/_step) answers as the run in
 * one go: the same spans, and under the least budget that answers, the same
 * verdict on both sides of it, so the budget fails at the same step however
 * the match is cut (gitea #1929, DEC-1929-5). */
void
test_run_stepped_matches_the_run(void)
{
    static char text[3001];
    memset(text, 'a', sizeof text - 1);
    text[sizeof text - 2] = 'b';
    text[sizeof text - 1] = '\0';
    const char *pats[] = {"(a|aa)*b", "(a+)(b)", "x|(a*)b"};
    velo_regex_run_mode_t modes[] = {VELO_REGEX_RUN_SEARCH,
                                     VELO_REGEX_RUN_MATCH, VELO_REGEX_RUN_FULL,
                                     VELO_REGEX_RUN_LEFTMOST};
    int edges = 0;
    for (size_t p = 0; p < sizeof pats / sizeof pats[0]; p++) {
        for (size_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
            int64_t least = least_budget(pats[p], text, modes[m]);
            int64_t want[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
            int64_t got[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
            int64_t want_groups = -1;
            int64_t got_groups = -2;
            int quanta = 0;
            TEST_ASSERT_EQUAL_INT(
                VELO_SUCCESS, velo_regex_run(pats[p], text, modes[m], 0, 0,
                                             least, want, 32, &want_groups));
            TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                                  run_stepped(pats[p], text, modes[m], least,
                                              got, &got_groups, &quanta));
            TEST_ASSERT_TRUE_MESSAGE(quanta > 10, "the run was not cut");
            TEST_ASSERT_EQUAL_INT64(want_groups, got_groups);
            if (modes[m] != VELO_REGEX_RUN_SEARCH && want_groups > 0) {
                TEST_ASSERT_EQUAL_INT64_ARRAY(want, got,
                                              (size_t)(2 * want_groups));
            }
            if (least > 1) {
                edges++;
                TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_STEP_BUDGET,
                                      run_stepped(pats[p], text, modes[m],
                                                  least - 1, got, &got_groups,
                                                  &quanta));
                TEST_ASSERT_EQUAL_INT64(0, got_groups);
            }
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(edges >= 4, "too few runs reach their budget");
}

/* A search stops at its first accept: a `.*`-wrapped pass never runs out
 * of threads, so without the stop it reads to the end of the text, and a
 * caller walking the matches of a long line (sed's s///g) goes quadratic.
 * Here each byte past the match costs about 200 steps, far past the
 * per-byte allowance, so a modest budget holds only when the pass stops. */
void
test_run_stops_at_the_first_accept(void)
{
    static char text[100002];
    memset(text, 'b', sizeof text - 1);
    text[0] = 'a';
    text[sizeof text - 1] = '\0';
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = -1;
    const char *pat = "a|(?:b?){100}c";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run(pat, text, VELO_REGEX_RUN_SEARCH, 0, 0,
                                         10000, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_run(pat, text, VELO_REGEX_RUN_LEFTMOST, 0,
                                         0, 10000, spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(1, groups);
    TEST_ASSERT_EQUAL_INT64(0, spans[0]);
    TEST_ASSERT_EQUAL_INT64(1, spans[1]);
}

/* Each run over the text costs the program's size first (its work lists
 * are cleared per run), so a leftmost search whose starts each die at once
 * cannot clear a 60000-instruction program's lists at every one of 20000
 * starts for nearly nothing. */
void
test_run_charges_each_start(void)
{
    static char text[20002];
    memset(text, 'z', sizeof text - 2);
    text[sizeof text - 2] = 'b';
    text[sizeof text - 1] = '\0';
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = -1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_STEP_BUDGET,
                          velo_regex_run("c(?:a?){30000}|b", text,
                                         VELO_REGEX_RUN_LEFTMOST, 0, 0, 1000000,
                                         spans, 32, &groups));
    TEST_ASSERT_EQUAL_INT64(0, groups);
}

/* The epsilon closure a byte expands is charged, not only the threads it
 * starts from: 20000 optional `a`s expand 40000 instructions at each byte.
 * Over `b`s a search keeps ONE thread alive (its `.*`) and still expands
 * them all, so a charge of the live threads alone never spends the budget;
 * an anchored run needs the `a`s to stay alive. */
void
test_run_budget_charges_epsilon(void)
{
    static char bs[4097];
    static char as[4097];
    memset(bs, 'b', 4096);
    memset(as, 'a', 4096);
    bs[4096] = '\0';
    as[4096] = '\0';
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = -1;
    const struct {
        velo_regex_run_mode_t mode;
        const char *text;
    } runs[] = {{VELO_REGEX_RUN_SEARCH, bs},
                {VELO_REGEX_RUN_LEFTMOST, bs},
                {VELO_REGEX_RUN_MATCH, as},
                {VELO_REGEX_RUN_FULL, as}};
    for (size_t i = 0; i < sizeof runs / sizeof runs[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_STEP_BUDGET,
                              velo_regex_run("(?:a?){20000}c", runs[i].text,
                                             runs[i].mode, 0, 0, 1000000, spans,
                                             32, &groups));
        TEST_ASSERT_EQUAL_INT64(0, groups);
    }
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_run_budget);
    RUN_TEST(test_run_budget_charges_epsilon);
    RUN_TEST(test_run_stops_at_the_first_accept);
    RUN_TEST(test_run_charges_each_start);
    RUN_TEST(test_run_stepped_matches_the_run);
    RUN_TEST(test_run_n_reads_nul_as_a_byte);
    RUN_TEST(test_run_left_carries_one_budget);
    RUN_TEST(test_run_n_calls_do_not_read_the_whole_text);

    return UNITY_END();
}
