/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_dense.inc: THE DENSE OPS of ptrie.c (included once, by ptrie.c), the
 * ones a `shared List` rides on: velo_ptrie_append, _append_many, _last,
 * _at, _store_at, _update_at and _pop, and the slice walk
 * velo_ptrie_walk_slice. A dense trie holds the keys 0..n-1; each op reads its
 * index off the one snapshot it reads or commits on (pt_last, the derived
 * keys).
 *
 * Needs from the parent, before the include: <stdatomic.h>, <stdbool.h>,
 * <stdint.h>; the model and root-word helpers (pt_root_node, PT_KB); the
 * descent (pt_descend, pt_path_t); pt_last, pt_derive_found, pt_op_t and
 * pt_commit_op (ptrie_commit.inc); the public attempt API (append_many); for
 * velo_ptrie_walk_slice, the node readers (pt_node_*, pt_leaf_branch,
 * pt_entry_value, pt_inline_value), pt_entry_fn and WIDTH / MAX_LEVELS.
 */

#ifndef VELO_PTRIE_C_DENSE
#error "include only from ptrie.c"
#endif

int
velo_ptrie_append(velo_ptrie_t *trie, uintptr_t value, uint64_t *index)
{
    if (!trie || trie->model.keyed || PT_KB) {
        return -1;
    }
    uint64_t at = 0;
    pt_op_t op = {.kind = PT_WRITE_STORE,
                  .value = (word_t)value,
                  .derive = PT_DERIVE_APPEND,
                  .out_key = &at};
    int rc = pt_commit_op(trie, 0, &op);
    if (rc == 1 && index) {
        *index = at;
    }
    return rc == 1 ? 0 : -1;
}

int
velo_ptrie_append_many(velo_ptrie_t *trie, const uintptr_t *values, size_t n)
{
    /* The attempt's append buffer counts in uint32_t and doubles. */
    if (!trie || trie->model.keyed || PT_KB || (n > 0 && !values) ||
        n > (size_t)INT32_MAX) {
        return -1;
    }
    if (n == 0) {
        return 0;
    }
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
    if (!a) {
        return -1;
    }
    /* Deferred appends read nothing, so a lost CAS rebases: only a gated
     * root conflicts, and the re-run takes the gate. */
    int rc = VELO_PTRIE_CONFLICT;
    while (rc == VELO_PTRIE_CONFLICT) {
        if (velo_ptrie_attempt_begin(a) != 0) {
            rc = -1;
            break;
        }
        for (size_t i = 0; i < n; i++) {
            if (velo_ptrie_attempt_append(a, values[i]) != 0) {
                velo_ptrie_attempt_abort(a);
                velo_ptrie_attempt_destroy(a);
                return -1;
            }
        }
        rc = velo_ptrie_attempt_commit(a);
    }
    velo_ptrie_attempt_destroy(a);
    return rc == VELO_PTRIE_COMMITTED ? 0 : -1;
}

bool
velo_ptrie_last(const velo_ptrie_t *trie, uint64_t *key, uintptr_t *value)
{
    if (!trie || trie->model.keyed || PT_KB) {
        return false;
    }
    uintptr_t root = atomic_load_explicit(&trie->root, memory_order_acquire);
    uint64_t k = 0;
    word_t v = 0;
    if (!pt_last(&trie->model, pt_root_node(root), &k, &v)) {
        return false;
    }
    *key = k;
    *value = (uintptr_t)v;
    return true;
}

/* The key a dense trie's @p index names in the snapshot whose last key is
 * @p last (@p any: it is not empty), a negative index counting back from
 * the end: false when out of range. */
static bool
pt_dense_key(bool any, uint64_t last, int64_t index, uint64_t *key)
{
    if (index >= 0) {
        *key = (uint64_t)index;
        return any && (uint64_t)index <= last;
    }
    pt_op_t back = {.derive = PT_DERIVE_BACK,
                    .back = (uint64_t)0 - (uint64_t)index}; /* INT64_MIN too */
    return pt_derive_found(&back, any, last, key);
}

