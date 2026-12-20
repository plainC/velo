/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_qsbr.c
 * @brief Unit tests for quiescent-state-based reclamation.
 *
 * Single-threaded tests pin down the epoch mechanics: a retired object is freed
 * only after every online participant has gone quiescent, no participants means
 * immediate reclamation, and destroy drains the limbo. The concurrent test runs
 * a single-writer / many-reader mini-RCU and is the primary use-after-free
 * check under ThreadSanitizer.
 */

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/core/thread.h"
#include "velo/qsbr.h"

#include "unity.h"

static atomic_int g_frees;

static void
counting_free(void *ptr)
{
    atomic_fetch_add(&g_frees, 1);
    free(ptr);
}

void
setUp(void)
{
    /* The registry is process-global; clear the participant slots this suite
     * uses so tests do not leak online state into one another. */
    for (unsigned id = 0; id < 16; id++)
        velo_qsbr_offline(id);
    atomic_store(&g_frees, 0);
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* epoch mechanics                                                            */
/* ========================================================================== */

void
test_no_participants_reclaims(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_NOT_NULL(d);

    TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_pending(d));

    /* With nobody online, nobody can hold a pointer -> freed next reclaim. */
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));

    velo_qsbr_domain_destroy(d);
}

void
test_online_participant_blocks_until_quiescent(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    velo_qsbr_online(0);

    TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));

    /* Participant has not reported quiescent since the retire -> not freed. */
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_pending(d));

    /* After it passes a quiescent state, the next reclaim releases it. */
    velo_qsbr_quiescent(0);
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_frees));

    velo_qsbr_offline(0);
    velo_qsbr_domain_destroy(d);
}

void
test_retire_null_is_noop(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, NULL, counting_free));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));
    velo_qsbr_domain_destroy(d);
}

void
test_null_and_out_of_range_are_safe(void)
{
    /* NULL domain: documented to be harmless. */
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim(NULL));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(NULL));
    velo_qsbr_domain_destroy(NULL);

    /* Out-of-range ids are ignored, not crashes, and never become online (so
     * they cannot stall a real domain's reclamation). */
    velo_qsbr_online(64);
    velo_qsbr_quiescent(64);
    velo_qsbr_offline(64);

    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_frees));
    velo_qsbr_domain_destroy(d);
}

void
test_destroy_drains_pending(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    velo_qsbr_online(0); /* would otherwise block reclamation */

    for (int i = 0; i < 5; i++)
        velo_qsbr_retire(d, malloc(8), counting_free);
    TEST_ASSERT_EQUAL_UINT(5, velo_qsbr_pending(d));

    velo_qsbr_domain_destroy(d); /* frees the limbo unconditionally */
    TEST_ASSERT_EQUAL_INT(5, atomic_load(&g_frees));
    velo_qsbr_offline(0);
}

/* A domain destroyed while another participant may still read what it
 * retired frees only what is past its grace period; the rest is orphaned
 * until every online participant has passed it, then freed by the next
 * orphan reclaim or deferred destroy. With nobody else online it all goes. */
#define NO_SELF 0xFFFFu /* leave no participant out of the grace check */

void
test_deferred_destroy_orphans_what_a_reader_may_hold(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    velo_qsbr_online(3); /* a reader on another scheduler */
    for (int i = 0; i < 4; i++)
        velo_qsbr_retire(d, malloc(8), counting_free);
    velo_qsbr_domain_destroy_deferred(d, NO_SELF);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(4, velo_qsbr_orphans_pending());

    /* Still inside its grace period: nothing more is freed. */
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_orphans_reclaim(NO_SELF));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_frees));

    /* A second orphaned domain, retired after the reader's report: the
     * first one's records go, the second's wait for the next report. */
    velo_qsbr_quiescent(3);
    velo_qsbr_domain_t *d2 = velo_qsbr_domain_create();
    velo_qsbr_retire(d2, malloc(8), counting_free);
    velo_qsbr_domain_destroy_deferred(d2, NO_SELF);
    TEST_ASSERT_EQUAL_INT(4, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_orphans_pending());

    /* The caller's own slot is left out when it names itself. */
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_orphans_reclaim(3));
    TEST_ASSERT_EQUAL_INT(5, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_orphans_pending());

    velo_qsbr_offline(3);
    velo_qsbr_domain_t *d3 = velo_qsbr_domain_create();
    velo_qsbr_retire(d3, malloc(8), counting_free);
    velo_qsbr_domain_destroy_deferred(d3, NO_SELF);
    TEST_ASSERT_EQUAL_INT(6, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_orphans_pending());
    velo_qsbr_domain_destroy_deferred(NULL, NO_SELF);
}

