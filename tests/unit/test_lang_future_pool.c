/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_future_pool.c
 * @brief Unit tests for the domain.velo per-run future pool — in particular
 * velo_lang_future_recycle, the per-iteration reclaim seam: a recycled future
 * leaves the pool (and drops the pool's reference) early, while everything
 * still pooled is released exactly once by velo_lang_future_pool_free.
 */

#include <stdatomic.h>
#include <stddef.h>

#include "velo/future.h"
#include "velo/lang/future_pool.h"
#include "velo/region.h"

#include "unity.h"

static velo_lang_future_pool_t g_pool;

void
setUp(void)
{
    g_pool.items = NULL;
    g_pool.count = 0;
    g_pool.cap = 0;
}

void
tearDown(void)
{
    velo_lang_future_pool_free(&g_pool);
}

void
test_new_pools_one_reference_each(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    velo_future_t *b = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_EQUAL_size_t(2, g_pool.count);
}

void
test_recycle_removes_and_releases_tail(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    velo_future_t *b = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);

    /* The common caller: recycle the most recent mint. */
    velo_lang_future_recycle(&g_pool, b);
    TEST_ASSERT_EQUAL_size_t(1, g_pool.count);
    TEST_ASSERT_EQUAL_PTR(a, g_pool.items[0]);
}

void
test_recycle_removes_middle_entry(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    velo_future_t *b = velo_lang_future_new(&g_pool);
    velo_future_t *c = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(c);

    velo_lang_future_recycle(&g_pool, b);
    TEST_ASSERT_EQUAL_size_t(2, g_pool.count);
    /* Swap-remove: the tail took the vacated slot; order is irrelevant to
     * pool_free. Both survivors must still be pooled. */
    TEST_ASSERT_TRUE((g_pool.items[0] == a && g_pool.items[1] == c) ||
                     (g_pool.items[0] == c && g_pool.items[1] == a));
}

void
test_recycle_unknown_future_is_a_no_op(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    velo_future_t *stray = velo_future_create();
    TEST_ASSERT_NOT_NULL(stray);

    velo_lang_future_recycle(&g_pool, stray);
    TEST_ASSERT_EQUAL_size_t(1, g_pool.count);
    TEST_ASSERT_EQUAL_PTR(a, g_pool.items[0]);

    velo_future_release(stray);
}

void
test_recycle_is_null_safe(void)
{
    velo_lang_future_recycle(NULL, NULL);
    velo_future_t *a = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    velo_lang_future_recycle(&g_pool, NULL);
    TEST_ASSERT_EQUAL_size_t(1, g_pool.count);
}

/* The teeth for the RELEASE half: without velo_future_release inside
 * recycle, every count/items assertion above still passes and the recycle
 * degrades to a pure leak — the exact thing the seam exists to fix. Hold a
 * second reference so the cell survives and its refcount is observable:
 * 2 before the recycle, 1 after. */
void
test_recycle_releases_the_pool_reference(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    velo_future_acquire(a);
    TEST_ASSERT_EQUAL_UINT(2, (unsigned)atomic_load(&a->rc.refcount));

    velo_lang_future_recycle(&g_pool, a);
    TEST_ASSERT_EQUAL_size_t(0, g_pool.count);
    TEST_ASSERT_EQUAL_UINT(1, (unsigned)atomic_load(&a->rc.refcount));

    velo_future_release(a);
}

void
test_recycle_all_then_free_empty_pool(void)
{
    velo_future_t *a = velo_lang_future_new(&g_pool);
    velo_future_t *b = velo_lang_future_new(&g_pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);

    velo_lang_future_recycle(&g_pool, a);
    velo_lang_future_recycle(&g_pool, b);
    TEST_ASSERT_EQUAL_size_t(0, g_pool.count);
    /* tearDown's pool_free must not double-release; under ASan/valgrind a
     * recycled cell re-released here would fault. */
}

