/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_collections.c
 * @brief Size-scaling microbenchmarks for the C collections (gitea #415):
 *        the string-keyed hashmap, the lock-free SPSC ring (single-thread and
 *        cross-thread), the per-task mailbox ring and a region's 512 B chunks.
 *
 * Every row reports ns per operation, and every row VERIFIES ITS OWN RESULT
 * (a checksum or an exact count) and exits non-zero on a wrong answer, so a
 * broken collection cannot report a fast number. The ctest case
 * `bench_collections_runs` gates that EXIT STATUS only -- never a timing
 * (CLAUDE.md's bench rule; numbers from a contended run mean nothing).
 *
 * The hashmap has no delete or iterate entry point in its public API, so those
 * two rows do not exist; "iterate" walks the (public) bucket chains of the
 * stable table directly. It is built with no scheduler, so its resize is the
 * synchronous whole-table migration: the insert row therefore INCLUDES every
 * grow from the initial 8 buckets up to the size under test.
 *
 * Usage: bench_collections [max hashmap size (default 1000000)]
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/hashmap.h"
#include "velo/config.h"
#include "velo/core/thread.h"
#include "velo/mailbox.h"
#include "velo/region.h"
#include "velo/types.h"

#include "test_helpers.h" /* velo_get_monotonic_time */
#include "utils/spsc_queue.h"

/** Aborts the whole run: a benchmark that computed a wrong answer. */
static void
die(const char *what, size_t got, size_t want)
{
    fprintf(stderr,
            "bench_collections: WRONG RESULT in %s: got %zu, want %zu\n", what,
            got, want);
    exit(1);
}

static void
expect(const char *what, size_t got, size_t want)
{
    if (got != want) {
        die(what, got, want);
    }
}

/** Repetitions so that a row does roughly @p target operations in total. */
static size_t
reps_for(size_t n, size_t target)
{
    size_t r = target / n;
    return r < 1 ? 1 : r;
}

/* -------------------------------------------------------------------------- */
/*                                  HASHMAP                                   */
/* -------------------------------------------------------------------------- */

static char **
make_keys(const char *prefix, size_t n)
{
    char **keys = (char **)malloc(n * sizeof(*keys));
    if (keys == NULL) {
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        keys[i] = malloc(24);
        if (keys[i] == NULL) {
            exit(1);
        }
        snprintf(keys[i], 24, "%s%zu", prefix, i);
    }
    return keys;
}

static void
free_keys(char **keys, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        free(keys[i]);
    }
    free((void *)keys);
}

static velo_hashmap_t *
build_map(char **keys, size_t *vals, size_t n)
{
    velo_hashmap_t *m = velo_hashmap_create(NULL);
    if (m == NULL) {
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        if (!velo_hashmap_insert(m, keys[i], &vals[i])) {
            fprintf(stderr,
                    "bench_collections: hashmap insert refused at %zu\n", i),
                exit(1);
        }
    }
    return m;
}

static void
bench_hashmap(size_t n)
{
    char **keys = make_keys("k", n);
    char **absent = make_keys("m", n);
    size_t *vals = malloc(n * sizeof(*vals));
    if (vals == NULL) {
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        vals[i] = i;
    }

    /* insert, growth included */
    size_t reps = reps_for(n, 1000000);
    double ins = 0.0;
    for (size_t r = 0; r < reps; r++) {
        double t0 = velo_get_monotonic_time();
        velo_hashmap_t *m = build_map(keys, vals, n);
        ins += velo_get_monotonic_time() - t0;
        expect("hashmap count", velo_hashmap_count(m), n);
        velo_hashmap_destroy(m);
    }

    velo_hashmap_t *m = build_map(keys, vals, n);

    /* lookup hit */
    reps = reps_for(n, 2000000);
    size_t hit_sum = 0;
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < reps; r++) {
        for (size_t i = 0; i < n; i++) {
            size_t *p = velo_hashmap_find(m, keys[i]);
            hit_sum += (p == &vals[i]) ? 1u : 0u;
        }
    }
    double hit = velo_get_monotonic_time() - t0;
    expect("hashmap hit", hit_sum, n * reps);

    /* lookup miss */
    size_t miss_sum = 0;
    t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < reps; r++) {
        for (size_t i = 0; i < n; i++) {
            miss_sum += velo_hashmap_find(m, absent[i]) == NULL ? 1u : 0u;
        }
    }
    double miss = velo_get_monotonic_time() - t0;
    expect("hashmap miss", miss_sum, n * reps);

    /* iterate: walk the bucket chains; count and value-sum are exact */
    size_t seen = 0;
    size_t vsum = 0;
    size_t ireps = reps_for(n, 2000000);
    t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < ireps; r++) {
        for (size_t b = 0; b < m->stable.size; b++) {
            for (const velo_hashmap_node_t *nd = m->stable.buckets[b];
                 nd != NULL; nd = nd->next) {
                seen++;
                vsum += *(const size_t *)nd->value;
            }
        }
    }
    double iter = velo_get_monotonic_time() - t0;
    expect("hashmap iterate count", seen, n * ireps);
    expect("hashmap iterate sum", vsum, (n * (n - 1) / 2) * ireps);

    printf("hashmap  n=%-8zu insert %7.1f   hit %7.1f   miss %7.1f   "
           "iterate %7.1f   ns/op\n",
           n, ins * 1e9 / (double)(n * reps_for(n, 1000000)),
           hit * 1e9 / (double)(n * reps), miss * 1e9 / (double)(n * reps),
           iter * 1e9 / (double)(n * ireps));

    velo_hashmap_destroy(m);
    free(vals);
    free_keys(keys, n);
    free_keys(absent, n);
}

