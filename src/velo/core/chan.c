/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file chan.c
 * @brief The core value channel (see chan.h): a spinlocked ring any
 *        scheduler thread may send to.
 *
 * THE LOCK DISCIPLINE, in one place. Every mutation of the ring, the waiter
 * slots, the endpoint count and the slot destructor happens under `lock`;
 * the critical sections hold no park and issue no wake. A wake (the
 * velo_promise_fulfill of a waiter future) is issued AFTER the unlock on a
 * reference this thread took UNDER the lock — the future's own refcount is
 * what closes the "load the pointer, then take a reference" window
 * docs/channel-lifetime.md 4c named: the home thread may replace and release
 * the channel's waiter the instant the lock drops, and the waker still holds
 * the cell. The future's remote-producer protocol (future.c) then routes the
 * wake to the awaiters' home. `count` and `open_endpoints` are atomics so the
 * lock-free readers (len / is_full / is_closed) are data-race-free and see
 * every completed operation.
 *
 * Allocation under the lock is kept off the common path: a waiter future
 * is created BEFORE the lock is taken and released unused when the slot
 * still had one; the ring's own growth (malloc) and the send-waiter table's
 * growth (realloc) do run under it — the first is the unbounded channel's
 * ordinary amortised cost, the second happens once per home per channel.
 */

#include "velo/chan.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/core/thread.h"   /* velo_thread_yield: the list lock */
#include "velo/future.h"        /* the wake futures */
#include "velo/macros.h"        /* VELO_THREAD_LOCAL: the copy hold */
#include "velo/stop_signal.h"   /* velo_stop_signal_unlisten_all */
#include "velo/task_pipeline.h" /* tl_velo_this_thread_scheduler_id */

static void
chan_lock(struct velo_chan *chan)
{
    while (
        atomic_flag_test_and_set_explicit(&chan->lock, memory_order_acquire)) {
        /* spin: every critical section below is a few stores */
    }
}

static void
chan_unlock(struct velo_chan *chan)
{
    atomic_flag_clear_explicit(&chan->lock, memory_order_release);
}

static size_t
chan_count(const struct velo_chan *chan)
{
    return atomic_load_explicit(&chan->count, memory_order_acquire);
}

static void
chan_set_count(struct velo_chan *chan, size_t n)
{
    atomic_store_explicit(&chan->count, n, memory_order_release);
}

/* `is_full` as seen by a holder of the lock (the atomics read relaxed: the
 * lock orders them): queued PLUS reserved slots against the limit. */
static bool
chan_full_locked(const struct velo_chan *chan)
{
    return chan->limit != 0 &&
           atomic_load_explicit(&chan->count, memory_order_relaxed) +
                   atomic_load_explicit(&chan->reserved,
                                        memory_order_relaxed) >=
               chan->limit;
}

static bool
chan_closed_locked(const struct velo_chan *chan)
{
    return atomic_load_explicit(&chan->open_endpoints, memory_order_relaxed) ==
           0;
}

/* A future the caller is about to wake: pending, UNCLAIMED, with a reference
 * of our own taken under the lock — and the claim (@p claimed) set, so no
 * second waker resolves the same cell (future_resolve is single-producer:
 * two concurrent fulfils are a write/write race on the payload fields).
 * NULL when there is nothing to wake: no waiter, one already resolved (its
 * awaiters are already re-queued), or one whose wake is in flight. */
static velo_future_t *
chan_take_wake_ref(velo_future_t *f, bool *claimed)
{
    if (f == NULL || *claimed || velo_future_is_ready(f)) {
        return NULL;
    }
    *claimed = true;
    velo_future_acquire(f);
    return f;
}

/* Issue the wake on a reference chan_take_wake_ref took; NULL-safe. Called
 * OUTSIDE the lock. */
static void
chan_wake(velo_future_t *f)
{
    if (f != NULL) {
        velo_promise_fulfill(f, NULL, 0);
        velo_future_release(f);
    }
}

/* Wake every home's parked senders (a slot freed on a full channel, or a
 * close). Called OUTSIDE the lock: each entry is re-looked-up under the
 * lock, since the table may grow meanwhile (entries are appended, never
 * removed before the free, so an index stays valid). */
