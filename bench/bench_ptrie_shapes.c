/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_shapes.c
 * @brief Ordered and unordered str/int key shapes compared on realistic key
 *        sets: the data behind the trie epic (gitea #1464, #1182;
 *        docs/ptrie/shapes-bench.md).
 *
 * Shapes:
 *   ptrie-hashed  today's keyed ptrie on the shared Dict path (str keys
 *                 hashed onto the 64-bit path, bench_ptrie_keys.h); ordered
 *                 queries are a full walk, a filter and a sort, the only way
 *                 today's API answers them. Int key sets use ptrie-plain
 *                 instead (the key IS the path, so walks come in key order).
 *   (the four prototypes below live in bench_ptrie_shapes_proto.c)
 *   radix         an UNHASHED byte-wise path-compressed trie (the #1099
 *                 shape): adaptive child arrays (sorted byte list up to 48,
 *                 then a direct 256 array), the key bytes are the path.
 *                 A bench-local single-threaded prototype.
 *   sorted-array  binary search over (key, value) arrays.
 *   btree         a B+-tree, fanout 32, leaves chained for scans.
 *   hash+sort     open addressing (linear probing, load <= 2/3, stored
 *                 hash) plus a sorted index of slot numbers built on demand
 *                 for ordered queries and dropped by a write.
 *
 * Every prototype is single-threaded plain C; the ptrie pays its publish,
 * QSBR retire and reclaim (a reclaim pass every 256 writes, as bench_ptrie's
 * "with GC" row), and `ptrie insert_many` is its one-commit bulk build.
 *
 * SELF-CHECKING: the sorted array of the present keys is the oracle. Each
 * shape's count, every hit's value, every miss, the full ordered iteration
 * (an order-sensitive fold of the values, and once the exact key sequence)
 * and every prefix and range query (count and fold) are compared to it; a
 * mismatch prints MISMATCH and the run exits 1. `--teeth` plants a wrong
 * value in every shape and exits 0 only when the hit and the iteration checks
 * of every shape catch it.
 *
 * MEMORY is the structure's own bytes (keys' text excluded): the prototypes
 * count every allocation through a per-structure counter, the ptrie sums its
 * nodes and collision buckets through the node-access seam (ptrie.c is
 * UNITY-INCLUDED for that walk). Requested bytes, before allocator rounding,
 * so the figure is the same on every OS.
 *
 * Usage: bench_ptrie_shapes [-n SIZES] [-k KEYSETS] [-s SHAPES] [-q QUERIES]
 *        [--min-ms MS] [--budget-ms MS] [--seed N] [--sa-max N]
 *        [--tsv PATH] [--box NAME] [--gate] [--teeth]
 *   SIZES    comma list (default 1000,100000,1000000)
 *   KEYSETS  words,urls,symbols,ipv4,u64 (default all)
 *   SHAPES   ptrie,radix,sorted,btree,hash (default all)
 *   --gate   the ctest size: 1000,4000 keys, 40 queries, short clocks.
 *   --tsv    one row per box x shape x keyset x size x op.
 */

#include "bench_ptrie_shapes.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/qsbr.h"
#include "velo/timer.h" /* velo_clock_now_ns */

/* The unity include is deliberate: the node walk and the node-access seam
 * (the ptrie's byte count) are ptrie.c's statics. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

#if PT_KB
#error "bench_ptrie_shapes counts nodes of the default layout, not K-buckets"
#endif

/* -------------------------------------------------------------------------- */
/*                                  COMMON */
/* -------------------------------------------------------------------------- */

static bool g_fail;       /* a mismatch outside --teeth: the exit status */
static bool g_shape_fail; /* a mismatch in the shape being run */
static bool g_teeth;

static uint64_t
shp_mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint64_t g_rng;

static uint64_t
shp_rand(void)
{
    g_rng += 0x9e3779b97f4a7c15ull;
    return shp_mix(g_rng);
}

static size_t
shp_below(size_t k)
{
    return k ? (size_t)(shp_rand() % (uint64_t)k) : 0;
}

/* -------------------------------------------------------------------------- */
/*                          SHAPE: THE PTRIE (TODAY'S) */
/* -------------------------------------------------------------------------- */

typedef struct shp_pt {
    velo_ptrie_t *trie;
    size_t writes;
    /* ordered queries' scratch (transient, not the structure's bytes) */
    shp_pair_t *scratch;
    size_t scratch_n, scratch_cap;
} shp_pt_t;

static void *
shp_pt_create(void)
{
    shp_pt_t *p = calloc(1, sizeof *p);
    if (!p) {
        shp_die("out of memory");
    }
    p->trie = g_shp_int ? velo_ptrie_create()
                        : velo_ptrie_create_keyed(
                              sizeof(uintptr_t), &bench_ptrie_dict_ops, NULL,
                              (void *)(uintptr_t)BENCH_PTRIE_DICT_SEED);
    if (!p->trie) {
        shp_die("ptrie create failed");
    }
    return p;
}

static void
shp_pt_drain(velo_ptrie_t *trie)
{
    velo_qsbr_quiescent(0);
    while (velo_ptrie_reclaim(trie) > 0) {
        velo_qsbr_quiescent(0);
    }
}

static void
shp_pt_destroy(void *s)
{
    shp_pt_t *p = s;
    shp_pt_drain(p->trie);
    velo_ptrie_destroy(p->trie);
    free(p->scratch);
    free(p);
}

static void
shp_pt_insert(void *s, uint64_t key, uintptr_t val)
{
    shp_pt_t *p = s;
    if (velo_ptrie_insert(p->trie, key, val) < 0) {
        shp_die("ptrie insert failed");
    }
    /* A reclaim pass every 256 writes, as a GC task would each slice. */
    if ((++p->writes & 255u) == 0) {
        velo_qsbr_quiescent(0);
        velo_ptrie_reclaim(p->trie);
    }
}

static void
shp_pt_settle(void *s)
{
    shp_pt_drain(((shp_pt_t *)s)->trie);
}

static bool
shp_pt_find(void *s, uint64_t key, uintptr_t *out)
{
    return velo_ptrie_lookup(((shp_pt_t *)s)->trie, key, out);
}

static size_t
shp_pt_count(void *s)
{
    return velo_ptrie_count(((shp_pt_t *)s)->trie);
}

enum { SHP_ALL, SHP_PREFIX, SHP_RANGE };

