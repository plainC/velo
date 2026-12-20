/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/qsbr.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/core/internal.h" /* uses: VELO_LOCK, VELO_UNLOCK */

/* -------------------------------------------------------------------------- */
/*                          PARTICIPANT REGISTRY */
/* -------------------------------------------------------------------------- */
/*
 * Epoch model (monotonic uint64 counter):
 *   - velo_qsbr_quiescent publishes the global epoch into the participant slot,
 *     declaring "I hold nothing older than this epoch."
 *   - velo_qsbr_reclaim advances the global epoch, then computes the minimum
 *     published epoch over online participants. An object retired at epoch E is
 *     safe to free once that minimum exceeds E: every participant has reached a
 *     quiescent state at an epoch later than the retirement, so none can still
 *     hold a pointer to it.
 *
 * Ordering, two halves:
 *   - Accesses BEFORE a report: a reader's accesses to a protected object are
 *     sequenced before its release store in velo_qsbr_quiescent; the
 *     reclaimer's acquire load of the same slot therefore happens-after them.
 *   - Accesses AFTER a report: a report at epoch q > E (E = a record's retire
 *     stamp) must mean the reader's later loads see the unlink. That is a
 *     store-buffering shape (the writer stores the link then loads the epoch;
 *     the reader loads the epoch, stores its slot, then loads the link), and
 *     release/acquire cannot order it: a relaxed stamp may read an epoch
 *     older than one the reader already reported, while the reader still
 *     reads the old link. So a seq_cst fence sits between the unlink and the
 *     stamp (the retire fence) and after every report (the report fence).
 *     If the reader's epoch load reads a later value (in the epoch's
 *     modification order) than the stamp's, the writer's fence precedes the
 *     reader's in the single fence order (the strengthened SC-fence rule,
 *     C++20 [atomics.order]/4.4, which C11 compilers implement; C11's own
 *     text states it only for a modifying operation), so every load after
 *     the reader's fence sees the unlink. The same pair covers a reclaim that
 *     reads a slot as offline or as beyond the participant high-water mark:
 *     the retire fence happens before every reclaim of its record (one
 *     owner, or a lock), so it precedes that reclaim's flag and mark loads.
 *     An orphaned record's lock is the orphan list's: it is pushed and
 *     scanned for under it.
 * The global epoch itself is a progress counter and uses relaxed ordering.
 */

/* The fences above. TSan does not model a standalone fence (GCC warns); the
 * happens-before it checks comes from the release/acquire slot pair. */
#if defined(__SANITIZE_THREAD__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtsan"
#endif
static inline void
qsbr_seq_cst_fence(void)
{
    atomic_thread_fence(memory_order_seq_cst);
}
#if defined(__SANITIZE_THREAD__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

/* Padded to a cache line so neighbouring participants do not false-share. */
typedef union {
    struct {
        _Atomic uint64_t local_epoch;
        _Atomic bool online;
    };
    char pad[VELO_CACHE_LINE_SIZE];
} qsbr_participant_t;

/* The padding only protects against false sharing if a slot fills a line. */
_Static_assert(sizeof(qsbr_participant_t) == VELO_CACHE_LINE_SIZE,
               "qsbr_participant_t must be exactly one cache line");

static _Alignas(VELO_CACHE_LINE_SIZE)
    qsbr_participant_t g_participants[VELO_CONFIG_MAX_SCHEDULERS];
static _Atomic uint64_t g_global_epoch = 1;
/* MONOTONE high-water mark: one past the largest id ever brought online.
 * Never lowered (an offline slot below it is skipped by its own flag), so
 * a bounded scan is always a superset of the online set. This is what
 * keeps qsbr_safe_epoch off the S3 raise's one per-slice O(MAX) cost: at
 * MAX 4096 the full sweep measured 8.5 us/call (115x the 64-slot sweep)
 * with only two participants online — paid once per scheduler slice by
 * the ptrie GC task. */
static _Atomic unsigned g_participant_hwm = 0;

void
velo_qsbr_online(unsigned id)
{
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }
    uint64_t g = atomic_load_explicit(&g_global_epoch, memory_order_relaxed);
    atomic_store_explicit(&g_participants[id].local_epoch, g,
                          memory_order_release);
    atomic_store_explicit(&g_participants[id].online, true,
                          memory_order_release);
    unsigned hwm =
        atomic_load_explicit(&g_participant_hwm, memory_order_relaxed);
    while (hwm < id + 1 && !atomic_compare_exchange_weak_explicit(
                               &g_participant_hwm, &hwm, id + 1,
                               memory_order_release, memory_order_relaxed)) {
        /* hwm reloaded by the CAS; retry until it covers id. */
    }
    /* The report fence: a reclaim that still reads this slot as offline, or
     * below the high-water mark, had its retire fence precede this one, so
     * this thread's later loads see every unlink it frees. */
    qsbr_seq_cst_fence();
}

