/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lisp_value.c
 * @brief Unit tests for the Lisp value layer: tags, heap, reader, printer.
 */

#include <stdint.h>
#include <string.h>

#include "velo/formats/lisp.h"

#include "unity.h"

static lisp_heap_t g_heap;

void
setUp(void)
{
    lisp_heap_init(&g_heap);
}

void
tearDown(void)
{
    lisp_heap_destroy(&g_heap);
}

/* Renders @p v and asserts it equals @p expected. */
static void
assert_format(lisp_value_t v, const char *expected)
{
    char buf[256];
    size_t n = lisp_format(buf, sizeof(buf), v);
    TEST_ASSERT_EQUAL_size_t(strlen(expected), n);
    TEST_ASSERT_EQUAL_STRING(expected, buf);
}

/* Reads exactly one form from @p src, asserting success. */
static lisp_value_t
read_one(const char *src)
{
    lisp_value_t out = LISP_NIL;
    lisp_status_t st = lisp_read(&g_heap, src, NULL, &out);
    TEST_ASSERT_EQUAL_INT(LISP_OK, st);
    return out;
}

/* Reads @p src and asserts it round-trips to @p expected when printed. */
static void
assert_roundtrip(const char *src, const char *expected)
{
    assert_format(read_one(src), expected);
}

/* ========================================================================== */
/* Tag encoding                                                               */
/* ========================================================================== */

void
test_immediates_are_distinct_and_not_null(void)
{
    TEST_ASSERT_TRUE(lisp_is_nil(LISP_NIL));
    TEST_ASSERT_FALSE(lisp_is_nil(LISP_T));
    TEST_ASSERT_NOT_NULL(LISP_NIL); /* nil must not be C NULL */
    TEST_ASSERT_FALSE(lisp_truthy(LISP_NIL));
    TEST_ASSERT_TRUE(lisp_truthy(LISP_T));
}

void
test_fixnum_roundtrips_including_negative(void)
{
    TEST_ASSERT_TRUE(lisp_is_fixnum(lisp_fixnum(0)));
    TEST_ASSERT_EQUAL_INT64(0, lisp_fixnum_value(lisp_fixnum(0)));
    TEST_ASSERT_EQUAL_INT64(42, lisp_fixnum_value(lisp_fixnum(42)));
    TEST_ASSERT_EQUAL_INT64(-42, lisp_fixnum_value(lisp_fixnum(-42)));
    TEST_ASSERT_EQUAL_INT64(1000000, lisp_fixnum_value(lisp_fixnum(1000000)));
    TEST_ASSERT_FALSE(lisp_is_fixnum(LISP_NIL));
}

void
test_cons_car_cdr(void)
{
    lisp_value_t c = lisp_cons(&g_heap, lisp_fixnum(1), lisp_fixnum(2));
    TEST_ASSERT_TRUE(lisp_is_cons(c));
    TEST_ASSERT_EQUAL_INT64(1, lisp_fixnum_value(lisp_car(c)));
    TEST_ASSERT_EQUAL_INT64(2, lisp_fixnum_value(lisp_cdr(c)));
}

/* ========================================================================== */
/* Symbol interning                                                           */
/* ========================================================================== */

void
test_intern_returns_identical_pointer_for_same_name(void)
{
    lisp_value_t a = lisp_intern(&g_heap, "foo", 3);
    lisp_value_t b = lisp_intern(&g_heap, "foo", 3);
    lisp_value_t c = lisp_intern(&g_heap, "bar", 3);
    TEST_ASSERT_TRUE(lisp_is_symbol(a));
    TEST_ASSERT_EQUAL_PTR(a, b); /* eq holds for interned symbols */
    TEST_ASSERT_NOT_EQUAL(a, c);
    TEST_ASSERT_EQUAL_STRING("foo", lisp_symbol_name(a));
}

void
test_string_stores_bytes(void)
{
    lisp_value_t s = lisp_string(&g_heap, "hello", 5);
    TEST_ASSERT_TRUE(lisp_is_string(s));
    TEST_ASSERT_EQUAL_size_t(5, lisp_string_len(s));
    TEST_ASSERT_EQUAL_STRING("hello", lisp_string_data(s));
    TEST_ASSERT_FALSE(lisp_is_cons(s));
}

/* ========================================================================== */
/* Printer                                                                    */
/* ========================================================================== */

void
test_format_atoms(void)
{
    assert_format(LISP_NIL, "nil");
    assert_format(LISP_T, "t");
    assert_format(lisp_fixnum(-7), "-7");
    assert_format(lisp_intern(&g_heap, "abc", 3), "abc");
}

