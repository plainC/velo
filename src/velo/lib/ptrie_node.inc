/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_node.inc: the NODE-ACCESS SEAM of ptrie.c (included once, by ptrie.c).
 *
 * The one place that knows how a node is laid out: it decodes the header
 * (prefix, prefix length, which branches exist), looks up a child by branch
 * index, finds and writes a key's ENTRY in a deepest node (a value, a key and
 * a value, or a collision bucket) or INLINE in an internal node (a key alone
 * in its subtree), and builds and releases every block. The
 * walkers in ptrie.c (insert, find, the copy-on-write path, destroy) see a
 * node only through the pt_node_* / pt_leaf_* calls below, so a layout change
 * is an edit to this file alone. The fields are poisoned after the last
 * accessor (GCC/clang): a walker that reads one directly does not compile.
 *
 * Needs from the parent, before the include: <assert.h>, <stdbool.h>,
 * <stdint.h>, <stdlib.h>, <string.h>, velo/bitops.h,
 * velo/collections/ptrie.h, velo/lib/ptrie_pool.h, WIDTH, MAX_LEVELS,
 * VIRT_BITS and word_t (one slot word).
 */

#ifndef VELO_PTRIE_C_FRAGMENT
#error "include only from ptrie.c"
#endif

/* The branch bitmap needs one bit per branch: a 32-bit word suffices for
 * WIDTH 5, but WIDTH 6 (64 branches) needs 64 bits. */
#if WIDTH <= 5
typedef uint32_t pt_bitmap_t;
#else
typedef uint64_t pt_bitmap_t;
#endif

_Static_assert(sizeof(word_t) == sizeof(uint64_t),
               "a slot word holds a key word");
_Static_assert(sizeof(pt_bitmap_t) <= sizeof(word_t),
               "a bucket mask fits one slot word");

/* K-BUCKET LEAVES, -DVELO_PTRIE_KB=K: a study configuration, 0 (the default)
 * compiles them out (docs/ptrie/README.md "K-bucket leaves"). In a PLAIN trie
 * a subtree of 2..K keys that is not one deepest node is ONE bucket block,
 * at the root too: its value words, then each key's suffix (the path bits
 * below the bucket's level) at one byte width per block, sorted by path. A
 * parent's child word (and the root word) to a bucket carries PT_KB_CHILD.
 * The shape stays canonical: every subtree a write changes there is rebuilt
 * by one builder (pt_kb_make, and pt_bulk_node for a bulk build). */