/* -------------------------------------------------------------------------- */
/*                                SPSC RING                                   */
/* -------------------------------------------------------------------------- */

#define SPSC_CAP 1024u

static void
bench_spsc_single(void)
{
    velo_spsc_queue_t *q = velo_spsc_init(SPSC_CAP);
    if (q == NULL) {
        exit(1);
    }
    /* Fill to the brim, drain to empty: both the full and empty arms are
     * exercised on every round, and FIFO order is part of the checksum. */
    size_t rounds = 20000;
    size_t full = SPSC_CAP - 1;
    size_t next = 1;
    size_t want = 1;
    size_t order_bad = 0;
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        for (size_t i = 0; i < full; i++) {
            if (!velo_spsc_push(q, (void *)(uintptr_t)next)) {
                die("spsc push refused", i, full);
            }
            next++;
        }
        for (size_t i = 0; i < full; i++) {
            void *p = velo_spsc_pop(q);
            order_bad += ((uintptr_t)p != want) ? 1u : 0u;
            want++;
        }
    }
    double dt = velo_get_monotonic_time() - t0;
    expect("spsc single-thread order", order_bad, 0);
    expect("spsc single-thread drained", (size_t)velo_spsc_is_empty(q), 1);
    printf("spsc     single-thread        push+pop %7.1f ns/pair\n",
           dt * 1e9 / (double)(rounds * full));
    velo_spsc_free(q);
}

typedef struct {
    velo_spsc_queue_t *q;
    size_t count;
} spsc_producer_t;

static void *
spsc_producer(void *arg)
{
    spsc_producer_t *p = arg;
    for (size_t i = 1; i <= p->count; i++) {
        while (!velo_spsc_push(p->q, (void *)(uintptr_t)i)) {
            velo_thread_yield();
        }
    }
    return NULL;
}

