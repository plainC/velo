/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_census.c
 * @brief The ptrie CLUSTER CENSUS: which node shapes Velo's key sets build.
 *
 * A study for the node-layout track (docs/shared-collections-runtime.md §7.2,
 * L1 items (a)-(c), (g)): it loads tries from several workloads, walks them
 * with ptrie.c's one node walk (pt_walk_post, the walk destroy frees with)
 * and reads every node through the node-access seam, then reports the
 * child-count and prefix-length histograms, the all-zero-prefix share,
 * the clusters level compression could fold, full and nearly-full
 * nodes, and the bytes each candidate encoding would save (the key
 * suffix rows and K-bucket leaves among them, with keyed tries built as a
 * shared Dict builds them). It changes no layout and asserts only its own
 * key counts.
 *
 * ptrie.c is UNITY-INCLUDED (its statics are the walk and the seam); the
 * seam's field poison applies here too, so no line below reads a node field.
 *
 * Usage: bench_ptrie_census [N]   (N keys per big workload, default 1000000)
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/int_ops.h" /* velo_lang_hash_bytes / _hash_i64 */

/* The unity include is deliberate: the walk and the seam are ptrie.c's
 * statics. */
#include "ptrie.c" // NOLINT(bugprone-suspicious-include)

/* -------------------------------------------------------------------------- */
/*                                  TALLY */
/* -------------------------------------------------------------------------- */

/* Per-node header and child word of today's layout (the seam's sizes). */
#define HDR_BYTES ((unsigned)sizeof(velo_ptrie_node_t))
#define WORD_BYTES ((unsigned)sizeof(word_t))
/* A candidate header that drops to one word saves this much. */
#define WORD_SAVED (HDR_BYTES - (unsigned)sizeof(uint64_t))

/* Child-count buckets: 1, 2, 3-4, 5-8, 9-16, 17-32, 33-64. */
#define NBUCKETS 7

typedef struct census {
    size_t tries;
    size_t keys;
    size_t nodes;
    size_t bytes;
    size_t children;
    size_t by_children[NBUCKETS];
    size_t by_prefix_len[MAX_LEVELS];
    size_t leaves; /* nodes whose children are values */
    size_t few;    /* nodes with 1-2 children */
    size_t dense;  /* nodes missing at most 2 of the branches their level has */
    size_t zero_prefix; /* prefix length > 0, prefix all zero */
    size_t no_prefix;   /* prefix length 0 */
    size_t full, missing1, missing2;
    /* Candidate encodings: nodes whose header would fit one word, and the
     * bytes saved. */
    size_t fit_zero_prefix, fit_bitmap_free, fit_list;
    /* (a) level compression after inline entries, two encodings. L1: a
     * prefix-free internal child whose branches are all inline entries is
     * EXPANDED into its parent when it has at most CENSUS_L1_MAX of them
     * (its datamap word becomes a sub-bitmap; the parent gains an
     * expanded-branch map word). L2: a child subtree of exactly two keys
     * and no bucket is held in its parent as an inline PAIR of entries (the
     * parent gains a pair map word). Children folded, parents holding them,
     * the gross bytes saved (report() subtracts one map word per parent),
     * and the largest parent node each would build. */
    size_t l1_children, l1_parents, l1_saved, l1_max;
    size_t l2_children, l2_parents, l2_saved, l2_max;
    /* Inline entries (keys alone in their subtree) and the internal nodes
     * holding them. */
    size_t inlined, inline_nodes;
    /* Byte breakdown of `bytes` by what the layout spends it on, every size
     * read through the node-access seam; they sum to `bytes`. */
    size_t b_header, b_datamap, b_inline, b_child, b_deepest, b_mask;
    size_t b_bucket; /* bucket blocks: their own blocks, not in `bytes` */
    /* (d) 4-byte child words: child words that would shrink. */
    size_t d_words;
    /* (e) variable-width child offsets: internal nodes with children by the
     * byte width of their largest signed offset (index = width, 1..8), and
     * the bytes saved. */
    size_t e_nodes, e_width[9], e_saved;
    /* (f) inline key suffix: nodes with inline entries by stored key bytes
     * (index = bytes, 0..8), the entries, the bytes saved, and the nodes of
     * keyed tries it does not apply to. */
    size_t f_nodes, f_width[9], f_entries, f_saved, f_keyed_nodes;
    /* (f) padded: the (f) layout with its suffix bytes padded to a word;
     * (f) dynamic: each node's width is the bytes of its largest suffix
     * (the key bits its path does not fix), at least one, padded. */
    size_t f_padded_saved, fd_width[9], fd_saved;
    /* (kb) adaptive bucket leaves, one row per CENSUS_KB_K: every maximal
     * subtree of 2..K keys becomes one bucket block (an 8-byte header, the
     * entries, then a padded tag array). A keyed bucket's tags are the
     * fewest whole bytes of hash below the bucket's level that tell its
     * keys apart (eq on a tag hit); a plain bucket's are each key's suffix
     * at the (f) dynamic width. Buckets, their keys, tag width histogram, bytes
     * saved against the subtrees they replace, and bytes lost where a bucket
     * outweighs its subtree. */
    size_t kb_buckets[4], kb_keys[4], kb_tag[4][9], kb_saved[4], kb_lost[4];
    /* (o) 32-bit child offsets. o_chunk: node bytes as glibc malloc
     * chunks (the pool's backing store; a header-free region heap would
     * drop the difference). Separately, RAW node bytes (no allocator, as
     * `bytes`): o_off16 with every child link a 4-byte offset behind
     * today's 16-byte header (the (d) row with the links padded to a word
     * per node), and o_off12 the same behind a 12-byte header (the bitmap
     * word and a 32-bit meta; a node whose prefix value needs more than
     * O_META_PREFIX bits pays an 8-byte wide prefix word); o_wide counts
     * those nodes. */
    size_t o_chunk, o_off16, o_off12, o_wide;
} census_t;

