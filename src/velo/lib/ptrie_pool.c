/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lib/ptrie_pool.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/arena.h"       /* VELO_ARENA_POISON / _UNPOISON */
#include "velo/config.h"      /* VELO_CONFIG_MAX_SCHEDULERS */
#include "velo/core/thread.h" /* velo_spin_lock_wait */
#include "velo/lib/ptrie_heap.h"
#include "velo/scheduler.h"
#include "velo/types.h" /* velo_scheduler_t */

/*
 * Size classes are 8-byte granules: class c serves blocks of c * 8 bytes, so
 * every block of a class is interchangeable.
 *
 * A MAGAZINE is an array of up to PT_POOL_MAG block pointers (Bonwick's
 * magazines). Each magazine set holds two per class, `loaded` and `prev`: an
 * allocation pops `loaded`, a free pushes it, and only when both are empty
 * (allocation) or full (free) does a whole magazine move to or from the
 * class's DEPOT, a locked stack of full magazines plus a few empty ones. A
 * cached block is never written: its magazine holds the pointer, so under
 * ASan the whole block is poisoned while it is cached.
 *
 * DECAY: a growing trie frees each node into the class it is leaving and
 * allocates from the next one up, so the classes it has left only fill their
 * depots. The clock is the count of depot pushes (one per PT_POOL_MAG
 * cached frees; an allocation only reads it, so a pool miss costs no shared
 * write). Every PT_POOL_DECAY_EVERY pushes the pusher, once it holds no lock,
 * hands back to the backing store (pt_pool_back_free) the full magazines of
 * each class no allocation has pulled from in the last PT_POOL_DECAY_AGE
 * pushes. The walk is cheap (131 depot locks); the blocks a pass frees were
 * paid for by the pushes that cached them. Decay lowers the PEAK: the blocks
 * it frees merge and serve other sizes, and where they empty a heap chunk or
 * lower a shard's top, the heap gives their memory back to the system. A
 * pool that sees no frees never decays.
 *
 * Bounds: the depot keeps at most PT_POOL_DEPOT_BYTES (1 MiB) of blocks per
 * class (a full magazine past that goes back to the heap), so the depots hold
 * at most 131 x 1 MiB = 131 MiB at either width: buckets and release
 * records share the node classes up to VELO_PTRIE_POOL_MAX_BLOCK. Each
 * scheduler's set, and the shared one, adds at most two magazines per class
 * (2 x 64 blocks of every class: 8.4 MiB). A destroyed scheduler's set keeps
 * its blocks until a scheduler takes the same id again; ids are reused lowest
 * first, so the sets are bounded by the most schedulers ever live at once.
 */

#define PT_POOL_GRANULE 8u
#define PT_POOL_CLASSES (VELO_PTRIE_POOL_MAX_BLOCK / PT_POOL_GRANULE + 1)
#define PT_POOL_MAG 64u
#define PT_POOL_DEPOT_CAP ((size_t)1 << 20)
#ifdef VELO_PTRIE_POOL_STATS
/* The accounting build reads it from VELO_PTRIE_POOL_DEPOT_KB. */
static size_t pt_pool_depot_bytes(void);
#define PT_POOL_DEPOT_BYTES pt_pool_depot_bytes()
#else
#define PT_POOL_DEPOT_BYTES PT_POOL_DEPOT_CAP
#endif
#define PT_POOL_DEPOT_EMPTIES 8u
/* Depot pushes without a pull after which a class's full magazines decay. */
#define PT_POOL_DECAY_AGE 256u
/* Depot pushes between two decay passes. */
#define PT_POOL_DECAY_EVERY 64u

_Static_assert(VELO_PTRIE_POOL_MAX_BLOCK % PT_POOL_GRANULE == 0,
               "the largest block is a whole class");

typedef struct pt_pool_mag {
    struct pt_pool_mag *next; /* depot list link */
    unsigned count;
    void *rounds[PT_POOL_MAG];
} pt_pool_mag_t;

typedef struct {
    pt_pool_mag_t *loaded[PT_POOL_CLASSES];
    pt_pool_mag_t *prev[PT_POOL_CLASSES];
} pt_pool_set_t;

typedef struct {
    atomic_flag lock;
    pt_pool_mag_t *full;
    size_t nfull;
    pt_pool_mag_t *empty;
    size_t nempty;
    uint64_t last_pull; /* g_depot_pushes at the last pull, under lock */
} pt_pool_depot_t;

/* Per-scheduler magazine sets, created by their scheduler's owner on first
 * use; a slot is touched only by the thread that owns that scheduler. */
static _Atomic(pt_pool_set_t *) g_sets[VELO_CONFIG_MAX_SCHEDULERS];

