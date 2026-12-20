/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_rss.c
 * @brief Where a ptrie workload's peak RSS goes.
 *
 * Builds one workload of @c N keys, the tries all kept alive, on a bare
 * thread that reclaims as a GC task would (every 256 writes and once per
 * finished trie), and prints the pool accounting build's snapshots
 * (ptrie_pool_stats.inc): before, after the build with its limbo, and after
 * the final reclaim. It prints the payload bytes it malloc'd itself (str
 * keys, struct keys) so the report can split them out of malloc's in-use
 * bytes. Needs a -DVELO_PTRIE_POOL_STATS build of velo_lib.
 *
 * Usage: bench_ptrie_rss int|str|point|json|small|many<K> N
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/collections/ptrie.h"
#include "velo/lang/int_ops.h" /* velo_lang_hash_bytes / _hash_i64 */
#include "velo/lib/ptrie_pool.h"
#include "velo/qsbr.h"

#ifndef VELO_PTRIE_POOL_STATS
#error "bench_ptrie_rss needs -DVELO_PTRIE_POOL_STATS"
#endif

#define SEED UINT64_C(0x2545f4914f6cdd1d)

static size_t g_payload_req, g_payload_chunk, g_tries;

static size_t
chunk_of(size_t req)
{
    size_t c = (req + 8 + 15) & ~(size_t)15;
    return c < 32 ? 32 : c;
}

static void *
payload(size_t n)
{
    g_payload_req += n;
    g_payload_chunk += chunk_of(n);
    void *p = malloc(n);
    if (p == NULL) {
        fprintf(stderr, "rss: out of memory\n");
        exit(1);
    }
    return p;
}

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t
int_path(int64_t i)
{
    return (uint64_t)i ^ ((uint64_t)1 << 63);
}

static uint64_t
str_path(const char *s)
{
    return (uint64_t)velo_lang_hash_bytes(s, strlen(s));
}

static void
put(velo_ptrie_t *trie, uint64_t key, uintptr_t value)
{
    static size_t writes;
    if (velo_ptrie_insert(trie, key, value) != 0) {
        fprintf(stderr, "rss: insert failed\n");
        exit(1);
    }
    if (++writes % 256 == 0) {
        velo_qsbr_quiescent(0);
        (void)velo_ptrie_reclaim(trie);
    }
}

static velo_ptrie_t *
plain(void)
{
    g_tries++;
    velo_ptrie_t *t = velo_ptrie_create();
    if (t == NULL) {
        exit(1);
    }
    return t;
}

static void
done(velo_ptrie_t *t)
{
    velo_qsbr_quiescent(0);
    while (velo_ptrie_reclaim(t) > 0) {
    }
}

static uint64_t
kstr_hash(void *ctx, uint64_t key)
{
    const char *s = (const char *)(uintptr_t)key;
    uint64_t h = (uint64_t)velo_lang_hash_bytes(s, strlen(s));
    return (uint64_t)velo_lang_hash_i64(
        (int64_t)(h ^ (uint64_t)(uintptr_t)ctx));
}

static bool
kstr_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return strcmp((const char *)(uintptr_t)a, (const char *)(uintptr_t)b) == 0;
}

typedef struct {
    int64_t x, y;
} kpoint_t;

static uint64_t
kpoint_hash(void *ctx, uint64_t key)
{
    const kpoint_t *p = (const kpoint_t *)(uintptr_t)key;
    uint64_t h = 17;
    h = h * 31 + (uint64_t)velo_lang_hash_i64(p->x);
    h = h * 31 + (uint64_t)velo_lang_hash_i64(p->y);
    return (uint64_t)velo_lang_hash_i64(
        (int64_t)(h ^ (uint64_t)(uintptr_t)ctx));
}

static bool
kpoint_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    const kpoint_t *p = (const kpoint_t *)(uintptr_t)a;
    const kpoint_t *q = (const kpoint_t *)(uintptr_t)b;
    return p->x == q->x && p->y == q->y;
}

static velo_ptrie_t *g_keep;

static void
load_int(size_t n)
{
    velo_ptrie_t *t = plain();
    for (size_t i = 0; i < n; i++) {
        put(t, splitmix64(i + 1), (uintptr_t)i);
    }
    g_keep = t;
}

static void
load_str(size_t n)
{
    velo_ptrie_key_ops_t ops = {.hash = kstr_hash, .eq = kstr_eq};
    g_tries++;
    velo_ptrie_t *t = velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL,
                                              (void *)(uintptr_t)SEED);
    if (t == NULL) {
        exit(1);
    }
    char buf[32];
    for (size_t i = 0; i < n; i++) {
        int len = snprintf(buf, sizeof buf, "key%zu", i);
        char *s = payload((size_t)len + 1);
        memcpy(s, buf, (size_t)len + 1);
        put(t, (uint64_t)(uintptr_t)s, (uintptr_t)i);
    }
    g_keep = t;
}