/* ---- the RESULT REGION a by-ref future carries (backlog #41) ---------------
 *
 * A by-ref result travels in a region the CONSUMER adopts when it reads the
 * value. A future whose value is never read — the losing arm of a multi-case
 * select — would otherwise orphan it, so the future records the region and
 * the LAST RELEASE reclaims what nobody took (velo_future_release; the
 * reclaim lived in this pool until the caller-frees velo_ref_dec gave the
 * release a last-reference arm). The pool paths exercised here still reach
 * it — their release IS the last one — so these cases pin the same
 * observable through the new seam.
 *
 * The discriminator is OWNERSHIP HAVING LEFT the future, not the region's
 * state: an adopter may destroy its region before the last release, so a
 * stale record would be read after free. These cases pin both halves.
 *
 * THEY HAVE TEETH ONLY UNDER ASan, and that is worth knowing before reading a
 * green ctest as coverage: measured, neutering velo_future_forget_region leaves
 * this binary reporting 11 Tests 0 Failures in an ordinary Debug build, while
 * the ASan build fails with a heap-use-after-free. The CI-enforced pins for
 * the class are examples/select_multi_byref_loop.velo through
 * codegen_parity_asan — and this very binary through asan_runtime_tier, which
 * runs it instrumented on every ladder. */

/* A region a test can hand over exactly as a producer would. */
static velo_region_t *
sealed_region(void)
{
    velo_region_t *r = velo_region_create(0);
    TEST_ASSERT_NOT_NULL(r);
    velo_region_detach(r); /* BUILDING -> SEALED, as a producer publishes */
    return r;
}

static void
test_pool_free_reclaims_an_untaken_region(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    int payload = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill_region(f, &payload, sizeof payload,
                                                 sealed_region()));
    /* Nobody read the value, so nobody adopted: the pool's release — the
     * last reference — must free the region. Under ASan/LSan a miss here is
     * a leak report, which is exactly how the bug was found. */
    velo_lang_future_pool_free(&pool);
}

static void
test_pool_free_leaves_a_taken_region_alone(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    velo_region_t *r = sealed_region();
    int payload = 7;
    TEST_ASSERT_TRUE(
        velo_promise_fulfill_region(f, &payload, sizeof payload, r));

    /* The consumer's half: adopt, then TAKE it from the future. */
    velo_region_adopt(r);
    velo_future_forget_region(f);
    /* ...and, as the per-binding region slot does, destroy it while the future
     * is still pooled. This is the shape that made a state-only reclaim a
     * use-after-free. */
    velo_region_destroy(r);

    velo_lang_future_pool_free(&pool);
}

/* gitea #393: the consumer TAKES the region from the cell, once. A second
 * read of the same settled future (a double await) must get NULL — the first
 * taker owns the region — while the payload, the cell's immutable answer,
 * still names it on every read. Adopting the payload's field instead was the
 * native double-await abort. */
static void
test_take_region_answers_once(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    velo_region_t *r = sealed_region();
    int payload = 7;
    TEST_ASSERT_TRUE(
        velo_promise_fulfill_region(f, &payload, sizeof payload, r));
    TEST_ASSERT_EQUAL_PTR(r, velo_future_take_region(f));
    velo_region_adopt(r);
    TEST_ASSERT_NULL(velo_future_take_region(f));
    int again = 0;
    velo_future_get(f, &again, sizeof again);
    TEST_ASSERT_EQUAL_INT(7, again); /* the value still answers */
    TEST_ASSERT_NULL(velo_future_take_region(NULL));
    /* The taker owns it: the pool's release must not reclaim it (a
     * double free under ASan if the take did not also forget). */
    velo_lang_future_pool_free(&pool);
    velo_region_destroy(r);
}

static void
test_recycle_reclaims_an_untaken_region(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    int payload = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill_region(f, &payload, sizeof payload,
                                                 sealed_region()));
    /* No emitted path reaches recycle with an UNTAKEN region today — the
     * consumer's forget always precedes the recycle, and the fault bail jumps
     * past the recycle entirely — so this pins the API CONTRACT rather than a
     * live path: whatever is still recorded when the last reference drops is
     * reclaimed, whichever exit took the future out of the pool. */
    velo_lang_future_recycle(&pool, f);
    velo_lang_future_pool_free(&pool);
}

