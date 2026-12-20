/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_kbucket.inc: ptrie.c's K-BUCKET LEAVES (a study build only,
 * -DVELO_PTRIE_KB=K; included once, at the end of ptrie.c). The bucket block
 * and its reader are the node seam's (ptrie_node.inc); here are the walks
 * that meet a bucket (destroy, enumeration, a bulk build's displacement) and
 * the writes that rebuild one subtree from its sorted entries (pt_kb_build),
 * which keep the shape canonical (docs/ptrie/README.md "K-bucket leaves").
 */
#ifndef VELO_PTRIE_C_FRAGMENT
#error "include ptrie_kbucket.inc only from ptrie.c"
#endif
#if !PT_KB
#error "ptrie_kbucket.inc is part of a VELO_PTRIE_KB build only"
#endif

/* Destroy the live subtree behind child word @p w at level @p level. */
static void
pt_kb_destroy_word(const pt_model_t *m, word_t w, unsigned level)
{
    if (pt_kb_is(w)) {
        const pt_bucket_t *b = pt_kb_of(w);
        if (m->holds_values) {
            for (unsigned i = 0; i < pt_kb_len(b); i++) {
                m->value_ops.release(m->ctx, (uintptr_t)pt_kb_value(b, i));
            }
        }
        pt_block_destroy((void *)((pt_block_t)b | PT_BLK_BUCKET));
        return;
    }
    velo_ptrie_node_t *node = (velo_ptrie_node_t *)w;
    unsigned child_level =
        level + pt_node_prefix_len(node) + pt_node_branch_levels(node);
    if (child_level < MAX_LEVELS) {
        unsigned nch = pt_node_node_count(node);
        for (unsigned i = 0; i < nch; i++) {
            pt_kb_destroy_word(m, pt_node_child_at(node, i), child_level);
        }
    }
    pt_free_visit(node, level, (void *)m);
}

/* ---- K-bucket subtree rebuilds ---- */

/* A subtree's entries, sorted by path; room for K+1 keys plus a new one. */
typedef struct {
    uint64_t paths[PT_KB + 2];
    word_t values[PT_KB + 2];
    unsigned n;
} pt_kb_list_t;

/* The path bits of levels [start, start + count) holding @p v. */
static inline uint64_t
pt_key_put(uint64_t v, unsigned start_level, unsigned count)
{
    if (count == 0) {
        return 0;
    }
    int lo = (int)VIRT_BITS - (int)((start_level + count) * WIDTH);
    return lo >= 0 ? v << lo : v >> (-lo);
}

static size_t pt_kb_count_node(const pt_model_t *m,
                               const velo_ptrie_node_t *node, unsigned bit,
                               size_t limit);

/* Keys of the subtree behind child word @p w (at level @p level), counted
 * up to @p limit. */
static size_t
pt_kb_count_word(const pt_model_t *m, word_t w, unsigned level, size_t limit)
{
    if (pt_kb_is(w)) {
        return pt_kb_len(pt_kb_of(w));
    }
    return pt_kb_count_node(m, (const velo_ptrie_node_t *)w, level, limit);
}

static size_t
pt_kb_count_node(const pt_model_t *m, const velo_ptrie_node_t *node,
                 unsigned bit, size_t limit)
{
    unsigned child_level =
        bit + pt_node_prefix_len(node) + pt_node_branch_levels(node);
    if (child_level >= MAX_LEVELS) {
        return pt_node_child_count(node);
    }
    size_t c = pt_node_inline_count(node);
    unsigned nch = pt_node_node_count(node);
    for (unsigned i = 0; i < nch && c < limit; i++) {
        c += pt_kb_count_word(m, pt_node_child_at(node, i), child_level,
                              limit - c);
    }
    return c;
}

static void pt_kb_gather_node(const pt_model_t *m,
                              const velo_ptrie_node_t *node, unsigned bit,
                              uint64_t hi, pt_kb_list_t *l, pt_build_t *out);

static void
pt_kb_push(pt_kb_list_t *l, uint64_t path, word_t value)
{
    assert(l->n < PT_KB + 2);
    l->paths[l->n] = path;
    l->values[l->n] = value;
    l->n++;
}

/* Every entry of the subtree behind child word @p w at level @p level, whose
 * levels above are @p hi, into @p l; each of its blocks displaced. */
static void
pt_kb_gather_word(const pt_model_t *m, word_t w, unsigned level, uint64_t hi,
                  pt_kb_list_t *l, pt_build_t *out)
{
    if (pt_kb_is(w)) {
        const pt_bucket_t *b = pt_kb_of(w);
        for (unsigned i = 0; i < pt_kb_len(b); i++) {
            pt_kb_push(l, hi | pt_kb_suffix(b, i), pt_kb_value(b, i));
        }
        pt_displace(out, (pt_block_t)b | PT_BLK_BUCKET);
        return;
    }
    pt_kb_gather_node(m, (const velo_ptrie_node_t *)w, level, hi, l, out);
}

static void
pt_kb_gather_node(const pt_model_t *m, const velo_ptrie_node_t *node,
                  unsigned bit, uint64_t hi, pt_kb_list_t *l, pt_build_t *out)
{
    unsigned plen = pt_node_prefix_len(node);
    hi |= pt_key_put(pt_node_prefix(node), bit, plen);
    unsigned lvl = bit + plen;
    bool deepest = pt_node_deepest(node, bit);
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits; bits &= bits - 1) {
        unsigned idx = velo_bit_ctz64((uint64_t)bits);
        uint64_t h2 = hi | pt_key_put(idx, lvl, 1);
        if (deepest) {
            pt_kb_push(l, h2, pt_leaf_value_at(m, node, idx));
        } else if (pt_node_is_inline(node, idx)) {
            const word_t *e = pt_node_inline_entry(node, idx);
            pt_kb_push(l, (uint64_t)e[0], pt_inline_value(m, e));
        } else {
            pt_kb_gather_word(m, pt_node_get_child(node, idx), lvl + 1, h2, l,
                              out);
        }
    }
    pt_displace(out, pt_node_block(m, node, deepest));
}

