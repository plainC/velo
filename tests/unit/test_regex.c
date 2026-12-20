/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_regex.c
 * @brief Unit tests for the Thompson/Pike NFA regex engine.
 *
 * Compiles patterns, then drives the streaming matcher coroutine by injecting
 * the subject text (NUL-terminated) into the task mailbox and checking the
 * yield/success/failure status plus capture offsets.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h> /* clock */

#include "velo/core/thread.h" /* velo_thread_spawn, velo_thread_join */
#include "velo/lib/regex.c"
#include "velo/mailbox.h"

#include "unity.h"

/* ========================================================================== */
/* Fixtures                                                                   */
/* ========================================================================== */

#define MBOX_CAP 8

static velo_regex_task_t g_task;
static velo_regex_thread_t g_clist[VELO_CONFIG_REGEX_MAX_THREADS];
static velo_regex_thread_t g_nlist[VELO_CONFIG_REGEX_MAX_THREADS];
static velo_regex_t *g_prog;

void
setUp(void)
{
    g_prog = NULL;
    memset(&g_task, 0, sizeof(g_task));
    g_task.header.mailbox.head = 0;
    g_task.header.mailbox.tail = 0;
    g_task.header.mailbox.mask = MBOX_CAP - 1;
    g_task.header.mailbox.storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * MBOX_CAP);
}

void
tearDown(void)
{
    velo_task_mailbox_drain(&g_task.header.mailbox);
    velo_task_mailbox_destroy(&g_task.header.mailbox);
    velo_regex_destroy(g_prog);
    g_prog = NULL;
}

/* ========================================================================== */
/* Helpers                                                                   */
/* ========================================================================== */

/** Compiles @p pattern (token 7) into g_prog and binds the matcher task. */
static void
prepare(const char *pattern)
{
    velo_error_code_t e =
        velo_regex_compile(pattern, strlen(pattern), 7, &g_prog);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_NOT_NULL(g_prog);
    velo_regex_task_init(&g_task, g_prog, g_clist, g_nlist,
                         VELO_CONFIG_REGEX_MAX_THREADS);
}

/** Pushes @p str into the mailbox, optionally including its '\0' terminator. */
static void
inject(const char *str, bool with_nul)
{
    velo_message_envelope_t *env = malloc(sizeof(*env));
    TEST_ASSERT_NOT_NULL(env);
    size_t n = strlen(str);
    memcpy(env->payload, str, n);
    if (with_nul) {
        env->payload[n] = '\0';
        n += 1;
    }
    env->payload_size = n;

    velo_task_mailbox_t *m = &g_task.header.mailbox;
    m->storage[m->tail & m->mask] = env;
    m->tail++;
}

/** Compiles @p pattern, matches @p input in one shot, returns the status. */
static velo_task_status_t
match(const char *pattern, const char *input)
{
    prepare(pattern);
    inject(input, true);
    return g_task.header.base.run_fn(&g_task.header.base);
}

/* ========================================================================== */
/* Compilation                                                                */
/* ========================================================================== */

void
test_compile_rejects_null_pattern(void)
{
    velo_regex_t *p = (velo_regex_t *)0x1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_regex_compile(NULL, 0, 0, &p));
    TEST_ASSERT_NULL(p);
}

void
test_compile_literal_layout(void)
{
    prepare("abc");
    /* GROUP_START(0), CHAR a, CHAR b, CHAR c, GROUP_END(0), MATCH */
    TEST_ASSERT_EQUAL_INT(6, g_prog->size);
    TEST_ASSERT_EQUAL_INT(VELO_RE_GROUP_START, g_prog->code[0].opcode);
    TEST_ASSERT_EQUAL_INT(VELO_RE_MATCH, g_prog->code[5].opcode);
}

void
test_destroy_null_is_safe(void)
{
    velo_regex_destroy(NULL);
}

/* ========================================================================== */
/* Literal matching + start anchoring                                         */
/* ========================================================================== */

void
test_literal_match(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("abc", "abc"));
}

void
test_literal_match_token_reported(void)
{
    match("abc", "abc");
    TEST_ASSERT_EQUAL_INT(7, g_task.match_token);
}

void
test_match_need_not_consume_all_input(void)
{
    /* Start-anchored, but the tail "xyz" need not be consumed. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("abc", "abcxyz"));
}

void
test_no_match_when_not_at_start(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("abc", "xabc"));
}

void
test_no_match_extra_leading_char(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("abc", "aabc"));
}

/* ========================================================================== */
/* Capture groups                                                             */
/* ========================================================================== */

void
test_group_capture_offsets(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(abc)", "abc"));
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(3, g_task.submatch[1].end);
}

void
test_group0_is_whole_match(void)
{
    match("(abc)", "abc");
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(3, g_task.submatch[0].end);
}

/* ========================================================================== */
/* Quantifiers and alternation                                                */
/* ========================================================================== */

void
test_plus_quantifier(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a+", "aaa"));
}

void
test_plus_requires_one(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a+", "b"));
}

void
test_star_quantifier_zero(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("ab*c", "ac"));
}

void
test_star_quantifier_many(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("ab*c", "abbbc"));
}

void
test_optional_present_and_absent(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("ab?c", "abc"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("ab?c", "ac"));
}

void
test_alternation(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|b", "a"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|b", "b"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a|b", "c"));
}

/* ========================================================================== */
/* Character classes and escapes                                              */
/* ========================================================================== */

void
test_inclusive_class(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[abc]", "b"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[abc]", "d"));
}

void
test_range_class(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[a-c]+", "abc"));
}

void
test_exclusive_class(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^a-c]+", "xyz"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^a-c]+", "a"));
}

/* Regression: an exclusive class must reject EVERY member, not just the first.
 * The matcher used to accept on the first MISMATCH, so `[^ab]` behaved like
 * `[^a]` — `b` (and every member after the first) leaked through. It surfaced
 * in the lexer: a string/char literal `"\\"` / `'\\'` over-matched to the next
 * quote because the rule's two-member class `[^"\\]` stopped excluding the
 * backslash. */
void
test_exclusive_class_multi_member(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^ab]", "c"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^ab]", "a"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^ab]", "b"));
    tearDown();
    setUp();
    /* the two-member backslash class from the string/char lexer rules */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^\"\\\\]", "\\"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^\"\\\\]", "\""));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^\"\\\\]", "z"));
    tearDown();
    setUp();
    /* a range followed by a literal member: the literal must still exclude */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^a-cx]", "x"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^a-cx]", "b"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^a-cx]", "y"));
    tearDown();
    setUp();
    /* a shorthand PREDICATE member before a literal: the digit is excluded (the
     * predicate itself) and the trailing 'x' must still exclude (advancing past
     * the predicate on a non-digit), while a plain letter matches. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^\\dx]", "5"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^\\dx]", "x"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^\\dx]", "y"));
}

/* velo_regex_search_group: UNANCHORED leftmost capture extraction. The offset
 * scan seeds each position's context, so `^` still anchors to the true start
 * and
 * `\b` sees the real preceding byte — the correctness a naive per-suffix rerun
 * (fresh buffer at each offset) would lose. The result is a per-thread buffer
 * valid until the next call, so each assertion reads it before the next call.
 */
void
test_search_group_leftmost_and_anchors(void)
{
    /* leftmost match anywhere, correct groups */
    TEST_ASSERT_EQUAL_STRING(
        "12", velo_regex_search_group("(\\d+)-(\\d+)", "xx 12-345", 1));
    TEST_ASSERT_EQUAL_STRING(
        "345", velo_regex_search_group("(\\d+)-(\\d+)", "xx 12-345", 2));
    /* ^ anchors to the TRUE start, not each scan offset */
    TEST_ASSERT_EQUAL_STRING("", velo_regex_search_group("^(\\d+)", "x12", 1));
    TEST_ASSERT_EQUAL_STRING("12",
                             velo_regex_search_group("^(\\d+)", "12x", 1));
    /* \b sees real left context: no boundary before "cat" inside "scatter" */
    TEST_ASSERT_EQUAL_STRING("",
                             velo_regex_search_group("\\b(cat)", "scatter", 1));
    TEST_ASSERT_EQUAL_STRING("cat",
                             velo_regex_search_group("\\b(cat)", "a cat", 1));
    /* no match -> "" */
    TEST_ASSERT_EQUAL_STRING("", velo_regex_search_group("(\\d+)", "abc", 1));
    /* group 0 is the whole leftmost match */
    TEST_ASSERT_EQUAL_STRING(
        "12-345", velo_regex_search_group("(\\d+)-(\\d+)", "xx 12-345", 0));
}

/* velo_regex_search_span: [start, end) of group n of the leftmost match; both
 * outs are (-1, -1) whenever it returns 0. */