static void
test_region_reclaim_is_null_safe(void)
{
    velo_region_destroy_if_unadopted(NULL);
    velo_future_forget_region(NULL);
    /* A future carrying NO region (a by-VALUE result) must pass through. */
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    int payload = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill(f, &payload, sizeof payload));
    velo_lang_future_pool_free(&pool);
}

/* ---- the scoped-pool rewind (gitea #228 S0) --------------------------------
 *
 * velo_lang_future_pool_rewind releases only SETTLED cells past the mark and
 * keeps the PENDING ones, compacted to [mark, mark + kept). Release is
 * observed through the refcount: each test holds its OWN reference on every
 * cell it inspects, so a released cell drops from 2 to 1 (and survives for
 * the assertion) while a kept one stays at 2. */

static unsigned
refs(const velo_future_t *f)
{
    return (unsigned)atomic_load(&f->rc.refcount);
}

/* Mint one cell, take the test's own reference, optionally settle it. */
static velo_future_t *
mint(velo_lang_future_pool_t *pool, int settle)
{
    velo_future_t *f = velo_lang_future_new(pool);
    TEST_ASSERT_NOT_NULL(f);
    velo_future_acquire(f);
    int payload = 7;
    if (settle == 1) {
        TEST_ASSERT_TRUE(velo_promise_fulfill(f, &payload, sizeof payload));
    } else if (settle == 2) {
        TEST_ASSERT_TRUE(velo_promise_fail(f, 3));
    } else if (settle == 3) {
        TEST_ASSERT_TRUE(velo_promise_break(f));
    }
    return f;
}

enum { PENDING = 0, FULFILLED = 1, FAILED = 2, BROKEN = 3 };

/* The mixed case the slice plan names: a pending AND a settled cell BELOW the
 * mark (both untouched, whatever their state), and past it a pending /
 * settled / pending / settled / settled interleave. */
void
test_rewind_releases_settled_keeps_pending_compacted(void)
{
    velo_future_t *below_pending = mint(&g_pool, PENDING);
    velo_future_t *below_settled = mint(&g_pool, FULFILLED);
    size_t mark = g_pool.count;
    velo_future_t *p1 = mint(&g_pool, PENDING);
    velo_future_t *s1 = mint(&g_pool, FULFILLED);
    velo_future_t *p2 = mint(&g_pool, PENDING);
    velo_future_t *s2 = mint(&g_pool, FAILED);
    velo_future_t *s3 = mint(&g_pool, BROKEN);

    velo_lang_future_pool_rewind(&g_pool, mark);

    /* Below the mark: untouched, in place, still pooled. */
    TEST_ASSERT_EQUAL_PTR(below_pending, g_pool.items[0]);
    TEST_ASSERT_EQUAL_PTR(below_settled, g_pool.items[1]);
    TEST_ASSERT_EQUAL_UINT(2, refs(below_pending));
    TEST_ASSERT_EQUAL_UINT(2, refs(below_settled));
    /* Past it: the two pending cells kept, in mint order, at [mark, mark+2). */
    TEST_ASSERT_EQUAL_size_t(mark + 2, g_pool.count);
    TEST_ASSERT_EQUAL_PTR(p1, g_pool.items[mark]);
    TEST_ASSERT_EQUAL_PTR(p2, g_pool.items[mark + 1]);
    TEST_ASSERT_EQUAL_UINT(2, refs(p1));
    TEST_ASSERT_EQUAL_UINT(2, refs(p2));
    /* Every settled state — fulfilled, failed, broken — was released. */
    TEST_ASSERT_EQUAL_UINT(1, refs(s1));
    TEST_ASSERT_EQUAL_UINT(1, refs(s2));
    TEST_ASSERT_EQUAL_UINT(1, refs(s3));
    TEST_ASSERT_TRUE(g_pool.cap >= mark + 5); /* the array is kept */

    velo_future_release(s1);
    velo_future_release(s2);
    velo_future_release(s3);
    velo_future_release(p1);
    velo_future_release(p2);
    velo_future_release(below_pending);
    velo_future_release(below_settled);
}