/* Trim gives an empty domain's record array back, and only an empty one. */
void
test_trim_frees_only_an_empty_record_array(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(d));
    velo_qsbr_online(0);
    for (int i = 0; i < 20; i++)
        TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));
    size_t cap = velo_qsbr_capacity(d);
    TEST_ASSERT_TRUE(cap >= 20);

    velo_qsbr_trim(d); /* 20 pending: a no-op */
    TEST_ASSERT_EQUAL_size_t(cap, velo_qsbr_capacity(d));
    TEST_ASSERT_EQUAL_UINT(20, velo_qsbr_pending(d));

    velo_qsbr_offline(0);
    while (velo_qsbr_pending(d) > 0)
        (void)velo_qsbr_reclaim(d);
    TEST_ASSERT_EQUAL_INT(20, atomic_load(&g_frees));
    velo_qsbr_trim(d);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(d));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));

    /* A trimmed domain takes retires again. */
    TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));
    TEST_ASSERT_TRUE(velo_qsbr_capacity(d) > 0);
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(21, atomic_load(&g_frees));

    velo_qsbr_trim(NULL);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(NULL));
    velo_qsbr_domain_destroy(d);
}

static velo_qsbr_domain_t *g_trim_domain;

/* A free function that trims the domain it is reclaimed from. */
static void
trimming_free(void *ptr)
{
    velo_qsbr_trim(g_trim_domain);
    counting_free(ptr);
}

/* The contract: a trim from inside a free function is a no-op, even at the
 * last record, where the domain already reads empty (head is advanced before
 * each free runs); the reclaim owns the array until it settles. */
void
test_trim_inside_a_free_function_is_a_no_op(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_NOT_NULL(d);
    g_trim_domain = d;
    for (int i = 0; i < 3; i++)
        TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), trimming_free));
    TEST_ASSERT_EQUAL_UINT(3, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_INT(3, atomic_load(&g_frees));
    TEST_ASSERT_TRUE(velo_qsbr_capacity(d) > 0);
    velo_qsbr_trim(d);
    TEST_ASSERT_EQUAL_size_t(0, velo_qsbr_capacity(d));
    g_trim_domain = NULL;
    velo_qsbr_domain_destroy(d);
}

void
test_pending_shrinks_as_participants_quiesce(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    velo_qsbr_online(0);
    velo_qsbr_online(1);

    for (int i = 0; i < 10; i++)
        velo_qsbr_retire(d, malloc(8), counting_free);

    /* Only one of two participants quiescent: still blocked. */
    velo_qsbr_quiescent(0);
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(10, velo_qsbr_pending(d));

    /* Both quiescent: the whole batch clears. */
    velo_qsbr_quiescent(0);
    velo_qsbr_quiescent(1);
    velo_qsbr_reclaim(d);
    TEST_ASSERT_EQUAL_INT(10, atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));

    velo_qsbr_offline(0);
    velo_qsbr_offline(1);
    velo_qsbr_domain_destroy(d);
}

/* ========================================================================== */
/* bounded reclaim (gitea #1019)                                              */
/* ========================================================================== */