#ifndef VELO_PTRIE_KB
#define VELO_PTRIE_KB 0
#endif
#define PT_KB VELO_PTRIE_KB
#if PT_KB != 0 && (PT_KB < 2 || PT_KB > 64)
#error "VELO_PTRIE_KB is 0 or 2..64"
#endif
#if PT_KB &&                                                                   \
    (!defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "the K-bucket suffix read assumes little-endian"
#endif

/* -------------------------------------------------------------------------- */
/*                                 THE MODEL */
/* -------------------------------------------------------------------------- */

/* What a trie stores per key, which decides its deepest nodes' layout (an
 * internal node is the same in every trie). A PLAIN trie's path is the key
 * itself, so it stores no key; a KEYED trie's path is ops.hash(key), and each
 * of its keys is stored in its deepest node, beside its value (none in a
 * set). Every call below that reads or builds a deepest node takes it. */
typedef struct {
    bool keys_only; /* no value stored (a set) */
    bool keyed;
    bool holds_values;                /* the trie references its values */
    velo_ptrie_key_ops_t ops;         /* keyed only */
    velo_ptrie_value_ops_t value_ops; /* holds_values only */
    void *ctx;                        /* every op's first argument */
} pt_model_t;

/* The 64-bit path of @p key. */
static inline uint64_t
pt_model_path(const pt_model_t *m, uint64_t key)
{
    return m->keyed ? m->ops.hash(m->ctx, key) : key;
}

/* Do key words @p a and @p b name one key? */
static inline bool
pt_model_eq(const pt_model_t *m, uint64_t a, uint64_t b)
{
    return m->keyed ? m->ops.eq(m->ctx, a, b) : a == b;
}

/* Words of one ENTRY (a key's slot in a deepest node or a bucket): the key
 * word when keyed, then the value word unless keys-only. */
static inline unsigned
pt_model_entry_words(const pt_model_t *m)
{
    return (m->keyed ? 1u : 0u) + (m->keys_only ? 0u : 1u);
}

/* -------------------------------------------------------------------------- */
/*                                 THE LAYOUT */
/* -------------------------------------------------------------------------- */

/* A node: a compressed prefix of some levels, then one 2^WIDTH-way branch.
 * `pt_bitmap` records the present branches; `pt_slots` holds only those,
 * densely packed in branch order and addressed by the popcount of the bitmap
 * below the branch index (the HAMT trick).
 *
 * `pt_meta` packs the prefix, right-aligned in its low PT_PREFIX_BITS bits,
 * and the prefix length in levels in the PT_LEN_BITS above it, the same
 * arrangement at both widths. The longest prefix is a root chain's
 * (MAX_LEVELS-1 levels), whose top VIRT_BITS-64 bits are the virtual key's
 * always-zero high bits, so PT_PREFIX_BITS is 59 at WIDTH 5 and 58 at
 * WIDTH 6. The header is 16 bytes at both widths.
 *
 * A DEEPEST node's slots are one ENTRY per branch (pt_model_entry_words),
 * and the top bit of `pt_meta`, PT_META_VARIANT, is its layout variant, read
 * with the model:
 * - plain map: the entry is the value word; the bit is clear.
 * - plain set: HEADER-ONLY, the bit set: no slots, the bitmap is the
 *   membership, and a present branch reads as PT_PRESENT.
 * - keyed: the entry is the key word (and the value word in a map). The bit
 *   says a BUCKET MASK leads the slots: one word whose bit i marks branch i
 *   as a collision BUCKET, its entry's first word then pointing at a
 *   pt_bucket_t of every key that shares the full 64-bit path. With no
 *   collision the bit is clear and the node holds no mask.
 *
 * An INTERNAL node's branch holds a child node, or INLINE the one key of a
 * subtree that would hold exactly one key and no bucket (CHAMP-style): its
 * INLINE ENTRY, the FULL key word then the value word (the key word alone in
 * a set), so a hit compares the key in the parent. Every such subtree below
 * the root is inline, so a removal leaves the shape a fresh build of the
 * remaining keys has. A node with inline branches has the INLINE mark, and
 * its slots are [datamap][inline entries][child pointers]: the DATAMAP word's
 * bit i marks branch i inline, the entries and the pointers each in branch
 * order. On an internal node PT_META_VARIANT says its entries are one word
 * (a set). The INLINE mark is pt_meta's bit 62 at WIDTH 6 (PT_META_INLINE,
 * the bit the prefix and its length leave), and at WIDTH 5, whose prefix
 * leaves none, the bit above the 32 branch bits of `pt_bitmap`
 * (PT_BITMAP_INLINE). Every W6 header bit is then in use; W5 keeps the
 * bitmap word's bits 33-63 free. */
#define PT_PREFIX_BITS ((MAX_LEVELS - 1) * WIDTH - (VIRT_BITS - 64))
#define PT_LEN_BITS 4
#define PT_META_VARIANT ((uint64_t)1 << 63)
#if WIDTH <= 5
#define PT_BITMAP_INLINE ((uint64_t)1 << 32)
#else
#define PT_META_INLINE ((uint64_t)1 << 62)
#endif

/* The value word a present key of a set reads as. */
#define PT_PRESENT ((word_t)1)
_Static_assert(PT_PRESENT == 1, "ptrie.h promises find answers 1 in a set");

/* The value word a key stores for @p value: PT_PRESENT in a set. */
static inline word_t
pt_model_value(const pt_model_t *m, word_t value)
{
    return m->keys_only ? PT_PRESENT : value;
}

_Static_assert(MAX_LEVELS - 1 < (1 << PT_LEN_BITS),
               "the prefix length fits its field");
#if WIDTH <= 5
_Static_assert(PT_PREFIX_BITS + PT_LEN_BITS == 63,
               "the prefix, its length and the variant bit fill one word");
#else
_Static_assert(PT_PREFIX_BITS + PT_LEN_BITS == 62,
               "the prefix, its length, the inline mark and the variant bit "
               "fill one word");
#endif

/* `pt_bitmap` is a word at both widths: WIDTH 6 needs every bit for its
 * branches, and WIDTH 5 keeps the INLINE mark above its 32 (the padding a
 * 32-bit bitmap would leave before `pt_meta`). */
typedef struct velo_ptrie_node {
    uint64_t pt_bitmap;
    uint64_t pt_meta;
    word_t pt_slots[]; /* see above: per node kind */
} velo_ptrie_node_t;

_Static_assert(sizeof(velo_ptrie_node_t) == 16, "a node header is 16 bytes");

/* An internal node's flags, as pt_node_alloc takes them: it holds inline
 * entries; they are one word each. */
#define PT_FLAG_INLINE 1u
#define PT_FLAG_ENTRY1 2u

/* A collision bucket: the entries (at least two) of keys whose paths are
 * equal, in no order. Immutable once published, like a node; a deepest node
 * copied around it shares it. */
typedef struct {
    uint32_t pt_len;
    uint32_t pt_entry_words;
    word_t pt_words[]; /* pt_len entries of pt_entry_words words */
} pt_bucket_t;

/* The shape of a node's slots. */
typedef struct {
    unsigned entry_words; /* per present branch */
    bool mask;            /* a bucket mask word leads them */
} pt_shape_t;

static inline unsigned
pt_popcount(pt_bitmap_t x)
{
    return velo_bit_popcount64((uint64_t)x);
}

static inline pt_bitmap_t
pt_branch_bit(unsigned index)
{
    return (pt_bitmap_t)1 << index;
}

/* Dense slot of branch @p index: the present branches below it. */
static inline unsigned
pt_slot(pt_bitmap_t bitmap, unsigned index)
{
    return pt_popcount(bitmap & (pt_branch_bit(index) - 1));
}

/* -------------------------------------------------------------------------- */
/*                               HEADER DECODE */
/* -------------------------------------------------------------------------- */

/* Levels of compressed prefix before this node's branch. */
static inline unsigned
pt_node_prefix_len(const velo_ptrie_node_t *node)
{
    return (unsigned)(node->pt_meta >> PT_PREFIX_BITS) &
           ((1u << PT_LEN_BITS) - 1);
}

/* The prefix, right-aligned: pt_node_prefix_len(node) * WIDTH bits. */
static inline uint64_t
pt_node_prefix(const velo_ptrie_node_t *node)
{
    return node->pt_meta & (((uint64_t)1 << PT_PREFIX_BITS) - 1);
}

/* Levels this node's branch consumes: its branch index is that many levels
 * of the key, and its children start that many levels below the branch. */
static inline unsigned
pt_node_branch_levels(const velo_ptrie_node_t *node)
{
    (void)node;
    return 1;
}

/* The present branches (an internal node's inline ones included). */
static inline pt_bitmap_t
pt_node_bitmap(const velo_ptrie_node_t *node)
{
    return (pt_bitmap_t)node->pt_bitmap;
}

/* Number of present branches. */
static inline unsigned
pt_node_child_count(const velo_ptrie_node_t *node)
{
    return pt_popcount(pt_node_bitmap(node));
}

/* The flags (PT_FLAG_*) of @p node; a deepest node has none. */
static inline unsigned
pt_node_flags(const velo_ptrie_node_t *node)
{
#if WIDTH <= 5
    bool inl = (node->pt_bitmap & PT_BITMAP_INLINE) != 0;
#else
    bool inl = (node->pt_meta & PT_META_INLINE) != 0;
#endif
    if (!inl) {
        return 0;
    }
    return PT_FLAG_INLINE |
           ((node->pt_meta & PT_META_VARIANT) ? PT_FLAG_ENTRY1 : 0u);
}

static inline bool
pt_node_variant(const velo_ptrie_node_t *node)
{
    return (pt_node_flags(node) & PT_FLAG_INLINE) == 0 &&
           (node->pt_meta & PT_META_VARIANT) != 0;
}

/* The inline branches of an internal node (0: none). */
static inline pt_bitmap_t
pt_node_datamap(const velo_ptrie_node_t *node)
{
    return (pt_node_flags(node) & PT_FLAG_INLINE)
               ? (pt_bitmap_t)node->pt_slots[0]
               : 0;
}

/* Words of one inline entry of @p node. */
static inline unsigned
pt_node_inline_words(const velo_ptrie_node_t *node)
{
    return (pt_node_flags(node) & PT_FLAG_ENTRY1) ? 1u : 2u;
}

/* Slot index of an internal node's first child pointer. */
static inline unsigned
pt_node_child_base(const velo_ptrie_node_t *node)
{
    if ((pt_node_flags(node) & PT_FLAG_INLINE) == 0) {
        return 0;
    }
    return 1 + pt_popcount(pt_node_datamap(node)) * pt_node_inline_words(node);
}

/* The shape of @p node's slots in a trie of model @p m; @p deepest: its
 * branch indexes the key's last level. */
static inline pt_shape_t
pt_node_shape(const pt_model_t *m, const velo_ptrie_node_t *node, bool deepest)
{
    pt_shape_t shape = {1, false};
    if (deepest) {
        shape.entry_words = pt_model_entry_words(m);
        shape.mask = m->keyed && pt_node_variant(node);
    }
    return shape;
}

/* Slot words of a node of @p nbranches branches and shape @p shape. */
static inline unsigned
pt_shape_words(pt_shape_t shape, unsigned nbranches)
{
    return (shape.mask ? 1u : 0u) + nbranches * shape.entry_words;
}

/* -------------------------------------------------------------------------- */
/*                         CHILD ACCESS (INTERNAL NODES) */
/* -------------------------------------------------------------------------- */

/* Is branch @p index present? */
static inline bool
pt_node_has_child(const velo_ptrie_node_t *node, unsigned index)
{
    return (pt_node_bitmap(node) & pt_branch_bit(index)) != 0;
}

/* Is present branch @p index of an internal node an inline entry? */
static inline bool
pt_node_is_inline(const velo_ptrie_node_t *node, unsigned index)
{
    return (pt_node_datamap(node) & pt_branch_bit(index)) != 0;
}

/* Child NODES (not inline entries) of an internal node. */
static inline unsigned
pt_node_node_count(const velo_ptrie_node_t *node)
{
    return pt_popcount(pt_node_bitmap(node) & ~pt_node_datamap(node));
}

/* The child node at present, non-inline branch @p index of an internal
 * node. */
static inline word_t
pt_node_get_child(const velo_ptrie_node_t *node, unsigned index)
{
    assert(pt_node_has_child(node, index));
    assert(!pt_node_variant(node));
    assert(!pt_node_is_inline(node, index));
    pt_bitmap_t dm = pt_node_datamap(node);
    return node->pt_slots[pt_node_child_base(node) +
                          pt_slot(pt_node_bitmap(node) & ~dm, index)];
}

/* Overwrite the child at present, non-inline branch @p index of an internal
 * node the caller built and has not published. */
static inline void
pt_node_set_child(velo_ptrie_node_t *node, unsigned index, word_t child)
{
    assert(pt_node_has_child(node, index));
    assert(!pt_node_variant(node));
    assert(!pt_node_is_inline(node, index));
    pt_bitmap_t dm = pt_node_datamap(node);
    node->pt_slots[pt_node_child_base(node) +
                   pt_slot(pt_node_bitmap(node) & ~dm, index)] = child;
}

/* The @p i-th child NODE of an internal node in branch order,
 * i < pt_node_node_count(node). */
static inline word_t
pt_node_child_at(const velo_ptrie_node_t *node, unsigned i)
{
    assert(i < pt_node_node_count(node));
    assert(!pt_node_variant(node));
    return node->pt_slots[pt_node_child_base(node) + i];
}

/* Inline entries of an internal node. */
static inline unsigned
pt_node_inline_count(const velo_ptrie_node_t *node)
{
    return pt_popcount(pt_node_datamap(node));
}

/* The @p i-th inline entry of an internal node in branch order. */
static inline const word_t *
pt_node_inline_at(const velo_ptrie_node_t *node, unsigned i)
{
    assert(i < pt_node_inline_count(node));
    return node->pt_slots + 1 + (size_t)i * pt_node_inline_words(node);
}

/* The inline entry at branch @p index of an internal node. */
static inline const word_t *
pt_node_inline_entry(const velo_ptrie_node_t *node, unsigned index)
{
    assert(pt_node_is_inline(node, index));
    return pt_node_inline_at(node, pt_slot(pt_node_datamap(node), index));
}

/* Words of an inline entry in a trie of model @p m: the key word, then the
 * value word unless a set. */
static inline unsigned
pt_model_inline_words(const pt_model_t *m)
{
    return m->keys_only ? 1u : 2u;
}

/* Is the inline @p entry the entry of @p key? */
static inline bool
pt_inline_is(const pt_model_t *m, const word_t *entry, uint64_t key)
{
    return m->keyed ? m->ops.eq(m->ctx, (uint64_t)entry[0], key)
                    : (uint64_t)entry[0] == key;
}

/* The value word the inline @p entry holds (PT_PRESENT in a set). */
static inline word_t
pt_inline_value(const pt_model_t *m, const word_t *entry)
{
    return m->keys_only ? PT_PRESENT : entry[1];
}

/* -------------------------------------------------------------------------- */
/*                         ENTRIES (DEEPEST NODES) */
/* -------------------------------------------------------------------------- */

/* The bucket mask of a deepest node of shape @p shape (0: none). */
static inline pt_bitmap_t
pt_leaf_mask(const velo_ptrie_node_t *node, pt_shape_t shape)
{
    return shape.mask ? (pt_bitmap_t)node->pt_slots[0] : 0;
}

/* The entries of present branch @p index: *@p n of them at *@p entries (its
 * bucket's when the branch is one). Returns the bucket, or NULL. */
static inline const pt_bucket_t *
pt_leaf_branch(const velo_ptrie_node_t *node, pt_shape_t shape, unsigned index,
               const word_t **entries, unsigned *n)
{
    assert(pt_node_has_child(node, index));
    const word_t *entry = &node->pt_slots[(shape.mask ? 1u : 0u) +
                                          pt_slot(pt_node_bitmap(node), index) *
                                              shape.entry_words];
    if ((pt_leaf_mask(node, shape) & pt_branch_bit(index)) != 0) {
        const pt_bucket_t *bucket = (const pt_bucket_t *)entry[0];
        *entries = bucket->pt_words;
        *n = bucket->pt_len;
        return bucket;
    }
    *entries = entry;
    *n = 1;
    return NULL;
}

/* Is @p entry the entry of @p key? A plain trie's path is the key, so its
 * one entry per branch always is. */
static inline bool
pt_entry_is(const pt_model_t *m, const word_t *entry, uint64_t key)
{
    return !m->keyed || m->ops.eq(m->ctx, (uint64_t)entry[0], key);
}

/* The value word @p entry holds (PT_PRESENT in a set). */
static inline word_t
pt_entry_value(const pt_model_t *m, const word_t *entry)
{
    return m->keys_only ? PT_PRESENT : entry[m->keyed ? 1 : 0];
}

/* Look up @p key at present branch @p index of the deepest node @p node:
 * true with its value word in *@p value, false when the branch holds only
 * other keys (a keyed trie's colliding path). */
static bool
pt_leaf_find(const pt_model_t *m, const velo_ptrie_node_t *node, unsigned index,
             uint64_t key, word_t *value)
{
    pt_shape_t shape = pt_node_shape(m, node, true);
    const word_t *entries;
    unsigned n;
    (void)pt_leaf_branch(node, shape, index, &entries, &n);
    for (unsigned i = 0; i < n; i++) {
        const word_t *entry = entries + (size_t)i * shape.entry_words;
        if (pt_entry_is(m, entry, key)) {
            *value = pt_entry_value(m, entry);
            return true;
        }
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/*                                  BLOCKS */
/* -------------------------------------------------------------------------- */
/* PT_NODE_ALLOC(size) / PT_NODE_RELEASE(node, size) are the allocator every
 * block (node or bucket) goes through: the process-wide node pool
 * (velo/lib/ptrie_pool.h). A test that compiles ptrie.c in may define them
 * to count (tests/unit/test_ptrie_node_release.c). */
#ifndef PT_NODE_ALLOC
#define PT_NODE_ALLOC velo_ptrie_pool_alloc
#endif
#ifndef PT_NODE_RELEASE
#define PT_NODE_RELEASE velo_ptrie_pool_free
#endif

/* A BLOCK: a node or bucket address whose low bits say how to size it, so
 * one release (pt_block_destroy, the QSBR retire callback too) frees every
 * kind without the model. A pool block is aligned past the tag. */
typedef uintptr_t pt_block_t;

#define PT_BLK_NODE 0u   /* sized by its header: internal, or a plain leaf */
#define PT_BLK_LEAF1 1u  /* a keyed trie's deepest node, 1-word entries */
#define PT_BLK_LEAF2 2u  /* a keyed trie's deepest node, 2-word entries */
#define PT_BLK_BUCKET 3u /* sized by its header */
#define PT_BLK_TAGS ((uintptr_t)3)

_Static_assert(_Alignof(velo_ptrie_node_t) > PT_BLK_TAGS &&
                   _Alignof(pt_bucket_t) > PT_BLK_TAGS,
               "a block's low bits are free for its tag");

static inline void *
pt_block_addr(pt_block_t block)
{
    return (void *)(block & ~PT_BLK_TAGS);
}

/* The tag of a node of a trie of model @p m. */
static inline unsigned
pt_node_tag(const pt_model_t *m, bool deepest)
{
    return deepest && m->keyed ? PT_BLK_LEAF1 + pt_model_entry_words(m) - 1
                               : PT_BLK_NODE;
}

/* The block of @p node in a trie of model @p m. */
static inline pt_block_t
pt_node_block(const pt_model_t *m, const velo_ptrie_node_t *node, bool deepest)
{
    return (pt_block_t)node | pt_node_tag(m, deepest);
}

/* Bytes of a node of @p nbranches branches and shape @p shape. */
static inline size_t
pt_node_size(pt_shape_t shape, unsigned nbranches)
{
    return sizeof(velo_ptrie_node_t) +
           (size_t)pt_shape_words(shape, nbranches) * sizeof(word_t);
}

static inline size_t
pt_bucket_size(unsigned len, unsigned entry_words)
{
    return sizeof(pt_bucket_t) + (size_t)len * entry_words * sizeof(word_t);
}

/* Bytes of the internal node @p node: its datamap and inline entries, then
 * its child pointers. A plain map's deepest node, one value word per branch
 * and no flags, has the same size. */
static inline size_t
pt_inode_bytes(const velo_ptrie_node_t *node)
{
    return sizeof(velo_ptrie_node_t) +
           (size_t)(pt_node_child_base(node) + pt_node_node_count(node)) *
               sizeof(word_t);
}

/* Bytes @p node occupies in a trie of model @p m (before any allocator
 * rounding); its buckets are blocks of their own. */
static inline size_t
pt_node_bytes(const pt_model_t *m, const velo_ptrie_node_t *node, bool deepest)
{
    if (!deepest) {
        return pt_inode_bytes(node);
    }
    return pt_node_size(pt_node_shape(m, node, true),
                        pt_node_child_count(node));
}

/* The largest node: one leading word and 2^WIDTH two-word entries, an
 * internal node with every branch inline (behind its datamap) or a keyed
 * map's full deepest node (behind its bucket mask). Every node is a pool
 * block, the largest the pool's largest (1048 bytes at WIDTH 6); only a
 * bucket of many colliding keys can be larger, and goes to malloc. */
#define PT_NODE_MAX_BYTES                                                      \
    (sizeof(velo_ptrie_node_t) +                                               \
     (1 + 2 * ((size_t)1 << WIDTH)) * sizeof(word_t))
_Static_assert(PT_NODE_MAX_BYTES <= VELO_PTRIE_POOL_MAX_BLOCK,
               "every node is a pool block");
#if WIDTH == 6
_Static_assert(PT_NODE_MAX_BYTES == VELO_PTRIE_POOL_MAX_BLOCK,
               "the pool's largest block is the largest node");
#endif

#if PT_KB
/* A K-BUCKET is a pt_bucket_t whose pt_entry_words carries PT_KB_MARK, its
 * suffix width in bytes (bits 8-11) and its entry words (0 or 1): pt_len
 * value words, then pt_len suffixes of that width, packed and padded to a
 * word. */
#define PT_KB_MARK 0x80000000u
#define PT_KB_CHILD ((word_t)2)

static inline bool
pt_kb_is(word_t w)
{
    return (w & PT_KB_CHILD) != 0;
}

static inline const pt_bucket_t *
pt_kb_of(word_t w)
{
    return (const pt_bucket_t *)(uintptr_t)(w & ~PT_KB_CHILD);
}

static inline bool
pt_bucket_is_kb(const pt_bucket_t *b)
{
    return (b->pt_entry_words & PT_KB_MARK) != 0;
}

static inline unsigned
pt_kb_len(const pt_bucket_t *b)
{
    return b->pt_len;
}

static inline unsigned
pt_kb_width(const pt_bucket_t *b)
{
    return (b->pt_entry_words >> 8) & 0xfu;
}

static inline unsigned
pt_kb_ew(const pt_bucket_t *b)
{
    return b->pt_entry_words & 0xffu;
}

static inline size_t
pt_kb_size(unsigned n, unsigned width, unsigned ew)
{
    return sizeof(pt_bucket_t) + (size_t)n * ew * sizeof(word_t) +
           ((size_t)n * width + 7u) / 8u * sizeof(word_t);
}

/* The value word of entry @p i (PT_PRESENT in a set). */
static inline word_t
pt_kb_value(const pt_bucket_t *b, unsigned i)
{
    return pt_kb_ew(b) ? b->pt_words[i] : PT_PRESENT;
}

/* The suffix of entry @p i: one 8-byte load ending at the entry (the bytes
 * before it are the block's own: header, values or earlier suffixes). */
static inline uint64_t
pt_kb_suffix(const pt_bucket_t *b, unsigned i)
{
    unsigned w = pt_kb_width(b);
    const unsigned char *base =
        (const unsigned char *)(b->pt_words + (size_t)b->pt_len * pt_kb_ew(b));
    uint64_t x;
    memcpy(&x, base + (size_t)(i + 1) * w - 8, sizeof(x));
    return w == 8 ? x : x >> (64 - 8 * w);
}

/* Find suffix @p s: true with its value in *@p value. */
static inline bool
pt_kb_find(const pt_bucket_t *b, uint64_t s, word_t *value)
{
    unsigned w = pt_kb_width(b);
    if (w < 8 && (s >> (8 * w)) != 0) {
        return false;
    }
    unsigned n = pt_kb_len(b);
    for (unsigned i = 0; i < n; i++) {
        uint64_t x = pt_kb_suffix(b, i);
        if (x == s) {
            *value = pt_kb_value(b, i);
            return true;
        }
        if (x > s) {
            return false;
        }
    }
    return false;
}
#endif

/* Bytes of the block @p block (a node read through its tag). */
static size_t
pt_block_bytes(pt_block_t block)
{
    unsigned tag = (unsigned)(block & PT_BLK_TAGS);
    if (tag == PT_BLK_BUCKET) {
        const pt_bucket_t *bucket = (const pt_bucket_t *)pt_block_addr(block);
#if PT_KB
        if (pt_bucket_is_kb(bucket)) {
            return pt_kb_size(bucket->pt_len, pt_kb_width(bucket),
                              pt_kb_ew(bucket));
        }
#endif
        return pt_bucket_size(bucket->pt_len, bucket->pt_entry_words);
    }
    const velo_ptrie_node_t *node =
        (const velo_ptrie_node_t *)pt_block_addr(block);
    if (tag == PT_BLK_NODE) {
        /* A set variant bit here is a plain set's header-only leaf; else an
         * internal node, or a plain map's leaf, which sizes the same. */
        return pt_node_variant(node) ? sizeof(velo_ptrie_node_t)
                                     : pt_inode_bytes(node);
    }
    pt_shape_t shape = {tag, pt_node_variant(node)}; /* LEAF1, LEAF2 */
    return pt_node_size(shape, pt_node_child_count(node));
}

/* Release the block @p block (a pt_block_t; 0 is a no-op): the ONE release
 * of a node or a bucket, the QSBR retire callback included; a
 * velo_qsbr_free_fn. What a node points at is untouched. */
static void
pt_block_destroy(void *block)
{
    pt_block_t b = (pt_block_t)block;
    if (b != 0) {
        PT_NODE_RELEASE(pt_block_addr(b), pt_block_bytes(b));
    }
}

/* Release @p node, a node of a trie of model @p m. */
static inline void
pt_node_release(const pt_model_t *m, velo_ptrie_node_t *node, bool deepest)
{
    pt_block_destroy((void *)pt_node_block(m, node, deepest));
}

/* A stored key or value word's DEFERRED release: a QSBR callback takes one
 * pointer, so the release rides with its context and word in a pool block,
 * run and freed by pt_key_drop_run once the grace period has passed. One
 * record serves either kind (@c value says which), so a commit reserves
 * them before it knows which of its words each will carry. */
typedef struct {
    void (*release)(void *ctx, uint64_t key);
    void (*value_release)(void *ctx, uintptr_t value);
    void *ctx;
    uint64_t key; /* the word */
    bool value;   /* a value word (else a key word) */
} pt_key_drop_t;

/* A record for a later release of one of @p m's key or value words; NULL on
 * allocation failure. Free an unused one with pt_key_drop_free. */
static inline pt_key_drop_t *
pt_key_drop_alloc(const pt_model_t *m)
{
    pt_key_drop_t *drop = PT_NODE_ALLOC(sizeof(*drop));
    if (drop) {
        drop->release = m->ops.release;
        drop->value_release = m->value_ops.release;
        drop->ctx = m->ctx;
        drop->key = 0;
        drop->value = false;
    }
    return drop;
}

static inline void
pt_key_drop_free(pt_key_drop_t *drop)
{
    if (drop) {
        PT_NODE_RELEASE(drop, sizeof(*drop));
    }
}

/* Release the record's word and free the record; a velo_qsbr_free_fn. */
static void
pt_key_drop_run(void *record)
{
    pt_key_drop_t *drop = record;
    if (drop->value) {
        drop->value_release(drop->ctx, (uintptr_t)drop->key);
    } else {
        drop->release(drop->ctx, drop->key);
    }
    pt_key_drop_free(drop);
}

/* Release everything a LIVE deepest node owns but itself: its buckets, and
 * every key word and value word it stores when the model releases them.
 * Only the trie's destroy calls it: a displaced node shares its buckets,
 * keys and values with the live trie, so its release (pt_block_destroy)
 * frees the node alone. */
static void
pt_leaf_destroy_entries(const pt_model_t *m, velo_ptrie_node_t *node)
{
    if (!m->keyed && !m->holds_values) {
        return;
    }
    pt_shape_t shape = pt_node_shape(m, node, true);
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits != 0; bits &= bits - 1) {
        unsigned index = velo_bit_ctz64((uint64_t)bits);
        const word_t *entries;
        unsigned n;
        const pt_bucket_t *bucket =
            pt_leaf_branch(node, shape, index, &entries, &n);
        for (unsigned i = 0; i < n; i++) {
            const word_t *entry = entries + (size_t)i * shape.entry_words;
            if (m->keyed && m->ops.release) {
                m->ops.release(m->ctx, (uint64_t)entry[0]);
            }
            if (m->holds_values) {
                m->value_ops.release(m->ctx,
                                     (uintptr_t)pt_entry_value(m, entry));
            }
        }
        if (bucket) {
            pt_block_destroy((void *)((pt_block_t)bucket | PT_BLK_BUCKET));
        }
    }
}

/* The internal node's twin of pt_leaf_destroy_entries: its inline entries'
 * key and value words when the model releases them. */
static void
pt_inode_destroy_entries(const pt_model_t *m, velo_ptrie_node_t *node)
{
    if (!m->keyed && !m->holds_values) {
        return;
    }
    unsigned n = pt_node_inline_count(node);
    for (unsigned i = 0; i < n; i++) {
        const word_t *entry = pt_node_inline_at(node, i);
        if (m->keyed && m->ops.release) {
            m->ops.release(m->ctx, (uint64_t)entry[0]);
        }
        if (m->holds_values) {
            m->value_ops.release(m->ctx, (uintptr_t)pt_inline_value(m, entry));
        }
    }
}

/* -------------------------------------------------------------------------- */
/*                              THE ATTEMPT CHUNK */
/* -------------------------------------------------------------------------- */

/* THE ATTEMPT CHUNK: every block one write attempt builds. Until the attempt
 * publishes them they are its alone, so abandoning it (pt_chunk_reset) hands
 * them straight back to the pool: an unpublished block never reaches QSBR.
 * Publishing them (pt_chunk_keep) only forgets them, and one the attempt
 * itself displaced again is released at once (pt_chunk_release). One write
 * builds at most PT_BUILD_MAX blocks (a copy per level above the bottom,
 * and at the bottom at most three: a push-down's deepest node, its bucket
 * and the copy holding it), which a single op's chunk holds inline; a
 * multi-write attempt's log grows on the heap (pt_chunk_reserve). The chunk
 * also carries the trie's model, which shapes every deepest node it builds. */
#if PT_KB
/* A K-bucket write rebuilds a subtree of up to K+1 keys: at most 2(K+1)
 * blocks below the copied path. */
#define PT_BUILD_MAX (MAX_LEVELS + 2 * (PT_KB + 1) + 2)
#else
#define PT_BUILD_MAX (MAX_LEVELS + 2)
#endif

typedef struct {
    pt_block_t *blocks; /* inline, or the heap log */
    unsigned len;       /* entries, released ones (0) included */
    unsigned cap;
    const pt_model_t *model;
    pt_block_t inline_blocks[PT_BUILD_MAX];
    /* SPARES: a lost single op's blocks its retry rebuilds (pt_chunk_spare),
     * each with its size; an allocation of the same size takes one before
     * the pool. Never published, so each is the chunk's alone. */
    unsigned nspare;
    void *spare[PT_BUILD_MAX];
    size_t spare_bytes[PT_BUILD_MAX];
} pt_chunk_t;

static inline void
pt_chunk_init(pt_chunk_t *chunk, const pt_model_t *model)
{
    chunk->blocks = chunk->inline_blocks;
    chunk->len = 0;
    chunk->cap = PT_BUILD_MAX;
    chunk->model = model;
    chunk->nspare = 0;
}

/* Entries from @p mark on become spares (a single op's chunk: the spares
 * fit), the log ends at @p mark. */
static void
pt_chunk_spare(pt_chunk_t *chunk, unsigned mark)
{
    for (unsigned i = mark; i < chunk->len; i++) {
        pt_block_t b = chunk->blocks[i];
        if (b != 0) {
            assert(chunk->nspare < PT_BUILD_MAX);
            chunk->spare[chunk->nspare] = pt_block_addr(b);
            chunk->spare_bytes[chunk->nspare] = pt_block_bytes(b);
            chunk->nspare++;
        }
    }
    chunk->len = mark;
}

/* Release the spares no allocation took. */
static void
pt_chunk_spare_drop(pt_chunk_t *chunk)
{
    for (unsigned i = 0; i < chunk->nspare; i++) {
        PT_NODE_RELEASE(chunk->spare[i], chunk->spare_bytes[i]);
    }
    chunk->nspare = 0;
}

/* A spare of exactly @p size bytes, taken; NULL when none is. */
static void *
pt_chunk_spare_take(pt_chunk_t *chunk, size_t size)
{
    for (unsigned i = 0; i < chunk->nspare; i++) {
        if (chunk->spare_bytes[i] == size) {
            void *block = chunk->spare[i];
            chunk->nspare--;
            chunk->spare[i] = chunk->spare[chunk->nspare];
            chunk->spare_bytes[i] = chunk->spare_bytes[chunk->nspare];
            return block;
        }
    }
    return NULL;
}

/* Room for one more write's blocks; false on allocation failure. */
static bool
pt_chunk_reserve(pt_chunk_t *chunk)
{
    if (chunk->cap - chunk->len >= PT_BUILD_MAX) {
        return true;
    }
    unsigned cap = chunk->cap * 2;
    pt_block_t *blocks;
    if (chunk->blocks == chunk->inline_blocks) {
        blocks = (pt_block_t *)malloc((size_t)cap * sizeof(*blocks));
        if (blocks) {
            memcpy(blocks, chunk->inline_blocks,
                   (size_t)chunk->len * sizeof(*blocks));
        }
    } else {
        blocks =
            (pt_block_t *)realloc(chunk->blocks, (size_t)cap * sizeof(*blocks));
    }
    if (!blocks) {
        return false;
    }
    chunk->blocks = blocks;
    chunk->cap = cap;
    return true;
}

/* Abandon: release every block the attempt built, and every spare. */
static void
pt_chunk_reset(pt_chunk_t *chunk)
{
    for (unsigned i = 0; i < chunk->len; i++) {
        pt_block_destroy((void *)chunk->blocks[i]);
    }
    chunk->len = 0;
    pt_chunk_spare_drop(chunk);
}

/* Published: the blocks now belong to the trie. */
static inline void
pt_chunk_keep(pt_chunk_t *chunk)
{
    chunk->len = 0;
}

/* The address of entry @p i (NULL once released). */
static inline const void *
pt_chunk_addr(const pt_chunk_t *chunk, unsigned i)
{
    assert(i < chunk->len);
    return pt_block_addr(chunk->blocks[i]);
}

/* Release entry @p i, a block the attempt built and displaced again. */
static inline void
pt_chunk_release(pt_chunk_t *chunk, unsigned i)
{
    assert(i < chunk->len && chunk->blocks[i] != 0);
    pt_block_destroy((void *)chunk->blocks[i]);
    chunk->blocks[i] = 0;
}

/* Free the heap log (the blocks must be kept or reset first). */
static void
pt_chunk_fini(pt_chunk_t *chunk)
{
    assert(chunk->len == 0 && chunk->nspare == 0);
    if (chunk->blocks != chunk->inline_blocks) {
        free(chunk->blocks);
    }
    chunk->blocks = chunk->inline_blocks;
    chunk->cap = PT_BUILD_MAX;
}

/* The word a present key reads as, for a stored @p value. */
static inline word_t
pt_chunk_value(const pt_chunk_t *chunk, word_t value)
{
    return pt_model_value(chunk->model, value);
}

/* A block of @p size bytes logged in @p chunk under @p tag. */
static void *
pt_chunk_alloc(pt_chunk_t *chunk, size_t size, unsigned tag)
{
    assert(chunk->len < chunk->cap);
    void *block = chunk->nspare != 0 ? pt_chunk_spare_take(chunk, size) : NULL;
    if (!block) {
        block = PT_NODE_ALLOC(size);
    }
    if (block) {
        assert(((uintptr_t)block & PT_BLK_TAGS) == 0);
        chunk->blocks[chunk->len++] = (pt_block_t)block | tag;
    }
    return block;
}

/* -------------------------------------------------------------------------- */
/*                                 BUILDERS */
/* -------------------------------------------------------------------------- */

/* A node of @p chunk with the branches of @p bitmap, a complete header and
 * room for @p words slot words, unfilled; @p deepest says which shape;
 * @p flags are an internal node's PT_FLAG_* (a deepest node's are 0). */
static velo_ptrie_node_t *
pt_node_alloc(pt_chunk_t *chunk, bool deepest, bool variant, unsigned flags,
              unsigned prefix_len, uint64_t prefix, pt_bitmap_t bitmap,
              unsigned words)
{
    velo_ptrie_node_t *node = pt_chunk_alloc(
        chunk, sizeof(velo_ptrie_node_t) + (size_t)words * sizeof(word_t),
        pt_node_tag(chunk->model, deepest));
    if (!node) {
        return NULL;
    }
    assert(prefix_len < (1u << PT_LEN_BITS));
    assert((prefix >> PT_PREFIX_BITS) == 0);
    assert(deepest || !variant);
    assert(!deepest || flags == 0);
    assert(!variant || flags == 0);
    assert((flags & PT_FLAG_ENTRY1) == 0 || (flags & PT_FLAG_INLINE) != 0);
    node->pt_bitmap = bitmap;
    node->pt_meta = prefix | ((uint64_t)prefix_len << PT_PREFIX_BITS) |
                    (variant || (flags & PT_FLAG_ENTRY1) ? PT_META_VARIANT : 0);
    if (flags & PT_FLAG_INLINE) {
#if WIDTH <= 5
        node->pt_bitmap |= PT_BITMAP_INLINE;
#else
        node->pt_meta |= PT_META_INLINE;
#endif
    }
    return node;
}

/* Copy @p src_slots (the entries of @p src_bitmap) into @p dst (those of
 * @p dst_bitmap), every branch but @p index, the one branch the two bitmaps
 * may differ in; @p entry_words words per entry. */
static void
pt_copy_entries(word_t *dst, pt_bitmap_t dst_bitmap, const word_t *src_slots,
                pt_bitmap_t src_bitmap, unsigned index, unsigned entry_words)
{
    assert(((dst_bitmap ^ src_bitmap) & ~pt_branch_bit(index)) == 0);
    unsigned below = pt_slot(src_bitmap, index);
    unsigned src_has = (src_bitmap & pt_branch_bit(index)) ? 1u : 0u;
    unsigned dst_has = (dst_bitmap & pt_branch_bit(index)) ? 1u : 0u;
    unsigned above = pt_popcount(src_bitmap) - below - src_has;
    if (below > 0) {
        memcpy(dst, src_slots, (size_t)below * entry_words * sizeof(word_t));
    }
    if (above > 0) {
        memcpy(dst + (size_t)(below + dst_has) * entry_words,
               src_slots + (size_t)(below + src_has) * entry_words,
               (size_t)above * entry_words * sizeof(word_t));
    }
}

/* What a branch of an internal node holds after a write: nothing, a child
 * node, or an inline entry of pt_model_inline_words words. */
enum { PT_SUB_NONE, PT_SUB_NODE, PT_SUB_ENTRY };
typedef struct {
    unsigned kind;
    word_t node;     /* PT_SUB_NODE */
    word_t entry[2]; /* PT_SUB_ENTRY: the key word, then the value word */
} pt_sub_t;

/* The flags of an internal node with inline branches @p dm. */
static inline unsigned
pt_inode_flags(const pt_model_t *m, pt_bitmap_t dm)
{
    if (dm == 0) {
        return 0;
    }
    return PT_FLAG_INLINE |
           (pt_model_inline_words(m) == 1 ? PT_FLAG_ENTRY1 : 0u);
}

/* Copy of the internal node @p src with branch @p index set to @p sub (a
 * node or an inline entry, added when absent) or removed (PT_SUB_NONE;
 * @p src keeps another branch). */
static velo_ptrie_node_t *
pt_node_with_sub(pt_chunk_t *chunk, const velo_ptrie_node_t *src,
                 unsigned index, const pt_sub_t *sub)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_inline_words(m);
    pt_bitmap_t bit = pt_branch_bit(index);
    pt_bitmap_t bm = pt_node_bitmap(src);
    pt_bitmap_t dm = pt_node_datamap(src);
    pt_bitmap_t bm2 = sub->kind == PT_SUB_NONE ? bm & ~bit : bm | bit;
    pt_bitmap_t dm2 = sub->kind == PT_SUB_ENTRY ? dm | bit : dm & ~bit;
    assert(bm2 != 0);
    pt_bitmap_t nm = bm & ~dm;
    pt_bitmap_t nm2 = bm2 & ~dm2;
    unsigned lead = dm2 ? 1u + pt_popcount(dm2) * ew : 0u;
    velo_ptrie_node_t *node = pt_node_alloc(
        chunk, false, false, pt_inode_flags(m, dm2), pt_node_prefix_len(src),
        pt_node_prefix(src), bm2, lead + pt_popcount(nm2));
    if (!node) {
        return NULL;
    }
    word_t *dst = node->pt_slots;
    if (dm2) {
        dst[0] = (word_t)dm2;
        if (dm) {
            pt_copy_entries(dst + 1, dm2, src->pt_slots + 1, dm, index, ew);
        }
        if (sub->kind == PT_SUB_ENTRY) {
            memcpy(dst + 1 + (size_t)pt_slot(dm2, index) * ew, sub->entry,
                   (size_t)ew * sizeof(word_t));
        }
    }
    pt_copy_entries(dst + lead, nm2, src->pt_slots + pt_node_child_base(src),
                    nm, index, 1);
    if (sub->kind == PT_SUB_NODE) {
        dst[lead + pt_slot(nm2, index)] = sub->node;
    }
    return node;
}

/* An internal node of the @p nb distinct branches @p idx, branch idx[k]
 * holding @p subs[k] (a node or an inline entry), in any order. A bulk build
 * makes each node once, at its final size, through this. */
static velo_ptrie_node_t *
pt_node_create_n(pt_chunk_t *chunk, unsigned prefix_len, uint64_t prefix,
                 unsigned nb, const unsigned *idx, const pt_sub_t *subs)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_inline_words(m);
    pt_bitmap_t bm = 0;
    pt_bitmap_t dm = 0;
    for (unsigned k = 0; k < nb; k++) {
        assert(subs[k].kind != PT_SUB_NONE);
        assert((bm & pt_branch_bit(idx[k])) == 0);
        bm |= pt_branch_bit(idx[k]);
        if (subs[k].kind == PT_SUB_ENTRY) {
            dm |= pt_branch_bit(idx[k]);
        }
    }
    assert(pt_popcount(bm) >= 2);
    pt_bitmap_t nm = bm & ~dm;
    unsigned lead = dm ? 1u + pt_popcount(dm) * ew : 0u;
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, false, false, pt_inode_flags(m, dm), prefix_len,
                      prefix, bm, lead + pt_popcount(nm));
    if (!node) {
        return NULL;
    }
    word_t *dst = node->pt_slots;
    if (dm) {
        dst[0] = (word_t)dm;
    }
    for (unsigned k = 0; k < nb; k++) {
        if (subs[k].kind == PT_SUB_ENTRY) {
            memcpy(dst + 1 + (size_t)pt_slot(dm, idx[k]) * ew, subs[k].entry,
                   (size_t)ew * sizeof(word_t));
        } else {
            dst[lead + pt_slot(nm, idx[k])] = subs[k].node;
        }
    }
    return node;
}

