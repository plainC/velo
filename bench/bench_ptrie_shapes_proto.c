/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_shapes_proto.c
 * @brief bench_ptrie_shapes' single-threaded prototype shapes: an unhashed
 *        radix trie, a sorted array, a B+-tree and hash+sort (gitea #1464).
 */

#include <stdio.h>
#include <stdlib.h>

#include "bench_ptrie_shapes.h"

bool g_shp_int;
size_t g_shp_max_key_len;

_Noreturn void
shp_die(const char *what)
{
    fprintf(stderr, "bench_ptrie_shapes: %s\n", what);
    exit(2);
}

void *
shp_alloc(size_t *acct, size_t n)
{
    void *p = malloc(n);
    if (!p) {
        shp_die("out of memory");
    }
    *acct += n;
    return p;
}

void *
shp_zalloc(size_t *acct, size_t n)
{
    void *p = calloc(1, n);
    if (!p) {
        shp_die("out of memory");
    }
    *acct += n;
    return p;
}

void
shp_free(size_t *acct, void *p, size_t n)
{
    if (p) {
        *acct -= n;
        free(p);
    }
}

int
shp_pair_cmp(const void *a, const void *b)
{
    return shp_cmp(((const shp_pair_t *)a)->key, ((const shp_pair_t *)b)->key);
}

/* -------------------------------------------------------------------------- */
/*                  SHAPE: AN UNHASHED PATH-COMPRESSED RADIX TRIE */
/* -------------------------------------------------------------------------- */

/* One allocation per node: this header, the child pointers (up to 48, or a
 * direct array of 256), the sorted child bytes (small nodes only), then the
 * compressed prefix bytes. A key ends at a node with has_val. */
typedef struct rdx_node {
    uintptr_t val;
    uint32_t plen;
    uint16_t n;
    uint8_t cap; /* child capacity: 0..48, or RDX_BIG */
    uint8_t has_val;
} rdx_node_t;

#define RDX_BIG 255u
#define RDX_SMALL_MAX 48u

typedef struct rdx_tree {
    rdx_node_t *root;
    size_t n;
    size_t bytes;
    uint8_t *buf; /* a walk's key buffer (not the structure's bytes) */
    size_t buf_cap;
} rdx_tree_t;

static inline size_t
rdx_kid_slots(unsigned cap)
{
    return cap == RDX_BIG ? 256u : cap;
}

static inline size_t
rdx_size(unsigned cap, size_t plen)
{
    size_t ckeys = cap == RDX_BIG ? 0 : cap;
    return (sizeof(rdx_node_t) + rdx_kid_slots(cap) * sizeof(rdx_node_t *) +
            ckeys + plen + 7u) &
           ~(size_t)7u;
}

static inline rdx_node_t **
rdx_kids(rdx_node_t *x)
{
    return (rdx_node_t **)(x + 1);
}

static inline uint8_t *
rdx_ckeys(rdx_node_t *x)
{
    return (uint8_t *)(rdx_kids(x) + rdx_kid_slots(x->cap));
}

static inline uint8_t *
rdx_pfx(rdx_node_t *x)
{
    return rdx_ckeys(x) + (x->cap == RDX_BIG ? 0 : x->cap);
}

static rdx_node_t *
rdx_new(rdx_tree_t *t, unsigned cap, const uint8_t *pfx, size_t plen)
{
    rdx_node_t *x = shp_alloc(&t->bytes, rdx_size(cap, plen));
    x->val = 0;
    x->plen = (uint32_t)plen;
    x->n = 0;
    x->cap = (uint8_t)cap;
    x->has_val = 0;
    if (cap == RDX_BIG) {
        memset((void *)rdx_kids(x), 0, 256 * sizeof(rdx_node_t *));
    }
    if (plen) {
        memcpy(rdx_pfx(x), pfx, plen);
    }
    return x;
}

static void
rdx_release(rdx_tree_t *t, rdx_node_t *x)
{
    shp_free(&t->bytes, x, rdx_size(x->cap, x->plen));
}

/* A copy of @p x with capacity @p cap and prefix @p pfx (which may point
 * into @p x); frees @p x. */
static rdx_node_t *
rdx_reshape(rdx_tree_t *t, rdx_node_t *x, unsigned cap, const uint8_t *pfx,
            size_t plen)
{
    rdx_node_t *y = rdx_new(t, cap, pfx, plen);
    y->val = x->val;
    y->has_val = x->has_val;
    y->n = x->n;
    rdx_node_t **from = rdx_kids(x);
    rdx_node_t **to = rdx_kids(y);
    if (x->cap == RDX_BIG) {
        memcpy((void *)to, (const void *)from,
               256 * sizeof *to); /* never shrinks to small */
    } else if (cap == RDX_BIG) {
        for (unsigned i = 0; i < x->n; i++) {
            to[rdx_ckeys(x)[i]] = from[i];
        }
    } else if (x->n) {
        memcpy(rdx_ckeys(y), rdx_ckeys(x), x->n);
        memcpy((void *)to, (const void *)from, x->n * sizeof *to);
    }
    rdx_release(t, x);
    return y;
}

static unsigned
rdx_grow_cap(unsigned cap)
{
    if (cap == 0) {
        return 2;
    }
    if (cap < 32) {
        return cap * 2;
    }
    return cap < RDX_SMALL_MAX ? RDX_SMALL_MAX : RDX_BIG;
}

static inline rdx_node_t **
rdx_child(rdx_node_t *x, uint8_t c)
{
    if (x->cap == RDX_BIG) {
        rdx_node_t **k = &rdx_kids(x)[c];
        return *k ? k : NULL;
    }
    const uint8_t *hit = memchr(rdx_ckeys(x), c, x->n);
    return hit ? &rdx_kids(x)[hit - rdx_ckeys(x)] : NULL;
}

/* Adds @p child under byte @p c; @p x has room. */
static void
rdx_add_child(rdx_node_t *x, uint8_t c, rdx_node_t *child)
{
    if (x->cap == RDX_BIG) {
        rdx_kids(x)[c] = child;
        x->n++;
        return;
    }
    uint8_t *ck = rdx_ckeys(x);
    rdx_node_t **kids = rdx_kids(x);
    unsigned pos = 0;
    while (pos < x->n && ck[pos] < c) {
        pos++;
    }
    memmove(ck + pos + 1, ck + pos, x->n - pos);
    memmove((void *)(kids + pos + 1), (const void *)(kids + pos),
            (x->n - pos) * sizeof *kids);
    ck[pos] = c;
    kids[pos] = child;
    x->n++;
}

static rdx_node_t *
rdx_leaf(rdx_tree_t *t, const uint8_t *rest, size_t len, uintptr_t val)
{
    rdx_node_t *x = rdx_new(t, 0, rest, len);
    x->has_val = 1;
    x->val = val;
    return x;
}

static void
rdx_put(rdx_tree_t *t, const uint8_t *k, size_t len, uintptr_t val)
{
    rdx_node_t **slot = &t->root;
    size_t d = 0;
    for (;;) {
        rdx_node_t *x = *slot;
        if (!x) {
            *slot = rdx_leaf(t, k + d, len - d, val);
            t->n++;
            return;
        }
        const uint8_t *p = rdx_pfx(x);
        size_t lim = x->plen < len - d ? x->plen : len - d;
        size_t m = 0;
        while (m < lim && p[m] == k[d + m]) {
            m++;
        }
        if (m < x->plen) {
            /* Split the edge at m: a new parent holds p[0..m). */
            rdx_node_t *parent = rdx_new(t, 2, p, m);
            uint8_t ob = p[m];
            rdx_node_t *rest =
                rdx_reshape(t, x, x->cap, p + m + 1, x->plen - m - 1);
            rdx_add_child(parent, ob, rest);
            d += m;
            if (d == len) {
                parent->has_val = 1;
                parent->val = val;
            } else {
                rdx_add_child(parent, k[d],
                              rdx_leaf(t, k + d + 1, len - d - 1, val));
            }
            *slot = parent;
            t->n++;
            return;
        }
        d += x->plen;
        if (d == len) {
            t->n += !x->has_val;
            x->has_val = 1;
            x->val = val;
            return;
        }
        rdx_node_t **ch = rdx_child(x, k[d]);
        if (ch) {
            slot = ch;
            d++;
            continue;
        }
        if (x->cap != RDX_BIG && x->n == x->cap) {
            x = rdx_reshape(t, x, rdx_grow_cap(x->cap), rdx_pfx(x), x->plen);
            *slot = x;
        }
        rdx_add_child(x, k[d], rdx_leaf(t, k + d + 1, len - d - 1, val));
        t->n++;
        return;
    }
}

static void *
rdx_create(void)
{
    rdx_tree_t *t = calloc(1, sizeof *t);
    if (!t) {
        shp_die("out of memory");
    }
    t->bytes = sizeof *t;
    return t;
}

static void
rdx_free_node(rdx_tree_t *t, rdx_node_t *x)
{
    rdx_node_t **kids = rdx_kids(x);
    for (size_t i = 0; i < rdx_kid_slots(x->cap); i++) {
        if (i < x->n || x->cap == RDX_BIG) {
            if (kids[i]) {
                rdx_free_node(t, kids[i]);
            }
        }
    }
    rdx_release(t, x);
}

static void
rdx_destroy(void *s)
{
    rdx_tree_t *t = s;
    if (t->root) {
        rdx_free_node(t, t->root);
    }
    free(t->buf);
    free(t);
}

static void
rdx_insert(void *s, uint64_t key, uintptr_t val)
{
    uint8_t b[8];
    size_t len;
    const uint8_t *k = shp_key_bytes(key, b, &len);
    rdx_put(s, k, len, val);
}

static bool
rdx_find(void *s, uint64_t key, uintptr_t *out)
{
    uint8_t b[8];
    size_t len;
    const uint8_t *k = shp_key_bytes(key, b, &len);
    rdx_node_t *x = ((rdx_tree_t *)s)->root;
    size_t d = 0;
    while (x) {
        if (x->plen > len - d || memcmp(rdx_pfx(x), k + d, x->plen) != 0) {
            return false;
        }
        d += x->plen;
        if (d == len) {
            *out = x->val;
            return x->has_val;
        }
        rdx_node_t **ch = rdx_child(x, k[d]);
        if (!ch) {
            return false;
        }
        x = *ch;
        d++;
    }
    return false;
}

static size_t
rdx_count(void *s)
{
    return ((rdx_tree_t *)s)->n;
}

/* The ordered walk of @p x's subtree, the key so far in buf[0..d). Returns
 * false once a key reaches the fold's upper bound. */
static bool
rdx_walk(rdx_node_t *x, uint8_t *buf, size_t d, shp_fold_t *f)
{
    memcpy(buf + d, rdx_pfx(x), x->plen);
    d += x->plen;
    if (f->hi) {
        size_t m = d < f->hi_len ? d : f->hi_len;
        int c = memcmp(buf, f->hi, m);
        if (c > 0 || (c == 0 && d >= f->hi_len)) {
            return false; /* this subtree's keys are all >= hi */
        }
    }
    if (x->has_val) {
        shp_fold_bytes(f, buf, d, x->val);
    }
    rdx_node_t **kids = rdx_kids(x);
    if (x->cap == RDX_BIG) {
        for (unsigned c = 0; c < 256; c++) {
            if (kids[c]) {
                buf[d] = (uint8_t)c;
                if (!rdx_walk(kids[c], buf, d + 1, f)) {
                    return false;
                }
            }
        }
    } else {
        const uint8_t *ck = rdx_ckeys(x);
        for (unsigned i = 0; i < x->n; i++) {
            buf[d] = ck[i];
            if (!rdx_walk(kids[i], buf, d + 1, f)) {
                return false;
            }
        }
    }
    return true;
}

/* The walk from the lower bound: buf[0..d) equals lo[0..d), d <= lo_len. */
static bool
rdx_walk_from(rdx_node_t *x, uint8_t *buf, size_t d, const uint8_t *lo,
              size_t lo_len, shp_fold_t *f)
{
    const uint8_t *p = rdx_pfx(x);
    size_t m = x->plen < lo_len - d ? x->plen : lo_len - d;
    int c = memcmp(p, lo + d, m);
    if (c < 0) {
        return true; /* the whole subtree sorts below lo */
    }
    if (c > 0 || lo_len - d <= x->plen) {
        return rdx_walk(x, buf, d, f); /* the whole subtree is >= lo */
    }
    memcpy(buf + d, p, x->plen);
    d += x->plen;
    /* This node's own key is a proper prefix of lo: below it. */
    uint8_t lb = lo[d];
    rdx_node_t **kids = rdx_kids(x);
    if (x->cap == RDX_BIG) {
        for (unsigned b = lb; b < 256; b++) {
            if (kids[b]) {
                buf[d] = (uint8_t)b;
                bool more =
                    b == lb ? rdx_walk_from(kids[b], buf, d + 1, lo, lo_len, f)
                            : rdx_walk(kids[b], buf, d + 1, f);
                if (!more) {
                    return false;
                }
            }
        }
        return true;
    }
    const uint8_t *ck = rdx_ckeys(x);
    for (unsigned i = 0; i < x->n; i++) {
        if (ck[i] < lb) {
            continue;
        }
        buf[d] = ck[i];
        bool more = ck[i] == lb
                        ? rdx_walk_from(kids[i], buf, d + 1, lo, lo_len, f)
                        : rdx_walk(kids[i], buf, d + 1, f);
        if (!more) {
            return false;
        }
    }
    return true;
}

static void
rdx_set_buf(rdx_tree_t *t, size_t need)
{
    if (t->buf_cap < need) {
        free(t->buf);
        t->buf = malloc(need);
        if (!t->buf) {
            shp_die("out of memory");
        }
        t->buf_cap = need;
    }
}

static void
rdx_iter(void *s, shp_fold_t *f)
{
    rdx_tree_t *t = s;
    rdx_set_buf(t, g_shp_max_key_len + 1);
    if (t->root) {
        (void)rdx_walk(t->root, t->buf, 0, f);
    }
}

static void
rdx_prefix(void *s, const char *pfx, size_t plen, shp_fold_t *f)
{
    rdx_tree_t *t = s;
    rdx_set_buf(t, g_shp_max_key_len + plen + 1);
    const uint8_t *q = (const uint8_t *)pfx;
    rdx_node_t *x = t->root;
    size_t d = 0;
    while (x) {
        size_t m = x->plen < plen - d ? x->plen : plen - d;
        if (memcmp(rdx_pfx(x), q + d, m) != 0) {
            return;
        }
        if (plen - d <= x->plen) {
            memcpy(t->buf, q, d);
            (void)rdx_walk(x, t->buf, d, f);
            return;
        }
        d += x->plen;
        rdx_node_t **ch = rdx_child(x, q[d]);
        if (!ch) {
            return;
        }
        x = *ch;
        d++;
    }
}

static void
rdx_range(void *s, uint64_t lo, uint64_t hi, shp_fold_t *f)
{
    rdx_tree_t *t = s;
    rdx_set_buf(t, g_shp_max_key_len + 1);
    uint8_t lb[8];
    uint8_t hb[8];
    size_t lo_len;
    size_t hi_len;
    const uint8_t *lk = shp_key_bytes(lo, lb, &lo_len);
    f->hi = shp_key_bytes(hi, hb, &hi_len);
    f->hi_len = hi_len;
    if (t->root) {
        if (lo_len == 0) {
            (void)rdx_walk(t->root, t->buf, 0, f);
        } else {
            (void)rdx_walk_from(t->root, t->buf, 0, lk, lo_len, f);
        }
    }
    f->hi = NULL;
}

static size_t
rdx_bytes(void *s)
{
    return ((rdx_tree_t *)s)->bytes;
}

/* -------------------------------------------------------------------------- */
/*                           SHAPE: A SORTED ARRAY */
/* -------------------------------------------------------------------------- */

typedef struct sa_array {
    uint64_t *keys;
    uintptr_t *vals;
    size_t n, cap;
    size_t bytes;
} sa_array_t;

static void *
sa_create(void)
{
    sa_array_t *a = calloc(1, sizeof *a);
    if (!a) {
        shp_die("out of memory");
    }
    a->bytes = sizeof *a;
    return a;
}

static void
sa_destroy(void *s)
{
    sa_array_t *a = s;
    shp_free(&a->bytes, a->keys, a->cap * sizeof *a->keys);
    shp_free(&a->bytes, a->vals, a->cap * sizeof *a->vals);
    free(a);
}

/* The first index whose key is >= @p key. */
static size_t
sa_lower(const sa_array_t *a, uint64_t key)
{
    size_t lo = 0;
    size_t hi = a->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (shp_cmp(a->keys[mid], key) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static void
sa_reserve(sa_array_t *a, size_t cap)
{
    uint64_t *k = shp_alloc(&a->bytes, cap * sizeof *k);
    uintptr_t *v = shp_alloc(&a->bytes, cap * sizeof *v);
    if (a->n) {
        memcpy(k, a->keys, a->n * sizeof *k);
        memcpy(v, a->vals, a->n * sizeof *v);
    }
    shp_free(&a->bytes, a->keys, a->cap * sizeof *a->keys);
    shp_free(&a->bytes, a->vals, a->cap * sizeof *a->vals);
    a->keys = k;
    a->vals = v;
    a->cap = cap;
}

static void
sa_insert(void *s, uint64_t key, uintptr_t val)
{
    sa_array_t *a = s;
    size_t pos = a->n;
    if (a->n && shp_cmp(a->keys[a->n - 1], key) >= 0) {
        pos = sa_lower(a, key);
        if (shp_cmp(a->keys[pos], key) == 0) {
            a->vals[pos] = val;
            return;
        }
    }
    if (a->n == a->cap) {
        sa_reserve(a, a->cap ? 2 * a->cap : 16);
    }
    memmove(a->keys + pos + 1, a->keys + pos, (a->n - pos) * sizeof *a->keys);
    memmove(a->vals + pos + 1, a->vals + pos, (a->n - pos) * sizeof *a->vals);
    a->keys[pos] = key;
    a->vals[pos] = val;
    a->n++;
}

static bool
sa_find(void *s, uint64_t key, uintptr_t *out)
{
    sa_array_t *a = s;
    size_t pos = sa_lower(a, key);
    if (pos < a->n && shp_cmp(a->keys[pos], key) == 0) {
        *out = a->vals[pos];
        return true;
    }
    return false;
}

static size_t
sa_count(void *s)
{
    return ((sa_array_t *)s)->n;
}

static void
sa_iter(void *s, shp_fold_t *f)
{
    sa_array_t *a = s;
    for (size_t i = 0; i < a->n; i++) {
        shp_fold_word(f, a->keys[i], a->vals[i]);
    }
}

static void
sa_prefix(void *s, const char *pfx, size_t plen, shp_fold_t *f)
{
    sa_array_t *a = s;
    for (size_t i = sa_lower(a, (uint64_t)(uintptr_t)pfx);
         i < a->n && shp_has_prefix(a->keys[i], pfx, plen); i++) {
        shp_fold_word(f, a->keys[i], a->vals[i]);
    }
}

static void
sa_range(void *s, uint64_t lo, uint64_t hi, shp_fold_t *f)
{
    sa_array_t *a = s;
    for (size_t i = sa_lower(a, lo); i < a->n && shp_cmp(a->keys[i], hi) < 0;
         i++) {
        shp_fold_word(f, a->keys[i], a->vals[i]);
    }
}

static size_t
sa_bytes(void *s)
{
    return ((sa_array_t *)s)->bytes;
}

/* -------------------------------------------------------------------------- */
/*                             SHAPE: A B+-TREE */
/* -------------------------------------------------------------------------- */

/* Fanout 32: a leaf holds up to 32 keys (one slot of slack before a split),
 * an inner node up to 32 separators. Child i of an inner node holds the
 * keys below separator i; child i+1 those at or above it. */
#define BT_F 32

typedef struct bt_node {
    uint32_t n;
    uint32_t leaf;
} bt_node_t;

typedef struct bt_leaf {
    bt_node_t h;
    struct bt_leaf *next;
    uint64_t keys[BT_F + 1];
    uintptr_t vals[BT_F + 1];
} bt_leaf_t;

typedef struct bt_inner {
    bt_node_t h;
    uint64_t keys[BT_F + 1];
    bt_node_t *kids[BT_F + 2];
} bt_inner_t;

typedef struct bt_tree {
    bt_node_t *root;
    size_t n;
    size_t bytes;
} bt_tree_t;

static void *
bt_create(void)
{
    bt_tree_t *t = calloc(1, sizeof *t);
    if (!t) {
        shp_die("out of memory");
    }
    t->bytes = sizeof *t;
    return t;
}

static void
bt_free_node(bt_tree_t *t, bt_node_t *x)
{
    if (x->leaf) {
        shp_free(&t->bytes, x, sizeof(bt_leaf_t));
        return;
    }
    bt_inner_t *in = (bt_inner_t *)x;
    for (uint32_t i = 0; i <= in->h.n; i++) {
        bt_free_node(t, in->kids[i]);
    }
    shp_free(&t->bytes, x, sizeof(bt_inner_t));
}

static void
bt_destroy(void *s)
{
    bt_tree_t *t = s;
    if (t->root) {
        bt_free_node(t, t->root);
    }
    free(t);
}

/* The first of @p n keys >= @p key. */
static inline uint32_t
bt_lower(const uint64_t *keys, uint32_t n, uint64_t key)
{
    uint32_t lo = 0;
    uint32_t hi = n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (shp_cmp(keys[mid], key) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* The child of @p in whose range holds @p key: the count of separators
 * <= key. */
static inline uint32_t
bt_child_index(const bt_inner_t *in, uint64_t key)
{
    uint32_t lo = 0;
    uint32_t hi = in->h.n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (shp_cmp(in->keys[mid], key) <= 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* Inserts below @p x; on a split returns the new right sibling and its
 * separator in *@p sep, else NULL. */
static bt_node_t *
bt_put(bt_tree_t *t, bt_node_t *x, uint64_t key, uintptr_t val, uint64_t *sep)
{
    if (x->leaf) {
        bt_leaf_t *lf = (bt_leaf_t *)x;
        uint32_t pos = bt_lower(lf->keys, lf->h.n, key);
        if (pos < lf->h.n && shp_cmp(lf->keys[pos], key) == 0) {
            lf->vals[pos] = val;
            return NULL;
        }
        memmove(lf->keys + pos + 1, lf->keys + pos,
                (lf->h.n - pos) * sizeof *lf->keys);
        memmove(lf->vals + pos + 1, lf->vals + pos,
                (lf->h.n - pos) * sizeof *lf->vals);
        lf->keys[pos] = key;
        lf->vals[pos] = val;
        lf->h.n++;
        t->n++;
        if (lf->h.n <= BT_F) {
            return NULL;
        }
        bt_leaf_t *r = shp_zalloc(&t->bytes, sizeof *r);
        r->h.leaf = 1;
        uint32_t keep = lf->h.n / 2;
        r->h.n = lf->h.n - keep;
        memcpy(r->keys, lf->keys + keep, r->h.n * sizeof *r->keys);
        memcpy(r->vals, lf->vals + keep, r->h.n * sizeof *r->vals);
        lf->h.n = keep;
        r->next = lf->next;
        lf->next = r;
        *sep = r->keys[0];
        return &r->h;
    }
    bt_inner_t *in = (bt_inner_t *)x;
    uint32_t ci = bt_child_index(in, key);
    uint64_t csep;
    bt_node_t *right = bt_put(t, in->kids[ci], key, val, &csep);
    if (!right) {
        return NULL;
    }
    memmove(in->keys + ci + 1, in->keys + ci,
            (in->h.n - ci) * sizeof *in->keys);
    memmove((void *)(in->kids + ci + 2), (const void *)(in->kids + ci + 1),
            (in->h.n - ci) * sizeof *in->kids);
    in->keys[ci] = csep;
    in->kids[ci + 1] = right;
    in->h.n++;
    if (in->h.n <= BT_F) {
        return NULL;
    }
    bt_inner_t *r = shp_zalloc(&t->bytes, sizeof *r);
    uint32_t mid = in->h.n / 2;
    *sep = in->keys[mid];
    r->h.n = in->h.n - mid - 1;
    memcpy(r->keys, in->keys + mid + 1, r->h.n * sizeof *r->keys);
    memcpy((void *)r->kids, (const void *)(in->kids + mid + 1),
           (r->h.n + 1) * sizeof *r->kids);
    in->h.n = mid;
    return &r->h;
}

static void
bt_insert(void *s, uint64_t key, uintptr_t val)
{
    bt_tree_t *t = s;
    if (!t->root) {
        bt_leaf_t *lf = shp_zalloc(&t->bytes, sizeof *lf);
        lf->h.leaf = 1;
        t->root = &lf->h;
    }
    uint64_t sep;
    bt_node_t *right = bt_put(t, t->root, key, val, &sep);
    if (right) {
        bt_inner_t *top = shp_zalloc(&t->bytes, sizeof *top);
        top->h.n = 1;
        top->keys[0] = sep;
        top->kids[0] = t->root;
        top->kids[1] = right;
        t->root = &top->h;
    }
}

/* The leaf whose range holds @p key. */
static bt_leaf_t *
bt_leaf_for(const bt_tree_t *t, uint64_t key)
{
    bt_node_t *x = t->root;
    if (!x) {
        return NULL;
    }
    while (!x->leaf) {
        bt_inner_t *in = (bt_inner_t *)x;
        x = in->kids[bt_child_index(in, key)];
    }
    return (bt_leaf_t *)x;
}

static bool
bt_find(void *s, uint64_t key, uintptr_t *out)
{
    bt_leaf_t *lf = bt_leaf_for(s, key);
    if (!lf) {
        return false;
    }
    uint32_t pos = bt_lower(lf->keys, lf->h.n, key);
    if (pos < lf->h.n && shp_cmp(lf->keys[pos], key) == 0) {
        *out = lf->vals[pos];
        return true;
    }
    return false;
}

static size_t
bt_count(void *s)
{
    return ((bt_tree_t *)s)->n;
}

static void
bt_iter(void *s, shp_fold_t *f)
{
    bt_tree_t *t = s;
    bt_node_t *x = t->root;
    if (!x) {
        return;
    }
    while (!x->leaf) {
        x = ((bt_inner_t *)x)->kids[0];
    }
    for (bt_leaf_t *lf = (bt_leaf_t *)x; lf; lf = lf->next) {
        for (uint32_t i = 0; i < lf->h.n; i++) {
            shp_fold_word(f, lf->keys[i], lf->vals[i]);
        }
    }
}

/* Folds the keys from @p lo on while @p more says so. */
static void
bt_scan(bt_tree_t *t, uint64_t lo, bool (*more)(uint64_t, const void *),
        const void *ctx, shp_fold_t *f)
{
    bt_leaf_t *lf = bt_leaf_for(t, lo);
    if (!lf) {
        return;
    }
    uint32_t i = bt_lower(lf->keys, lf->h.n, lo);
    for (; lf; lf = lf->next, i = 0) {
        for (; i < lf->h.n; i++) {
            if (!more(lf->keys[i], ctx)) {
                return;
            }
            shp_fold_word(f, lf->keys[i], lf->vals[i]);
        }
    }
}

typedef struct shp_pfx {
    const char *p;
    size_t len;
} shp_pfx_t;

static bool
shp_more_prefix(uint64_t key, const void *ctx)
{
    const shp_pfx_t *q = ctx;
    return shp_has_prefix(key, q->p, q->len);
}

static bool
shp_more_below(uint64_t key, const void *ctx)
{
    return shp_cmp(key, *(const uint64_t *)ctx) < 0;
}

static void
bt_prefix(void *s, const char *pfx, size_t plen, shp_fold_t *f)
{
    shp_pfx_t q = {pfx, plen};
    bt_scan(s, (uint64_t)(uintptr_t)pfx, shp_more_prefix, &q, f);
}

static void
bt_range(void *s, uint64_t lo, uint64_t hi, shp_fold_t *f)
{
    bt_scan(s, lo, shp_more_below, &hi, f);
}

static size_t
bt_bytes(void *s)
{
    return ((bt_tree_t *)s)->bytes;
}

/* -------------------------------------------------------------------------- */
/*                SHAPE: A HASH TABLE PLUS A SORTED INDEX ON DEMAND */
/* -------------------------------------------------------------------------- */

/* Key word 0 marks an empty slot (no key set holds it). */
typedef struct hs_slot {
    uint64_t hash;
    uint64_t key;
    uintptr_t val;
} hs_slot_t;

typedef struct hs_table {
    hs_slot_t *slots;
    size_t cap, n;
    uint32_t *index; /* slot numbers in key order, or NULL (stale) */
    size_t bytes;
} hs_table_t;

static void *
hs_create(void)
{
    hs_table_t *h = calloc(1, sizeof *h);
    if (!h) {
        shp_die("out of memory");
    }
    h->bytes = sizeof *h;
    return h;
}

static void
hs_drop_index(hs_table_t *h)
{
    shp_free(&h->bytes, h->index, h->n * sizeof *h->index);
    h->index = NULL;
}

static void
hs_destroy(void *s)
{
    hs_table_t *h = s;
    hs_drop_index(h);
    shp_free(&h->bytes, h->slots, h->cap * sizeof *h->slots);
    free(h);
}

static hs_slot_t *
hs_probe(hs_slot_t *slots, size_t cap, uint64_t hash, uint64_t key)
{
    size_t mask = cap - 1;
    for (size_t i = (size_t)hash & mask;; i = (i + 1) & mask) {
        hs_slot_t *sl = &slots[i];
        if (sl->key == 0 || (sl->hash == hash &&
                             (sl->key == key || shp_cmp(sl->key, key) == 0))) {
            return sl;
        }
    }
}

static void
hs_grow(hs_table_t *h)
{
    size_t cap = h->cap ? 2 * h->cap : 16;
    hs_slot_t *slots = shp_zalloc(&h->bytes, cap * sizeof *slots);
    for (size_t i = 0; i < h->cap; i++) {
        hs_slot_t *sl = &h->slots[i];
        if (sl->key) {
            *hs_probe(slots, cap, sl->hash, sl->key) = *sl;
        }
    }
    shp_free(&h->bytes, h->slots, h->cap * sizeof *h->slots);
    h->slots = slots;
    h->cap = cap;
}

/* Inserts or replaces; returns whether the key was new. */
static bool
hs_put(hs_table_t *h, uint64_t key, uintptr_t val)
{
    hs_drop_index(h);
    if ((h->n + 1) * 3 > h->cap * 2) {
        hs_grow(h);
    }
    uint64_t hash = shp_hash(key);
    hs_slot_t *sl = hs_probe(h->slots, h->cap, hash, key);
    bool fresh = sl->key == 0;
    if (fresh) {
        sl->hash = hash;
        sl->key = key;
        h->n++;
    }
    sl->val = val;
    return fresh;
}

static void
hs_insert(void *s, uint64_t key, uintptr_t val)
{
    (void)hs_put(s, key, val);
}

static bool
hs_find(void *s, uint64_t key, uintptr_t *out)
{
    hs_table_t *h = s;
    if (!h->cap) {
        return false;
    }
    hs_slot_t *sl = hs_probe(h->slots, h->cap, shp_hash(key), key);
    if (sl->key == 0) {
        return false;
    }
    *out = sl->val;
    return true;
}

static size_t
hs_count(void *s)
{
    return ((hs_table_t *)s)->n;
}

static const hs_slot_t *g_hs_sort_slots; /* qsort has no context */

static int
hs_index_cmp(const void *a, const void *b)
{
    return shp_cmp(g_hs_sort_slots[*(const uint32_t *)a].key,
                   g_hs_sort_slots[*(const uint32_t *)b].key);
}

static void
hs_build_index(hs_table_t *h)
{
    hs_drop_index(h);
    h->index = shp_alloc(&h->bytes, h->n * sizeof *h->index);
    size_t j = 0;
    for (size_t i = 0; i < h->cap; i++) {
        if (h->slots[i].key) {
            h->index[j++] = (uint32_t)i;
        }
    }
    g_hs_sort_slots = h->slots;
    qsort(h->index, h->n, sizeof *h->index, hs_index_cmp);
}

static hs_table_t *
hs_ordered(void *s)
{
    hs_table_t *h = s;
    if (!h->index && h->n) {
        hs_build_index(h);
    }
    return h;
}

static size_t
hs_lower(const hs_table_t *h, uint64_t key)
{
    size_t lo = 0;
    size_t hi = h->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (shp_cmp(h->slots[h->index[mid]].key, key) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static void
hs_iter(void *s, shp_fold_t *f)
{
    hs_table_t *h = hs_ordered(s);
    for (size_t i = 0; i < h->n; i++) {
        const hs_slot_t *sl = &h->slots[h->index[i]];
        shp_fold_word(f, sl->key, sl->val);
    }
}

static void
hs_prefix(void *s, const char *pfx, size_t plen, shp_fold_t *f)
{
    hs_table_t *h = hs_ordered(s);
    for (size_t i = h->n ? hs_lower(h, (uint64_t)(uintptr_t)pfx) : 0; i < h->n;
         i++) {
        const hs_slot_t *sl = &h->slots[h->index[i]];
        if (!shp_has_prefix(sl->key, pfx, plen)) {
            break;
        }
        shp_fold_word(f, sl->key, sl->val);
    }
}

static void
hs_range(void *s, uint64_t lo, uint64_t hi, shp_fold_t *f)
{
    hs_table_t *h = hs_ordered(s);
    for (size_t i = h->n ? hs_lower(h, lo) : 0; i < h->n; i++) {
        const hs_slot_t *sl = &h->slots[h->index[i]];
        if (shp_cmp(sl->key, hi) >= 0) {
            break;
        }
        shp_fold_word(f, sl->key, sl->val);
    }
}

static size_t
hs_bytes(void *s)
{
    return ((hs_table_t *)s)->bytes;
}

void
shp_hash_build_index(void *table)
{
    hs_build_index(table);
}

/* -------------------------------------------------------------------------- */
/*                                THE RECORDS */
/* -------------------------------------------------------------------------- */

const shp_shape_t shp_radix_shape = {
    "radix",  "radix",   rdx_create, rdx_destroy, rdx_insert, NULL,
    rdx_find, rdx_count, rdx_iter,   rdx_prefix,  rdx_range,  rdx_bytes};
const shp_shape_t shp_sorted_shape = {
    "sorted-array", "sorted", sa_create, sa_destroy, sa_insert, NULL,
    sa_find,        sa_count, sa_iter,   sa_prefix,  sa_range,  sa_bytes};
const shp_shape_t shp_btree_shape = {
    "btree", "btree",  bt_create, bt_destroy, bt_insert, NULL,
    bt_find, bt_count, bt_iter,   bt_prefix,  bt_range,  bt_bytes};
const shp_shape_t shp_hash_shape = {
    "hash+sort", "hash",   hs_create, hs_destroy, hs_insert, NULL,
    hs_find,     hs_count, hs_iter,   hs_prefix,  hs_range,  hs_bytes};