static void
load_point(size_t n)
{
    velo_ptrie_key_ops_t ops = {.hash = kpoint_hash, .eq = kpoint_eq};
    g_tries++;
    velo_ptrie_t *t = velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL,
                                              (void *)(uintptr_t)SEED);
    if (t == NULL) {
        exit(1);
    }
    size_t side = 1;
    while (side * side < n) {
        side++;
    }
    for (size_t i = 0; i < n; i++) {
        kpoint_t *p = payload(sizeof *p);
        p->x = (int64_t)(i % side);
        p->y = (int64_t)(i / side);
        put(t, (uint64_t)(uintptr_t)p, (uintptr_t)i);
    }
    g_keep = t;
}

/* The census's JSON DOM, every container kept: n/16 records of
 * {id, name, email, active, score, tags: [1..6], address: {street, city,
 * zip, geo: {lat, lon}}}, each object a trie on hashed member names, each
 * array a trie on its indices, the top a list of records. */
static void
load_json(size_t n)
{
    static const char *const rec_keys[] = {"id",    "name", "email",  "active",
                                           "score", "tags", "address"};
    static const char *const addr_keys[] = {"street", "city", "zip", "geo"};
    static const char *const geo_keys[] = {"lat", "lon"};
    size_t records = n / 16 ? n / 16 : 1;
    velo_ptrie_t *top = plain();
    for (size_t r = 0; r < records; r++) {
        velo_ptrie_t *rec = plain();
        velo_ptrie_t *tags = plain();
        velo_ptrie_t *addr = plain();
        velo_ptrie_t *geo = plain();
        for (size_t k = 0; k < sizeof geo_keys / sizeof *geo_keys; k++) {
            put(geo, str_path(geo_keys[k]), 1);
        }
        for (size_t k = 0; k < sizeof addr_keys / sizeof *addr_keys; k++) {
            put(addr, str_path(addr_keys[k]), k == 3 ? (uintptr_t)geo : 1);
        }
        size_t ntags = 1 + splitmix64(r) % 6;
        for (size_t k = 0; k < ntags; k++) {
            put(tags, int_path((int64_t)k), 1);
        }
        for (size_t k = 0; k < sizeof rec_keys / sizeof *rec_keys; k++) {
            uintptr_t v = k == 5   ? (uintptr_t)tags
                          : k == 6 ? (uintptr_t)addr
                                   : 1;
            put(rec, str_path(rec_keys[k]), v);
        }
        done(geo);
        done(addr);
        done(tags);
        done(rec);
        put(top, int_path((int64_t)r), (uintptr_t)rec);
    }
    g_keep = top;
}

/* Small sets of 1..64 random ints, about n elements in all, kept on a list. */
static void
load_small(size_t n)
{
    velo_ptrie_t *top = plain();
    size_t total = 0;
    for (uint64_t i = 1; total < n; i++) {
        size_t len = 1 + (size_t)(splitmix64(i) % 64);
        if (len > n - total) {
            len = n - total;
        }
        g_tries++;
        velo_ptrie_t *t = velo_ptrie_create_with(0, NULL, NULL);
        for (size_t k = 0; k < len; k++) {
            put(t, splitmix64((i << 8) ^ k), 0);
        }
        done(t);
        put(top, int_path((int64_t)i), (uintptr_t)t);
        total += len;
    }
    g_keep = top;
}

/* n/k tries of @p k random int keys each, kept on a list: the per-trie cost. */
static void
load_many(size_t n, size_t k)
{
    velo_ptrie_t *top = plain();
    for (size_t r = 0; r * k < n; r++) {
        velo_ptrie_t *t = plain();
        for (size_t j = 0; j < k; j++) {
            put(t, splitmix64(r * k + j + 1), 1);
        }
        done(t);
        put(top, int_path((int64_t)r), (uintptr_t)t);
    }
    g_keep = top;
}

int
main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr,
                "usage: bench_ptrie_rss int|str|point|json|small|many<K> N\n");
        return 2;
    }
    size_t n = strtoull(argv[2], NULL, 10);
    velo_ptrie_pool_stats_mark("start");
    velo_ptrie_pool_stats_reset_peak();
    if (strcmp(argv[1], "int") == 0) {
        load_int(n);
    } else if (strcmp(argv[1], "str") == 0) {
        load_str(n);
    } else if (strcmp(argv[1], "point") == 0) {
        load_point(n);
    } else if (strcmp(argv[1], "json") == 0) {
        load_json(n);
    } else if (strcmp(argv[1], "small") == 0) {
        load_small(n);
    } else if (strncmp(argv[1], "many", 4) == 0) {
        size_t k = strtoull(argv[1] + 4, NULL, 10);
        if (k == 0) {
            fprintf(stderr, "rss: many<K> needs K >= 1\n");
            return 2;
        }
        load_many(n, k);
    } else {
        fprintf(stderr, "rss: unknown workload %s\n", argv[1]);
        return 2;
    }
    velo_ptrie_pool_stats_mark("built");
    done(g_keep);
    velo_ptrie_pool_stats_mark("reclaimed");
    printf("workload=%s n=%zu tries=%zu payload_req=%zu payload_chunk=%zu\n",
           argv[1], n, g_tries, g_payload_req, g_payload_chunk);
    return 0;
}