void
velo_qsbr_offline(unsigned id)
{
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }
    atomic_store_explicit(&g_participants[id].online, false,
                          memory_order_release);
}

void
velo_qsbr_quiescent(unsigned id)
{
    if (id >= VELO_CONFIG_MAX_SCHEDULERS) {
        return;
    }
    uint64_t g = atomic_load_explicit(&g_global_epoch, memory_order_relaxed);
    /* Already reported at g: that report's fence already orders every later
     * load after each unlink stamped below g, and a reclaim that frees on it
     * needs no newer release (a load past that fence cannot reach the freed
     * node). Skipping keeps an idle epoch's report store- and fence-free. */
    if (atomic_load_explicit(&g_participants[id].local_epoch,
                             memory_order_relaxed) == g) {
        return;
    }
    atomic_store_explicit(&g_participants[id].local_epoch, g,
                          memory_order_release);
    /* The report fence: every protected load after it sees each unlink whose
     * retire stamp is below g (the ordering note above). */
    qsbr_seq_cst_fence();
}

/* Oldest epoch any online participant might still be observing. With no online
 * participants nothing can hold a pointer, so the current global epoch is safe.
 */
static uint64_t
qsbr_safe_epoch(void)
{
    uint64_t safe = atomic_load_explicit(&g_global_epoch, memory_order_relaxed);
    unsigned bound =
        atomic_load_explicit(&g_participant_hwm, memory_order_acquire);
    for (unsigned i = 0; i < bound; i++) {
        if (!atomic_load_explicit(&g_participants[i].online,
                                  memory_order_acquire)) {
            continue;
        }
        uint64_t le = atomic_load_explicit(&g_participants[i].local_epoch,
                                           memory_order_acquire);
        if (le < safe) {
            safe = le;
        }
    }
    return safe;
}

/* Like qsbr_safe_epoch, leaving out participant @p self. */
static uint64_t
qsbr_safe_epoch_except(unsigned self)
{
    uint64_t safe = atomic_load_explicit(&g_global_epoch, memory_order_relaxed);
    unsigned bound =
        atomic_load_explicit(&g_participant_hwm, memory_order_acquire);
    for (unsigned i = 0; i < bound; i++) {
        if (i == self || !atomic_load_explicit(&g_participants[i].online,
                                               memory_order_acquire)) {
            continue;
        }
        uint64_t le = atomic_load_explicit(&g_participants[i].local_epoch,
                                           memory_order_acquire);
        if (le < safe) {
            safe = le;
        }
    }
    return safe;
}

/* -------------------------------------------------------------------------- */
/*                            RECLAMATION DOMAIN */
/* -------------------------------------------------------------------------- */
/*
 * The limbo list is a single-owner dynamic array of retire records kept in
 * ascending epoch order (the global epoch is monotonic and retire appends in
 * time order). The live records are [head, len): a reclaim frees a prefix by
 * advancing head, and the array is compacted only once the freed prefix is
 * over half of it, so a record is moved at most a constant number of times.
 *
 * A free function may retire into the domain it is being reclaimed from (a
 * task header's free drops references that retire other headers). The loop
 * therefore re-reads head, len and records around every call, and a record is
 * consumed (head advanced) BEFORE its free function runs. A reclaim entered
 * from inside a free function returns 0 (the reclaiming flag).
 */

typedef struct {
    void *ptr;
    velo_qsbr_free_fn free_fn;
    uint64_t epoch;
} qsbr_record_t;

struct velo_qsbr_domain {
    qsbr_record_t *records;
    size_t head; /* first live record; [0, head) is freed */
    size_t len;  /* one past the last live record */
    size_t cap;
    bool reclaiming;
    struct velo_qsbr_domain *orphan_next; /* on the orphan list */
};

/* ORPHANS: domains whose owner was destroyed while records in them were
 * still within a grace period (velo_qsbr_domain_destroy_deferred). Under
 * g_orphans_lock; each is freed once its last record is. */
static atomic_flag g_orphans_lock = ATOMIC_FLAG_INIT;
static velo_qsbr_domain_t *g_orphans;
static _Atomic size_t g_orphan_records;

velo_qsbr_domain_t *
velo_qsbr_domain_create(void)
{
    velo_qsbr_domain_t *domain = calloc(1, sizeof(*domain));
    return domain;
}

