/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_arena_sensitive.c
 * @brief The arena's SENSITIVE spans (velo_arena_alloc_sensitive, gitea #2171
 *        S2, DEC-SODIUM-5): every path that gives bytes back zeroes the
 *        spans in them and nothing else; a span the arena keeps is never
 *        touched. A reclaimed byte is read through VELO_ARENA_UNPOISON so the
 *        ASan build can look at what a rewind poisoned.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/secure_zero.h"
#include "velo/types.h" /* velo_arena_chunk_t, velo_arena_span_t */

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Are the @p n bytes at @p p all @p v? Reads reclaimed bytes too. */
static bool
all_bytes(char *p, size_t n, unsigned char v)
{
    VELO_ARENA_UNPOISON(p, n);
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)p[i] != v) {
            return false;
        }
    }
    return true;
}

/* The spans of every chunk of @p a. */
static size_t
span_count(const velo_arena_t *a)
{
    size_t n = 0;
    for (const velo_arena_chunk_t *c = a->first; c != NULL; c = c->next) {
        for (const velo_arena_span_t *s = c->sensitive; s != NULL;
             s = s->next) {
            n++;
        }
    }
    return n;
}

/* The span starting at @p p, or NULL. */
static const velo_arena_span_t *
span_at(const velo_arena_t *a, const char *p)
{
    for (const velo_arena_chunk_t *c = a->first; c != NULL; c = c->next) {
        for (const velo_arena_span_t *s = c->sensitive; s != NULL;
             s = s->next) {
            if (s->at == p) {
                return s;
            }
        }
    }
    return NULL;
}

static char *
fill_plain(velo_arena_t *a, size_t n, unsigned char v)
{
    char *p = velo_arena_alloc(a, n);
    TEST_ASSERT_NOT_NULL(p);
    memset(p, v, n);
    return p;
}

static char *
fill_secret(velo_arena_t *a, size_t n, unsigned char v)
{
    char *p = velo_arena_alloc_sensitive(a, n, VELO_ARENA_ALIGN);
    TEST_ASSERT_NOT_NULL(p);
    memset(p, v, n);
    return p;
}

void
test_secure_zero_zeroes_and_is_null_safe(void)
{
    unsigned char b[40];
    memset(b, 0xee, sizeof b);
    velo_secure_zero(b + 4, 32);
    TEST_ASSERT_EQUAL_HEX8(0xee, b[3]);
    TEST_ASSERT_EACH_EQUAL_HEX8(0, b + 4, 32);
    TEST_ASSERT_EQUAL_HEX8(0xee, b[36]);
    velo_secure_zero(NULL, 8);
    velo_secure_zero(b, 0);
    TEST_ASSERT_EQUAL_HEX8(0xee, b[0]);
}

/* An arena nobody marks keeps no span: the cost is one test per retreat. */
void
test_plain_arena_records_nothing(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)fill_plain(&a, 100, 0x11);
    (void)fill_plain(&a, 400, 0x22);
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    char *z = velo_arena_alloc_sensitive(&a, 0, VELO_ARENA_ALIGN);
    TEST_ASSERT_NOT_NULL(z);
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    velo_arena_fini(&a);
}

void
test_reset_wipes_the_span_and_nothing_else(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *p1 = fill_plain(&a, 24, 0xaa);
    char *s = fill_secret(&a, 32, 0x5a);
    char *p2 = fill_plain(&a, 24, 0xbb);
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(s, 32, 0));
    TEST_ASSERT_TRUE(all_bytes(p1, 24, 0xaa));
    TEST_ASSERT_TRUE(all_bytes(p2, 24, 0xbb));
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    velo_arena_fini(&a);
}

/* A span before the mark is live: rewinds past it, as many as a loop runs,
 * leave it whole and recorded; the one after the mark is wiped. */
void
test_rewind_wipes_only_past_the_mark(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *kept = fill_secret(&a, 32, 0x41);
    velo_arena_mark_t m = velo_arena_mark(&a);
    for (int pass = 0; pass < 3; pass++) {
        char *dead = fill_secret(&a, 32, 0x42);
        char *plain = fill_plain(&a, 16, 0x43);
        velo_arena_rewind(&a, m);
        TEST_ASSERT_TRUE(all_bytes(dead, 32, 0));
        TEST_ASSERT_TRUE(all_bytes(plain, 16, 0x43));
        TEST_ASSERT_TRUE(all_bytes(kept, 32, 0x41));
        TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
        TEST_ASSERT_NOT_NULL(span_at(&a, kept));
    }
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(kept, 32, 0));
    velo_arena_fini(&a);
}

/* A rewind across chunks wipes the spans of every chunk it empties: the
 * small one in the marked chunk, and an exact-fit one past chunk_size. */