typedef struct shp_pt_q {
    shp_pt_t *p;
    int mode;
    const char *pfx;
    size_t plen;
    uint64_t lo, hi;
    shp_fold_t *f; /* a plain trie folds in walk order */
} shp_pt_q_t;

static bool
shp_pt_collect(uint64_t key, uintptr_t val, void *ctx)
{
    shp_pt_q_t *q = ctx;
    if (q->mode == SHP_PREFIX && !shp_has_prefix(key, q->pfx, q->plen)) {
        return true;
    }
    if (q->mode == SHP_RANGE &&
        (shp_cmp(key, q->lo) < 0 || shp_cmp(key, q->hi) >= 0)) {
        return true;
    }
    shp_pt_t *p = q->p;
    if (p->scratch_n == p->scratch_cap) {
        size_t cap = p->scratch_cap ? 2 * p->scratch_cap : 1024;
        shp_pair_t *grown = realloc(p->scratch, cap * sizeof *grown);
        if (!grown) {
            shp_die("out of memory");
        }
        p->scratch = grown;
        p->scratch_cap = cap;
    }
    p->scratch[p->scratch_n].key = key;
    p->scratch[p->scratch_n].val = val;
    p->scratch_n++;
    return true;
}

/* A plain trie walks in ascending key order: fold as it goes. */
static bool
shp_pt_plain_visit(uint64_t key, uintptr_t val, void *ctx)
{
    shp_pt_q_t *q = ctx;
    if (q->mode == SHP_RANGE) {
        if (key < q->lo) {
            return true;
        }
        if (key >= q->hi) {
            return false;
        }
    }
    shp_fold_word(q->f, key, val);
    return true;
}

/* Today's ordered query: walk one snapshot, keep the matches, sort them. */
static void
shp_pt_query(shp_pt_q_t *q)
{
    shp_pt_t *p = q->p;
    if (g_shp_int) {
        (void)velo_ptrie_walk(p->trie, shp_pt_plain_visit, q);
        return;
    }
    p->scratch_n = 0;
    (void)velo_ptrie_walk(p->trie, shp_pt_collect, q);
    qsort(p->scratch, p->scratch_n, sizeof *p->scratch, shp_pair_cmp);
    for (size_t i = 0; i < p->scratch_n; i++) {
        shp_fold_word(q->f, p->scratch[i].key, p->scratch[i].val);
    }
}

static void
shp_pt_iter(void *s, shp_fold_t *f)
{
    shp_pt_q_t q = {.p = s, .mode = SHP_ALL, .f = f};
    shp_pt_query(&q);
}

static void
shp_pt_prefix(void *s, const char *pfx, size_t plen, shp_fold_t *f)
{
    shp_pt_q_t q = {
        .p = s, .mode = SHP_PREFIX, .pfx = pfx, .plen = plen, .f = f};
    shp_pt_query(&q);
}

static void
shp_pt_range(void *s, uint64_t lo, uint64_t hi, shp_fold_t *f)
{
    shp_pt_q_t q = {.p = s, .mode = SHP_RANGE, .lo = lo, .hi = hi, .f = f};
    shp_pt_query(&q);
}

typedef struct shp_pt_bytes {
    const pt_model_t *model;
    size_t bytes;
} shp_pt_bytes_t;

/* pt_walk_post's visit: a node's bytes and its collision buckets'. */
static void
shp_pt_bytes_visit(velo_ptrie_node_t *node, unsigned bit, void *ctx)
{
    shp_pt_bytes_t *b = ctx;
    bool deepest = pt_node_deepest(node, bit);
    b->bytes += pt_node_bytes(b->model, node, deepest);
    if (!deepest) {
        return;
    }
    pt_shape_t shape = pt_node_shape(b->model, node, true);
    pt_bitmap_t mask = pt_leaf_mask(node, shape);
    for (unsigned i = 0; mask && i < BRANCHES; i++) {
        if (mask & pt_branch_bit(i)) {
            const word_t *e;
            unsigned n;
            const pt_bucket_t *bk = pt_leaf_branch(node, shape, i, &e, &n);
            b->bytes += pt_block_bytes((pt_block_t)bk | PT_BLK_BUCKET);
        }
    }
}

static size_t
shp_pt_bytes(void *s)
{
    velo_ptrie_t *trie = ((shp_pt_t *)s)->trie;
    shp_pt_bytes_t b = {.model = &trie->model, .bytes = sizeof *trie};
    velo_ptrie_node_t *root =
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_relaxed));
    if (root) {
        pt_walk_post(root, 0, shp_pt_bytes_visit, &b);
    }
    return b.bytes;
}

/* -------------------------------------------------------------------------- */
/*                                THE SHAPES */
/* -------------------------------------------------------------------------- */

static const shp_shape_t k_ptrie_shape = {
    "ptrie-hashed", "ptrie",       shp_pt_create, shp_pt_destroy,
    shp_pt_insert,  shp_pt_settle, shp_pt_find,   shp_pt_count,
    shp_pt_iter,    shp_pt_prefix, shp_pt_range,  shp_pt_bytes};

enum { SHP_PTRIE, SHP_RADIX, SHP_SORTED, SHP_BTREE, SHP_HASH, SHP_NSHAPES };

static const shp_shape_t *const k_shapes[SHP_NSHAPES] = {
    &k_ptrie_shape, &shp_radix_shape, &shp_sorted_shape, &shp_btree_shape,
    &shp_hash_shape};

static const char *
shp_shape_name(int s)
{
    return s == SHP_PTRIE && g_shp_int ? "ptrie-plain" : k_shapes[s]->name;
}

/* -------------------------------------------------------------------------- */
/*                                 KEY SETS */
/* -------------------------------------------------------------------------- */

enum { KS_WORDS, KS_URLS, KS_SYMBOLS, KS_IPV4, KS_U64, KS_N };
static const char *const k_keyset_names[KS_N] = {"words", "urls", "symbols",
                                                 "ipv4", "u64"};

/* The key text: a chain of blocks, freed with the key set. */
typedef struct ks_block {
    struct ks_block *next;
    size_t used;
    char text[1u << 20];
} ks_block_t;

typedef struct keyset {
    int kind;
    size_t n;
    uint64_t *keys;     /* present, in random (insert) order; value i + 1 */
    uint64_t *probe;    /* keys[i]'s equal twin (its own copy of a str), so a
                         * hit compares the key, never only its pointer */
    uint64_t *miss;     /* n absent keys of the same distribution */
    shp_pair_t *oracle; /* the present keys sorted, with their values */
    uint64_t *oracle_keys;
    ks_block_t *text;
    double avg_len, avg_lcp;
    size_t max_len;
} keyset_t;

