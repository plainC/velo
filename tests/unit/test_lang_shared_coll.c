/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_shared_coll.c
 * @brief The shared-collection runtime (velo/lang/shared_coll.h): the single
 * operations, the read-modify-write and its faults, the set form, str keys
 * and values (the collection's own copy, its release after a grace period),
 * the owning pool's release (velo_chan_pool_hold), and the transaction
 * block's runtime (a validated absent read, the block's ops, an abort).
 */

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h"
#include "velo/core/thread.h"
#include "velo/lang/cgstr.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/shared_coll.h"
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* velo_worker_attach / _detach */
#include "velo/types.h"         /* velo_scheduler_t */

#include "unity.h"

static velo_chan_pool_t g_pool;

/* The scheduler a transaction test attaches to its thread (a QSBR
 * participant, as a language task's thread is); released in tearDown, so a
 * failed assertion leaves no scheduler registered for the next test. */
static velo_scheduler_t *g_txn_sched;

void
setUp(void)
{
    memset(&g_pool, 0, sizeof g_pool);
}

void
tearDown(void)
{
    velo_lang_shared_txn_abort();
    if (g_txn_sched != NULL) {
        velo_worker_detach(g_txn_sched);
        velo_scheduler_destroy(g_txn_sched);
        g_txn_sched = NULL;
    }
    velo_chan_pool_free(&g_pool);
}

static void
txn_sched_attach(void)
{
    velo_scheduler_reset_ids();
    g_txn_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_txn_sched);
    velo_worker_attach(g_txn_sched);
}

static uint64_t
f64_word(double d)
{
    uint64_t w;
    memcpy(&w, &d, sizeof w);
    return w;
}

static double
word_f64(uint64_t w)
{
    double d;
    memcpy(&d, &w, sizeof d);
    return d;
}

static void
test_dict_single_ops(void)
{
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    uint64_t v = 7;
    TEST_ASSERT_FALSE(velo_lang_shared_find(d, 3, &v));
    TEST_ASSERT_EQUAL_UINT64(7, v);
    TEST_ASSERT_EQUAL_UINT64(42, velo_lang_shared_get_or(d, 3, 42));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 3, 30));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, -3, 31));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, INT64_MIN, 32));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, INT64_MAX, 33));
    TEST_ASSERT_EQUAL_INT64(4, velo_lang_shared_len(d));
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 3, &v));
    TEST_ASSERT_EQUAL_UINT64(30, v);
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, -3, &v));
    TEST_ASSERT_EQUAL_UINT64(31, v);
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, INT64_MIN, &v));
    TEST_ASSERT_EQUAL_UINT64(32, v);
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, INT64_MAX, &v));
    TEST_ASSERT_EQUAL_UINT64(33, v);
    TEST_ASSERT_TRUE(velo_lang_shared_contains(d, -3));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, 4));
    TEST_ASSERT_EQUAL_UINT64(30, velo_lang_shared_get_or(d, 3, 42));
    /* Replacing keeps the count. */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 3, 300));
    TEST_ASSERT_EQUAL_INT64(4, velo_lang_shared_len(d));
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(d, 3));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_remove(d, 3));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, 3));
    TEST_ASSERT_EQUAL_INT64(3, velo_lang_shared_len(d));
}

/* A stored word equal to either sentinel of velo_lang_shared_find is still a
 * present value. */
static void
test_dict_sentinel_words(void)
{
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 1, 0));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 2, UINT64_MAX));
    uint64_t v = 5;
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 1, &v));
    TEST_ASSERT_EQUAL_UINT64(0, v);
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 2, &v));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, v);
    TEST_ASSERT_FALSE(velo_lang_shared_find(d, 3, &v));
}

static void
test_update_int(void)
{
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_KEY_NOT_FOUND,
        velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, 9));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 9, 10));
    struct {
        velo_lang_shared_op_t op;
        int64_t operand;
        int64_t want;
    } rows[] = {
        {VELO_LANG_SHARED_OP_ADD, 5, 15},
        {VELO_LANG_SHARED_OP_SUB, 20, -5},
        {VELO_LANG_SHARED_OP_MUL, 3, -15},
        {VELO_LANG_SHARED_OP_FLOORDIV, 4, -4},
        {VELO_LANG_SHARED_OP_MOD, 3, 2},
        {VELO_LANG_SHARED_OP_POW, 5, 32},
        {VELO_LANG_SHARED_OP_BITOR, 5, 37},
        {VELO_LANG_SHARED_OP_BITAND, 12, 4},
        {VELO_LANG_SHARED_OP_BITXOR, 6, 2},
        {VELO_LANG_SHARED_OP_SHR, 1, 1},
        {VELO_LANG_SHARED_OP_SHL, 5, 32},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_lang_shared_update(d, 9, rows[i].op, false,
                                       (uint64_t)rows[i].operand));
        uint64_t v = 0;
        TEST_ASSERT_TRUE(velo_lang_shared_find(d, 9, &v));
        TEST_ASSERT_EQUAL_INT64(rows[i].want, (int64_t)v);
    }
    /* A fault stores nothing. */
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_DIV_ZERO,
        velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_FLOORDIV, false, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_MOD_ZERO,
        velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_MOD, false, 0));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_POW_NEG_EXP,
                          velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_POW,
                                                  false, (uint64_t)-1));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_SHIFT_RANGE,
        velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_SHL, false, 64));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_SHIFT_RANGE,
                          velo_lang_shared_update(d, 9, VELO_LANG_SHARED_OP_SHR,
                                                  false, (uint64_t)-1));
    uint64_t v = 0;
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 9, &v));
    TEST_ASSERT_EQUAL_INT64(32, (int64_t)v);
    /* The int wrap rule of `+`. */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 8, (uint64_t)INT64_MAX));
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_update(d, 8, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 8, &v));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, (int64_t)v);
}

static void
test_update_float(void)
{
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, 1, f64_word(1.5)));
    struct {
        velo_lang_shared_op_t op;
        double operand;
        double want;
    } rows[] = {
        {VELO_LANG_SHARED_OP_ADD, 2.5, 4.0},
        {VELO_LANG_SHARED_OP_SUB, 1.0, 3.0},
        {VELO_LANG_SHARED_OP_MUL, 1.5, 4.5},
        {VELO_LANG_SHARED_OP_DIV, 2.0, 2.25},
        {VELO_LANG_SHARED_OP_POW, 2.0, 5.0625},
        {VELO_LANG_SHARED_OP_FLOORDIV, 2.0, 2.0},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_lang_shared_update(d, 1, rows[i].op, true,
                                       f64_word(rows[i].operand)));
        uint64_t v = 0;
        TEST_ASSERT_TRUE(velo_lang_shared_find(d, 1, &v));
        TEST_ASSERT_TRUE(rows[i].want == word_f64(v));
    }
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_DIV_ZERO,
                          velo_lang_shared_update(d, 1, VELO_LANG_SHARED_OP_DIV,
                                                  true, f64_word(0.0)));
}