void
test_search_span_leftmost_and_misses(void)
{
    int64_t s = 7;
    int64_t e = 7;
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_span("(\\d+)-(\\d+)", "xx 12-345", 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(3, s);
    TEST_ASSERT_EQUAL_INT64(9, e);
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_span("(\\d+)-(\\d+)", "xx 12-345", 2, &s, &e));
    TEST_ASSERT_EQUAL_INT64(6, s);
    TEST_ASSERT_EQUAL_INT64(9, e);
    /* an empty match at the start is a real span */
    TEST_ASSERT_EQUAL_INT64(1,
                            velo_regex_search_span("(x*)", "abc", 1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(0, s);
    TEST_ASSERT_EQUAL_INT64(0, e);
    /* no match, n out of range, negative n, non-participating group, a bad
     * pattern: all (-1, -1) and 0 */
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_regex_search_span("(\\d+)", "abc", 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    s = e = 7;
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_regex_search_span("(\\d+)", "a12", 5, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    s = e = 7;
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span("(\\d+)", "a12", -1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    s = e = 7;
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_regex_search_span("(a)|(b)", "b", 1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    s = e = 7;
    TEST_ASSERT_EQUAL_INT64(0, velo_regex_search_span("(", "(", 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    /* ^ and \\b keep their true context */
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span("^(\\d+)", "x12", 1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span("\\b(cat)", "scatter", 1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_span("\\b(cat)", "a cat", 1, &s, &e));
    TEST_ASSERT_EQUAL_INT64(2, s);
    TEST_ASSERT_EQUAL_INT64(5, e);
}

void
test_search_span_from_starts_inside_the_text(void)
{
    int64_t s = 7;
    int64_t e = 7;
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_span_from("a", "aba", 1, 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(2, s);
    TEST_ASSERT_EQUAL_INT64(3, e);
    /* the bytes before `from` are context: ^ cannot match there, \\b sees the
     * letter before */
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span_from("^a", "aa", 1, 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
    TEST_ASSERT_EQUAL_INT64(-1, e);
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span_from("\\bb", "ab", 1, 0, &s, &e));
    /* `from` at the end can match the empty string; past it, or negative,
     * cannot */
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_span_from("x*", "ab", 2, 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(2, s);
    TEST_ASSERT_EQUAL_INT64(2, e);
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span_from("x*", "ab", 3, 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, e);
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_span_from("x*", "ab", -1, 0, &s, &e));
    TEST_ASSERT_EQUAL_INT64(-1, s);
}

/* One search answers every group's span: (-1, -1) for a group that did not
 * take part, 0 for no match; `cap` bounds what is written. */
void
test_search_spans_from_answers_every_group(void)
{
    int64_t sp[8] = {7, 7, 7, 7, 7, 7, 7, 7};
    TEST_ASSERT_EQUAL_INT64(
        3, velo_regex_search_spans_from("(\\d+)(x)?", "ab 12 34x", 5, sp, 8));
    int64_t want[6] = {6, 9, 6, 8, 8, 9};
    TEST_ASSERT_EQUAL_INT64_ARRAY(want, sp, 6);
    TEST_ASSERT_EQUAL_INT64(
        3, velo_regex_search_spans_from("(\\d+)(x)?", "ab 12", 0, sp, 8));
    int64_t absent[6] = {3, 5, 3, 5, -1, -1};
    TEST_ASSERT_EQUAL_INT64_ARRAY(absent, sp, 6);
    TEST_ASSERT_EQUAL_INT64(
        1, velo_regex_search_spans_from("(\\d+)(x)?", "ab 12", 0, sp, 3));
    TEST_ASSERT_EQUAL_INT64(
        0, velo_regex_search_spans_from("\\d", "ab", 0, sp, 8));
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_regex_search_spans_from("a(", "a(", 0, sp, 8));
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_regex_search_spans_from("a", "a", 2, sp, 8));
}

/* The one-shot wrappers share a bounded cache of compiled programs: more
 * patterns than it holds, interleaved and repeated, each still answers as its
 * own (an eviction never hands one pattern another's program). */
void
test_one_shot_cache_evicts_and_answers_each_pattern(void)
{
    char pat[16];
    char text[96];
    for (int round = 0; round < 3; round++) {
        for (int i = 1; i <= 80; i++) {
            snprintf(pat, sizeof pat, "^a{%d}$", i);
            memset(text, 'a', (size_t)i + 1);
            text[i + 1] = '\0';
            TEST_ASSERT_EQUAL_INT64(0, velo_regex_fullmatch(pat, text));
            text[i] = '\0';
            TEST_ASSERT_EQUAL_INT64(1, velo_regex_fullmatch(pat, text));
            TEST_ASSERT_EQUAL_INT64(1, velo_regex_search(pat, text));
            TEST_ASSERT_EQUAL_INT64(0, velo_regex_group_count(pat));
        }
    }
}

/* Threads share the cache: more patterns than it holds, every thread taking
 * them in its own order, so entries are evicted while others are held and,
 * with every slot held, a caller compiles its own program. Each answer is
 * checked; the nightly TSan and ASan builds watch the lock and the holder
 * counts. */
enum { RX_STRESS_THREADS = 8, RX_STRESS_PATTERNS = 48 };

static atomic_int g_rx_stress_wrong;

static void *
rx_stress_run(void *arg)
{
    int id = (int)(intptr_t)arg;
    char pat[32];
    char text[64];
    for (int round = 0; round < 20; round++) {
        for (int i = 1; i <= RX_STRESS_PATTERNS; i++) {
            int k = (i + id * 7) % RX_STRESS_PATTERNS + 1;
            snprintf(pat, sizeof pat, "(a{%d})(b)?$", k);
            memset(text, 'a', (size_t)k);
            text[k] = 'b';
            text[k + 1] = '\0';
            int64_t sp[8];
            int64_t g = velo_regex_search_spans_from(pat, text, 0, sp, 8);
            bool right = g == 3 && sp[2] == 0 && sp[3] == k && sp[4] == k &&
                         velo_regex_fullmatch(pat, text) == 1 &&
                         velo_regex_search("a$", text) == 0;
            if (!right) {
                atomic_fetch_add(&g_rx_stress_wrong, 1);
            }
        }
    }
    return NULL;
}

void
test_one_shot_cache_is_shared_by_threads(void)
{
    velo_thread_t t[RX_STRESS_THREADS];
    for (int i = 0; i < RX_STRESS_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&t[i], rx_stress_run, (void *)(intptr_t)i));
    }
    for (int i = 0; i < RX_STRESS_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&t[i]));
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_rx_stress_wrong));
}

void
test_digit_escape(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\d+", "123"));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\d+", "x"));
}

void
test_escaped_literal_dot(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\.", "."));
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\.", "x"));
}

/* ========================================================================== */
/* Ported regression cases (from the original tests.def)                      */
/* ========================================================================== */

void
test_original_float_with_class_prefix(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match("([^a-c]+)a\\d+\\.\\d+", "xxxa44.56"));
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(3, g_task.submatch[1].end); /* "xxx" */
}

void
test_original_float_capture(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match("(\\d+\\.\\d+)", "11.2"));
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[1].end); /* "11.2" */
}

void
test_original_float_requires_leading_digit(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          match("(\\d+\\.\\d+)", ".2"));
}

/* ========================================================================== */
/* Streaming behaviour                                                        */
/* ========================================================================== */

void
test_streaming_yields_then_matches(void)
{
    prepare("(\\d+\\.\\d+)");

    inject("11", false); /* partial: no terminator yet */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          g_task.header.base.run_fn(&g_task.header.base));

    inject(".2", true); /* rest of the subject + '\0' */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          g_task.header.base.run_fn(&g_task.header.base));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[1].end);
}

void
test_streaming_program_grows_past_initial_capacity(void)
{
    /* A program larger than VELO_CONFIG_REGEX_MAX_INSTR must also match through
     * the streaming matcher, whose pc-indexed dedup arrays are sized to the
     * program. The caller-owned work lists must be sized to the program too. */
    enum { N = VELO_CONFIG_REGEX_MAX_INSTR + 64 };
    char pat[N + 1];
    memset(pat, 'a', N);
    pat[N] = '\0';

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_compile(pat, N, 7, &g_prog));
    TEST_ASSERT_GREATER_THAN_size_t(VELO_CONFIG_REGEX_MAX_INSTR, g_prog->size);

    size_t cap = g_prog->size;
    velo_regex_thread_t *clist = malloc(cap * sizeof(*clist));
    velo_regex_thread_t *nlist = malloc(cap * sizeof(*nlist));
    TEST_ASSERT_NOT_NULL(clist);
    TEST_ASSERT_NOT_NULL(nlist);
    velo_regex_task_init(&g_task, g_prog, clist, nlist, cap);

    /* Feed N 'a's in <=payload-sized chunks, draining each so the cap-8 mailbox
     * never overflows; the matcher yields between chunks. */
    char chunk[48];
    memset(chunk, 'a', sizeof(chunk) - 1);
    chunk[sizeof(chunk) - 1] = '\0';
    size_t fed = 0;
    while (fed < N) {
        size_t n =
            (N - fed < sizeof(chunk) - 1) ? (N - fed) : sizeof(chunk) - 1;
        char tmp[sizeof(chunk)];
        memcpy(tmp, chunk, n);
        tmp[n] = '\0';
        inject(tmp, false);
        velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
        TEST_ASSERT_NOT_EQUAL(VELO_TASK_STATUS_FAILURE, s);
        fed += n;
    }

    inject("", true); /* end-of-text '\0' */
    velo_task_status_t st = velo_task_drive(&g_task.header.base, 0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    TEST_ASSERT_EQUAL_UINT(N, g_task.submatch[0].end);

    free(clist);
    free(nlist);
}