static const char *
ks_store(keyset_t *ks, const char *s, size_t len)
{
    if (!ks->text || ks->text->used + len + 1 > sizeof ks->text->text) {
        ks_block_t *b = malloc(sizeof *b);
        if (!b) {
            shp_die("out of memory");
        }
        b->next = ks->text;
        b->used = 0;
        ks->text = b;
    }
    char *dst = ks->text->text + ks->text->used;
    memcpy(dst, s, len);
    dst[len] = '\0';
    ks->text->used += len + 1;
    return dst;
}

static const char *const k_onsets[] = {
    "",   "b",  "c",  "d",  "f",  "g",  "h",  "j",  "k",  "l",
    "m",  "n",  "p",  "r",  "s",  "t",  "v",  "w",  "st", "tr",
    "pl", "ch", "sh", "th", "br", "cr", "gr", "qu", "sp", "bl"};
static const char *const k_vowels[] = {"a",  "e",  "i",  "o",  "u",
                                       "ea", "ou", "ai", "io", "y"};
static const char *const k_codas[] = {"",  "",   "n",  "r",  "s",  "t",
                                      "l", "nd", "st", "ng", "ck", "m"};
static const char *const k_suffixes[] = {"s",  "ed",   "ing",  "er",
                                         "ly", "tion", "ness", "able"};
static const char *const k_tlds[] = {".com", ".org", ".net",
                                     ".io",  ".fi",  ".de"};
static const char *const k_subs[] = {"www.", "", "api.", "cdn.", "docs.", "m."};

#define SHP_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Appends @p s to the str at @p buf of length *@p len (bounded). */
static void
shp_cat(char *buf, size_t *len, size_t cap, const char *s)
{
    size_t sl = strlen(s);
    if (*len + sl + 1 > cap) {
        sl = cap - *len - 1;
    }
    memcpy(buf + *len, s, sl);
    *len += sl;
    buf[*len] = '\0';
}

/* An English-like word: 1-4 syllables, sometimes a suffix. */
static void
shp_word(char *buf, size_t *len, size_t cap)
{
    static const unsigned k_syll_weights[] = {20, 60, 90, 100};
    unsigned r = (unsigned)shp_below(100);
    unsigned syll = 1;
    while (r >= k_syll_weights[syll - 1]) {
        syll++;
    }
    for (unsigned i = 0; i < syll; i++) {
        shp_cat(buf, len, cap, k_onsets[shp_below(SHP_COUNT(k_onsets))]);
        shp_cat(buf, len, cap, k_vowels[shp_below(SHP_COUNT(k_vowels))]);
        shp_cat(buf, len, cap, k_codas[shp_below(SHP_COUNT(k_codas))]);
    }
    if (shp_below(10) < 3) {
        shp_cat(buf, len, cap, k_suffixes[shp_below(SHP_COUNT(k_suffixes))]);
    }
}

/* A skewed pick from a pool of @p n: low indexes are popular. */
static size_t
shp_skewed(size_t n)
{
    double u = (double)(shp_rand() >> 11) * (1.0 / 9007199254740992.0);
    size_t i = (size_t)((double)n * u * u * u);
    return i < n ? i : n - 1;
}

typedef struct ks_pools {
    const char **hosts;
    size_t nhosts;
    const char **mods;
    size_t nmods;
    uint32_t *nets;
    size_t nnets;
} ks_pools_t;

#define SHP_KEY_MAX 256

static void
ks_pools_build(keyset_t *ks, ks_pools_t *p, size_t want)
{
    char buf[SHP_KEY_MAX];
    size_t len;
    memset(p, 0, sizeof *p);
    if (ks->kind == KS_URLS) {
        p->nhosts = 16 + want / 200;
        p->hosts = (const char **)malloc(p->nhosts * sizeof *p->hosts);
        if (!p->hosts) {
            shp_die("out of memory");
        }
        for (size_t i = 0; i < p->nhosts; i++) {
            buf[0] = '\0';
            len = 0;
            shp_cat(buf, &len, sizeof buf,
                    shp_below(100) < 85 ? "https://" : "http://");
            shp_cat(buf, &len, sizeof buf,
                    k_subs[shp_below(SHP_COUNT(k_subs))]);
            shp_word(buf, &len, sizeof buf);
            if (shp_below(4) == 0) {
                shp_cat(buf, &len, sizeof buf, "-");
                shp_word(buf, &len, sizeof buf);
            }
            shp_cat(buf, &len, sizeof buf,
                    k_tlds[shp_below(SHP_COUNT(k_tlds))]);
            p->hosts[i] = ks_store(ks, buf, len);
        }
    } else if (ks->kind == KS_SYMBOLS) {
        p->nmods = 8 + want / 100;
        p->mods = (const char **)malloc(p->nmods * sizeof *p->mods);
        if (!p->mods) {
            shp_die("out of memory");
        }
        for (size_t i = 0; i < p->nmods; i++) {
            buf[0] = '\0';
            len = 0;
            size_t parts = 1 + shp_below(3);
            for (size_t j = 0; j < parts; j++) {
                if (j) {
                    shp_cat(buf, &len, sizeof buf, ".");
                }
                shp_word(buf, &len, sizeof buf);
            }
            p->mods[i] = ks_store(ks, buf, len);
        }
    } else if (ks->kind == KS_IPV4) {
        static const uint32_t k_firsts[] = {10, 172, 192, 100, 85, 34};
        p->nnets = 4 + want / 2000;
        p->nets = malloc(p->nnets * sizeof *p->nets);
        if (!p->nets) {
            shp_die("out of memory");
        }
        for (size_t i = 0; i < p->nnets; i++) {
            uint32_t a = shp_below(2) ? k_firsts[shp_below(SHP_COUNT(k_firsts))]
                                      : 1 + (uint32_t)shp_below(223);
            p->nets[i] = a << 8 | (uint32_t)shp_below(256);
        }
    }
}

static void
ks_pools_free(ks_pools_t *p)
{
    free((void *)p->hosts);
    free((void *)p->mods);
    free(p->nets);
}