/* An internal node with two distinct branches @p ia -> @p sa and
 * @p ib -> @p sb (each a node or an inline entry). */
static velo_ptrie_node_t *
pt_node_create2(pt_chunk_t *chunk, unsigned prefix_len, uint64_t prefix,
                unsigned ia, const pt_sub_t *sa, unsigned ib,
                const pt_sub_t *sb)
{
    assert(ia != ib);
    const unsigned idx[2] = {ia, ib};
    const pt_sub_t subs[2] = {*sa, *sb};
    return pt_node_create_n(chunk, prefix_len, prefix, 2, idx, subs);
}

/* Slot words of @p src, a node of a trie of model @p m. */
static inline unsigned
pt_node_slot_words(const pt_model_t *m, const velo_ptrie_node_t *src,
                   bool deepest)
{
    if (!deepest) {
        return pt_node_child_base(src) + pt_node_node_count(src);
    }
    return pt_shape_words(pt_node_shape(m, src, deepest),
                          pt_node_child_count(src));
}

/* Copy of @p src with the same branches and slots under a new prefix. */
static velo_ptrie_node_t *
pt_node_dup_with_prefix(pt_chunk_t *chunk, const velo_ptrie_node_t *src,
                        bool deepest, unsigned prefix_len, uint64_t prefix)
{
    unsigned words = pt_node_slot_words(chunk->model, src, deepest);
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, deepest, deepest && pt_node_variant(src),
                      deepest ? 0u : pt_node_flags(src), prefix_len, prefix,
                      pt_node_bitmap(src), words);
    if (!node) {
        return NULL;
    }
    memcpy(node->pt_slots, src->pt_slots, (size_t)words * sizeof(word_t));
    return node;
}

