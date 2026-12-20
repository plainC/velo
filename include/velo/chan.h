/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file chan.h
 * @brief A core cooperative value channel: a FIFO of raw 64-bit
 *        payloads that any task (a bytecode VM task, a native codegen task, or
 * a C module task) can send to and park-receive from.
 *
 * `velo_chan_send_raw` enqueues and never blocks; a receiver that finds the
 * channel empty parks on the channel's wake future (@ref velo_chan_recv_future)
 * until a `send` fulfils it. The payload is a raw @c int64_t slot — the CALLER
 * owns the element type (an int by value, a float by its bit pattern, a bool as
 * 0/1); the channel stores no tag. A higher layer that carries typed values
 * (see @c velo/lang/chan.h) packs/unpacks the bits by a static element kind.
 *
 * ### Parking / waking
 * The channel OWNS one receive-side wake future (@c recv_waiter): recv-on-empty
 * (re)creates it and the receiver `velo_future_await`s it; a send fulfils it to
 * re-queue the parked receiver, which re-runs its recv and takes the value. The
 * channel owning the future (not the receiver) keeps it alive independent of
 * any awaiter's lifetime, so a cancelled/terminated receiver never dangles it.
 * Several receivers may park at once: they share the one future and a send
 * wakes them all — one takes the value and the rest re-park. The SEND side
 * mirrors it on a bounded channel (`limit`): a sender that finds the channel
 * full parks on a send-side wake future; a recv from a full channel (or a
 * close) fulfils it, one woken sender takes the slot, the rest re-park.
 *
 * ### Cross-core (docs/multicore-runtime-design.md §4.3)
 * The ring is a SPINLOCKED MPSC/MPMC ring: every mutation (push, pop, the
 * waiter bookkeeping, close, the slot destructor) runs under @c lock (the
 * scheduler's `queue_lock` discipline: an `atomic_flag`, short critical
 * sections, never a park inside), `len` / `is_full` / `is_closed` are acquire
 * loads of atomic fields, and a wake is issued OUTSIDE the lock on a reference
 * the waker took under it — so a sender on ANY scheduler may send, `len`,
 * `close` or park on a full channel, and the future's own remote-producer
 * protocol (future.h "Scope") routes the wake to the receivers' home. What
 * stays single-home is the AWAITER side of each wake future (future.h's
 * registry is single-owner): every RECEIVER of a channel shares one home —
 * the checker's placement rule pins any child whose reachable body receives
 * (placement.h, DEC-447-5 (a)) — and the send-side waiters are kept PER HOME
 * (@c send_waiters, one future per scheduler that ever parked a sender), so
 * bounded senders may be anywhere. The lock is also the publish edge of a
 * by-reference envelope's region: the sender's writes happen-before the
 * receiver's pop. A send that races a `close` from another core is the
 * program's own race (a value may land after the close and stay queued; the
 * pool's teardown frees it) — the channel stays memory-safe, which is all the
 * core promises. `--cores 1` (the default) takes the same code with an
 * uncontended flag: byte-identical behaviour, one atomic exchange per op.
 *
 * The lost-wakeup corner, closed under the lock: a receiver's recv is two
 * steps (try_recv, then recv_future + await) and a remote send can land
 * between them. velo_chan_recv_future therefore never hands out a PENDING
 * future while the channel holds a value (or is closed): it answers the
 * already-resolved one, or resolves a fresh one before returning it, so the
 * caller's await re-queues at once and the re-run takes the value. The
 * send-side mirror holds for a channel that is not full. ONE FULFIL
 * PER WAITER: a waker CLAIMS the wake under the lock (`recv_wake_claimed`,
 * a send waiter's `wake_claimed`) before it fulfils outside it, so two
 * senders that both find the receiver parked do not both resolve the same
 * future (future_resolve is single-producer; TSan reported the double store).
 *
 * A BOUNDED channel's full check is a RESERVATION (velo_chan_send_reserve):
 * taken under the lock, it counts toward fullness until the reserving
 * sender pushes (velo_chan_send_reserved_raw) or gives the slot back
 * (velo_chan_send_unreserve), so senders on several cores cannot all pass
 * an unlocked `is_full` and overfill; the language layers never park
 * between the reservation and the push.
 *
 * ### Lifetime / crossing tasks
 * REFERENCE-COUNTED (@c refs): the minting task's @ref velo_chan_pool_t holds
 * the first reference, and the channel is torn down at its LAST release
 * (velo_chan_release), on whichever thread drops it. A channel value only
 * borrows the pointer, so it MAY cross a spawn boundary: a child (or a C
 * module task) receives the same borrowed cell, and a nursery joins children
 * before the pool is freed, so a borrow never outlives the pool's reference.
 * A holder the minter does not outlive takes a reference of its own: a
 * channel queued in another channel's slot (velo_chan_retain at the send,
 * velo_chan_slot_release as that channel's slot destructor) and a receiving
 * task's pool (velo_chan_pool_adopt).
 */
#ifndef VELO_CHAN_H
#define VELO_CHAN_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h" /* velo_future_t */

/** The counted receiver holds of one channel (see @c rx); opaque. */
typedef struct velo_chan_rx velo_chan_rx_t;

/** One home scheduler's send-side wake future (see @c send_waiters). */
typedef struct velo_chan_send_waiter {
    uint32_t home;    /**< tl_velo_this_thread_scheduler_id of the parkers */
    velo_future_t *f; /**< owned by the channel; replaced when resolved */
    /** The wake of @c f has been CLAIMED by one waker (under the lock):
     * exactly one thread fulfils each waiter future, the future's
     * single-producer contract (future.h). Cleared when @c f is replaced. */
    bool wake_claimed;
} velo_chan_send_waiter_t;

struct velo_chan {
    /** THE RING LOCK: held across every mutation below and
     * every read of a non-atomic field from a thread that is not the pool's
     * owner. Taken with memory_order_acquire, released with release, never
     * held across a park or a wake (a wake is issued after the unlock on a
     * reference taken under it). */
    atomic_flag lock;
    /** Ring buffer of queued payloads, one raw 64-bit slot each (untagged: the
     * caller holds the element type statically). Under @c lock. */
    int64_t *buf;
    size_t head; /**< Index of the oldest queued value. Under @c lock. */
    /** Number of queued values. Written under @c lock (release); read by
     * velo_chan_len / velo_chan_is_full from any thread (acquire). */
    _Atomic size_t count;
    /** Slots RESERVED by senders that passed velo_chan_send_reserve and have
     * not pushed yet: a bounded channel is full when
     * `count + reserved >= limit`, so two senders on different cores cannot
     * both pass the full check and both push — the check-then-push of the
     * language layers would otherwise overfill by up to one value per core.
     * Written under @c lock; read with @c count by velo_chan_is_full. */
    _Atomic size_t reserved;
    size_t cap; /**< Allocated slots. Under @c lock. */
    /** The wake future a parked receiver awaits; owned by this channel (one
     * reference). NULL when no receiver has ever parked. Reused across recvs:
     * replaced (old released, new created) when the previous one has resolved.
     * Written only by the receivers' home thread, under @c lock; a sender
     * reads it under @c lock and takes its own reference before waking. */
    velo_future_t *recv_waiter;
    /** The wake of @c recv_waiter has been CLAIMED by one waker (under the
     * lock) — one fulfil per future, see velo_chan_send_waiter_t. */
    bool recv_wake_claimed;
    /** Bounded capacity (`Chan(cap=N)`): the maximum QUEUED values; 0 =
     * unbounded, the default. Distinct from `cap` above — the ring's
     * ALLOCATED slots, which keeps growing as needed. The limit is enforced
     * by the CALLERS' park loops (core cannot park): a bounded send RESERVES
     * a slot (velo_chan_send_reserve, which answers false when full) and
     * parks on velo_chan_send_future until one frees; velo_chan_send_raw
     * itself stays mechanical (a C module or the chan_host sending on a
     * bounded channel is not bounded by it — their own contract). Set once
     * at mint, BEFORE the pointer is published to any other task, and never
     * written again: the one non-atomic field read off the lock
     * (velo_chan_is_full). */
    size_t limit;
    /** The wake futures would-be SENDERS await while the channel is FULL —
     * ONE PER HOME SCHEDULER that ever parked a sender (the
     * awaiters of one future must share a home, future.h, and senders may
     * be on any core), each owned by this channel and otherwise symmetric
     * to recv_waiter (wake-all within a home, one takes the slot, the rest
     * re-park). A recv from a full channel, and a close, fulfil EVERY
     * pending one (a parked sender then observes the state: a slot, or a
     * fault instead of parking forever). Grown under @c lock, never shrunk
     * before the channel's free; a single-core run holds one entry. */
    velo_chan_send_waiter_t *send_waiters;
    size_t nsend_waiters;    /**< Entries in use. Under @c lock. */
    size_t send_waiters_cap; /**< Allocated entries. Under @c lock. */
    /** Optional per-slot destructor for a channel whose element OWNS heap
     * storage keyed off its raw slot (e.g. a by-reference value carried as a
     * pointer to a {value, region} envelope). NULL for a scalar channel, whose
     * slots own nothing. Called at the channel's last release
     * (velo_chan_release) on every UNDELIVERED slot (a value sent but never
     * received) so its storage is freed exactly once — the delivered slots
     * were freed by their receivers. The channel stays element-AGNOSTIC: it
     * only knows a slot may need a destructor, never what a region/envelope
     * is (the caller owns the type). Set under @c lock (any sender arms it,
     * idempotently); read at the last release, when no holder is left.
     * A destructor may tear down ANOTHER channel (velo_chan_slot_release),
     * which takes the stop-signal listeners' lock and the quiesce list lock,
     * so it never runs under a ring lock, the quiesce list lock or the
     * listeners' lock. */
    void (*slot_dtor)(int64_t bits);
    /** A CLOSE DROPS the queue (velo_chan_set_drop_on_close):
     * at the close every still-queued slot goes through @c slot_dtor
     * instead of staying receivable, and a push that lands after the close
     * (a sender that raced it from another core) is dropped the same way
     * rather than stranded behind the closed state. Off by default (a
     * `Chan[T]` drains after a close); the request-channel layer arms it,
     * since a queued CALL whose inbox closed must fail its asker, not park
     * it until the owner's pool free. Under @c lock. */
    bool drop_on_close;
    /** THE QUIESCENCE LIST: an armed
     * (drop_on_close) channel is linked into one process-wide list from its
     * first arming until its free, so a QUIESCENT run can fail the calls
     * still queued on it (velo_chan_quiesce_drop). @c quiesce_tag is the
     * scheduler id that armed it — the run filter. All four fields are
     * under the list's own lock, never @c lock. */
    uint32_t quiesce_tag;
    bool quiesce_listed;
    struct velo_chan *quiesce_prev;
    struct velo_chan *quiesce_next;
    /** Open ENDPOINT count — a COUNT, not a bool, so the close bookkeeping
     * generalizes from one closer to N senders/listeners without a layout
     * change (docs/channel-lifetime.md 4d). Minted at 1 (the minting scope
     * is the sole endpoint today); `close(ch)` decrements; the channel is
     * CLOSED at 0. Send-on-closed and recv-on-closed-empty are the LAYERS'
     * runtime faults — the core only records and reports the state. Written
     * under @c lock (release); velo_chan_is_closed reads it from any thread
     * (acquire). */
    _Atomic uint32_t open_endpoints;
    /** THE RECEIVER HOLDS: which live tasks may still take a call off this
     * channel (velo_chan_rx_hold_owner / velo_chan_rx_hold). @c rx_owner is
     * set for the channel's whole life — its minting task may receive on
     * it, or a hold could not be counted. @c rx is the counted holds' cell,
     * minted at the first one and refcounted apart from the channel, so a
     * holder that ends after the channel's free (an abandoned task's
     * teardown) releases a live cell, never a freed channel. Read by
     * velo_chan_quiesce_drop's exact pass. */
    atomic_bool rx_owner;
    /** A signal is sent here (velo_stop_signal_listen), so the free must
     * withdraw it first. Written under the listeners' lock. */
    atomic_bool stop_listener;
    _Atomic(struct velo_chan_rx *) rx;
    /** References: the minting pool's (one, at mint) plus one per
     * velo_chan_retain not yet released. The last velo_chan_release tears
     * the channel down (slot destructors, waiters, buffer). */
    atomic_size_t refs;
};

/** A per-run collection holding a reference to every channel it mints.
 *
 * Naming note: a channel is a POOLED VALUE (like `velo_lang_string` / a list /
 * a future), not a standalone object, so there is no per-channel destroy. It
 * follows the pooled-value idiom (`_new` allocates into the pool;
 * `velo_chan_pool_free` drops the pool's references at once), NOT the
 * `create`/`destroy` convention; a holder beyond the pool takes a counted
 * reference (velo_chan_retain / velo_chan_release). */
typedef struct velo_chan_pool {
    struct velo_chan **items;
    size_t count;
    size_t cap;
    struct velo_chan_pool_held *held; /**< velo_chan_pool_hold's objects. */
    size_t nheld;
    size_t held_cap;
} velo_chan_pool_t;

/** One object velo_chan_pool_hold handed to a pool, and how it goes. */
typedef struct velo_chan_pool_held {
    void *obj;
    void (*release)(void *obj);
} velo_chan_pool_held_t;

/** Hand @p obj to @p pool: velo_chan_pool_free calls @p release (@p obj),
 *  never NULL, after it frees the pool's channels, in hold order. The pool is
 * its minting task's lifetime domain for a cross-task HANDLE that is not a
 * channel (a shared collection, velo/lang/shared_coll.h), with the channel's
 * contract: a borrower joins before the pool frees. false on OOM (@p obj is
 * then untouched and still the caller's). */
bool velo_chan_pool_hold(velo_chan_pool_t *pool, void *obj,
                         void (*release)(void *obj));

/** Allocate an empty channel, @p pool holding its one reference (dropped by
 *  velo_chan_pool_free). NULL on OOM. */
struct velo_chan *velo_chan_new(velo_chan_pool_t *pool);

/** Take one more reference to @p chan, for a holder its minting pool may not
 *  outlive. Callable from any thread by a holder of a reference. */
void velo_chan_retain(struct velo_chan *chan);

/** Drop one reference to @p chan; the last runs its teardown: every
 *  UNDELIVERED slot through the slot destructor, then its waiters and
 *  buffer. Callable from any thread. NULL-safe. */
void velo_chan_release(struct velo_chan *chan);

/** A slot destructor (velo_chan_set_slot_dtor) for a channel whose element
 *  is a channel: an undelivered slot holds a reference (the sender's
 *  velo_chan_retain), which this releases. */
void velo_chan_slot_release(int64_t bits);

/** Hand the caller's reference to @p chan to @p pool, released at
 *  velo_chan_pool_free: a receiving task keeps a channel it was sent alive
 *  for its own run. false on OOM (the reference stays the caller's). */
bool velo_chan_pool_adopt(velo_chan_pool_t *pool, struct velo_chan *chan);

/** Fold the channel @p pool just took into a BINDING's own hold: the newest
 *  hold (velo_chan_pool_adopt of @p chan, the call right before this one) or
 *  else the newest mint (velo_chan_new, likewise), whose minting reference
 *  becomes a hold. @p *slot is 0 while the binding has none, else 1 + the
 *  index of its hold in @p pool. The binding's previous channel is released
 *  (this pool's reference only) and its hold takes @p chan, so a name
 *  rebound by every receive or mint holds one channel, not one per
 *  rebinding. Callable only where no copy of the binding's previous value is
 *  left (velo/lang/chan_bind_plan.h) and only for one @p pool per @p slot. A
 *  slot is valid until @p pool's next velo_chan_pool_free, which restarts
 *  the indices: whoever frees a pool mid-run must zero its slots first. When
 *  @p chan is neither (a failed adopt or mint) nothing changes; should a
 *  failed adopt's channel be the newest mint or another name's hold, the
 *  hold moves to this binding, which is safe: the failed adopt leaked a
 *  reference that keeps the channel alive. A minted channel the binding
 *  holds is not among @p pool's mints, so velo_chan_recycle leaves it alone. */
void velo_chan_pool_rebind(velo_chan_pool_t *pool, int64_t *slot,
                           struct velo_chan *chan);

/** Hand everything @p from holds (its channels' references and its held
 *  objects) to @p pool, released at @p pool's velo_chan_pool_free, and leave
 *  @p from empty: a receiving task takes the references an envelope counted
 *  for the channels inside a value. false on OOM: what did not fit is
 *  LEAKED, never released (a value the receiver binds may read it). */
bool velo_chan_pool_take(velo_chan_pool_t *pool, velo_chan_pool_t *from);

/** Make @p slot the calling thread's copy HOLD (NULL: none) and return the
 *  previous one, which the caller restores after the copy. Inside a hold a
 *  deep copy's channel member is counted (velo_chan_copy_share) into the pool
 *  @p *slot names, allocated at the first channel: only a copy into a
 *  channel ENVELOPE counts, since that copy may outlive every holder of the
 *  original. The caller frees a non-NULL @p *slot (velo_chan_pool_free, then
 *  free). */
velo_chan_pool_t **velo_chan_copy_hold(velo_chan_pool_t **slot);

/** A deep copy's channel member: shared, so the copy holds @p chan itself.
 *  Inside a velo_chan_copy_hold the hold's pool takes a counted reference to
 *  it; a failed allocation or adopt LEAKS that reference (the channel lives
 *  to exit), never releases it. Returns @p chan. NULL-safe. */
struct velo_chan *velo_chan_copy_share(struct velo_chan *chan);

/** Set (or clear, with NULL) @p chan's per-slot destructor — called at the
 * channel's last release (velo_chan_release) on each still-queued
 * (UNDELIVERED) slot. Set once at mint
 * for a channel whose elements own heap storage; a scalar channel leaves it
 * NULL (the calloc default). Callable from any thread (the language layers
 * arm it at the first by-reference SEND, which may be a placed child's). */
void velo_chan_set_slot_dtor(struct velo_chan *chan,
                             void (*dtor)(int64_t bits));

/** Make a close DROP @p chan's queue (see @c drop_on_close): from the close
 * on, every queued slot — and every slot pushed after it — is handed to the
 * slot destructor (set it first; without one the slots are dropped as
 * scalars) on the closing or pushing thread, outside the lock. Idempotent,
 * callable from any thread (the request-channel layer arms it at each ask,
 * reqchan.h). Never cleared. */
void velo_chan_set_drop_on_close(struct velo_chan *chan);

/** Mark @p chan as received on by its MINTING task for the rest of the
 * channel's life (the checker proved that task may take a call off it).
 * Idempotent; NULL-safe. */
void velo_chan_rx_hold_owner(struct velo_chan *chan);

/** Count one more live task that may receive on @p chan (a spawned child the
 * checker proved may take a call off this argument). Returns the holder's
 * reference, which it hands to velo_chan_rx_release when it ends; NULL on
 * OOM, when @p chan is instead held for its whole life (never undercounted).
 * Callable from any thread. */
velo_chan_rx_t *velo_chan_rx_hold(struct velo_chan *chan);

/** End the hold velo_chan_rx_hold returned. Touches only the cell, never the
 * channel, so it is safe after the channel's free. NULL-safe. */
void velo_chan_rx_release(velo_chan_rx_t *rx);

/** True while some live task may still receive on @p chan (an owner hold or
 * a counted one). */
bool velo_chan_rx_held(const struct velo_chan *chan);

/** DROP THE QUEUES NOBODY CAN RECEIVE: for every
 * drop-on-close channel armed on a scheduler @p owned accepts (its tag, the
 * arming scheduler's id, and @p ctx) — with @p unheld_only, only those no
 * live task holds (velo_chan_rx_held) — hand every still-queued slot to the
 * slot destructor, open or closed, and wake the channel's parked senders
 * (a bounded inbox now has room). ONLY AT QUIESCENCE: the caller proves
 * no task of the run can run again on its own (every one is parked and
 * nothing can wake one — the lang cluster's settle / termination hook).
 * Without @p unheld_only it is coarse: EVERY owned queue is dropped,
 * including one whose holder would have received it had another queue's
 * failure woken it first. The slots are popped under the list lock before
 * any destructor runs (a destructor's wake starts tasks), and the
 * destructors run after it, on the calling thread. Returns the slots
 * dropped (0 = nothing changed). */
size_t velo_chan_quiesce_drop(bool (*owned)(uint32_t tag, void *ctx), void *ctx,
                              bool unheld_only);

/** Unlink every listed channel whose tag @p owned accepts — the run's
 * teardown, before its scheduler ids can be reused, so a channel a
 * deadlocked run abandoned (never freed) is never mistaken for a later
 * run's. Its free then skips the list. */
void velo_chan_quiesce_forget(bool (*owned)(uint32_t tag, void *ctx),
                              void *ctx);

/** Enqueue a raw 64-bit payload onto @p chan (growing the buffer as needed)
 * and, if a receiver is parked, wake it. Never blocks. false on OOM. Callable
 * from ANY scheduler thread: the enqueue is under the ring
 * lock, the wake rides the future's remote-producer path. On a CLOSED
 * channel armed with velo_chan_set_drop_on_close nothing is pushed: @p bits
 * goes through the slot destructor and the call answers true. */
bool velo_chan_send_raw(struct velo_chan *chan, int64_t bits);

/** Reserve one slot of a BOUNDED @p chan for a send this task will issue
 * before it next parks: false when the channel is FULL and open (the caller
 * parks on velo_chan_send_future and retries), true otherwise — including
 * on a CLOSED channel, where the reservation is taken all the same so the
 * following velo_chan_send_reserved_raw / velo_chan_send_unreserve consumes
 * it uniformly (the layers fault on closedness themselves). On an unbounded
 * channel always true (the reservation is still counted and consumed). */
bool velo_chan_send_reserve(struct velo_chan *chan);

/** Give back a reservation velo_chan_send_reserve took, without pushing (the
 * send faulted or ran out of memory before it could). Wakes the parked
 * senders the freed slot can admit. */
void velo_chan_send_unreserve(struct velo_chan *chan);

/** velo_chan_send_raw for a reserved slot: consumes the reservation and
 * pushes under the same lock. false on OOM (the reservation is consumed).
 * On a CLOSED channel armed with velo_chan_set_drop_on_close: nothing is
 * pushed — @p bits goes through the slot destructor and the call answers
 * true (the slot was consumed, as the close would have). */
bool velo_chan_send_reserved_raw(struct velo_chan *chan, int64_t bits);

/** If @p chan holds a value, pop the oldest raw 64-bit payload into @p out and
 *  return true; else false (the caller must park). A pop that frees a slot of
 *  a FULL bounded channel wakes every home's parked senders. */
bool velo_chan_try_recv_raw(struct velo_chan *chan, int64_t *out);

/** Number of values currently queued in @p chan — an acquire load, so a
 * reader on another core sees a count no older than the last completed
 * send/recv (a hint by nature: another core may move it right after). */
size_t velo_chan_len(const struct velo_chan *chan);

/** Set the bounded capacity (0 = unbounded). Called once at mint by the
 * language layers for a `Chan(cap=N)`. */
void velo_chan_set_limit(struct velo_chan *chan, size_t limit);

/** True when a bounded channel is at its limit, queued plus reserved slots
 * (an unbounded one never is). A HINT off the lock (two acquire loads); the
 * decision a bounded sender acts on is velo_chan_send_reserve's. */
bool velo_chan_is_full(const struct velo_chan *chan);

/** Ensure a wake future for a SENDER about to park on a full channel, and
 * return it (to `velo_future_await`). NULL on OOM. The mirror of
 * velo_chan_recv_future, keyed by the CALLING thread's scheduler id (the
 * per-home send waiter): the returned future is pending only while the
 * channel is still full and open — otherwise it is already resolved, so the
 * caller's await re-queues at once and the re-run finds the slot (or the
 * closed state). Only on the thread about to await it. */
velo_future_t *velo_chan_send_future(struct velo_chan *chan);

/** Drop one open endpoint (the `close(ch)` statement). On reaching zero the
 * channel is CLOSED: a parked receiver is woken (its wake future fulfilled
 * with no payload) so it can observe the state instead of parking forever;
 * queued values remain receivable (a drain after close is legal) — unless
 * velo_chan_set_drop_on_close armed the channel, when the close hands every
 * queued slot to the slot destructor instead. Returns
 * false if @p chan was already closed (the layers turn that into the
 * double-close runtime fault). NULL-safe (returns false). */
bool velo_chan_close(struct velo_chan *chan);

/** True once every endpoint has closed (see velo_chan_close). NULL-safe
 * (a NULL channel reads as closed). */
bool velo_chan_is_closed(const struct velo_chan *chan);

/** Ensure @p chan has a wake future for a receiver about to park, and return
 *  it (to `velo_future_await`). NULL on OOM. The returned future is pending
 *  only while the channel is empty and open — a value that landed (from any
 *  core) between the caller's try-recv and this call leaves it RESOLVED, so
 *  the await re-queues at once and the re-run takes the value (the
 *  lost-wakeup corner, see the header). Only on the receivers' home thread:
 *  every receiver of a channel shares one (placement.h pins them). */
velo_future_t *velo_chan_recv_future(struct velo_chan *chan);

/** Release ONE channel early, unpooling it: remove it from @p pool
 * (swap-remove — release order is irrelevant to the pool free) and drop the
 * pool's reference, which tears it down unless another counted holder has
 * one. NULL-safe; a channel not found in @p pool is left alone. The
 * per-iteration reclaim seam (mirrors velo_lang_future_recycle): a loop that
 * mints and closes a channel each pass would otherwise grow the pool by one
 * cell per iteration until the run ends. Callable ONLY when no borrower of the
 * pool's reference remains (a counted holder may keep the channel alive) — the
 * C backend emits it at a close whose channel provably never crossed a spawn
 * and is never mentioned again. */
void velo_chan_recycle(velo_chan_pool_t *pool, struct velo_chan *chan);

/** Drop the pool's reference to every channel it minted (the last one
 *  tears that channel down), then release every held object
 *  (velo_chan_pool_hold, velo_chan_pool_adopt). NULL-safe. */
void velo_chan_pool_free(velo_chan_pool_t *pool);

#endif /* VELO_CHAN_H */
