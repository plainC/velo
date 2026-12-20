/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_cgcarry.c
 * @brief Unit tests for the native backend's str CARRY across an arena
 * rewind (velo/lang/cgcarry.h velo_cgstr_carry_out / _carry_in), over the exact
 * chunk sequence of gitea #1222: after a per-call region's adoption the
 * arena has a chunk BEHIND its current one; a str's large bytes fill a fresh
 * chunk past the mark and its small header, missing that full chunk, lands
 * behind, before the mark. The carry must copy it: the rewind frees the bytes.
 * The end-to-end pin is test_lang_codegen_emit_stdlib's
 * `scope_rewind_ll_call_header_behind`. Also the native append's tail
 * (velo_cgstr_append) over the same arena. And the adopted-region pool's
 * mark / rewind (velo/lang/region_pool.h, gitea #1746), whose regions a
 * carry copies out of like the arena past its mark.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/cgcarry.h"
#include "velo/lang/cgobj.h"
#include "velo/lang/cgstr.h"
#include "velo/lang/region_pool.h"
#include "velo/region.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* An arena with a chunk behind its current one: a region borrowed from it
 * fills its own small chunk and is adopted. */
static void
arena_with_behind(velo_arena_t *a)
{
    velo_arena_init(a, 256);
    (void)velo_arena_alloc(a, 16);
    velo_arena_t r;
    velo_arena_borrow_spare(&r, a);
    (void)velo_arena_alloc(&r, 240); /* fills the region's chunk */
    velo_arena_adopt(a, &r);
    TEST_ASSERT_NOT_NULL(a->behind);
}

void
test_carry_copies_a_header_behind_its_bytes(void)
{
    velo_arena_t a;
    arena_with_behind(&a);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    char *bytes = velo_arena_alloc(&a, 1000); /* a fresh chunk of its own */
    memset(bytes, 'q', 1000);
    velo_cgstr *s = velo_arena_alloc(&a, sizeof *s); /* misses it: behind */
    s->velo__bytes = bytes;
    s->velo__len = 1000;
    TEST_ASSERT_FALSE(velo_cgarena_since(&a, mark, s));
    TEST_ASSERT_TRUE(velo_cgarena_since(&a, mark, bytes));
    bool ok = true;
    velo_cgstr_carry c = velo_cgstr_carry_out(s, &a, mark, NULL, 0, &ok);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_NULL(c.velo__keep); /* copied, not kept */
    velo_arena_rewind(&a, mark);
    velo_cgstr *back = velo_cgstr_carry_in(&a, &c);
    TEST_ASSERT_NOT_NULL(back);
    TEST_ASSERT_EQUAL_INT64(1000, back->velo__len);
    TEST_ASSERT_EACH_EQUAL_CHAR('q', back->velo__bytes, 1000);
    velo_arena_fini(&a);
}

void
test_carry_keeps_a_value_from_before_the_mark(void)
{
    velo_arena_t a;
    arena_with_behind(&a);
    char *bytes = velo_arena_alloc(&a, 8);
    memset(bytes, 'k', 8);
    velo_cgstr *s = velo_arena_alloc(&a, sizeof *s);
    s->velo__bytes = bytes;
    s->velo__len = 8;
    velo_arena_mark_t mark = velo_arena_mark(&a);
    bool ok = true;
    velo_cgstr_carry c = velo_cgstr_carry_out(s, &a, mark, NULL, 0, &ok);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_PTR(s, c.velo__keep);
    velo_arena_rewind(&a, mark);
    TEST_ASSERT_EQUAL_PTR(s, velo_cgstr_carry_in(&a, &c));
    velo_arena_fini(&a);
}

/* A str of @p len bytes of @p c in @p a. */
static velo_cgstr *
str_in_arena(velo_arena_t *a, char c, int64_t len)
{
    char *bytes = velo_arena_alloc(a, (size_t)len + 1);
    memset(bytes, c, (size_t)len);
    bytes[len] = '\0';
    velo_cgstr *s = velo_arena_alloc(a, sizeof *s);
    s->velo__bytes = bytes;
    s->velo__len = len;
    return s;
}

/* gitea #1798: the CARRY FLOOR. The first rewind after a replacement copies
 * the value and moves the floor past the copy; a pass that leaves it alone
 * rewinds to the floor, keeping the copy where it is (no copy: the same
 * pointer), and frees only what the pass made; a later replacement copies
 * again from the loop's own mark, freeing the old copy. */
void
test_carry_rewind_copies_once_per_replacement(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    (void)velo_arena_alloc(&a, 16);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    velo_arena_mark_t floor = mark;
    velo_cgstr *v = str_in_arena(&a, 'a', 100);
    (void)str_in_arena(&a, 'j', 200); /* the pass's scratch */
    velo_cgstr **vals[] = {&v};
    TEST_ASSERT_TRUE(
        velo_cgstr_carry_rewind(&a, &floor, mark, NULL, 0, vals, 1));
    velo_cgstr *copy = v;
    TEST_ASSERT_EQUAL_INT64(100, copy->velo__len);
    TEST_ASSERT_EACH_EQUAL_CHAR('a', copy->velo__bytes, 100);
    size_t kept = velo_arena_used(&a);
    /* a pass that does not replace it: the floor keeps it, scratch goes */
    (void)str_in_arena(&a, 'j', 300);
    TEST_ASSERT_TRUE(
        velo_cgstr_carry_rewind(&a, &floor, mark, NULL, 0, vals, 1));
    TEST_ASSERT_EQUAL_PTR(copy, v);
    TEST_ASSERT_EQUAL_size_t(kept, velo_arena_used(&a));
    TEST_ASSERT_EACH_EQUAL_CHAR('a', v->velo__bytes, 100);
    /* a replacement: copied again from the mark, the old copy freed */
    v = str_in_arena(&a, 'b', 50);
    TEST_ASSERT_TRUE(
        velo_cgstr_carry_rewind(&a, &floor, mark, NULL, 0, vals, 1));
    TEST_ASSERT_EQUAL_INT64(50, v->velo__len);
    TEST_ASSERT_EACH_EQUAL_CHAR('b', v->velo__bytes, 50);
    TEST_ASSERT_TRUE(velo_arena_used(&a) < kept);
    /* a value from before the mark is kept as it is, floor or not */
    velo_cgstr *outer = NULL;
    velo_arena_rewind(&a, mark);
    velo_arena_t b;
    velo_arena_init(&b, 4096);
    outer = str_in_arena(&b, 'o', 10);
    v = outer;
    floor = mark;
    TEST_ASSERT_TRUE(
        velo_cgstr_carry_rewind(&a, &floor, mark, NULL, 0, vals, 1));
    TEST_ASSERT_EQUAL_PTR(outer, v);
    velo_arena_fini(&b);
    velo_arena_fini(&a);
}

/* A str built in its own region, the way an awaited result crosses in:
 * header and bytes in the region, then sealed and adopted. */
static velo_cgstr *
str_in_region(velo_region_t *r, char c, int64_t len)
{
    char *bytes = velo_region_alloc(r, (size_t)len);
    memset(bytes, c, (size_t)len);
    velo_cgstr *s = velo_region_alloc(r, sizeof *s);
    s->velo__bytes = bytes;
    s->velo__len = len;
    return s;
}

static velo_region_t *
adopted(velo_region_t *r)
{
    velo_region_detach(r);
    velo_region_adopt(r);
    return r;
}

void
test_region_pool_rewind_destroys_only_past_the_mark(void)
{
    velo_lang_region_pool_t pool = {0};
    velo_region_t *old = velo_region_create(0);
    velo_cgstr *kept = str_in_region(old, 'o', 8);
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(old)));
    size_t mark = velo_lang_region_pool_mark(&pool);
    TEST_ASSERT_EQUAL_size_t(1, mark);
    for (int i = 0; i < 3; i++) {
        velo_region_t *r = velo_region_create(0);
        (void)str_in_region(r, 'n', 8);
        TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(r)));
    }
    TEST_ASSERT_FALSE(velo_lang_region_pool_since(&pool, mark, kept));
    velo_lang_region_pool_rewind(&pool, mark);
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    TEST_ASSERT_EQUAL_PTR(old, pool.items[0]);
    TEST_ASSERT_EACH_EQUAL_CHAR('o', kept->velo__bytes, 8);
    velo_lang_region_pool_rewind(&pool, mark); /* again: a no-op */
    velo_lang_region_pool_rewind(&pool, 5);    /* past the count: a no-op */
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    velo_lang_region_pool_free(&pool);
}