/* One call frees at most a batch; the remainder stays pending in order. */
void
test_reclaim_frees_at_most_one_batch(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    size_t total = 3 * (size_t)VELO_QSBR_RECLAIM_BATCH + 5;
    for (size_t i = 0; i < total; i++)
        TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, malloc(8), counting_free));

    TEST_ASSERT_EQUAL_UINT(VELO_QSBR_RECLAIM_BATCH, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(total - VELO_QSBR_RECLAIM_BATCH,
                           velo_qsbr_pending(d));
    TEST_ASSERT_EQUAL_UINT(VELO_QSBR_RECLAIM_BATCH, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(VELO_QSBR_RECLAIM_BATCH, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(5, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));
    TEST_ASSERT_EQUAL_INT((int)total, atomic_load(&g_frees));
    velo_qsbr_domain_destroy(d);
}

/* Retires interleaved with partial reclaims cross the compaction point (the
 * freed prefix past half) and the growth path; every object is freed exactly
 * once, oldest first. */
static size_t g_order_next;
static atomic_int g_order_error;

static void
ordered_free(void *ptr)
{
    size_t *seq = ptr;
    if (*seq != g_order_next)
        atomic_store(&g_order_error, 1);
    g_order_next++;
    free(seq);
}

void
test_reclaim_keeps_retire_order_across_compaction(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    g_order_next = 0;
    atomic_store(&g_order_error, 0);
    size_t seq = 0;
    for (int round = 0; round < 40; round++) {
        size_t n = (size_t)VELO_QSBR_RECLAIM_BATCH / 2 + (size_t)round * 97;
        TEST_ASSERT_TRUE(velo_qsbr_reserve(d, n));
        for (size_t i = 0; i < n; i++) {
            size_t *p = malloc(sizeof(*p));
            *p = seq++;
            TEST_ASSERT_EQUAL_INT(0, velo_qsbr_retire(d, p, ordered_free));
        }
        (void)velo_qsbr_reclaim(d);
    }
    while (velo_qsbr_reclaim(d) > 0) {
    }
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));
    TEST_ASSERT_EQUAL_UINT(seq, g_order_next);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_order_error));
    velo_qsbr_domain_destroy(d);
}

/* The quiescing variant reports the caller quiescent itself: a record its
 * own stale slot holds back under the plain reclaim clears under it. */
void
test_reclaim_quiescent_reports_the_caller(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    velo_qsbr_online(0);
    for (int i = 0; i < 3; i++)
        velo_qsbr_retire(d, malloc(8), counting_free);

    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim(d));
    TEST_ASSERT_EQUAL_UINT(3, velo_qsbr_reclaim_quiescent(d, 0, 100));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));

    /* Another participant that has not quiesced still holds it back. */
    velo_qsbr_online(1);
    velo_qsbr_retire(d, malloc(8), counting_free);
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim_quiescent(d, 0, 100));
    velo_qsbr_quiescent(1);
    TEST_ASSERT_EQUAL_UINT(1, velo_qsbr_reclaim_quiescent(d, 0, 100));

    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim_quiescent(NULL, 0, 100));
    velo_qsbr_offline(0);
    velo_qsbr_offline(1);
    velo_qsbr_domain_destroy(d);
}

/* A free function that retires into the domain being reclaimed (a task
 * header's free drops references that retire other headers). Each parent's
 * free retires one child, stamped at the first batch's epoch: only a second
 * quiescent report, BETWEEN batches, clears the children inside one call. */
typedef struct {
    velo_qsbr_domain_t *domain;
    int is_parent;
} reentrant_obj_t;

static void
reentrant_free(void *ptr)
{
    reentrant_obj_t *o = ptr;
    if (o->is_parent) {
        reentrant_obj_t *child = malloc(sizeof(*child));
        child->domain = o->domain;
        child->is_parent = 0;
        velo_qsbr_retire(o->domain, child, reentrant_free);
        /* A nested reclaim from a free function frees nothing. */
        if (velo_qsbr_reclaim(o->domain) != 0)
            atomic_store(&g_order_error, 1);
    }
    atomic_fetch_add(&g_frees, 1);
    free(o);
}

void
test_reclaim_quiescent_quiesces_between_batches(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    atomic_store(&g_order_error, 0);
    velo_qsbr_online(0);
    size_t parents = VELO_QSBR_RECLAIM_BATCH;
    for (size_t i = 0; i < parents; i++) {
        reentrant_obj_t *o = malloc(sizeof(*o));
        o->domain = d;
        o->is_parent = 1;
        velo_qsbr_retire(d, o, reentrant_free);
    }

    TEST_ASSERT_EQUAL_UINT(2 * parents,
                           velo_qsbr_reclaim_quiescent(d, 0, 4 * parents));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));
    TEST_ASSERT_EQUAL_INT((int)(2 * parents), atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_order_error));

    velo_qsbr_offline(0);
    velo_qsbr_domain_destroy(d);
}