static void
test_set_ops(void)
{
    velo_lang_shared_t *s =
        velo_lang_shared_new(&g_pool, true, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_TRUE(velo_lang_shared_store(s, 5, 0));
    TEST_ASSERT_TRUE(velo_lang_shared_store(s, 5, 0));
    TEST_ASSERT_TRUE(velo_lang_shared_store(s, -1, 0));
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_shared_len(s));
    TEST_ASSERT_TRUE(velo_lang_shared_contains(s, 5));
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(s, 5));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_remove(s, 5));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(s, 5));
    TEST_ASSERT_EQUAL_INT64(1, velo_lang_shared_len(s));
}

/* A str key word over @p text, in storage the caller owns. */
static int64_t
str_word(velo_cgstr *s, const char *text)
{
    s->velo__bytes = text;
    s->velo__len = (int64_t)strlen(text);
    return (int64_t)(uintptr_t)s;
}

/* str keys: equal content in distinct storage names one key, and the
 * collection keeps its own copy (the caller's buffer is overwritten and freed
 * after each store, so a borrowed key would read garbage or, under ASan,
 * freed memory). */
static void
test_str_keys(void)
{
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_STR,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    velo_cgstr q;
    for (int i = 0; i < 100; i++) {
        char *buf = malloc(16);
        TEST_ASSERT_NOT_NULL(buf);
        (void)snprintf(buf, 16, "key-%d", i);
        velo_cgstr k = {buf, (int64_t)strlen(buf)};
        TEST_ASSERT_TRUE(
            velo_lang_shared_store(d, (int64_t)(uintptr_t)&k, (uint64_t)i));
        memset(buf, 'x', 15);
        free(buf);
    }
    TEST_ASSERT_EQUAL_INT64(100, velo_lang_shared_len(d));
    char local[16];
    for (int i = 0; i < 100; i++) {
        (void)snprintf(local, sizeof local, "key-%d", i);
        uint64_t v = 0;
        TEST_ASSERT_TRUE(velo_lang_shared_find(d, str_word(&q, local), &v));
        TEST_ASSERT_EQUAL_UINT64((uint64_t)i, v);
    }
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, str_word(&q, "key-100")));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, str_word(&q, "key-1 ")));
    /* the empty key is a key; a prefix of a key is another */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, str_word(&q, ""), 7));
    TEST_ASSERT_EQUAL_UINT64(7,
                             velo_lang_shared_get_or(d, str_word(&q, ""), 0));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, str_word(&q, "key-")));
    /* a replace keeps the count and the first-stored key */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, str_word(&q, "key-5"), 55));
    TEST_ASSERT_EQUAL_INT64(101, velo_lang_shared_len(d));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_update(d, str_word(&q, "key-5"),
                                                     VELO_LANG_SHARED_OP_ADD,
                                                     false, 1));
    TEST_ASSERT_EQUAL_UINT64(
        56, velo_lang_shared_get_or(d, str_word(&q, "key-5"), 0));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_KEY_NOT_FOUND,
                          velo_lang_shared_update(d, str_word(&q, "nope"),
                                                  VELO_LANG_SHARED_OP_ADD,
                                                  false, 1));
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(d, str_word(&q, "key-5")));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_remove(d, str_word(&q, "key-5")));
    TEST_ASSERT_EQUAL_INT64(100, velo_lang_shared_len(d));
    velo_lang_shared_t *s = velo_lang_shared_new(
        &g_pool, true, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_TRUE(velo_lang_shared_store(s, str_word(&q, "a"), 0));
    TEST_ASSERT_TRUE(velo_lang_shared_store(s, str_word(&q, "a"), 0));
    TEST_ASSERT_EQUAL_INT64(1, velo_lang_shared_len(s));
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(s, str_word(&q, "a")));
    TEST_ASSERT_EQUAL_INT64(0, velo_lang_shared_len(s));
}

/* str VALUES: a store copies the value (the caller's buffer is wiped and
 * freed after it), a read answers the collection's copy, a replace and a
 * remove release the old copy (balanced under ASan/LSan at the pool free). */
static void
test_str_values(void)
{
    velo_lang_shared_t *d = velo_lang_shared_new(
        &g_pool, false, VELO_LANG_SHARED_KEYS_STR, VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(d);
    velo_cgstr q;
    velo_cgstr vq;
    for (int i = 0; i < 50; i++) {
        char *buf = malloc(16);
        TEST_ASSERT_NOT_NULL(buf);
        (void)snprintf(buf, 16, "val-%d", i);
        velo_cgstr v = {buf, (int64_t)strlen(buf)};
        char key[16];
        (void)snprintf(key, sizeof key, "key-%d", i);
        TEST_ASSERT_TRUE(velo_lang_shared_store(d, str_word(&q, key),
                                                (uint64_t)(uintptr_t)&v));
        memset(buf, 'x', 15);
        free(buf);
    }
    for (int i = 0; i < 50; i++) {
        char key[16];
        char want[16];
        (void)snprintf(key, sizeof key, "key-%d", i);
        (void)snprintf(want, sizeof want, "val-%d", i);
        uint64_t w = 0;
        TEST_ASSERT_TRUE(velo_lang_shared_find(d, str_word(&q, key), &w));
        const velo_cgstr *got = (const velo_cgstr *)(uintptr_t)w;
        TEST_ASSERT_EQUAL_INT64((int64_t)strlen(want), got->velo__len);
        TEST_ASSERT_EQUAL_MEMORY(want, got->velo__bytes, strlen(want));
    }
    /* a replace and a remove; get_or answers the default's own word */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, str_word(&q, "key-3"),
                                            (uint64_t)str_word(&vq, "new")));
    uint64_t w = velo_lang_shared_get_or(d, str_word(&q, "key-3"), 0);
    TEST_ASSERT_EQUAL_MEMORY(
        "new", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 3);
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(d, str_word(&q, "key-4")));
    uint64_t dflt = (uint64_t)str_word(&vq, "dflt");
    TEST_ASSERT_EQUAL_UINT64(
        dflt, velo_lang_shared_get_or(d, str_word(&q, "key-4"), dflt));
    TEST_ASSERT_EQUAL_INT64(49, velo_lang_shared_len(d));
    /* int keys with str values */
    velo_lang_shared_t *e =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_TRUE(
        velo_lang_shared_store(e, -5, (uint64_t)str_word(&vq, "")));
    TEST_ASSERT_TRUE(velo_lang_shared_find(e, -5, &w));
    TEST_ASSERT_EQUAL_INT64(0, ((const velo_cgstr *)(uintptr_t)w)->velo__len);
}

