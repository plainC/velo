/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_csvscan.c
 * @brief `velo/lang/csvscan.h`, the csv module's record scanner in C
 *        (docs/csv-design.md C5b): its answer words for each status and
 *        failure kind, the field spans and the tail, the bounds, the
 *        answer's packing and `_find_end`'s states. The csv cases run it
 *        through the module on both backends; the differential gate
 *        (csv_engines) holds it to the velo reference on seeded files.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/csvscan.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

enum { WORDS = 1024, TAIL = 4096 };

static int64_t g_words[WORDS];
static char g_tail[TAIL];

/* The dialect's BITS: a byte or -1 for none, then its switches. */
static int64_t
bits_of(int delim, int quote, int esc, int comment, bool dq, bool skip,
        bool strict, bool eof, bool cut)
{
    int64_t b = (int64_t)(delim + 1) | (int64_t)(quote + 1) << 9 |
                (int64_t)(esc + 1) << 18 | (int64_t)(comment + 1) << 27;
    if (dq) {
        b |= (int64_t)1 << 36;
    }
    if (skip) {
        b |= (int64_t)1 << 37;
    }
    if (strict) {
        b |= (int64_t)1 << 38;
    }
    if (eof) {
        b |= VELO_CSVSCAN_BIT_EOF;
    }
    if (cut) {
        b |= VELO_CSVSCAN_BIT_CUT;
    }
    return b;
}

/* Excel's dialect: `,` and `"` doubled, no escape or comment. */
static int64_t
excel(bool eof)
{
    return bits_of(',', '"', -1, -1, true, false, false, eof, false);
}

static velo_csvscan_out_t
scan(const char *text, int64_t pos, int64_t bits, int64_t max_record,
     int64_t max_fields)
{
    velo_csvscan_out_t out = {g_words, WORDS, 0, g_tail, TAIL, 0};
    velo_csvscan_record(text, strlen(text), pos, 1, 0, bits, max_record,
                        max_fields, &out);
    return out;
}

/* Field @p k's text: a span of @p text or of the tail. */
static void
assert_field(const char *text, const velo_csvscan_out_t *out, int k,
             const char *want)
{
    size_t w = VELO_CSVSCAN_HEAD_WORDS + 3 * (size_t)k;
    const char *base = out->words[w + 2] != 0 ? out->tail : text;
    size_t len = (size_t)(out->words[w + 1] - out->words[w]);
    TEST_ASSERT_EQUAL_size_t(strlen(want), len);
    if (len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(want, base + out->words[w], len);
    }
}