/* The set for threads that own no scheduler, under its lock. */
static pt_pool_set_t g_shared;
static atomic_flag g_shared_lock = ATOMIC_FLAG_INIT;

static pt_pool_depot_t g_depot[PT_POOL_CLASSES];

/* Depot pushes: the decay's clock, ticked only by a push. */
static _Atomic uint64_t g_depot_pushes;
/* Held by the one decay pass that runs at a time; a pusher that finds it
 * taken skips its pass. */
static atomic_flag g_decay_lock = ATOMIC_FLAG_INIT;

/* A short-hold spin lock: one test-and-set, then core's waiter (pause,
 * yield, sleep) when another thread holds it. Every scheduler frees its
 * limbo through these at teardown. */
static void
pt_pool_spin_lock(atomic_flag *lock)
{
    if (atomic_flag_test_and_set_explicit(lock, memory_order_acquire)) {
        velo_spin_lock_wait(lock);
    }
}

static void
pt_pool_spin_unlock(atomic_flag *lock)
{
    atomic_flag_clear_explicit(lock, memory_order_release);
}

static inline unsigned
pt_pool_class(size_t size)
{
    return (unsigned)((size + PT_POOL_GRANULE - 1) / PT_POOL_GRANULE);
}

static inline size_t
pt_pool_class_bytes(unsigned cls)
{
    return (size_t)cls * PT_POOL_GRANULE;
}

/* The backing store of every block the pool does not cache: the region heap
 * (ptrie_heap.h), or malloc in a VELO_PTRIE_HEAP=0 build. */
static inline void *
pt_pool_back_alloc(unsigned cls)
{
#if VELO_PTRIE_HEAP
    return velo_ptrie_heap_alloc(pt_pool_class_bytes(cls));
#else
    return malloc(pt_pool_class_bytes(cls));
#endif
}

static inline void
pt_pool_back_free(void *block, unsigned cls)
{
#if VELO_PTRIE_HEAP
    velo_ptrie_heap_free(block, pt_pool_class_bytes(cls));
#else
    (void)cls;
    free(block);
#endif
}

#ifdef VELO_PTRIE_POOL_STATS
#define VELO_PTRIE_POOL_C_FRAGMENT
#include "ptrie_pool_stats.inc"
#undef VELO_PTRIE_POOL_C_FRAGMENT
#else
/* Rounds a magazine of class @p cls holds before it is full. */
#define PT_POOL_MAG_CAP(cls) PT_POOL_MAG
#define PT_ST_OUT(req, cls, sign) ((void)0)
#define PT_ST_HELD(cls, sign) ((void)0)
#define PT_ST_BIG(req, sign) ((void)0)
#define PT_ST_MAG(sign) ((void)0)
#define PT_ST_TICK() ((void)0)
#endif

/* The calling thread's own scheduler's set, or NULL (use the shared one). */
static pt_pool_set_t *
pt_pool_own_set(void)
{
    velo_scheduler_t *self = velo_scheduler_self_owned();
    if (self == NULL) {
        return NULL;
    }
    uint32_t id = (uint32_t)self->header.task_id;
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return NULL;
    }
    pt_pool_set_t *set =
        atomic_load_explicit(&g_sets[id], memory_order_acquire);
    if (set == NULL) {
        set = calloc(1, sizeof(*set));
        if (set == NULL) {
            return NULL;
        }
        atomic_store_explicit(&g_sets[id], set, memory_order_release);
    }
    return set;
}

static pt_pool_mag_t *
pt_pool_mag_new(void)
{
    pt_pool_mag_t *mag = malloc(sizeof(*mag));
    if (mag != NULL) {
        PT_ST_MAG(+1);
        mag->count = 0;
    }
    return mag;
}

/* Free a magazine and every block it holds. */
static void
pt_pool_mag_free(pt_pool_mag_t *mag, unsigned cls)
{
    for (unsigned i = 0; i < mag->count; i++) {
        VELO_ARENA_UNPOISON(mag->rounds[i], pt_pool_class_bytes(cls));
        pt_pool_back_free(mag->rounds[i], cls);
        PT_ST_HELD(cls, -1);
    }
    free(mag);
    PT_ST_MAG(-1);
}