/* The select-loser shape: a cell still pending at one rewind is kept ABOVE
 * the mark, so the next rewind to the SAME mark re-examines it and releases
 * it once it has settled — while a cell minted in between is handled on its
 * own state. */
void
test_rewind_reexamines_a_kept_pending_cell(void)
{
    size_t mark = g_pool.count;
    velo_future_t *loser = mint(&g_pool, PENDING);
    velo_future_t *winner = mint(&g_pool, FULFILLED);

    velo_lang_future_pool_rewind(&g_pool, mark);
    TEST_ASSERT_EQUAL_size_t(mark + 1, g_pool.count);
    TEST_ASSERT_EQUAL_PTR(loser, g_pool.items[mark]);
    TEST_ASSERT_EQUAL_UINT(1, refs(winner));

    /* Next pass: one more cell, still pending; the loser settles. */
    velo_future_t *next = mint(&g_pool, PENDING);
    int payload = 1;
    TEST_ASSERT_TRUE(velo_promise_fulfill(loser, &payload, sizeof payload));
    velo_lang_future_pool_rewind(&g_pool, mark);
    TEST_ASSERT_EQUAL_UINT(1, refs(loser));
    TEST_ASSERT_EQUAL_size_t(mark + 1, g_pool.count);
    TEST_ASSERT_EQUAL_PTR(next, g_pool.items[mark]);
    TEST_ASSERT_EQUAL_UINT(2, refs(next));

    /* Repeated rewinds with nothing settled change nothing. */
    velo_lang_future_pool_rewind(&g_pool, mark);
    velo_lang_future_pool_rewind(&g_pool, mark);
    TEST_ASSERT_EQUAL_size_t(mark + 1, g_pool.count);
    TEST_ASSERT_EQUAL_UINT(2, refs(next));

    velo_future_release(loser);
    velo_future_release(winner);
    velo_future_release(next);
}

/* An empty scope (mark == count) and a stale mark past count are no-ops; so
 * is a rewind after a pool_free reset (a Domain drain-join inside the scope),
 * which must never release the cells minted after the reset. */
void
test_rewind_empty_scope_and_stale_mark_are_no_ops(void)
{
    velo_future_t *a = mint(&g_pool, FULFILLED);
    velo_lang_future_pool_rewind(&g_pool, g_pool.count);
    velo_lang_future_pool_rewind(&g_pool, g_pool.count + 5);
    TEST_ASSERT_EQUAL_size_t(1, g_pool.count);
    TEST_ASSERT_EQUAL_UINT(2, refs(a));

    size_t mark = g_pool.count;          /* 1 */
    velo_lang_future_pool_free(&g_pool); /* the drain-join's reset */
    TEST_ASSERT_EQUAL_UINT(1, refs(a));
    velo_future_t *after = mint(&g_pool, FULFILLED); /* now at index 0 */
    velo_lang_future_pool_rewind(&g_pool, mark);
    TEST_ASSERT_EQUAL_size_t(1, g_pool.count);
    TEST_ASSERT_EQUAL_UINT(2, refs(after));

    velo_future_release(a);
    velo_future_release(after);
}

void
test_rewind_is_null_safe(void)
{
    velo_lang_future_pool_rewind(NULL, 0);
    velo_lang_future_pool_t empty = {0};
    velo_lang_future_pool_rewind(&empty, 0);
    TEST_ASSERT_EQUAL_size_t(0, empty.count);
}

/* A released cell carrying an UNTAKEN result region (a select loser's by-ref
 * value) has the region reclaimed by the release, as pool_free's does — under
 * ASan/LSan a miss is a leak report (see the region block above). */
void
test_rewind_reclaims_an_untaken_region(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *f = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(f);
    int payload = 7;
    TEST_ASSERT_TRUE(velo_promise_fulfill_region(f, &payload, sizeof payload,
                                                 sealed_region()));
    velo_lang_future_pool_rewind(&pool, 0);
    TEST_ASSERT_EQUAL_size_t(0, pool.count);
    velo_lang_future_pool_free(&pool);
}

