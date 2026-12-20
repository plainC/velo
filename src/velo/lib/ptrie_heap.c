/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lib/ptrie_heap.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"  /* VELO_ARENA_ASAN, VELO_ARENA_POISON / _UNPOISON */
#include "velo/bitops.h" /* velo_bit_clz64 / _ctz64 */
#include "velo/collections/ptrie.h" /* velo_ptrie_reserve_node_space */
#include "velo/config.h"            /* VELO_CONFIG_MAX_SCHEDULERS */
#include "velo/core/addrspace.h"
#include "velo/decimal.h"
#include "velo/lib/ptrie_pool.h" /* VELO_PTRIE_POOL_MAX_BLOCK */
#include "velo/scheduler.h"      /* velo_scheduler_self_owned */
#include "velo/text_out.h"       /* velo_text_printf */
#include "velo/types.h"          /* velo_scheduler_t */

/* LeakSanitizer's root-region call (the GCC/Clang runtimes ship it). */
#if VELO_ARENA_ASAN && !defined(_MSC_VER)
#define PH_LSAN 1
#include <sanitizer/lsan_interface.h>
#else
#define PH_LSAN 0
#endif

/*
 * THE CHUNK. A chunk is PH_CH_BYTES aligned to its size, so a block's chunk
 * is its address with the low bits cleared. It starts with its header
 * (ph_chunk_t) and a FREE BITMAP of one bit per granule; blocks start at
 * granule PH_G0. The header granules are never a block, so no block spans
 * two chunks and a block at PH_G0 has no left neighbour.
 *
 * A FREE BLOCK (at least two granules) keeps its size and its list links in
 * its first and last words: head = size | next << PH_SZ_BITS, tail = size |
 * prev << PH_SZ_BITS. A link names a granule as chunk index << PH_GBITS |
 * granule, decoded through g_ch_base. The bitmap marks the FIRST and LAST
 * granule of every free block (free blocks are always merged with their free
 * neighbours, so these two bits are all a freeing block needs to find them);
 * every other bit is clear. An allocated block carries nothing.
 *
 * THE SHARD. Free blocks sit on a shard's size-segregated lists: one per
 * granule count up to the pool's largest block, then one per power of two.
 * An allocation takes the first non-empty list at or above its size and
 * splits the rest off, or cuts from the top of the shard's current chunk; a
 * cut that does not fit leaves the chunk's rest on the lists and moves to a
 * new chunk (a spare one first). A block freed back to the top lowers it.
 *
 * MEMORY BACK TO THE SYSTEM: when the top falls two commit steps below what
 * is committed, the steps above the next one are decommitted; when a chunk
 * other than the current one holds no block, it is decommitted but for its
 * first page and becomes a SPARE any shard takes next. Under ASan nothing is
 * decommitted: every chunk is committed whole and registered as a
 * LeakSanitizer root region (values hang off nodes), and a block freed to
 * the heap is zeroed so a stale pointer in it cannot hide a leak (a block
 * the pool caches keeps its words, as a cached malloc block did).
 *
 * A REMOTE LIST is merged only by its shard's owner, at its next heap call:
 * blocks freed to a scheduler id no scheduler takes again, or to the shared
 * shard while no thread without a scheduler calls in, wait there (counted in
 * remote_bytes) and are not given back to the system.
 */

#define PH_G 8u
#define PH_CH_BYTES ((size_t)1 << VELO_PTRIE_HEAP_CHUNK_LOG)
#define PH_GBITS (VELO_PTRIE_HEAP_CHUNK_LOG - 3)
#define PH_CH_GRANULES ((uint32_t)1 << PH_GBITS)
#define PH_GMASK ((uint64_t)PH_CH_GRANULES - 1u)
/* The commit step: 2 MiB, or an eighth of a small chunk. */
#define PH_STEP                                                                \
    (PH_CH_BYTES >= ((size_t)16 << 20) ? ((size_t)2 << 20) : PH_CH_BYTES / 8u)
