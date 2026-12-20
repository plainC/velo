/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_bulk.c
 * @brief The ptrie bulk operations against single ops, every build way.
 *
 * A bulk op is one commit (docs/ptrie/README.md, "Bulk operations"); it
 * chooses its build itself. This bench forces each way the op could take
 * (the attempt build, the merge walk, the whole rebuild) beside the op's own
 * choice and a loop of single ops, on one bare thread (the trie's own
 * domain), each arm paying its own reclaim:
 *
 *   bench_bulk into <M> <N> <reps>   N new random keys into a plain trie of
 *                                    M keys, reps times: ns per key
 *   bench_bulk keyed <M> <N> <reps>  the same on a keyed (str key) trie
 *   bench_bulk sets <M> <overlap%>   union, intersection and difference of
 *                                    two M-key sets: ms per op
 *   bench_bulk                       a small run of every mode
 *
 * Rows name the way: single (a loop of single ops), auto (the op's own
 * choice), attempt, merge_walk, rebuild.
 *
 * Every row checks its own result (the key count every way must reach) and
 * the run exits 1 on a wrong one; ctest's bench_bulk_runs gates that EXIT
 * STATUS only, never a timing.
 *
 * ptrie.c is UNITY-INCLUDED so a row can force a build way (pt_bulk_run).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/timer.h" /* velo_clock_now_ns */

/* The unity include is deliberate: the forced build ways are ptrie.c's
 * statics. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

static int g_failed;

static uint64_t
sm(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static void
drain(velo_ptrie_t *t)
{
    while (velo_ptrie_pending(t) > 0) {
        (void)velo_ptrie_reclaim(t);
    }
}

static void
expect(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "bench_bulk: FAILED %s\n", what);
        g_failed = 1;
    }
}

/* ---- keyed (str) tries ---- */

static uint64_t
k_hash(void *ctx, uint64_t k)
{
    (void)ctx;
    uint64_t h = 1469598103934665603ull;
    for (const char *s = (const char *)(uintptr_t)k; *s; s++) {
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    }
    return sm(h);
}

static bool
k_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b ||
           strcmp((const char *)(uintptr_t)a, (const char *)(uintptr_t)b) == 0;
}

static const velo_ptrie_key_ops_t k_ops = {k_hash, k_eq, NULL, NULL};

static bool g_keyed;
static uint64_t g_seq;
/* Every str key made, freed at exit (the trie does not own them). */
static char **g_strs;
static size_t g_nstrs;
static size_t g_capstrs;

static uint64_t
next_key(void)
{
    uint64_t r = sm(++g_seq);
    if (!g_keyed) {
        return r;
    }
    if (g_nstrs == g_capstrs) {
        g_capstrs = g_capstrs ? 2 * g_capstrs : 1024;
        char **strs =
            (char **)realloc((void *)g_strs, g_capstrs * sizeof(*strs));
        if (!strs) {
            exit(1);
        }
        g_strs = strs;
    }
    char *s = malloc(24);
    if (!s) {
        exit(1);
    }
    snprintf(s, 24, "k%llu", (unsigned long long)r);
    g_strs[g_nstrs++] = s;
    return (uint64_t)(uintptr_t)s;
}

static velo_ptrie_t *
mk(void)
{
    return g_keyed
               ? velo_ptrie_create_keyed(sizeof(uintptr_t), &k_ops, NULL, NULL)
               : velo_ptrie_create();
}

static velo_ptrie_t *
filled(size_t m)
{
    velo_ptrie_t *t = mk();
    if (!t) {
        exit(1);
    }
    for (size_t i = 0; i < m; i++) {
        expect(velo_ptrie_insert(t, next_key(), (uintptr_t)i | 1u) == 0,
               "fill");
        if ((i & 255) == 0) {
            drain(t);
        }
    }
    drain(t);
    return t;
}

/* ---- into: N new keys into M ---- */

enum { HOW_SINGLE = -2, HOW_AUTO = -1 };

static const char *
how_name(int how)
{
    switch (how) {
    case HOW_SINGLE:
        return "single";
    case HOW_AUTO:
        return "auto";
    case PT_BULK_ATTEMPT:
        return "attempt";
    case PT_BULK_MERGE:
        return "merge_walk";
    default:
        return "rebuild";
    }
}