void
test_rewind_across_chunks(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *head = fill_secret(&a, 16, 0x61);
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *little = fill_secret(&a, 64, 0x62);
    char *spill = fill_secret(&a, 200, 0x63); /* misses: a next chunk */
    char *big = fill_secret(&a, 1000, 0x64);  /* an exact-fit chunk */
    TEST_ASSERT_EQUAL_size_t(4, span_count(&a));
    velo_arena_rewind(&a, m);
    TEST_ASSERT_TRUE(all_bytes(little, 64, 0));
    TEST_ASSERT_TRUE(all_bytes(spill, 200, 0));
    TEST_ASSERT_TRUE(all_bytes(big, 1000, 0));
    TEST_ASSERT_TRUE(all_bytes(head, 16, 0x61));
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_fini(&a);
}

/* grow_last in place grows the span; a rewind to a mark inside the grown
 * span wipes its tail and keeps its live head recorded. */
void
test_grow_in_place_then_rewind_into_the_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *s = fill_secret(&a, 16, 0x71);
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *g = velo_arena_grow_last(&a, s, 16, 64);
    TEST_ASSERT_EQUAL_PTR(s, g);
    memset(g + 16, 0x72, 48);
    TEST_ASSERT_EQUAL_size_t(64, span_at(&a, s)->len);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_TRUE(all_bytes(s, 16, 0x71));
    TEST_ASSERT_TRUE(all_bytes(s + 16, 48, 0));
    TEST_ASSERT_EQUAL_size_t(16, span_at(&a, s)->len);
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(s, 16, 0));
    velo_arena_fini(&a);
}

/* grow_last that must move an exact-fit chunk's payload: the old block is
 * wiped before it is freed, the span moves to the new block and covers the
 * grown size; a later reset wipes all of it. The freed block is looked at
 * through the allocator handing it straight back (glibc does); past its
 * first 16 bytes, where the allocator keeps its own links. */
void
test_grow_by_move_keeps_the_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *s = fill_secret(&a, 512, 0x81);
    char *g = velo_arena_grow_last(&a, s, 512, 4096);
    TEST_ASSERT_NOT_NULL(g);
    TEST_ASSERT_TRUE(g != s);
#if !VELO_ARENA_ASAN && !defined(_MSC_VER)
    char *again = malloc(512);
    TEST_ASSERT_NOT_NULL(again);
    bool looked = again == s;
    if (looked) {
        TEST_ASSERT_TRUE(all_bytes(again + 16, 512 - 16, 0));
    }
    free(again);
#else
    /* ASan's quarantine keeps the block; MSVC's debug CRT refills it. */
    bool looked = false;
#endif
    TEST_ASSERT_TRUE(all_bytes(g, 512, 0x81));
    memset(g + 512, 0x82, 4096 - 512);
    const velo_arena_span_t *sp = span_at(&a, g);
    TEST_ASSERT_NOT_NULL(sp);
    TEST_ASSERT_EQUAL_size_t(4096, sp->len);
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(g, 4096, 0));
    velo_arena_fini(&a);
    if (!looked) {
        TEST_IGNORE_MESSAGE("the allocator did not hand the old block back");
    }
}

/* A plain allocation after a span grows without touching the span. */
void
test_grow_of_a_neighbour_leaves_the_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *s = fill_secret(&a, 32, 0x91);
    char *p = fill_plain(&a, 16, 0x92);
    char *g = velo_arena_grow_last(&a, p, 16, 48);
    TEST_ASSERT_EQUAL_PTR(p, g);
    TEST_ASSERT_EQUAL_size_t(32, span_at(&a, s)->len);
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(s, 32, 0));
    TEST_ASSERT_TRUE(all_bytes(p, 16, 0x92));
    velo_arena_fini(&a);
}

/* A region's span travels with its chunk into the lender: a rewind to a mark
 * taken after the adoption keeps it, one taken before the call wipes it. */
void
test_adoption_carries_the_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)fill_plain(&a, 16, 0xa0);
    velo_arena_mark_t before = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    char *s = fill_secret(&r, 64, 0xa1);
    velo_arena_adopt(&a, &r);
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_mark_t after = velo_arena_mark(&a);
    (void)fill_secret(&a, 32, 0xa2);
    velo_arena_rewind(&a, after);
    TEST_ASSERT_TRUE(all_bytes(s, 64, 0xa1));
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_rewind(&a, before);
    TEST_ASSERT_TRUE(all_bytes(s, 64, 0));
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    velo_arena_fini(&a);
}

/* A region that keeps into its lender's chunk behind records the span in
 * THAT chunk: it outlives the pass's rewind and dies with the call's. */