static void
chan_wake_senders(struct velo_chan *chan)
{
    for (size_t i = 0;; i++) {
        chan_lock(chan);
        if (i >= chan->nsend_waiters) {
            chan_unlock(chan);
            return;
        }
        velo_future_t *f = chan_take_wake_ref(
            chan->send_waiters[i].f, &chan->send_waiters[i].wake_claimed);
        chan_unlock(chan);
        chan_wake(f);
    }
}

/* The wake a push owes: the receivers' waiter, claimed under the lock. */
static velo_future_t *
chan_take_recv_wake(struct velo_chan *chan)
{
    return chan_take_wake_ref(chan->recv_waiter, &chan->recv_wake_claimed);
}

/* Enqueue a raw 64-bit slot onto @p chan (growing + relinearising the ring as
 * needed). Under the lock. */
static bool
chan_push_locked(struct velo_chan *chan, int64_t bits)
{
    size_t count = atomic_load_explicit(&chan->count, memory_order_relaxed);
    if (count == chan->cap) {
        size_t newcap = chan->cap == 0 ? 4 : chan->cap * 2;
        int64_t *grown =
            malloc(newcap * sizeof(int64_t)); /* linearise the ring */
        if (grown == NULL) {
            return false;
        }
        for (size_t i = 0; i < count; i++) {
            grown[i] = chan->buf[(chan->head + i) % chan->cap];
        }
        free(chan->buf);
        chan->buf = grown;
        chan->head = 0;
        chan->cap = newcap;
    }
    chan->buf[(chan->head + count) % chan->cap] = bits;
    chan_set_count(chan, count + 1);
    return true;
}

/* Pop the oldest raw 64-bit slot from @p chan into @p out; false when empty.
 * Under the lock. */
static bool
chan_pop_locked(struct velo_chan *chan, int64_t *out)
{
    size_t count = atomic_load_explicit(&chan->count, memory_order_relaxed);
    if (count == 0) {
        return false;
    }
    *out = chan->buf[chan->head];
    chan->head = (chan->head + 1) % chan->cap;
    chan_set_count(chan, count - 1);
    return true;
}