#define PH_HDR_BYTES 64u
#define PH_BITMAP_BYTES (PH_CH_BYTES / PH_G / 8u)
#define PH_G0 ((uint32_t)VELO_PTRIE_HEAP_FIRST_GRANULE)
#define PH_SZ_BITS PH_GBITS
#define PH_SZ_MASK (((uint64_t)1 << PH_SZ_BITS) - 1u)
/* Exact lists for 2..PH_SMALL granules, then one per power of two. */
#define PH_SMALL (VELO_PTRIE_POOL_MAX_BLOCK / PH_G)
#define PH_SMALL_LOG 7u
#define PH_BINS (PH_SMALL + 1u + 32u)
#define PH_BIN_WORDS ((PH_BINS + 63u) / 64u)
/* The shard of threads that own no scheduler (and the owner id it stamps). */
#define PH_SHARED VELO_CONFIG_MAX_SCHEDULERS

_Static_assert(VELO_PTRIE_HEAP_CHUNK_LOG >= 21 &&
                   VELO_PTRIE_HEAP_CHUNK_LOG <= 27,
               "a chunk is 2 MiB to 128 MiB (a link and a size share a word)");
_Static_assert(PH_G0 == (PH_HDR_BYTES + PH_BITMAP_BYTES) / PH_G,
               "the header and the bitmap precede the first block");
_Static_assert(VELO_PTRIE_HEAP_MAX_CHUNKS <= ((uint32_t)1 << 16) &&
                   16 + 2 * PH_GBITS <= 64,
               "a link and a size share one word");
_Static_assert(((uint32_t)1 << PH_SMALL_LOG) <= PH_SMALL + 1u &&
                   PH_SMALL + 1u < ((uint32_t)1 << (PH_SMALL_LOG + 1u)),
               "PH_SMALL_LOG is log2 of the first power-of-two list's size");
_Static_assert(PH_STEP * 8u <= PH_CH_BYTES && PH_STEP > PH_BITMAP_BYTES,
               "the bitmap lies in the first commit step");

typedef struct ph_chunk {
    uint32_t index;
    _Atomic uint32_t owner;      /* shard id; read by any freeing thread */
    uint32_t used;               /* granules handed out; owner only */
    size_t committed;            /* bytes from the base; owner only */
    struct ph_chunk *next_spare; /* under g_ch_lock */
} ph_chunk_t;

_Static_assert(sizeof(ph_chunk_t) <= PH_HDR_BYTES, "the header fits");

typedef struct ph_shard {
    uint64_t bins[PH_BINS]; /* list heads (links), 0 = empty */
    uint64_t nonempty[PH_BIN_WORDS];
    ph_chunk_t *cur; /* the chunk the top is in, or NULL */
    uint32_t top;    /* granule of cur's top */
    size_t listed;   /* bytes in the free blocks on the lists (stats only) */
    uint32_t id;
    char pad[64]; /* the remote list is written by other threads */
    /* Remote frees: word 0 of a block is the next block, word 1 its
     * granules. */
    _Atomic(void *) remote;
    _Atomic size_t remote_bytes;
} ph_shard_t;

static uintptr_t g_ch_base[VELO_PTRIE_HEAP_MAX_CHUNKS]; /* index -> base */
static atomic_flag g_ch_lock = ATOMIC_FLAG_INIT;
static uint32_t g_ch_count; /* under g_ch_lock */
static ph_chunk_t *g_spare; /* under g_ch_lock */
static size_t g_nspare;     /* under g_ch_lock */
static char *g_resv;        /* the up-front reservation, under g_ch_lock */
static size_t g_resv_bytes; /* under g_ch_lock */
static size_t g_resv_used;  /* under g_ch_lock */
/* Set by the first chunk reservation and by an explicit reservation request,
 * whichever comes first: VELO_PTRIE_RESERVE_GB is read only by the former. */
static atomic_flag g_resv_asked = ATOMIC_FLAG_INIT;
static _Atomic size_t g_committed;

/* A scheduler's shard is created by its owner on first use and kept for the
 * next scheduler with that id, which adopts its chunks and remote list. */
static _Atomic(ph_shard_t *) g_shards[PH_SHARED];
static ph_shard_t g_shared = {.id = PH_SHARED};
static atomic_flag g_shared_lock = ATOMIC_FLAG_INIT;

static void
ph_lock(atomic_flag *lock)
{
    while (atomic_flag_test_and_set_explicit(lock, memory_order_acquire)) {
    }
}