/* ========================================================================== */
/* Edge cases: empty pattern, dot, greedy length                              */
/* ========================================================================== */

/** Resets the fixture so several independent matches can run in one test. */
static void
reset(void)
{
    tearDown();
    setUp();
}

void
test_empty_pattern_matches_at_start(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("", "abc"));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].end);
}

void
test_empty_pattern_matches_empty_input(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("", ""));
}

void
test_dot_matches_one_any(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a.c", "axc"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a.c", "ac"));
    reset();
    /* the streaming terminator is not a byte `.` can consume */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a.", "a"));
}

void
test_dot_star_is_greedy(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match(".*c", "aaac"));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[0].end);
}

void
test_star_match_is_greedy_length(void)
{
    /* a* on "aaab" matches the longest run "aaa". */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a*", "aaab"));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(3, g_task.submatch[0].end);
}

/* ========================================================================== */
/* Multiple and nested capture groups                                         */
/* ========================================================================== */

void
test_two_capture_groups(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match("(\\d+)\\.(\\d+)", "11.22"));
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(2, g_task.submatch[1].end); /* "11" */
    TEST_ASSERT_TRUE(g_task.submatch[2].valid);
    TEST_ASSERT_EQUAL_UINT(3, g_task.submatch[2].start);
    TEST_ASSERT_EQUAL_UINT(5, g_task.submatch[2].end); /* "22" */
}

void
test_nested_groups(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("((ab))", "ab"));
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_TRUE(g_task.submatch[2].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(2, g_task.submatch[1].end);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[2].start);
    TEST_ASSERT_EQUAL_UINT(2, g_task.submatch[2].end);
}

void
test_group_plus_matches(void)
{
    /* A quantified group matches; group 0 spans the whole match. Per-iteration
     * capture of a quantified group is imprecise by design (the capture set is
     * shared across NFA threads), so group 1's offsets are not asserted. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)+", "abab"));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[0].end);
}

void
test_group_star_matches(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)*c", "c"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)*c", "abc"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)*c", "ababc"));
}

void
test_group_star_zero_iterations_uncaptured(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)*c", "c"));
    TEST_ASSERT_FALSE(g_task.submatch[1].valid);
}

void
test_group_optional(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)?c", "abc"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab)?c", "c"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("(ab)?c", "abx"));
}

void
test_grouped_left_alternation(void)
{
    /* Alternation where the left operand is a multi-instruction group. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(xy)|z", "xy"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(xy)|z", "z"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("(xy)|z", "q"));
}

void
test_chained_alternation(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|b|c", "a"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|b|c", "b"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|b|c", "c"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a|b|c", "d"));
}

void
test_alternation_grouped_right_operand(void)
{
    /* Right operand is a multi-instruction group. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|(bc)", "a"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|(bc)", "bc"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a|(bc)", "b"));
}

void
test_nested_alternation(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(a|b)|c", "a"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a|(b|c)", "c"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a|(b|c)", "d"));
}

void
test_alternation_under_quantifier(void)
{
    /* Multi-byte alternatives repeated: (ab|cd)+ over "abcdab". */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match("(ab|cd)+", "abcdab"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab|cd)+", "cd"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("(ab|cd)+", "ax"));
}

void
test_alternation_inside_group(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(a|b)c", "ac"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(a|b)c", "bc"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("(a|b)c", "cc"));
}

/* ========================================================================== */
/* Richer character classes                                                   */
/* ========================================================================== */

void
test_class_multiple_ranges(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[a-cx-z]", "b"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[a-cx-z]", "y"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[a-cx-z]", "m"));
}

void
test_class_mixed_literal_and_range(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[a-c0]", "0"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[a-c0]", "a"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[a-c0]", "5"));
}

/* ========================================================================== */
/* Escape predicate classes and escaped metacharacters                        */
/* ========================================================================== */

void
test_word_escape(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\w+", "foo_1"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\w", "!"));
}

void
test_non_word_escape(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\W", "!"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\W", "a"));
}

void
test_space_escapes(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\s", " "));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\S", "x"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\s", "x"));
}

void
test_escaped_metacharacters(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\(", "("));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\)", ")"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\+", "+"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\\\", "\\"));
}

void
test_escaped_tab(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\t", "\t"));
}

/* ========================================================================== */
/* Compile-time syntax errors                                                 */
/* ========================================================================== */

void
test_compile_unbalanced_open_paren(void)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_compile("(abc", 4, 0, &p));
    TEST_ASSERT_NULL(p);
}

void
test_compile_unclosed_char_class(void)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_compile("[abc", 4, 0, &p));
    TEST_ASSERT_NULL(p);
}

void
test_compile_nested_char_class(void)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_compile("[a[b]", 5, 0, &p));
    TEST_ASSERT_NULL(p);
}

void
test_compile_parens_in_char_class(void)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_compile("[a(b]", 5, 0, &p));
    TEST_ASSERT_NULL(p);
}

void
test_compile_unsupported_escape(void)
{
    static const char *const bad[] = {"\\p{L}", "\\P{L}", "[\\p]", "[\\b]",
                                      "[\\B]",  "a\\1",   "\\A"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        velo_regex_t *p = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_REGEX_SYNTAX,
            velo_regex_compile(bad[i], strlen(bad[i]), 0, &p));
        TEST_ASSERT_NULL(p);
    }
}

void
test_compile_too_many_groups(void)
{
    /* group 0 is implicit, so MAX_GROUPS-1 explicit groups is the limit. */
    char buf[4 * VELO_CONFIG_REGEX_MAX_GROUPS + 1];

    size_t n = 0;
    for (int i = 0; i < VELO_CONFIG_REGEX_MAX_GROUPS - 1; i++) {
        buf[n++] = '(';
        buf[n++] = 'a';
        buf[n++] = ')';
    }
    buf[n] = '\0';

    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_compile(buf, n, 0, &p));
    velo_regex_destroy(p);
    p = NULL;

    /* One more group exceeds the limit. */
    buf[n++] = '(';
    buf[n++] = 'a';
    buf[n++] = ')';
    buf[n] = '\0';
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_TOO_MANY_GROUPS,
                          velo_regex_compile(buf, n, 0, &p));
    TEST_ASSERT_NULL(p);
}

/* The program cap (gitea #1929): nested counted bounds multiply, so the
 * product is judged at each `{` BEFORE expanding; the 25-byte probe is refused
 * without building its 10^9 instructions, under the default cap and with the
 * code that names it. */
void
test_compile_program_cap(void)
{
    static const struct {
        const char *pattern;
        int64_t cap;
        velo_error_code_t want;
        size_t at;
    } rows[] = {
        {"a{97}", 100, VELO_SUCCESS, 0},
        {"a{98}", 100, VELO_ERROR_REGEX_PROGRAM_FULL, 5},
        {"(a{3}){8}", 30, VELO_ERROR_REGEX_PROGRAM_FULL, 6},
        {"(a{2}){5}", 30, VELO_SUCCESS, 0},
        {"a{65533}", 0, VELO_SUCCESS, 0},
        {"a{65536}", 0, VELO_ERROR_REGEX_PROGRAM_FULL, 1},
        {"((a{1000}){1000}){1000}", 0, VELO_ERROR_REGEX_PROGRAM_FULL, 10},
        /* A cap past RX_MAX_PROGRAM_LIMIT (2^30) is that limit: the product
         * still refuses. */
        {"((a{1000}){1000}){3000}", INT64_MAX, VELO_ERROR_REGEX_PROGRAM_FULL,
         17},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_regex_syntax_error_t e = {0, NULL};
        velo_error_code_t rc = velo_regex_check_limited(
            rows[i].pattern, strlen(rows[i].pattern), rows[i].cap, &e);
        TEST_ASSERT_EQUAL_INT_MESSAGE(rows[i].want, rc, rows[i].pattern);
        if (rows[i].want != VELO_SUCCESS) {
            TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[i].at, e.offset,
                                             rows[i].pattern);
            TEST_ASSERT_EQUAL_STRING("pattern too large", e.rule);
        }
    }
    /* Work a bound throws away counts too: a `{0}` nest keeps no program. */
    velo_regex_syntax_error_t w = {0, NULL};
    const char *zero = "(?:(?:(?:a{20000}){0}){20000}){1}";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_PROGRAM_FULL,
                          velo_regex_check(zero, strlen(zero), &w));
    TEST_ASSERT_EQUAL_size_t(10, w.offset);
    /* A `{1}` or `{0,1}` keeps the copy it parsed, so a deep chain of them
     * compiles in linear work. */
    char chain[16 * 64 + 2];
    size_t at = 0;
    for (int d = 0; d < 64; d++) {
        memcpy(chain + at, "(?:", 3);
        at += 3;
    }
    chain[at++] = 'a';
    for (int d = 0; d < 64; d++) {
        const char *close = d % 2 ? "){1}" : "){0,1}";
        size_t n = strlen(close);
        memcpy(chain + at, close, n);
        at += n;
    }
    chain[at] = '\0';
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_check(chain, strlen(chain), &w));
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_REGEX_PROGRAM_FULL,
        velo_regex_compile("((a{1000}){1000}){1000}", 23, 0, &p));
    TEST_ASSERT_NULL(p);
    TEST_ASSERT_EQUAL_INT64(0, velo_regex_search("(a{1000}){1000}", "a"));
}

