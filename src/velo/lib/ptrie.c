/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/collections/ptrie.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/bitops.h"
#include "velo/collections/ptrie_gc.h" /* uses: velo_ptrie_gc_wake */
#include "velo/config.h"               /* VELO_CACHE_LINE_SIZE */
#include "velo/core/cpu_topology.h"    /* velo_cpu_l3_current */
#include "velo/core/thread.h"          /* velo_thread_wait_nap */
#include "velo/lib/ptrie_pool.h" /* the node allocator, via ptrie_node.inc */
#include "velo/macros.h"         /* VELO_THREAD_LOCAL */
#include "velo/qsbr.h"
#include "velo/scheduler.h" /* uses: velo_scheduler_gc_domain, _self_owned */
#include "velo/timer.h"     /* velo_clock_host_ns */
#include "velo/types.h"     /* velo_scheduler_t */

/* -------------------------------------------------------------------------- */
/*                                  LAYOUT */
/* -------------------------------------------------------------------------- */
/*
 * The key is consumed most-significant-first in WIDTH-bit chunks ("levels").
 * 64 is not a multiple of WIDTH, so the trie is treated as MAX_LEVELS levels of
 * a (MAX_LEVELS * WIDTH)-bit virtual key whose high bits are zero. In practice
 * only the root level is partial: it uses the top (64 - (MAX_LEVELS - 1)*WIDTH)
 * real bits, so its branch index never reaches the full BRANCHES values.
 *
 * A node represents: a compressed prefix of some levels, followed by a single
 * BRANCHES-way branch whose present children it holds. A child is the next
 * node, or, when it would hold one key alone, that key INLINE (its key word
 * and value word); at the deepest level (the branch at level MAX_LEVELS-1) it
 * is the caller's value. How a node is laid out is ptrie_node.inc's alone:
 * every walker below reads and builds nodes through its pt_node_* calls.
 *
 * ### Concurrency
 * Reads are lock-free against a single atomically published `root`. A reader
 * acquire-loads `root` and walks an immutable snapshot: once a node is
 * reachable from a published root it is never mutated again. A writer builds
 * the new root-to-leaf path entirely in fresh, unpublished nodes (its attempt
 * chunk) and installs it with one CAS of the root, so a reader always observes
 * either the whole update or none of it. Any number of writers may run: a
 * writer whose CAS loses REBASES onto the new root (a single op keeps what
 * it built below the first node the new path shares, pt_rebase). A lost
 * attempt's nodes were never published and go back to the pool, or (a single
 * op) become its retry's spare blocks. Replaced nodes cannot be freed
 * immediately (a concurrent reader may still be traversing them); they are
 * retired into a QSBR domain and reclaimed once every participant has passed a
 * quiescent state.
 *
 * Displaced nodes retire into the writer's owning scheduler's limbo
 * (velo_scheduler_gc_domain), reclaimed by that scheduler's GC task (started
 * by the first such retire) and writer backpressure, and drained at its
 * teardown; a writer with no owned scheduler retires into the trie's own
 * domain, under the trie's domain lock, which velo_ptrie_reclaim drives and
 * destroy drains.
 *
 * A multi-key ATTEMPT (velo_ptrie_attempt_*) reads one snapshot, buffers its
 * writes, and at commit validates every read (absent keys included) before
 * the same CAS; an attempt that lost re-runs, and its re-run takes the COMMIT
 * GATE, the root word's low bit, in ticket order, so only it can commit until
 * it commits or aborts. An attempt that reported quiescence never rebases.
 *
 * INVARIANT: no node a writer read while building is freed under it. A writer
 * on a scheduler it owns is an online participant and reports no quiescent
 * state between reading the root and its CAS; a writer without one holds the
 * trie's domain lock for its whole write, which serializes it with every
 * other such writer and with velo_ptrie_reclaim (the only frees of its
 * domain). Reader and writer threads must report quiescent states
 * (velo_qsbr_*) for reclamation to progress.
 */

/* Bits consumed per trie level. 6 (64-way) is the default; 5 (32-way) gives
 * deeper tries of narrower nodes. Select it at configure time with the
 * VELO_PTRIE_WIDTH CMake option, whose default is read from the #define
 * below; docs/ptrie/README.md has the measurements. */
#ifndef VELO_PTRIE_WIDTH
#define VELO_PTRIE_WIDTH 6
#endif
#if VELO_PTRIE_WIDTH != 5 && VELO_PTRIE_WIDTH != 6
#error "VELO_PTRIE_WIDTH must be 5 or 6"
#endif

#define WIDTH VELO_PTRIE_WIDTH
#define BRANCHES (1u << WIDTH)                /* 32 or 64 */
#define MAX_LEVELS ((64 + WIDTH - 1) / WIDTH) /* ceil(64 / WIDTH): 13 or 11 */
#define VIRT_BITS (MAX_LEVELS * WIDTH)        /* 65 or 66 */

typedef uintptr_t word_t;

#define VELO_PTRIE_C_FRAGMENT
#include "ptrie_node.inc"

/* A single op whose root CAS loses REBASES its build onto the winner's root
 * (pt_rebase) instead of rebuilding its whole path; a build with
 * VELO_PTRIE_CAS_REBASE=0 (the CMake option off) rebuilds it whole, the
 * A/B baseline, and so does a K-bucket study build. */
#ifndef VELO_PTRIE_CAS_REBASE
#define VELO_PTRIE_CAS_REBASE 1
#endif
#define PT_CAS_REBASE (VELO_PTRIE_CAS_REBASE && !PT_KB)

/* COMMIT COMBINING (ptrie_combine.inc): a contended single op publishes
 * itself on its key's lane and that lane's combiner applies the lane's
 * published ops as one build; VELO_PTRIE_COMBINE=1 turns it on (the CMake
 * option passes it, ON by default); the fallback 0 below is the opt-out arm,
 * where every op retries alone.
 * VELO_PTRIE_COMBINE_FORCE (a test build's) makes every single op publish. */
#ifndef VELO_PTRIE_COMBINE
#define VELO_PTRIE_COMBINE 0
#endif
/* VELO_PTRIE_COMBINE_OFF (a test build's; defined at all, whatever its
 * value) compiles the opt-out arm whatever the build's option says. */
#ifdef VELO_PTRIE_COMBINE_OFF
#define PT_COMBINE 0
#else
#define PT_COMBINE VELO_PTRIE_COMBINE
#endif
#ifndef VELO_PTRIE_COMBINE_FORCE
#define VELO_PTRIE_COMBINE_FORCE 0
#endif
/* Root CASes a single op loses before it publishes even on a trie that
 * is not combining (its wait is then bounded by one batch). */
#ifndef PT_COMBINE_AFTER
#define PT_COMBINE_AFTER 64u
#endif

#ifdef VELO_PTRIE_POOL_STATS
/* The accounting build (ptrie_pool_stats.inc): node bytes in QSBR limbo. */
static void
pt_block_destroy_limbo(void *block)
{
    if ((pt_block_t)block != 0) {
        velo_ptrie_pool_stats_limbo(
            -(ptrdiff_t)pt_block_bytes((pt_block_t)block));
    }
    pt_block_destroy(block);
}
#define PT_RETIRE_DESTROY pt_block_destroy_limbo
#define PT_ST_RETIRE(b)                                                        \
    ((b) != 0 ? velo_ptrie_pool_stats_limbo(                                   \
                    (ptrdiff_t)pt_block_bytes((pt_block_t)(b)))                \
              : (void)0)
#else
#define PT_RETIRE_DESTROY pt_block_destroy
#define PT_ST_RETIRE(b) ((void)0)
#endif
#undef VELO_PTRIE_C_FRAGMENT

struct velo_ptrie {
    /* The published snapshot, release/acquire: a root record pointer
     * (pt_root_rec_t, NULL while nothing was ever written) whose low bit is
     * the COMMIT GATE (PT_GATE). Every commit CASes from an ungated word, so
     * while the gate is set only its holder commits. */
    _Atomic uintptr_t root;
    /* The gate's ticket order: eligible attempts take ticket_next and acquire
     * the gate when ticket_owner reaches their ticket. */
    _Atomic uint64_t ticket_next;
    _Atomic uint64_t ticket_owner;
    pt_model_t model; /* what a key stores; read-only after create */

    /* Nodes displaced by writers that own no scheduler, retired for QSBR
     * reclamation; every call on it holds domain_lock. The first such writer
     * creates it (pt_limbo): a trie only scheduler writers touch has none. */
    _Atomic(velo_qsbr_domain_t *) domain;
    atomic_flag domain_lock;
#if PT_COMBINE
    /* The lanes single ops publish on (a struct pt_combine *), made by the
     * first that does; its low bit is PT_COMBINE_ENGAGED, set while every
     * single op publishes. */
    _Atomic uintptr_t combine;
#endif
};

/* The commit gate: the low bit of the root word (a root record is aligned:
 * ptrie_root.inc). */
#define PT_GATE ((uintptr_t)1)

#define VELO_PTRIE_C_ROOT
#include "ptrie_root.inc"
#undef VELO_PTRIE_C_ROOT

static inline bool
pt_root_gated(uintptr_t word)
{
    return (word & PT_GATE) != 0;
}

/* The trie this thread holds through an open attempt (its commit gate, or
 * its own-domain lock), or NULL. A thread holds at most one: while it does,
 * every write and every other begin from it is refused, since one could wait
 * on its own hold, and two threads each holding one and wanting the other's
 * would deadlock. */
static VELO_THREAD_LOCAL const struct velo_ptrie *tl_pt_held;

/* The trie whose own-domain lock this thread holds through an open attempt,
 * or NULL: its reclaim and pending calls run under that hold. */
static VELO_THREAD_LOCAL const struct velo_ptrie *tl_pt_locked;

/* This thread's commit statistics (velo_ptrie_commit_stats). Only the
 * thread itself writes them, so a commit pays one thread-local increment;
 * everything else is counted on a lost CAS or at the gate. */
static VELO_THREAD_LOCAL velo_ptrie_commit_stats_t tl_pt_stats;

/* -------------------------------------------------------------------------- */
/*                               BIT HELPERS */
/* -------------------------------------------------------------------------- */

/* Index of the highest set bit; @p x must be non-zero.
 *
 * The precondition is REAL and is the caller's to keep: velo_bit_clz64 is
 * total (it answers 64 for zero), so a zero here would underflow this
 * subtraction into a huge unsigned rather than trapping. The assert says so in
 * a debug build; every caller passes a non-zero value. */
static inline unsigned
pt_msb64(uint64_t x)
{
    assert(x != 0);
    return 63u - velo_bit_clz64(x);
}

static inline uint64_t
pt_mask(unsigned n)
{
    return n >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << n) - 1);
}

/*
 * Extract @p count consecutive levels (count * WIDTH bits) starting at level
 * @p start_level, most-significant-first, right-aligned in the result.
 */
static inline uint64_t
pt_key_chunk(uint64_t key, unsigned start_level, unsigned count)
{
    if (count == 0) {
        return 0;
    }

    unsigned width = count * WIDTH;
    int lo = (int)VIRT_BITS - (int)((start_level + count) * WIDTH);
    if (lo >= 0) {
        return (key >> lo) & pt_mask(width);
    }
    return (key << (-lo)) & pt_mask(width);
}