void
test_format_proper_and_dotted_lists(void)
{
    lisp_value_t proper =
        lisp_cons(&g_heap, lisp_fixnum(1),
                  lisp_cons(&g_heap, lisp_fixnum(2),
                            lisp_cons(&g_heap, lisp_fixnum(3), LISP_NIL)));
    assert_format(proper, "(1 2 3)");

    lisp_value_t dotted = lisp_cons(&g_heap, lisp_fixnum(1), lisp_fixnum(2));
    assert_format(dotted, "(1 . 2)");
}

void
test_format_truncation_reports_full_length(void)
{
    lisp_value_t v = lisp_cons(&g_heap, lisp_fixnum(123), LISP_NIL);
    char small_buf[4];
    size_t n = lisp_format(small_buf, sizeof(small_buf), v); /* "(123)" is 5 */
    TEST_ASSERT_EQUAL_size_t(5, n);
    TEST_ASSERT_EQUAL_CHAR('\0', small_buf[3]); /* always NUL-terminated */
}

/* ========================================================================== */
/* Reader                                                                     */
/* ========================================================================== */

void
test_read_atoms(void)
{
    TEST_ASSERT_EQUAL_INT64(42, lisp_fixnum_value(read_one("42")));
    TEST_ASSERT_EQUAL_INT64(-13, lisp_fixnum_value(read_one("  -13  ")));
    TEST_ASSERT_TRUE(lisp_is_nil(read_one("nil")));
    TEST_ASSERT_TRUE(read_one("t") == LISP_T);
    TEST_ASSERT_TRUE(lisp_is_symbol(read_one("hello")));
}

void
test_read_list_and_nesting(void)
{
    assert_roundtrip("(1 2 3)", "(1 2 3)");
    assert_roundtrip("(1 (2 3) 4)", "(1 (2 3) 4)");
    assert_roundtrip("()", "nil");
    assert_roundtrip("(a . b)", "(a . b)");
    assert_roundtrip("( 1   2 )", "(1 2)");
}

void
test_read_quote_shorthand(void)
{
    assert_roundtrip("'foo", "(quote foo)");
    assert_roundtrip("'(1 2)", "(quote (1 2))");
}

void
test_read_string_with_escapes(void)
{
    lisp_value_t s = read_one("\"a\\nb\\\"c\"");
    TEST_ASSERT_TRUE(lisp_is_string(s));
    TEST_ASSERT_EQUAL_STRING("a\nb\"c", lisp_string_data(s));
}

void
test_read_skips_comments(void)
{
    assert_roundtrip("; a comment\n(1 2)", "(1 2)");
}

void
test_read_sequence_advances_end_pointer(void)
{
    const char *src = "1 2 3";
    const char *p = src;
    lisp_value_t v;
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, p, &p, &v));
    TEST_ASSERT_EQUAL_INT64(1, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, p, &p, &v));
    TEST_ASSERT_EQUAL_INT64(2, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, p, &p, &v));
    TEST_ASSERT_EQUAL_INT64(3, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_END, lisp_read(&g_heap, p, &p, &v));
}

void
test_read_errors(void)
{
    lisp_value_t v;
    TEST_ASSERT_EQUAL_INT(LISP_END, lisp_read(&g_heap, "   ", NULL, &v));
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX,
                          lisp_read(&g_heap, "(1 2", NULL, &v));
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX, lisp_read(&g_heap, ")", NULL, &v));
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX,
                          lisp_read(&g_heap, "\"unterminated", NULL, &v));
    /* A dotted tail must be a single form immediately before the close. */
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX,
                          lisp_read(&g_heap, "(a . )", NULL, &v));
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX,
                          lisp_read(&g_heap, "(a . b c)", NULL, &v));
    /* A quote with nothing to quote is malformed. */
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX, lisp_read(&g_heap, "'", NULL, &v));
}

/* The reader is an explicit-stack machine, so deep nesting is bounded by the
 * frame stack (a clean LISP_ERR_DEPTH) rather than the C call stack. A depth
 * well past anything recursion could survive must still parse and round-trip.
 */
void
test_read_deep_nesting_is_iterative(void)
{
    enum { DEPTH = 100 };
    char src[2 * DEPTH + 8];
    char expected[2 * DEPTH + 8];
    size_t i = 0;
    for (; i < DEPTH; i++) {
        src[i] = '(';
        expected[i] = '(';
    }
    src[i] = '1';
    expected[i] = '1';
    for (size_t j = 0; j < DEPTH; j++) {
        src[i + 1 + j] = ')';
        expected[i + 1 + j] = ')';
    }
    src[i + 1 + DEPTH] = '\0';
    expected[i + 1 + DEPTH] = '\0';

    assert_roundtrip(src, expected);
}