/* A long alternation compiles in linear time: joining the branches' out lists
 * is O(1) (gitea #1939). 32000 branches took about 0.76 s of CPU with a join
 * that walked the list (Debug and Release alike) and take about 2 ms now (10
 * ms under ASan). clock() is CPU time on POSIX, so load does not decide; on
 * MSVC it is wall time, which the margin covers. */
void
test_compile_long_alternation_linear(void)
{
    const size_t branches = 32000;
    const size_t len = 2 * branches - 1;
    char *p = malloc(len + 1);
    TEST_ASSERT_NOT_NULL(p);
    for (size_t i = 0; i < branches; i++) {
        p[2 * i] = 'a';
        p[2 * i + 1] = '|';
    }
    p[len] = '\0';
    velo_regex_syntax_error_t e = {0, NULL};
    clock_t t0 = clock();
    velo_error_code_t rc = velo_regex_check(p, len, &e);
    double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC;
    free(p);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_TRUE_MESSAGE(cpu < 0.15, "a 32000-branch alternation took "
                                         "0.15 s of CPU or more to compile");
}

/* ========================================================================== */
/* Bounded repetition {n,m}                                                   */
/* ========================================================================== */

void
test_repeat_exact(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{3}", "aaa"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a{3}", "aa"));
    reset();
    /* Start-anchored, longest: matches the first 3 of "aaaa". */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{3}", "aaaa"));
}

void
test_repeat_range(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{2,4}", "aa"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{2,4}", "aaaa"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a{2,4}", "a"));
}

void
test_repeat_open_ended(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{2,}", "aaaaa"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a{2,}", "a"));
}

void
test_repeat_on_class(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[0-9]{3}", "123"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[0-9]{3}", "12"));
}

void
test_repeat_on_group(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(ab){2}", "abab"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("(ab){2}", "ab"));
}

void
test_brace_not_a_bound_is_literal(void)
{
    /* "{" not followed by a digit is an ordinary byte. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a{x", "a{x"));
}

/* ========================================================================== */
/* Character-class shorthands [\d] etc.                                       */
/* ========================================================================== */

void
test_class_shorthand_digit(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[\\d]+", "123"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[\\d]+", "x"));
}

void
test_class_shorthand_mixed_hex(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[\\dA-F]+", "1F"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[\\dA-F]+", "9"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[\\dA-F]+", "G"));
}

void
test_class_negated_shorthand(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[^\\d]", "x"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[^\\d]", "5"));
}

/* ========================================================================== */
/* Non-destructive buffer match (velo_regex_exec)                             */
/* ========================================================================== */

void
test_exec_length_and_captures(void)
{
    const char *pat = "(\\d+)\\.(\\d+)";
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_compile(pat, strlen(pat), 1, &p));

    velo_regex_match_t r = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_exec(p, "11.22xyz", 8, &r));
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_EQUAL_UINT(5, r.length); /* "11.22" only */
    TEST_ASSERT_EQUAL_INT(1, r.token);
    TEST_ASSERT_TRUE(r.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, r.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(2, r.submatch[1].end);
    TEST_ASSERT_EQUAL_UINT(3, r.submatch[2].start);
    TEST_ASSERT_EQUAL_UINT(5, r.submatch[2].end);

    velo_regex_destroy(p);
}

void
test_exec_program_grows_past_initial_capacity(void)
{
    /* VELO_CONFIG_REGEX_MAX_INSTR is the compiler's initial buffer size, not a
     * cap: a pattern needing more instructions must compile (rx_emit grows the
     * buffer) and match (rx_run_buffer sizes its work lists to the program,
     * heap-allocating past the stack fast-path). A literal of N bytes emits N
     * CHAR instructions plus the group/match scaffolding. */
    enum { N = VELO_CONFIG_REGEX_MAX_INSTR + 64 };
    char pat[N + 1];
    char subject[N + 1];
    memset(pat, 'a', N);
    memset(subject, 'a', N);
    pat[N] = '\0';
    subject[N] = '\0';

    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_compile(pat, N, 1, &p));
    TEST_ASSERT_NOT_NULL(p);
    /* Proves the buffer grew past the initial capacity. */
    TEST_ASSERT_GREATER_THAN_size_t(VELO_CONFIG_REGEX_MAX_INSTR, p->size);

    velo_regex_match_t r = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_exec(p, subject, N, &r));
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_EQUAL_UINT(N, r.length);

    /* One byte short of N must not fully match the N-literal pattern. */
    velo_regex_match_t r2 = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_exec(p, subject, N - 1, &r2));
    TEST_ASSERT_FALSE(r2.matched);

    velo_regex_destroy(p);
}

void
test_exec_no_match(void)
{
    velo_regex_t *p = NULL;
    velo_regex_compile("abc", 3, 1, &p);
    velo_regex_match_t r = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_exec(p, "xbc", 3, &r));
    TEST_ASSERT_FALSE(r.matched);
    velo_regex_destroy(p);
}

void
test_exec_is_non_destructive(void)
{
    velo_regex_t *p = NULL;
    velo_regex_compile("a+", 2, 1, &p);
    const char *buf = "aaab";

    velo_regex_match_t r1 = {0};
    velo_regex_match_t r2 = {0};
    velo_regex_exec(p, buf, 4, &r1);
    velo_regex_exec(p, buf, 4, &r2); /* same buffer, repeatable */
    TEST_ASSERT_EQUAL_UINT(3, r1.length);
    TEST_ASSERT_EQUAL_UINT(3, r2.length);

    velo_regex_destroy(p);
}

/* ========================================================================== */
/* One-call boolean wrappers (velo_regex_search / _match / _fullmatch) */
/* ========================================================================== */

void
test_bool_wrappers(void)
{
    /* search: matches at ANY offset. */
    TEST_ASSERT_EQUAL_INT(1, velo_regex_search("\\d+", "abc123"));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("\\d+", "abcdef"));
    TEST_ASSERT_EQUAL_INT(1, velo_regex_search("a.c", "xxabcyy"));

    /* match: anchored at the START (a prefix), not necessarily the whole. */
    TEST_ASSERT_EQUAL_INT(1, velo_regex_match("\\d+", "12ab"));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_match("\\d+", "ab12"));

    /* fullmatch: the pattern must span the WHOLE subject. */
    TEST_ASSERT_EQUAL_INT(1, velo_regex_fullmatch("\\d+", "123"));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_fullmatch("\\d+", "12a"));

    /* Empty subject, and a pattern that fails to compile -> 0, not a fault. */
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("\\d", ""));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("(", "x"));
    /* A NULL argument is 0, never a crash. */
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search(NULL, "x"));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("\\d", NULL));

    /* ANCHORS in search must keep their true meaning: search is unanchored, but
     * `^`/`$`/`\b` inside the pattern still refer to the real start/end/word
     * boundaries — not to every scan offset. (A naive per-offset re-run of the
     * anchored matcher gets all of these wrong: `^` would match anywhere and
     * `\b` would see a false boundary at each restart.) */
    TEST_ASSERT_EQUAL_INT(0,
                          velo_regex_search("^\\d", "a1")); /* ^ = true start */
    TEST_ASSERT_EQUAL_INT(1, velo_regex_search("^\\d", "1a"));
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("^abc", "xabc"));
    TEST_ASSERT_EQUAL_INT(1,
                          velo_regex_search("\\d$", "a1")); /* $ = true end */
    TEST_ASSERT_EQUAL_INT(0,
                          velo_regex_search("\\bcat", "scat")); /* no bound */
    TEST_ASSERT_EQUAL_INT(1, velo_regex_search("\\bcat", "the cat"));
    TEST_ASSERT_EQUAL_INT(1,
                          velo_regex_search("^\\d+$", "12345")); /* the idiom */
    TEST_ASSERT_EQUAL_INT(0, velo_regex_search("^\\d+$", "12a45"));
}

/* ========================================================================== */
/* Multi-rule scanner (lexer)                                                 */
/* ========================================================================== */

void
test_scanner_longest_and_priority(void)
{
    velo_regex_rule_t rules[] = {
        {1, "if", 2},     /* keyword: higher priority on ties */
        {2, "[a-z]+", 6}, /* identifier */
        {3, "[0-9]+", 6}, /* number */
        {4, "[ ]+", 4},   /* whitespace */
    };
    velo_regex_scanner_t *sc = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_scanner_compile(rules, 4, &sc));

    velo_regex_token_t tok = {0};
    /* "if": keyword and identifier tie at length 2 -> rule 0 (keyword) wins. */
    velo_regex_scan(sc, "if", 2, 0, &tok);
    TEST_ASSERT_TRUE(tok.matched);
    TEST_ASSERT_EQUAL_INT(1, tok.token);
    TEST_ASSERT_EQUAL_UINT(2, tok.length);

    /* "iffy": identifier is longer (maximal munch) -> identifier wins. */
    velo_regex_scan(sc, "iffy", 4, 0, &tok);
    TEST_ASSERT_EQUAL_INT(2, tok.token);
    TEST_ASSERT_EQUAL_UINT(4, tok.length);

    velo_regex_scanner_destroy(sc);
}