static void
ph_unlock(atomic_flag *lock)
{
    atomic_flag_clear_explicit(lock, memory_order_release);
}

static inline ph_chunk_t *
ph_chunk_of(const void *p)
{
    return (ph_chunk_t *)((uintptr_t)p & ~(uintptr_t)(PH_CH_BYTES - 1u));
}

static inline uint32_t
ph_gran(const ph_chunk_t *c, const void *p)
{
    return (uint32_t)(((uintptr_t)p - (uintptr_t)c) / PH_G);
}

static inline char *
ph_at(ph_chunk_t *c, uint32_t gran)
{
    return (char *)c + (size_t)gran * PH_G;
}

static inline uint64_t
ph_link(ph_chunk_t *c, uint32_t gran)
{
    return ((uint64_t)c->index << PH_GBITS) | gran;
}

static inline char *
ph_ptr(uint64_t link)
{
    return (char *)(g_ch_base[link >> PH_GBITS] +
                    (uintptr_t)(link & PH_GMASK) * PH_G);
}

static inline uint64_t
ph_get(const char *p)
{
    uint64_t w;
    memcpy(&w, p, sizeof w);
    return w;
}

static inline void
ph_put(char *p, uint64_t w)
{
    VELO_ARENA_UNPOISON(p, sizeof w);
    memcpy(p, &w, sizeof w);
}

static inline uint32_t
ph_size(const char *p)
{
    return (uint32_t)(ph_get(p) & PH_SZ_MASK);
}

static inline uint64_t *
ph_bitw(ph_chunk_t *c, uint32_t gran)
{
    return (uint64_t *)((char *)c + PH_HDR_BYTES) + (gran >> 6);
}

static inline bool
ph_bit(ph_chunk_t *c, uint32_t gran)
{
    return (*ph_bitw(c, gran) >> (gran & 63u)) & 1u;
}

static inline void
ph_bit_set(ph_chunk_t *c, uint32_t gran, bool on)
{
    uint64_t m = (uint64_t)1 << (gran & 63u);
    if (on) {
        *ph_bitw(c, gran) |= m;
    } else {
        *ph_bitw(c, gran) &= ~m;
    }
}

static inline unsigned
ph_bin(uint32_t g)
{
    if (g <= PH_SMALL) {
        return g;
    }
    return PH_SMALL + 1u + (63u - velo_bit_clz64(g)) - PH_SMALL_LOG;
}

/* Put the free block of @p g granules at @p gran on its list. */
static void
ph_insert(ph_shard_t *h, ph_chunk_t *c, uint32_t gran, uint32_t g)
{
    unsigned bin = ph_bin(g);
    uint64_t head = h->bins[bin];
    char *p = ph_at(c, gran);
    if (g > 2) {
        VELO_ARENA_POISON(p + PH_G, (size_t)(g - 2) * PH_G);
    }
    ph_put(p, g | head << PH_SZ_BITS);
    ph_put(p + (size_t)(g - 1) * PH_G, g);
    if (head != 0) {
        char *hp = ph_ptr(head);
        uint32_t hg = ph_size(hp);
        ph_put(hp + (size_t)(hg - 1) * PH_G, hg | ph_link(c, gran)
                                                      << PH_SZ_BITS);
    }
    h->bins[bin] = ph_link(c, gran);
    h->nonempty[bin >> 6] |= (uint64_t)1 << (bin & 63u);
    h->listed += (size_t)g * PH_G;
    ph_bit_set(c, gran, true);
    ph_bit_set(c, gran + g - 1, true);
}

/* Take the free block of @p g granules at @p gran off its list. */
static void
ph_remove(ph_shard_t *h, ph_chunk_t *c, uint32_t gran, uint32_t g)
{
    unsigned bin = ph_bin(g);
    char *p = ph_at(c, gran);
    uint64_t next = ph_get(p) >> PH_SZ_BITS;
    uint64_t prev = ph_get(p + (size_t)(g - 1) * PH_G) >> PH_SZ_BITS;
    if (prev != 0) {
        char *pp = ph_ptr(prev);
        ph_put(pp, ph_size(pp) | next << PH_SZ_BITS);
    } else {
        h->bins[bin] = next;
        if (next == 0) {
            h->nonempty[bin >> 6] &= ~((uint64_t)1 << (bin & 63u));
        }
    }
    if (next != 0) {
        char *np = ph_ptr(next);
        uint32_t ng = ph_size(np);
        ph_put(np + (size_t)(ng - 1) * PH_G, ng | prev << PH_SZ_BITS);
    }
    ph_bit_set(c, gran, false);
    ph_bit_set(c, gran + g - 1, false);
    h->listed -= (size_t)g * PH_G;
}