/* Exact copy of the internal node @p src. */
static velo_ptrie_node_t *
pt_node_dup(pt_chunk_t *chunk, const velo_ptrie_node_t *src)
{
    return pt_node_dup_with_prefix(chunk, src, false, pt_node_prefix_len(src),
                                   pt_node_prefix(src));
}

/* A copy of @p child that takes its parent's place: its prefix spells the
 * parent's prefix, the parent's branch @p index (to @p child) and its own
 * prefix, and it keeps its branches and slots; @p deepest is the child's. */
static velo_ptrie_node_t *
pt_node_fold_into_child(pt_chunk_t *chunk, const velo_ptrie_node_t *parent,
                        unsigned index, const velo_ptrie_node_t *child,
                        bool deepest)
{
    unsigned levels = pt_node_branch_levels(parent);
    unsigned child_plen = pt_node_prefix_len(child);
    unsigned plen = pt_node_prefix_len(parent) + levels + child_plen;
    uint64_t prefix = (((pt_node_prefix(parent) << (levels * WIDTH)) | index)
                       << (child_plen * WIDTH)) |
                      pt_node_prefix(child);
    return pt_node_dup_with_prefix(chunk, child, deepest, plen, prefix);
}

/* The leaf ENTRY (pt_model_entry_words) of an inline @p entry. */
static inline const word_t *
pt_inline_leaf_entry(const pt_model_t *m, const word_t *entry)
{
    return entry + (m->keyed ? 0 : 1);
}