void
test_scanner_tokenize_stream(void)
{
    velo_regex_rule_t rules[] = {
        {1, "if", 2},
        {2, "[a-z]+", 6},
        {3, "[0-9]+", 6},
        {4, "[ ]+", 4},
    };
    velo_regex_scanner_t *sc = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_scanner_compile(rules, 4, &sc));

    const char *src = "if x 42";
    size_t len = strlen(src);
    int expect_token[] = {1, 4, 2, 4, 3};
    size_t expect_len[] = {2, 1, 1, 1, 2};

    size_t off = 0;
    int idx = 0;
    while (off < len) {
        velo_regex_token_t tok = {0};
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_regex_scan(sc, src, len, off, &tok));
        TEST_ASSERT_TRUE(tok.matched);
        TEST_ASSERT_TRUE(tok.length > 0); /* progress guaranteed here */
        TEST_ASSERT_EQUAL_INT(expect_token[idx], tok.token);
        TEST_ASSERT_EQUAL_UINT(expect_len[idx], tok.length);
        off += tok.length;
        idx++;
    }
    TEST_ASSERT_EQUAL_INT(5, idx);

    velo_regex_scanner_destroy(sc);
}

void
test_scanner_no_match(void)
{
    velo_regex_rule_t rules[] = {{1, "[a-z]+", 6}};
    velo_regex_scanner_t *sc = NULL;
    velo_regex_scanner_compile(rules, 1, &sc);

    velo_regex_token_t tok = {0};
    velo_regex_scan(sc, "123", 3, 0, &tok);
    TEST_ASSERT_FALSE(tok.matched);

    velo_regex_scanner_destroy(sc);
}

/* ========================================================================== */
/* Anchors ^ $ \b \B                                                          */
/* ========================================================================== */

void
test_caret_anchor(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("^abc", "abc"));
    reset();
    /* ^ in the middle can only hold at offset 0, so it can never match here. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("a^b", "ab"));
}

void
test_dollar_anchor(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("ab$", "ab"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("ab$", "abc"));
}

void
test_word_boundary(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\bfoo", "foo"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("foo\\b", "foo bar"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("foo\\b", "fool"));
}

void
test_not_word_boundary(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a\\Bb", "ab"));
    reset();
    /* Start-of-input before a word char is a boundary, so \B fails. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\Bfoo", "foo"));
}

/* ========================================================================== */
/* Non-capturing groups and (?i)                                              */
/* ========================================================================== */

void
test_non_capturing_group(void)
{
    /* (?:…) groups for precedence but consumes no capture slot. */
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_compile("(?:a)(b)", 8, 1, &p));
    velo_regex_match_t r = {0};
    velo_regex_exec(p, "ab", 2, &r);
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_TRUE(r.submatch[1].valid); /* (b) is group 1 */
    TEST_ASSERT_EQUAL_UINT(1, r.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(2, r.submatch[1].end);
    TEST_ASSERT_FALSE(r.submatch[2].valid); /* no second group exists */
    velo_regex_destroy(p);
}

void
test_non_capturing_quantified(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(?:ab)+", "abab"));
}

void
test_case_insensitive_flag(void)
{
    velo_regex_t *p = NULL;
    velo_regex_compile("(?i)abc", 7, 1, &p);
    velo_regex_match_t r = {0};
    velo_regex_exec(p, "ABC", 3, &r);
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_EQUAL_UINT(3, r.length);
    velo_regex_destroy(p);

    /* Without (?i) the same input does not match. */
    p = NULL;
    velo_regex_compile("abc", 3, 1, &p);
    velo_regex_exec(p, "ABC", 3, &r);
    TEST_ASSERT_FALSE(r.matched);
    velo_regex_destroy(p);
}

void
test_case_insensitive_range(void)
{
    velo_regex_t *p = NULL;
    velo_regex_compile("(?i)[a-z]+", 10, 1, &p);
    velo_regex_match_t r = {0};
    velo_regex_exec(p, "AbZ", 3, &r);
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_EQUAL_UINT(3, r.length);
    velo_regex_destroy(p);
}

/* ========================================================================== */
/* Lazy quantifiers (accepted; longest-match semantics make them == greedy)   */
/* ========================================================================== */

void
test_lazy_accepted_still_longest(void)
{
    velo_regex_t *p = NULL;
    velo_regex_compile("a+?", 3, 1, &p);
    velo_regex_match_t r = {0};
    velo_regex_exec(p, "aaa", 3, &r);
    TEST_ASSERT_TRUE(r.matched);
    TEST_ASSERT_EQUAL_UINT(3, r.length); /* longest, despite the lazy marker */
    velo_regex_destroy(p);
}

/* ========================================================================== */
/* Thread dedup: epsilon-cycle patterns stay bounded                          */
/* ========================================================================== */

void
test_nested_star_no_overflow(void)
{
    /* Without per-instruction dedup this explodes the thread list. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(a*)*", "aaaa"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("(a*)*", ""));
}

/* ========================================================================== */
/* Hex byte escapes \xNN                                                      */
/* ========================================================================== */

void
test_hex_escape_literal(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("\\x41", "A"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("\\x41", "B"));
}

void
test_hex_escape_in_sequence(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("a\\x42c", "aBc"));
}

void
test_hex_escape_in_class(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, match("[\\x41\\x42]", "B"));
    reset();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, match("[\\x41\\x42]", "C"));
}

void
test_hex_range_utf8_identifier(void)
{
    /* The classic UTF-8-tolerant identifier rule: ASCII letters/digits plus
     * any high byte (a multi-byte character is a run of >= 0x80 bytes). */
    const char *ident = "[a-zA-Z_\\x80-\\xff][a-zA-Z0-9_\\x80-\\xff]*";

    /* "café" = 63 61 66 C3 A9 (the é is the two bytes C3 A9). */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match(ident, "caf\xc3\xa9"));
    TEST_ASSERT_EQUAL_UINT(5, g_task.submatch[0].end);
}

void
test_hex_escape_malformed(void)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_compile("\\xZZ", 4, 0, &p));
    TEST_ASSERT_NULL(p);
}

/* ========================================================================== */
/* Cooperative scheduling: per-slice step budget                              */
/* ========================================================================== */

void
test_yields_on_step_budget(void)
{
    /* Queue more than one slice worth of input with no terminator, then check
     * the matcher yields after exactly the budget rather than draining it all.
     */
    char chunk[101];
    memset(chunk, 'a', 100);
    chunk[100] = '\0';

    prepare("a+");
    inject(chunk, false); /* 100 bytes */
    inject(chunk, false); /* 200 bytes */
    inject(chunk, false); /* 300 bytes buffered, > 256 budget */

    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, s);
    TEST_ASSERT_EQUAL_UINT(VELO_CONFIG_REGEX_STEP_BUDGET, g_task.input_pos);

    /* Resume: drain the remaining buffered bytes (yields again when empty). */
    s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, s);
    TEST_ASSERT_EQUAL_UINT(300, g_task.input_pos);

    /* Deliver the terminator and finish. */
    inject("", true);
    s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, s);
}

/* ========================================================================== */
/* Per-thread captures (gitea #220)                                           */
/* ========================================================================== */
/*
 * Every expected span below is Python's `re.match(pattern, subject)` answer
 * (re-derived when written), except where a comment says the leftmost-longest
 * engine legitimately differs. Before #220 the capture set was shared by every
 * NFA thread (last-writer-wins) and `{n,m}` replicas did not capture, so e.g.
 * `(ab)+` reported group 1 = [6,6) and `(ab){2,3}` no group at all.
 */

/** Expected span of one group; {-1, -1} = the group did not take part. */
typedef struct {
    int start;
    int end;
} span_t;

/** Compiles @p pat, execs it over @p subject, and asserts the whole-match
 *  length plus groups 1..n against @p want (n = the pattern's group count). */
static void
assert_exec_spans(const char *pat, const char *subject, int want_len,
                  const span_t *want, int n)
{
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_regex_compile(pat, strlen(pat), 0, &p), pat);
    TEST_ASSERT_EQUAL_INT_MESSAGE(n + 1, p->ngroups, pat);
    velo_regex_match_t r = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_regex_exec(p, subject, strlen(subject), &r), pat);
    TEST_ASSERT_TRUE_MESSAGE(r.matched, pat);
    TEST_ASSERT_EQUAL_UINT_MESSAGE((size_t)want_len, r.length, pat);
    TEST_ASSERT_TRUE_MESSAGE(r.submatch[0].valid, pat);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, r.submatch[0].start, pat);
    TEST_ASSERT_EQUAL_UINT_MESSAGE((size_t)want_len, r.submatch[0].end, pat);
    for (int g = 1; g <= n; g++) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s on \"%s\": group %d", pat, subject, g);
        if (want[g - 1].start < 0) {
            TEST_ASSERT_FALSE_MESSAGE(r.submatch[g].valid, msg);
            continue;
        }
        TEST_ASSERT_TRUE_MESSAGE(r.submatch[g].valid, msg);
        TEST_ASSERT_EQUAL_UINT_MESSAGE((size_t)want[g - 1].start,
                                       r.submatch[g].start, msg);
        TEST_ASSERT_EQUAL_UINT_MESSAGE((size_t)want[g - 1].end,
                                       r.submatch[g].end, msg);
    }
    velo_regex_destroy(p);
}