/* The first non-empty list at or above @p bin, or PH_BINS. */
static unsigned
ph_find(const ph_shard_t *h, unsigned bin)
{
    for (unsigned w = bin >> 6; w < PH_BIN_WORDS; w++) {
        uint64_t m = h->nonempty[w];
        if (w == bin >> 6) {
            m &= ~(uint64_t)0 << (bin & 63u);
        }
        if (m != 0) {
            return w * 64u + velo_bit_ctz64(m);
        }
    }
    return PH_BINS;
}

static void
ph_commit_add(ptrdiff_t bytes)
{
    if (bytes >= 0) {
        atomic_fetch_add_explicit(&g_committed, (size_t)bytes,
                                  memory_order_relaxed);
    } else {
        atomic_fetch_sub_explicit(&g_committed, (size_t)-bytes,
                                  memory_order_relaxed);
    }
}

static bool ph_reserve(size_t bytes);

bool
velo_ptrie_heap_parse_reserve_gb(const char *text, uint32_t *gb)
{
    uint32_t v = 0;
    if (!velo_parse_decimal(text, &v) || v > VELO_PTRIE_HEAP_RESERVE_GB_MAX) {
        return false;
    }
    *gb = v;
    return true;
}

/* The first chunk reservation of the process: unless a reservation was
 * asked for explicitly, take the one VELO_PTRIE_RESERVE_GB names. A bad
 * value or a refused range warns and leaves the heap growing by chunks. */
static void
ph_reserve_from_env(void)
{
    if (atomic_flag_test_and_set_explicit(&g_resv_asked,
                                          memory_order_relaxed)) {
        return;
    }
    /* NOLINTNEXTLINE(concurrency-mt-unsafe): read once, at the first chunk */
    const char *raw = getenv("VELO_PTRIE_RESERVE_GB");
    uint32_t gb = 0;
    if (raw == NULL || raw[0] == '\0') {
        return;
    }
    if (!velo_ptrie_heap_parse_reserve_gb(raw, &gb)) {
        velo_text_printf(stderr,
                         "velo: VELO_PTRIE_RESERVE_GB=\"%s\" is not a whole "
                         "number of GiB from 0 to %u; ignored\n",
                         raw, VELO_PTRIE_HEAP_RESERVE_GB_MAX);
        return;
    }
    if (gb > 0 && !ph_reserve((size_t)gb << 30)) {
        velo_text_printf(stderr,
                         "velo: VELO_PTRIE_RESERVE_GB=%u: not reserved; ptrie "
                         "node space grows %u MiB at a time\n",
                         gb, (unsigned)(PH_CH_BYTES >> 20));
    }
}

/* A chunk for shard @p owner: a spare one, else a new one cut from the
 * reservation or reserved on its own; NULL when none can be had. */