/* The decay pass (see DECAY above); called with no pool lock held. */
static void
pt_pool_decay(void)
{
    if (atomic_flag_test_and_set_explicit(&g_decay_lock,
                                          memory_order_acquire)) {
        return;
    }
    uint64_t now = atomic_load_explicit(&g_depot_pushes, memory_order_relaxed);
    for (unsigned cls = 1; cls < PT_POOL_CLASSES; cls++) {
        pt_pool_depot_t *depot = &g_depot[cls];
        pt_pool_mag_t *list = NULL;
        pt_pool_spin_lock(&depot->lock);
        /* A pull stamped after @p now reads as recent, not as a wrap. */
        if (depot->full != NULL && now > depot->last_pull &&
            now - depot->last_pull > PT_POOL_DECAY_AGE) {
            list = depot->full;
            depot->full = NULL;
            depot->nfull = 0;
        }
        pt_pool_spin_unlock(&depot->lock);
        while (list != NULL) {
            pt_pool_mag_t *next = list->next;
            pt_pool_mag_free(list, cls);
            list = next;
        }
    }
    atomic_flag_clear_explicit(&g_decay_lock, memory_order_release);
}

/* A full magazine from the class's depot, which takes @p empty (or NULL) for
 * its empty list; NULL when the depot has none (@p empty stays the
 * caller's). A pull, found or not, marks the class in use for the decay. */
static pt_pool_mag_t *
pt_pool_depot_swap_full(unsigned cls, pt_pool_mag_t *empty)
{
    pt_pool_depot_t *depot = &g_depot[cls];
    uint64_t now = atomic_load_explicit(&g_depot_pushes, memory_order_relaxed);
    pt_pool_spin_lock(&depot->lock);
    if (now > depot->last_pull) {
        depot->last_pull = now; /* a late stamper never moves it back */
    }
    pt_pool_mag_t *full = depot->full;
    if (full != NULL) {
        depot->full = full->next;
        depot->nfull--;
        if (empty != NULL && depot->nempty < PT_POOL_DEPOT_EMPTIES) {
            empty->next = depot->empty;
            depot->empty = empty;
            depot->nempty++;
            empty = NULL;
        }
    }
    pt_pool_spin_unlock(&depot->lock);
    if (full != NULL) {
        if (empty != NULL) {
            PT_ST_MAG(-1);
        }
        free(empty); /* an empty magazine the depot had no room for */
    }
    return full;
}

/* Park the full @p full in the class's depot and take an empty magazine
 * back (a new one if the depot has none); NULL on allocation failure.
 * *@p spill is a full magazine the depot, at its bound, did not take: the
 * caller frees it with pt_pool_mag_free once it holds no lock. *@p decay is
 * set when this push is due a decay pass, which the caller runs likewise. */
static pt_pool_mag_t *
pt_pool_depot_swap_empty(unsigned cls, pt_pool_mag_t *full,
                         pt_pool_mag_t **spill, bool *decay)
{
    uint64_t push =
        atomic_fetch_add_explicit(&g_depot_pushes, 1, memory_order_relaxed);
    *decay = (push % PT_POOL_DECAY_EVERY == PT_POOL_DECAY_EVERY - 1);
    pt_pool_depot_t *depot = &g_depot[cls];
    size_t cap =
        PT_POOL_DEPOT_BYTES / (PT_POOL_MAG_CAP(cls) * pt_pool_class_bytes(cls));
    pt_pool_spin_lock(&depot->lock);
    if (depot->nfull < cap) {
        full->next = depot->full;
        depot->full = full;
        depot->nfull++;
        *spill = NULL;
    } else {
        *spill = full;
    }
    pt_pool_mag_t *empty = depot->empty;
    if (empty != NULL) {
        depot->empty = empty->next;
        depot->nempty--;
    }
    pt_pool_spin_unlock(&depot->lock);
    return empty != NULL ? empty : pt_pool_mag_new();
}

static void *
pt_pool_set_alloc(pt_pool_set_t *set, unsigned cls)
{
    pt_pool_mag_t *loaded = set->loaded[cls];
    if (loaded == NULL || loaded->count == 0) {
        pt_pool_mag_t *prev = set->prev[cls];
        if (prev != NULL && prev->count > 0) {
            set->prev[cls] = loaded;
            set->loaded[cls] = loaded = prev;
        } else {
            pt_pool_mag_t *full = pt_pool_depot_swap_full(cls, loaded);
            if (full == NULL) {
                return NULL;
            }
            set->loaded[cls] = loaded = full;
        }
    }
    void *block = loaded->rounds[--loaded->count];
    VELO_ARENA_UNPOISON(block, pt_pool_class_bytes(cls));
    return block;
}

/* Cache @p block; false when no magazine could take it (the caller frees
 * it). *@p spill and *@p decay as in pt_pool_depot_swap_empty. */