/* The issue's two shapes and the `(a|b)*c` family: a quantified group is its
 * LAST iteration within the match. */
void
test_quantified_group_reports_last_iteration(void)
{
    assert_exec_spans("(ab)+", "ababab", 6, (span_t[]){{4, 6}}, 1);
    assert_exec_spans("(\\d+)(,\\d+)*", "1,22,333", 8,
                      (span_t[]){{0, 1}, {4, 8}}, 2);
    assert_exec_spans("(a|b)*c", "abac", 4, (span_t[]){{2, 3}}, 1);
    assert_exec_spans("(a|b)*c", "c", 1, (span_t[]){{-1, -1}}, 1);
    assert_exec_spans("(a|bc)*d", "abcad", 5, (span_t[]){{3, 4}}, 1);
    assert_exec_spans("([a-c])+x", "abcx", 4, (span_t[]){{2, 3}}, 1);
    assert_exec_spans("(\\w+\\s*)+", "hi there you", 12, (span_t[]){{9, 12}},
                      1);
    assert_exec_spans("(?i)(AB)+", "abAB", 4, (span_t[]){{2, 4}}, 1);
    /* lazy: same longest match, last iteration likewise */
    assert_exec_spans("(ab)+?", "ababab", 6, (span_t[]){{4, 6}}, 1);
}

/* Nested quantified groups and alternation inside a quantifier: an inner
 * group keeps its value from an EARLIER iteration when the last one skipped
 * it (Perl/Python semantics — no reset per iteration). */
void
test_nested_quantified_groups(void)
{
    assert_exec_spans("((a)|b)+", "ab", 2, (span_t[]){{1, 2}, {0, 1}}, 2);
    assert_exec_spans("((a)|(b))+", "ab", 2, (span_t[]){{1, 2}, {0, 1}, {1, 2}},
                      3);
    assert_exec_spans("((a)|(b))+", "ba", 2, (span_t[]){{1, 2}, {1, 2}, {0, 1}},
                      3);
    /* the optional (b) is NOT taken in the last iteration: it keeps [1,2) */
    assert_exec_spans("(a(b)?)+", "aba", 3, (span_t[]){{2, 3}, {1, 2}}, 2);
    assert_exec_spans("(a(b)?)+", "aab", 3, (span_t[]){{1, 3}, {2, 3}}, 2);
    assert_exec_spans("((\\d)+,)*", "12,34,5", 6, (span_t[]){{3, 6}, {4, 5}},
                      2);
    assert_exec_spans("((a|b)(c|d))*e", "acbde", 5,
                      (span_t[]){{2, 4}, {2, 3}, {3, 4}}, 3);
    assert_exec_spans("(a+)+b", "aaab", 4, (span_t[]){{0, 3}}, 1);
}

/* Bounded repetition: every {n,m} replica captures, with the operand's group
 * ids, so a group inside reports its last iteration like any quantifier. */
void
test_bounded_repeat_group_captures(void)
{
    assert_exec_spans("(ab){2,3}", "abababab", 6, (span_t[]){{4, 6}}, 1);
    assert_exec_spans("(ab){2,3}", "abab", 4, (span_t[]){{2, 4}}, 1);
    assert_exec_spans("(ab){2}", "ababab", 4, (span_t[]){{2, 4}}, 1);
    assert_exec_spans("(ab){1,}", "ababab", 6, (span_t[]){{4, 6}}, 1);
    assert_exec_spans("(a|b){3}", "aba", 3, (span_t[]){{2, 3}}, 1);
    assert_exec_spans("(x(y)?){2,3}", "xyxx", 4, (span_t[]){{3, 4}, {1, 2}}, 2);
    assert_exec_spans("(?:(a)|b){2}", "ab", 2, (span_t[]){{0, 1}}, 1);
    assert_exec_spans("(\\d{1,3}\\.){3}\\d{1,3}", "10.20.30.40", 11,
                      (span_t[]){{6, 9}}, 1);
    /* bounded copies of a GREEDY operand count an empty iteration exactly as
     * Python does (a lazy/empty-first operand does not: see
     * test_empty_iteration_divergences) */
    assert_exec_spans("(a*){0,3}", "b", 0, (span_t[]){{0, 0}}, 1);
    assert_exec_spans("(a*){0,3}", "aa", 2, (span_t[]){{2, 2}}, 1);
}

/* A group inside {n,m} keeps its NUMBER: later groups are not renumbered,
 * even by a {0} that emits no replica at all (before #220 the replicas were
 * compiled without capture and `(a){2}(b)` made `(b)` group 1). */
void
test_bounded_repeat_keeps_group_numbering(void)
{
    assert_exec_spans("(a){2}(b)", "aab", 3, (span_t[]){{1, 2}, {2, 3}}, 2);
    assert_exec_spans("(a){0}(b)", "b", 1, (span_t[]){{-1, -1}, {0, 1}}, 2);
    assert_exec_spans("((a)(b)){2}(c)", "ababc", 5,
                      (span_t[]){{2, 4}, {2, 3}, {3, 4}, {4, 5}}, 4);
    TEST_ASSERT_EQUAL_INT64(2, velo_regex_group_count("(a){0}(b)"));
    TEST_ASSERT_EQUAL_INT64(3, velo_regex_group_count("((a)b){2,4}(c)"));
}

/* Non-quantified groups take the winning path's own spans too: among the
 * paths that produce the longest match, the highest-priority one (left
 * alternative first) — here the one Python takes. The shared capture set
 * reported [0,2) and [2,4), a mix of two paths that is no path at all. */
void
test_alternation_captures_follow_one_path(void)
{
    assert_exec_spans("(a|ab)(c|bcd)(d*)", "abcd", 4,
                      (span_t[]){{0, 1}, {1, 4}, {4, 4}}, 3);
    assert_exec_spans("(a)|(b)", "b", 1, (span_t[]){{-1, -1}, {0, 1}}, 2);
    assert_exec_spans("([^,]*),?", "x,y", 2, (span_t[]){{0, 1}}, 1);
}

/* The documented divergences from Python, both from Python's rule that a
 * repeat stops after an EMPTY iteration. (1) An EXTRA iteration of an
 * unbounded loop that matches the empty string is not counted (the per-step
 * dedup ends the loop): Python reports [0,0) and [2,2) for the `(a*)*` rows. A
 * `+`'s first iteration is mandatory and counts even when empty. (2) In a
 * bounded `{n,m}` whose operand PREFERS the empty match (lazy here), an empty
 * replica may precede a non-empty one — the higher-priority path: Python gives
 * group 1 = [1,1) on the last row. */
void
test_empty_iteration_divergences(void)
{
    assert_exec_spans("(a*)*", "b", 0, (span_t[]){{-1, -1}}, 1);
    assert_exec_spans("(a*)*", "aa", 2, (span_t[]){{0, 2}}, 1);
    assert_exec_spans("(a*)+", "b", 0, (span_t[]){{0, 0}}, 1);
    assert_exec_spans("(?:(c?\?){0,2}[ab])" /* c?\? avoids a ??) trigraph */,
                      "ca", 2, (span_t[]){{0, 1}}, 1);
}

/* The engine is leftmost-LONGEST, so a pattern whose first path matches the
 * empty string (an empty-first alternative, a lazy operand) spans the whole
 * subject here where Python's leftmost-first search stops at [0,0). */
void
test_leftmost_longest_beats_empty_first_paths(void)
{
    assert_exec_spans("(|a){2}", "aa", 2, (span_t[]){{1, 2}}, 1);
    assert_exec_spans("(a*?){2}", "aa", 2, (span_t[]){{0, 2}}, 1);
    assert_exec_spans("(a*?){2}", "aaa", 3, (span_t[]){{0, 3}}, 1);
    assert_exec_spans("(a+?){0,2}?", "aa", 2, (span_t[]){{0, 2}}, 1);
    assert_exec_spans("(a+?){0,2}?", "aaa", 3, (span_t[]){{0, 3}}, 1);
    assert_exec_spans("(a+?){0,2}?", "", 0, (span_t[]){{-1, -1}}, 1);
}

/* The language-facing extractors go through the same buffer matcher. */
void
test_group_extractors_report_last_iteration(void)
{
    TEST_ASSERT_EQUAL_STRING(",333",
                             velo_regex_group("(\\d+)(,\\d+)*", "1,22,333", 2));
    TEST_ASSERT_EQUAL_STRING("ab", velo_regex_group("(ab){2,3}", "ababx", 1));
    TEST_ASSERT_EQUAL_STRING(
        "333,", velo_regex_search_group("(\\d+,)+", "id: 1,22,333,", 1));
    TEST_ASSERT_EQUAL_STRING(
        "1,22,333,", velo_regex_search_group("(\\d+,)+", "id: 1,22,333,", 0));
}