static int g_released;

static void
count_release(void *obj)
{
    TEST_ASSERT_EQUAL_PTR(&g_released, obj);
    g_released++;
}

/* The pool releases each held object once, at its free, and is reusable. */
static void
test_pool_hold_releases(void)
{
    g_released = 0;
    for (int i = 0; i < 9; i++) {
        TEST_ASSERT_TRUE(
            velo_chan_pool_hold(&g_pool, &g_released, count_release));
    }
    TEST_ASSERT_NOT_NULL(velo_chan_new(&g_pool));
    TEST_ASSERT_EQUAL_INT(0, g_released);
    velo_chan_pool_free(&g_pool);
    TEST_ASSERT_EQUAL_INT(9, g_released);
    TEST_ASSERT_EQUAL_size_t(0, g_pool.nheld);
    velo_chan_pool_free(&g_pool);
    TEST_ASSERT_EQUAL_INT(9, g_released);
}

enum { WRITERS = 8, ROUNDS = 4000 };

static velo_lang_shared_t *g_shared;
static atomic_int g_ready;
static atomic_int g_done;
static atomic_int g_error;

static void
barrier(atomic_int *count, int n)
{
    atomic_fetch_add(count, 1);
    while (atomic_load(count) < n) {
        velo_thread_yield();
    }
}

/* One scheduler thread: ROUNDS `d[0] += 1`, and stores flipping key 1
 * between -1 (all ones, a find sentinel's word) and 0 while every read of it
 * must still find it. */
static void *
writer_main(void *arg)
{
    unsigned writer = (unsigned)(uintptr_t)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_ready, WRITERS);
        barrier(&g_done, WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_ready, WRITERS);
    for (int i = 0; i < ROUNDS; i++) {
        if (velo_lang_shared_update(g_shared, 0, VELO_LANG_SHARED_OP_ADD, false,
                                    1) != 0) {
            atomic_store(&g_error, 2);
        }
        if (!velo_lang_shared_store(
                g_shared, 1, ((unsigned)i + writer) % 2 ? UINT64_MAX : 0)) {
            atomic_store(&g_error, 3);
        }
        uint64_t v = 5;
        if (!velo_lang_shared_find(g_shared, 1, &v) ||
            (v != 0 && v != UINT64_MAX)) {
            atomic_store(&g_error, 4);
        }
        velo_qsbr_domain_t *limbo = velo_scheduler_qsbr_domain();
        (void)velo_qsbr_reclaim_quiescent(limbo, qid, VELO_QSBR_RECLAIM_BATCH);
    }
    velo_qsbr_offline(qid);
    barrier(&g_done, WRITERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* No `+=` is lost under WRITERS scheduler threads, and a stored word equal to
 * a find sentinel is never read as absent. */
static void
test_update_concurrent_exact_sum(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                                    VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_shared);
    TEST_ASSERT_TRUE(velo_lang_shared_store(g_shared, 0, 0));
    TEST_ASSERT_TRUE(velo_lang_shared_store(g_shared, 1, 0));
    atomic_store(&g_ready, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_error, 0);
    velo_thread_t threads[WRITERS];
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_spawn(&threads[w], writer_main, (void *)(uintptr_t)w);
    }
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_join(&threads[w]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    uint64_t v = 0;
    TEST_ASSERT_TRUE(velo_lang_shared_find(g_shared, 0, &v));
    TEST_ASSERT_EQUAL_INT64((int64_t)WRITERS * ROUNDS, (int64_t)v);
}

/* gitea #1053: a reader that never yields beside a writer that never yields.
 * The reader reports its scheduler quiescent once per 64 reads, so once the
 * writer stops, every node it displaced clears its grace period: the writer
 * drains its limbo to zero while the reader is still in its loop. Without
 * the report the reader holds every grace period open and nothing drains.
 * The writer waits for two report intervals of reads every NYR_PACE stores
 * (about two retires each, so far fewer retires than the
 * VELO_QSBR_RECLAIM_BATCH between two of its own reclaims), so the reader
 * reports between any two of them and the limbo's peak does not depend on how
 * much CPU a loaded box gives the reader. */
enum {
    NYR_KEYS = 64,
    NYR_STORES = 200000,
    NYR_PACE = 256,
    NYR_DRAIN_ROUNDS = 64
};

static atomic_int g_nyr_ready;
static atomic_int g_nyr_done;
static atomic_int g_nyr_writing;
static atomic_ulong g_nyr_reads;
static atomic_size_t g_nyr_peak;
static atomic_size_t g_nyr_left;

static void *
nyr_reader_main(void *arg)
{
    (void)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        atomic_store(&g_nyr_writing, 0);
        barrier(&g_nyr_ready, 2);
        barrier(&g_nyr_done, 2);
        return NULL;
    }
    velo_worker_attach(sched);
    barrier(&g_nyr_ready, 2);
    unsigned long reads = 0;
    while (atomic_load(&g_nyr_writing)) {
        uint64_t v = 0;
        if (!velo_lang_shared_find(g_shared, (int64_t)(reads % NYR_KEYS), &v)) {
            atomic_store(&g_error, 2);
        }
        reads++;
        atomic_store_explicit(&g_nyr_reads, reads, memory_order_relaxed);
    }
    /* Off the trie before the writer's teardown frees what it retired. */
    velo_qsbr_offline((unsigned)sched->header.task_id);
    barrier(&g_nyr_done, 2);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* Waits until the reader has made @p n more reads, or has failed. */
static void
nyr_wait_reads(unsigned long n)
{
    unsigned long from = atomic_load(&g_nyr_reads);
    while (atomic_load(&g_nyr_reads) - from < n && atomic_load(&g_error) == 0) {
        velo_thread_yield();
    }
}

static void *
nyr_writer_main(void *arg)
{
    (void)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 3);
        atomic_store(&g_nyr_writing, 0);
        barrier(&g_nyr_ready, 2);
        barrier(&g_nyr_done, 2);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_nyr_ready, 2);
    size_t peak = 0;
    for (int i = 0; i < NYR_STORES; i++) {
        if (!velo_lang_shared_store(g_shared, i % NYR_KEYS, (uint64_t)i)) {
            atomic_store(&g_error, 4);
        }
        size_t p = velo_qsbr_pending(sched->gc_domain);
        if (p > peak) {
            peak = p;
        }
        if ((i + 1) % NYR_PACE == 0) {
            nyr_wait_reads(128ul);
        }
    }
    /* The drain: each round reports this writer quiescent and frees what
     * every participant has passed, then lets the reader make two report
     * intervals of reads. */
    for (int r = 0;
         r < NYR_DRAIN_ROUNDS && velo_qsbr_pending(sched->gc_domain) != 0;
         r++) {
        (void)velo_qsbr_reclaim_quiescent(sched->gc_domain, qid, SIZE_MAX);
        nyr_wait_reads(128ul);
    }
    (void)velo_qsbr_reclaim_quiescent(sched->gc_domain, qid, SIZE_MAX);
    atomic_store(&g_nyr_left, velo_qsbr_pending(sched->gc_domain));
    atomic_store(&g_nyr_peak, peak);
    atomic_store(&g_nyr_writing, 0);
    velo_qsbr_offline(qid);
    barrier(&g_nyr_done, 2);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