/* Prefix bits a 32-bit meta keeps beside the prefix length (4 bits), the
 * inline and variant marks and a wide-prefix mark (at W6; W5 keeps its
 * inline mark in the bitmap word). */
#define O_META_PREFIX 25u

static size_t
o_ceil8(size_t x)
{
    return (x + 7) & ~(size_t)7;
}

/* Bytes glibc spends on a malloc(@p x): an 8-byte header, 16-byte rounding,
 * a 32-byte minimum. */
static size_t
o_malloc_chunk(size_t x)
{
    size_t c = (x + 8 + 15) & ~(size_t)15;
    return c < 32 ? 32 : c;
}

/* The (kb) bucket bounds K. */
static const unsigned CENSUS_KB_K[4] = {2, 4, 8, 16};

static unsigned
bucket_of(unsigned nch)
{
    unsigned b = 0;
    while (nch > (1u << b) && b + 1 < NBUCKETS) {
        b++;
    }
    return b;
}

/* Bytes to hold an offset of magnitude @p mag as a signed offset: its
 * magnitude's bits plus a sign bit, rounded up, at least one byte. */
static unsigned
offset_width(uint64_t mag)
{
    unsigned bits = 1;
    while (mag) {
        bits++;
        mag >>= 1;
    }
    return (bits + 7) / 8;
}

/* @p n bytes rounded up to whole slot words. */
static size_t
pad_word(size_t n)
{
    return (n + WORD_BYTES - 1) / WORD_BYTES * WORD_BYTES;
}

/* Bytes of @p x's significant bits (0 for 0). */
static unsigned
sig_bytes(uint64_t x)
{
    unsigned b = 0;
    while (x) {
        b++;
        x >>= 8;
    }
    return b;
}

/* Branches the level at @p level can use: the root level is partial
 * (2^(WIDTH - (VIRT_BITS - 64)) = 16 at both widths). */
static unsigned
branches_at(unsigned level)
{
    return level == 0 ? 1u << (WIDTH - (VIRT_BITS - 64)) : BRANCHES;
}

/* Prefix bits a node at prefix start @p bit with @p plen levels really
 * holds (a root chain's top bits are the virtual key's zero bits). */
static unsigned
prefix_bits(unsigned bit, unsigned plen)
{
    unsigned b = plen * WIDTH;
    if (bit == 0 && plen > 0) {
        b -= VIRT_BITS - 64;
    }
    return b;
}

/* -------------------------------------------------------------------------- */
/*                                  VISIT */
/* -------------------------------------------------------------------------- */

typedef struct visit_ctx {
    census_t *c;
    const pt_model_t *model; /* the trie being walked */
} visit_ctx_t;

/* The byte breakdown of @p node and the (d)-(f) estimates. Each node's parts
 * must add up to the size the census already counts, so a layout change the
 * accessors follow but this function does not fails loudly. */
static void
census_breakdown(census_t *c, const visit_ctx_t *v,
                 const velo_ptrie_node_t *node, unsigned branch_level,
                 bool deepest)
{
    size_t hdr = HDR_BYTES;
    size_t datamap = 0;
    size_t inl = 0;
    size_t child = 0;
    size_t entries = 0;
    size_t mask = 0;
    if (deepest) {
        pt_shape_t shape = pt_node_shape(v->model, node, true);
        mask = shape.mask ? WORD_BYTES : 0;
        entries =
            (size_t)pt_node_child_count(node) * shape.entry_words * WORD_BYTES;
        if (shape.mask) {
            pt_bitmap_t m = pt_leaf_mask(node, shape);
            for (unsigned b = 0; b < BRANCHES; b++) {
                if (m & pt_branch_bit(b)) {
                    const word_t *e;
                    unsigned n;
                    const pt_bucket_t *bk =
                        pt_leaf_branch(node, shape, b, &e, &n);
                    c->b_bucket +=
                        pt_block_bytes((pt_block_t)bk | PT_BLK_BUCKET);
                }
            }
        }
    } else {
        unsigned base = pt_node_child_base(node);
        datamap = base ? WORD_BYTES : 0;
        inl = (size_t)(base ? base - 1 : 0) * WORD_BYTES;
        child = (size_t)pt_node_node_count(node) * WORD_BYTES;
    }
    if (hdr + datamap + inl + child + entries + mask !=
        pt_node_bytes(v->model, node, deepest)) {
        fprintf(stderr, "census: byte breakdown disagrees with the layout\n");
        exit(1);
    }
    if (v->model->keyed) {
        c->f_keyed_nodes++;
    }
    c->b_header += hdr;
    c->b_datamap += datamap;
    c->b_inline += inl;
    c->b_child += child;
    c->b_deepest += entries;
    c->b_mask += mask;
    if (deepest) {
        return;
    }

    /* (d) every child word 4 bytes. */
    unsigned nodes = pt_node_node_count(node);
    c->d_words += nodes;

    /* (e) one width per node, the smallest that holds its largest signed
     * offset from the node to a child. */
    if (nodes > 0) {
        uint64_t top = 0;
        for (unsigned i = 0; i < nodes; i++) {
            uintptr_t at =
                (uintptr_t)pt_block_addr((pt_block_t)pt_node_child_at(node, i));
            int64_t off = (int64_t)at - (int64_t)(uintptr_t)node;
            uint64_t mag =
                off < 0 ? (uint64_t)0 - (uint64_t)off : (uint64_t)off;
            if (mag > top) {
                top = mag;
            }
        }
        unsigned w = offset_width(top);
        c->e_nodes++;
        c->e_width[w]++;
        c->e_saved += (size_t)nodes * (WORD_BYTES - w);
    }

    /* (f) the inline key words, minus the bytes their path fixes. A keyed
     * trie stores the key and the path is its hash, which is not stored. */
    unsigned ninl = pt_node_inline_count(node);
    if (ninl > 0 && !v->model->keyed) {
        unsigned fixed = (branch_level + pt_node_branch_levels(node)) * WIDTH -
                         (VIRT_BITS - 64);
        unsigned left = fixed >= 64 ? 0 : 64 - fixed;
        unsigned bytes = (left + 7) / 8;
        c->f_nodes++;
        c->f_width[bytes]++;
        c->f_entries += ninl;
        c->f_saved += (size_t)ninl * (WORD_BYTES - bytes);
        size_t keys_now = (size_t)ninl * WORD_BYTES;
        c->f_padded_saved += keys_now - pad_word((size_t)ninl * bytes);
        unsigned gw = 1;
        uint64_t smask = left >= 64 ? ~(uint64_t)0 : pt_mask(left);
        for (unsigned i = 0; i < ninl; i++) {
            unsigned b =
                sig_bytes((uint64_t)pt_node_inline_at(node, i)[0] & smask);
            gw = b > gw ? b : gw;
        }
        c->fd_width[gw]++;
        c->fd_saved += keys_now - pad_word((size_t)ninl * gw);
    }
}