/* The canonical subtree at level @p level of the sorted entries
 * [@p from, @p to) of @p l, into *@p sub. False on allocation failure. */
static bool
pt_kb_make(pt_chunk_t *chunk, unsigned level, const pt_kb_list_t *l,
           unsigned from, unsigned to, pt_sub_t *sub)
{
    const pt_model_t *m = chunk->model;
    unsigned n = to - from;
    assert(n >= 1);
    if (n == 1) {
        sub->kind = PT_SUB_ENTRY;
        sub->entry[0] = (word_t)l->paths[from];
        sub->entry[1] = m->keys_only ? 0 : l->values[from];
        return true;
    }
    uint64_t p0 = l->paths[from];
    uint64_t pl = l->paths[to - 1];
    unsigned d = (VIRT_BITS - 1 - pt_msb64(p0 ^ pl)) / WIDTH;
    assert(d >= level && d < MAX_LEVELS);
    unsigned plen = d - level;
    uint64_t prefix = pt_key_chunk(p0, level, plen);
    sub->kind = PT_SUB_NODE;
    if (d == MAX_LEVELS - 1) {
        unsigned idx[PT_KB + 2];
        for (unsigned i = 0; i < n; i++) {
            idx[i] = (unsigned)pt_key_chunk(l->paths[from + i], d, 1);
        }
        velo_ptrie_node_t *leaf =
            pt_kb_leaf(chunk, plen, prefix, idx, l->values + from, n);
        sub->node = (word_t)leaf;
        return leaf != NULL;
    }
    if (n <= PT_KB) {
        pt_bucket_t *b = pt_kb_alloc(chunk, pt_kb_fixed(level), l->paths + from,
                                     l->values + from, n);
        sub->node = (word_t)b | PT_KB_CHILD;
        return b != NULL;
    }
    unsigned idx[PT_KB + 2];
    pt_sub_t subs[PT_KB + 2];
    unsigned g = 0;
    for (unsigned i = from; i < to;) {
        unsigned ix = (unsigned)pt_key_chunk(l->paths[i], d, 1);
        unsigned j = i + 1;
        while (j < to && (unsigned)pt_key_chunk(l->paths[j], d, 1) == ix) {
            j++;
        }
        idx[g] = ix;
        if (!pt_kb_make(chunk, d + 1, l, i, j, &subs[g])) {
            return false;
        }
        g++;
        i = j;
    }
    velo_ptrie_node_t *node = pt_kb_inode(chunk, plen, prefix, idx, subs, g);
    sub->node = (word_t)node;
    return node != NULL;
}

/* A write that a K-bucket trie lowers by rebuilding one subtree from its
 * entries: one ending in a bucket, an inline push-down, a split of a small
 * deepest node, and a removal under a subtree of at most K+1 keys (the
 * merge). 1 built, 0 allocation failure, -1 not such a write. */