static void
test_a_record_answers_its_fields_and_where_it_ends(void)
{
    const char *t = "a,\"b,\"\"c\"\"\",,d\r\nnext";
    velo_csvscan_out_t out = scan(t, 0, excel(false), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(0, out.words[1]);
    TEST_ASSERT_EQUAL_INT64(1, out.words[2]);
    TEST_ASSERT_EQUAL_INT64(4, out.words[7]);
    assert_field(t, &out, 0, "a");
    assert_field(t, &out, 1, "b,\"c\"");
    assert_field(t, &out, 2, "");
    assert_field(t, &out, 3, "d");
    /* The doubled quotes make field 1 tail bytes; the others are spans. */
    TEST_ASSERT_EQUAL_INT64(1, out.words[VELO_CSVSCAN_HEAD_WORDS + 5]);
    TEST_ASSERT_EQUAL_INT64(0, out.words[VELO_CSVSCAN_HEAD_WORDS + 2]);
    /* After the CRLF: the cursor, line 2, its start. */
    TEST_ASSERT_EQUAL_INT64(16, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(2, out.words[5]);
    TEST_ASSERT_EQUAL_INT64(16, out.words[6]);
}

static void
test_a_blank_line_is_a_record_of_no_fields(void)
{
    velo_csvscan_out_t out = scan("\nx", 0, excel(false), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(0, out.words[7]);
    TEST_ASSERT_EQUAL_INT64(1, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(2, out.words[5]);
}

static void
test_a_cut_record_asks_for_more_and_the_end_answers_it(void)
{
    /* No line end yet: more input may extend the last field. */
    velo_csvscan_out_t out = scan("a,b", 0, excel(false), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_MORE, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(0, out.words[1]);
    out = scan("a,b", 0, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(2, out.words[7]);
    /* A trailing delimiter at the end is one more empty field. */
    out = scan("a,", 0, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(2, out.words[7]);
    /* Nothing left: DONE at the end, MORE before it. */
    out = scan("a\n", 2, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_DONE, out.words[0]);
    out = scan("a\n", 2, excel(false), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_MORE, out.words[0]);
}

static void
test_a_bare_cr_at_the_end_waits_unless_the_input_ends_there(void)
{
    velo_csvscan_out_t out = scan("a\r", 0, excel(false), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_MORE, out.words[0]);
    out = scan("a\r", 0, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(2, out.words[4]);
    /* Undecodable input after it: no LF can follow, so the CR ends it. */
    out = scan("a\r", 0,
               bits_of(',', '"', -1, -1, true, false, false, false, true), 1000,
               100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    /* Inside quotes a CR is the field's, and a bare one counts a line. */
    const char *t = "\"a\rb\"\n";
    out = scan(t, 0, excel(false), 1000, 100);
    assert_field(t, &out, 0, "a\rb");
    TEST_ASSERT_EQUAL_INT64(3, out.words[5]);
}

static void
test_comment_lines_are_consumed_before_a_cut_record(void)
{
    int64_t b = bits_of(',', '"', -1, '#', true, false, false, false, false);
    velo_csvscan_out_t out = scan("#one\n#two\na,b", 0, b, 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_MORE, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(10, out.words[1]);
    TEST_ASSERT_EQUAL_INT64(3, out.words[2]);
    TEST_ASSERT_EQUAL_INT64(10, out.words[3]);
}

static void
test_each_failure_names_its_kind_and_place(void)
{
    velo_csvscan_out_t out = scan("a,\"bc", 0, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_FAIL, out.words[0]);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_UNTERMINATED, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(1, out.words[5]);
    TEST_ASSERT_EQUAL_INT64(3, out.words[6]);
    int64_t esc = bits_of(',', '"', '\\', -1, false, false, false, true, false);
    out = scan("ab\\", 0, esc, 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_ESCAPE_END, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(3, out.words[6]);
    int64_t strict = bits_of(',', '"', -1, -1, true, false, true, true, false);
    out = scan("\"a\"x\n", 0, strict, 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_AFTER_QUOTE, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(4, out.words[6]);
    /* Lenient: the text after the quote joins the field. */
    const char *t = "\"a\"x\n";
    out = scan(t, 0, excel(true), 1000, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    assert_field(t, &out, 0, "ax");
}

static void
test_the_bounds_hold_at_the_limit_and_fail_past_it(void)
{
    velo_csvscan_out_t out = scan("abcd\n", 0, excel(false), 4, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    out = scan("abcde\n", 0, excel(false), 4, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_RECORD_LONG, out.words[4]);
    out = scan("a,b,c\n", 0, excel(false), 1000, 3);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_RECORD, out.words[0]);
    out = scan("a,b,c,d\n", 0, excel(false), 1000, 3);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_FIELDS, out.words[4]);
    TEST_ASSERT_EQUAL_INT64(7, out.words[6]);
    int64_t b = bits_of(',', '"', -1, '#', true, false, false, true, false);
    out = scan("#12345\n", 0, b, 4, 100);
    TEST_ASSERT_EQUAL_INT64(VELO_CSVSCAN_E_RECORD_LONG, out.words[4]);
}

/* A record whose fields pass the first try's room: the answer is still
 * whole, packed little-endian, its tail padded to whole words. */
static void
test_the_packed_answer_grows_past_its_first_room(void)
{
    enum { NF = 400 };
    char *t = malloc((size_t)NF * 6 + 2);
    TEST_ASSERT_NOT_NULL(t);
    size_t at = 0;
    for (int k = 0; k < NF; k++) {
        memcpy(t + at, "\"\"\"a\",", 6);
        at += 6;
    }
    t[at - 1] = '\n';
    t[at] = '\0';
    size_t len = 0;
    char *ans = velo_csvscan_record_bytes(t, at, (int64_t)at, 0, 1, 0,
                                          excel(false), 100000, 1000, &len);
    TEST_ASSERT_NOT_NULL(ans);
    size_t words = VELO_CSVSCAN_HEAD_WORDS + 3 * NF;
    TEST_ASSERT_EQUAL_size_t(0, len % 8);
    TEST_ASSERT_EQUAL_size_t(words * 8 + ((size_t)2 * NF + 7) / 8 * 8, len);
    const unsigned char *u = (const unsigned char *)ans;
    const size_t nf_word = (size_t)7 * 8;
    TEST_ASSERT_EQUAL_UINT8(NF % 256, u[nf_word]);
    TEST_ASSERT_EQUAL_UINT8(NF / 256, u[nf_word + 1]);
    /* The last field's two tail bytes are `"a` (no one span of the input:
     * the doubled quote's second byte is dropped). */
    size_t last = VELO_CSVSCAN_HEAD_WORDS + 3 * (NF - 1);
    TEST_ASSERT_EQUAL_UINT8(1, u[(last + 2) * 8]);
    size_t s = (size_t)u[last * 8] | (size_t)u[last * 8 + 1] << 8;
    TEST_ASSERT_EQUAL_MEMORY("\"a", ans + words * 8 + s, 2);
    free(ans);
    free(t);
}

static void
test_out_of_range_offsets_are_clamped(void)
{
    size_t len = 0;
    char *ans = velo_csvscan_record_bytes("a,b\n", 4, 99, -5, 1, 0, excel(true),
                                          100, 10, &len);
    TEST_ASSERT_NOT_NULL(ans);
    TEST_ASSERT_EQUAL_UINT8(VELO_CSVSCAN_RECORD, (unsigned char)ans[0]);
    free(ans);
    int64_t r = velo_csvscan_find_end_bytes("a,b\n", 4, 0, 99, 42, excel(true));
    TEST_ASSERT_EQUAL_INT64(4, r >> 4);
}

/* `_find_end`'s answer: where it stopped, its state and whether the
 * record's end is in the buffer; a scan resumes from a stop. */
static void
test_find_end_resumes_across_pieces(void)
{
    const char *t = "a,\"b\nc\"\"d\"\n";
    int64_t r = velo_csvscan_find_end_bytes(t, 6, 0, 0, 0, excel(false));
    TEST_ASSERT_EQUAL_INT64(0, r & 1);
    TEST_ASSERT_EQUAL_INT64(6, r >> 4);
    TEST_ASSERT_EQUAL_INT64(2, (r >> 1) & 7); /* inside quotes */
    r = velo_csvscan_find_end_bytes(t, strlen(t), 0, r >> 4, (r >> 1) & 7,
                                    excel(false));
    TEST_ASSERT_EQUAL_INT64(1, r & 1);
    TEST_ASSERT_EQUAL_INT64(10, r >> 4);
    /* A CR at the buffer's end is a line end only once the input ends. */
    r = velo_csvscan_find_end_bytes("ab\r", 3, 0, 0, 0, excel(false));
    TEST_ASSERT_EQUAL_INT64(0, r & 1);
    TEST_ASSERT_EQUAL_INT64(2, r >> 4);
    r = velo_csvscan_find_end_bytes("ab\r", 3, 0, 0, 0, excel(true));
    TEST_ASSERT_EQUAL_INT64(1, r & 1);
    /* A comment line at the record's first byte runs to its line end. */
    int64_t b = bits_of(',', '"', -1, '#', true, false, false, false, false);
    r = velo_csvscan_find_end_bytes("#\"x\n", 4, 0, 0, 0, b);
    TEST_ASSERT_EQUAL_INT64(1, r & 1);
    TEST_ASSERT_EQUAL_INT64(3, r >> 4);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_record_answers_its_fields_and_where_it_ends);
    RUN_TEST(test_a_blank_line_is_a_record_of_no_fields);
    RUN_TEST(test_a_cut_record_asks_for_more_and_the_end_answers_it);
    RUN_TEST(test_a_bare_cr_at_the_end_waits_unless_the_input_ends_there);
    RUN_TEST(test_comment_lines_are_consumed_before_a_cut_record);
    RUN_TEST(test_each_failure_names_its_kind_and_place);
    RUN_TEST(test_the_bounds_hold_at_the_limit_and_fail_past_it);
    RUN_TEST(test_the_packed_answer_grows_past_its_first_room);
    RUN_TEST(test_out_of_range_offsets_are_clamped);
    RUN_TEST(test_find_end_resumes_across_pieces);
    return UNITY_END();
}