/* gitea #1786: a carried future's region leaves the pool across a rewind
 * and rejoins past the mark, where the next rewind destroys it. */
void
test_region_pool_untrack_keeps_one_across_a_rewind(void)
{
    velo_lang_region_pool_t pool = {0};
    size_t mark = velo_lang_region_pool_mark(&pool);
    velo_region_t *a = velo_region_create(0);
    velo_region_t *keep = velo_region_create(0);
    velo_region_t *c = velo_region_create(0);
    velo_cgstr *kept = str_in_region(keep, 'k', 8);
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(a)));
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(keep)));
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(c)));
    TEST_ASSERT_TRUE(velo_lang_region_pool_untrack_since(&pool, mark, keep));
    TEST_ASSERT_EQUAL_size_t(2, pool.count);
    TEST_ASSERT_EQUAL_PTR(a, pool.items[0]);
    TEST_ASSERT_EQUAL_PTR(c, pool.items[1]);
    TEST_ASSERT_FALSE(velo_lang_region_pool_untrack_since(&pool, mark, keep));
    velo_lang_region_pool_rewind(&pool, mark);
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, keep));
    TEST_ASSERT_EACH_EQUAL_CHAR('k', kept->velo__bytes, 8);
    TEST_ASSERT_TRUE(velo_lang_region_pool_since(&pool, mark, kept));
    /* below the mark it is not taken */
    TEST_ASSERT_FALSE(velo_lang_region_pool_untrack_since(&pool, 1, keep));
    velo_lang_region_pool_rewind(&pool, mark); /* the next rewind frees it */
    TEST_ASSERT_EQUAL_size_t(0, pool.count);
    TEST_ASSERT_FALSE(velo_lang_region_pool_untrack_since(NULL, 0, keep));
    TEST_ASSERT_FALSE(velo_lang_region_pool_untrack_since(&pool, 0, NULL));
    velo_lang_region_pool_free(&pool);
}