/* L1 expands a child of at most this many inline entries: an unbounded
 * expansion copies whole bottom nodes into the upper ones every write
 * rebuilds (a 1M random-key trie's largest parent passes 5 KB). */
#define CENSUS_L1_MAX 4u

/* (a) level compression of @p node's child nodes (their prefixes start at
 * @p child_level), the two encodings of census_t's l1 and l2 rows. Each
 * folded child only holds inline entries, so neither folds again. */
static void
census_level_compression(census_t *c, const visit_ctx_t *v,
                         const velo_ptrie_node_t *node, unsigned child_level)
{
    unsigned nodes = pt_node_node_count(node);
    size_t own = pt_node_bytes(v->model, node, false);
    size_t l1 = own;
    size_t l2 = own;
    unsigned n1 = 0;
    unsigned n2 = 0;
    for (unsigned i = 0; i < nodes; i++) {
        const velo_ptrie_node_t *ch =
            (const velo_ptrie_node_t *)pt_node_child_at(node, i);
        bool ch_deepest = pt_node_deepest(ch, child_level);
        size_t ch_bytes = pt_node_bytes(v->model, ch, ch_deepest);
        if (!ch_deepest && pt_node_prefix_len(ch) == 0 &&
            pt_node_node_count(ch) == 0 &&
            pt_node_child_count(ch) <= CENSUS_L1_MAX) {
            /* The child's header and the parent's pointer go; its datamap
             * word stays as the sub-bitmap. */
            n1++;
            c->l1_saved += HDR_BYTES + WORD_BYTES;
            l1 += ch_bytes - HDR_BYTES - WORD_BYTES;
        }
        bool two;
        if (ch_deepest) {
            two = pt_node_child_count(ch) == 2 &&
                  !pt_node_shape(v->model, ch, true).mask;
        } else {
            two = pt_node_child_count(ch) == 2 && pt_node_node_count(ch) == 0;
        }
        if (two) {
            size_t pair =
                (size_t)2 * pt_model_inline_words(v->model) * WORD_BYTES;
            n2++;
            c->l2_saved += ch_bytes + WORD_BYTES - pair;
            l2 += pair - WORD_BYTES;
        }
    }
    if (n1 > 0) {
        c->l1_children += n1;
        c->l1_parents++;
        l1 += WORD_BYTES;
        c->l1_max = l1 > c->l1_max ? l1 : c->l1_max;
    }
    if (n2 > 0) {
        c->l2_children += n2;
        c->l2_parents++;
        l2 += WORD_BYTES;
        c->l2_max = l2 > c->l2_max ? l2 : c->l2_max;
    }
}

/* (kb) ----------------------------------------------------------------- */

typedef struct {
    uint64_t *paths;
    size_t len, cap;
} kb_vec_t;

static void
kb_push(kb_vec_t *v, uint64_t path)
{
    if (v->len == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 64;
        uint64_t *grown = realloc(v->paths, v->cap * sizeof *grown);
        if (!grown) {
            fprintf(stderr, "census: out of memory\n");
            exit(1);
        }
        v->paths = grown;
    }
    v->paths[v->len++] = path;
}

/* Every key path of the subtree at @p node (prefix from level @p bit; @p acc
 * the path's levels above it, right-aligned) into @p v, and its bytes
 * today, buckets included, into *@p bytes. */
static void
kb_gather(const pt_model_t *m, const velo_ptrie_node_t *node, unsigned bit,
          uint64_t acc, kb_vec_t *v, size_t *bytes)
{
    unsigned plen = pt_node_prefix_len(node);
    uint64_t a = plen ? (acc << (plen * WIDTH)) | pt_node_prefix(node) : acc;
    unsigned child_level = bit + plen + pt_node_branch_levels(node);
    bool deepest = child_level >= MAX_LEVELS;
    *bytes += pt_node_bytes(m, node, deepest);
    pt_shape_t shape = pt_node_shape(m, node, deepest);
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits; bits &= bits - 1) {
        unsigned idx = velo_bit_ctz64((uint64_t)bits);
        if (deepest) {
            const word_t *e;
            unsigned n;
            const pt_bucket_t *bk = pt_leaf_branch(node, shape, idx, &e, &n);
            if (bk) {
                *bytes += pt_block_bytes((pt_block_t)bk | PT_BLK_BUCKET);
            }
            for (unsigned i = 0; i < n; i++) {
                kb_push(v,
                        m->keyed
                            ? pt_model_path(
                                  m, (uint64_t)e[(size_t)i * shape.entry_words])
                            : (a << WIDTH) | idx);
            }
        } else if (pt_node_is_inline(node, idx)) {
            kb_push(v, pt_model_path(
                           m, (uint64_t)pt_node_inline_entry(node, idx)[0]));
        } else {
            kb_gather(m,
                      (const velo_ptrie_node_t *)pt_node_get_child(node, idx),
                      child_level, (a << WIDTH) | idx, v, bytes);
        }
    }
}