bool
velo_ptrie_at(const velo_ptrie_t *trie, int64_t index, uintptr_t *value)
{
    if (!trie || trie->model.keyed || PT_KB) {
        return false;
    }
    velo_ptrie_node_t *root =
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_acquire));
    uint64_t last = 0;
    word_t v = 0;
    uint64_t key = 0;
    bool any = pt_last(&trie->model, root, &last, &v);
    if (!pt_dense_key(any, last, index, &key)) {
        return false;
    }
    if (key == last) {
        *value = (uintptr_t)v;
        return true;
    }
    pt_path_t path;
    pt_descend(&trie->model, root, key, &path);
    if (path.end != PT_END_PRESENT) {
        return false; /* a hole: not a dense trie */
    }
    *value = (uintptr_t)path.value;
    return true;
}

/* store_at's callback: replace a present value, never insert one. */
typedef struct {
    uintptr_t value;
    bool hit;
} pt_store_at_t;

static bool
pt_store_at_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    (void)old;
    pt_store_at_t *at = ctx;
    at->hit = present;
    *out = at->value;
    return present;
}

int
velo_ptrie_store_at(velo_ptrie_t *trie, int64_t index, uintptr_t value)
{
    if (!trie || trie->model.keyed || PT_KB) {
        return -1;
    }
    pt_store_at_t at = {.value = value, .hit = false};
    bool found = true;
    pt_op_t op = {.kind = PT_WRITE_STORE, .fn = pt_store_at_fn, .ctx = &at};
    if (index < 0) {
        op.derive = PT_DERIVE_BACK;
        op.back = (uint64_t)0 - (uint64_t)index;
        op.out_found = &found;
    }
    int rc = pt_commit_op(trie, index < 0 ? 0 : (uint64_t)index, &op);
    if (rc != 0) {
        return rc;
    }
    /* Declined, or the index already held @p value: the deciding run's
     * answer (a later round's derive may have found no key at all). */
    return found && at.hit ? 1 : 0;
}

/* update_at's callback: the caller's, run on a present element only. */
typedef struct {
    velo_ptrie_update_fn fn;
    void *ctx;
    bool hit;
} pt_update_at_t;

static bool
pt_update_at_fn(uintptr_t old, bool present, void *ctx, uintptr_t *out)
{
    pt_update_at_t *at = ctx;
    at->hit = present;
    return present && at->fn(old, true, at->ctx, out);
}

int
velo_ptrie_update_at(velo_ptrie_t *trie, int64_t index, velo_ptrie_update_fn fn,
                     void *ctx)
{
    if (!trie || !fn || trie->model.keyed || PT_KB) {
        return -1;
    }
    pt_update_at_t at = {.fn = fn, .ctx = ctx, .hit = false};
    bool found = true;
    pt_op_t op = {.kind = PT_WRITE_STORE, .fn = pt_update_at_fn, .ctx = &at};
    if (index < 0) {
        op.derive = PT_DERIVE_BACK;
        op.back = (uint64_t)0 - (uint64_t)index;
        op.out_found = &found;
    }
    int rc = pt_commit_op(trie, index < 0 ? 0 : (uint64_t)index, &op);
    if (rc < 0) {
        return rc;
    }
    /* The deciding run's answer, as store_at's. */
    return found && at.hit ? 1 : 0;
}

int
velo_ptrie_pop(velo_ptrie_t *trie, uintptr_t *value)
{
    if (!trie || trie->model.keyed || PT_KB) {
        return -1;
    }
    uint64_t at = 0;
    word_t v = 0;
    pt_op_t op = {.kind = PT_WRITE_REMOVE,
                  .derive = PT_DERIVE_POP,
                  .out_key = &at,
                  .out_value = value ? &v : NULL};
    int rc = pt_commit_op(trie, 0, &op);
    if (rc == 1 && value) {
        *value = (uintptr_t)v;
    }
    return rc;
}

/* pt_each over a PLAIN trie, skipping every subtree whose greatest possible
 * key is below @p lo (a key is its path). A key below @p lo inside a visited
 * node is skipped one entry at a time. */