static int
pt_kb_build(pt_chunk_t *chunk, const pt_path_t *path, pt_write_kind_t kind,
            word_t value, pt_build_t *out, const velo_ptrie_attempt_t *attempt)
{
    const pt_model_t *m = chunk->model;
    unsigned top = path->depth; /* the steps pt_build_up copies */
    int target = -1;            /* a step whose node subtree is rebuilt */
    if (kind == PT_WRITE_REMOVE) {
        for (unsigned s = 0; s < path->depth; s++) {
            const pt_step_t *st = &path->steps[s];
            if (pt_node_deepest(st->node, st->bit)) {
                break;
            }
            if (pt_kb_count_node(m, st->node, st->bit, PT_KB + 2) <=
                PT_KB + 1) {
                target = (int)s;
                break;
            }
        }
        if (target < 0 && !path->at_kb) {
            return -1;
        }
    } else if (path->at_kb) {
        /* rebuild the bucket */
    } else if (path->at_inline && path->end == PT_END_ABSENT) {
        /* push-down: rebuild the inline entry's branch */
    } else if (path->end == PT_END_SPLIT) {
        const pt_step_t *st = &path->steps[path->depth - 1];
        if (!pt_node_deepest(st->node, st->bit) ||
            pt_node_child_count(st->node) + 1 > PT_KB) {
            return -1;
        }
        target = (int)path->depth - 1;
    } else {
        return -1;
    }

    pt_kb_list_t l;
    l.n = 0;
    unsigned level;
    if (target >= 0) {
        const pt_step_t *st = &path->steps[target];
        level = st->bit;
        unsigned fx = pt_kb_fixed(level);
        uint64_t hi = fx == 0 ? 0 : path->path & ~pt_mask(64 - fx);
        pt_kb_gather_node(m, st->node, level, hi, &l, out);
        top = (unsigned)target;
    } else if (path->at_kb) {
        level = path->kb_level;
        unsigned fx = pt_kb_fixed(level);
        uint64_t hi = fx == 0 ? 0 : path->path & ~pt_mask(64 - fx);
        pt_kb_gather_word(m, path->kb, level, hi, &l, out);
    } else {
        level = pt_step_child_level(&path->steps[path->depth - 1]);
        pt_kb_push(&l, (uint64_t)path->ientry[0],
                   pt_model_value(m, path->ientry[1]));
    }

    /* Apply the write to the sorted entries. */
    uint64_t p = path->path;
    unsigned pos = 0;
    while (pos < l.n && l.paths[pos] < p) {
        pos++;
    }
    bool here = pos < l.n && l.paths[pos] == p;
    if (kind == PT_WRITE_REMOVE) {
        assert(here);
        memmove(l.paths + pos, l.paths + pos + 1,
                (l.n - pos - 1) * sizeof(l.paths[0]));
        memmove(l.values + pos, l.values + pos + 1,
                (l.n - pos - 1) * sizeof(l.values[0]));
        l.n--;
    } else if (here) {
        l.values[pos] = value;
    } else {
        memmove(l.paths + pos + 1, l.paths + pos,
                (l.n - pos) * sizeof(l.paths[0]));
        memmove(l.values + pos + 1, l.values + pos,
                (l.n - pos) * sizeof(l.values[0]));
        l.paths[pos] = p;
        l.values[pos] = value;
        l.n++;
    }
    pt_sub_t sub = {PT_SUB_NONE, 0, {0, 0}};
    if (l.n > 0 && !pt_kb_make(chunk, level, &l, 0, l.n, &sub)) {
        return 0;
    }
    return pt_build_up(chunk, path, top, sub, out, attempt) ? 1 : 0;
}

/* Every entry of the K-bucket @p b at level @p level (@p acc the path levels
 * above it), in path order. False when @p fn stopped it. */
static bool
pt_kb_each(const pt_bucket_t *b, unsigned level, uint64_t acc, pt_entry_fn fn,
           void *ctx)
{
    unsigned fx = pt_kb_fixed(level);
    uint64_t hi = fx == 0 ? 0 : acc << (64 - fx);
    for (unsigned i = 0; i < pt_kb_len(b); i++) {
        if (!fn(hi | pt_kb_suffix(b, i), pt_kb_value(b, i), ctx)) {
            return false;
        }
    }
    return true;
}

/* List every published block of the subtree behind child word @p w (at
 * level @p bit) as displaced: its buckets too. */
static void
pt_bulk_displace_word(pt_bulk_t *b, word_t w, unsigned bit)
{
    if (pt_kb_is(w)) {
        pt_block_t *slot = pt_vec_push(&b->a->displaced, sizeof(pt_block_t));
        if (slot) {
            *slot = (pt_block_t)pt_kb_of(w) | PT_BLK_BUCKET;
        } else {
            b->failed = true;
        }
        return;
    }
    velo_ptrie_node_t *node = (velo_ptrie_node_t *)w;
    unsigned child_level =
        bit + pt_node_prefix_len(node) + pt_node_branch_levels(node);
    if (child_level < MAX_LEVELS) {
        unsigned nch = pt_node_node_count(node);
        for (unsigned i = 0; i < nch; i++) {
            pt_bulk_displace_word(b, pt_node_child_at(node, i), child_level);
        }
    }
    pt_bulk_displace_visit(node, bit, b);
}

/* Every entry of the subtree behind child word @p w, as pt_each. */
static bool
pt_each_word(const pt_model_t *m, word_t w, unsigned bit, uint64_t acc,
             pt_entry_fn fn, void *ctx)
{
    return pt_kb_is(w)
               ? pt_kb_each(pt_kb_of(w), bit, acc, fn, ctx)
               : pt_each(m, (const velo_ptrie_node_t *)w, bit, acc, fn, ctx);
}