static void
test_nonyielding_reader_lets_the_writer_reclaim(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                                    VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_shared);
    for (int k = 0; k < NYR_KEYS; k++) {
        TEST_ASSERT_TRUE(velo_lang_shared_store(g_shared, k, 0));
    }
    atomic_store(&g_nyr_ready, 0);
    atomic_store(&g_nyr_done, 0);
    atomic_store(&g_nyr_writing, 1);
    atomic_store(&g_nyr_reads, 0);
    atomic_store(&g_nyr_peak, 0);
    atomic_store(&g_nyr_left, 0);
    atomic_store(&g_error, 0);
    velo_thread_t reader;
    velo_thread_t writer;
    velo_thread_spawn(&reader, nyr_reader_main, NULL);
    velo_thread_spawn(&writer, nyr_writer_main, NULL);
    velo_thread_join(&writer);
    velo_thread_join(&reader);
    size_t peak = atomic_load(&g_nyr_peak);
    size_t left = atomic_load(&g_nyr_left);
    printf("non-yielding reader: writer limbo peak %zu, left %zu, %lu reads\n",
           peak, left, atomic_load(&g_nyr_reads));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_size_t(0, left);
    TEST_ASSERT_LESS_THAN_UINT64(NYR_STORES / 4, peak);
}

/* gitea #917: the spike's shape. TXW scheduler threads each run TXB
 * transaction blocks on one shared Dict of TXK keys (8 reads and 8 `+=`
 * each), never yielding, never reporting by hand. Every writer's limbo
 * stays a few batches deep on average (its own reclaim after a commit, the
 * re-run's report) and no increment is lost. */
enum { TXW = 4, TXK = 1000, TXB = 20000, TXR = 8 };

static atomic_int g_tx_ready;
static atomic_int g_tx_done;
static atomic_size_t g_tx_peak;
static atomic_ullong g_tx_sum;

static void *
tx_writer_main(void *arg)
{
    uint64_t x = (uint64_t)(uintptr_t)arg * 7919u + 1u;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_tx_ready, TXW);
        barrier(&g_tx_done, TXW);
        return NULL;
    }
    velo_worker_attach(sched);
    barrier(&g_tx_ready, TXW);
    size_t peak = 0;
    unsigned long long sum = 0;
    for (int b = 0; b < TXB; b++) {
        bool committed = false;
        while (!committed) {
            if (velo_lang_shared_txn_begin(g_shared) != 0) {
                atomic_store(&g_error, 2);
                break;
            }
            /* The reads give the block a read set to validate. */
            for (int j = 0; j < TXR; j++) {
                uint64_t v = 0;
                (void)velo_lang_shared_find(
                    g_shared, (int64_t)((x + (uint64_t)j * 37u) % TXK), &v);
            }
            for (int j = 0; j < TXR; j++) {
                if (velo_lang_shared_update(
                        g_shared,
                        (int64_t)((x + (uint64_t)j * 101u + 7u) % TXK),
                        VELO_LANG_SHARED_OP_ADD, false, 1) != 0) {
                    atomic_store(&g_error, 3);
                }
            }
            if (velo_lang_shared_txn_commit(&committed) != 0) {
                atomic_store(&g_error, 4);
                break;
            }
        }
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        size_t p = velo_qsbr_pending(sched->gc_domain);
        sum += p;
        if (p > peak) {
            peak = p;
        }
    }
    atomic_fetch_add(&g_tx_sum, sum);
    size_t prev = atomic_load(&g_tx_peak);
    while (peak > prev &&
           !atomic_compare_exchange_weak(&g_tx_peak, &prev, peak)) {
    }
    velo_qsbr_offline((unsigned)sched->header.task_id);
    barrier(&g_tx_done, TXW);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

static void
test_nonyielding_transactions_keep_limbo_bounded(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                                    VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_shared);
    for (int k = 0; k < TXK; k++) {
        TEST_ASSERT_TRUE(velo_lang_shared_store(g_shared, k, 0));
    }
    atomic_store(&g_tx_ready, 0);
    atomic_store(&g_tx_done, 0);
    atomic_store(&g_tx_peak, 0);
    atomic_store(&g_tx_sum, 0);
    atomic_store(&g_error, 0);
    velo_thread_t threads[TXW];
    for (unsigned w = 0; w < TXW; w++) {
        velo_thread_spawn(&threads[w], tx_writer_main, (void *)(uintptr_t)w);
    }
    for (unsigned w = 0; w < TXW; w++) {
        velo_thread_join(&threads[w]);
    }
    uint64_t total = 0;
    for (int k = 0; k < TXK; k++) {
        uint64_t v = 0;
        TEST_ASSERT_TRUE(velo_lang_shared_find(g_shared, k, &v));
        total += v;
    }
    size_t peak = atomic_load(&g_tx_peak);
    uint64_t mean = atomic_load(&g_tx_sum) / ((uint64_t)TXW * TXB);
    printf("non-yielding transactions: limbo mean %llu, peak %zu over %u "
           "commits\n",
           (unsigned long long)mean, peak, (unsigned)(TXW * TXB));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)TXW * TXB * TXR, total);
    /* Without the writer's own reclaim the limbo sits at the backpressure
     * mark (VELO_QSBR_PENDING_HIGH); with it, a few batches on average. The
     * mean, not the peak: a peer descheduled while online stretches a peak
     * with load. */
    TEST_ASSERT_LESS_THAN_UINT64(VELO_QSBR_PENDING_HIGH / 4, mean);
}

enum { STR_KEYS = 64, STR_READERS = 4, STR_WRITERS = 2, STR_ROUNDS = 3000 };

static atomic_int g_str_ready;
static atomic_int g_str_done;

/* One scheduler thread of the str-key race: a writer removes and re-stores
 * its keys (each store minting a fresh copy, each remove releasing the old
 * one), a reader looks every key up through its own query string. A release
 * that ran before every reader had passed a quiescent state would free bytes
 * a reader's equality is comparing: under ASan, a use-after-free. */