struct velo_chan *
velo_chan_new(velo_chan_pool_t *pool)
{
    struct velo_chan *chan = calloc(1, sizeof(*chan));
    if (chan == NULL) {
        return NULL;
    }
    /* calloc's zero is not a portable ATOMIC_FLAG_INIT; clear explicitly
     * (scheduler.c does the same for queue_lock). */
    atomic_flag_clear(&chan->lock);
    atomic_store_explicit(&chan->count, 0, memory_order_relaxed);
    atomic_store_explicit(&chan->reserved, 0, memory_order_relaxed);
    /* One open endpoint: the minting scope. calloc's zero would read as
     * already-closed. */
    atomic_store_explicit(&chan->open_endpoints, 1, memory_order_relaxed);
    atomic_store_explicit(&chan->rx_owner, false, memory_order_relaxed);
    atomic_store_explicit(&chan->rx, NULL, memory_order_relaxed);
    atomic_store_explicit(&chan->stop_listener, false, memory_order_relaxed);
    atomic_init(&chan->refs, 1); /* the pool's */
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions explicitly
         * (clang-tidy flags a multilevel void*<->T** conversion). */
        struct velo_chan **grown = (struct velo_chan **)realloc(
            (void *)pool->items, newcap * sizeof(struct velo_chan *));
        if (grown == NULL) {
            free(chan);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    pool->items[pool->count++] = chan;
    return chan;
}

void
velo_chan_set_slot_dtor(struct velo_chan *chan, void (*dtor)(int64_t bits))
{
    chan_lock(chan);
    chan->slot_dtor = dtor;
    chan_unlock(chan);
}

/* ---- THE RECEIVER HOLDS ----------------------
 * The counted holds live in a cell refcounted apart from the channel: one
 * reference is the channel's (dropped at its free), one per hold not yet
 * released. A holder may end after the channel's owner freed it (tasks
 * abandoned to a run's teardown end in any order), so a release touches the
 * cell alone. */
struct velo_chan_rx {
    atomic_size_t refs;
    atomic_size_t live;
};

static void
rx_unref(velo_chan_rx_t *rx)
{
    if (atomic_fetch_sub_explicit(&rx->refs, 1, memory_order_acq_rel) == 1) {
        free(rx);
    }
}

/* @p chan's cell, minted at the first hold; NULL on OOM. */
static velo_chan_rx_t *
rx_cell(struct velo_chan *chan)
{
    velo_chan_rx_t *rx = atomic_load_explicit(&chan->rx, memory_order_acquire);
    if (rx != NULL) {
        return rx;
    }
    velo_chan_rx_t *fresh = malloc(sizeof(*fresh));
    if (fresh == NULL) {
        return NULL;
    }
    atomic_init(&fresh->refs, 1); /* the channel's */
    atomic_init(&fresh->live, 0);
    velo_chan_rx_t *expected = NULL;
    if (atomic_compare_exchange_strong_explicit(&chan->rx, &expected, fresh,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return fresh;
    }
    free(fresh);
    return expected;
}

void
velo_chan_rx_hold_owner(struct velo_chan *chan)
{
    if (chan != NULL) {
        atomic_store_explicit(&chan->rx_owner, true, memory_order_seq_cst);
    }
}

velo_chan_rx_t *
velo_chan_rx_hold(struct velo_chan *chan)
{
    if (chan == NULL) {
        return NULL;
    }
    velo_chan_rx_t *rx = rx_cell(chan);
    if (rx == NULL) {
        velo_chan_rx_hold_owner(chan); /* over-count, never under */
        return NULL;
    }
    atomic_fetch_add_explicit(&rx->refs, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&rx->live, 1, memory_order_seq_cst);
    return rx;
}

void
velo_chan_rx_release(velo_chan_rx_t *rx)
{
    if (rx == NULL) {
        return;
    }
    size_t was = atomic_fetch_sub_explicit(&rx->live, 1, memory_order_seq_cst);
    assert(was > 0 && "a receiver hold released twice");
    (void)was;
    rx_unref(rx);
}

bool
velo_chan_rx_held(const struct velo_chan *chan)
{
    if (atomic_load_explicit(&chan->rx_owner, memory_order_seq_cst)) {
        return true;
    }
    velo_chan_rx_t *rx = atomic_load_explicit(&chan->rx, memory_order_acquire);
    return rx != NULL &&
           atomic_load_explicit(&rx->live, memory_order_seq_cst) > 0;
}

/* ---- THE QUIESCENCE LIST ---------------------
 * Every drop-on-close channel, linked at its first arming and unlinked at
 * its free (or by its run's velo_chan_quiesce_forget). One process-wide
 * lock (a yielding spin): link/unlink happen once per channel, the walk
 * once per quiescence. LOCK ORDER: the list lock, then a channel's ring lock —
 * nothing takes the list lock while holding a ring lock. */
static atomic_flag g_quiesce_lock = ATOMIC_FLAG_INIT;
static struct velo_chan *g_quiesce_head;

static void
quiesce_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_quiesce_lock,
                                             memory_order_acquire)) {
        /* Link/unlink are a few stores, but the walk (once per quiescence)
         * may realloc and issue cross-thread wakes while holding it: yield
         * rather than burn the core it may be waiting on. */
        velo_thread_yield();
    }
}

static void
quiesce_unlock(void)
{
    atomic_flag_clear_explicit(&g_quiesce_lock, memory_order_release);
}

/* Under the list lock. */
static void
quiesce_unlink_locked(struct velo_chan *chan)
{
    if (!chan->quiesce_listed) {
        return;
    }
    if (chan->quiesce_prev != NULL) {
        chan->quiesce_prev->quiesce_next = chan->quiesce_next;
    } else {
        g_quiesce_head = chan->quiesce_next;
    }
    if (chan->quiesce_next != NULL) {
        chan->quiesce_next->quiesce_prev = chan->quiesce_prev;
    }
    chan->quiesce_prev = NULL;
    chan->quiesce_next = NULL;
    chan->quiesce_listed = false;
}

void
velo_chan_set_drop_on_close(struct velo_chan *chan)
{
    chan_lock(chan);
    bool first = !chan->drop_on_close;
    chan->drop_on_close = true;
    chan_unlock(chan);
    if (!first) {
        return;
    }
    /* Exactly one arming thread links (the flag flipped under the ring
     * lock). The owner cannot free the channel meanwhile: the arming asker
     * is a borrower, and the pool outlives every borrower. */
    quiesce_lock();
    chan->quiesce_tag = tl_velo_this_thread_scheduler_id;
    chan->quiesce_prev = NULL;
    chan->quiesce_next = g_quiesce_head;
    if (g_quiesce_head != NULL) {
        g_quiesce_head->quiesce_prev = chan;
    }
    g_quiesce_head = chan;
    chan->quiesce_listed = true;
    quiesce_unlock();
}