/* A program over VELO_CONFIG_REGEX_MAX_INSTR takes the heap work lists, and
 * its capture rows outgrow the stack buffer too: the same answer either way
 * (and, under ASan, both heap paths are exercised and freed). */
void
test_large_program_captures_on_heap(void)
{
    char subject[601];
    for (int i = 0; i < 600; i += 2) {
        subject[i] = 'a';
        subject[i + 1] = 'b';
    }
    subject[600] = '\0';
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_compile("(ab){300}", 9, 0, &p));
    TEST_ASSERT_TRUE(p->size > (size_t)VELO_CONFIG_REGEX_MAX_INSTR);
    TEST_ASSERT_TRUE(2 * p->size * velo_regex_capture_row_slots(p) >
                     RX_CAPS_STACK_SLOTS);
    velo_regex_destroy(p);
    assert_exec_spans("(ab){300}", subject, 600, (span_t[]){{598, 600}}, 1);
}

/* Row width: two slots per group, group 0 included; 0 when the program has
 * no group beyond group 0 (such a program never pays for rows). */
void
test_capture_row_slots(void)
{
    prepare("abc");
    TEST_ASSERT_EQUAL_UINT(0, velo_regex_capture_row_slots(g_prog));
    TEST_ASSERT_EQUAL_UINT(0, velo_regex_capture_row_slots(NULL));
    velo_regex_t *p = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_regex_compile("(a)(b)", 6, 0, &p));
    TEST_ASSERT_EQUAL_UINT(6, velo_regex_capture_row_slots(p));
    velo_regex_destroy(p);
}

static size_t
    g_crows[VELO_CONFIG_REGEX_MAX_THREADS * 2 * VELO_CONFIG_REGEX_MAX_GROUPS];
static size_t
    g_nrows[VELO_CONFIG_REGEX_MAX_THREADS * 2 * VELO_CONFIG_REGEX_MAX_GROUPS];

/* The streaming matcher with caller-owned rows: exact captures across chunk
 * boundaries (the rows ride the yields, as the work lists do). */
void
test_streaming_rows_capture_last_iteration_across_chunks(void)
{
    prepare("(\\d+)(,\\d+)*");
    velo_regex_task_set_capture_rows(&g_task, g_crows, g_nrows);
    inject("1,2", false);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          g_task.header.base.run_fn(&g_task.header.base));
    inject("2,33", false);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          g_task.header.base.run_fn(&g_task.header.base));
    inject("3", true);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          g_task.header.base.run_fn(&g_task.header.base));
    TEST_ASSERT_EQUAL_UINT(8, g_task.match_end);
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(1, g_task.submatch[1].end);
    TEST_ASSERT_TRUE(g_task.submatch[2].valid);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[2].start); /* ",333" */
    TEST_ASSERT_EQUAL_UINT(8, g_task.submatch[2].end);
}

/* The best accept is recorded in an EARLIER slice than the one that finishes:
 * its row must survive the yield (published at the save, reloaded on resume).
 * An accept is recorded while stepping the byte AFTER the match, so the first
 * chunk runs one byte past it: stepping that "a" (offset 4) records the
 * accept at 4 and keeps a thread alive, which the next chunk's 'x' kills. */
void
test_streaming_rows_best_accept_survives_yield(void)
{
    prepare("(ab)+");
    velo_regex_task_set_capture_rows(&g_task, g_crows, g_nrows);
    inject("ababa", false);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD,
                          g_task.header.base.run_fn(&g_task.header.base));
    TEST_ASSERT_TRUE(g_task.matched); /* the accept is already in */
    inject("x", true);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          g_task.header.base.run_fn(&g_task.header.base));
    TEST_ASSERT_EQUAL_UINT(4, g_task.match_end);
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(2, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[1].end);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(4, g_task.submatch[0].end);
}

/* Without rows the streaming matcher keeps the shared capture set: group 0
 * stays exact (and the {n,m} replicas now capture there too). */
void
test_streaming_without_rows_group0_exact(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          match("(\\d+)(,\\d+)*", "1,22,333"));
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[0].start);
    TEST_ASSERT_EQUAL_UINT(8, g_task.submatch[0].end);
    TEST_ASSERT_TRUE(g_task.submatch[1].valid);
    TEST_ASSERT_EQUAL_UINT(0, g_task.submatch[1].start);
    TEST_ASSERT_EQUAL_UINT(1, g_task.submatch[1].end);
}

/* velo_regex_check names the rule and byte offset, agrees with compile on
 * what compiles, and leaves a pattern that compiles unjudged. */
static void
assert_check(const char *pattern, velo_error_code_t code, size_t offset,
             const char *rule)
{
    velo_regex_syntax_error_t e = {99, NULL};
    TEST_ASSERT_EQUAL_INT(code, velo_regex_check(pattern, strlen(pattern), &e));
    velo_regex_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(
        code, velo_regex_compile(pattern, strlen(pattern), 0, &prog));
    velo_regex_destroy(prog);
    if (code != VELO_SUCCESS) {
        TEST_ASSERT_EQUAL_UINT(offset, e.offset);
        TEST_ASSERT_EQUAL_STRING(rule, e.rule);
    }
}

void
test_check_names_rule_and_offset(void)
{
    assert_check("a(b|c)*", VELO_SUCCESS, 0, NULL);
    assert_check("ab(c", VELO_ERROR_REGEX_SYNTAX, 2, "missing ')'");
    assert_check("a(?:b", VELO_ERROR_REGEX_SYNTAX, 1, "missing ')'");
    assert_check("ab)", VELO_ERROR_REGEX_SYNTAX, 2, "unbalanced ')'");
    assert_check("x[ab", VELO_ERROR_REGEX_SYNTAX, 1,
                 "unterminated character class");
    assert_check("ab\\", VELO_ERROR_REGEX_SYNTAX, 2, "trailing backslash");
    assert_check("[a\\", VELO_ERROR_REGEX_SYNTAX, 2, "trailing backslash");
    assert_check("a{2}(", VELO_ERROR_REGEX_SYNTAX, 4, "missing ')'");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_regex_check("a", 1, NULL));
}

/* `d` copies of @p open, an 'a', then `d` ')' (the caller frees it). */
static char *
nested_groups(const char *open, size_t d)
{
    size_t n = strlen(open);
    char *p = malloc((n + 1) * d + 2);
    TEST_ASSERT_NOT_NULL(p);
    char *w = p;
    for (size_t i = 0; i < d; i++) {
        memcpy(w, open, n);
        w += n;
    }
    *w++ = 'a';
    memset(w, ')', d);
    w[d] = '\0';
    return p;
}

/* Groups nest at most 250 deep: the next '(' is refused at its own offset,
 * by the check, compile and scanner paths alike, however deep the pattern
 * goes (100,000 used to exhaust the compiler's C stack). */
void
test_check_refuses_groups_nested_too_deep(void)
{
    char *ok = nested_groups("(?:", 250);
    assert_check(ok, VELO_SUCCESS, 0, NULL);
    char *one_more = nested_groups("(?:", 251);
    assert_check(one_more, VELO_ERROR_REGEX_SYNTAX, 750,
                 "groups nested too deep");
    char *deep = nested_groups("(?:", 100000);
    assert_check(deep, VELO_ERROR_REGEX_SYNTAX, 750, "groups nested too deep");
    char *rule_ok = nested_groups("(", 250);
    char *rule_deep = nested_groups("(", 100000);
    velo_regex_rule_t rules[1] = {{1, rule_ok, strlen(rule_ok)}};
    velo_regex_scanner_t *sc = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_regex_scanner_compile(rules, 1, &sc));
    velo_regex_scanner_destroy(sc);
    sc = NULL;
    rules[0] = (velo_regex_rule_t){1, rule_deep, strlen(rule_deep)};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_REGEX_SYNTAX,
                          velo_regex_scanner_compile(rules, 1, &sc));
    TEST_ASSERT_NULL(sc);
    free(ok);
    free(one_more);
    free(deep);
    free(rule_ok);
    free(rule_deep);
}

/* What Python's `re` refuses is refused at the same offset; a lazy bound, a
 * quantifier after a literal '{' and a leading ']' member still compile. */
void
test_check_refuses_what_python_refuses(void)
{
    assert_check("[]", VELO_ERROR_REGEX_SYNTAX, 0,
                 "unterminated character class");
    assert_check("a[^]", VELO_ERROR_REGEX_SYNTAX, 1,
                 "unterminated character class");
    assert_check("[]a]", VELO_SUCCESS, 0, NULL);
    assert_check("[^]a]", VELO_SUCCESS, 0, NULL);
    assert_check("[a-cz-a]", VELO_ERROR_REGEX_SYNTAX, 4,
                 "reversed character range");
    assert_check("a{2,1}", VELO_ERROR_REGEX_SYNTAX, 2,
                 "min repeat greater than max repeat");
    assert_check("a**", VELO_ERROR_REGEX_SYNTAX, 2, "multiple repeat");
    assert_check("a{2}{3}", VELO_ERROR_REGEX_SYNTAX, 4, "multiple repeat");
    assert_check("a+?*", VELO_ERROR_REGEX_SYNTAX, 3, "multiple repeat");
    assert_check("a?+", VELO_ERROR_REGEX_SYNTAX, 2,
                 "possessive quantifier is not supported");
    assert_check("a{2}?", VELO_SUCCESS, 0, NULL);
    assert_check("a{2,3}?b*?", VELO_SUCCESS, 0, NULL);
    assert_check("a*{x", VELO_SUCCESS, 0, NULL);
    assert_check("[a-a]", VELO_SUCCESS, 0, NULL);
}