/* A deepest node holding the two keys of inline entries @p ea at branch
 * @p ia and @p eb at @p ib (a bucket of both when ia == ib, keyed only). */
static velo_ptrie_node_t *
pt_leaf_create2(pt_chunk_t *chunk, unsigned prefix_len, uint64_t prefix,
                unsigned ia, const word_t *ea, unsigned ib, const word_t *eb)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_entry_words(m);
    const word_t *la = pt_inline_leaf_entry(m, ea);
    const word_t *lb = pt_inline_leaf_entry(m, eb);
    if (ia == ib) {
        assert(m->keyed);
        pt_bucket_t *bucket =
            pt_chunk_alloc(chunk, pt_bucket_size(2, ew), PT_BLK_BUCKET);
        if (!bucket) {
            return NULL;
        }
        bucket->pt_len = 2;
        bucket->pt_entry_words = ew;
        memcpy(bucket->pt_words, la, (size_t)ew * sizeof(word_t));
        memcpy(bucket->pt_words + ew, lb, (size_t)ew * sizeof(word_t));
        pt_shape_t shape = {ew, true};
        velo_ptrie_node_t *node =
            pt_node_alloc(chunk, true, true, 0, prefix_len, prefix,
                          pt_branch_bit(ia), pt_shape_words(shape, 1));
        if (!node) {
            return NULL;
        }
        word_t *dst = node->pt_slots;
        dst[0] = (word_t)pt_branch_bit(ia);
        dst[1] = (word_t)bucket;
        if (ew == 2) {
            dst[2] = 0;
        }
        return node;
    }
    pt_bitmap_t bm = pt_branch_bit(ia) | pt_branch_bit(ib);
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, true, m->keyed ? false : m->keys_only, 0,
                      prefix_len, prefix, bm, 2 * ew);
    if (!node) {
        return NULL;
    }
    if (ew > 0) {
        memcpy(node->pt_slots + (size_t)pt_slot(bm, ia) * ew, la,
               (size_t)ew * sizeof(word_t));
        memcpy(node->pt_slots + (size_t)pt_slot(bm, ib) * ew, lb,
               (size_t)ew * sizeof(word_t));
    }
    return node;
}