static void *
str_race_main(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    bool writer = id < STR_WRITERS;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_str_ready, STR_READERS + STR_WRITERS);
        barrier(&g_str_done, STR_READERS + STR_WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_str_ready, STR_READERS + STR_WRITERS);
    char text[16];
    velo_cgstr q;
    for (int r = 0; r < STR_ROUNDS; r++) {
        for (int k = 0; k < STR_KEYS; k++) {
            (void)snprintf(text, sizeof text, "key-%d", k);
            int64_t w = str_word(&q, text);
            if (!writer) {
                uint64_t v = 0;
                if (velo_lang_shared_find(g_shared, w, &v) &&
                    v != (uint64_t)k) {
                    atomic_store(&g_error, 2);
                }
            } else if ((unsigned)k % STR_WRITERS == id) {
                if (velo_lang_shared_remove(g_shared, w) < 0 ||
                    !velo_lang_shared_store(g_shared, w, (uint64_t)k)) {
                    atomic_store(&g_error, 3);
                }
            }
        }
        (void)velo_qsbr_reclaim_quiescent(velo_scheduler_gc_domain(), qid,
                                          VELO_QSBR_RECLAIM_BATCH);
    }
    velo_qsbr_offline(qid);
    barrier(&g_str_done, STR_READERS + STR_WRITERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* A str key removed while readers compare against it stays valid for them
 * (R1e's grace period, over the collection's reference count), and every
 * read finds the value its key was stored with. */
static void
test_str_keys_removed_under_readers(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_STR,
                                    VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_shared);
    atomic_store(&g_str_ready, 0);
    atomic_store(&g_str_done, 0);
    atomic_store(&g_error, 0);
    enum { N = STR_READERS + STR_WRITERS };
    velo_thread_t threads[N];
    for (unsigned t = 0; t < N; t++) {
        velo_thread_spawn(&threads[t], str_race_main, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < N; t++) {
        velo_thread_join(&threads[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_INT64(STR_KEYS, velo_lang_shared_len(g_shared));
}

/* One scheduler thread of the str-value race: a writer replaces its keys'
 * values (each store copying a fresh value, releasing the old one after a
 * grace), a reader reads every value's bytes. */
static void *
strval_race_main(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    bool writer = id < STR_WRITERS;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_str_ready, STR_READERS + STR_WRITERS);
        barrier(&g_str_done, STR_READERS + STR_WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_str_ready, STR_READERS + STR_WRITERS);
    char text[32];
    velo_cgstr v;
    for (int r = 0; r < STR_ROUNDS; r++) {
        for (int k = 0; k < STR_KEYS; k++) {
            if (!writer) {
                uint64_t w = 0;
                if (velo_lang_shared_find(g_shared, k, &w)) {
                    const velo_cgstr *s = (const velo_cgstr *)(uintptr_t)w;
                    int got = -1;
                    int round = -1;
                    char buf[32];
                    size_t n = (size_t)s->velo__len < sizeof buf - 1
                                   ? (size_t)s->velo__len
                                   : sizeof buf - 1;
                    memcpy(buf, s->velo__bytes, n);
                    buf[n] = '\0';
                    if (sscanf(buf, "v%d-%d", &got, &round) != 2 || got != k) {
                        atomic_store(&g_error, 2);
                    }
                }
            } else if ((unsigned)k % STR_WRITERS == id) {
                (void)snprintf(text, sizeof text, "v%d-%d", k, r);
                if (!velo_lang_shared_store(g_shared, k,
                                            (uint64_t)str_word(&v, text)) ||
                    (r % 5 == 0 && velo_lang_shared_remove(g_shared, k) < 0)) {
                    atomic_store(&g_error, 3);
                }
            }
        }
        (void)velo_qsbr_reclaim_quiescent(velo_scheduler_gc_domain(), qid,
                                          VELO_QSBR_RECLAIM_BATCH);
    }
    velo_qsbr_offline(qid);
    barrier(&g_str_done, STR_READERS + STR_WRITERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

/* A str value replaced or removed while readers copy it out stays valid for
 * them, and every value is released by the pool's free (LSan). */
static void
test_str_values_replaced_under_readers(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                                    VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(g_shared);
    atomic_store(&g_str_ready, 0);
    atomic_store(&g_str_done, 0);
    atomic_store(&g_error, 0);
    enum { N = STR_READERS + STR_WRITERS };
    velo_thread_t threads[N];
    for (unsigned t = 0; t < N; t++) {
        velo_thread_spawn(&threads[t], strval_race_main, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < N; t++) {
        velo_thread_join(&threads[t]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
}

/* ---- the transaction block (§4) ---------------------------------------- */

static velo_lang_shared_t *g_outside;
static int64_t g_outside_key;

/* An outside single op: a bare thread with no transaction of its own. */
static void *
outside_store_main(void *arg)
{
    (void)arg;
    if (!velo_lang_shared_store(g_outside, g_outside_key, 70)) {
        atomic_store(&g_error, 1);
    }
    return NULL;
}

static void
outside_store(velo_lang_shared_t *s, int64_t k)
{
    g_outside = s;
    g_outside_key = k;
    velo_thread_t th;
    velo_thread_spawn(&th, outside_store_main, NULL);
    velo_thread_join(&th);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
}

/* The phantom, at the block's runtime: the body reads k ABSENT, an outside
 * insert of k commits, and the block's commit must fail validation so the
 * body re-runs, though k is not in its write set; the re-run sees k. */
static void
test_txn_absent_read_reruns(void)
{
    txn_sched_attach();
    atomic_store(&g_error, 0);
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_WORD,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);

    int runs = 0;
    bool committed = false;
    bool saw = false;
    do {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(d));
        runs++;
        saw = velo_lang_shared_contains(d, 7);
        if (runs == 1) {
            TEST_ASSERT_FALSE(saw);
            outside_store(d, 7);
        }
        TEST_ASSERT_TRUE(velo_lang_shared_store(d, 8, saw ? 1 : 0));
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
    } while (!committed);
    TEST_ASSERT_EQUAL_INT(2, runs);
    TEST_ASSERT_TRUE(saw);
    uint64_t v = 0;
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, 8, &v));
    TEST_ASSERT_EQUAL_UINT64(1, v);
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_shared_len(d));
}

/* `-=` inside a block (velo_lang_shared_remove_many) removes BLINDLY: an
 * outside write of a key it removes does not re-run the block, and the key
 * is gone after the commit. Word and str keys (a str key's owned copy). */
static void
test_txn_remove_many_is_blind(void)
{
    txn_sched_attach();
    atomic_store(&g_error, 0);
    velo_cgstr s7 = {.velo__bytes = "seven", .velo__len = 5};
    velo_cgstr s9 = {.velo__bytes = "nine", .velo__len = 4};
    for (int mode = 0; mode < 2; mode++) {
        bool str = mode == 1;
        velo_lang_shared_t *d = velo_lang_shared_new(
            &g_pool, false,
            str ? VELO_LANG_SHARED_KEYS_STR : VELO_LANG_SHARED_KEYS_WORD,
            VELO_LANG_SHARED_VALUES_WORD);
        TEST_ASSERT_NOT_NULL(d);
        int64_t k7 = str ? (int64_t)(uintptr_t)&s7 : 7;
        int64_t k9 = str ? (int64_t)(uintptr_t)&s9 : 9;
        TEST_ASSERT_TRUE(velo_lang_shared_store(d, k7, 1));
        int runs = 0;
        bool committed = false;
        do {
            TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(d));
            runs++;
            int64_t keys[2] = {k7, k9};
            TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_remove_many(d, keys, 2));
            TEST_ASSERT_FALSE(velo_lang_shared_contains(d, k7));
            if (runs == 1) {
                outside_store(d, k7);
            }
            TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
        } while (!committed && runs < 3);
        TEST_ASSERT_EQUAL_INT(1, runs);
        TEST_ASSERT_FALSE(velo_lang_shared_contains(d, k7));
        TEST_ASSERT_FALSE(velo_lang_shared_contains(d, k9));
        TEST_ASSERT_EQUAL_INT64(0, velo_lang_shared_len(d));
    }
}

/* Inside a block every op reads the snapshot and its own writes, buffers
 * its writes and publishes nothing before the commit; `+=` is a read plus a
 * write; an abort publishes nothing and leaves the collection writable. */
static void
test_txn_ops_and_abort(void)
{
    txn_sched_attach();
    velo_lang_shared_t *d =
        velo_lang_shared_new(&g_pool, false, VELO_LANG_SHARED_KEYS_STR,
                             VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(d);
    velo_cgstr a = {.velo__bytes = "a", .velo__len = 1};
    velo_cgstr b = {.velo__bytes = "b", .velo__len = 1};
    int64_t ka = (int64_t)(uintptr_t)&a;
    int64_t kb = (int64_t)(uintptr_t)&b;
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, ka, 10));

    bool committed = false;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(d));
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_update(d, ka, VELO_LANG_SHARED_OP_ADD, false, 5));
    uint64_t v = 0;
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, ka, &v));
    TEST_ASSERT_EQUAL_UINT64(15, v);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_KEY_NOT_FOUND,
        velo_lang_shared_update(d, kb, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_EQUAL_UINT64(3, velo_lang_shared_get_or(d, kb, 3));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, kb, 20));
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_remove(d, ka));
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, ka));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
    TEST_ASSERT_TRUE(committed);
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, ka));
    TEST_ASSERT_TRUE(velo_lang_shared_find(d, kb, &v));
    TEST_ASSERT_EQUAL_UINT64(20, v);

    /* An abort (`!`, `fail`, a fault) publishes nothing. */
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(d));
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, ka, 99));
    velo_lang_shared_txn_abort();
    TEST_ASSERT_FALSE(velo_lang_shared_contains(d, ka));
    velo_lang_shared_txn_abort(); /* none open: a no-op */
    TEST_ASSERT_TRUE(velo_lang_shared_store(d, ka, 1));
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_shared_len(d));
}