/* A push onto a CLOSED drop-on-close channel: the slot would
 * sit behind the closed state until the owner's pool free, so it is dropped
 * now instead — exactly what the close did to the slots queued before it.
 * Under the lock; true = dropped, with the destructor to run (possibly NULL:
 * a scalar slot owns nothing) in @p out_dtor, AFTER the unlock. */
static bool
chan_drops_push_locked(const struct velo_chan *chan,
                       void (**out_dtor)(int64_t bits))
{
    if (!chan->drop_on_close || !chan_closed_locked(chan)) {
        return false;
    }
    *out_dtor = chan->slot_dtor;
    return true;
}

bool
velo_chan_send_raw(struct velo_chan *chan, int64_t bits)
{
    chan_lock(chan);
    void (*drop)(int64_t bits) = NULL;
    if (chan_drops_push_locked(chan, &drop)) {
        chan_unlock(chan);
        if (drop != NULL) {
            drop(bits);
        }
        return true;
    }
    if (!chan_push_locked(chan, bits)) {
        chan_unlock(chan);
        return false;
    }
    /* Wake a parked receiver, if any. Nothing to do when no receiver ever
     * parked, or the waiter is already resolved or claimed (the receiver
     * is being woken — its re-run will take this value too). */
    velo_future_t *wake = chan_take_recv_wake(chan);
    chan_unlock(chan);
    chan_wake(wake);
    return true;
}

bool
velo_chan_send_reserve(struct velo_chan *chan)
{
    chan_lock(chan);
    if (chan_full_locked(chan) && !chan_closed_locked(chan)) {
        chan_unlock(chan);
        return false;
    }
    atomic_store_explicit(
        &chan->reserved,
        atomic_load_explicit(&chan->reserved, memory_order_relaxed) + 1,
        memory_order_release);
    chan_unlock(chan);
    return true;
}

/* Drop one reservation; under the lock. A zero here is an unbalanced
 * unreserve — the imbalance this mechanism must never have — so Debug
 * asserts; Release clamps rather than wrapping the count. */
static void
chan_unreserve_locked(struct velo_chan *chan)
{
    size_t r = atomic_load_explicit(&chan->reserved, memory_order_relaxed);
    assert(r > 0 && "velo_chan: unreserve without a reservation");
    atomic_store_explicit(&chan->reserved, r > 0 ? r - 1 : 0,
                          memory_order_release);
}

void
velo_chan_send_unreserve(struct velo_chan *chan)
{
    if (chan == NULL) {
        return; /* a faulted channel expression's NULL: nothing reserved */
    }
    chan_lock(chan);
    bool was_full = chan_full_locked(chan);
    chan_unreserve_locked(chan);
    chan_unlock(chan);
    if (was_full) {
        chan_wake_senders(chan); /* the slot is free for a parked sender */
    }
}

bool
velo_chan_send_reserved_raw(struct velo_chan *chan, int64_t bits)
{
    chan_lock(chan);
    bool was_full = chan_full_locked(chan);
    chan_unreserve_locked(chan); /* the reservation becomes the slot */
    void (*drop)(int64_t bits) = NULL;
    if (chan_drops_push_locked(chan, &drop)) {
        chan_unlock(chan);
        if (drop != NULL) {
            drop(bits);
        }
        /* The close already woke every parked sender; the reservation was
         * the only thing this push held. */
        return true;
    }
    if (!chan_push_locked(chan, bits)) {
        chan_unlock(chan);
        if (was_full) {
            /* The slot the reservation held is free after all: a sender
             * parked on another home must not stay stranded. */
            chan_wake_senders(chan);
        }
        return false;
    }
    velo_future_t *wake = chan_take_recv_wake(chan);
    chan_unlock(chan);
    chan_wake(wake);
    return true;
}

bool
velo_chan_try_recv_raw(struct velo_chan *chan, int64_t *out)
{
    chan_lock(chan);
    bool was_full = chan_full_locked(chan);
    bool got = chan_pop_locked(chan, out);
    chan_unlock(chan);
    if (got && was_full) {
        /* A slot freed on a FULL bounded channel: wake the parked senders of
         * every home (they share their home's future; one takes the slot,
         * the rest re-park — the recv_waiter's exact semantics, mirrored). */
        chan_wake_senders(chan);
    }
    return got;
}