/* -------------------------------------------------------------------------- */
/*                                  CHAINS */
/* -------------------------------------------------------------------------- */

/* A fresh chain covering levels [start_level, MAX_LEVELS) of @p path: one
 * packed prefix and a single branch holding the entry of @p key -> @p value.
 * Requires start_level < MAX_LEVELS. */
static velo_ptrie_node_t *
pt_node_new_chain(pt_chunk_t *chunk, unsigned start_level, uint64_t path,
                  uint64_t key, word_t value)
{
    unsigned plen = MAX_LEVELS - start_level - 1;
    unsigned index = (unsigned)pt_key_chunk(path, start_level + plen, 1);
    pt_leaf_write_t w;
    if (!pt_leaf_write(chunk, NULL, plen, pt_key_chunk(path, start_level, plen),
                       index, key, false, value, &w)) {
        return NULL;
    }
    return w.node;
}

/*
 * Split @p src whose prefix diverges from the key's path. @p kp is the
 * path's chunk over @p src's prefix levels (kp != its prefix), @p src starts
 * at level @p bit. Builds a new top node sharing the common leading levels,
 * branching to a shortened copy of @p src (or to its one key inline, when
 * @p src is the root's one-key chain) and to @p key -> @p value inline. All
 * returned nodes are fresh and unpublished, in @p chunk. Returns NULL on
 * allocation failure (the partial work stays in @p chunk).
 */
static velo_ptrie_node_t *
pt_node_split(pt_chunk_t *chunk, const velo_ptrie_node_t *src, unsigned bit,
              uint64_t kp, uint64_t key, word_t value)
{
    unsigned plen = pt_node_prefix_len(src);
    uint64_t prefix = pt_node_prefix(src);
    /* Common leading levels before the first differing level. */
    unsigned common = plen - 1 - pt_msb64(prefix ^ kp) / WIDTH;
    unsigned tail = plen - common - 1; /* levels left in the shortened src */
    /* The divergence is above src's own branch, so the new top node is
     * internal. */
    assert(bit + common + 1 < MAX_LEVELS);
    bool src_deepest = bit + plen + pt_node_branch_levels(src) == MAX_LEVELS;

    unsigned old_index =
        (unsigned)((prefix >> (tail * WIDTH)) & pt_mask(WIDTH));
    unsigned new_index = (unsigned)((kp >> (tail * WIDTH)) & pt_mask(WIDTH));

    /* The new key is a one-key subtree, so inline; so is src's key when src
     * is the root's one-key chain. */
    pt_sub_t old_sub = {PT_SUB_NODE, 0, {0, 0}};
    pt_sub_t new_sub = {PT_SUB_ENTRY, 0, {(word_t)key, value}};
    if (src_deepest && bit == 0 &&
        pt_root_leaf_sole(chunk->model, src, old_sub.entry)) {
        old_sub.kind = PT_SUB_ENTRY;
    } else {
        /* Shortened copy of src: drop the common levels and the branch
         * level. */
        velo_ptrie_node_t *shortened = pt_node_dup_with_prefix(
            chunk, src, src_deepest, tail, prefix & pt_mask(tail * WIDTH));
        if (!shortened) {
            return NULL;
        }
        old_sub.node = (word_t)shortened;
    }

    return pt_node_create2(chunk, common,
                           (prefix >> ((tail + 1) * WIDTH)) &
                               pt_mask(common * WIDTH),
                           old_index, &old_sub, new_index, &new_sub);
}

/* The subtree at level @p level holding the two keys of inline entry
 * @p ea (path @p pa) and @p key -> @p value (path @p pb): a node branching
 * where the paths first differ, both keys inline, or a deepest node when
 * that is the last level (or the paths are equal, a keyed collision). */
static velo_ptrie_node_t *
pt_pair(pt_chunk_t *chunk, unsigned level, const word_t *ea, uint64_t pa,
        uint64_t key, word_t value, uint64_t pb)
{
    word_t eb[2] = {(word_t)key, value};
    unsigned d =
        pa == pb ? MAX_LEVELS - 1 : (VIRT_BITS - 1 - pt_msb64(pa ^ pb)) / WIDTH;
    assert(d >= level && d < MAX_LEVELS);
    unsigned plen = d - level;
    uint64_t prefix = pt_key_chunk(pb, level, plen);
    unsigned ia = (unsigned)pt_key_chunk(pa, d, 1);
    unsigned ib = (unsigned)pt_key_chunk(pb, d, 1);
    if (d == MAX_LEVELS - 1) {
        return pt_leaf_create2(chunk, plen, prefix, ia, ea, ib, eb);
    }
    pt_sub_t sa = {PT_SUB_ENTRY, 0, {ea[0], ea[1]}};
    pt_sub_t sb = {PT_SUB_ENTRY, 0, {eb[0], eb[1]}};
    return pt_node_create2(chunk, plen, prefix, ia, &sa, ib, &sb);
}

/* -------------------------------------------------------------------------- */
/*                                PUBLIC API */
/* -------------------------------------------------------------------------- */

velo_ptrie_t *
velo_ptrie_create(void)
{
    return velo_ptrie_create_with(sizeof(uintptr_t), NULL, NULL);
}

/* A trie of @p value_bytes whose keys go through @p ops (NULL: plain) and
 * whose values are referenced through @p value_ops (NULL: caller-owned), each
 * with @p ctx. */
static velo_ptrie_t *
pt_create(size_t value_bytes, const velo_ptrie_key_ops_t *ops,
          const velo_ptrie_value_ops_t *value_ops, void *ctx)
{
    if (value_bytes != 0 && value_bytes != sizeof(uintptr_t)) {
        return NULL;
    }
    velo_ptrie_t *trie = malloc(sizeof(*trie));
    if (!trie) {
        return NULL;
    }
    atomic_init(&trie->domain, NULL);
    atomic_init(&trie->root, 0);
    atomic_init(&trie->ticket_next, 0);
    atomic_init(&trie->ticket_owner, 0);
    memset(&trie->model, 0, sizeof(trie->model));
    trie->model.keys_only = (value_bytes == 0);
    if (ops) {
        trie->model.keyed = true;
        trie->model.ops = *ops;
    }
    if (value_ops) {
        trie->model.holds_values = true;
        trie->model.value_ops = *value_ops;
    }
    trie->model.ctx = ctx;
    atomic_flag_clear(&trie->domain_lock);
#if PT_COMBINE
    atomic_init(&trie->combine, (uintptr_t)0);
#endif
    return trie;
}

/* Whether @p ops is a usable key record and @p value_ops (either may be
 * NULL) a usable value record for @p value_bytes. */
static bool
pt_ops_ok(size_t value_bytes, const velo_ptrie_key_ops_t *ops,
          const velo_ptrie_value_ops_t *value_ops)
{
    if (ops && (!ops->hash || !ops->eq ||
                (ops->retain == NULL) != (ops->release == NULL))) {
        return false;
    }
    if (value_ops &&
        (value_ops->retain == NULL) != (value_ops->release == NULL)) {
        return false;
    }
    return !value_ops || !value_ops->retain || value_bytes == sizeof(uintptr_t);
}

/* @p value_ops when it references values, else NULL (plain words). */
static const velo_ptrie_value_ops_t *
pt_value_ops(const velo_ptrie_value_ops_t *value_ops)
{
    return value_ops && value_ops->retain ? value_ops : NULL;
}

velo_ptrie_t *
velo_ptrie_create_with(size_t value_bytes,
                       const velo_ptrie_value_ops_t *value_ops, void *ctx)
{
    if (!pt_ops_ok(value_bytes, NULL, value_ops)) {
        return NULL;
    }
    return pt_create(value_bytes, NULL, pt_value_ops(value_ops), ctx);
}

velo_ptrie_t *
velo_ptrie_create_keyed(size_t value_bytes, const velo_ptrie_key_ops_t *ops,
                        const velo_ptrie_value_ops_t *value_ops, void *ctx)
{
    if (!ops || !pt_ops_ok(value_bytes, ops, value_ops)) {
        return NULL;
    }
    return pt_create(value_bytes, ops, pt_value_ops(value_ops), ctx);
}

/* Visits one node; may free it (its children were visited first). */
typedef void (*pt_visit_fn)(velo_ptrie_node_t *node, unsigned bit, void *ctx);

/* THE node walk: every node of the subtree at @p node, whose prefix starts
 * at level @p bit, each node's children before the node itself. Under
 * PT_KB it skips a K-bucket child, so a walk that frees, displaces or
 * counts a plain trie's blocks there is a bucket-aware one instead
 * (pt_kb_destroy_word, pt_bulk_displace_word). @p node is a node, never a
 * K-bucket root. */
static void
pt_walk_post(velo_ptrie_node_t *node, unsigned bit, pt_visit_fn visit,
             void *ctx)
{
    unsigned child_level =
        bit + pt_node_prefix_len(node) + pt_node_branch_levels(node);
    if (child_level < MAX_LEVELS) {
        unsigned nch = pt_node_node_count(node);
        for (unsigned i = 0; i < nch; i++) {
#if PT_KB
            if (pt_kb_is(pt_node_child_at(node, i))) {
                continue; /* a K-bucket is no node: not visited */
            }
#endif
            pt_walk_post((velo_ptrie_node_t *)pt_node_child_at(node, i),
                         child_level, visit, ctx);
        }
    }
    visit(node, bit, ctx);
}

/* Is a node whose prefix starts at level @p bit a deepest node? */
static inline bool
pt_node_deepest(const velo_ptrie_node_t *node, unsigned bit)
{
    return bit + pt_node_prefix_len(node) + pt_node_branch_levels(node) ==
           MAX_LEVELS;
}

/* Destroy's visit (@p ctx: the trie's model): a live deepest node releases
 * what it owns, then every node its block. */
static void
pt_free_visit(velo_ptrie_node_t *node, unsigned bit, void *ctx)
{
    const pt_model_t *m = ctx;
    bool deepest = pt_node_deepest(node, bit);
    if (deepest) {
        pt_leaf_destroy_entries(m, node);
    } else {
        pt_inode_destroy_entries(m, node);
    }
    pt_node_release(m, node, deepest);
}

#if PT_KB
static void pt_kb_destroy_word(const pt_model_t *m, word_t w, unsigned level);
#endif
#if PT_COMBINE
static void pt_combine_destroy(velo_ptrie_t *trie);
#endif

void
velo_ptrie_destroy(velo_ptrie_t *trie)
{
    if (!trie) {
        return;
    }
#if PT_COMBINE
    pt_combine_destroy(trie);
#endif

    uintptr_t word = atomic_load_explicit(&trie->root, memory_order_relaxed);
    velo_ptrie_node_t *root = pt_root_node(word);
    pt_root_rec_free((void *)(uintptr_t)pt_root_rec(word));
#if PT_KB
    if (root) {
        pt_kb_destroy_word(&trie->model, (word_t)(uintptr_t)root, 0);
    }
#else
    if (root) {
        pt_walk_post(root, 0, pt_free_visit, &trie->model);
    }
#endif

    /* Frees any nodes still pending reclamation (safe: no readers at destroy).
     */
    velo_qsbr_domain_destroy(
        atomic_load_explicit(&trie->domain, memory_order_acquire));
    free(trie);
}