/* gitea #1786: a carried future leaves the pool across a rewind (its
 * reference kept) and rejoins past the mark, where the next rewind releases
 * it; its result region and a replaced payload read back. */
static void
test_untrack_keeps_one_across_a_rewind(void)
{
    velo_lang_future_pool_t pool = {0};
    velo_future_t *old = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(old);
    size_t mark = pool.count;
    velo_future_t *a = velo_lang_future_new(&pool);
    velo_future_t *keep = velo_lang_future_new(&pool);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(keep);
    velo_region_t *r = sealed_region();
    struct {
        void *value;
        velo_region_t *region;
    } pl = {&pl, r};
    TEST_ASSERT_TRUE(velo_promise_fulfill_region(keep, &pl, sizeof pl, r));
    TEST_ASSERT_TRUE(velo_promise_fulfill(a, NULL, 0));
    TEST_ASSERT_EQUAL_PTR(r, velo_lang_future_result_region(keep));
    TEST_ASSERT_NULL(velo_lang_future_result_region(a)); /* no pair */
    TEST_ASSERT_NULL(velo_lang_future_result_region(NULL));
    TEST_ASSERT_FALSE(velo_lang_future_pool_untrack_since(&pool, mark, old));
    TEST_ASSERT_TRUE(velo_lang_future_pool_untrack_since(&pool, mark, keep));
    velo_lang_future_pool_rewind(&pool, mark); /* releases `a` alone */
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    TEST_ASSERT_TRUE(velo_lang_future_pool_track(&pool, keep));
    TEST_ASSERT_EQUAL_PTR(keep, pool.items[1]);
    int moved = 0;
    pl.value = &moved;
    velo_future_replace_value(keep, &pl, sizeof pl);
    pl.value = NULL;
    TEST_ASSERT_EQUAL_size_t(sizeof pl, velo_future_get(keep, &pl, sizeof pl));
    TEST_ASSERT_EQUAL_PTR(&moved, pl.value);
    TEST_ASSERT_EQUAL_PTR(r, velo_lang_future_result_region(keep));
    velo_future_replace_value(NULL, &pl, sizeof pl);
    TEST_ASSERT_FALSE(velo_lang_future_pool_untrack_since(NULL, 0, keep));
    TEST_ASSERT_FALSE(velo_lang_future_pool_track(NULL, keep));
    /* the next rewind releases it, and with it its untaken region */
    velo_lang_future_pool_rewind(&pool, mark);
    TEST_ASSERT_EQUAL_size_t(1, pool.count);
    velo_lang_future_pool_free(&pool);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_new_pools_one_reference_each);
    RUN_TEST(test_recycle_removes_and_releases_tail);
    RUN_TEST(test_recycle_removes_middle_entry);
    RUN_TEST(test_recycle_unknown_future_is_a_no_op);
    RUN_TEST(test_recycle_is_null_safe);
    RUN_TEST(test_recycle_releases_the_pool_reference);
    RUN_TEST(test_recycle_all_then_free_empty_pool);
    RUN_TEST(test_pool_free_reclaims_an_untaken_region);
    RUN_TEST(test_pool_free_leaves_a_taken_region_alone);
    RUN_TEST(test_take_region_answers_once);
    RUN_TEST(test_recycle_reclaims_an_untaken_region);
    RUN_TEST(test_region_reclaim_is_null_safe);
    RUN_TEST(test_rewind_releases_settled_keeps_pending_compacted);
    RUN_TEST(test_rewind_reexamines_a_kept_pending_cell);
    RUN_TEST(test_rewind_empty_scope_and_stale_mark_are_no_ops);
    RUN_TEST(test_rewind_is_null_safe);
    RUN_TEST(test_rewind_reclaims_an_untaken_region);
    RUN_TEST(test_untrack_keeps_one_across_a_rewind);
    return UNITY_END();
}