size_t
velo_chan_len(const struct velo_chan *chan)
{
    return chan_count(chan);
}

void
velo_chan_set_limit(struct velo_chan *chan, size_t limit)
{
    chan->limit = limit;
}

bool
velo_chan_is_full(const struct velo_chan *chan)
{
    return chan->limit != 0 &&
           chan_count(chan) + atomic_load_explicit(&chan->reserved,
                                                   memory_order_acquire) >=
               chan->limit;
}

/* The one shape both waiter getters share. @p slot is the channel's waiter
 * slot (recv_waiter, or one home's send waiter) and @p claimed its wake
 * claim, already under the lock; @p idle says whether the caller would
 * really have to wait (empty-and-open for a receiver, full-and-open for a
 * sender). A resolved waiter is replaced by @p fresh only when the caller
 * must wait — otherwise it is handed back resolved, and a fresh one is
 * resolved on the spot — so the caller's await never parks on a wake that
 * already happened. A CLAIMED-but-pending waiter (its fulfil in flight on
 * another thread) is handed back as it is: that fulfil is the wake. Returns
 * the future to await and leaves in @p *old a reference to release once the
 * lock is dropped; @p *fresh is consumed (set NULL) when installed. */
static velo_future_t *
chan_waiter_locked(velo_future_t **slot, bool *claimed, bool idle,
                   velo_future_t **fresh, velo_future_t **old)
{
    velo_future_t *w = *slot;
    *old = NULL;
    if (w != NULL && velo_future_is_ready(w) && idle) {
        *old = w; /* a wake already consumed: a fresh park needs a fresh cell */
        *slot = w = NULL;
    }
    if (w == NULL) {
        *slot = w = *fresh;
        *claimed = false;
        *fresh = NULL;
        if (w != NULL && !idle) {
            /* Nothing to wait for: resolve before anyone sees it (no awaiter
             * yet, so this touches no scheduler). */
            velo_promise_fulfill(w, NULL, 0);
        }
    }
    return w;
}

velo_future_t *
velo_chan_send_future(struct velo_chan *chan)
{
    uint32_t me = tl_velo_this_thread_scheduler_id;
    velo_future_t *fresh = velo_future_create(); /* NULL on OOM: see below */
    velo_future_t *old = NULL;
    velo_future_t *w = NULL;
    chan_lock(chan);
    velo_chan_send_waiter_t *entry = NULL;
    for (size_t i = 0; i < chan->nsend_waiters; i++) {
        if (chan->send_waiters[i].home == me) {
            entry = &chan->send_waiters[i];
            break;
        }
    }
    if (entry == NULL) {
        if (chan->nsend_waiters == chan->send_waiters_cap) {
            size_t newcap =
                chan->send_waiters_cap == 0 ? 2 : chan->send_waiters_cap * 2;
            velo_chan_send_waiter_t *grown =
                realloc(chan->send_waiters, newcap * sizeof(*grown));
            if (grown == NULL) {
                chan_unlock(chan);
                velo_future_release(fresh); /* NULL-safe */
                return NULL;
            }
            chan->send_waiters = grown;
            chan->send_waiters_cap = newcap;
        }
        entry = &chan->send_waiters[chan->nsend_waiters++];
        entry->home = me;
        entry->f = NULL;
        entry->wake_claimed = false;
    }
    bool idle = chan_full_locked(chan) && !chan_closed_locked(chan);
    w = chan_waiter_locked(&entry->f, &entry->wake_claimed, idle, &fresh, &old);
    chan_unlock(chan);
    velo_future_release(old);   /* NULL-safe */
    velo_future_release(fresh); /* NULL-safe: unused */
    return w;
}

/* The close's drop of a drop-on-close channel's queue: pop
 * one slot at a time under the lock and run its destructor AFTER the unlock
 * (a call cell's destructor FAILS its reply future, a wake — never under the
 * lock). Called once the channel is closed, so no push can refill the ring
 * (chan_drops_push_locked drops those); a receiver popping concurrently just
 * takes that slot itself. No-op on an unarmed channel. */
static void
chan_drop_queue(struct velo_chan *chan)
{
    for (;;) {
        int64_t bits = 0;
        chan_lock(chan);
        bool armed = chan->drop_on_close;
        bool got = armed && chan_pop_locked(chan, &bits);
        void (*dtor)(int64_t bits) = chan->slot_dtor;
        chan_unlock(chan);
        if (!got) {
            return;
        }
        if (dtor != NULL) {
            dtor(bits);
        }
    }
}