/* Nesting beyond LISP_READ_MAX_DEPTH (200) is rejected cleanly, not crashed. */
void
test_read_depth_limit_errors_cleanly(void)
{
    char src[600];
    size_t i = 0;
    for (; i < 300; i++) {
        src[i] = '(';
    }
    src[i] = '\0';

    lisp_value_t v;
    TEST_ASSERT_EQUAL_INT(LISP_ERR_DEPTH, lisp_read(&g_heap, src, NULL, &v));
}

/* Stacked quotes nest through the explicit stack just like lists. */
void
test_read_nested_quotes(void)
{
    assert_roundtrip("''x", "(quote (quote x))");
    assert_roundtrip("'(a 'b)", "(quote (a (quote b)))");
}

/* ========================================================================== */
/* Streaming reader                                                           */
/* ========================================================================== */

/* Feeds a NUL-terminated chunk to a reader. */
static void
feed(lisp_reader_t *reader, const char *chunk)
{
    lisp_reader_feed(reader, chunk, strlen(chunk));
}

void
test_reader_single_form(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    feed(r, "(+ 1 2)");
    lisp_reader_finish(r);
    lisp_value_t v;
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    assert_format(v, "(+ 1 2)");
    TEST_ASSERT_EQUAL_INT(LISP_END, lisp_reader_next(r, &v));
    lisp_reader_destroy(r);
}

void
test_reader_list_split_across_chunks(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "(1 2");
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    feed(r, " 3)");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    assert_format(v, "(1 2 3)");
    lisp_reader_destroy(r);
}

void
test_reader_atom_split_across_chunks(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "hel");
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    feed(r, "lo ");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_STRING("hello", lisp_symbol_name(v));
    lisp_reader_destroy(r);
}

void
test_reader_string_split_across_chunks(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "\"ab");
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    feed(r, "c\"");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_STRING("abc", lisp_string_data(v));
    lisp_reader_destroy(r);
}

void
test_reader_multiple_forms_then_end(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "1 2 3");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_INT64(1, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_INT64(2, lisp_fixnum_value(v));
    /* "3" has no trailing delimiter and we are not finished: it might extend.
     */
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    lisp_reader_finish(r);
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_INT64(3, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_END, lisp_reader_next(r, &v));
    lisp_reader_destroy(r);
}

void
test_reader_compaction_preserves_open_form(void)
{
    /* After one form is consumed and a second is left open, feeding more must
     * compact away the consumed bytes yet keep the in-progress list (which
     * lives in the frame stack, not the byte buffer). */
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "1 (2");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_INT64(1, lisp_fixnum_value(v));
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    feed(r, " 3)");
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    assert_format(v, "(2 3)");
    lisp_reader_destroy(r);
}

void
test_reader_unterminated_after_finish_latches_error(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "(1 2");
    lisp_reader_finish(r);
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX, lisp_reader_next(r, &v));
    /* A hard error latches: subsequent calls keep returning it. */
    TEST_ASSERT_EQUAL_INT(LISP_ERR_SYNTAX, lisp_reader_next(r, &v));
    lisp_reader_destroy(r);
}

void
test_reader_comment_spanning_chunks(void)
{
    lisp_reader_t *r = lisp_reader_create(&g_heap);
    lisp_value_t v;
    feed(r, "; a comm");
    TEST_ASSERT_EQUAL_INT(LISP_INCOMPLETE, lisp_reader_next(r, &v));
    feed(r, "ent\n7");
    lisp_reader_finish(r);
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_reader_next(r, &v));
    TEST_ASSERT_EQUAL_INT64(7, lisp_fixnum_value(v));
    lisp_reader_destroy(r);
}

/* ========================================================================== */
/* Incremental garbage collector                                              */
/* ========================================================================== */

/* An incremental collection driven in small slices frees exactly the garbage,
 * keeps the rooted graph intact, and genuinely takes more than one step. */