/* One candidate key of the set's kind into @p buf. */
static size_t
ks_candidate(int kind, const ks_pools_t *p, char *buf)
{
    size_t len = 0;
    buf[0] = '\0';
    switch (kind) {
    case KS_WORDS:
        shp_word(buf, &len, SHP_KEY_MAX);
        break;
    case KS_URLS: {
        shp_cat(buf, &len, SHP_KEY_MAX, p->hosts[shp_skewed(p->nhosts)]);
        size_t segs = 1 + shp_below(4);
        for (size_t i = 0; i < segs; i++) {
            shp_cat(buf, &len, SHP_KEY_MAX, "/");
            if (shp_below(5) == 0) {
                char num[24];
                snprintf(num, sizeof num, "%u", (unsigned)shp_below(100000));
                shp_cat(buf, &len, SHP_KEY_MAX, num);
            } else {
                shp_word(buf, &len, SHP_KEY_MAX);
            }
        }
        if (shp_below(4) == 0) {
            char q[32];
            snprintf(q, sizeof q, "?id=%u", (unsigned)shp_below(1000000));
            shp_cat(buf, &len, SHP_KEY_MAX, q);
        }
        break;
    }
    case KS_SYMBOLS: {
        shp_cat(buf, &len, SHP_KEY_MAX, p->mods[shp_skewed(p->nmods)]);
        shp_cat(buf, &len, SHP_KEY_MAX, ".");
        size_t style = shp_below(3);
        size_t words = 1 + shp_below(3);
        for (size_t i = 0; i < words; i++) {
            size_t at = len;
            if (i && style != 1) {
                shp_cat(buf, &len, SHP_KEY_MAX, "_");
                at = len;
            }
            shp_word(buf, &len, SHP_KEY_MAX);
            /* style 0: Name_like_this; 1: CamelCase; 2: snake_case */
            if ((style == 0 && i == 0) || style == 1) {
                if (buf[at] >= 'a' && buf[at] <= 'z') {
                    buf[at] = (char)(buf[at] - 'a' + 'A');
                }
            }
        }
        break;
    }
    case KS_IPV4: {
        uint32_t net = p->nets[shp_below(p->nnets)];
        /* Drawn one per statement: argument order is unspecified, and the
         * key set must be the same under every compiler. d before c is the
         * key set docs/ptrie/shapes-bench.md was measured on. */
        unsigned d = (unsigned)shp_below(256);
        unsigned c = (unsigned)shp_below(256);
        len = (size_t)snprintf(buf, SHP_KEY_MAX, "%u.%u.%u.%u", net >> 8,
                               net & 255u, c, d);
        break;
    }
    default:
        shp_die("bad key set");
    }
    return len;
}

/* @p ks's 2n distinct keys, shuffled, split into present and missing. */
static void
ks_build(keyset_t *ks, int kind, size_t n, uint64_t seed)
{
    if (n == 0 || n > SIZE_MAX / (4 * sizeof(uint64_t))) {
        shp_die("key set: bad size");
    }
    memset(ks, 0, sizeof *ks);
    ks->kind = kind;
    ks->n = n;
    g_shp_int = kind == KS_U64;
    g_rng = seed ^ ((uint64_t)kind << 32) ^ (uint64_t)n;
    size_t want = 2 * n;
    uint64_t *all = malloc(want * sizeof *all);
    uint64_t *twin = malloc(want * sizeof *twin);
    if (!all || !twin) {
        shp_die("out of memory");
    }
    ks_pools_t pools;
    ks_pools_build(ks, &pools, want);
    const shp_shape_t *hs = &shp_hash_shape;
    void *seen = hs->create();
    char buf[SHP_KEY_MAX];
    size_t got = 0;
    size_t tries = 0;
    while (got < want) {
        if (++tries > 64 * want + 1000) {
            shp_die("key set: cannot draw enough distinct keys");
        }
        uint64_t key;
        if (g_shp_int) {
            key = shp_rand();
            if (key == 0) {
                continue;
            }
            uintptr_t v;
            if (hs->find(seen, key, &v)) {
                continue;
            }
            hs->insert(seen, key, 1);
            twin[got] = key;
        } else {
            size_t len = ks_candidate(kind, &pools, buf);
            uintptr_t v;
            if (hs->find(seen, (uint64_t)(uintptr_t)buf, &v)) {
                continue;
            }
            key = (uint64_t)(uintptr_t)ks_store(ks, buf, len);
            hs->insert(seen, key, 1);
            twin[got] = (uint64_t)(uintptr_t)ks_store(ks, buf, len);
        }
        all[got++] = key;
    }
    hs->destroy(seen);
    ks_pools_free(&pools);
    for (size_t i = want - 1; i > 0; i--) {
        size_t j = shp_below(i + 1);
        uint64_t t = all[i];
        all[i] = all[j];
        all[j] = t;
        t = twin[i];
        twin[i] = twin[j];
        twin[j] = t;
    }
    ks->keys = all;
    ks->miss = all + n;
    ks->probe = twin;
    ks->oracle = malloc(n * sizeof *ks->oracle);
    ks->oracle_keys = malloc(n * sizeof *ks->oracle_keys);
    if (!ks->oracle || !ks->oracle_keys) {
        shp_die("out of memory");
    }
    for (size_t i = 0; i < n; i++) {
        /* all holds 2n keys (the size guard above rules out a wrap). */
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
        ks->oracle[i].key = all[i];
        ks->oracle[i].val = (uintptr_t)i + 1;
    }
    qsort(ks->oracle, n, sizeof *ks->oracle, shp_pair_cmp);
    double sum_len = 0;
    double sum_lcp = 0;
    ks->max_len = g_shp_int ? 8 : 0;
    for (size_t i = 0; i < n; i++) {
        ks->oracle_keys[i] = ks->oracle[i].key;
        if (i && shp_cmp(ks->oracle[i - 1].key, ks->oracle[i].key) >= 0) {
            shp_die("oracle: keys are not strictly increasing");
        }
        if (!g_shp_int) {
            const char *s = (const char *)(uintptr_t)ks->oracle[i].key;
            size_t len = strlen(s);
            sum_len += (double)len;
            ks->max_len = len > ks->max_len ? len : ks->max_len;
            if (i) {
                const char *prev =
                    (const char *)(uintptr_t)ks->oracle[i - 1].key;
                size_t l = 0;
                while (s[l] && s[l] == prev[l]) {
                    l++;
                }
                sum_lcp += (double)l;
            }
        }
    }
    ks->avg_len = g_shp_int ? 8.0 : sum_len / (double)n;
    ks->avg_lcp = g_shp_int || n < 2 ? 0.0 : sum_lcp / (double)(n - 1);
}