static bool
pt_each_from(const pt_model_t *m, const velo_ptrie_node_t *node, unsigned bit,
             uint64_t acc, uint64_t lo, pt_entry_fn fn, void *ctx)
{
    unsigned plen = pt_node_prefix_len(node);
    unsigned levels = pt_node_branch_levels(node);
    if (plen > 0) {
        acc = (acc << (plen * WIDTH)) | pt_node_prefix(node);
    }
    unsigned child_level = bit + plen + levels;
    bool deepest = child_level == MAX_LEVELS;
    pt_shape_t shape = pt_node_shape(m, node, deepest);
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits != 0; bits &= bits - 1) {
        unsigned index = velo_bit_ctz64((uint64_t)bits);
        uint64_t path = (acc << (levels * WIDTH)) | index;
        bool more = true;
        if (deepest) {
            if (path < lo) {
                continue;
            }
            const word_t *entries;
            unsigned n;
            (void)pt_leaf_branch(node, shape, index, &entries, &n);
            for (unsigned i = 0; i < n && more; i++) {
                const word_t *e = entries + (size_t)i * shape.entry_words;
                more = fn(path, pt_entry_value(m, e), ctx);
            }
        } else if (pt_node_is_inline(node, index)) {
            const word_t *e = pt_node_inline_entry(node, index);
            if ((uint64_t)e[0] >= lo) {
                more = fn((uint64_t)e[0], pt_inline_value(m, e), ctx);
            }
        } else {
            unsigned below = (MAX_LEVELS - child_level) * WIDTH;
            if (below < 64 &&
                ((path << below) | ((UINT64_C(1) << below) - 1)) < lo) {
                continue; /* every key below this child is under @p lo */
            }
            more = pt_each_from(
                m, (const velo_ptrie_node_t *)pt_node_get_child(node, index),
                child_level, path, lo, fn, ctx);
        }
        if (!more) {
            return false;
        }
    }
    return true;
}

/* The slice window [*lo, *hi) of a dense trie holding @p len entries (a
 * length that fits int64_t: a List cannot hold 2^63 entries). */
static void
pt_slice_window(uint64_t len, bool has_lo, int64_t lo, bool has_hi, int64_t hi,
                uint64_t *out_lo, uint64_t *out_hi)
{
    int64_t n = (int64_t)len;
    int64_t a = has_lo ? lo : 0;
    int64_t b = has_hi ? hi : n;
    if (a < 0) {
        a = a + n < 0 ? 0 : a + n;
    } else if (a > n) {
        a = n;
    }
    if (b < 0) {
        b = b + n < 0 ? 0 : b + n;
    } else if (b > n) {
        b = n;
    }
    *out_lo = (uint64_t)a;
    *out_hi = (uint64_t)(b < a ? a : b);
}

typedef struct pt_range {
    velo_ptrie_walk_fn fn;
    void *ctx;
    uint64_t hi;
    bool stopped;
} pt_range_t;

static bool
pt_range_visit(uint64_t key, word_t value, void *ctx)
{
    pt_range_t *r = ctx;
    if (key >= r->hi) {
        return false;
    }
    if (!r->fn(key, (uintptr_t)value, r->ctx)) {
        r->stopped = true;
        return false;
    }
    return true;
}

int
velo_ptrie_walk_slice(const velo_ptrie_t *trie, bool has_lo, int64_t lo,
                      bool has_hi, int64_t hi, velo_ptrie_walk_fn fn, void *ctx)
{
    if (!trie || !fn || trie->model.keyed || PT_KB) {
        return -1;
    }
    /* One root load serves the length and the walk. */
    uintptr_t word = atomic_load_explicit(&trie->root, memory_order_acquire);
    velo_ptrie_node_t *root = pt_root_node(word);
    uint64_t len = 0;
    if (root != NULL) {
        uint64_t last = 0;
        word_t value = 0;
        if (pt_last(&trie->model, root, &last, &value)) {
            len = last + 1;
        }
    }
    uint64_t from = 0;
    uint64_t to = 0;
    pt_slice_window(len, has_lo, lo, has_hi, hi, &from, &to);
    if (from >= to) {
        return 0;
    }
    pt_range_t r = {fn, ctx, to, false};
    (void)pt_each_from(&trie->model, root, 0, 0, from, pt_range_visit, &r);
    return r.stopped ? 1 : 0;
}
