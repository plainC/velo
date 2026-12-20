/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/*
 * ptrie_root.inc: THE ROOT RECORD of ptrie.c (included once, by ptrie.c):
 * what the root word points at, one per published snapshot, and its
 * make / aim / free / retire helpers every commit path uses.
 *
 * Needs from the parent, before the include: <stddef.h>, <stdint.h>,
 * <string.h>, velo/qsbr.h, velo/lib/ptrie_pool.h; velo_ptrie_node_t and
 * PT_GATE.
 */

#ifndef VELO_PTRIE_C_ROOT
#error "include only from ptrie.c"
#endif

/* What one published snapshot is: its root node, and what each commit
 * keeps exact for it. Immutable once published; a commit publishes a new
 * one and retires the one it replaced. 64 bytes (not line-aligned), the
 * unused words kept for per-snapshot fields to come (each an O(1) delta per
 * commit). */
typedef struct pt_root_rec {
    velo_ptrie_node_t *node; /* NULL: the trie is empty */
    int64_t count;           /* distinct keys */
    uint64_t version;        /* commits since the trie was created */
    uint64_t spare[5];
} pt_root_rec_t;

_Static_assert(sizeof(pt_root_rec_t) == 64, "a root record is 64 bytes");
_Static_assert(_Alignof(pt_root_rec_t) > 1,
               "a root record pointer's low bit is free");

static inline const pt_root_rec_t *
pt_root_rec(uintptr_t word)
{
    return (const pt_root_rec_t *)(word & ~PT_GATE);
}

static inline velo_ptrie_node_t *
pt_root_node(uintptr_t word)
{
    const pt_root_rec_t *r = pt_root_rec(word);
    return r != NULL ? r->node : NULL;
}

/* Where root records come from: the node pool, outside the node seam (a
 * record is no node), unless a test counts them. */
#ifndef PT_ROOT_REC_ALLOC
#define PT_ROOT_REC_ALLOC velo_ptrie_pool_alloc
#endif
#ifndef PT_ROOT_REC_RELEASE
#define PT_ROOT_REC_RELEASE velo_ptrie_pool_free
#endif

/* Aim the unpublished record @p r at @p node, @p delta keys and one commit on
 * from @p base's (the root word it will replace). */
static void
pt_root_rec_aim(pt_root_rec_t *r, uintptr_t base, velo_ptrie_node_t *node,
                ptrdiff_t delta)
{
    const pt_root_rec_t *b = pt_root_rec(base);
    r->node = node;
    r->count = (b != NULL ? b->count : 0) + (int64_t)delta;
    r->version = (b != NULL ? b->version : 0) + 1;
}

/* A record aimed as pt_root_rec_aim does; NULL on allocation failure. */
static pt_root_rec_t *
pt_root_rec_make(uintptr_t base, velo_ptrie_node_t *node, ptrdiff_t delta)
{
    pt_root_rec_t *r = PT_ROOT_REC_ALLOC(sizeof(pt_root_rec_t));
    if (r != NULL) {
        memset(r, 0, sizeof(*r));
        pt_root_rec_aim(r, base, node, delta);
    }
    return r;
}

static void
pt_root_rec_free(void *r)
{
    if (r != NULL) {
        PT_ROOT_REC_RELEASE(r, sizeof(pt_root_rec_t));
    }
}

/* Retire the record the commit replaced (@p base), into a reserved slot. */
static void
pt_root_rec_retire(velo_qsbr_domain_t *limbo, uintptr_t base)
{
    const pt_root_rec_t *b = pt_root_rec(base);
    if (b != NULL) {
        velo_qsbr_retire(limbo, (void *)(uintptr_t)b, pt_root_rec_free);
    }
}