/* A PLAIN trie's deepest node of the branches @p bitmap (at least two):
 * @p values holds the value word of each present branch in ascending
 * branch order (NULL in a set, which stores none). */
static velo_ptrie_node_t *
pt_leaf_create_plain(pt_chunk_t *chunk, unsigned prefix_len, uint64_t prefix,
                     pt_bitmap_t bitmap, const word_t *values)
{
    const pt_model_t *m = chunk->model;
    assert(!m->keyed);
    assert(pt_popcount(bitmap) >= 2);
    unsigned words = m->keys_only ? 0u : pt_popcount(bitmap);
    velo_ptrie_node_t *node = pt_node_alloc(chunk, true, m->keys_only, 0,
                                            prefix_len, prefix, bitmap, words);
    if (node && words > 0) {
        memcpy(node->pt_slots, values, (size_t)words * sizeof(word_t));
    }
    return node;
}

/* Does the deepest node @p node hold exactly two keys, one of them @p key
 * (path @p path)? Then the survivor's inline entry goes to *@p entry (a plain
 * key spelled from @p path and its branch), the removed key's stored word
 * to *@p removed_key, and the bucket the node held (to displace), or 0, to
 * *@p bucket_out. */
static bool
pt_leaf_sole_after_remove(const pt_model_t *m, const velo_ptrie_node_t *node,
                          uint64_t path, uint64_t key, word_t entry[2],
                          uint64_t *removed_key, pt_block_t *bucket_out)
{
    *bucket_out = 0;
    pt_shape_t shape = pt_node_shape(m, node, true);
    unsigned total = 0;
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits != 0; bits &= bits - 1) {
        unsigned index = velo_bit_ctz64((uint64_t)bits);
        const word_t *entries;
        unsigned n;
        (void)pt_leaf_branch(node, shape, index, &entries, &n);
        total += n;
        if (total > 2) {
            return false;
        }
    }
    if (total != 2) {
        return false;
    }
    unsigned mine = (unsigned)(path & ((uint64_t)BRANCHES - 1));
    bool found_other = false;
    for (pt_bitmap_t bits = pt_node_bitmap(node); bits != 0; bits &= bits - 1) {
        unsigned index = velo_bit_ctz64((uint64_t)bits);
        const word_t *entries;
        unsigned n;
        const pt_bucket_t *bucket =
            pt_leaf_branch(node, shape, index, &entries, &n);
        if (bucket) {
            *bucket_out = (pt_block_t)bucket | PT_BLK_BUCKET;
        }
        for (unsigned i = 0; i < n; i++) {
            const word_t *e = entries + (size_t)i * shape.entry_words;
            bool is_key = m->keyed ? m->ops.eq(m->ctx, (uint64_t)e[0], key)
                                   : index == mine;
            if (is_key) {
                *removed_key = m->keyed ? (uint64_t)e[0] : key;
                continue;
            }
            found_other = true;
            if (m->keyed) {
                entry[0] = e[0];
                entry[1] = m->keys_only ? 0 : e[1];
            } else {
                entry[0] = (word_t)((path & ~((uint64_t)BRANCHES - 1)) | index);
                entry[1] = m->keys_only ? 0 : e[0];
            }
        }
    }
    assert(found_other);
    return found_other;
}