/* -------------------------------------------------------------------------- */
/*                            THE DESCENT AND THE WRITE */
/* -------------------------------------------------------------------------- */

/* One node a descent passed: the level its prefix starts at, and the branch
 * the key takes from it (0 when the descent ended on its prefix). */
typedef struct {
    velo_ptrie_node_t *node;
    unsigned bit;
    unsigned index;
} pt_step_t;

/* Where a descent ended. */
typedef enum {
    PT_END_EMPTY,   /* no root */
    PT_END_SPLIT,   /* the last step's prefix differs from the key's path */
    PT_END_ABSENT,  /* the last step has no branch for the key, or (deepest)
                     * its branch holds only other keys on the same path */
    PT_END_PRESENT, /* the last step's branch holds the key's entry */
} pt_end_t;

/* A root-to-leaf path: every node passed, top first. A node consumes at least
 * one level, so a path is at most MAX_LEVELS steps. */
typedef struct {
    pt_step_t steps[MAX_LEVELS];
    unsigned depth;
    pt_end_t end;
    uint64_t path;    /* the key's 64-bit path */
    uint64_t kp;      /* PT_END_SPLIT: the path's chunk over the last prefix */
    word_t value;     /* PT_END_PRESENT: the key's value word */
    bool at_inline;   /* the last step's branch is an inline entry */
    word_t ientry[2]; /* at_inline: that entry (key word, value word) */
#if PT_KB
    bool at_kb;        /* the descent ended in a K-bucket: */
    word_t kb;         /* its child word (PT_KB_CHILD set) */
    unsigned kb_level; /* the level its suffixes start at */
#endif
} pt_path_t;

#if PT_KB
/* Bits of a path a subtree at level @p level has fixed. */
static inline unsigned
pt_kb_fixed(unsigned level)
{
    int f = (int)(level * WIDTH) - (int)(VIRT_BITS - 64);
    return f < 0 ? 0u : (unsigned)f;
}

/* The bucket at the end of a descent: present or absent. */
static inline pt_end_t
pt_kb_descend_end(pt_path_t *path, word_t w, unsigned level)
{
    path->at_kb = true;
    path->kb = w;
    path->kb_level = level;
    unsigned fx = pt_kb_fixed(level);
    uint64_t s = fx == 0 ? path->path : path->path & pt_mask(64 - fx);
    return pt_kb_find(pt_kb_of(w), s, &path->value) ? PT_END_PRESENT
                                                    : PT_END_ABSENT;
}
#endif

/* THE descent: every read and every write finds @p key this one way, along
 * its path @p kpath (pt_model_path of @p key) in a trie of model @p m. */
static void
pt_descend_at(const pt_model_t *m, velo_ptrie_node_t *root, uint64_t key,
              uint64_t kpath, pt_path_t *path)
{
    path->depth = 0;
    path->at_inline = false;
    path->path = kpath;
    uint64_t p = path->path;
    if (!root) {
        path->end = PT_END_EMPTY;
        return;
    }
#if PT_KB
    path->at_kb = false;
    if (pt_kb_is((word_t)(uintptr_t)root)) {
        path->end = pt_kb_descend_end(path, (word_t)(uintptr_t)root, 0);
        return;
    }
#endif
    velo_ptrie_node_t *node = root;
    unsigned bit = 0;
    for (;;) {
        pt_step_t *step = &path->steps[path->depth++];
        step->node = node;
        step->bit = bit;
        step->index = 0;

        unsigned plen = pt_node_prefix_len(node);
        uint64_t kp = pt_key_chunk(p, bit, plen);
        if (kp != pt_node_prefix(node)) {
            path->end = PT_END_SPLIT;
            path->kp = kp;
            return;
        }
        unsigned levels = pt_node_branch_levels(node);
        unsigned index = (unsigned)pt_key_chunk(p, bit + plen, levels);
        step->index = index;
        if (!pt_node_has_child(node, index)) {
            path->end = PT_END_ABSENT;
            return;
        }
        bit += plen + levels;
        if (bit == MAX_LEVELS) {
            path->end = pt_leaf_find(m, node, index, key, &path->value)
                            ? PT_END_PRESENT
                            : PT_END_ABSENT;
            return;
        }
        if (pt_node_is_inline(node, index)) {
            const word_t *e = pt_node_inline_entry(node, index);
            path->at_inline = true;
            path->ientry[0] = e[0];
            path->ientry[1] = m->keys_only ? 0 : e[1];
            if (pt_inline_is(m, e, key)) {
                path->value = pt_inline_value(m, e);
                path->end = PT_END_PRESENT;
            } else {
                path->end = PT_END_ABSENT;
            }
            return;
        }
        word_t cw = pt_node_get_child(node, index);
#if PT_KB
        if (pt_kb_is(cw)) {
            path->end = pt_kb_descend_end(path, cw, bit);
            return;
        }
#endif
        node = (velo_ptrie_node_t *)cw;
    }
}

/* pt_descend_at, hashing @p key. */
static void
pt_descend(const pt_model_t *m, velo_ptrie_node_t *root, uint64_t key,
           pt_path_t *path)
{
    pt_descend_at(m, root, key, pt_model_path(m, key), path);
}

/* The level @p step's children start at. */
static inline unsigned
pt_step_child_level(const pt_step_t *step)
{
    return step->bit + pt_node_prefix_len(step->node) +
           pt_node_branch_levels(step->node);
}

/* A write, decided against one snapshot's path. */
typedef enum {
    PT_WRITE_NONE,   /* nothing to change */
    PT_WRITE_STORE,  /* the key holds `value` afterwards */
    PT_WRITE_REMOVE, /* the key is absent afterwards */
} pt_write_kind_t;

/* A rebuilt path ready to publish: the new root (NULL: the trie is empty),
 * the published blocks it displaces, and whether the key's word entered or
 * left the trie. A write displaces a node per step, plus at most one: the
 * bottom's bucket or the kept child of the one collapse a write makes (never
 * both); the bound keeps a word of margin. */
#if PT_KB
#define PT_DISPLACED_MAX (MAX_LEVELS + 2 * (PT_KB + 1) + 2)
#else
#define PT_DISPLACED_MAX (MAX_LEVELS + 2)
#endif
/* What a build had made once it finished step i of its path: what replaces
 * the step's node in its parent's branch, and its displaced and chunk
 * entries so far (the step's and every step's below it). */
typedef struct {
    pt_sub_t sub;
    unsigned ndisplaced;
    unsigned chunk_len;
} pt_level_t;

typedef struct {
    velo_ptrie_node_t *root;
    pt_block_t displaced[PT_DISPLACED_MAX];
    unsigned ndisplaced;
    bool added;           /* the key's word is newly stored */
    bool removed;         /* a stored key word left the trie (keyed) */
    uint64_t removed_key; /* that word */
    /* A single op's record of its build, one per path step (pt_rebase
     * reads it), or NULL: set by the caller, kept by the build. */
    pt_level_t *levels;
} pt_build_t;

/* Record what the build made through step @p i (@p sub replaces its node). */
static inline void
pt_level_note(pt_build_t *out, const pt_chunk_t *chunk, unsigned i,
              pt_sub_t sub)
{
#if PT_CAS_REBASE
    if (out->levels) {
        out->levels[i].sub = sub;
        out->levels[i].ndisplaced = out->ndisplaced;
        out->levels[i].chunk_len = chunk->len;
    }
#else
    (void)out;
    (void)chunk;
    (void)i;
    (void)sub;
#endif
}

/* The only child of @p node besides branch @p gone, which must be one of
 * exactly two. */
static unsigned
pt_other_branch(const velo_ptrie_node_t *node, unsigned gone)
{
    assert(pt_node_child_count(node) == 2);
    for (unsigned i = 0; i < BRANCHES; i++) {
        if (i != gone && pt_node_has_child(node, i)) {
            return i;
        }
    }
    assert(0 && "a two-child node has a second branch");
    return 0;
}

/* Displace the published block @p block. */
static inline void
pt_displace(pt_build_t *out, pt_block_t block)
{
    assert(out->ndisplaced < PT_DISPLACED_MAX);
    out->displaced[out->ndisplaced++] = block;
}

/* Displace the published internal node @p node. */
static inline void
pt_displace_inode(pt_build_t *out, const pt_model_t *m,
                  const velo_ptrie_node_t *node)
{
    pt_displace(out, pt_node_block(m, node, false));
}

/* @p parent (internal, at @p step) loses branch @p gone and keeps one
 * branch, which takes the parent's place: a child node through a folded
 * copy (pt_node_fold_into_child; the kept child is displaced into @p out),
 * an inline entry as itself. *@p sub is the result. False on allocation
 * failure. */
static bool
pt_collapse(pt_chunk_t *chunk, const pt_step_t *step, unsigned gone,
            pt_build_t *out, pt_sub_t *sub)
{
    velo_ptrie_node_t *parent = step->node;
    unsigned keep = pt_other_branch(parent, gone);
    if (pt_node_is_inline(parent, keep)) {
        const word_t *e = pt_node_inline_entry(parent, keep);
        sub->kind = PT_SUB_ENTRY;
        sub->entry[0] = e[0];
        sub->entry[1] = chunk->model->keys_only ? 0 : e[1];
        return true;
    }
    velo_ptrie_node_t *child =
        (velo_ptrie_node_t *)pt_node_get_child(parent, keep);
    bool deepest = pt_node_deepest(child, pt_step_child_level(step));
    pt_displace(out, pt_node_block(chunk->model, child, deepest));
    velo_ptrie_node_t *fresh =
        pt_node_fold_into_child(chunk, parent, keep, child, deepest);
    sub->kind = PT_SUB_NODE;
    sub->node = (word_t)fresh;
    return fresh != NULL;
}

/* The bottom step of a write that ends at a deepest node: what its parent's
 * branch holds afterwards in *@p sub. A removal that leaves the node one key
 * puts that key inline in the parent (the root's node is rewritten instead).
 * False on allocation failure. */
static bool
pt_build_leaf(pt_chunk_t *chunk, const pt_path_t *path, uint64_t key,
              pt_write_kind_t kind, word_t value, pt_build_t *out,
              pt_sub_t *sub)
{
    const pt_model_t *m = chunk->model;
    const pt_step_t *step = &path->steps[path->depth - 1];
    assert(kind != PT_WRITE_REMOVE || path->end == PT_END_PRESENT);
    pt_block_t bucket = 0;
    if (kind == PT_WRITE_REMOVE && path->depth > 1 &&
        pt_leaf_sole_after_remove(m, step->node, path->path, key, sub->entry,
                                  &out->removed_key, &bucket)) {
        sub->kind = PT_SUB_ENTRY;
        if (bucket) {
            pt_displace(out, bucket);
        }
        out->removed = m->keyed;
        if (!m->keyed) {
            out->removed_key = 0;
        }
    } else {
        pt_leaf_write_t w;
        if (!pt_leaf_write(chunk, step->node, 0, 0, step->index, key,
                           kind == PT_WRITE_REMOVE, value, &w)) {
            return false;
        }
        if (w.node) {
            sub->kind = PT_SUB_NODE;
            sub->node = (word_t)w.node;
        }
        out->added = w.added;
        out->removed = w.removed;
        out->removed_key = w.removed_key;
        if (w.displaced) {
            pt_displace(out, w.displaced);
        }
    }
    pt_displace(out, pt_node_block(m, step->node, true));
    return true;
}