bool
velo_chan_close(struct velo_chan *chan)
{
    if (chan == NULL) {
        return false;
    }
    chan_lock(chan);
    uint32_t open =
        atomic_load_explicit(&chan->open_endpoints, memory_order_relaxed);
    if (open == 0) {
        chan_unlock(chan);
        return false;
    }
    open--;
    atomic_store_explicit(&chan->open_endpoints, open, memory_order_release);
    velo_future_t *wake = NULL;
    if (open == 0) {
        /* Wake the parked receivers with no payload so each re-runs its op
         * and observes the closed state (a fault, or a for-loop's end)
         * instead of parking forever; the senders of every home likewise,
         * after the unlock. */
        wake = chan_take_recv_wake(chan);
    }
    chan_unlock(chan);
    if (open == 0) {
        /* Drop BEFORE the wake: a receiver woken by the close must find the
         * queue already gone (only a genuinely concurrent pop can still take
         * a slot). */
        chan_drop_queue(chan);
        chan_wake(wake);
        chan_wake_senders(chan);
        velo_stop_signal_unlisten_all(chan); /* closed: hears no signal */
    }
    return true;
}

bool
velo_chan_is_closed(const struct velo_chan *chan)
{
    return chan == NULL || atomic_load_explicit(&chan->open_endpoints,
                                                memory_order_acquire) == 0;
}

velo_future_t *
velo_chan_recv_future(struct velo_chan *chan)
{
    velo_future_t *fresh = velo_future_create(); /* NULL on OOM: see below */
    velo_future_t *old = NULL;
    chan_lock(chan);
    bool idle = atomic_load_explicit(&chan->count, memory_order_relaxed) == 0 &&
                !chan_closed_locked(chan);
    velo_future_t *w = chan_waiter_locked(
        &chan->recv_waiter, &chan->recv_wake_claimed, idle, &fresh, &old);
    chan_unlock(chan);
    velo_future_release(old);   /* NULL-safe */
    velo_future_release(fresh); /* NULL-safe: unused */
    return w; /* NULL only when fresh was NULL (OOM) and no waiter existed */
}

/* The single-channel teardown, run by the LAST velo_chan_release (the pool's
 * at velo_chan_pool_free or velo_chan_recycle, or another holder's) on
 * whichever thread drops it. No lock is taken: no holder is left, every
 * borrower has joined (the pool's contract), and nothing else can reach the
 * cell once velo_stop_signal_unlisten_all, first and under the listeners' lock,
 * has taken it from the signal watcher. Frees every
 * UNDELIVERED slot's storage (a value sent but never received) through the
 * caller-supplied destructor — the SINGLE owner-side free point for undelivered
 * by-reference elements. Walks the `count` live slots from `head` (the ring
 * order) BEFORE releasing the buffer; delivered slots were popped and freed by
 * their receivers, so this never double-frees. */
static void
chan_free_one(struct velo_chan *chan)
{
    /* Before the signal watcher can see a freed cell. */
    velo_stop_signal_unlisten_all(chan);
    if (chan->drop_on_close) { /* only an armed channel was ever listed */
        quiesce_lock();
        quiesce_unlink_locked(chan);
        quiesce_unlock();
    }
    velo_chan_rx_t *rx = atomic_load_explicit(&chan->rx, memory_order_acquire);
    if (rx != NULL) {
        rx_unref(rx);
    }
    size_t count = chan_count(chan);
    if (chan->slot_dtor != NULL) {
        for (size_t j = 0; j < count; j++) {
            chan->slot_dtor(chan->buf[(chan->head + j) % chan->cap]);
        }
    }
    velo_future_release(chan->recv_waiter); /* NULL-safe */
    for (size_t i = 0; i < chan->nsend_waiters; i++) {
        velo_future_release(chan->send_waiters[i].f);
    }
    free(chan->send_waiters);
    free(chan->buf);
    free(chan);
}

void
velo_chan_retain(struct velo_chan *chan)
{
    size_t was =
        atomic_fetch_add_explicit(&chan->refs, 1, memory_order_relaxed);
    assert(was > 0 && "a channel retained after its last release");
    (void)was;
}