/* Bytes of one (kb) bucket of the @p n paths at @p p, whose top @p fixed
 * bits its position fixes; its tag width into *@p tag. */
static size_t
kb_bucket_bytes(const pt_model_t *m, const uint64_t *p, size_t n,
                unsigned fixed, unsigned *tag)
{
    unsigned left = fixed >= 64 ? 0 : 64 - fixed;
    unsigned w = 1;
    if (m->keyed) {
        unsigned most = (left + 7) / 8 ? (left + 7) / 8 : 1;
        for (w = 1; w < most; w++) {
            bool distinct = true;
            for (size_t i = 0; i < n && distinct; i++) {
                for (size_t j = i + 1; j < n; j++) {
                    if ((p[i] << fixed) >> (64 - 8 * w) ==
                        (p[j] << fixed) >> (64 - 8 * w)) {
                        distinct = false;
                        break;
                    }
                }
            }
            if (distinct) {
                break;
            }
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            unsigned b = sig_bytes(p[i] & pt_mask(left));
            w = b > w ? b : w;
        }
    }
    *tag = w;
    unsigned ew = pt_model_entry_words(m);
    return 8 + n * ew * WORD_BYTES + pad_word(n * w);
}

/* Fold, for bound row @p k, every maximal subtree of 2..K keys below
 * @p node into a bucket. */
static void
kb_fold(census_t *c, const pt_model_t *m, const velo_ptrie_node_t *node,
        unsigned bit, uint64_t acc, unsigned k)
{
    unsigned plen = pt_node_prefix_len(node);
    uint64_t a = plen ? (acc << (plen * WIDTH)) | pt_node_prefix(node) : acc;
    unsigned child_level = bit + plen + pt_node_branch_levels(node);
    if (child_level >= MAX_LEVELS) {
        return;
    }
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits; bits &= bits - 1) {
        unsigned idx = velo_bit_ctz64((uint64_t)bits);
        if (pt_node_is_inline(node, idx)) {
            continue;
        }
        const velo_ptrie_node_t *ch =
            (const velo_ptrie_node_t *)pt_node_get_child(node, idx);
        kb_vec_t v = {0};
        size_t bytes = 0;
        kb_gather(m, ch, child_level, (a << WIDTH) | idx, &v, &bytes);
        if (v.len <= CENSUS_KB_K[k]) {
            unsigned tag;
            size_t bb =
                kb_bucket_bytes(m, v.paths, v.len,
                                child_level * WIDTH - (VIRT_BITS - 64), &tag);
            c->kb_buckets[k]++;
            c->kb_keys[k] += v.len;
            c->kb_tag[k][tag]++;
            if (bb <= bytes) {
                c->kb_saved[k] += bytes - bb;
            } else {
                c->kb_lost[k] += bb - bytes;
            }
        } else {
            kb_fold(c, m, ch, child_level, (a << WIDTH) | idx, k);
        }
        free(v.paths);
    }
}

/* (kb) on a whole trie: a root of 2..K keys is one bucket itself. */
static void
census_buckets(census_t *c, const pt_model_t *m, const velo_ptrie_node_t *root)
{
    kb_vec_t v = {0};
    size_t bytes = 0;
    kb_gather(m, root, 0, 0, &v, &bytes);
    for (unsigned k = 0; k < 4; k++) {
        if (v.len >= 2 && v.len <= CENSUS_KB_K[k]) {
            unsigned tag;
            size_t bb = kb_bucket_bytes(m, v.paths, v.len, 0, &tag);
            c->kb_buckets[k]++;
            c->kb_keys[k] += v.len;
            c->kb_tag[k][tag]++;
            if (bb <= bytes) {
                c->kb_saved[k] += bytes - bb;
            } else {
                c->kb_lost[k] += bb - bytes;
            }
        } else if (v.len > CENSUS_KB_K[k]) {
            kb_fold(c, m, root, 0, 0, k);
        }
    }
    free(v.paths);
}

/* (o) the bytes of @p node as a malloc chunk and under the two offset
 * layouts. A deepest node has no child links and its word slots pad a
 * 12-byte header back to 16, so only a wide prefix changes it; an internal
 * node gains 8 bytes from that header only when its offset count is odd. */
static void
census_offsets(census_t *c, const visit_ctx_t *v, const velo_ptrie_node_t *node,
               bool deepest)
{
    size_t nb = pt_node_bytes(v->model, node, deepest);
    size_t wide = (pt_node_prefix(node) >> O_META_PREFIX) != 0 ? WORD_BYTES : 0;
    c->o_chunk += o_malloc_chunk(nb);
    c->o_wide += wide ? 1u : 0u;
    if (deepest) {
        c->o_off16 += nb;
        c->o_off12 += o_ceil8(12 + wide + (nb - HDR_BYTES));
        return;
    }
    size_t lead = pt_node_child_base(node);
    size_t kids = pt_node_node_count(node);
    c->o_off16 += HDR_BYTES + WORD_BYTES * lead + o_ceil8(4 * kids);
    c->o_off12 += o_ceil8(12 + wide + 4 * kids + WORD_BYTES * lead);
}