static void
ks_free(keyset_t *ks)
{
    while (ks->text) {
        ks_block_t *next = ks->text->next;
        free(ks->text);
        ks->text = next;
    }
    free(ks->keys);
    free(ks->probe);
    free(ks->oracle);
    free(ks->oracle_keys);
}

/* -------------------------------------------------------------------------- */
/*                                  QUERIES */
/* -------------------------------------------------------------------------- */

/* A query and the oracle's answer: its count and its fold. */
typedef struct shp_query {
    const char *pfx; /* prefix queries */
    size_t plen;
    uint64_t lo, hi; /* range queries */
    size_t count;
    uint64_t fold;
} shp_query_t;

static size_t
oracle_lower(const keyset_t *ks, uint64_t key)
{
    size_t lo = 0;
    size_t hi = ks->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (shp_cmp(ks->oracle[mid].key, key) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* The prefix a query asks for, cut from present key @p s: a word's first
 * three letters, a URL's site (scheme://host/), a symbol's first module
 * component and its dot, an address's /24 ("a.b.c."). */
static size_t
ks_prefix_len(int kind, const char *s)
{
    size_t len = strlen(s);
    size_t cut = len;
    if (kind == KS_WORDS) {
        cut = 3;
    } else if (kind == KS_URLS) {
        const char *host = strstr(s, "://");
        const char *slash = host ? strchr(host + 3, '/') : NULL;
        cut = slash ? (size_t)(slash - s) + 1 : len;
    } else if (kind == KS_SYMBOLS) {
        const char *dot = strchr(s, '.');
        cut = dot ? (size_t)(dot - s) + 1 : len;
    } else if (kind == KS_IPV4) {
        unsigned dots = 0;
        for (size_t i = 0; i < len; i++) {
            if (s[i] == '.' && ++dots == 3) {
                cut = i + 1;
                break;
            }
        }
    }
    return cut < len ? cut : len;
}

static void
oracle_answer(const keyset_t *ks, size_t from, bool prefix, shp_query_t *q)
{
    shp_fold_t f = {0};
    for (size_t i = from; i < ks->n; i++) {
        uint64_t k = ks->oracle[i].key;
        if (prefix ? !shp_has_prefix(k, q->pfx, q->plen)
                   : shp_cmp(k, q->hi) >= 0) {
            break;
        }
        shp_fold_value(&f, ks->oracle[i].val);
    }
    q->count = f.n;
    q->fold = f.h;
}

/* @p nq prefix queries (none for int keys) and @p nq range queries of up to
 * 100 keys from a missing lower bound. */
static void
queries_build(keyset_t *ks, size_t nq, shp_query_t **pq, shp_query_t **rq,
              size_t *npq)
{
    *pq = calloc(nq ? nq : 1, sizeof **pq);
    *rq = calloc(nq ? nq : 1, sizeof **rq);
    if (!*pq || !*rq) {
        shp_die("out of memory");
    }
    *npq = g_shp_int ? 0 : nq;
    for (size_t i = 0; i < *npq; i++) {
        shp_query_t *q = &(*pq)[i];
        const char *s = (const char *)(uintptr_t)ks->keys[shp_below(ks->n)];
        q->plen = ks_prefix_len(ks->kind, s);
        q->pfx = ks_store(ks, s, q->plen);
        oracle_answer(ks, oracle_lower(ks, (uint64_t)(uintptr_t)q->pfx), true,
                      q);
    }
    size_t span = ks->n / 10 < 100 ? ks->n / 10 : 100;
    span = span ? span : 1;
    for (size_t i = 0; i < nq; i++) {
        shp_query_t *q = &(*rq)[i];
        q->lo = ks->miss[shp_below(ks->n)];
        size_t at = oracle_lower(ks, q->lo);
        if (at + span < ks->n) {
            q->hi = ks->oracle[at + span].key;
        } else {
            /* Past the end: the range from the span-th key from the top. */
            at = ks->n - span;
            q->lo = ks->oracle[at].key;
            q->hi = ks->oracle[ks->n - 1].key;
        }
        oracle_answer(ks, at, false, q);
    }
}

/* -------------------------------------------------------------------------- */
/*                                THE RUNNER */
/* -------------------------------------------------------------------------- */

typedef struct shp_opts {
    size_t sizes[16];
    size_t nsizes;
    bool keysets[KS_N];
    bool shapes[SHP_NSHAPES];
    size_t queries;
    double min_ms;
    double budget_ms;
    uint64_t seed;
    size_t sa_max; /* the sorted array's random-order insert: up to this n */
    FILE *tsv;
    const char *box;
} shp_opts_t;

static uint64_t
now_ns(void)
{
    return velo_clock_now_ns();
}

static double
ms_since(uint64_t t0)
{
    return (double)(now_ns() - t0) / 1e6;
}

/* One table row's numbers; a negative one was not measured. */
typedef struct shp_row {
    double ins_rand, ins_sorted, hit, miss, iter, prefix, prefix_keys, range,
        range_keys, bytes, bytes_text, bulk;
} shp_row_t;

static void
shp_mismatch(const char *shape, const keyset_t *ks, const char *op,
             const char *what, size_t a, size_t b)
{
    g_shape_fail = true;
    if (!g_teeth) {
        fprintf(stderr, "MISMATCH %s %s n=%zu %s: %s (%zu vs %zu)\n", shape,
                k_keyset_names[ks->kind], ks->n, op, what, a, b);
    }
}

static void
tsv_row(const shp_opts_t *o, const char *shape, const keyset_t *ks,
        const char *op, double v, const char *unit)
{
    if (o->tsv && v >= 0) {
        fprintf(o->tsv, "%s\t%s\t%s\t%zu\t%s\t%.2f\t%s\n", o->box, shape,
                k_keyset_names[ks->kind], ks->n, op, v, unit);
    }
}

/* Builds @p sh from @p n pairs @p reps times (at least @p min_ms in all);
 * returns ns/key and keeps the last build in *@p keep (or destroys it). */
static double
time_build(const shp_shape_t *sh, const shp_pair_t *pairs, const uint64_t *keys,
           size_t n, double min_ms, void **keep)
{
    uint64_t total = 0;
    size_t reps = 0;
    for (;;) {
        void *s = sh->create();
        uint64_t t0 = now_ns();
        for (size_t i = 0; i < n; i++) {
            if (pairs) {
                sh->insert(s, pairs[i].key, pairs[i].val);
            } else {
                sh->insert(s, keys[i], (uintptr_t)i + 1);
            }
        }
        total += now_ns() - t0;
        reps++;
        if (sh->settle) {
            sh->settle(s);
        }
        if ((double)total / 1e6 >= min_ms || reps >= 1000) {
            if (keep) {
                *keep = s;
            } else {
                sh->destroy(s);
            }
            break;
        }
        sh->destroy(s);
    }
    return (double)total / (double)(reps * n);
}

/* The full ordered iteration checked against the oracle: its fold and, with
 * @p exact, the key sequence. */
static void
check_iter(const shp_shape_t *sh, const char *name, void *s, const keyset_t *ks,
           uint64_t want, bool exact, const char *op)
{
    shp_fold_t f = {0};
    if (exact) {
        f.expect = ks->oracle_keys;
        f.expect_n = ks->n;
    }
    sh->iter(s, &f);
    if (f.n != ks->n || f.h != want) {
        shp_mismatch(name, ks, op, "iteration count/fold", f.n, ks->n);
    }
    if (f.bad) {
        shp_mismatch(name, ks, op, "iteration key sequence", f.bad, 0);
    }
}

/* Runs @p nq queries (stopping past the budget once 3 ran); returns ns per
 * query and the mean keys per query in *@p keys. */
static double
run_queries(const shp_shape_t *sh, const char *name, void *s,
            const keyset_t *ks, const shp_query_t *qs, size_t nq, bool prefix,
            double budget_ms, double *keys)
{
    if (nq == 0) {
        *keys = -1;
        return -1;
    }
    uint64_t total = 0;
    size_t done = 0;
    size_t got = 0;
    for (; done < nq; done++) {
        const shp_query_t *q = &qs[done];
        shp_fold_t f = {0};
        uint64_t t0 = now_ns();
        if (prefix) {
            sh->prefix(s, q->pfx, q->plen, &f);
        } else {
            sh->range(s, q->lo, q->hi, &f);
        }
        total += now_ns() - t0;
        got += f.n;
        if (f.n != q->count || f.h != q->fold) {
            shp_mismatch(name, ks, prefix ? "prefix" : "range",
                         "query count/fold", f.n, q->count);
        }
        if (done >= 2 && (double)total / 1e6 >= budget_ms) {
            done++;
            break;
        }
    }
    *keys = (double)got / (double)done;
    return (double)total / (double)done;
}

/* One shape on one key set: every workload, checked. Returns whether the
 * planted fault (--teeth) was caught by the hit and the iteration checks. */
static bool
run_shape(const shp_opts_t *o, int si, keyset_t *ks, const shp_query_t *pq,
          size_t npq, const shp_query_t *rq, size_t nrq, shp_row_t *row)
{
    const shp_shape_t *sh = k_shapes[si];
    const char *name = shp_shape_name(si);
    size_t n = ks->n;
    uint64_t want_fold;
    {
        shp_fold_t f = {0};
        for (size_t i = 0; i < n; i++) {
            shp_fold_value(&f, ks->oracle[i].val);
        }
        want_fold = f.h;
    }
    *row = (shp_row_t){-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    g_shape_fail = false;

    /* Sorted order first, checked, then destroyed. */
    void *s = NULL;
    row->ins_sorted = time_build(sh, ks->oracle, NULL, n, o->min_ms, &s);
    if (sh->count(s) != n) {
        shp_mismatch(name, ks, "insert_sorted", "count", sh->count(s), n);
    }
    check_iter(sh, name, s, ks, want_fold, false, "insert_sorted");
    sh->destroy(s);

    /* Random order: the build the queries run on. The sorted array's
     * random-order insert is O(n^2) and capped; past the cap it is built in
     * key order and its random column stays empty. */
    if (si == SHP_SORTED && n > o->sa_max) {
        (void)time_build(sh, ks->oracle, NULL, n, 0, &s);
    } else {
        row->ins_rand = time_build(sh, NULL, ks->keys, n, o->min_ms, &s);
    }
    if (sh->count(s) != n) {
        shp_mismatch(name, ks, "insert_random", "count", sh->count(s), n);
    }
    check_iter(sh, name, s, ks, want_fold, true, "insert_random");

    /* --teeth: one key's value goes wrong; the first lookup asks for it. */
    size_t fault_at = n / 2;
    if (g_teeth) {
        sh->insert(s, ks->keys[fault_at], (uintptr_t)fault_at + 2);
    }

    /* Lookups: at least 2^18 of each, cycling. */
    size_t ops = n < ((size_t)1 << 18) ? (size_t)1 << 18 : n;
    size_t *order = malloc(ops * sizeof *order);
    if (!order) {
        shp_die("out of memory");
    }
    for (size_t i = 0; i < ops; i++) {
        order[i] = shp_below(n);
    }
    order[0] = fault_at;
    size_t bad = 0;
    uint64_t t0 = now_ns();
    for (size_t i = 0; i < ops; i++) {
        uintptr_t v = 0;
        size_t j = order[i];
        if (!sh->find(s, ks->probe[j], &v) || v != (uintptr_t)j + 1) {
            bad++;
        }
    }
    row->hit = (double)(now_ns() - t0) / (double)ops;
    bool hit_caught = bad > 0;
    if (bad) {
        shp_mismatch(name, ks, "find_hit", "wrong or missing values", bad, 0);
    }
    bad = 0;
    t0 = now_ns();
    for (size_t i = 0; i < ops; i++) {
        uintptr_t v;
        if (sh->find(s, ks->miss[order[i]], &v)) {
            bad++;
        }
    }
    row->miss = (double)(now_ns() - t0) / (double)ops;
    if (bad) {
        shp_mismatch(name, ks, "find_miss", "found an absent key", bad, 0);
    }
    free(order);

    /* hash+sort: the first ordered query builds the index; timed apart. */
    if (si == SHP_HASH) {
        uint64_t total = 0;
        size_t reps = 0;
        do {
            uint64_t t1 = now_ns();
            shp_hash_build_index(s);
            total += now_ns() - t1;
            reps++;
        } while ((double)total / 1e6 < o->min_ms && reps < 1000);
        row->bulk = (double)total / (double)(reps * n);
    }

    /* Ordered iteration, repeated to the minimum clock. */
    {
        uint64_t total = 0;
        size_t reps = 0;
        bool iter_bad = false;
        do {
            shp_fold_t f = {0};
            uint64_t t1 = now_ns();
            sh->iter(s, &f);
            total += now_ns() - t1;
            reps++;
            if (f.n != n || f.h != want_fold) {
                iter_bad = true;
            }
        } while ((double)total / 1e6 < o->min_ms && reps < 1000);
        row->iter = (double)total / (double)(reps * n);
        if (iter_bad) {
            shp_mismatch(name, ks, "iterate", "count/fold", 0, 0);
        }
        hit_caught = hit_caught && iter_bad;
    }

    row->prefix = run_queries(sh, name, s, ks, pq, npq, true, o->budget_ms,
                              &row->prefix_keys);
    row->range = run_queries(sh, name, s, ks, rq, nrq, false, o->budget_ms,
                             &row->range_keys);

    size_t bytes = sh->bytes(s);
    row->bytes = (double)bytes / (double)n;
    row->bytes_text = row->bytes;
    if (si != SHP_RADIX && !g_shp_int) {
        row->bytes_text += ks->avg_len + 1.0; /* the str the word points at */
    }
    sh->destroy(s);

    /* The ptrie's one-commit bulk build (insert_many). */
    if (si == SHP_PTRIE) {
        uintptr_t *vals = malloc(n * sizeof *vals);
        if (!vals) {
            shp_die("out of memory");
        }
        for (size_t i = 0; i < n; i++) {
            vals[i] = (uintptr_t)i + 1;
        }
        uint64_t total = 0;
        size_t reps = 0;
        for (;;) {
            shp_pt_t *p = shp_pt_create();
            uint64_t t1 = now_ns();
            if (velo_ptrie_insert_many(p->trie, ks->keys, vals, n) < 0) {
                shp_die("ptrie insert_many failed");
            }
            total += now_ns() - t1;
            reps++;
            bool last = (double)total / 1e6 >= o->min_ms || reps >= 1000;
            if (last) {
                if (shp_pt_count(p) != n) {
                    shp_mismatch(name, ks, "insert_many", "count",
                                 shp_pt_count(p), n);
                }
                check_iter(sh, name, p, ks, want_fold, false, "insert_many");
            }
            shp_pt_destroy(p);
            if (last) {
                break;
            }
        }
        row->bulk = (double)total / (double)(reps * n);
        free(vals);
    }
    /* The sorted array's bulk build: copy, then sort. */
    if (si == SHP_SORTED) {
        uint64_t total = 0;
        size_t reps = 0;
        shp_pair_t *tmp = malloc(n * sizeof *tmp);
        if (!tmp) {
            shp_die("out of memory");
        }
        do {
            for (size_t i = 0; i < n; i++) {
                tmp[i].key = ks->keys[i];
                tmp[i].val = (uintptr_t)i + 1;
            }
            uint64_t t1 = now_ns();
            qsort(tmp, n, sizeof *tmp, shp_pair_cmp);
            total += now_ns() - t1;
            reps++;
        } while ((double)total / 1e6 < o->min_ms && reps < 1000);
        for (size_t i = 0; i < n; i++) {
            if (tmp[i].key != ks->oracle[i].key) {
                shp_mismatch(name, ks, "sort_build", "order", i, 0);
                break;
            }
        }
        free(tmp);
        row->bulk = (double)total / (double)(reps * n);
    }

    if (g_shape_fail && !g_teeth) {
        g_fail = true;
    }
    return hit_caught;
}

static void
print_cell(double v, const char *fmt)
{
    if (v < 0) {
        printf(" %8s", "-");
    } else {
        printf(fmt, v);
    }
}

static const char *const k_bulk_names[SHP_NSHAPES] = {
    "insert_many", NULL, "sort_build", NULL, "index_build"};

static bool
run_keyset(const shp_opts_t *o, int kind, size_t n)
{
    if (kind < 0 || kind >= KS_N) {
        shp_die("bad key set");
    }
    keyset_t ks;
    uint64_t t0 = now_ns();
    ks_build(&ks, kind, n, o->seed);
    shp_query_t *pq;
    shp_query_t *rq;
    size_t npq;
    queries_build(&ks, o->queries, &pq, &rq, &npq);
    g_shp_max_key_len = ks.max_len;
    printf("\n== %s  n=%zu  avg len %.1f  max len %zu  avg shared prefix "
           "with the previous key %.1f  (keys built in %.0f ms)\n",
           k_keyset_names[kind], n, ks.avg_len, ks.max_len, ks.avg_lcp,
           ms_since(t0));
    printf("%-13s %8s %8s %8s %8s %8s %8s %8s %8s %8s %8s %8s\n", "shape",
           "ins-rnd", "ins-sort", "hit", "miss", "iter", "prefix", "pfx-keys",
           "range", "B/key", "B+text", "bulk");
    printf("%-13s %8s %8s %8s %8s %8s %8s %8s %8s %8s %8s %8s\n", "", "ns/key",
           "ns/key", "ns/op", "ns/op", "ns/key", "us/q", "keys/q", "us/q", "",
           "", "ns/key");
    bool all_caught = true;
    for (int si = 0; si < SHP_NSHAPES; si++) {
        if (!o->shapes[si]) {
            continue;
        }
        shp_row_t row;
        bool caught = run_shape(o, si, &ks, pq, npq, rq, o->queries, &row);
        const char *name = shp_shape_name(si);
        if (g_teeth && !caught) {
            fprintf(stderr,
                    "TEETH: %s %s n=%zu: the planted value was not "
                    "caught by both the hit and the iteration checks\n",
                    name, k_keyset_names[kind], n);
            all_caught = false;
        }
        printf("%-13s", name);
        print_cell(row.ins_rand, " %8.1f");
        print_cell(row.ins_sorted, " %8.1f");
        print_cell(row.hit, " %8.1f");
        print_cell(row.miss, " %8.1f");
        print_cell(row.iter, " %8.1f");
        print_cell(row.prefix < 0 ? -1 : row.prefix / 1000.0, " %8.2f");
        print_cell(row.prefix_keys, " %8.1f");
        print_cell(row.range < 0 ? -1 : row.range / 1000.0, " %8.2f");
        print_cell(row.bytes, " %8.1f");
        print_cell(row.bytes_text, " %8.1f");
        print_cell(row.bulk, " %8.1f");
        printf("\n");
        tsv_row(o, name, &ks, "insert_random", row.ins_rand, "ns/key");
        tsv_row(o, name, &ks, "insert_sorted", row.ins_sorted, "ns/key");
        tsv_row(o, name, &ks, "find_hit", row.hit, "ns/op");
        tsv_row(o, name, &ks, "find_miss", row.miss, "ns/op");
        tsv_row(o, name, &ks, "iterate", row.iter, "ns/key");
        tsv_row(o, name, &ks, "prefix", row.prefix, "ns/query");
        tsv_row(o, name, &ks, "prefix_keys", row.prefix_keys, "keys/query");
        tsv_row(o, name, &ks, "range", row.range, "ns/query");
        tsv_row(o, name, &ks, "range_keys", row.range_keys, "keys/query");
        tsv_row(o, name, &ks, "bytes", row.bytes, "B/key");
        tsv_row(o, name, &ks, "bytes_with_text", row.bytes_text, "B/key");
        if (k_bulk_names[si]) {
            tsv_row(o, name, &ks, k_bulk_names[si], row.bulk, "ns/key");
        }
        fflush(stdout);
    }
    free(pq);
    free(rq);
    ks_free(&ks);
    return all_caught;
}

static void
usage(void)
{
    fprintf(stderr,
            "usage: bench_ptrie_shapes [-n SIZES] [-k KEYSETS] [-s SHAPES] "
            "[-q QUERIES]\n"
            "       [--min-ms MS] [--budget-ms MS] [--seed N] [--sa-max N]\n"
            "       [--tsv PATH] [--box NAME] [--gate] [--teeth]\n"
            "  SIZES    comma list (default 1000,100000,1000000)\n"
            "  KEYSETS  words,urls,symbols,ipv4,u64 (default all)\n"
            "  SHAPES   ptrie,radix,sorted,btree,hash (default all)\n");
    exit(2);
}

/* Sets the flags of the comma list @p list's names in @p names. */
static void
parse_names(const char *list, const char *const *names, size_t nnames, bool *on)
{
    memset(on, 0, nnames * sizeof *on);
    const char *p = list;
    while (*p) {
        size_t len = strcspn(p, ",");
        bool found = false;
        for (size_t i = 0; i < nnames; i++) {
            if (strlen(names[i]) == len && strncmp(p, names[i], len) == 0) {
                on[i] = true;
                found = true;
            }
        }
        if (!found) {
            usage();
        }
        p += len + (p[len] == ',');
    }
}

static size_t
parse_size(const char *s)
{
    char *end;
    unsigned long long v = strtoull(s, &end, 10);
    if (end == s || (*end && *end != ',')) {
        usage();
    }
    return (size_t)v;
}

int
main(int argc, char **argv)
{
    static const char *const k_shape_flags[SHP_NSHAPES] = {
        "ptrie", "radix", "sorted", "btree", "hash"};
    shp_opts_t o = {.sizes = {1000, 100000, 1000000},
                    .nsizes = 3,
                    .queries = 1000,
                    .min_ms = 50,
                    .budget_ms = 300,
                    .seed = UINT64_C(0x1464),
                    .sa_max = 20000,
                    .box = "-"};
    for (int i = 0; i < KS_N; i++) {
        o.keysets[i] = true;
    }
    for (int i = 0; i < SHP_NSHAPES; i++) {
        o.shapes[i] = true;
    }
    const char *tsv_path = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--gate") == 0) {
            o.sizes[0] = 1000;
            o.sizes[1] = 4000;
            o.nsizes = 2;
            o.queries = 40;
            o.min_ms = 0;
            o.budget_ms = 1e9; /* every gate query is checked */
            continue;
        }
        if (strcmp(a, "--teeth") == 0) {
            g_teeth = true;
            continue;
        }
        if (!v) {
            usage();
        }
        i++;
        if (strcmp(a, "-n") == 0) {
            o.nsizes = 0;
            for (const char *p = v; *p;) {
                if (o.nsizes == SHP_COUNT(o.sizes)) {
                    usage();
                }
                size_t sz = parse_size(p);
                if (sz < 10) {
                    shp_die("a size must be at least 10");
                }
                o.sizes[o.nsizes++] = sz;
                p += strcspn(p, ",");
                p += *p == ',';
            }
        } else if (strcmp(a, "-k") == 0) {
            parse_names(v, k_keyset_names, KS_N, o.keysets);
        } else if (strcmp(a, "-s") == 0) {
            parse_names(v, k_shape_flags, SHP_NSHAPES, o.shapes);
        } else if (strcmp(a, "-q") == 0) {
            o.queries = parse_size(v);
        } else if (strcmp(a, "--min-ms") == 0) {
            o.min_ms = (double)parse_size(v);
        } else if (strcmp(a, "--budget-ms") == 0) {
            o.budget_ms = (double)parse_size(v);
        } else if (strcmp(a, "--seed") == 0) {
            o.seed = (uint64_t)parse_size(v);
        } else if (strcmp(a, "--sa-max") == 0) {
            o.sa_max = parse_size(v);
        } else if (strcmp(a, "--tsv") == 0) {
            tsv_path = v;
        } else if (strcmp(a, "--box") == 0) {
            o.box = v;
        } else {
            usage();
        }
    }
    if (tsv_path) {
        o.tsv = fopen(tsv_path, "w");
        if (!o.tsv) {
            shp_die("cannot open the --tsv file");
        }
        fprintf(o.tsv, "box\tshape\tkeyset\tsize\top\tvalue\tunit\n");
    }

    printf("bench_ptrie_shapes (ptrie WIDTH=%d)  seed %llu  queries %zu  "
           "min clock %.0f ms  query budget %.0f ms%s\n",
           WIDTH, (unsigned long long)o.seed, o.queries, o.min_ms, o.budget_ms,
           g_teeth ? "  TEETH (a planted wrong value)" : "");
    printf("bytes: the structure's own requested bytes per key, key text "
           "excluded (B+text adds the str a key word points at); "
           "hash+sort's includes its sorted index (4 B/key)\n");
    velo_qsbr_online(0);
    bool teeth_ok = true;
    for (size_t si = 0; si < o.nsizes; si++) {
        for (int k = 0; k < KS_N; k++) {
            if (o.keysets[k]) {
                teeth_ok = run_keyset(&o, k, o.sizes[si]) && teeth_ok;
            }
        }
    }
    velo_qsbr_offline(0);
    if (o.tsv) {
        fclose(o.tsv);
    }
    if (g_teeth) {
        printf("teeth: %s\n", teeth_ok ? "every planted fault was caught"
                                       : "a planted fault was MISSED");
        return teeth_ok ? 0 : 1;
    }
    if (g_fail) {
        fprintf(stderr, "bench_ptrie_shapes: MISMATCH (see above)\n");
        return 1;
    }
    printf("\nall answers match the oracle\n");
    return 0;
}