void
test_region_span_in_the_chunk_behind(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)fill_plain(&a, 16, 0xb0);
    velo_arena_mark_t before = velo_arena_mark(&a);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    (void)velo_arena_alloc(&r, 240); /* fills the region's chunk */
    velo_arena_adopt(&a, &r);
    const velo_arena_chunk_t *behind = a.behind;
    TEST_ASSERT_NOT_NULL(behind);
    velo_arena_mark_t pass = velo_arena_mark(&a);
    velo_arena_borrow_spare(&r, &a);
    char *k = fill_secret(&r, 64, 0xb1);
    TEST_ASSERT_TRUE(k >= behind->base && k < behind->end);
    TEST_ASSERT_NOT_NULL(behind->sensitive);
    velo_arena_adopt(&a, &r);
    velo_arena_rewind(&a, pass);
    TEST_ASSERT_TRUE(all_bytes(k, 64, 0xb1));
    velo_arena_rewind(&a, before);
    TEST_ASSERT_TRUE(all_bytes(k, 64, 0));
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    velo_arena_fini(&a);
}

/* A plain allocation past a kept span (here a region's, adopted) is
 * reclaimed with its pass without touching the span. */
void
test_plain_reclaim_beside_a_kept_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    (void)fill_plain(&a, 16, 0xc0);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, &a);
    char *s = fill_secret(&r, 120, 0xc1);
    (void)velo_arena_alloc(&r, 100);
    velo_arena_adopt(&a, &r);
    velo_arena_mark_t m = velo_arena_mark(&a);
    char *p = fill_plain(&a, 600, 0xc2);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_TRUE(all_bytes(s, 120, 0xc1));
    TEST_ASSERT_TRUE(all_bytes(p, 600, 0xc2));
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(s, 120, 0));
    velo_arena_fini(&a);
}

/* An append tail opened in a plain buffer before a span hands out only the
 * buffer's own bytes: taking it to its limit leaves the span as it was. */
void
test_tail_stops_short_of_a_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *buf = fill_plain(&a, 64, 0);
    char *s = fill_secret(&a, 32, 0xd1);
    velo_arena_tail_open(&a, buf + 8, buf + 64);
    char *t = velo_arena_tail_take(&a, buf + 8, 56);
    TEST_ASSERT_EQUAL_PTR(buf + 8, t);
    memset(t, 0xd2, 56);
    TEST_ASSERT_NULL(velo_arena_tail_take(&a, buf + 64, 1));
    TEST_ASSERT_TRUE(all_bytes(s, 32, 0xd1));
    velo_arena_reset(&a);
    TEST_ASSERT_TRUE(all_bytes(s, 32, 0));
    TEST_ASSERT_TRUE(all_bytes(buf + 8, 56, 0xd2));
    velo_arena_fini(&a);
}

/* A rewind with nothing allocated since the mark (the inline fast path)
 * leaves the span before it alone. */
void
test_empty_rewind_keeps_the_span(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    char *s = fill_secret(&a, 48, 0xe1);
    velo_arena_mark_t m = velo_arena_mark(&a);
    velo_arena_rewind(&a, m);
    TEST_ASSERT_TRUE(all_bytes(s, 48, 0xe1));
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    velo_arena_fini(&a);
}

/* fini frees every span record (the LSan run of this binary holds it) after
 * wiping, and a reused chunk after a reset starts with none. */
void
test_fini_and_reuse(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    for (int i = 0; i < 20; i++) {
        (void)fill_secret(&a, 40, (unsigned char)(0x10 + i));
    }
    TEST_ASSERT_EQUAL_size_t(20, span_count(&a));
    velo_arena_reset(&a);
    TEST_ASSERT_EQUAL_size_t(0, span_count(&a));
    char *s = fill_secret(&a, 40, 0xf1);
    TEST_ASSERT_EQUAL_size_t(1, span_count(&a));
    TEST_ASSERT_TRUE(all_bytes(s, 40, 0xf1));
    velo_arena_fini(&a);
    TEST_ASSERT_NULL(a.first);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_secure_zero_zeroes_and_is_null_safe);
    RUN_TEST(test_plain_arena_records_nothing);
    RUN_TEST(test_reset_wipes_the_span_and_nothing_else);
    RUN_TEST(test_rewind_wipes_only_past_the_mark);
    RUN_TEST(test_rewind_across_chunks);
    RUN_TEST(test_grow_in_place_then_rewind_into_the_span);
    RUN_TEST(test_grow_by_move_keeps_the_span);
    RUN_TEST(test_grow_of_a_neighbour_leaves_the_span);
    RUN_TEST(test_adoption_carries_the_span);
    RUN_TEST(test_region_span_in_the_chunk_behind);
    RUN_TEST(test_plain_reclaim_beside_a_kept_span);
    RUN_TEST(test_tail_stops_short_of_a_span);
    RUN_TEST(test_empty_rewind_keeps_the_span);
    RUN_TEST(test_fini_and_reuse);
    return UNITY_END();
}