static void
census_visit(velo_ptrie_node_t *node, unsigned bit, void *arg)
{
    visit_ctx_t *v = arg;
    census_t *c = v->c;
    unsigned plen = pt_node_prefix_len(node);
    unsigned nch = pt_node_child_count(node);
    unsigned branch_level = bit + plen;
    unsigned child_level = branch_level + pt_node_branch_levels(node);
    unsigned avail = branches_at(branch_level);
    unsigned pbits = prefix_bits(bit, plen);

    c->nodes++;
    c->bytes += pt_node_bytes(v->model, node, child_level >= MAX_LEVELS);
    census_offsets(c, v, node, child_level >= MAX_LEVELS);
    census_breakdown(c, v, node, branch_level, child_level >= MAX_LEVELS);
    if (child_level < MAX_LEVELS && pt_node_inline_count(node) > 0) {
        c->inlined += pt_node_inline_count(node);
        c->inline_nodes++;
    }
    c->children += nch;
    c->by_children[bucket_of(nch)]++;
    c->by_prefix_len[plen]++;
    if (nch <= 2) {
        c->few++;
    }
    if (nch + 2 >= avail) {
        c->dense++;
    }
    if (plen == 0) {
        c->no_prefix++;
    } else if (pt_node_prefix(node) == 0) {
        c->zero_prefix++;
    }

    /* (b) drop the prefix when it is empty or all zero: the header keeps the
     * bitmap, the length and a 2-bit kind. */
    if ((plen == 0 || pt_node_prefix(node) == 0) &&
        BRANCHES + PT_LEN_BITS + 2 <= 64) {
        c->fit_zero_prefix++;
    }
    /* (c) bitmap-free: no bitmap for a full node, a list of the 1-2 missing
     * branch indices for a nearly full one; the header keeps the prefix, the
     * length and a 2-bit kind. */
    unsigned missing = avail - nch;
    if (missing <= 2 && pbits + PT_LEN_BITS + 2 + missing * WIDTH <= 64) {
        c->fit_bitmap_free++;
    }
    if (missing == 0) {
        c->full++;
    } else if (missing == 1) {
        c->missing1++;
    } else if (missing == 2) {
        c->missing2++;
    }
    /* (c) a child LIST for a 1-2 child node in place of the bitmap. */
    if (nch <= 2 && pbits + PT_LEN_BITS + 2 + nch * WIDTH <= 64) {
        c->fit_list++;
    }

    if (child_level >= MAX_LEVELS) {
        c->leaves++;
        return;
    }

    census_level_compression(c, v, node, child_level);
}

static void
census_add_trie(census_t *c, visit_ctx_t *v, velo_ptrie_t *trie)
{
    velo_ptrie_node_t *root =
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_relaxed));
    c->tries++;
    c->keys += velo_ptrie_count(trie);
    if (root) {
        v->model = &trie->model;
        pt_walk_post(root, 0, census_visit, v);
        census_buckets(c, &trie->model, root);
    }
}

/* -------------------------------------------------------------------------- */
/*                                WORKLOADS */
/* -------------------------------------------------------------------------- */

static uint64_t
splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

/* An int key's path: the sign bit flipped, so path order is numeric order. */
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

/* Insert @p key, reclaiming displaced nodes every 256 writes as a GC task
 * would, so the census's own memory stays near the live tries'. */
static void
put(velo_ptrie_t *trie, uint64_t key)
{
    static size_t writes;
    if (velo_ptrie_insert(trie, key, (uintptr_t)1) != 0) {
        fprintf(stderr, "census: insert failed\n");
        exit(1);
    }
    if (++writes % 256 == 0) {
        velo_qsbr_quiescent(0);
        (void)velo_ptrie_reclaim(trie);
    }
}

/* A KEYED trie's key ops: the key word is an int, its path the hash of the
 * word with the low bit dropped, so keys 2k and 2k+1 share a path and the
 * deepest nodes get bucket masks and collision buckets. */
static uint64_t
pair_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    return splitmix64((key >> 1) + 1);
}

static bool
pair_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b;
}

typedef void (*load_fn)(census_t *c, visit_ctx_t *v, size_t n);

/* One trie of @p n sequential int keys 0..n-1 (a dense shared List, or a
 * dict on counter ids). */
