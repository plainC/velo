/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_shapes.h
 * @brief The seam between bench_ptrie_shapes.c (the ptrie shape, the key
 *        sets and the runner) and bench_ptrie_shapes_proto.c (the four
 *        single-threaded prototype shapes): key order, the counting
 *        allocator, the answer fold and the shape record.
 */

#ifndef VELO_BENCH_PTRIE_SHAPES_H
#define VELO_BENCH_PTRIE_SHAPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/int_ops.h" /* velo_lang_hash_i64 */

#include "bench_ptrie_keys.h"

/** Int key sets: the key word is the integer (unsigned order); otherwise a
 *  pointer to a NUL-terminated str (strcmp order, which is unsigned bytes). */
extern bool g_shp_int;

/** The key set's longest key, in bytes (a radix walk's key buffer). */
extern size_t g_shp_max_key_len;

/** Prints @p what and exits 2 (out of memory, a usage error). */
_Noreturn void shp_die(const char *what);

/** The per-structure counting allocator: every prototype byte goes through
 *  one, so bytes/key is the structure's own requested bytes on every OS.
 *  @p acct is the structure's counter. */
void *shp_alloc(size_t *acct, size_t n);
void *shp_zalloc(size_t *acct, size_t n);
void shp_free(size_t *acct, void *p, size_t n);

static inline int
shp_cmp(uint64_t a, uint64_t b)
{
    if (g_shp_int) {
        return (a > b) - (a < b);
    }
    return strcmp((const char *)(uintptr_t)a, (const char *)(uintptr_t)b);
}

static inline uint64_t
shp_hash(uint64_t key)
{
    if (g_shp_int) {
        return (uint64_t)velo_lang_hash_i64(
            (int64_t)(key ^ BENCH_PTRIE_DICT_SEED));
    }
    return bench_ptrie_dict_hash((void *)(uintptr_t)BENCH_PTRIE_DICT_SEED, key);
}

static inline bool
shp_has_prefix(uint64_t key, const char *p, size_t plen)
{
    return strncmp((const char *)(uintptr_t)key, p, plen) == 0;
}

/* The key's bytes in path order: a str's own, an int's 8 big-endian. */
static inline const uint8_t *
shp_key_bytes(uint64_t key, uint8_t buf[8], size_t *len)
{
    if (g_shp_int) {
        for (int i = 0; i < 8; i++) {
            buf[i] = (uint8_t)(key >> (56 - 8 * i));
        }
        *len = 8;
        return buf;
    }
    const char *s = (const char *)(uintptr_t)key;
    *len = strlen(s);
    return (const uint8_t *)s;
}

/* An order-sensitive fold of the values a query yields, with an optional
 * exact key check (@c expect: the oracle's key words in order). */
typedef struct shp_fold {
    uint64_t h;
    size_t n;
    const uint64_t *expect;
    size_t expect_n;
    size_t bad;
    /* radix range: the exclusive upper bound's bytes, or NULL */
    const uint8_t *hi;
    size_t hi_len;
} shp_fold_t;

static inline void
shp_fold_value(shp_fold_t *f, uintptr_t v)
{
    f->h = (f->h ^ (uint64_t)v) * 0x100000001b3ull;
    f->n++;
}

static inline void
shp_fold_word(shp_fold_t *f, uint64_t key, uintptr_t v)
{
    if (f->expect && (f->n >= f->expect_n || f->expect[f->n] != key)) {
        f->bad++;
    }
    shp_fold_value(f, v);
}

static inline void
shp_fold_bytes(shp_fold_t *f, const uint8_t *k, size_t len, uintptr_t v)
{
    if (f->expect) {
        uint8_t eb[8];
        size_t elen = 0;
        const uint8_t *e = f->n < f->expect_n
                               ? shp_key_bytes(f->expect[f->n], eb, &elen)
                               : NULL;
        if (!e || elen != len || memcmp(e, k, len) != 0) {
            f->bad++;
        }
    }
    shp_fold_value(f, v);
}

/* A (key, value) pair, sorted by key. */
typedef struct shp_pair {
    uint64_t key;
    uintptr_t val;
} shp_pair_t;

/** qsort's order of shp_pair_t by key. */
int shp_pair_cmp(const void *a, const void *b);

/** A shape: its row name, its -s flag and its operations on key words. */
typedef struct shp_shape {
    const char *name;
    const char *flag;
    void *(*create)(void);
    void (*destroy)(void *);
    void (*insert)(void *, uint64_t, uintptr_t);
    void (*settle)(void *); /* after a build (the ptrie's drain), or NULL */
    bool (*find)(void *, uint64_t, uintptr_t *);
    size_t (*count)(void *);
    void (*iter)(void *, shp_fold_t *);
    void (*prefix)(void *, const char *, size_t, shp_fold_t *);
    void (*range)(void *, uint64_t, uint64_t, shp_fold_t *);
    size_t (*bytes)(void *);
} shp_shape_t;

extern const shp_shape_t shp_radix_shape;
extern const shp_shape_t shp_sorted_shape;
extern const shp_shape_t shp_btree_shape;
extern const shp_shape_t shp_hash_shape;

/** hash+sort: (re)builds the sorted index of @p table, a shp_hash_shape
 *  instance, as its first ordered query would. */
void shp_hash_build_index(void *table);

#endif /* VELO_BENCH_PTRIE_SHAPES_H */