/* A shared List (a dense trie): append / get / set / pop / len, a negative
 * index counted back from the end, and List's own fault for each miss. */
static void
test_list_ops(void)
{
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(xs);
    uint64_t w = 0;
    TEST_ASSERT_EQUAL_INT64(0, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_get(xs, 0, &w));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_LIST_POP_EMPTY,
                          velo_lang_shared_list_pop(xs, &w));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_LIST_SETINDEX_RANGE,
                          velo_lang_shared_list_set(xs, -1, 1));
    for (uint64_t i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(xs, i * 10));
    }
    TEST_ASSERT_EQUAL_INT64(100, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 7, &w));
    TEST_ASSERT_EQUAL_UINT64(70, w);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, -1, &w));
    TEST_ASSERT_EQUAL_UINT64(990, w);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, -100, &w));
    TEST_ASSERT_EQUAL_UINT64(0, w);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_get(xs, 100, &w));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_get(xs, -101, &w));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_set(xs, -2, 5));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 98, &w));
    TEST_ASSERT_EQUAL_UINT64(5, w);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_LIST_SETINDEX_RANGE,
                          velo_lang_shared_list_set(xs, 100, 5));
    TEST_ASSERT_EQUAL_INT64(100, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_pop(xs, &w));
    TEST_ASSERT_EQUAL_UINT64(990, w);
    TEST_ASSERT_EQUAL_INT64(99, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, -1, &w));
    TEST_ASSERT_EQUAL_UINT64(5, w);
}

/* A shared List of str: each element is the List's own copy (the caller's
 * buffer dies at once), and a popped one is the caller's own reference: it
 * stays readable after the scheduler's reclaim, until it is released. */
static void
test_list_str_elements(void)
{
    txn_sched_attach(); /* a QSBR participant, as a language task's thread */
    unsigned qid = (unsigned)g_txn_sched->header.task_id;
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(xs);
    for (int i = 0; i < 20; i++) {
        char *buf = malloc(16);
        TEST_ASSERT_NOT_NULL(buf);
        (void)snprintf(buf, 16, "el-%d", i);
        velo_cgstr v = {buf, (int64_t)strlen(buf)};
        TEST_ASSERT_EQUAL_INT(
            0, velo_lang_shared_list_append(xs, (uint64_t)(uintptr_t)&v));
        memset(buf, 'x', 15);
        free(buf);
    }
    velo_cgstr vq;
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_set(xs, 3, (uint64_t)str_word(&vq, "three")));
    uint64_t w = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 3, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "three", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 5);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 12, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "el-12", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 5);
    for (int i = 19; i >= 10; i--) {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_pop(xs, &w));
        /* Every grace period this thread holds open ends here: only the
         * pop's own reference keeps the popped element alive. */
        velo_qsbr_quiescent(qid);
        (void)velo_qsbr_reclaim_quiescent(velo_scheduler_qsbr_domain(), qid,
                                          VELO_QSBR_RECLAIM_BATCH);
        char want[16];
        (void)snprintf(want, sizeof want, "el-%d", i);
        TEST_ASSERT_EQUAL_INT64((int64_t)strlen(want),
                                ((const velo_cgstr *)(uintptr_t)w)->velo__len);
        TEST_ASSERT_EQUAL_MEMORY(
            want, ((const velo_cgstr *)(uintptr_t)w)->velo__bytes,
            strlen(want));
        velo_lang_shared_list_release(xs, w);
    }
    TEST_ASSERT_EQUAL_INT64(10, velo_lang_shared_len(xs));
}