/* The bound is honoured, and the high-water query tracks the pending count. */
void
test_reclaim_quiescent_bound_and_high_water(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    TEST_ASSERT_FALSE(velo_qsbr_over_high_water(NULL));
    TEST_ASSERT_TRUE(velo_qsbr_reserve(d, VELO_QSBR_PENDING_HIGH));
    for (size_t i = 0; i < VELO_QSBR_PENDING_HIGH - 1; i++)
        velo_qsbr_retire(d, malloc(8), counting_free);
    TEST_ASSERT_FALSE(velo_qsbr_over_high_water(d));
    velo_qsbr_retire(d, malloc(8), counting_free);
    TEST_ASSERT_TRUE(velo_qsbr_over_high_water(d));

    TEST_ASSERT_EQUAL_UINT(5000, velo_qsbr_reclaim_quiescent(d, 0, 5000));
    TEST_ASSERT_FALSE(velo_qsbr_over_high_water(d));
    TEST_ASSERT_EQUAL_UINT(VELO_QSBR_PENDING_HIGH - 5000, velo_qsbr_pending(d));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_reclaim_quiescent(d, 0, 0));
    velo_qsbr_domain_destroy(d);
    TEST_ASSERT_EQUAL_INT((int)VELO_QSBR_PENDING_HIGH, atomic_load(&g_frees));
}

/* ========================================================================== */
/* concurrent single-writer / many-reader (mini-RCU)                          */
/* ========================================================================== */

#define CC_READERS 3
#define CC_ITERS 100000
#define CC_SENTINEL 0x5eed1234

typedef struct {
    int sentinel;
} cc_obj_t;

static _Atomic(cc_obj_t *) g_published;
static atomic_int g_stop;
static atomic_int g_cc_error;

static void *
cc_reader(void *arg)
{
    unsigned id = (unsigned)(uintptr_t)arg;
    velo_qsbr_online(id);
    while (!atomic_load_explicit(&g_stop, memory_order_acquire)) {
        cc_obj_t *p = atomic_load_explicit(&g_published, memory_order_acquire);
        /* Reading a freed object would corrupt the sentinel (or trip TSan). */
        if (p && p->sentinel != CC_SENTINEL)
            atomic_store(&g_cc_error, 1);
        /* Holds nothing now: report quiescent. */
        velo_qsbr_quiescent(id);
    }
    velo_qsbr_offline(id);
    return NULL;
}

void
test_concurrent_single_writer_mini_rcu(void)
{
    velo_qsbr_domain_t *d = velo_qsbr_domain_create();
    atomic_store(&g_stop, 0);
    atomic_store(&g_cc_error, 0);

    velo_qsbr_online(0); /* writer is a participant too */
    cc_obj_t *first = malloc(sizeof(*first));
    first->sentinel = CC_SENTINEL;
    atomic_store_explicit(&g_published, first, memory_order_release);

    velo_thread_t readers[CC_READERS];
    for (unsigned i = 0; i < CC_READERS; i++)
        velo_thread_spawn(&readers[i], cc_reader, (void *)(uintptr_t)(i + 1));

    size_t retired = 0;
    for (int i = 0; i < CC_ITERS; i++) {
        cc_obj_t *n = malloc(sizeof(*n));
        n->sentinel = CC_SENTINEL;
        cc_obj_t *old =
            atomic_exchange_explicit(&g_published, n, memory_order_acq_rel);
        if (velo_qsbr_retire(d, old, counting_free) == 0)
            retired++;
        velo_qsbr_quiescent(0); /* writer holds nothing after publishing */
        if ((i & 0x3f) == 0)
            velo_qsbr_reclaim(d);
    }

    atomic_store_explicit(&g_stop, 1, memory_order_release);
    for (unsigned i = 0; i < CC_READERS; i++)
        velo_thread_join(&readers[i]);
    velo_qsbr_offline(0);

    /* All readers offline: drain whatever is left. */
    while (velo_qsbr_pending(d) > 0)
        velo_qsbr_reclaim(d);

    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_cc_error));
    TEST_ASSERT_EQUAL_UINT(retired, (size_t)atomic_load(&g_frees));
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_pending(d));

    /* The last published object was never retired. */
    free(atomic_load(&g_published));
    velo_qsbr_domain_destroy(d);
}