void
velo_qsbr_domain_destroy(velo_qsbr_domain_t *domain)
{
    if (!domain) {
        return;
    }
    domain->reclaiming = true;
    while (domain->head < domain->len) {
        qsbr_record_t rec = domain->records[domain->head++];
        rec.free_fn(rec.ptr);
    }
    free(domain->records);
    free(domain);
}

static void qsbr_reclaim_settle(velo_qsbr_domain_t *domain);

/* Free @p domain's records retired before @p safe (its records are in epoch
 * order); returns how many. */
static size_t
qsbr_free_before(velo_qsbr_domain_t *domain, uint64_t safe)
{
    domain->reclaiming = true;
    size_t freed = 0;
    while (domain->head < domain->len &&
           domain->records[domain->head].epoch < safe) {
        qsbr_record_t rec = domain->records[domain->head++];
        rec.free_fn(rec.ptr);
        freed++;
    }
    qsbr_reclaim_settle(domain);
    return freed;
}

static void
qsbr_orphans_lock(void)
{
    VELO_LOCK(&g_orphans_lock);
}

static void
qsbr_orphans_unlock(void)
{
    VELO_UNLOCK(&g_orphans_lock);
}

/* Under the lock: free every orphan record retired before @p safe, and
 * every orphan domain left empty. The count follows each domain's live
 * records, a record a free function retires into it included. */
static void
qsbr_orphans_free_before(uint64_t safe)
{
    velo_qsbr_domain_t **link = &g_orphans;
    while (*link != NULL) {
        velo_qsbr_domain_t *d = *link;
        size_t before = d->len - d->head;
        (void)qsbr_free_before(d, safe);
        size_t after = d->len - d->head;
        atomic_fetch_add_explicit(&g_orphan_records, after - before,
                                  memory_order_relaxed);
        if (after == 0) {
            *link = d->orphan_next;
            free(d->records);
            free(d);
        } else {
            link = &d->orphan_next;
        }
    }
}

/* Under the lock: a new epoch, and the oldest any online participant but
 * @p self may still observe. Scanned under the orphan lock, so every retire
 * into an orphaned domain happens before the scan's loads (the lock is the
 * ordering note's "lock" for orphaned records). */
static uint64_t
qsbr_orphans_safe_epoch(unsigned self)
{
    atomic_fetch_add_explicit(&g_global_epoch, 1, memory_order_relaxed);
    return qsbr_safe_epoch_except(self);
}

void
velo_qsbr_domain_destroy_deferred(velo_qsbr_domain_t *domain, unsigned self)
{
    if (!domain) {
        return;
    }
    /* A new epoch, so that with no other participant online every record,
     * this one's last retire included, is past its grace period. The owner
     * is done with the domain, so its retires happen before this scan. */
    atomic_fetch_add_explicit(&g_global_epoch, 1, memory_order_relaxed);
    (void)qsbr_free_before(domain, qsbr_safe_epoch_except(self));
    qsbr_orphans_lock();
    if (domain->head == domain->len) {
        free(domain->records);
        free(domain);
    } else {
        atomic_fetch_add_explicit(&g_orphan_records, domain->len - domain->head,
                                  memory_order_relaxed);
        domain->orphan_next = g_orphans;
        g_orphans = domain;
    }
    qsbr_orphans_free_before(qsbr_orphans_safe_epoch(self));
    qsbr_orphans_unlock();
}

size_t
velo_qsbr_orphans_reclaim(unsigned self)
{
    size_t was = atomic_load_explicit(&g_orphan_records, memory_order_relaxed);
    if (was == 0) {
        return 0;
    }
    qsbr_orphans_lock();
    was = atomic_load_explicit(&g_orphan_records, memory_order_relaxed);
    qsbr_orphans_free_before(qsbr_orphans_safe_epoch(self));
    size_t now = atomic_load_explicit(&g_orphan_records, memory_order_relaxed);
    qsbr_orphans_unlock();
    return was > now ? was - now : 0;
}

size_t
velo_qsbr_orphans_pending(void)
{
    return atomic_load_explicit(&g_orphan_records, memory_order_relaxed);
}

static void
qsbr_compact(velo_qsbr_domain_t *domain)
{
    size_t live = domain->len - domain->head;
    if (live > 0 && domain->head > 0) {
        memmove(domain->records, &domain->records[domain->head],
                live * sizeof(*domain->records));
    }
    domain->head = 0;
    domain->len = live;
}

bool
velo_qsbr_reserve(velo_qsbr_domain_t *domain, size_t extra)
{
    if (!domain) {
        return false;
    }
    if (domain->len + extra <= domain->cap) {
        return true;
    }
    if (domain->head > domain->len - domain->head) {
        qsbr_compact(domain);
        if (domain->len + extra <= domain->cap) {
            return true;
        }
    }

    size_t cap = domain->cap ? domain->cap * 2 : 16;
    while (cap < domain->len + extra) {
        cap *= 2;
    }
    qsbr_record_t *records = realloc(domain->records, cap * sizeof(*records));
    if (!records) {
        return false;
    }
    domain->records = records;
    domain->cap = cap;
    return true;
}