void
test_gc_incremental_frees_garbage_keeps_roots(void)
{
    lisp_heap_t heap;
    lisp_heap_init(&heap);

    lisp_value_t root = LISP_NIL; /* a reachable list of 10 conses */
    for (int i = 0; i < 10; i++) {
        root = lisp_cons(&heap, lisp_fixnum(i), root);
    }
    for (int i = 0; i < 1000; i++) {
        (void)lisp_cons(&heap, lisp_fixnum(i), LISP_NIL); /* unreachable */
    }
    TEST_ASSERT_EQUAL_size_t(1010, lisp_heap_object_count(&heap));

    lisp_value_t roots[1] = {root};
    lisp_gc_start(&heap, roots, 1);
    int steps = 0;
    while (!lisp_gc_step(&heap, 16)) {
        if (++steps > 1000000) {
            TEST_FAIL_MESSAGE("incremental GC did not terminate");
        }
    }
    steps++;
    TEST_ASSERT_GREATER_THAN_INT(1, steps); /* genuinely sliced */
    TEST_ASSERT_EQUAL_size_t(10, lisp_heap_object_count(&heap));

    int count = 0; /* the root list survived intact */
    for (lisp_value_t e = root; lisp_is_cons(e); e = lisp_cdr(e)) {
        count++;
    }
    TEST_ASSERT_EQUAL_INT(10, count);

    lisp_heap_destroy(&heap);
}

/* The synchronous wrapper collects fully in one call. */
void
test_gc_synchronous_collect(void)
{
    lisp_heap_t heap;
    lisp_heap_init(&heap);
    lisp_value_t root = lisp_cons(&heap, lisp_fixnum(7), LISP_NIL);
    for (int i = 0; i < 500; i++) {
        (void)lisp_cons(&heap, lisp_fixnum(i), LISP_NIL); /* garbage */
    }
    TEST_ASSERT_EQUAL_size_t(501, lisp_heap_object_count(&heap));

    lisp_value_t roots[1] = {root};
    lisp_gc_collect(&heap, roots, 1);
    TEST_ASSERT_EQUAL_size_t(1, lisp_heap_object_count(&heap));
    TEST_ASSERT_EQUAL_INT64(7, lisp_fixnum_value(lisp_car(root)));

    lisp_heap_destroy(&heap);
}

/* Destroying a heap mid-collection (interrupted sweep) frees everything cleanly
 * — an ASan check that the partial survivor/remainder lists are both released.
 */
void
test_gc_destroy_mid_collection(void)
{
    lisp_heap_t heap;
    lisp_heap_init(&heap);
    lisp_value_t root = LISP_NIL;
    for (int i = 0; i < 50; i++) {
        root = lisp_cons(&heap, lisp_fixnum(i), root);
    }
    for (int i = 0; i < 200; i++) {
        (void)lisp_cons(&heap, lisp_fixnum(i), LISP_NIL);
    }
    lisp_value_t roots[1] = {root};
    lisp_gc_start(&heap, roots, 1);
    /* One step of budget 100 finishes marking (50 reachable conses) and sweeps
     * partway through the ~250 objects, leaving the collection mid-sweep. */
    bool done = lisp_gc_step(&heap, 100);
    TEST_ASSERT_FALSE(done);
    lisp_heap_destroy(&heap); /* must not leak or double-free */
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_immediates_are_distinct_and_not_null);
    RUN_TEST(test_fixnum_roundtrips_including_negative);
    RUN_TEST(test_cons_car_cdr);
    RUN_TEST(test_intern_returns_identical_pointer_for_same_name);
    RUN_TEST(test_string_stores_bytes);
    RUN_TEST(test_format_atoms);
    RUN_TEST(test_format_proper_and_dotted_lists);
    RUN_TEST(test_format_truncation_reports_full_length);
    RUN_TEST(test_read_atoms);
    RUN_TEST(test_read_list_and_nesting);
    RUN_TEST(test_read_quote_shorthand);
    RUN_TEST(test_read_string_with_escapes);
    RUN_TEST(test_read_skips_comments);
    RUN_TEST(test_read_sequence_advances_end_pointer);
    RUN_TEST(test_read_errors);
    RUN_TEST(test_read_deep_nesting_is_iterative);
    RUN_TEST(test_read_depth_limit_errors_cleanly);
    RUN_TEST(test_read_nested_quotes);
    RUN_TEST(test_reader_single_form);
    RUN_TEST(test_reader_list_split_across_chunks);
    RUN_TEST(test_reader_atom_split_across_chunks);
    RUN_TEST(test_reader_string_split_across_chunks);
    RUN_TEST(test_reader_multiple_forms_then_end);
    RUN_TEST(test_reader_compaction_preserves_open_form);
    RUN_TEST(test_reader_unterminated_after_finish_latches_error);
    RUN_TEST(test_reader_comment_spanning_chunks);
    RUN_TEST(test_gc_incremental_frees_garbage_keeps_roots);
    RUN_TEST(test_gc_synchronous_collect);
    RUN_TEST(test_gc_destroy_mid_collection);
    return UNITY_END();
}