void
test_region_pool_mark_rewind_since_are_null_safe(void)
{
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_region_pool_mark(NULL));
    velo_lang_region_pool_rewind(NULL, 0);
    TEST_ASSERT_FALSE(velo_lang_region_pool_since(NULL, 0, "x"));
    velo_lang_region_pool_t pool = {0};
    TEST_ASSERT_FALSE(velo_lang_region_pool_since(&pool, 0, NULL));
    TEST_ASSERT_FALSE(velo_region_contains(NULL, "x"));
}

void
test_carry_copies_a_str_in_a_region_tracked_since_the_mark(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 256);
    velo_lang_region_pool_t pool = {0};
    velo_region_t *before = velo_region_create(0);
    velo_cgstr *old = str_in_region(before, 'b', 16);
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(before)));
    velo_arena_mark_t amark = velo_arena_mark(&a);
    size_t rmark = velo_lang_region_pool_mark(&pool);
    velo_region_t *pass = velo_region_create(0);
    velo_cgstr *fresh = str_in_region(pass, 'p', 100);
    TEST_ASSERT_TRUE(velo_lang_region_track(&pool, adopted(pass)));
    /* a header from before the mark over bytes in the pass's region */
    velo_cgstr *split = velo_arena_alloc(&a, sizeof *split);
    split->velo__bytes = fresh->velo__bytes + 90;
    split->velo__len = 10;
    TEST_ASSERT_TRUE(velo_lang_region_pool_since(&pool, rmark, fresh));
    bool ok = true;
    velo_cgstr_carry cf =
        velo_cgstr_carry_out(fresh, &a, amark, &pool, rmark, &ok);
    velo_cgstr_carry co =
        velo_cgstr_carry_out(old, &a, amark, &pool, rmark, &ok);
    velo_arena_mark_t later = velo_arena_mark(&a);
    velo_cgstr_carry cs =
        velo_cgstr_carry_out(split, &a, later, &pool, rmark, &ok);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_NULL(cf.velo__keep); /* copied */
    TEST_ASSERT_NULL(cs.velo__keep); /* copied: its bytes die */
    TEST_ASSERT_EQUAL_PTR(old, co.velo__keep);
    velo_arena_rewind(&a, later);
    velo_lang_region_pool_rewind(&pool, rmark); /* destroys `pass` */
    velo_cgstr *back = velo_cgstr_carry_in(&a, &cf);
    TEST_ASSERT_EQUAL_INT64(100, back->velo__len);
    TEST_ASSERT_EACH_EQUAL_CHAR('p', back->velo__bytes, 100);
    velo_cgstr *sback = velo_cgstr_carry_in(&a, &cs);
    TEST_ASSERT_EQUAL_INT64(10, sback->velo__len);
    TEST_ASSERT_EACH_EQUAL_CHAR('p', sback->velo__bytes, 10);
    TEST_ASSERT_EQUAL_PTR(old, velo_cgstr_carry_in(&a, &co));
    velo_lang_region_pool_free(&pool);
    velo_arena_fini(&a);
}