/* WRITERS scheduler threads append ROUNDS elements each to one shared List:
 * none is lost, every index holds one, and each writer's own elements keep
 * their order. */
static void *
appender_main(void *arg)
{
    unsigned writer = (unsigned)(uintptr_t)arg;
    velo_scheduler_t *sched = velo_scheduler_create();
    if (sched == NULL) {
        atomic_store(&g_error, 1);
        barrier(&g_ready, WRITERS);
        barrier(&g_done, WRITERS);
        return NULL;
    }
    velo_worker_attach(sched);
    unsigned qid = (unsigned)sched->header.task_id;
    barrier(&g_ready, WRITERS);
    for (uint64_t i = 0; i < ROUNDS; i++) {
        if (velo_lang_shared_list_append(g_shared,
                                         ((uint64_t)writer << 32) | i) != 0) {
            atomic_store(&g_error, 2);
        }
        velo_qsbr_domain_t *limbo = velo_scheduler_qsbr_domain();
        (void)velo_qsbr_reclaim_quiescent(limbo, qid, VELO_QSBR_RECLAIM_BATCH);
    }
    velo_qsbr_offline(qid);
    barrier(&g_done, WRITERS);
    velo_worker_detach(sched);
    velo_scheduler_destroy(sched);
    return NULL;
}

static void
test_list_concurrent_appends(void)
{
    velo_scheduler_reset_ids();
    g_shared = velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(g_shared);
    atomic_store(&g_ready, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_error, 0);
    velo_thread_t threads[WRITERS];
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_spawn(&threads[w], appender_main, (void *)(uintptr_t)w);
    }
    for (unsigned w = 0; w < WRITERS; w++) {
        velo_thread_join(&threads[w]);
    }
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_error));
    TEST_ASSERT_EQUAL_INT64((int64_t)WRITERS * ROUNDS,
                            velo_lang_shared_len(g_shared));
    uint64_t next[WRITERS] = {0};
    for (int64_t i = 0; i < (int64_t)WRITERS * ROUNDS; i++) {
        uint64_t w = 0;
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(g_shared, i, &w));
        unsigned writer = (unsigned)(w >> 32);
        TEST_ASSERT_TRUE(writer < WRITERS);
        TEST_ASSERT_EQUAL_UINT64(next[writer], w & UINT32_MAX);
        next[writer]++;
    }
    for (unsigned w = 0; w < WRITERS; w++) {
        TEST_ASSERT_EQUAL_UINT64(ROUNDS, next[w]);
    }
}

/* A shared List's block (DEC-68-31): keyed reads see the snapshot and the
 * block's own writes, a replace past the end and a negative index fault,
 * appends are deferred to the commit (and str ones copied), and an abort
 * publishes none of it. */
static void
test_list_txn(void)
{
    txn_sched_attach();
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(xs);
    velo_cgstr q;
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_append(xs, (uint64_t)str_word(&q, "zero")));
    bool committed = false;
    uint64_t w = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    char *buf = malloc(8);
    TEST_ASSERT_NOT_NULL(buf);
    memcpy(buf, "one", 4);
    velo_cgstr one = {buf, 3};
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_append(xs, (uint64_t)(uintptr_t)&one));
    memset(buf, 'x', 3); /* the block holds its own copy */
    free(buf);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_LIST_SETINDEX_RANGE,
                          velo_lang_shared_list_set(xs, 1, 0));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_TXN_NEGATIVE_INDEX,
                          velo_lang_shared_list_get(xs, -1, &w));
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_set(xs, 0, (uint64_t)str_word(&q, "nil")));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 0, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "nil", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 3);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
    TEST_ASSERT_TRUE(committed);
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "one", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 3);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 0, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "nil", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 3);

    /* An abort publishes nothing, appends included. */
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_append(xs, (uint64_t)str_word(&q, "two")));
    velo_lang_shared_txn_abort();
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_shared_len(xs));
}

/* `xs.extend(ys)`: the run lands at the next indices in one commit (str
 * elements as the List's own copies, the caller's buffers dying at once);
 * in a block it is deferred like its appends, and an abort drops it. */
static void
test_list_extend(void)
{
    txn_sched_attach();
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(xs);
    velo_cgstr q;
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_append(xs, (uint64_t)str_word(&q, "head")));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(xs, NULL, 0));
    char *bufs[3];
    velo_cgstr strs[3];
    uint64_t words[3];
    for (int i = 0; i < 3; i++) {
        bufs[i] = malloc(8);
        TEST_ASSERT_NOT_NULL(bufs[i]);
        (void)snprintf(bufs[i], 8, "ex-%d", i);
        strs[i] = (velo_cgstr){bufs[i], 4};
        words[i] = (uint64_t)(uintptr_t)&strs[i];
    }
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(xs, words, 3));
    for (int i = 0; i < 3; i++) {
        memset(bufs[i], 'x', 4);
        free(bufs[i]);
    }
    TEST_ASSERT_EQUAL_INT64(4, velo_lang_shared_len(xs));
    uint64_t w = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "ex-0", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 4);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, -1, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "ex-2", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 4);

    velo_cgstr a;
    velo_cgstr b;
    uint64_t two[2] = {(uint64_t)str_word(&a, "t-a"),
                       (uint64_t)str_word(&b, "t-b")};
    bool committed = false;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(xs, two, 2));
    /* Deferred: the block reads nothing it extended. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_get(xs, 4, &w));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
    TEST_ASSERT_TRUE(committed);
    TEST_ASSERT_EQUAL_INT64(6, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 5, &w));
    TEST_ASSERT_EQUAL_MEMORY(
        "t-b", ((const velo_cgstr *)(uintptr_t)w)->velo__bytes, 3);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(xs, two, 2));
    velo_lang_shared_txn_abort();
    TEST_ASSERT_EQUAL_INT64(6, velo_lang_shared_len(xs));

    velo_lang_shared_t *ns =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(ns);
    uint64_t nums[4] = {5, 6, 7, 8};
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(ns, nums, 4));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(ns, nums, 2));
    TEST_ASSERT_EQUAL_INT64(6, velo_lang_shared_len(ns));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(ns, 4, &w));
    TEST_ASSERT_EQUAL_UINT64(5, w);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(ns, 3, &w));
    TEST_ASSERT_EQUAL_UINT64(8, w);
}

/* `xs[i] op= v`: one atomic update in range (a negative index from the
 * end), List's own fault past either end and on a faulting operator (each
 * writing nothing); in a block a validated read and a buffered replace that
 * an abort drops. */