void
velo_chan_release(struct velo_chan *chan)
{
    if (chan == NULL) {
        return;
    }
    /* acq_rel: every holder's writes happen-before the teardown. */
    size_t was =
        atomic_fetch_sub_explicit(&chan->refs, 1, memory_order_acq_rel);
    assert(was > 0 && "a channel released more often than retained");
    if (was == 1) {
        chan_free_one(chan);
    }
}

void
velo_chan_slot_release(int64_t bits)
{
    velo_chan_release((struct velo_chan *)(intptr_t)bits);
}

static void
chan_release_held(void *obj)
{
    velo_chan_release(obj);
}

bool
velo_chan_pool_adopt(velo_chan_pool_t *pool, struct velo_chan *chan)
{
    return velo_chan_pool_hold(pool, chan, chan_release_held);
}

void
velo_chan_pool_rebind(velo_chan_pool_t *pool, int64_t *slot,
                      struct velo_chan *chan)
{
    bool adopted = pool->nheld > 0 && pool->held[pool->nheld - 1].obj == chan &&
                   pool->held[pool->nheld - 1].release == chan_release_held;
    if (!adopted) {
        if (chan == NULL || pool->count == 0 ||
            pool->items[pool->count - 1] != chan ||
            !velo_chan_pool_hold(pool, chan, chan_release_held)) {
            return; /* neither just adopted nor just minted: not bound */
        }
        /* A fresh mint: its minting reference becomes the newest hold. */
        pool->count--;
    }
    size_t newest = pool->nheld - 1;
    size_t at = *slot > 0 ? (size_t)*slot - 1 : newest;
    if (at >= newest || pool->held[at].release != chan_release_held) {
        *slot = (int64_t)newest + 1; /* the binding's first hold */
        return;
    }
    /* A hold never moves (holds are only appended, only the newest is
     * dropped here, and a slot does not outlive the pool's free), so entry
     * `at` is still the binding's previous channel. */
    struct velo_chan *old = pool->held[at].obj;
    pool->held[at].obj = chan;
    pool->nheld = newest;
    velo_chan_release(old);
}

/* The calling thread's copy hold (velo_chan_copy_hold), NULL outside one. */
static VELO_THREAD_LOCAL velo_chan_pool_t **tl_velo_chan_copy_hold;

velo_chan_pool_t **
velo_chan_copy_hold(velo_chan_pool_t **slot)
{
    velo_chan_pool_t **prev = tl_velo_chan_copy_hold;
    tl_velo_chan_copy_hold = slot;
    return prev;
}

struct velo_chan *
velo_chan_copy_share(struct velo_chan *chan)
{
    velo_chan_pool_t **slot = tl_velo_chan_copy_hold;
    if (slot == NULL || chan == NULL) {
        return chan;
    }
    velo_chan_retain(chan);
    if (*slot == NULL) {
        *slot = calloc(1, sizeof **slot);
    }
    if (*slot != NULL) {
        (void)velo_chan_pool_adopt(*slot, chan); /* false: leaked */
    }
    return chan;
}

bool
velo_chan_pool_take(velo_chan_pool_t *pool, velo_chan_pool_t *from)
{
    bool ok = true;
    for (size_t i = 0; i < from->count; i++) {
        ok = velo_chan_pool_adopt(pool, from->items[i]) && ok;
    }
    for (size_t i = 0; i < from->nheld; i++) {
        ok = velo_chan_pool_hold(pool, from->held[i].obj,
                                 from->held[i].release) &&
             ok;
    }
    free((void *)from->items);
    free(from->held);
    *from = (velo_chan_pool_t){0};
    return ok;
}

void
velo_chan_recycle(velo_chan_pool_t *pool, struct velo_chan *chan)
{
    if (pool == NULL || chan == NULL) {
        return;
    }
    for (size_t i = pool->count; i > 0; i--) {
        if (pool->items[i - 1] == chan) {
            pool->items[i - 1] = pool->items[pool->count - 1];
            pool->count--;
            velo_chan_release(chan);
            return;
        }
    }
}