static void
load_seq(census_t *c, visit_ctx_t *v, size_t n)
{
    velo_ptrie_t *t = velo_ptrie_create();
    for (size_t i = 0; i < n; i++) {
        put(t, int_path((int64_t)i));
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
}

/* One KEYED trie of @p n int keys whose pairs collide. */
static void
load_keyed(census_t *c, visit_ctx_t *v, size_t n)
{
    velo_ptrie_key_ops_t ops = {.hash = pair_hash, .eq = pair_eq};
    velo_ptrie_t *t =
        velo_ptrie_create_keyed(sizeof(uintptr_t), &ops, NULL, NULL);
    for (size_t i = 0; i < n; i++) {
        put(t, (uint64_t)i);
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
}

/* One trie of @p n random 64-bit int keys. */
static void
load_rand(census_t *c, visit_ctx_t *v, size_t n)
{
    velo_ptrie_t *t = velo_ptrie_create();
    for (size_t i = 0; i < n; i++) {
        put(t, splitmix64(i + 1));
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
}

/* A fixed stand-in for a shared Dict's per-collection seed (shared_seed()
 * draws one at random). */
#define CENSUS_SHARED_SEED UINT64_C(0x2545f4914f6cdd1d)

/* One trie of @p n str keys "key<i>" (the #675 str rows' shape) under the
 * unseeded str hash (FNV-1a), or (@p shared) on a shared Dict's path: the str
 * hash mixed with the collection's seed by the int hash's mixer
 * (shared_coll.c's shared_str_hash). */
static void
load_str_keys(census_t *c, visit_ctx_t *v, size_t n, bool shared)
{
    velo_ptrie_t *t = velo_ptrie_create();
    char buf[32];
    for (size_t i = 0; i < n; i++) {
        snprintf(buf, sizeof buf, "key%zu", i);
        uint64_t x = str_path(buf);
        if (shared) {
            x = (uint64_t)velo_lang_hash_i64((int64_t)(x ^ CENSUS_SHARED_SEED));
        }
        put(t, x);
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
}

/* The str keys under the unseeded str hash. */
static void
load_str(census_t *c, visit_ctx_t *v, size_t n)
{
    load_str_keys(c, v, n, false);
}

/* The str keys on a shared Dict's seeded path. */
static void
load_str_shared(census_t *c, visit_ctx_t *v, size_t n)
{
    load_str_keys(c, v, n, true);
}

/* KEYED tries as a shared Dict builds them: the key word points at the key,
 * the path is its language hash mixed with the collection's seed by the int
 * hash's mixer (shared_coll.c's shared_str_hash; a struct key's `__hash__`
 * the same way). */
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

/* A @derive[hash] struct of two small int fields: 17, then acc * 31 +
 * hash(field) per field (typecheck_derive.c), wrapping. */
typedef struct {
    int64_t x, y;
} kpoint_t;

static uint64_t
kpoint_user_hash(const kpoint_t *p)
{
    uint64_t h = 17;
    h = h * 31 + (uint64_t)velo_lang_hash_i64(p->x);
    h = h * 31 + (uint64_t)velo_lang_hash_i64(p->y);
    return h;
}

static uint64_t
kpoint_hash(void *ctx, uint64_t key)
{
    uint64_t h = kpoint_user_hash((const kpoint_t *)(uintptr_t)key);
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

/* One keyed shared-Dict trie of @p n str keys "key<i>". */
static void
load_keyed_str(census_t *c, visit_ctx_t *v, size_t n)
{
    velo_ptrie_key_ops_t ops = {.hash = kstr_hash, .eq = kstr_eq};
    velo_ptrie_t *t = velo_ptrie_create_keyed(
        sizeof(uintptr_t), &ops, NULL, (void *)(uintptr_t)CENSUS_SHARED_SEED);
    char *buf = malloc(n * 24);
    if (!buf) {
        fprintf(stderr, "census: out of memory\n");
        exit(1);
    }
    for (size_t i = 0; i < n; i++) {
        snprintf(buf + i * 24, 24, "key%zu", i);
        put(t, (uint64_t)(uintptr_t)(buf + i * 24));
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
    free(buf);
}

/* One keyed shared-Dict trie of @p n grid points (x, y), 0 <= x, y < side. */
static void
load_keyed_point(census_t *c, visit_ctx_t *v, size_t n)
{
    velo_ptrie_key_ops_t ops = {.hash = kpoint_hash, .eq = kpoint_eq};
    velo_ptrie_t *t = velo_ptrie_create_keyed(
        sizeof(uintptr_t), &ops, NULL, (void *)(uintptr_t)CENSUS_SHARED_SEED);
    kpoint_t *pts = malloc(n * sizeof *pts);
    if (!pts) {
        fprintf(stderr, "census: out of memory\n");
        exit(1);
    }
    size_t side = 1;
    while (side * side < n) {
        side++;
    }
    for (size_t i = 0; i < n; i++) {
        pts[i].x = (int64_t)(i % side);
        pts[i].y = (int64_t)(i / side);
        put(t, (uint64_t)(uintptr_t)&pts[i]);
    }
    census_add_trie(c, v, t);
    velo_ptrie_destroy(t);
    free(pts);
}

/* A JSON DOM as shared dicts and lists: n/16 records shaped like an API
 * response row, {"id", "name", "email", "active", "score", "tags": [k str],
 * "address": {"street", "city", "zip", "geo": {"lat", "lon"}}}. Each object
 * is a shared Dict on its hashed member names, each array a shared List on its
 * indices, and the top level is a list of the records: one trie per
 * container, so the census sees the many small tries a DOM builds. */
static void
load_json(census_t *c, visit_ctx_t *v, size_t n)
{
    static const char *const rec_keys[] = {"id",    "name", "email",  "active",
                                           "score", "tags", "address"};
    static const char *const addr_keys[] = {"street", "city", "zip", "geo"};
    static const char *const geo_keys[] = {"lat", "lon"};
    size_t records = n / 16 ? n / 16 : 1;

    velo_ptrie_t *top = velo_ptrie_create();
    for (size_t r = 0; r < records; r++) {
        put(top, int_path((int64_t)r));

        velo_ptrie_t *rec = velo_ptrie_create();
        for (size_t k = 0; k < sizeof rec_keys / sizeof *rec_keys; k++) {
            put(rec, str_path(rec_keys[k]));
        }
        census_add_trie(c, v, rec);
        velo_ptrie_destroy(rec);

        velo_ptrie_t *tags = velo_ptrie_create();
        size_t ntags = 1 + splitmix64(r) % 6;
        for (size_t k = 0; k < ntags; k++) {
            put(tags, int_path((int64_t)k));
        }
        census_add_trie(c, v, tags);
        velo_ptrie_destroy(tags);

        velo_ptrie_t *addr = velo_ptrie_create();
        for (size_t k = 0; k < sizeof addr_keys / sizeof *addr_keys; k++) {
            put(addr, str_path(addr_keys[k]));
        }
        census_add_trie(c, v, addr);
        velo_ptrie_destroy(addr);

        velo_ptrie_t *geo = velo_ptrie_create();
        for (size_t k = 0; k < sizeof geo_keys / sizeof *geo_keys; k++) {
            put(geo, str_path(geo_keys[k]));
        }
        census_add_trie(c, v, geo);
        velo_ptrie_destroy(geo);
    }
    census_add_trie(c, v, top);
    velo_ptrie_destroy(top);
}

/* shared Lists of mixed length: length 2^b..2^(b+1)-1, b uniform in 0..16,
 * int-keyed by index; lists are added while the total stays within @p n
 * (a list that would pass it is skipped), one trie per list. */
static void
load_lists(census_t *c, visit_ctx_t *v, size_t n)
{
    size_t total = 0;
    for (uint64_t i = 1; total < n && i < 1000000; i++) {
        unsigned bits = (unsigned)(splitmix64(i) % 17); /* 2^0 .. 2^16 */
        size_t len = ((size_t)1 << bits) +
                     (size_t)(splitmix64(i ^ 0x55) % ((size_t)1 << bits));
        if (len > n - total) {
            continue;
        }
        velo_ptrie_t *t = velo_ptrie_create();
        for (size_t k = 0; k < len; k++) {
            put(t, int_path((int64_t)k));
        }
        census_add_trie(c, v, t);
        velo_ptrie_destroy(t);
        total += len;
    }
}

/* Small sets: tries of 1..64 random int elements, about @p n in all. */
static void
load_small(census_t *c, visit_ctx_t *v, size_t n)
{
    size_t total = 0;
    for (uint64_t i = 1; total < n; i++) {
        size_t len = 1 + (size_t)(splitmix64(i) % 64);
        velo_ptrie_t *t = velo_ptrie_create();
        for (size_t k = 0; k < len; k++) {
            put(t, splitmix64((i << 8) ^ k));
        }
        census_add_trie(c, v, t);
        velo_ptrie_destroy(t);
        total += len;
    }
}

/* -------------------------------------------------------------------------- */
/*                                  REPORT */
/* -------------------------------------------------------------------------- */

static double
pct(size_t a, size_t b)
{
    return b ? 100.0 * (double)a / (double)b : 0.0;
}

static void
print_widths(const char *label, const size_t *width, unsigned lo, unsigned hi,
             size_t total)
{
    if (total == 0) {
        return;
    }
    printf("      %s", label);
    for (unsigned w = lo; w <= hi; w++) {
        if (width[w]) {
            printf(" %uB:%.1f%%", w, pct(width[w], total));
        }
    }
    printf("\n");
}

/* @p x against @p base, in percent (negative: smaller). */
static double
o_delta(size_t x, size_t base)
{
    return 100.0 * ((double)x - (double)base) / (double)base;
}

/* The byte breakdown (rows sum to the node B/key above) and the (d)-(f)
 * estimates, each against today's layout. */
static void
report_estimates(const census_t *c)
{
    size_t sum = c->b_header + c->b_datamap + c->b_inline + c->b_child +
                 c->b_deepest + c->b_mask;
    if (sum != c->bytes) {
        fprintf(stderr, "census: byte breakdown %zu != node bytes %zu\n", sum,
                c->bytes);
        exit(1);
    }
    double k = (double)c->keys;
    printf("   node bytes: headers %.1f%% (%.2f B/key), datamap %.1f%% (%.2f),"
           " inline entries %.1f%% (%.2f), child pointers %.1f%% (%.2f),\n"
           "      deepest entries %.1f%% (%.2f), bucket masks %.1f%% (%.2f);"
           " buckets (outside node B/key) %zu B\n",
           pct(c->b_header, c->bytes), (double)c->b_header / k,
           pct(c->b_datamap, c->bytes), (double)c->b_datamap / k,
           pct(c->b_inline, c->bytes), (double)c->b_inline / k,
           pct(c->b_child, c->bytes), (double)c->b_child / k,
           pct(c->b_deepest, c->bytes), (double)c->b_deepest / k,
           pct(c->b_mask, c->bytes), (double)c->b_mask / k, c->b_bucket);
    printf("   (o) node bytes as malloc chunks %.2f B/key (+%.1f%%: a"
           " header-free region saves %.1f%% of them); separately, raw node"
           " bytes with 4-byte child offsets ((d) padded per node) %.2f B/key"
           " (%+.1f%% vs node B/key); with a 12-byte header too %.2f B/key"
           " (%+.1f%% vs node B/key, %zu of %zu nodes wide)\n",
           (double)c->o_chunk / k, pct(c->o_chunk - c->bytes, c->bytes),
           pct(c->o_chunk - c->bytes, c->o_chunk), (double)c->o_off16 / k,
           o_delta(c->o_off16, c->bytes), (double)c->o_off12 / k,
           o_delta(c->o_off12, c->bytes), c->o_wide, c->nodes);
    printf("   (d) 4-byte child words: %zu words, saves %.1f%%\n", c->d_words,
           pct(c->d_words * (WORD_BYTES - 4), c->bytes));
    printf("   (e) variable-width child offsets: %zu nodes, saves %.1f%%"
           " (no width tag counted)\n",
           c->e_nodes, pct(c->e_saved, c->bytes));
    print_widths("width", c->e_width, 1, 8, c->e_nodes);
    if (c->f_keyed_nodes > 0) {
        printf("   (f) inline key suffix: n/a for %zu keyed nodes (the stored"
               " word is the key; its path, the hash, is not stored)\n",
               c->f_keyed_nodes);
    }
    if (c->f_nodes > 0 || c->f_keyed_nodes == 0) {
        printf("   (f) inline key suffix: %zu entries in %zu nodes, saves"
               " %.1f%% (no width tag counted)\n",
               c->f_entries, c->f_nodes, pct(c->f_saved, c->bytes));
    }
    print_widths("key bytes", c->f_width, 0, 8, c->f_nodes);
    if (c->f_nodes > 0) {
        printf("   (f) padded: suffixes padded to a word: saves %.1f%%\n",
               pct(c->f_padded_saved, c->bytes));
        printf("   (f) dynamic: per-node suffix width, padded: saves %.1f%%\n",
               pct(c->fd_saved, c->bytes));
        print_widths("width", c->fd_width, 1, 8, c->f_nodes);
    }
    /* (kb) replaces whole subtrees, their collision buckets included, so
     * its shares are of node and bucket bytes together. */
    size_t all = c->bytes + c->b_bucket;
    for (unsigned k = 0; k < 4; k++) {
        size_t net =
            c->kb_saved[k] > c->kb_lost[k] ? c->kb_saved[k] - c->kb_lost[k] : 0;
        printf("   (kb) buckets of 2..%u keys: %zu buckets hold %zu keys"
               " (%.1f%%), net saves %.1f%% of node + bucket bytes"
               " (%.2f B/key; lost %.1f%%)\n",
               CENSUS_KB_K[k], c->kb_buckets[k], c->kb_keys[k],
               pct(c->kb_keys[k], c->keys), pct(net, all),
               (double)net / (double)c->keys, pct(c->kb_lost[k], all));
        print_widths("tag bytes", c->kb_tag[k], 1, 8, c->kb_buckets[k]);
    }
}

static void
report(const char *name, size_t n, const census_t *c)
{
    size_t saved_c = (c->fit_bitmap_free + c->fit_list) * WORD_SAVED;
    size_t parents1 = c->l1_parents * WORD_BYTES;
    size_t parents2 = c->l2_parents * WORD_BYTES;
    size_t saved_l1 = c->l1_saved > parents1 ? c->l1_saved - parents1 : 0;
    size_t saved_l2 = c->l2_saved > parents2 ? c->l2_saved - parents2 : 0;

    printf("\n== %s (N=%zu): %zu tries, %zu keys, %zu nodes, %.1f node B/key,"
           " %.2f children/node\n",
           name, n, c->tries, c->keys, c->nodes,
           (double)c->bytes / (double)c->keys,
           (double)c->children / (double)c->nodes);
    printf("   sparse (1-2 children) %.1f%%   dense (missing <= 2) %.1f%%"
           "   leaf nodes %.1f%%\n",
           pct(c->few, c->nodes), pct(c->dense, c->nodes),
           pct(c->leaves, c->nodes));
    printf("   children  1:%.1f%% 2:%.1f%% 3-4:%.1f%% 5-8:%.1f%% 9-16:%.1f%%"
           " 17-32:%.1f%% 33-64:%.1f%%\n",
           pct(c->by_children[0], c->nodes), pct(c->by_children[1], c->nodes),
           pct(c->by_children[2], c->nodes), pct(c->by_children[3], c->nodes),
           pct(c->by_children[4], c->nodes), pct(c->by_children[5], c->nodes),
           pct(c->by_children[6], c->nodes));
    printf("   prefix len");
    for (unsigned l = 0; l < MAX_LEVELS; l++) {
        if (c->by_prefix_len[l]) {
            printf(" %u:%.1f%%", l, pct(c->by_prefix_len[l], c->nodes));
        }
    }
    printf("\n   no prefix %.1f%%, all-zero prefix %.1f%% of nodes\n",
           pct(c->no_prefix, c->nodes), pct(c->zero_prefix, c->nodes));
    printf("   full %zu, missing-1 %zu, missing-2 %zu\n", c->full, c->missing1,
           c->missing2);
    if (BRANCHES + PT_LEN_BITS + 2 <= 64) {
        size_t saved_b = c->fit_zero_prefix * WORD_SAVED;
        printf("   (b) empty or all-zero prefix, one-word header: %zu nodes,"
               " saves %.1f%%\n",
               c->fit_zero_prefix, pct(saved_b, c->bytes));
    } else {
        printf("   (b) n/a at WIDTH=%d: the bitmap alone is %u bits\n", WIDTH,
               BRANCHES);
    }
    printf("   (c) bitmap-free one-word header: %zu dense + %zu list nodes,"
           " saves %.1f%%\n",
           c->fit_bitmap_free, c->fit_list, pct(saved_c, c->bytes));
    printf("   (a) L1 expanded child: %zu parents fold %zu children, saves"
           " %.1f%% (largest parent %zu B)\n",
           c->l1_parents, c->l1_children, pct(saved_l1, c->bytes), c->l1_max);
    printf("   (a) L2 inline pair: %zu parents fold %zu children, saves %.1f%%"
           " (largest parent %zu B)\n",
           c->l2_parents, c->l2_children, pct(saved_l2, c->bytes), c->l2_max);
    printf("   inline: %zu keys (%.1f%%) in %zu nodes\n", c->inlined,
           pct(c->inlined, c->keys), c->inline_nodes);
    report_estimates(c);
}

int
main(int argc, char **argv)
{
#if VELO_PTRIE_KB
    /* Its walks read every child word as a node: no K-bucket leaves. */
    (void)argc;
    (void)argv;
    fprintf(stderr, "bench_ptrie_census: needs VELO_PTRIE_KB=0\n");
    return 2;
#endif
    size_t n = argc > 1 ? strtoull(argv[1], NULL, 10) : 1000000;
    struct {
        const char *name;
        load_fn load;
        size_t n;
    } runs[] = {
        {"seq ints", load_seq, 1000},
        {"seq ints", load_seq, n},
        {"random ints", load_rand, 1000},
        {"random ints", load_rand, n},
        {"str keys, unseeded FNV", load_str, 1000},
        {"str keys, unseeded FNV", load_str, n},
        {"str keys, shared Dict path", load_str_shared, n},
        {"json dom", load_json, n},
        {"int lists", load_lists, n},
        {"small sets", load_small, n},
        {"keyed ints", load_keyed, n},
        {"keyed str, shared Dict", load_keyed_str, 1000},
        {"keyed str, shared Dict", load_keyed_str, n},
        {"keyed points, shared Dict", load_keyed_point, n},
    };

    velo_qsbr_online(0);
    printf("ptrie cluster census: WIDTH=%d, %u-byte header, %u-byte child"
           " word\n",
           WIDTH, HDR_BYTES, WORD_BYTES);
    printf("each (a)-(c) row is an alternative against today's layout; the"
           " rows are not additive\n");
    for (size_t i = 0; i < sizeof runs / sizeof *runs; i++) {
        census_t c;
        memset(&c, 0, sizeof c);
        visit_ctx_t v = {.c = &c};
        runs[i].load(&c, &v, runs[i].n);
        report(runs[i].name, runs[i].n, &c);
    }
    velo_qsbr_offline(0);
    return 0;
}