/* A quantifier with nothing before it in its branch, or after an assertion,
 * is refused at its own offset, as Python's `re` refuses it; a bound with no
 * min (`{,3}`, `{,}`) counts from 0, and `{}` stays literal. */
void
test_check_refuses_nothing_to_repeat(void)
{
    assert_check("a|*", VELO_ERROR_REGEX_SYNTAX, 2, "nothing to repeat");
    assert_check("{2}a", VELO_ERROR_REGEX_SYNTAX, 0, "nothing to repeat");
    assert_check("(?:+a)", VELO_ERROR_REGEX_SYNTAX, 3, "nothing to repeat");
    assert_check("a(|*)", VELO_ERROR_REGEX_SYNTAX, 3, "nothing to repeat");
    assert_check("{,3}", VELO_ERROR_REGEX_SYNTAX, 0, "nothing to repeat");
    assert_check("^*", VELO_ERROR_REGEX_SYNTAX, 1, "nothing to repeat");
    assert_check("\\B?", VELO_ERROR_REGEX_SYNTAX, 2, "nothing to repeat");
    assert_check("(?i)*", VELO_ERROR_REGEX_SYNTAX, 4, "nothing to repeat");
    assert_check("{3,1}a", VELO_ERROR_REGEX_SYNTAX, 1,
                 "min repeat greater than max repeat");
    assert_check("()*", VELO_SUCCESS, 0, NULL);
    assert_check("{}", VELO_SUCCESS, 0, NULL);
    assert_check("a{,x}", VELO_SUCCESS, 0, NULL);
    assert_check("a{,3,}", VELO_SUCCESS, 0, NULL);
    TEST_ASSERT_EQUAL_INT64(1, velo_regex_fullmatch("a{,3}", ""));
    TEST_ASSERT_EQUAL_INT64(1, velo_regex_fullmatch("a{,3}", "aaa"));
    TEST_ASSERT_EQUAL_INT64(0, velo_regex_fullmatch("a{,3}", "aaaa"));
    TEST_ASSERT_EQUAL_INT64(1, velo_regex_fullmatch("xa{,}y", "xaaay"));
    TEST_ASSERT_EQUAL_INT64(1, velo_regex_fullmatch("a{,x}", "a{,x}"));
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_compile_rejects_null_pattern);
    RUN_TEST(test_compile_literal_layout);
    RUN_TEST(test_destroy_null_is_safe);

    RUN_TEST(test_literal_match);
    RUN_TEST(test_literal_match_token_reported);
    RUN_TEST(test_match_need_not_consume_all_input);
    RUN_TEST(test_no_match_when_not_at_start);
    RUN_TEST(test_no_match_extra_leading_char);

    RUN_TEST(test_group_capture_offsets);
    RUN_TEST(test_group0_is_whole_match);

    RUN_TEST(test_plus_quantifier);
    RUN_TEST(test_plus_requires_one);
    RUN_TEST(test_star_quantifier_zero);
    RUN_TEST(test_star_quantifier_many);
    RUN_TEST(test_optional_present_and_absent);
    RUN_TEST(test_alternation);

    RUN_TEST(test_inclusive_class);
    RUN_TEST(test_range_class);
    RUN_TEST(test_exclusive_class);
    RUN_TEST(test_exclusive_class_multi_member);
    RUN_TEST(test_search_group_leftmost_and_anchors);
    RUN_TEST(test_search_span_leftmost_and_misses);
    RUN_TEST(test_search_span_from_starts_inside_the_text);
    RUN_TEST(test_search_spans_from_answers_every_group);
    RUN_TEST(test_one_shot_cache_evicts_and_answers_each_pattern);
    RUN_TEST(test_one_shot_cache_is_shared_by_threads);
    RUN_TEST(test_digit_escape);
    RUN_TEST(test_escaped_literal_dot);

    RUN_TEST(test_original_float_with_class_prefix);
    RUN_TEST(test_original_float_capture);
    RUN_TEST(test_original_float_requires_leading_digit);

    RUN_TEST(test_streaming_yields_then_matches);
    RUN_TEST(test_streaming_program_grows_past_initial_capacity);

    RUN_TEST(test_empty_pattern_matches_at_start);
    RUN_TEST(test_empty_pattern_matches_empty_input);
    RUN_TEST(test_dot_matches_one_any);
    RUN_TEST(test_dot_star_is_greedy);
    RUN_TEST(test_star_match_is_greedy_length);

    RUN_TEST(test_two_capture_groups);
    RUN_TEST(test_nested_groups);
    RUN_TEST(test_group_plus_matches);
    RUN_TEST(test_group_star_matches);
    RUN_TEST(test_group_star_zero_iterations_uncaptured);
    RUN_TEST(test_group_optional);
    RUN_TEST(test_alternation_inside_group);
    RUN_TEST(test_grouped_left_alternation);
    RUN_TEST(test_chained_alternation);
    RUN_TEST(test_alternation_grouped_right_operand);
    RUN_TEST(test_nested_alternation);
    RUN_TEST(test_alternation_under_quantifier);

    RUN_TEST(test_class_multiple_ranges);
    RUN_TEST(test_class_mixed_literal_and_range);

    RUN_TEST(test_word_escape);
    RUN_TEST(test_non_word_escape);
    RUN_TEST(test_space_escapes);
    RUN_TEST(test_escaped_metacharacters);
    RUN_TEST(test_escaped_tab);

    RUN_TEST(test_compile_unbalanced_open_paren);
    RUN_TEST(test_compile_unclosed_char_class);
    RUN_TEST(test_compile_nested_char_class);
    RUN_TEST(test_compile_parens_in_char_class);
    RUN_TEST(test_compile_unsupported_escape);
    RUN_TEST(test_compile_too_many_groups);
    RUN_TEST(test_compile_program_cap);
    RUN_TEST(test_compile_long_alternation_linear);

    RUN_TEST(test_repeat_exact);
    RUN_TEST(test_repeat_range);
    RUN_TEST(test_repeat_open_ended);
    RUN_TEST(test_repeat_on_class);
    RUN_TEST(test_repeat_on_group);
    RUN_TEST(test_brace_not_a_bound_is_literal);

    RUN_TEST(test_class_shorthand_digit);
    RUN_TEST(test_class_shorthand_mixed_hex);
    RUN_TEST(test_class_negated_shorthand);

    RUN_TEST(test_exec_length_and_captures);
    RUN_TEST(test_exec_program_grows_past_initial_capacity);
    RUN_TEST(test_exec_no_match);
    RUN_TEST(test_exec_is_non_destructive);

    RUN_TEST(test_bool_wrappers);

    RUN_TEST(test_scanner_longest_and_priority);
    RUN_TEST(test_scanner_tokenize_stream);
    RUN_TEST(test_scanner_no_match);

    RUN_TEST(test_caret_anchor);
    RUN_TEST(test_dollar_anchor);
    RUN_TEST(test_word_boundary);
    RUN_TEST(test_not_word_boundary);

    RUN_TEST(test_non_capturing_group);
    RUN_TEST(test_non_capturing_quantified);
    RUN_TEST(test_case_insensitive_flag);
    RUN_TEST(test_case_insensitive_range);

    RUN_TEST(test_lazy_accepted_still_longest);

    RUN_TEST(test_nested_star_no_overflow);

    RUN_TEST(test_hex_escape_literal);
    RUN_TEST(test_hex_escape_in_sequence);
    RUN_TEST(test_hex_escape_in_class);
    RUN_TEST(test_hex_range_utf8_identifier);
    RUN_TEST(test_hex_escape_malformed);

    RUN_TEST(test_yields_on_step_budget);

    RUN_TEST(test_quantified_group_reports_last_iteration);
    RUN_TEST(test_nested_quantified_groups);
    RUN_TEST(test_bounded_repeat_group_captures);
    RUN_TEST(test_bounded_repeat_keeps_group_numbering);
    RUN_TEST(test_alternation_captures_follow_one_path);
    RUN_TEST(test_empty_iteration_divergences);
    RUN_TEST(test_leftmost_longest_beats_empty_first_paths);
    RUN_TEST(test_group_extractors_report_last_iteration);
    RUN_TEST(test_large_program_captures_on_heap);
    RUN_TEST(test_capture_row_slots);
    RUN_TEST(test_streaming_rows_capture_last_iteration_across_chunks);
    RUN_TEST(test_streaming_rows_best_accept_survives_yield);
    RUN_TEST(test_streaming_without_rows_group0_exact);
    RUN_TEST(test_check_names_rule_and_offset);
    RUN_TEST(test_check_refuses_what_python_refuses);
    RUN_TEST(test_check_refuses_nothing_to_repeat);
    RUN_TEST(test_check_refuses_groups_nested_too_deep);

    return UNITY_END();
}