static void
into(size_t m, size_t n, unsigned reps)
{
    uint64_t *keys = malloc(n * sizeof(*keys));
    uintptr_t *vals = malloc(n * sizeof(*vals));
    if (!keys || !vals) {
        exit(1);
    }
    int last = g_keyed ? HOW_AUTO : PT_BULK_REBUILD;
    for (int how = HOW_SINGLE; how <= last; how++) {
        if (how == PT_BULK_REBUILD && n * 50 < m) {
            continue; /* a whole rebuild per op: comparable sizes only */
        }
        uint64_t save = g_seq;
        velo_ptrie_t *t = filled(m);
        uint64_t total = 0;
        for (unsigned r = 0; r < reps; r++) {
            for (size_t i = 0; i < n; i++) {
                keys[i] = next_key();
                vals[i] = (uintptr_t)i | 1u;
            }
            uint64_t t0 = velo_clock_now_ns();
            int rc = 0;
            if (how == HOW_SINGLE) {
                for (size_t i = 0; i < n && rc == 0; i++) {
                    rc = velo_ptrie_insert(t, keys[i], vals[i]);
                    if ((i & 255) == 255) {
                        drain(t);
                    }
                }
            } else if (how == HOW_AUTO) {
                rc = velo_ptrie_insert_many(t, keys, vals, n);
            } else {
                rc = pt_bulk_run(t, NULL, PT_BULK_UNION, (pt_bulk_way_t)how,
                                 keys, vals, n);
            }
            drain(t); /* every arm pays its reclaim */
            total += velo_clock_now_ns() - t0;
            expect(rc == 0, "into: the op");
        }
        expect(velo_ptrie_count(t) == m + n * reps, "into: the key count");
        printf("into M=%zu N=%zu %-12s %8.1f ns/key\n", m, n, how_name(how),
               (double)total / (double)(n * reps));
        velo_ptrie_destroy(t);
        g_seq = save;
    }
    free(keys);
    free(vals);
}

/* ---- sets: union, intersection, difference of two M-key sets ---- */

static velo_ptrie_t *
set_of(size_t m, uint64_t base)
{
    velo_ptrie_t *t = velo_ptrie_create_with(0, NULL, NULL);
    if (!t) {
        exit(1);
    }
    for (size_t i = 0; i < m; i++) {
        expect(velo_ptrie_insert(t, sm(base + i), 1) == 0, "set fill");
        if ((i & 255) == 0) {
            drain(t);
        }
    }
    drain(t);
    return t;
}

static int
set_op(velo_ptrie_t *a, const velo_ptrie_t *b, pt_bulk_op_t op, int how,
       size_t m, uint64_t bbase)
{
    if (how == HOW_AUTO) {
        return op == PT_BULK_UNION       ? velo_ptrie_update_from(a, b)
               : op == PT_BULK_INTERSECT ? velo_ptrie_intersect_from(a, b)
                                         : velo_ptrie_difference_from(a, b);
    }
    if (how != HOW_SINGLE) {
        return pt_bulk_run(a, b, op, (pt_bulk_way_t)how, NULL, NULL, 0);
    }
    int rc = 0;
    for (size_t i = 0; i < m && rc >= 0; i++) {
        uint64_t k = sm((op == PT_BULK_INTERSECT ? 1 : bbase) + i);
        if (op == PT_BULK_UNION) {
            rc = velo_ptrie_insert(a, k, 1);
        } else if (op == PT_BULK_DIFFERENCE || !velo_ptrie_contains(b, k)) {
            rc = velo_ptrie_remove(a, k);
        }
        if ((i & 255) == 0) {
            drain(a);
        }
    }
    return rc < 0 ? rc : 0;
}

static void
sets(size_t m, unsigned overlap)
{
    size_t shared = m * overlap / 100;
    uint64_t bbase = 1 + m - shared;
    static const char *const names[] = {"union", "intersect", "difference"};
    static const pt_bulk_op_t ops[] = {PT_BULK_UNION, PT_BULK_INTERSECT,
                                       PT_BULK_DIFFERENCE};
    const size_t want[] = {2 * m - shared, shared, m - shared};
    for (unsigned o = 0; o < 3; o++) {
        for (int how = HOW_SINGLE; how <= PT_BULK_REBUILD; how++) {
            if (how == PT_BULK_MERGE && ops[o] != PT_BULK_UNION) {
                continue;
            }
            velo_ptrie_t *a = set_of(m, 1);
            velo_ptrie_t *b = set_of(m, bbase);
            uint64_t t0 = velo_clock_now_ns();
            int rc = set_op(a, b, ops[o], how, m, bbase);
            drain(a);
            uint64_t dt = velo_clock_now_ns() - t0;
            expect(rc == 0, "sets: the op");
            expect(velo_ptrie_count(a) == want[o], "sets: the key count");
            printf("sets M=%zu overlap=%u%% %-10s %-12s %8.2f ms\n", m, overlap,
                   names[o], how_name(how), (double)dt / 1e6);
            velo_ptrie_destroy(a);
            velo_ptrie_destroy(b);
        }
    }
}

int
main(int argc, char **argv)
{
    if (argc == 1) {
        into(10000, 1000, 2);
        into(10000, 20000, 1);
        sets(20000, 50);
        g_keyed = true;
        into(10000, 500, 2);
    } else if (strcmp(argv[1], "sets") == 0 && argc >= 4) {
        sets(strtoull(argv[2], NULL, 10), (unsigned)strtoul(argv[3], NULL, 10));
    } else if ((strcmp(argv[1], "into") == 0 ||
                strcmp(argv[1], "keyed") == 0) &&
               argc >= 5) {
        g_keyed = argv[1][0] == 'k';
        into(strtoull(argv[2], NULL, 10), strtoull(argv[3], NULL, 10),
             (unsigned)strtoul(argv[4], NULL, 10));
    } else {
        fprintf(stderr, "usage: bench_bulk [into|keyed <M> <N> <reps> | "
                        "sets <M> <overlap%%>]\n");
        return 2;
    }
    for (size_t i = 0; i < g_nstrs; i++) {
        free(g_strs[i]);
    }
    free((void *)g_strs);
    return g_failed;
}