/* ========================================================================== */
/* the orphan list under two threads                                          */
/* ========================================================================== */

#define OR_THREADS 2
#define OR_ROUNDS 64
#define OR_RECORDS 4
#define OR_TOTAL (OR_THREADS * OR_ROUNDS * OR_RECORDS)

static atomic_int g_or_freed[OR_TOTAL];
static atomic_int g_or_done;
static atomic_int g_or_go;

static void
or_free(void *ptr)
{
    atomic_fetch_add((atomic_int *)ptr, 1);
}

/* Each round: a domain of records goes to the orphan list, then this thread
 * reclaims what the reader's reports have released so far. */
static void *
or_worker(void *arg)
{
    unsigned t = (unsigned)(uintptr_t)arg;
    while (!atomic_load(&g_or_go)) {
    }
    for (unsigned r = 0; r < OR_ROUNDS; r++) {
        velo_qsbr_domain_t *d = velo_qsbr_domain_create();
        if (d == NULL) {
            return NULL;
        }
        for (unsigned k = 0; k < OR_RECORDS; k++) {
            unsigned slot = (t * OR_ROUNDS + r) * OR_RECORDS + k;
            (void)velo_qsbr_retire(d, &g_or_freed[slot], or_free);
        }
        velo_qsbr_domain_destroy_deferred(d, NO_SELF);
        (void)velo_qsbr_orphans_reclaim(NO_SELF);
    }
    atomic_fetch_add(&g_or_done, 1);
    return NULL;
}

/* Two threads orphan domains and reclaim at once while a reader participant
 * reports quiescent: the orphan list's count returns to 0 and every record is
 * freed exactly once. */
void
test_orphan_list_two_threads_free_each_record_once(void)
{
    for (unsigned i = 0; i < OR_TOTAL; i++) {
        atomic_store(&g_or_freed[i], 0);
    }
    atomic_store(&g_or_done, 0);
    atomic_store(&g_or_go, 0);
    velo_qsbr_online(5); /* the reader: holds nothing between reports */
    velo_thread_t th[OR_THREADS];
    for (unsigned t = 0; t < OR_THREADS; t++) {
        velo_thread_spawn(&th[t], or_worker, (void *)(uintptr_t)t);
    }
    atomic_store(&g_or_go, 1);
    while (atomic_load(&g_or_done) < OR_THREADS) {
        velo_qsbr_quiescent(5);
    }
    for (unsigned t = 0; t < OR_THREADS; t++) {
        velo_thread_join(&th[t]);
    }
    velo_qsbr_quiescent(5);
    velo_qsbr_offline(5);
    (void)velo_qsbr_orphans_reclaim(NO_SELF);
    TEST_ASSERT_EQUAL_UINT(0, velo_qsbr_orphans_pending());
    for (unsigned i = 0; i < OR_TOTAL; i++) {
        TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_or_freed[i]));
    }
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_no_participants_reclaims);
    RUN_TEST(test_online_participant_blocks_until_quiescent);
    RUN_TEST(test_retire_null_is_noop);
    RUN_TEST(test_null_and_out_of_range_are_safe);
    RUN_TEST(test_destroy_drains_pending);
    RUN_TEST(test_deferred_destroy_orphans_what_a_reader_may_hold);
    RUN_TEST(test_pending_shrinks_as_participants_quiesce);
    RUN_TEST(test_trim_frees_only_an_empty_record_array);
    RUN_TEST(test_trim_inside_a_free_function_is_a_no_op);

    RUN_TEST(test_reclaim_frees_at_most_one_batch);
    RUN_TEST(test_reclaim_keeps_retire_order_across_compaction);
    RUN_TEST(test_reclaim_quiescent_reports_the_caller);
    RUN_TEST(test_reclaim_quiescent_quiesces_between_batches);
    RUN_TEST(test_reclaim_quiescent_bound_and_high_water);

    RUN_TEST(test_concurrent_single_writer_mini_rcu);
    RUN_TEST(test_orphan_list_two_threads_free_each_record_once);

    return UNITY_END();
}