bool
velo_chan_pool_hold(velo_chan_pool_t *pool, void *obj,
                    void (*release)(void *obj))
{
    if (pool->nheld == pool->held_cap) {
        size_t newcap = pool->held_cap == 0 ? 4 : pool->held_cap * 2;
        velo_chan_pool_held_t *grown =
            realloc(pool->held, newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        pool->held = grown;
        pool->held_cap = newcap;
    }
    pool->held[pool->nheld++] = (velo_chan_pool_held_t){obj, release};
    return true;
}

void
velo_chan_pool_free(velo_chan_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    for (size_t i = 0; i < pool->count; i++) {
        velo_chan_release(pool->items[i]);
    }
    free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
    for (size_t i = 0; i < pool->nheld; i++) {
        pool->held[i].release(pool->held[i].obj);
    }
    free(pool->held);
    pool->held = NULL;
    pool->nheld = 0;
    pool->held_cap = 0;
}

/* One collected slot of velo_chan_quiesce_drop: its destructor runs after
 * the list lock is released. */
typedef struct quiesce_slot {
    void (*dtor)(int64_t bits);
    int64_t bits;
} quiesce_slot_t;

/* Pop every queued slot of @p chan onto @p v (grown as needed). Under the
 * list lock (so the owner cannot free @p chan), never under @p chan's ring
 * lock across the growth. false on OOM (what was popped stays collected,
 * the rest stays queued — the run then reports its deadlock as before). */
static bool
quiesce_collect(struct velo_chan *chan, quiesce_slot_t **v, size_t *n,
                size_t *cap)
{
    for (;;) {
        chan_lock(chan);
        size_t queued =
            atomic_load_explicit(&chan->count, memory_order_relaxed);
        if (*n + queued <= *cap) {
            int64_t bits = 0;
            /* Bounded by the count read under this same lock (the room
             * just checked), never by the ring alone. */
            for (size_t k = 0; k < queued && chan_pop_locked(chan, &bits);
                 k++) {
                (*v)[*n].dtor = chan->slot_dtor;
                (*v)[*n].bits = bits;
                (*n)++;
            }
            chan_unlock(chan);
            return true;
        }
        chan_unlock(chan);
        size_t want = (*n + queued) * 2;
        quiesce_slot_t *grown = realloc(*v, want * sizeof(**v));
        if (grown == NULL) {
            return false;
        }
        *v = grown;
        *cap = want;
    }
}

/* Is @p chan one velo_chan_quiesce_drop drops? Under the list lock. */
static bool
quiesce_selected(const struct velo_chan *chan,
                 bool (*owned)(uint32_t tag, void *ctx), void *ctx,
                 bool unheld_only)
{
    return owned(chan->quiesce_tag, ctx) &&
           !(unheld_only && velo_chan_rx_held(chan));
}

size_t
velo_chan_quiesce_drop(bool (*owned)(uint32_t tag, void *ctx), void *ctx,
                       bool unheld_only)
{
    quiesce_slot_t *v = NULL;
    size_t n = 0;
    size_t cap = 0;
    quiesce_lock();
    for (struct velo_chan *c = g_quiesce_head; c != NULL; c = c->quiesce_next) {
        if (quiesce_selected(c, owned, ctx, unheld_only) &&
            !quiesce_collect(c, &v, &n, &cap)) {
            break;
        }
    }
    if (n > 0) {
        /* A bounded inbox has room now: its parked would-be askers post
         * (and the next quiescence fails those calls too). Only after EVERY
         * queue was collected (a woken sender runs at once on its own core),
         * still under the list lock so no channel can be freed under us; a
         * wake takes only the ring lock, and is a no-op on a channel with no
         * parked sender. */
        for (struct velo_chan *c = g_quiesce_head; c != NULL;
             c = c->quiesce_next) {
            if (quiesce_selected(c, owned, ctx, unheld_only)) {
                chan_wake_senders(c);
            }
        }
    }
    quiesce_unlock();
    /* The destructors FAIL the askers' replies (wakes: tasks start running
     * here), so they run only after every slot was collected. A call cell
     * owns its storage; none touches a listed channel. */
    for (size_t i = 0; i < n; i++) {
        if (v[i].dtor != NULL) {
            v[i].dtor(v[i].bits);
        }
    }
    free(v);
    return n;
}

void
velo_chan_quiesce_forget(bool (*owned)(uint32_t tag, void *ctx), void *ctx)
{
    quiesce_lock();
    struct velo_chan *c = g_quiesce_head;
    while (c != NULL) {
        struct velo_chan *next = c->quiesce_next;
        if (owned(c->quiesce_tag, ctx)) {
            quiesce_unlink_locked(c);
        }
        c = next;
    }
    quiesce_unlock();
}