static ph_chunk_t *
ph_chunk_get(uint32_t owner)
{
    ph_reserve_from_env();
    ph_lock(&g_ch_lock);
    ph_chunk_t *c = g_spare;
    if (c != NULL) {
        g_spare = c->next_spare;
        g_nspare--;
        ph_unlock(&g_ch_lock);
        atomic_store_explicit(&c->owner, owner, memory_order_relaxed);
        c->used = 0;
        return c;
    }
    char *base = NULL;
    bool own_reservation = false;
    if (g_resv != NULL && g_resv_used < g_resv_bytes &&
        g_ch_count < VELO_PTRIE_HEAP_MAX_CHUNKS) {
        base = g_resv + g_resv_used;
        g_resv_used += PH_CH_BYTES;
    }
    ph_unlock(&g_ch_lock);
    if (base == NULL) {
        base = velo_addrspace_reserve(PH_CH_BYTES, PH_CH_BYTES);
        if (base == NULL) {
            return NULL;
        }
        own_reservation = true;
    }
#if VELO_ARENA_ASAN
    size_t first = PH_CH_BYTES;
#else
    size_t first = PH_STEP;
#endif
    if (!velo_addrspace_commit(base, first)) {
        /* A chunk cut from the reservation stays unused, like the rest of
         * an exhausted reservation. */
        if (own_reservation) {
            velo_addrspace_release(base, PH_CH_BYTES);
        }
        return NULL;
    }
    ph_lock(&g_ch_lock);
    if (g_ch_count >= VELO_PTRIE_HEAP_MAX_CHUNKS) {
        ph_unlock(&g_ch_lock);
        velo_addrspace_decommit(base, first);
        if (own_reservation) {
            velo_addrspace_release(base, PH_CH_BYTES);
        }
        return NULL;
    }
    uint32_t index = g_ch_count++;
    g_ch_base[index] = (uintptr_t)base;
    ph_unlock(&g_ch_lock);
#if PH_LSAN
    __lsan_register_root_region(base, PH_CH_BYTES);
#endif
    c = (ph_chunk_t *)base;
    c->index = index;
    atomic_store_explicit(&c->owner, owner, memory_order_relaxed);
    c->used = 0;
    c->committed = first;
    c->next_spare = NULL;
    ph_commit_add((ptrdiff_t)first);
    return c;
}

/* Chunk @p c holds no block and is not a top: hand it to the spares. Its
 * one free block is already off the lists, so its bitmap is clear. */
static void
ph_chunk_retire(ph_chunk_t *c)
{
#if !VELO_ARENA_ASAN
    size_t page = velo_addrspace_page_size();
    if (c->committed > page) {
        velo_addrspace_decommit((char *)c + page, c->committed - page);
        ph_commit_add(-(ptrdiff_t)(c->committed - page));
        c->committed = page;
    }
#endif
    ph_lock(&g_ch_lock);
    c->next_spare = g_spare;
    g_spare = c;
    g_nspare++;
    ph_unlock(&g_ch_lock);
}

/* The top of @p h fell: decommit what lies more than a step above it. */
static void
ph_top_fell(ph_shard_t *h)
{
#if VELO_ARENA_ASAN
    VELO_ARENA_POISON(ph_at(h->cur, h->top),
                      h->cur->committed - (size_t)h->top * PH_G);
#else
    ph_chunk_t *c = h->cur;
    size_t topb = (size_t)h->top * PH_G;
    size_t keep = (topb + PH_STEP - 1u) / PH_STEP * PH_STEP + PH_STEP;
    if (c->committed >= keep + PH_STEP) {
        velo_addrspace_decommit((char *)c + keep, c->committed - keep);
        ph_commit_add(-(ptrdiff_t)(c->committed - keep));
        c->committed = keep;
    }
#endif
}

/* Free @p g granules at @p p into its owner @p h, merging neighbours. */
static void
ph_free_local(ph_shard_t *h, char *p, uint32_t g)
{
    ph_chunk_t *c = ph_chunk_of(p);
    uint32_t gran = ph_gran(c, p);
    assert(c->used >= g);
    c->used -= g;
    if (ph_bit(c, gran - 1)) {
        uint32_t lg = ph_size(p - PH_G);
        ph_remove(h, c, gran - lg, lg);
        gran -= lg;
        g += lg;
    }
    uint32_t r = gran + g;
    if (c == h->cur && r == h->top) {
        h->top = gran;
        ph_top_fell(h);
        return;
    }
    if (r < PH_CH_GRANULES && ph_bit(c, r)) {
        uint32_t rg = ph_size(ph_at(c, r));
        ph_remove(h, c, r, rg);
        g += rg;
    }
    if (c != h->cur && c->used == 0) {
        /* Every free granule merged into this one block. */
        assert(gran == PH_G0);
        ph_chunk_retire(c);
        return;
    }
    ph_insert(h, c, gran, g);
}