/* The bottom step of a write that ends at an inline entry of the internal
 * node at the bottom step: replace its value, remove it, or (another key)
 * push both keys down into the subtree pt_pair builds, which re-hashes a
 * keyed entry's stored key for its path. *@p sub is what the step's own
 * branch in ITS parent holds afterwards. False on allocation failure. */
static bool
pt_build_inline(pt_chunk_t *chunk, const pt_path_t *path, uint64_t key,
                pt_write_kind_t kind, word_t value, pt_build_t *out,
                pt_sub_t *sub)
{
    const pt_model_t *m = chunk->model;
    const pt_step_t *step = &path->steps[path->depth - 1];
    const word_t *ie = path->ientry;
    velo_ptrie_node_t *fresh;
    if (path->end == PT_END_PRESENT && kind == PT_WRITE_STORE) {
        pt_sub_t e = {PT_SUB_ENTRY, 0, {ie[0], value}};
        fresh = pt_node_with_sub(chunk, step->node, step->index, &e);
    } else if (path->end == PT_END_PRESENT) {
        out->removed = m->keyed;
        out->removed_key = m->keyed ? (uint64_t)ie[0] : 0;
        if (pt_node_child_count(step->node) == 2) {
            if (!pt_collapse(chunk, step, step->index, out, sub)) {
                return false;
            }
            pt_displace_inode(out, m, step->node);
            return true;
        }
        pt_sub_t none = {PT_SUB_NONE, 0, {0, 0}};
        fresh = pt_node_with_sub(chunk, step->node, step->index, &none);
    } else {
        assert(kind == PT_WRITE_STORE);
        velo_ptrie_node_t *pair =
            pt_pair(chunk, pt_step_child_level(step), ie,
                    pt_model_path(m, (uint64_t)ie[0]), key, value, path->path);
        if (!pair) {
            return false;
        }
        pt_sub_t ns = {PT_SUB_NODE, (word_t)pair, {0, 0}};
        fresh = pt_node_with_sub(chunk, step->node, step->index, &ns);
    }
    if (!fresh) {
        return false;
    }
    pt_displace_inode(out, m, step->node);
    sub->kind = PT_SUB_NODE;
    sub->node = (word_t)fresh;
    return true;
}

static bool pt_attempt_fresh(const velo_ptrie_attempt_t *a,
                             const velo_ptrie_node_t *node);

/*
 * Rebuild @p path for one write in fresh blocks of @p chunk: store @p value
 * under @p key, or (@p kind PT_WRITE_REMOVE) remove the present key. The
 * bottom node changes (a deepest node through the seam's entry write, or an
 * internal node's branch: an inline entry, or a new one); every node above
 * it is copied with its new branch. A removal that leaves a subtree one key
 * puts that key inline in its parent, and one that leaves an internal node
 * one branch folds that branch into its place (path compression restored),
 * so the shape is a fresh build's. Returns false on allocation failure, with
 * the partial work in @p chunk.
 *
 * TRANSIENT: inside a multi-write commit build (@p attempt, NULL for a
 * single op), a step whose node that same build created is still
 * unpublished, so it takes the new child in place and nothing above it is
 * copied. The build's fresh nodes are closed upward (a fresh node's parent
 * is fresh), so the first one met from the bottom is the deepest.
 */
static bool pt_build_up(pt_chunk_t *chunk, const pt_path_t *path, unsigned i,
                        pt_sub_t sub, pt_build_t *out,
                        const velo_ptrie_attempt_t *attempt);
#if PT_KB
static int pt_kb_build(pt_chunk_t *chunk, const pt_path_t *path,
                       pt_write_kind_t kind, word_t value, pt_build_t *out,
                       const velo_ptrie_attempt_t *attempt);
#endif

static bool
pt_build(pt_chunk_t *chunk, const pt_path_t *path, uint64_t key,
         pt_write_kind_t kind, word_t value, pt_build_t *out,
         const velo_ptrie_attempt_t *attempt)
{
    const pt_model_t *m = chunk->model;
    out->ndisplaced = 0;
    out->added = (path->end != PT_END_PRESENT);
    out->removed = false;
    out->removed_key = 0;
    if (path->end == PT_END_EMPTY) {
        assert(kind == PT_WRITE_STORE);
        out->root = pt_node_new_chain(chunk, 0, path->path, key, value);
        return out->root != NULL;
    }
#if PT_KB
    if (!m->keyed) {
        int r = pt_kb_build(chunk, path, kind, value, out, attempt);
        if (r >= 0) {
            return r != 0;
        }
    }
#endif

    /* The bottom step: what its parent's branch holds afterwards. */
    assert(path->depth > 0 && "a descent of a non-empty trie passes its root");
    unsigned i = path->depth - 1;
    const pt_step_t *step = &path->steps[i];
    bool deepest = pt_step_child_level(step) == MAX_LEVELS;
    pt_sub_t sub = {PT_SUB_NONE, 0, {0, 0}};
    velo_ptrie_node_t *fresh = NULL;
    if (deepest && path->end != PT_END_SPLIT) {
        if (!pt_build_leaf(chunk, path, key, kind, value, out, &sub)) {
            return false;
        }
    } else if (path->end == PT_END_SPLIT) {
        fresh =
            pt_node_split(chunk, step->node, step->bit, path->kp, key, value);
        if (!fresh) {
            return false;
        }
        pt_displace(out, pt_node_block(m, step->node, deepest));
        sub.kind = PT_SUB_NODE;
        sub.node = (word_t)fresh;
    } else if (path->at_inline) {
        if (!pt_build_inline(chunk, path, key, kind, value, out, &sub)) {
            return false;
        }
    } else {
        /* A new branch: the key alone in its subtree, so inline. */
        assert(path->end == PT_END_ABSENT && kind == PT_WRITE_STORE);
        pt_sub_t add = {PT_SUB_ENTRY, 0, {(word_t)key, value}};
        fresh = pt_node_with_sub(chunk, step->node, step->index, &add);
        if (!fresh) {
            return false;
        }
        pt_displace_inode(out, m, step->node);
        sub.kind = PT_SUB_NODE;
        sub.node = (word_t)fresh;
    }

    pt_level_note(out, chunk, i, sub);
    return pt_build_up(chunk, path, i, sub, out, attempt);
}

/* Every step above step @p i, whose node @p sub replaces: a copy holding
 * the new branch, or the branch gone; then the root. The K-bucket rebuilds
 * and a rebase (pt_rebase) share it. */
static bool
pt_build_up(pt_chunk_t *chunk, const pt_path_t *path, unsigned i, pt_sub_t sub,
            pt_build_t *out, const velo_ptrie_attempt_t *attempt)
{
    const pt_model_t *m = chunk->model;
    const pt_step_t *step;
    velo_ptrie_node_t *fresh;
    while (i-- > 0) {
        step = &path->steps[i];
        /* Under K-buckets a node can replace an inline entry (a push-down
         * or a merge), which the slot's copy cannot hold in place. */
        if (sub.kind == PT_SUB_NODE &&
            !(PT_KB && pt_node_is_inline(step->node, step->index))) {
            if (attempt && pt_attempt_fresh(attempt, step->node)) {
                pt_node_set_child(step->node, step->index, sub.node);
                out->root = path->steps[0].node;
                return true;
            }
            fresh = pt_node_dup(chunk, step->node);
            if (fresh) {
                pt_node_set_child(fresh, step->index, sub.node);
            }
        } else if (sub.kind == PT_SUB_ENTRY ||
                   (PT_KB && sub.kind == PT_SUB_NODE) ||
                   pt_node_child_count(step->node) > 2) {
            fresh = pt_node_with_sub(chunk, step->node, step->index, &sub);
        } else {
            if (!pt_collapse(chunk, step, step->index, out, &sub)) {
                return false;
            }
            pt_displace_inode(out, m, step->node);
            pt_level_note(out, chunk, i, sub);
            continue;
        }
        if (!fresh) {
            return false;
        }
        pt_displace_inode(out, m, step->node);
        sub.kind = PT_SUB_NODE;
        sub.node = (word_t)fresh;
        pt_level_note(out, chunk, i, sub);
    }
    if (sub.kind == PT_SUB_ENTRY) {
        /* One key left in the whole trie: the root is its chain. */
        out->root = pt_node_new_chain(
            chunk, 0, pt_model_path(m, (uint64_t)sub.entry[0]),
            (uint64_t)sub.entry[0], pt_model_value(m, sub.entry[1]));
        return out->root != NULL;
    }
    out->root = sub.kind == PT_SUB_NODE ? (velo_ptrie_node_t *)sub.node : NULL;
    return true;
}

/* A dense op's key, read off the snapshot it commits against: an APPEND
 * stores at the last key + 1 (0 in an empty trie), a POP removes the last,
 * a BACK op writes the key `back` before the end (last key + 1 - back). */
typedef enum {
    PT_DERIVE_NONE,
    PT_DERIVE_APPEND,
    PT_DERIVE_POP,
    PT_DERIVE_BACK
} pt_derive_t;

/* An update's callback, or none: a plain store or remove. */
typedef struct {
    pt_write_kind_t kind; /* STORE or REMOVE */
    word_t value;         /* STORE without fn */
    velo_ptrie_update_fn fn;
    void *ctx;
    pt_derive_t derive;
    uint64_t *out_key; /* a derived op's key, written at its commit */
    word_t *out_value; /* a POP's removed value word */
    uint64_t back;     /* a BACK op's distance from the end, at least 1 */
    bool *out_found;   /* whether the last derive found a key */
} pt_op_t;

/* The last entry (the greatest key) of the plain trie at @p node: false
 * when it is empty. A dense op's whole read of the snapshot. */
static bool
pt_last(const pt_model_t *m, const velo_ptrie_node_t *node, uint64_t *key,
        word_t *value)
{
    unsigned bit = 0;
    uint64_t acc = 0;
    while (node != NULL) {
        unsigned plen = pt_node_prefix_len(node);
        unsigned levels = pt_node_branch_levels(node);
        if (plen > 0) {
            acc = (acc << (plen * WIDTH)) | pt_node_prefix(node);
        }
        unsigned child_level = bit + plen + levels;
        bool deepest = child_level == MAX_LEVELS;
        pt_bitmap_t bits = pt_node_bitmap(node);
        if (bits == 0) {
            return false;
        }
        unsigned index = 63u - velo_bit_clz64((uint64_t)bits);
        uint64_t path = (acc << (levels * WIDTH)) | index;
        if (deepest) {
            pt_shape_t shape = pt_node_shape(m, node, true);
            const word_t *entries;
            unsigned n;
            (void)pt_leaf_branch(node, shape, index, &entries, &n);
            const word_t *e = entries + (size_t)(n - 1) * shape.entry_words;
            *key = path;
            *value = pt_entry_value(m, e);
            return true;
        }
        if (pt_node_is_inline(node, index)) {
            const word_t *e = pt_node_inline_entry(node, index);
            *key = (uint64_t)e[0];
            *value = pt_inline_value(m, e);
            return true;
        }
        node = (const velo_ptrie_node_t *)pt_node_get_child(node, index);
        bit = child_level;
        acc = path;
    }
    return false;
}