/* The one key of a ROOT deepest node (prefix from level 0) holding exactly
 * one entry and no bucket, as an inline entry; false if it holds more. */
static bool
pt_root_leaf_sole(const pt_model_t *m, const velo_ptrie_node_t *node,
                  word_t entry[2])
{
    if (pt_node_child_count(node) != 1) {
        return false;
    }
    pt_shape_t shape = pt_node_shape(m, node, true);
    assert(pt_node_bitmap(node) != 0);
    unsigned index = velo_bit_ctz64((uint64_t)pt_node_bitmap(node));
    const word_t *entries;
    unsigned n;
    if (pt_leaf_branch(node, shape, index, &entries, &n) != NULL) {
        return false;
    }
    if (m->keyed) {
        entry[0] = entries[0];
        entry[1] = m->keys_only ? 0 : entries[1];
    } else {
        entry[0] = (word_t)((pt_node_prefix(node) << WIDTH) | index);
        entry[1] = m->keys_only ? 0 : entries[0];
    }
    return true;
}

/* What one key's write did to its deepest node. */
typedef struct {
    velo_ptrie_node_t *node; /* the fresh node; NULL: the write emptied it */
    pt_block_t displaced;    /* the published bucket it replaced, or 0 */
    bool added;              /* the key was absent: its word is now stored */
    bool removed;            /* a stored key word left the trie: */
    uint64_t removed_key;    /* that word (keyed only) */
} pt_leaf_write_t;

/* Write @p key in the deepest node @p src at branch @p index: store
 * @p value under it (@p remove false: added, or its value replaced, its
 * stored key word kept) or remove it (it must be present). @p src NULL
 * builds a fresh node of prefix @p prefix_len / @p prefix (else they are
 * @p src's). A branch of one entry holds it inline; a second key on the
 * same path makes the branch a bucket, and a bucket left one entry folds
 * back inline. False on allocation failure (the partial work stays in
 * @p chunk). */