static bool
pt_pool_set_free(pt_pool_set_t *set, unsigned cls, void *block,
                 pt_pool_mag_t **spill, bool *decay)
{
    *spill = NULL;
    *decay = false;
    pt_pool_mag_t *loaded = set->loaded[cls];
    if (loaded == NULL || loaded->count == PT_POOL_MAG_CAP(cls)) {
        pt_pool_mag_t *prev = set->prev[cls];
        if (prev != NULL && prev->count == 0) {
            set->prev[cls] = loaded;
            set->loaded[cls] = loaded = prev;
        } else {
            /* prev is full or missing: a full prev goes to the depot, the
             * full loaded becomes prev, and an empty magazine is loaded. */
            pt_pool_mag_t *empty =
                prev != NULL ? pt_pool_depot_swap_empty(cls, prev, spill, decay)
                             : pt_pool_mag_new();
            set->prev[cls] = loaded;
            set->loaded[cls] = loaded = empty;
            if (loaded == NULL) {
                return false;
            }
        }
    }
    loaded->rounds[loaded->count++] = block;
    VELO_ARENA_POISON(block, pt_pool_class_bytes(cls));
    return true;
}

void *
velo_ptrie_pool_alloc(size_t size)
{
    if (size > VELO_PTRIE_POOL_MAX_BLOCK) {
        void *big = malloc(size);
        if (big != NULL) {
            PT_ST_BIG(size, +1);
        }
        return big;
    }
    unsigned cls = pt_pool_class(size);
    void *block;
    pt_pool_set_t *set = pt_pool_own_set();
    if (set != NULL) {
        block = pt_pool_set_alloc(set, cls);
    } else {
        pt_pool_spin_lock(&g_shared_lock);
        block = pt_pool_set_alloc(&g_shared, cls);
        pt_pool_spin_unlock(&g_shared_lock);
    }
    if (block == NULL) {
        block = pt_pool_back_alloc(cls);
        if (block == NULL) {
            return NULL;
        }
        PT_ST_HELD(cls, +1);
    }
    PT_ST_OUT(size, cls, +1);
    PT_ST_TICK();
    return block;
}

void
velo_ptrie_pool_free(void *block, size_t size)
{
    if (block == NULL) {
        return;
    }
    if (size > VELO_PTRIE_POOL_MAX_BLOCK) {
        PT_ST_BIG(size, -1);
        free(block);
        return;
    }
    unsigned cls = pt_pool_class(size);
    PT_ST_OUT(size, cls, -1);
    pt_pool_mag_t *spill;
    bool cached;
    bool decay;
    pt_pool_set_t *set = pt_pool_own_set();
    if (set != NULL) {
        cached = pt_pool_set_free(set, cls, block, &spill, &decay);
    } else {
        pt_pool_spin_lock(&g_shared_lock);
        cached = pt_pool_set_free(&g_shared, cls, block, &spill, &decay);
        pt_pool_spin_unlock(&g_shared_lock);
    }
    if (spill != NULL) {
        pt_pool_mag_free(spill, cls);
    }
    if (decay) {
        pt_pool_decay();
    }
    if (!cached) {
        PT_ST_HELD(cls, -1);
        pt_pool_back_free(block, cls);
    }
}

static size_t
pt_pool_set_blocks(const pt_pool_set_t *set)
{
    size_t n = 0;
    for (unsigned cls = 0; cls < PT_POOL_CLASSES; cls++) {
        n += set->loaded[cls] ? set->loaded[cls]->count : 0;
        n += set->prev[cls] ? set->prev[cls]->count : 0;
    }
    return n;
}

size_t
velo_ptrie_pool_depot_blocks(size_t size)
{
    if (size == 0 || size > VELO_PTRIE_POOL_MAX_BLOCK) {
        return 0;
    }
    unsigned cls = pt_pool_class(size);
    pt_pool_depot_t *depot = &g_depot[cls];
    pt_pool_spin_lock(&depot->lock);
    size_t n = depot->nfull * PT_POOL_MAG_CAP(cls);
    pt_pool_spin_unlock(&depot->lock);
    return n;
}

size_t
velo_ptrie_pool_cached_blocks(void)
{
    size_t n = 0;
    pt_pool_set_t *set = pt_pool_own_set();
    if (set != NULL) {
        n = pt_pool_set_blocks(set);
    } else {
        pt_pool_spin_lock(&g_shared_lock);
        n = pt_pool_set_blocks(&g_shared);
        pt_pool_spin_unlock(&g_shared_lock);
    }
    for (unsigned cls = 0; cls < PT_POOL_CLASSES; cls++) {
        pt_pool_depot_t *depot = &g_depot[cls];
        pt_pool_spin_lock(&depot->lock);
        n += depot->nfull * PT_POOL_MAG_CAP(cls);
        pt_pool_spin_unlock(&depot->lock);
    }
    return n;
}