int
velo_qsbr_retire(velo_qsbr_domain_t *domain, void *ptr,
                 velo_qsbr_free_fn free_fn)
{
    if (!domain || !free_fn) {
        return -1;
    }
    if (!ptr) {
        return 0;
    }

    if (!velo_qsbr_reserve(domain, 1)) {
        return -1;
    }

    /* The retire fence: the caller unlinked @p ptr before this call, and the
     * stamp must not read an epoch older than one a reader reported before
     * it could still load the old link (the ordering note above). Relaxed
     * alone allows exactly that on a weakly ordered machine. */
    qsbr_seq_cst_fence();
    uint64_t g = atomic_load_explicit(&g_global_epoch, memory_order_relaxed);
    domain->records[domain->len].ptr = ptr;
    domain->records[domain->len].free_fn = free_fn;
    domain->records[domain->len].epoch = g;
    domain->len++;
    return 0;
}

/* One batch: open a new epoch, report @p id quiescent at it when @p quiesce,
 * then free at most @p max records retired before the oldest epoch an online
 * participant may still observe. The report comes AFTER the bump, so the
 * caller's own slot never holds back records retired before this batch. */
static size_t
qsbr_reclaim_batch(velo_qsbr_domain_t *domain, bool quiesce, unsigned id,
                   size_t max)
{
    atomic_fetch_add_explicit(&g_global_epoch, 1, memory_order_relaxed);
    if (quiesce) {
        velo_qsbr_quiescent(id);
    }
    uint64_t safe = qsbr_safe_epoch();

    size_t freed = 0;
    while (freed < max && domain->head < domain->len &&
           domain->records[domain->head].epoch < safe) {
        qsbr_record_t rec = domain->records[domain->head++];
        rec.free_fn(rec.ptr);
        freed++;
    }
    return freed;
}

static void
qsbr_reclaim_settle(velo_qsbr_domain_t *domain)
{
    if (domain->head == domain->len) {
        domain->head = 0;
        domain->len = 0;
    } else if (domain->head > domain->len / 2) {
        qsbr_compact(domain);
    }
    domain->reclaiming = false;
}

size_t
velo_qsbr_reclaim(velo_qsbr_domain_t *domain)
{
    /* Empty limbo: nothing can free, so skip the epoch bump AND the
     * participant sweep -- an idle reclaimer's steady state, which must cost
     * nothing. Single-owner domain, so the read cannot race a retire. */
    if (!domain || domain->head == domain->len || domain->reclaiming) {
        return 0;
    }
    domain->reclaiming = true;
    size_t freed =
        qsbr_reclaim_batch(domain, false, 0, VELO_QSBR_RECLAIM_BATCH);
    qsbr_reclaim_settle(domain);
    return freed;
}

size_t
velo_qsbr_reclaim_quiescent(velo_qsbr_domain_t *domain, unsigned id, size_t max)
{
    if (!domain || domain->head == domain->len || domain->reclaiming ||
        max == 0) {
        return 0;
    }
    domain->reclaiming = true;
    size_t freed = 0;
    for (;;) {
        /* Each batch reports quiescence. Legal by the contract: the caller
         * holds no protected pointer, and freeing a record whose grace period
         * has elapsed acquires none. */
        size_t want = max - freed;
        if (want > VELO_QSBR_RECLAIM_BATCH) {
            want = VELO_QSBR_RECLAIM_BATCH;
        }
        size_t got = qsbr_reclaim_batch(domain, true, id, want);
        freed += got;
        if (got < want || freed == max) {
            break;
        }
    }
    qsbr_reclaim_settle(domain);
    return freed;
}

size_t
velo_qsbr_pending(const velo_qsbr_domain_t *domain)
{
    return domain ? domain->len - domain->head : 0;
}

void
velo_qsbr_trim(velo_qsbr_domain_t *domain)
{
    if (!domain || domain->reclaiming || domain->head != domain->len) {
        return;
    }
    free(domain->records);
    domain->records = NULL;
    domain->head = 0;
    domain->len = 0;
    domain->cap = 0;
}

size_t
velo_qsbr_capacity(const velo_qsbr_domain_t *domain)
{
    return domain ? domain->cap : 0;
}

bool
velo_qsbr_over_high_water(const velo_qsbr_domain_t *domain)
{
    return velo_qsbr_pending(domain) >= VELO_QSBR_PENDING_HIGH;
}