/* Merge every block on @p h's remote list. */
static void
ph_drain(ph_shard_t *h)
{
    if (atomic_load_explicit(&h->remote, memory_order_relaxed) == NULL) {
        return;
    }
    char *b = atomic_exchange_explicit(&h->remote, NULL, memory_order_acquire);
    size_t bytes = 0;
    while (b != NULL) {
        uint64_t w[2];
        memcpy(w, b, sizeof w);
        ph_free_local(h, b, (uint32_t)w[1]);
        bytes += (size_t)w[1] * PH_G;
        b = (char *)(uintptr_t)w[0];
    }
    atomic_fetch_sub_explicit(&h->remote_bytes, bytes, memory_order_relaxed);
}

/* @p g granules cut from @p h's top; NULL when no chunk or memory. */
static void *
ph_cut(ph_shard_t *h, uint32_t g)
{
    if (h->cur == NULL || h->top + g > PH_CH_GRANULES) {
        ph_chunk_t *c = ph_chunk_get(h->id);
        if (c == NULL) {
            return NULL;
        }
        ph_chunk_t *old = h->cur;
        if (old != NULL) {
            /* The block below a top is never free, so the rest merges with
             * nothing. A one-granule rest cannot be a block: it stays out
             * of every list, and the chunk empties without it. */
            uint32_t rest = PH_CH_GRANULES - h->top;
            if (rest >= 2) {
                ph_insert(h, old, h->top, rest);
            }
        }
        h->cur = c;
        h->top = PH_G0;
    }
    ph_chunk_t *c = h->cur;
    size_t end = (size_t)(h->top + g) * PH_G;
    while (end > c->committed) {
        /* Up to the next step boundary: a spare chunk resumes at a page. */
        size_t to = (c->committed / PH_STEP + 1u) * PH_STEP;
        if (!velo_addrspace_commit((char *)c + c->committed,
                                   to - c->committed)) {
            return NULL;
        }
        ph_commit_add((ptrdiff_t)(to - c->committed));
        c->committed = to;
    }
    char *p = ph_at(c, h->top);
    h->top += g;
    c->used += g;
    return p;
}

static void *
ph_alloc_in(ph_shard_t *h, uint32_t g)
{
    ph_drain(h);
    unsigned bin = ph_find(h, ph_bin(g));
    if (bin == g + 1u) {
        /* A one-granule rest cannot be a free block: look past it. For the
         * largest class that skips the first power-of-two list, whose
         * blocks over g + 1 would also do (fragmentation, not a fault). */
        bin = ph_find(h, g + 2u);
    }
    char *p;
    if (bin < PH_BINS) {
        p = ph_ptr(h->bins[bin]);
        ph_chunk_t *c = ph_chunk_of(p);
        uint32_t gran = ph_gran(c, p);
        uint32_t fg = ph_size(p);
        ph_remove(h, c, gran, fg);
        if (fg > g) {
            ph_insert(h, c, gran + g, fg - g);
        }
        c->used += g;
    } else {
        p = ph_cut(h, g);
        if (p == NULL) {
            return NULL;
        }
    }
    VELO_ARENA_UNPOISON(p, (size_t)g * PH_G);
    return p;
}

/* The calling thread's own scheduler's shard, or NULL (use the shared). */
static ph_shard_t *
ph_mine(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self == NULL) {
        return NULL;
    }
    uint32_t id = (uint32_t)self->header.task_id;
    if (id >= PH_SHARED) {
        return NULL;
    }
    ph_shard_t *h = atomic_load_explicit(&g_shards[id], memory_order_acquire);
    if (h == NULL) {
        h = calloc(1, sizeof(*h));
        if (h == NULL) {
            return NULL;
        }
        h->id = id;
        atomic_store_explicit(&g_shards[id], h, memory_order_release);
    }
    return h;
}

static inline uint32_t
ph_granules(size_t bytes)
{
    uint32_t g = (uint32_t)(bytes / PH_G);
    return g < 2u ? 2u : g;
}

void *
velo_ptrie_heap_alloc(size_t bytes)
{
    assert(bytes % PH_G == 0 && bytes <= VELO_PTRIE_POOL_MAX_BLOCK);
    uint32_t g = ph_granules(bytes);
    ph_shard_t *h = ph_mine();
    if (h != NULL) {
        return ph_alloc_in(h, g);
    }
    ph_lock(&g_shared_lock);
    void *p = ph_alloc_in(&g_shared, g);
    ph_unlock(&g_shared_lock);
    return p;
}