/* pt_derive_key's decision on a snapshot whose last key is @p last (@p any:
 * it is not empty). */
static bool
pt_derive_found(const pt_op_t *op, bool any, uint64_t last, uint64_t *key)
{
    if (op->derive == PT_DERIVE_APPEND) {
        if (any && last == UINT64_MAX) {
            return false; /* no next index: nothing to write */
        }
        *key = any ? last + 1 : 0;
        return true;
    }
    if (op->derive == PT_DERIVE_BACK) {
        if (!any || op->back - 1 > last) {
            return false;
        }
        *key = last - (op->back - 1);
        return true;
    }
    *key = last;
    return any;
}

/* The key derived op @p op writes on the snapshot @p root: false when it
 * writes nothing (a POP of an empty trie, an APPEND after UINT64_MAX, a
 * BACK op past the start). */
static bool
pt_derive_key(const pt_model_t *m, const pt_op_t *op,
              const velo_ptrie_node_t *root, uint64_t *key)
{
    uint64_t last = 0;
    word_t v = 0;
    bool any = pt_last(m, root, &last, &v);
    bool found = pt_derive_found(op, any, last, key);
    if (op->out_found) {
        *op->out_found = found;
    }
    return found;
}

/* Decide @p op against @p path in a trie of model @p m: what to write, and
 * the value to store. */
static pt_write_kind_t
pt_decide(const pt_model_t *m, const pt_op_t *op, const pt_path_t *path,
          word_t *value)
{
    bool present = (path->end == PT_END_PRESENT);
    if (op->kind == PT_WRITE_REMOVE) {
        return present ? PT_WRITE_REMOVE : PT_WRITE_NONE;
    }
    word_t v = op->value;
    if (op->fn) {
        uintptr_t out = 0;
        if (!op->fn(present ? (uintptr_t)path->value : 0, present, op->ctx,
                    &out)) {
            return PT_WRITE_NONE;
        }
        v = (word_t)out;
    }
    v = pt_model_value(m, v);
    if (present && path->value == v) {
        return PT_WRITE_NONE;
    }
    *value = v;
    return PT_WRITE_STORE;
}

#if PT_COMBINE
static inline bool pt_combine_wanted(velo_ptrie_t *trie, unsigned retries);
static inline void pt_combine_sense(const velo_ptrie_t *trie, unsigned retries);
static int pt_combine_publish(velo_ptrie_t *trie, uint64_t key,
                              const pt_op_t *op, const pt_path_t *path,
                              velo_qsbr_domain_t *limbo, bool own_domain);
#endif

#define VELO_PTRIE_C_COMMIT
#include "ptrie_commit.inc"
#undef VELO_PTRIE_C_COMMIT

int
velo_ptrie_insert(velo_ptrie_t *trie, uint64_t key, uintptr_t value)
{
    if (!trie) {
        return -1;
    }
    pt_op_t op = {PT_WRITE_STORE, (word_t)value, NULL, NULL};
    return pt_commit_op(trie, key, &op) < 0 ? -1 : 0;
}

int
velo_ptrie_update(velo_ptrie_t *trie, uint64_t key, velo_ptrie_update_fn fn,
                  void *ctx)
{
    if (!trie || !fn) {
        return -1;
    }
    pt_op_t op = {PT_WRITE_STORE, 0, fn, ctx};
    return pt_commit_op(trie, key, &op);
}

/* A walk's visit of one entry of a plain or keyed trie (pt_each,
 * pt_each_from). */
typedef bool (*pt_entry_fn)(uint64_t key, word_t value, void *ctx);

#define VELO_PTRIE_C_DENSE
#include "ptrie_dense.inc"
#undef VELO_PTRIE_C_DENSE

int
velo_ptrie_remove(velo_ptrie_t *trie, uint64_t key)
{
    if (!trie) {
        return -1;
    }
    pt_op_t op = {PT_WRITE_REMOVE, 0, NULL, NULL};
    return pt_commit_op(trie, key, &op);
}

uintptr_t
velo_ptrie_find(const velo_ptrie_t *trie, uint64_t key, uintptr_t not_found)
{
    if (!trie) {
        return not_found;
    }
    pt_path_t path;
    pt_descend(
        &trie->model,
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_acquire)),
        key, &path);
    return path.end == PT_END_PRESENT ? (uintptr_t)path.value : not_found;
}

bool
velo_ptrie_lookup(const velo_ptrie_t *trie, uint64_t key, uintptr_t *out)
{
    if (!trie) {
        return false;
    }
    pt_path_t path;
    pt_descend(
        &trie->model,
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_acquire)),
        key, &path);
    if (path.end != PT_END_PRESENT) {
        return false;
    }
    *out = (uintptr_t)path.value;
    return true;
}

bool
velo_ptrie_contains(const velo_ptrie_t *trie, uint64_t key)
{
    if (!trie) {
        return false;
    }
    pt_path_t path;
    pt_descend(
        &trie->model,
        pt_root_node(atomic_load_explicit(&trie->root, memory_order_acquire)),
        key, &path);
    return path.end == PT_END_PRESENT;
}

/* -------------------------------------------------------------------------- */
/*                                 ATTEMPTS */
/* -------------------------------------------------------------------------- */

/* An open-addressing index from a key word to an entry of an attempt's set
 * (stored plus one, so 0 is an empty slot), one entry per KEY: key words
 * are compared by the index's model, so two equal words of a keyed trie
 * share an entry. Every slot keeps its key's path, so the index never
 * hashes a key: the caller hashes it once (pt_model_path) for the index,
 * the descent and the commit's re-descent, and a doubling places by the kept
 * path. Equal paths are compared by key; unequal ones never are. It doubles
 * at half load. */
typedef struct {
    const pt_model_t *model; /* NULL: plain words (an address index) */
    uint64_t *keys;
    uint64_t *paths;
    uint32_t *slots;
    uint32_t cap; /* a power of two, or 0 */
    uint32_t len;
} pt_index_t;

static inline uint32_t
pt_index_slot(uint64_t kpath, uint32_t cap)
{
    kpath ^= kpath >> 33;
    kpath *= 0xff51afd7ed558ccdull;
    kpath ^= kpath >> 33;
    return (uint32_t)kpath & (cap - 1);
}

static inline bool
pt_index_eq(const pt_index_t *ix, uint32_t h, uint64_t key, uint64_t kpath)
{
    if (ix->paths[h] != kpath) {
        return false;
    }
    return ix->model ? pt_model_eq(ix->model, ix->keys[h], key)
                     : ix->keys[h] == key;
}

/* The entry of @p key (path @p kpath) plus one, or 0 when absent. */
static uint32_t
pt_index_get(const pt_index_t *ix, uint64_t key, uint64_t kpath)
{
    if (ix->cap == 0) {
        return 0;
    }
    for (uint32_t h = pt_index_slot(kpath, ix->cap);;
         h = (h + 1) & (ix->cap - 1)) {
        if (ix->slots[h] == 0) {
            return 0;
        }
        if (pt_index_eq(ix, h, key, kpath)) {
            return ix->slots[h];
        }
    }
}

static void
pt_index_place(uint64_t *keys, uint64_t *paths, uint32_t *slots, uint32_t cap,
               uint64_t key, uint64_t kpath, uint32_t slot)
{
    uint32_t h = pt_index_slot(kpath, cap);
    while (slots[h] != 0) {
        h = (h + 1) & (cap - 1);
    }
    keys[h] = key;
    paths[h] = kpath;
    slots[h] = slot;
}

/* Index @p key (path @p kpath) at entry @p entry, replacing its old entry;
 * false on allocation failure. */
static bool
pt_index_put(pt_index_t *ix, uint64_t key, uint64_t kpath, uint32_t entry)
{
    if (ix->cap != 0) {
        for (uint32_t h = pt_index_slot(kpath, ix->cap); ix->slots[h] != 0;
             h = (h + 1) & (ix->cap - 1)) {
            if (pt_index_eq(ix, h, key, kpath)) {
                ix->slots[h] = entry + 1;
                return true;
            }
        }
    }
    if ((ix->len + 1) * 2 > ix->cap) {
        uint32_t cap = ix->cap ? ix->cap * 2 : 16;
        uint64_t *keys = malloc((size_t)cap * sizeof(*keys));
        uint64_t *paths = malloc((size_t)cap * sizeof(*paths));
        uint32_t *slots = calloc(cap, sizeof(*slots));
        if (!keys || !paths || !slots) {
            free(keys);
            free(paths);
            free(slots);
            return false;
        }
        for (uint32_t i = 0; i < ix->cap; i++) {
            if (ix->slots[i] != 0) {
                pt_index_place(keys, paths, slots, cap, ix->keys[i],
                               ix->paths[i], ix->slots[i]);
            }
        }
        free(ix->keys);
        free(ix->paths);
        free(ix->slots);
        ix->keys = keys;
        ix->paths = paths;
        ix->slots = slots;
        ix->cap = cap;
    }
    pt_index_place(ix->keys, ix->paths, ix->slots, ix->cap, key, kpath,
                   entry + 1);
    ix->len++;
    return true;
}

static void
pt_index_clear(pt_index_t *ix)
{
    if (ix->len > 0) {
        memset(ix->slots, 0, (size_t)ix->cap * sizeof(*ix->slots));
        ix->len = 0;
    }
}

static void
pt_index_fini(pt_index_t *ix)
{
    free(ix->keys);
    free(ix->paths);
    free(ix->slots);
    ix->keys = NULL;
    ix->paths = NULL;
    ix->slots = NULL;
    ix->cap = 0;
    ix->len = 0;
}

/* A growable array of fixed-size entries. */
typedef struct {
    void *items;
    uint32_t len;
    uint32_t cap;
} pt_vec_t;

/* Room for one more entry of @p size bytes, zeroed; NULL on allocation
 * failure. */
static void *
pt_vec_push(pt_vec_t *v, size_t size)
{
    if (v->len == v->cap) {
        uint32_t cap = v->cap ? v->cap * 2 : 8;
        void *items = realloc(v->items, (size_t)cap * size);
        if (!items) {
            return NULL;
        }
        v->items = items;
        v->cap = cap;
    }
    void *entry = (char *)v->items + (size_t)v->len++ * size;
    memset(entry, 0, size);
    return entry;
}

/* What the attempt read: present with a value, or absent. */
typedef struct {
    uint64_t key;
    uint64_t path; /* pt_model_path(key), hashed once */
    bool present;
    word_t value;
} pt_read_t;

/* What the attempt will write: the key's final state. */
typedef struct {
    uint64_t key;
    uint64_t path;        /* pt_model_path(key), hashed once */
    pt_write_kind_t kind; /* STORE or REMOVE */
    word_t value;
} pt_write_t;

/* A key or value word an attempt's commit holds or drops. */
typedef struct {
    uint64_t word;
    bool value; /* a value word (else a key word) */
} pt_ref_t;