static bool
pt_leaf_write(pt_chunk_t *chunk, const velo_ptrie_node_t *src,
              unsigned prefix_len, uint64_t prefix, unsigned index,
              uint64_t key, bool remove, word_t value, pt_leaf_write_t *out)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_entry_words(m);
    pt_shape_t shape = {ew, false};
    pt_bitmap_t bitmap = 0;
    pt_bitmap_t mask = 0;
    const word_t *entries = NULL;
    unsigned n = 0;
    const pt_bucket_t *bucket = NULL;
    if (src) {
        shape = pt_node_shape(m, src, true);
        bitmap = pt_node_bitmap(src);
        mask = pt_leaf_mask(src, shape);
        prefix_len = pt_node_prefix_len(src);
        prefix = pt_node_prefix(src);
        if (pt_node_has_child(src, index)) {
            bucket = pt_leaf_branch(src, shape, index, &entries, &n);
        }
    }
    unsigned pos = n;
    for (unsigned i = 0; i < n; i++) {
        if (pt_entry_is(m, entries + (size_t)i * ew, key)) {
            pos = i;
            break;
        }
    }
    assert(!remove || pos < n);
    unsigned len = remove ? n - 1 : (pos < n ? n : n + 1);
    assert(m->keyed || len <= 1);

    out->node = NULL;
    out->displaced = bucket ? (pt_block_t)bucket | PT_BLK_BUCKET : 0;
    out->added = !remove && pos == n;
    out->removed = remove && m->keyed;
    out->removed_key = out->removed ? (uint64_t)entries[(size_t)pos * ew] : 0;

    /* The key's own entry after the write. */
    word_t mine[2] = {0, 0};
    if (m->keyed) {
        mine[0] = pos < n ? entries[(size_t)pos * ew] : (word_t)key;
    }
    if (!m->keys_only) {
        mine[ew - 1] = value;
    }

    /* The branch's slot words: its one entry, or its bucket. */
    word_t branch[2] = {0, 0};
    const word_t *branch_words = NULL;
    if (len == 1) {
        if (remove) {
            branch_words = entries + (size_t)(pos == 0 ? 1 : 0) * ew;
        } else {
            branch_words = mine;
        }
    } else if (len >= 2) {
        pt_bucket_t *fresh =
            pt_chunk_alloc(chunk, pt_bucket_size(len, ew), PT_BLK_BUCKET);
        if (!fresh) {
            return false;
        }
        fresh->pt_len = len;
        fresh->pt_entry_words = ew;
        word_t *dst = fresh->pt_words;
        for (unsigned i = 0; i < n; i++) {
            if (i == pos) {
                if (remove) {
                    continue;
                }
                memcpy(dst, mine, (size_t)ew * sizeof(word_t));
            } else {
                memcpy(dst, entries + (size_t)i * ew,
                       (size_t)ew * sizeof(word_t));
            }
            dst += ew;
        }
        if (pos == n) {
            memcpy(dst, mine, (size_t)ew * sizeof(word_t));
        }
        branch[0] = (word_t)fresh;
        branch_words = branch;
    }

    pt_bitmap_t new_bitmap = len > 0 ? bitmap | pt_branch_bit(index)
                                     : bitmap & ~pt_branch_bit(index);
    if (new_bitmap == 0) {
        return true; /* the node's last key went */
    }
    pt_bitmap_t new_mask =
        len >= 2 ? mask | pt_branch_bit(index) : mask & ~pt_branch_bit(index);
    pt_shape_t new_shape = {ew, new_mask != 0};
    bool variant = m->keyed ? new_mask != 0 : m->keys_only;
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, true, variant, 0, prefix_len, prefix, new_bitmap,
                      pt_shape_words(new_shape, pt_popcount(new_bitmap)));
    if (!node) {
        return false;
    }
    word_t *dst = node->pt_slots;
    if (new_shape.mask) {
        *dst++ = (word_t)new_mask;
    }
    if (ew > 0) {
        if (src) {
            pt_copy_entries(dst, new_bitmap,
                            src->pt_slots + (shape.mask ? 1 : 0), bitmap, index,
                            ew);
        }
        if (branch_words) {
            memcpy(dst + (size_t)pt_slot(new_bitmap, index) * ew, branch_words,
                   (size_t)ew * sizeof(word_t));
        }
    }
    out->node = node;
    return true;
}

#if PT_KB
/* A K-bucket of the @p n entries (@p paths sorted, @p values) of a subtree
 * whose suffixes start @p fixed bits below the top. */
static pt_bucket_t *
pt_kb_alloc(pt_chunk_t *chunk, unsigned fixed, const uint64_t *paths,
            const word_t *values, unsigned n)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = m->keys_only ? 0u : 1u;
    uint64_t mask =
        fixed == 0 ? ~(uint64_t)0 : (((uint64_t)1 << (64 - fixed)) - 1);
    uint64_t all = 0;
    for (unsigned i = 0; i < n; i++) {
        all |= paths[i] & mask;
    }
    unsigned w = all == 0 ? 1u : (64u - velo_bit_clz64(all) + 7u) / 8u;
    size_t size = pt_kb_size(n, w, ew);
    pt_bucket_t *b = pt_chunk_alloc(chunk, size, PT_BLK_BUCKET);
    if (!b) {
        return NULL;
    }
    b->pt_len = n;
    b->pt_entry_words = PT_KB_MARK | (w << 8) | ew;
    for (unsigned i = 0; i < n && ew; i++) {
        b->pt_words[i] = values[i];
    }
    unsigned char *base = (unsigned char *)(b->pt_words + (size_t)n * ew);
    size_t sbytes = ((size_t)n * w + 7u) / 8u * sizeof(word_t);
    memset(base, 0, sbytes);
    for (unsigned i = 0; i < n; i++) {
        uint64_t x = paths[i] & mask;
        memcpy(base + (size_t)i * w, &x, w);
    }
    return b;
}

/* The entries of a plain deepest node, in branch order. */
static inline word_t
pt_leaf_value_at(const pt_model_t *m, const velo_ptrie_node_t *node,
                 unsigned index)
{
    word_t v = PT_PRESENT;
    (void)pt_leaf_find(m, node, index, 0, &v);
    return v;
}

/* A plain deepest node of the @p n entries whose branches at its level are
 * @p idx, sorted, under prefix @p plen / @p prefix. */
static velo_ptrie_node_t *
pt_kb_leaf(pt_chunk_t *chunk, unsigned plen, uint64_t prefix,
           const unsigned *idx, const word_t *values, unsigned n)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_entry_words(m);
    pt_bitmap_t bm = 0;
    for (unsigned i = 0; i < n; i++) {
        bm |= pt_branch_bit(idx[i]);
    }
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, true, m->keys_only, 0, plen, prefix, bm, n * ew);
    if (node && ew) {
        for (unsigned i = 0; i < n; i++) {
            node->pt_slots[i] = values[i];
        }
    }
    return node;
}

/* An internal node of prefix @p plen / @p prefix whose present branches
 * @p idx (sorted) hold @p subs (an inline entry or a child word). */
static velo_ptrie_node_t *
pt_kb_inode(pt_chunk_t *chunk, unsigned plen, uint64_t prefix,
            const unsigned *idx, const pt_sub_t *subs, unsigned n)
{
    const pt_model_t *m = chunk->model;
    unsigned ew = pt_model_inline_words(m);
    pt_bitmap_t bm = 0;
    pt_bitmap_t dm = 0;
    unsigned nodes = 0;
    for (unsigned i = 0; i < n; i++) {
        bm |= pt_branch_bit(idx[i]);
        if (subs[i].kind == PT_SUB_ENTRY) {
            dm |= pt_branch_bit(idx[i]);
        } else {
            nodes++;
        }
    }
    unsigned lead = dm ? 1u + pt_popcount(dm) * ew : 0u;
    velo_ptrie_node_t *node =
        pt_node_alloc(chunk, false, false, pt_inode_flags(m, dm), plen, prefix,
                      bm, lead + nodes);
    if (!node) {
        return NULL;
    }
    word_t *dst = node->pt_slots;
    if (dm) {
        dst[0] = (word_t)dm;
    }
    unsigned e = 0;
    unsigned c = 0;
    for (unsigned i = 0; i < n; i++) {
        if (subs[i].kind == PT_SUB_ENTRY) {
            memcpy(dst + 1 + (size_t)e * ew, subs[i].entry,
                   (size_t)ew * sizeof(word_t));
            e++;
        } else {
            dst[lead + c] = subs[i].node;
            c++;
        }
    }
    return node;
}
#endif

/* Walkers below use only the calls above. */
#if defined(__GNUC__)
#pragma GCC poison pt_bitmap pt_meta pt_slots pt_len pt_entry_words pt_words
#endif