static void
test_list_update(void)
{
    txn_sched_attach();
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(xs);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_INDEX_RANGE,
        velo_lang_shared_list_update(xs, 0, VELO_LANG_SHARED_OP_ADD, false, 1));
    uint64_t start[3] = {10, 20, 30};
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_extend(xs, start, 3));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_update(
                                 xs, 0, VELO_LANG_SHARED_OP_ADD, false, 5));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_update(
                                 xs, -1, VELO_LANG_SHARED_OP_MUL, false, 2));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_INDEX_RANGE,
        velo_lang_shared_list_update(xs, 3, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_INDEX_RANGE,
                          velo_lang_shared_list_update(
                              xs, -4, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_DIV_ZERO,
                          velo_lang_shared_list_update(
                              xs, 1, VELO_LANG_SHARED_OP_FLOORDIV, false, 0));
    uint64_t w = 0;
    int64_t want[3] = {15, 20, 60};
    for (int64_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, i, &w));
        TEST_ASSERT_EQUAL_INT64(want[i], (int64_t)w);
    }
    TEST_ASSERT_EQUAL_INT64(3, velo_lang_shared_len(xs));

    bool committed = false;
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_update(
                                 xs, 1, VELO_LANG_SHARED_OP_SUB, false, 3));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_INT64(17, (int64_t)w); /* the block's own write */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FAULT_TXN_NEGATIVE_INDEX,
                          velo_lang_shared_list_update(
                              xs, -1, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FAULT_INDEX_RANGE,
        velo_lang_shared_list_update(xs, 3, VELO_LANG_SHARED_OP_ADD, false, 1));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_commit(&committed));
    TEST_ASSERT_TRUE(committed);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_INT64(17, (int64_t)w);
    TEST_ASSERT_EQUAL_INT64(3, velo_lang_shared_len(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_txn_begin(xs));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_update(
                                 xs, 1, VELO_LANG_SHARED_OP_ADD, false, 100));
    velo_lang_shared_txn_abort();
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(xs, 1, &w));
    TEST_ASSERT_EQUAL_INT64(17, (int64_t)w);

    velo_lang_shared_t *fs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(fs);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(fs, f64_word(1.5)));
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_update(fs, -1, VELO_LANG_SHARED_OP_DIV, true,
                                        f64_word(4.0)));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_get(fs, 0, &w));
    TEST_ASSERT_TRUE(word_f64(w) == 0.375);
}

/* `v in xs` on a shared List walks ONE snapshot in index order and STOPS at
 * the first match: the exact number of elements compared is the match's index
 * plus one, and the whole list when absent. A str element is compared in
 * place; a float by IEEE `==`. */
static void
test_list_has_stops_early(void)
{
    velo_lang_shared_t *xs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(xs);
    for (uint64_t i = 0; i < 1000; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(xs, i * 3));
    }
    size_t seen = 0;
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_list_has(
                                 xs, VELO_LANG_SHARED_NEEDLE_WORD, 0, &seen));
    TEST_ASSERT_EQUAL_UINT64(1, seen);
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_list_has(
                                 xs, VELO_LANG_SHARED_NEEDLE_WORD, 30, &seen));
    TEST_ASSERT_EQUAL_UINT64(11, seen); /* index 10 */
    TEST_ASSERT_EQUAL_INT(
        1, velo_lang_shared_list_has(xs, VELO_LANG_SHARED_NEEDLE_WORD, 2997,
                                     &seen));
    TEST_ASSERT_EQUAL_UINT64(1000, seen); /* the last element */
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_has(
                                 xs, VELO_LANG_SHARED_NEEDLE_WORD, 31, &seen));
    TEST_ASSERT_EQUAL_UINT64(1000, seen); /* absent: every element */
    TEST_ASSERT_EQUAL_INT(1, velo_lang_shared_list_has(
                                 xs, VELO_LANG_SHARED_NEEDLE_WORD, 6, NULL));

    velo_lang_shared_t *ss =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_STR);
    TEST_ASSERT_NOT_NULL(ss);
    velo_cgstr q;
    const char *names[] = {"a", "bb", "ccc", "dddd", "bb"};
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(
                                     ss, (uint64_t)str_word(&q, names[i])));
    }
    TEST_ASSERT_EQUAL_INT(
        1, velo_lang_shared_list_has(ss, VELO_LANG_SHARED_NEEDLE_STR,
                                     (uint64_t)str_word(&q, "bb"), &seen));
    TEST_ASSERT_EQUAL_UINT64(2, seen);
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_has(ss, VELO_LANG_SHARED_NEEDLE_STR,
                                     (uint64_t)str_word(&q, "b"), &seen));
    TEST_ASSERT_EQUAL_UINT64(5, seen);

    velo_lang_shared_t *fs =
        velo_lang_shared_list_new(&g_pool, VELO_LANG_SHARED_VALUES_WORD);
    TEST_ASSERT_NOT_NULL(fs);
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(fs, f64_word(0.0)));
    TEST_ASSERT_EQUAL_INT(0, velo_lang_shared_list_append(fs, f64_word(2.5)));
    TEST_ASSERT_EQUAL_INT(
        1, velo_lang_shared_list_has(fs, VELO_LANG_SHARED_NEEDLE_FLOAT,
                                     f64_word(-0.0), &seen)); /* IEEE == */
    TEST_ASSERT_EQUAL_UINT64(1, seen);
    TEST_ASSERT_EQUAL_INT(
        0, velo_lang_shared_list_has(fs, VELO_LANG_SHARED_NEEDLE_FLOAT,
                                     f64_word(NAN), &seen)); /* NaN */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_dict_single_ops);
    RUN_TEST(test_dict_sentinel_words);
    RUN_TEST(test_update_int);
    RUN_TEST(test_update_float);
    RUN_TEST(test_set_ops);
    RUN_TEST(test_pool_hold_releases);
    RUN_TEST(test_update_concurrent_exact_sum);
    RUN_TEST(test_nonyielding_reader_lets_the_writer_reclaim);
    RUN_TEST(test_nonyielding_transactions_keep_limbo_bounded);
    RUN_TEST(test_str_keys);
    RUN_TEST(test_str_keys_removed_under_readers);
    RUN_TEST(test_str_values);
    RUN_TEST(test_str_values_replaced_under_readers);
    RUN_TEST(test_txn_absent_read_reruns);
    RUN_TEST(test_txn_ops_and_abort);
    RUN_TEST(test_txn_remove_many_is_blind);
    RUN_TEST(test_list_ops);
    RUN_TEST(test_list_str_elements);
    RUN_TEST(test_list_concurrent_appends);
    RUN_TEST(test_list_txn);
    RUN_TEST(test_list_has_stops_early);
    RUN_TEST(test_list_extend);
    RUN_TEST(test_list_update);
    return UNITY_END();
}