struct velo_ptrie_attempt {
    velo_ptrie_t *trie;
    uintptr_t snapshot; /* the root it reads, ungated */
    bool gated;         /* it holds the trie's commit gate */
    bool locked;        /* it holds the trie's own-domain lock */
    bool own_domain;    /* it retires into the trie's own domain */
    velo_qsbr_domain_t *limbo;
    bool eligible; /* its next begin takes the gate */
    bool open;     /* between begin and commit / abort */
    /* A bulk op's: any root change since the snapshot conflicts, so one lost
     * CAS makes it gate-eligible (it never rebases a big build). */
    bool strict;
    /* A bulk op's structural build, in place of the write set's. */
    struct pt_bulk *bulk;

    pt_vec_t reads; /* pt_read_t */
    pt_index_t read_index;
    pt_vec_t writes; /* pt_write_t */
    pt_index_t write_index;
    /* Deferred appends (word_t): built after the writes, at the end of the
     * root the commit publishes on, and read by nothing. */
    pt_vec_t appends;

    /* A commit's build: the chunk, which chunk entry each built block is
     * (by address), the published blocks it displaces, and the key and value
     * words it newly stores (each held by the trie from before the CAS) or
     * removes or replaces (each released after a grace period), when the
     * keys or values take references. */
    pt_chunk_t chunk;
    pt_index_t fresh;
    pt_vec_t displaced; /* pt_block_t */
    pt_vec_t held;      /* pt_ref_t */
    pt_vec_t dropped;   /* pt_ref_t */
    /* Release records for `dropped`, allocated before the CAS; any a
     * failed commit reserved are kept for the next one, freed at destroy. */
    pt_vec_t drops; /* pt_key_drop_t * */
};

#define VELO_PTRIE_C_ATTEMPT
#include "ptrie_attempt.inc"
#undef VELO_PTRIE_C_ATTEMPT

#if PT_COMBINE
#define VELO_PTRIE_C_COMBINE
#include "ptrie_combine.inc"
#undef VELO_PTRIE_C_COMBINE
#endif

size_t
velo_ptrie_count(const velo_ptrie_t *trie)
{
    if (!trie) {
        return 0;
    }
    const pt_root_rec_t *r =
        pt_root_rec(atomic_load_explicit(&trie->root, memory_order_acquire));
    assert(r == NULL || r->count >= 0);
    return r != NULL ? (size_t)r->count : 0;
}

/* How velo_ptrie_reclaim and velo_ptrie_pending hold the own-domain lock. */
typedef enum {
    PT_CALL_HELD,  /* this thread's open attempt already holds it */
    PT_CALL_TAKEN, /* taken for the call */
    PT_CALL_BUSY,  /* another thread has it and this one may not wait */
} pt_call_lock_t;

/* The LOCK ORDER is the own-domain lock, then the commit gate: a bare-thread
 * writer holds the lock while it waits for the gate (or a combiner). So a
 * thread holding any trie's gate or lock (tl_pt_held) never waits for a
 * domain lock it does not hold: it takes the lock only if it is free. */
static pt_call_lock_t
pt_call_lock(velo_ptrie_t *trie)
{
    if (tl_pt_locked == trie) {
        return PT_CALL_HELD;
    }
    if (tl_pt_held == NULL) {
        pt_domain_lock(trie);
        return PT_CALL_TAKEN;
    }
    return pt_domain_trylock(trie) ? PT_CALL_TAKEN : PT_CALL_BUSY;
}

size_t
velo_ptrie_reclaim(velo_ptrie_t *trie)
{
    if (!trie) {
        return 0;
    }
    pt_call_lock_t lock = pt_call_lock(trie);
    if (lock == PT_CALL_BUSY) {
        return 0;
    }
    velo_qsbr_domain_t *own =
        atomic_load_explicit(&trie->domain, memory_order_acquire);
    size_t n = velo_qsbr_reclaim(own);
    /* An emptied limbo gives its record array back: a bare-thread writer's
     * many small tries would otherwise each keep their peak limbo's. */
    velo_qsbr_trim(own);
    if (lock == PT_CALL_TAKEN) {
        pt_domain_unlock(trie);
    }
    return n;
}

size_t
velo_ptrie_pending(const velo_ptrie_t *trie)
{
    if (!trie) {
        return 0;
    }
    /* The lock is the one mutable part of a const trie. */
    velo_ptrie_t *mut = (velo_ptrie_t *)trie;
    pt_call_lock_t lock = pt_call_lock(mut);
    if (lock == PT_CALL_BUSY) {
        return 0;
    }
    size_t n = velo_qsbr_pending(
        atomic_load_explicit(&mut->domain, memory_order_acquire));
    if (lock == PT_CALL_TAKEN) {
        pt_domain_unlock(mut);
    }
    return n;
}

/* -------------------------------------------------------------------------- */
/*                              BULK OPERATIONS */
/* -------------------------------------------------------------------------- */

/* Each bulk op is ONE commit of an attempt on dst: one build, one root CAS.
 * It is STRICT (a lost CAS conflicts and the re-run takes the gate), and
 * its build is either the attempt's write set (blind writes, any model,
 * TRANSIENT) or, on a plain trie without value ops, a STRUCTURAL build:
 * the MERGE WALK (a union that keeps every subtree no key reaches) or a
 * whole REBUILD, bottom-up, of the result (which displaces all of dst). */

typedef enum {
    PT_BULK_UNION,      /* insert_many, update_from */
    PT_BULK_INTERSECT,  /* keep dst's keys that src holds */
    PT_BULK_DIFFERENCE, /* remove src's keys */
} pt_bulk_op_t;

typedef enum {
    PT_BULK_ATTEMPT, /* blind writes through the write set */
    PT_BULK_MERGE,   /* the merge walk (a union) */
    PT_BULK_REBUILD, /* the whole result, bottom-up */
} pt_bulk_way_t;

/* Sorted (key, value word) pairs. */
typedef struct {
    uint64_t *keys;
    word_t *vals;
    size_t len;
    size_t cap;
} pt_kv_t;

static bool
pt_kv_push(pt_kv_t *v, uint64_t key, word_t value)
{
    if (v->len == v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 64;
        uint64_t *keys = realloc(v->keys, cap * sizeof(*keys));
        if (!keys) {
            return false;
        }
        v->keys = keys;
        word_t *vals = realloc(v->vals, cap * sizeof(*vals));
        if (!vals) {
            return false;
        }
        v->vals = vals;
        v->cap = cap;
    }
    v->keys[v->len] = key;
    v->vals[v->len++] = value;
    return true;
}

static void
pt_kv_fini(pt_kv_t *v)
{
    free(v->keys);
    free(v->vals);
}

/* A structural build's plan and scratch, read by pt_bulk_build. */
typedef struct pt_bulk {
    pt_bulk_op_t op;
    pt_bulk_way_t way; /* MERGE or REBUILD */
    pt_kv_t ys;        /* the operand's keys: sorted, distinct */
    pt_kv_t x;         /* scratch: the keys of the dst subtree rebuilt */
    pt_kv_t r;         /* scratch: the result */
    velo_ptrie_attempt_t *a;
    bool failed; /* an allocation failed */
} pt_bulk_t;

/* One entry of an enumeration; false stops it (allocation failure). */

#if PT_KB
static bool pt_kb_each(const pt_bucket_t *b, unsigned level, uint64_t acc,
                       pt_entry_fn fn, void *ctx);
#endif

/* Every entry of the subtree at @p node (its prefix starting at level
 * @p bit, @p acc the path levels above it), in path order: a plain trie's
 * key is its path, rebuilt from the levels; a keyed trie's is its stored
 * word. False when @p fn stopped it. */
static bool
pt_each(const pt_model_t *m, const velo_ptrie_node_t *node, unsigned bit,
        uint64_t acc, pt_entry_fn fn, void *ctx)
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
            const word_t *entries;
            unsigned n;
            (void)pt_leaf_branch(node, shape, index, &entries, &n);
            for (unsigned i = 0; i < n && more; i++) {
                const word_t *e = entries + (size_t)i * shape.entry_words;
                more = fn(m->keyed ? (uint64_t)e[0] : path,
                          pt_entry_value(m, e), ctx);
            }
        } else if (pt_node_is_inline(node, index)) {
            const word_t *e = pt_node_inline_entry(node, index);
            more = fn((uint64_t)e[0], pt_inline_value(m, e), ctx);
        } else {
#if PT_KB
            word_t cw = pt_node_get_child(node, index);
            more = pt_kb_is(cw)
                       ? pt_kb_each(pt_kb_of(cw), child_level, path, fn, ctx)
                       : pt_each(m, (const velo_ptrie_node_t *)cw, child_level,
                                 path, fn, ctx);
#else
            more = pt_each(
                m, (const velo_ptrie_node_t *)pt_node_get_child(node, index),
                child_level, path, fn, ctx);
#endif
        }
        if (!more) {
            return false;
        }
    }
    return true;
}

/* Every entry of the trie whose root word is @p word. */
static bool
pt_each_root(const pt_model_t *m, uintptr_t word, pt_entry_fn fn, void *ctx)
{
    velo_ptrie_node_t *root = pt_root_node(word);
#if PT_KB
    if (root && pt_kb_is((word_t)(uintptr_t)root)) {
        return pt_kb_each(pt_kb_of((word_t)(uintptr_t)root), 0, 0, fn, ctx);
    }
#endif
    return root == NULL || pt_each(m, root, 0, 0, fn, ctx);
}

int
velo_ptrie_walk(const velo_ptrie_t *trie, velo_ptrie_walk_fn fn, void *ctx)
{
    if (!trie || !fn) {
        return -1;
    }
    /* One root load: nothing below it is freed while the caller holds off
     * quiescence, which the callback's contract keeps. */
    uintptr_t word = atomic_load_explicit(&trie->root, memory_order_acquire);
    return pt_each_root(&trie->model, word, fn, ctx) ? 0 : 1;
}

static bool
pt_kv_visit(uint64_t key, word_t value, void *ctx)
{
    pt_kv_t *v = ctx;
    assert(v->len == 0 || v->keys[v->len - 1] < key);
    return pt_kv_push(v, key, value);
}

/* @p out = @p x OP the sorted @p ny pairs at @p yk / @p yv; a key in both
 * takes y's value (a dict update). False on allocation failure. */