/* gitea #1407: an append that outgrows its buffer closes the buffer's spent
 * tail, which would otherwise hold one of the arena's few open tails. */
void
test_append_that_doubles_closes_the_spent_tail(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 4096);
    velo_cgstr empty = {.velo__bytes = "", .velo__len = 0};
    velo_cgstr piece = {.velo__bytes = "p", .velo__len = 1};
    velo_cgstr *s = velo_cgstr_append(&a, &empty, &piece); /* exact */
    const char *spent = s->velo__bytes + 1;
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, spent));
    velo_cgstr *t = velo_cgstr_append(&a, s, &piece); /* doubles */
    TEST_ASSERT_NOT_EQUAL(s->velo__bytes, t->velo__bytes);
    TEST_ASSERT_FALSE(velo_arena_tail_at(&a, spent));
    TEST_ASSERT_TRUE(velo_arena_tail_at(&a, t->velo__bytes + 2));
    TEST_ASSERT_EQUAL_STRING_LEN("pp", t->velo__bytes, 2);
    velo_arena_fini(&a);
}

/* velo_cgarena_since stops at the current chunk: the spares past it are
 * empty, so it never reads them. A sentinel cursor one byte into a spare
 * shows whether the walk reached it (gitea #1757). */
void
test_since_stops_at_the_current_chunk(void)
{
    velo_arena_t a;
    velo_arena_init(&a, 64);
    for (int i = 0; i < 400; i++) {
        TEST_ASSERT_NOT_NULL(velo_arena_alloc(&a, 24));
    }
    velo_arena_reset(&a);
    (void)velo_arena_alloc(&a, 24);
    velo_arena_mark_t mark = velo_arena_mark(&a);
    velo_arena_chunk_t *spare = a.current->next;
    TEST_ASSERT_NOT_NULL(spare);
    TEST_ASSERT_EQUAL_PTR(spare->base, spare->cur);
    spare->cur = spare->base + 1;
    TEST_ASSERT_FALSE(velo_cgarena_since(&a, mark, spare->base));
    velo_arena_mark_t empty = {0};
    TEST_ASSERT_FALSE(velo_cgarena_since(&a, empty, spare->base));
    spare->cur = spare->base;
    velo_arena_fini(&a);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_carry_copies_a_header_behind_its_bytes);
    RUN_TEST(test_carry_keeps_a_value_from_before_the_mark);
    RUN_TEST(test_carry_rewind_copies_once_per_replacement);
    RUN_TEST(test_region_pool_rewind_destroys_only_past_the_mark);
    RUN_TEST(test_region_pool_mark_rewind_since_are_null_safe);
    RUN_TEST(test_carry_copies_a_str_in_a_region_tracked_since_the_mark);
    RUN_TEST(test_append_that_doubles_closes_the_spent_tail);
    RUN_TEST(test_since_stops_at_the_current_chunk);
    RUN_TEST(test_region_pool_untrack_keeps_one_across_a_rewind);
    return UNITY_END();
}