static void
bench_spsc_cross(void)
{
    spsc_producer_t pr = {velo_spsc_init(SPSC_CAP), 5000000};
    if (pr.q == NULL) {
        exit(1);
    }
    velo_thread_t th;
    size_t want = 1;
    size_t order_bad = 0;
    double t0 = velo_get_monotonic_time();
    if (velo_thread_spawn(&th, spsc_producer, &pr) != 0) {
        fprintf(stderr, "bench_collections: thread spawn failed\n");
        exit(1);
    }
    while (want <= pr.count) {
        void *p = velo_spsc_pop(pr.q);
        if (p == NULL) {
            continue;
        }
        order_bad += ((uintptr_t)p != want) ? 1u : 0u;
        want++;
    }
    double dt = velo_get_monotonic_time() - t0;
    velo_thread_join(&th);
    expect("spsc cross-thread order", order_bad, 0);
    expect("spsc cross-thread count", want - 1, pr.count);
    printf("spsc     cross-thread (2 OS)  push+pop %7.1f ns/item\n",
           dt * 1e9 / (double)pr.count);
    velo_spsc_free(pr.q);
}

/* -------------------------------------------------------------------------- */
/*                              MAILBOX RING                                  */
/* -------------------------------------------------------------------------- */

/** The producer side of a per-task mailbox is the scheduler's inbound
 *  dispatch (no public push), which writes the ring exactly like this. */
static void
bench_mailbox(void)
{
    velo_task_mailbox_t mb;
    if (!velo_task_mailbox_init(&mb)) {
        exit(1);
    }
    static velo_message_envelope_t *envs[64];
    static velo_message_envelope_t slots[64]; /* addresses only */
    for (size_t i = 0; i < 64; i++) {
        envs[i] = &slots[i];
    }

    size_t rounds = 100000;
    size_t batch = 32;
    size_t sum = 0;
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        for (size_t i = 0; i < batch; i++) {
            if (velo_task_mailbox_is_full(&mb)) {
                die("mailbox full", i, batch);
            }
            mb.storage[mb.tail & mb.mask] = envs[i];
            mb.tail++;
        }
        while (!velo_task_mailbox_is_empty(&mb)) {
            sum += (size_t)(velo_task_mailbox_peek(&mb) - &slots[0]);
            velo_task_mailbox_pop_discard(&mb);
        }
    }
    double dt = velo_get_monotonic_time() - t0;
    expect("mailbox checksum", sum, rounds * (batch * (batch - 1) / 2));
    printf("mailbox  ring (capacity %-5zu) push+pop %7.1f ns/pair\n",
           mb.mask + 1, dt * 1e9 / (double)(rounds * batch));
    velo_task_mailbox_destroy(&mb);
}

/* One region per round, as a boundary crossing makes one, at the default
 * VELO_CONFIG_REGION_CHUNK_SIZE, holding @p chunks chunks' worth of 64-byte
 * values. The cost under test is a chunk's malloc and free, so the row reads
 * ns per region. */
static void
bench_region(size_t chunks)
{
    size_t per_chunk = VELO_CONFIG_REGION_CHUNK_SIZE / 64;
    size_t rounds = 1000000 / chunks;
    size_t sum = 0;
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        velo_region_t *region = velo_region_create(0);
        for (size_t i = 0; i < chunks * per_chunk; i++) {
            size_t *value = velo_region_alloc(region, 64);
            if (value == NULL) {
                die("region alloc", i, chunks * per_chunk);
            }
            *value = i;
            sum += *value;
        }
        velo_region_destroy(region);
    }
    double dt = velo_get_monotonic_time() - t0;
    size_t n = chunks * per_chunk;
    expect("region checksum", sum, rounds * (n * (n - 1) / 2));
    printf("region   %2zu chunk(s) of %d B   create+fill+destroy %7.1f "
           "ns/region\n",
           chunks, VELO_CONFIG_REGION_CHUNK_SIZE, dt * 1e9 / (double)rounds);
}

int
main(int argc, char **argv)
{
    size_t max_n = argc > 1 ? (size_t)strtoull(argv[1], NULL, 10) : 1000000;
    for (size_t n = 1000; n <= max_n; n *= 10) {
        bench_hashmap(n);
    }
    bench_spsc_single();
    bench_spsc_cross();
    bench_mailbox();
    bench_region(1);
    bench_region(8);
    printf("bench_collections: all results verified\n");
    return 0;
}
