/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_arena.c
 * @brief Microbenchmark for the per-scheduler scratch bump arena (arena.h).
 *
 * Sweeps the allocation profiles the arena would back — the sizes of the
 * runtime's current malloc hot paths (message envelope, ptrie node, task
 * header, small lisp value) — and contrasts three strategies for a tight loop
 * of fixed-size records:
 *   (a) malloc + free per record           — the "before"
 *   (b) velo_arena_alloc (checked bump)     — the "after"
 *   (c) reserve once + velo_arena_alloc_checkless (no per-alloc check)
 * It reports ns/alloc per profile so the arena's win (and the checkless edge
 * the backlog highlights) is data-driven. Run by hand for real numbers; a tiny
 * invocation is registered with CTest as a smoke.
 *
 * Usage: bench_arena [records-per-round] [rounds]
 */

#include <stdio.h>
#include <stdlib.h>

#include "velo/arena.h"

#include "test_helpers.h" /* velo_get_monotonic_time — portable monotonic clock */

/* Representative profiles: the sizes of the runtime's malloc'd hot-path records
 * the arena could back. Sizes mirror the structs noted in docs/arena.md; exact
 * bytes vary by build, so these are representative, not sizeof-exact. */
typedef struct {
    const char *name;
    size_t size;
} profile_t;

static const profile_t PROFILES[] = {
    {"small         (16B)", 16},  {"lisp-value    (64B)", 64},
    {"task-header  (136B)", 136}, {"msg-envelope (152B)", 152},
    {"ptrie-node    (48B)", 48},
};
#define PROFILE_COUNT (sizeof(PROFILES) / sizeof(PROFILES[0]))

/* Touch the allocation so the compiler can't elide it. */
static void
touch(void *p, size_t size, unsigned char seed)
{
    volatile unsigned char *b = (volatile unsigned char *)p;
    b[0] = seed;
    b[size - 1] = seed;
}

static double
bench_malloc(size_t records, size_t rounds, size_t size)
{
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        for (size_t i = 0; i < records; i++) {
            void *p = malloc(size);
            if (p == NULL) {
                exit(1);
            }
            touch(p, size, (unsigned char)i);
            free(p);
        }
    }
    return (velo_get_monotonic_time() - t0) * 1e9 / (double)(records * rounds);
}

static double
bench_checked(velo_arena_t *a, size_t records, size_t rounds, size_t size)
{
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        velo_arena_reset(a);
        for (size_t i = 0; i < records; i++) {
            void *p = velo_arena_alloc(a, size);
            if (p == NULL) {
                exit(1);
            }
            touch(p, size, (unsigned char)i);
        }
    }
    return (velo_get_monotonic_time() - t0) * 1e9 / (double)(records * rounds);
}

static double
bench_checkless(velo_arena_t *a, size_t records, size_t rounds, size_t size)
{
    /* Round the record up to alignment so successive checkless bumps stay
     * aligned, and reserve the cumulative total once per round. */
    size_t step = (size + (VELO_ARENA_ALIGN - 1)) & ~(VELO_ARENA_ALIGN - 1);
    double t0 = velo_get_monotonic_time();
    for (size_t r = 0; r < rounds; r++) {
        velo_arena_reset(a);
        if (!velo_arena_reserve(a, records * step)) {
            exit(1);
        }
        for (size_t i = 0; i < records; i++) {
            void *p = velo_arena_alloc_checkless(a, step);
            touch(p, size, (unsigned char)i);
        }
    }
    return (velo_get_monotonic_time() - t0) * 1e9 / (double)(records * rounds);
}

int
main(int argc, char *argv[])
{
    size_t records = (argc > 1) ? (size_t)strtoul(argv[1], NULL, 10) : 100000;
    size_t rounds = (argc > 2) ? (size_t)strtoul(argv[2], NULL, 10) : 50;
    if (records == 0 || rounds == 0) {
        fprintf(stderr, "bench_arena: records and rounds must be > 0\n");
        return 1;
    }

    velo_arena_t a;
    velo_arena_init(&a, 1u << 20);

    printf("bench_arena: %zu records x %zu rounds, ns/alloc\n", records,
           rounds);
    printf("  %-20s %12s %12s %12s\n", "profile", "malloc+free", "arena_alloc",
           "checkless");
    for (size_t p = 0; p < PROFILE_COUNT; p++) {
        size_t sz = PROFILES[p].size;
        double m = bench_malloc(records, rounds, sz);
        double c = bench_checked(&a, records, rounds, sz);
        double k = bench_checkless(&a, records, rounds, sz);
        printf("  %-20s %12.2f %12.2f %12.2f\n", PROFILES[p].name, m, c, k);
    }

    velo_arena_fini(&a);
    return 0;
}
