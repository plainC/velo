/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_shared_snapshot.c
 * @brief A shared List's whole read is ONE snapshot, forced deterministically.
 *
 * Compiles shared_coll.c in with its SHARED_AFTER_ELEMENT seam set: after the
 * first element a whole read visits, the seam commits a write that replaces
 * EVERY element. A read of one snapshot still answers the old values for the
 * rest of its walk; a per-index read would mix old and new. Covers the three
 * readers: velo_lang_shared_walk (copy, iteration), _list_range (a slice) and
 * _list_has (`in`).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/chan.h"
#include "velo/lang/shared_coll.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h"

#include "unity.h"

static velo_lang_shared_t *g_list;
static bool g_armed;
/* Read through a variable, so the analyzer does not take the constant for a
 * str element's address. */
static volatile uint64_t g_new_base = 9000;
static volatile uint64_t g_old_base = 1000;

static void seam(void);
#define SHARED_AFTER_ELEMENT() seam()
/* The unity include is the point: the seam replaces shared_coll.c's no-op for
 * this translation unit only. */
#include "shared_coll.c" // NOLINT(bugprone-suspicious-include)

enum { N = 100, OLD = 1000, NEW = 9000 };

static velo_chan_pool_t g_pool;
static velo_scheduler_t *g_sched;

/* The rival: one write per armed read, replacing every element. */
static void
seam(void)
{
    if (!g_armed) {
        return;
    }
    g_armed = false;
    for (int64_t i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_lang_shared_list_set(g_list, i, g_new_base + (uint64_t)i));
    }
}

void
setUp(void)
{
    memset(&g_pool, 0, sizeof g_pool);
    velo_scheduler_reset_ids();
    g_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_sched);
    velo_worker_attach(g_sched);
    g_list = velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_list);
    for (uint64_t i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_lang_shared_list_append(g_list, g_old_base + i));
    }
    g_armed = false;
}

void
tearDown(void)
{
    velo_worker_detach(g_sched);
    velo_scheduler_destroy(g_sched);
    velo_chan_pool_free(&g_pool);
}

typedef struct {
    int64_t first;
    int64_t base; /* the first index the read visits */
    int64_t count;
    bool all_old;
} seen_t;

static bool
collect(int64_t key, uint64_t value, void *ctx)
{
    seen_t *s = ctx;
    if (s->count == 0) {
        s->first = key;
    }
    /* Elements arrive in index order; a walk's key is not the index. */
    s->all_old = s->all_old && value == (uint64_t)(OLD + s->base + s->count);
    s->count++;
    return true;
}

static void
test_walk_is_one_snapshot(void)
{
    seen_t s = {0, 0, 0, true};
    g_armed = true;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_walk(g_list, collect, &s));
    TEST_ASSERT_FALSE(g_armed); /* the write landed mid-walk */
    TEST_ASSERT_EQUAL_INT64(N, s.count);
    TEST_ASSERT_TRUE(s.all_old);
    uint64_t w = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(g_list, N - 1, &w));
    TEST_ASSERT_EQUAL_UINT64(NEW + N - 1, w); /* and it is live now */
}

static void
test_slice_is_one_snapshot(void)
{
    seen_t s = {0, 10, 0, true};
    g_armed = true;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_range(g_list, true, 10, true,
                                                         90, collect, &s));
    TEST_ASSERT_FALSE(g_armed);
    TEST_ASSERT_EQUAL_INT64(10, s.first);
    TEST_ASSERT_EQUAL_INT64(80, s.count);
    TEST_ASSERT_TRUE(s.all_old);
}

static void
test_in_is_one_snapshot(void)
{
    size_t seen = 0;
    /* The old last element is found though the write replaced it... */
    g_armed = true;
    TEST_ASSERT_EQUAL_INT(
        1, velo_lang_shared_list_has(g_list, VELO_LANG_SHARED_NEEDLE_WORD,
                                     OLD + N - 1, &seen));
    TEST_ASSERT_FALSE(g_armed);
    TEST_ASSERT_EQUAL_UINT64(N, seen);
}

static void
test_in_never_sees_the_rival_write(void)
{
    size_t seen = 0;
    /* ...and the write's own value is not in the snapshot. */
    g_armed = true;
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_has(g_list, VELO_LANG_SHARED_NEEDLE_WORD,
                                     NEW + N - 1, &seen));
    TEST_ASSERT_FALSE(g_armed);
    TEST_ASSERT_EQUAL_UINT64(N, seen);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_walk_is_one_snapshot);
    RUN_TEST(test_slice_is_one_snapshot);
    RUN_TEST(test_in_is_one_snapshot);
    RUN_TEST(test_in_never_sees_the_rival_write);
    return UNITY_END();
}