void
velo_ptrie_heap_free(void *block, size_t bytes)
{
    if (block == NULL) {
        return;
    }
    uint32_t g = ph_granules(bytes);
#if VELO_ARENA_ASAN
    memset(block, 0, (size_t)g * PH_G);
#endif
    uint32_t owner =
        atomic_load_explicit(&ph_chunk_of(block)->owner, memory_order_relaxed);
    ph_shard_t *h = ph_mine();
    if (h != NULL && owner == h->id) {
        ph_free_local(h, block, g);
        ph_drain(h);
        return;
    }
    if (h == NULL && owner == PH_SHARED) {
        ph_lock(&g_shared_lock);
        ph_free_local(&g_shared, block, g);
        ph_drain(&g_shared);
        ph_unlock(&g_shared_lock);
        return;
    }
    ph_shard_t *o =
        owner == PH_SHARED
            ? &g_shared
            : atomic_load_explicit(&g_shards[owner], memory_order_acquire);
    /* Counted before the push, so the owner's drain never subtracts first. */
    atomic_fetch_add_explicit(&o->remote_bytes, (size_t)g * PH_G,
                              memory_order_relaxed);
    void *head = atomic_load_explicit(&o->remote, memory_order_relaxed);
    uint64_t w[2] = {0, g};
    do {
        w[0] = (uint64_t)(uintptr_t)head;
        memcpy(block, w, sizeof w);
    } while (!atomic_compare_exchange_weak_explicit(
        &o->remote, &head, block, memory_order_release, memory_order_relaxed));
}

void
velo_ptrie_heap_collect(void)
{
    ph_shard_t *h = ph_mine();
    if (h != NULL) {
        ph_drain(h);
        return;
    }
    ph_lock(&g_shared_lock);
    ph_drain(&g_shared);
    ph_unlock(&g_shared_lock);
}

/* Reserve @p bytes now for later chunks (velo_ptrie_reserve_node_space). */
static bool
ph_reserve(size_t bytes)
{
    size_t most = (size_t)VELO_PTRIE_HEAP_MAX_CHUNKS * PH_CH_BYTES;
    if (bytes == 0) {
        return true;
    }
    if (bytes > most) {
        bytes = most;
    }
    bytes = (bytes + PH_CH_BYTES - 1u) / PH_CH_BYTES * PH_CH_BYTES;
    char *base = velo_addrspace_reserve(bytes, PH_CH_BYTES);
    if (base == NULL) {
        return false;
    }
    ph_lock(&g_ch_lock);
    bool taken = g_resv != NULL;
    if (!taken) {
        g_resv = base;
        g_resv_bytes = bytes;
        g_resv_used = 0;
    }
    ph_unlock(&g_ch_lock);
    if (taken) {
        velo_addrspace_release(base, bytes);
        return false;
    }
    return true;
}

bool
velo_ptrie_reserve_node_space(size_t bytes)
{
#if VELO_PTRIE_HEAP
    if (bytes > 0) {
        (void)atomic_flag_test_and_set_explicit(&g_resv_asked,
                                                memory_order_relaxed);
    }
    return ph_reserve(bytes);
#else
    (void)bytes;
    return false;
#endif
}

void
velo_ptrie_heap_stats(velo_ptrie_heap_stats_t *out)
{
    ph_lock(&g_ch_lock);
    out->chunks = g_ch_count;
    out->spare_chunks = g_nspare;
    out->reserved = g_resv_bytes;
    ph_unlock(&g_ch_lock);
    out->committed = atomic_load_explicit(&g_committed, memory_order_relaxed);
    size_t remote =
        atomic_load_explicit(&g_shared.remote_bytes, memory_order_relaxed);
    for (uint32_t i = 0; i < PH_SHARED; i++) {
        ph_shard_t *h =
            atomic_load_explicit(&g_shards[i], memory_order_acquire);
        if (h != NULL) {
            remote +=
                atomic_load_explicit(&h->remote_bytes, memory_order_relaxed);
        }
    }
    out->remote_bytes = remote;
    ph_shard_t *h = ph_mine();
    if (h != NULL) {
        out->shard_listed = h->listed;
    } else {
        ph_lock(&g_shared_lock);
        out->shard_listed = g_shared.listed;
        ph_unlock(&g_shared_lock);
    }
}