static bool
pt_merge(const pt_kv_t *x, const uint64_t *yk, const word_t *yv, size_t ny,
         pt_bulk_op_t op, pt_kv_t *out)
{
    size_t i = 0;
    size_t j = 0;
    while (i < x->len || j < ny) {
        bool ok = true;
        if (j == ny || (i < x->len && x->keys[i] < yk[j])) {
            if (op != PT_BULK_INTERSECT) {
                ok = pt_kv_push(out, x->keys[i], x->vals[i]);
            }
            i++;
        } else if (i == x->len || yk[j] < x->keys[i]) {
            if (op == PT_BULK_UNION) {
                ok = pt_kv_push(out, yk[j], yv[j]);
            }
            j++;
        } else {
            if (op == PT_BULK_UNION) {
                ok = pt_kv_push(out, yk[j], yv[j]);
            } else if (op == PT_BULK_INTERSECT) {
                ok = pt_kv_push(out, x->keys[i], x->vals[i]);
            }
            i++;
            j++;
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

/* The subtree of the sorted, distinct plain keys [lo, hi) of @p kv below
 * level @p bit, as its parent's branch holds it (one key: inline), in
 * *@p out; each node is built once, at its final size. False on allocation
 * failure. */
static bool
pt_bulk_node(pt_chunk_t *chunk, const pt_kv_t *kv, size_t lo, size_t hi,
             unsigned bit, pt_sub_t *out)
{
    const pt_model_t *m = chunk->model;
    const uint64_t *keys = kv->keys;
    assert(hi > lo);
    if (hi - lo == 1) {
        out->kind = PT_SUB_ENTRY;
        out->entry[0] = (word_t)keys[lo];
        out->entry[1] = m->keys_only ? 0 : kv->vals[lo];
        return true;
    }
    unsigned level = bit;
    while (pt_key_chunk(keys[lo], level, 1) ==
           pt_key_chunk(keys[hi - 1], level, 1)) {
        level++;
    }
    assert(level < MAX_LEVELS);
#if PT_KB
    if (hi - lo <= PT_KB && level + 1 != MAX_LEVELS) {
        /* pt_kb_make's rule: 2..K keys not in one deepest node. */
        if (!pt_chunk_reserve(chunk)) {
            return false;
        }
        pt_bucket_t *bk = pt_kb_alloc(chunk, pt_kb_fixed(bit), keys + lo,
                                      kv->vals + lo, (unsigned)(hi - lo));
        out->kind = PT_SUB_NODE;
        out->node = (word_t)bk | PT_KB_CHILD;
        return bk != NULL;
    }
#endif
    unsigned plen = level - bit;
    uint64_t prefix = pt_key_chunk(keys[lo], bit, plen);
    if (level + 1 == MAX_LEVELS) {
        pt_bitmap_t bm = 0;
        for (size_t i = lo; i < hi; i++) {
            bm |= pt_branch_bit((unsigned)pt_key_chunk(keys[i], level, 1));
        }
        if (!pt_chunk_reserve(chunk)) {
            return false;
        }
        velo_ptrie_node_t *node =
            pt_leaf_create_plain(chunk, plen, prefix, bm, kv->vals + lo);
        out->kind = PT_SUB_NODE;
        out->node = (word_t)node;
        return node != NULL;
    }
    pt_sub_t subs[BRANCHES];
    unsigned idx[BRANCHES];
    unsigned nb = 0;
    for (size_t i = lo; i < hi;) {
        uint64_t c = pt_key_chunk(keys[i], level, 1);
        size_t j = i + 1;
        while (j < hi && pt_key_chunk(keys[j], level, 1) == c) {
            j++;
        }
        if (!pt_bulk_node(chunk, kv, i, j, level + 1, &subs[nb])) {
            return false;
        }
        idx[nb++] = (unsigned)c;
        i = j;
    }
    if (!pt_chunk_reserve(chunk)) {
        return false;
    }
    velo_ptrie_node_t *node =
        pt_node_create_n(chunk, plen, prefix, nb, idx, subs);
    out->kind = PT_SUB_NODE;
    out->node = (word_t)node;
    return node != NULL;
}

/* The root whose whole trie is @p sub (a node, or one key: its chain). */
static bool
pt_bulk_root_of(pt_chunk_t *chunk, const pt_sub_t *sub,
                velo_ptrie_node_t **root)
{
    if (sub->kind == PT_SUB_NODE) {
        *root = (velo_ptrie_node_t *)sub->node;
        return true;
    }
    assert(sub->kind == PT_SUB_ENTRY);
    if (!pt_chunk_reserve(chunk)) {
        return false;
    }
    *root = pt_node_new_chain(chunk, 0, (uint64_t)sub->entry[0],
                              (uint64_t)sub->entry[0],
                              pt_model_value(chunk->model, sub->entry[1]));
    return *root != NULL;
}

/* The root of the sorted, distinct plain keys of @p kv in *@p root. */
static bool
pt_bulk_root(pt_chunk_t *chunk, const pt_kv_t *kv, velo_ptrie_node_t **root)
{
    if (kv->len == 0) {
        *root = NULL;
        return true;
    }
    pt_sub_t sub;
    return pt_bulk_node(chunk, kv, 0, kv->len, 0, &sub) &&
           pt_bulk_root_of(chunk, &sub, root);
}

/* pt_walk_post's visit: list the published @p node as displaced. */
static void
pt_bulk_displace_visit(velo_ptrie_node_t *node, unsigned bit, void *ctx)
{
    pt_bulk_t *b = ctx;
    pt_block_t *slot = pt_vec_push(&b->a->displaced, sizeof(pt_block_t));
    if (slot) {
        *slot =
            pt_node_block(&b->a->trie->model, node, pt_node_deepest(node, bit));
    } else {
        b->failed = true;
    }
}

#if PT_KB
static void pt_bulk_displace_word(pt_bulk_t *b, word_t w, unsigned bit);
static bool pt_each_word(const pt_model_t *m, word_t w, unsigned bit,
                         uint64_t acc, pt_entry_fn fn, void *ctx);
#endif

/* The published subtree at @p node below level @p bit (or the inline entry
 * @p ientry; either may be absent) united with keys [lo, hi) of the
 * operand, REBUILT whole in *@p out; its nodes are displaced. */
static bool
pt_walk_rebuild(pt_bulk_t *b, velo_ptrie_node_t *node, const word_t *ientry,
                unsigned bit, size_t lo, size_t hi, pt_sub_t *out,
                ptrdiff_t *delta)
{
    const pt_model_t *m = &b->a->trie->model;
    b->x.len = 0;
    b->r.len = 0;
    if (node) {
        uint64_t above = bit ? pt_key_chunk(b->ys.keys[lo], 0, bit) : 0;
#if PT_KB
        if (!pt_each_word(m, (word_t)(uintptr_t)node, bit, above, pt_kv_visit,
                          &b->x)) {
            return false;
        }
        pt_bulk_displace_word(b, (word_t)(uintptr_t)node, bit);
#else
        if (!pt_each(m, node, bit, above, pt_kv_visit, &b->x)) {
            return false;
        }
        pt_walk_post(node, bit, pt_bulk_displace_visit, b);
#endif
    }
    if (ientry &&
        !pt_kv_push(&b->x, (uint64_t)ientry[0], pt_inline_value(m, ientry))) {
        return false;
    }
    if (b->failed || !pt_merge(&b->x, b->ys.keys + lo, b->ys.vals + lo, hi - lo,
                               PT_BULK_UNION, &b->r)) {
        return false;
    }
    *delta += (ptrdiff_t)b->r.len - (ptrdiff_t)b->x.len;
    return pt_bulk_node(&b->a->chunk, &b->r, 0, b->r.len, bit, out);
}

/* THE MERGE WALK: the published internal @p node (below level @p bit) with
 * the operand's keys [lo, hi) stored, in *@p out. A branch no key reaches
 * keeps its old subtree (shared, not copied); each node a key reaches is
 * built once at its final size; a deepest node, or a subtree whose prefix
 * the keys leave, is rebuilt whole. */
static bool
pt_walk_merge(pt_bulk_t *b, velo_ptrie_node_t *node, unsigned bit, size_t lo,
              size_t hi, pt_sub_t *out, ptrdiff_t *delta)
{
    const pt_model_t *m = &b->a->trie->model;
    pt_chunk_t *chunk = &b->a->chunk;
    const uint64_t *keys = b->ys.keys;
#if PT_KB
    if (pt_kb_is((word_t)(uintptr_t)node)) {
        return pt_walk_rebuild(b, node, NULL, bit, lo, hi, out, delta);
    }
#endif
    unsigned plen = pt_node_prefix_len(node);
    uint64_t prefix = pt_node_prefix(node);
    if (pt_node_deepest(node, bit) ||
        pt_key_chunk(keys[lo], bit, plen) != prefix ||
        pt_key_chunk(keys[hi - 1], bit, plen) != prefix) {
        return pt_walk_rebuild(b, node, NULL, bit, lo, hi, out, delta);
    }
    assert(pt_node_branch_levels(node) == 1);
    unsigned level = bit + plen;
    pt_bitmap_t bm = pt_node_bitmap(node);
    /* Each touched branch's result, from its group of keys. */
    pt_sub_t tsubs[BRANCHES];
    unsigned tidx[BRANCHES];
    unsigned nt = 0;
    pt_bitmap_t tm = 0;
    bool same_shape = true; /* every touched branch was and stays a node */
    for (size_t i = lo; i < hi;) {
        unsigned c = (unsigned)pt_key_chunk(keys[i], level, 1);
        size_t j = i + 1;
        while (j < hi && pt_key_chunk(keys[j], level, 1) == c) {
            j++;
        }
        pt_sub_t *sub = &tsubs[nt];
        sub->kind = PT_SUB_NONE;
        bool ok;
        if ((bm & pt_branch_bit(c)) == 0) {
            ok = pt_bulk_node(chunk, &b->ys, i, j, level + 1, sub);
            *delta += (ptrdiff_t)(j - i);
            same_shape = false;
        } else if (pt_node_is_inline(node, c)) {
            ok = pt_walk_rebuild(b, NULL, pt_node_inline_entry(node, c),
                                 level + 1, i, j, sub, delta);
            same_shape = false;
        } else {
            ok = pt_walk_merge(b,
                               (velo_ptrie_node_t *)pt_node_get_child(node, c),
                               level + 1, i, j, sub, delta);
            same_shape = same_shape && sub->kind == PT_SUB_NODE;
        }
        if (!ok) {
            return false;
        }
        tm |= pt_branch_bit(c);
        tidx[nt++] = c;
        i = j;
    }
    pt_bulk_displace_visit(node, bit, b);
    if (b->failed || !pt_chunk_reserve(chunk)) {
        return false;
    }
    velo_ptrie_node_t *fresh;
    if (same_shape) {
        /* The shape stays: one copy, its touched children replaced. */
        fresh = pt_node_dup(chunk, node);
        for (unsigned k = 0; fresh && k < nt; k++) {
            pt_node_set_child(fresh, tidx[k], tsubs[k].node);
        }
    } else {
        /* A branch appears or changes kind: the node's slots rebuilt. */
        pt_sub_t subs[BRANCHES];
        unsigned idx[BRANCHES];
        unsigned nb = 0;
        unsigned k = 0;
        for (pt_bitmap_t bits = bm | tm; bits != 0; bits &= bits - 1) {
            unsigned c = velo_bit_ctz64((uint64_t)bits);
            pt_sub_t *sub = &subs[nb];
            if (tm & pt_branch_bit(c)) {
                *sub = tsubs[k++];
            } else if (pt_node_is_inline(node, c)) {
                const word_t *e = pt_node_inline_entry(node, c);
                sub->kind = PT_SUB_ENTRY;
                sub->entry[0] = e[0];
                sub->entry[1] = m->keys_only ? 0 : e[1];
            } else {
                sub->kind = PT_SUB_NODE;
                sub->node = pt_node_get_child(node, c);
            }
            idx[nb++] = c;
        }
        fresh = pt_node_create_n(chunk, plen, prefix, nb, idx, subs);
    }
    out->kind = PT_SUB_NODE;
    out->node = (word_t)fresh;
    return fresh != NULL;
}

/* The structural build of the attempt's bulk op on @p root: *@p out is the
 * new root and *@p delta the change in the key count. Plain tries without
 * value ops only (no key or value word is referenced). */
static bool
pt_bulk_build(velo_ptrie_attempt_t *a, velo_ptrie_node_t *root,
              velo_ptrie_node_t **out, ptrdiff_t *delta)
{
    pt_bulk_t *b = a->bulk;
    const pt_model_t *m = &a->trie->model;
    assert(!m->keyed && !m->holds_values);
    pt_chunk_reset(&a->chunk);
    pt_index_clear(&a->fresh);
    a->displaced.len = 0;
    a->held.len = 0;
    a->dropped.len = 0;
    b->a = a;
    b->failed = false;
    *delta = 0;
    if (b->way == PT_BULK_MERGE && root != NULL && b->ys.len > 0) {
        assert(b->op == PT_BULK_UNION);
        pt_sub_t sub;
        return pt_walk_merge(b, root, 0, 0, b->ys.len, &sub, delta) &&
               pt_bulk_root_of(&a->chunk, &sub, out);
    }
    if (b->way == PT_BULK_MERGE && b->ys.len == 0) {
        *out = root;
        return true;
    }
    b->x.len = 0;
    b->r.len = 0;
    if (root) {
#if PT_KB
        if (!pt_each_word(m, (word_t)(uintptr_t)root, 0, 0, pt_kv_visit,
                          &b->x)) {
            return false;
        }
        pt_bulk_displace_word(b, (word_t)(uintptr_t)root, 0);
#else
        if (!pt_each(m, root, 0, 0, pt_kv_visit, &b->x)) {
            return false;
        }
        pt_walk_post(root, 0, pt_bulk_displace_visit, b);
#endif
    }
    if (b->failed ||
        !pt_merge(&b->x, b->ys.keys, b->ys.vals, b->ys.len, b->op, &b->r)) {
        return false;
    }
    *delta = (ptrdiff_t)b->r.len - (ptrdiff_t)b->x.len;
    return pt_bulk_root(&a->chunk, &b->r, out);
}

/* One blind write straight into the write set, skipping its index: the
 * build applies the writes in order, so a later write of a key wins, and a
 * blind write reads nothing to validate. */
static bool
pt_bulk_blind(velo_ptrie_attempt_t *a, uint64_t key, pt_write_kind_t kind,
              word_t value)
{
    pt_write_t *w = pt_vec_push(&a->writes, sizeof(pt_write_t));
    if (!w) {
        return false;
    }
    w->key = key;
    w->path = pt_model_path(&a->trie->model, key);
    w->kind = kind;
    w->value = kind == PT_WRITE_STORE ? pt_chunk_value(&a->chunk, value) : 0;
    return true;
}

/* An attempt-path bulk op's source of blind writes. */
typedef struct {
    velo_ptrie_attempt_t *a;
    pt_bulk_op_t op;
    const velo_ptrie_t *src;
    uintptr_t src_root; /* the one snapshot of src the run reads */
} pt_bulk_fill_t;

static bool
pt_bulk_fill_visit(uint64_t key, word_t value, void *ctx)
{
    pt_bulk_fill_t *f = ctx;
    switch (f->op) {
    case PT_BULK_UNION:
        return pt_bulk_blind(f->a, key, PT_WRITE_STORE, value);
    case PT_BULK_DIFFERENCE:
        return pt_bulk_blind(f->a, key, PT_WRITE_REMOVE, 0);
    case PT_BULK_INTERSECT: {
        pt_path_t path;
        pt_descend(&f->src->model, pt_root_node(f->src_root), key, &path);
        return path.end == PT_END_PRESENT ||
               pt_bulk_blind(f->a, key, PT_WRITE_REMOVE, 0);
    }
    }
    return false;
}

/* Every new pair of insert_many, sorted by key; a later duplicate wins. */
typedef struct {
    uint64_t key;
    size_t at;
} pt_key_at_t;

static int
pt_key_at_cmp(const void *pa, const void *pb)
{
    const pt_key_at_t *x = pa;
    const pt_key_at_t *y = pb;
    if (x->key != y->key) {
        return x->key < y->key ? -1 : 1;
    }
    return x->at < y->at ? -1 : x->at > y->at;
}

/* @p out = the distinct keys of @p keys with their values (PT_PRESENT
 * without @p values), sorted; a later duplicate wins. */
static bool
pt_bulk_sorted(const pt_model_t *m, const uint64_t *keys,
               const uintptr_t *values, size_t n, pt_kv_t *out)
{
    if (n > SIZE_MAX / sizeof(pt_key_at_t)) {
        return false;
    }
    pt_key_at_t *order = malloc((n ? n : 1) * sizeof(*order));
    if (!order) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        order[i].key = keys[i];
        order[i].at = i;
    }
    qsort(order, n, sizeof(*order), pt_key_at_cmp);
    bool ok = true;
    for (size_t i = 0; i < n && ok; i++) {
        if (i + 1 < n && order[i + 1].key == order[i].key) {
            continue;
        }
        word_t v = values ? (word_t)values[order[i].at] : PT_PRESENT;
        ok = pt_kv_push(out, order[i].key, pt_model_value(m, v));
    }
    free(order);
    return ok;
}

/* The way a bulk @p op of @p n operand keys into @p dst (which holds about
 * @p m keys) is built: the attempt build (TRANSIENT) when the op is small
 * against dst, and on every keyed or value-referencing trie; otherwise a
 * union takes the merge walk (which keeps what it does not reach) and an
 * intersection or difference rebuilds the result. */
static pt_bulk_way_t
pt_bulk_way(const velo_ptrie_t *dst, pt_bulk_op_t op, size_t n, size_t m)
{
    if (dst->model.keyed || dst->model.holds_values) {
        return PT_BULK_ATTEMPT;
    }
    if (op != PT_BULK_INTERSECT && n < m / 8) {
        return PT_BULK_ATTEMPT;
    }
    return op == PT_BULK_UNION ? PT_BULK_MERGE : PT_BULK_REBUILD;
}

/* Run bulk @p op on @p dst until it commits, built the @p way given: the
 * operand is @p src (read from one snapshot per run) or, for an
 * insert_many, @p keys / @p values. Returns 0 or -1. */
static int
pt_bulk_run(velo_ptrie_t *dst, const velo_ptrie_t *src, pt_bulk_op_t op,
            pt_bulk_way_t way, const uint64_t *keys, const uintptr_t *values,
            size_t n)
{
    assert(keys != NULL || src != NULL);
    pt_bulk_t b = {.op = op, .way = way};
    velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(dst);
    int rc = a ? 0 : -1;
    if (rc == 0 && way != PT_BULK_ATTEMPT) {
        /* A plain operand's keys are plain words: read once, up front. */
        bool ok = keys ? pt_bulk_sorted(&dst->model, keys, values, n, &b.ys)
                       : pt_each_root(&src->model,
                                      atomic_load_explicit(
                                          &src->root, memory_order_acquire),
                                      pt_kv_visit, &b.ys);
        rc = ok ? 0 : -1;
        a->bulk = &b;
        if (rc == 0 && op == PT_BULK_UNION && b.ys.len == 0) {
            rc = 1; /* nothing to store: no commit */
        }
    }
    if (a) {
        a->strict = true;
    }
    while (rc == 0) {
        if (velo_ptrie_attempt_begin(a) != 0) {
            rc = -1;
            break;
        }
        bool ok = true;
        if (way != PT_BULK_ATTEMPT) {
            /* the build reads b */
        } else if (keys) {
            for (size_t i = 0; i < n && ok; i++) {
                ok = pt_bulk_blind(a, keys[i], PT_WRITE_STORE,
                                   values ? (word_t)values[i] : PT_PRESENT);
            }
        } else {
            /* The words read here stay valid to the commit: nothing
             * reports quiescence between begin and a commit's CAS. */
            pt_bulk_fill_t f = {
                a, op, src,
                atomic_load_explicit(&src->root, memory_order_acquire)};
            const velo_ptrie_t *from = op == PT_BULK_INTERSECT ? dst : src;
            uintptr_t word = op == PT_BULK_INTERSECT ? a->snapshot : f.src_root;
            ok = pt_each_root(&from->model, word, pt_bulk_fill_visit, &f);
        }
        if (!ok) {
            velo_ptrie_attempt_abort(a);
            rc = -1;
            break;
        }
        int c = velo_ptrie_attempt_commit(a);
        if (c != VELO_PTRIE_CONFLICT) {
            rc = c == VELO_PTRIE_COMMITTED ? 0 : -1;
            break;
        }
    }
    if (a) {
        a->bulk = NULL;
    }
    velo_ptrie_attempt_destroy(a);
    pt_kv_fini(&b.ys);
    pt_kv_fini(&b.x);
    pt_kv_fini(&b.r);
    return rc < 0 ? -1 : 0;
}

/* Can @p src's key words be @p dst's (and, for @p values, its value
 * words)? */
static bool
pt_bulk_compatible(const velo_ptrie_t *dst, const velo_ptrie_t *src,
                   bool values)
{
    const pt_model_t *d = &dst->model;
    const pt_model_t *s = &src->model;
    if (d->keyed != s->keyed ||
        (d->keyed && (d->ops.eq != s->ops.eq || d->ctx != s->ctx))) {
        return false;
    }
    return !values || d->keys_only == s->keys_only;
}

/* @p src's way for @p op into @p dst. */
static pt_bulk_way_t
pt_bulk_way_from(const velo_ptrie_t *dst, const velo_ptrie_t *src,
                 pt_bulk_op_t op)
{
    return pt_bulk_way(dst, op, velo_ptrie_count(src), velo_ptrie_count(dst));
}

int
velo_ptrie_insert_many(velo_ptrie_t *trie, const uint64_t *keys,
                       const uintptr_t *values, size_t n)
{
    if (!trie || (n > 0 && !keys)) {
        return -1;
    }
    if (n == 0) {
        return 0;
    }
    return pt_bulk_run(
        trie, NULL, PT_BULK_UNION,
        pt_bulk_way(trie, PT_BULK_UNION, n, velo_ptrie_count(trie)), keys,
        values, n);
}

int
velo_ptrie_update_from(velo_ptrie_t *dst, const velo_ptrie_t *src)
{
    if (!dst || !src || !pt_bulk_compatible(dst, src, true)) {
        return -1;
    }
    return pt_bulk_run(dst, src, PT_BULK_UNION,
                       pt_bulk_way_from(dst, src, PT_BULK_UNION), NULL, NULL,
                       0);
}

int
velo_ptrie_intersect_from(velo_ptrie_t *dst, const velo_ptrie_t *src)
{
    if (!dst || !src || !pt_bulk_compatible(dst, src, false)) {
        return -1;
    }
    return pt_bulk_run(dst, src, PT_BULK_INTERSECT,
                       pt_bulk_way_from(dst, src, PT_BULK_INTERSECT), NULL,
                       NULL, 0);
}

int
velo_ptrie_difference_from(velo_ptrie_t *dst, const velo_ptrie_t *src)
{
    if (!dst || !src || !pt_bulk_compatible(dst, src, false)) {
        return -1;
    }
    return pt_bulk_run(dst, src, PT_BULK_DIFFERENCE,
                       pt_bulk_way_from(dst, src, PT_BULK_DIFFERENCE), NULL,
                       NULL, 0);
}

#if PT_KB
#define VELO_PTRIE_C_FRAGMENT
#include "ptrie_kbucket.inc"
#undef VELO_PTRIE_C_FRAGMENT
#endif
