/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file reqchan.h
 * @brief REQUEST CHANNELS (`Chan[Req, Resp]`): the call cell
 *        that rides a request channel's slot, and the per-task ask/owed-reply
 *        state both backends keep beside their pools.
 *
 * A request channel is the SAME core @ref velo_chan as a `Chan[T]`; what
 * differs is the slot. A plain slot holds the element's raw 64-bit bits (a
 * scalar, or a pointer to the backend's by-reference envelope). A request
 * slot holds a pointer to a @ref velo_lang_call_t, which carries those same
 * bits PLUS the reply slot: a refcounted @c velo_future_t the asker parks on
 * (docs/http-resources-design.md §3.2). The payload encoding is
 * untouched — each backend packs the request exactly as a `send` would and
 * unpacks it exactly as a `recv` would — so the call cell is the only new
 * transport, and it is element-agnostic (it never learns what a payload is:
 * the backend hands it the payload's own destructor).
 *
 * ### The three verbs
 * - `ask(ch, v)`: @ref velo_lang_reqchan_ask_post mints the reply future (the
 *   ASKER's reference, held in @ref velo_lang_reqstate_t.asking until the
 *   reply is taken) plus one reference for the slot, and enqueues the cell
 *   into a slot the asker RESERVED (velo_chan_send_reserve —
 *   askers may be placed on any core, and the reservation is what keeps a
 *   bounded request channel's cap across cores);
 *   the asker then parks on @c asking and takes the reply with
 *   @ref velo_lang_reqstate_ask_take (native) or its own adopt (the VM).
 * - `recv(ch)` on a request channel: @ref velo_lang_reqstate_accept turns the
 *   popped cell into the payload bits and records the slot's reference as the
 *   receiving task's OBLIGATION for @p ch (one per (task, channel); a second
 *   recv while one is owed is the caller's fault, checked first with
 *   @ref velo_lang_reqstate_owes).
 * - `reply(ch, v)`: @ref velo_lang_reqstate_reply_take hands the owed future
 *   back to the caller, which fulfils it in its backend's result format and
 *   releases it. NULL means nothing is owed — the caller's fault.
 *
 * ### Lifetimes (why nothing here can dangle or leak)
 * The future is refcounted and held by exactly the parties that may still
 * touch it: the asker (until it takes the reply, or terminates), and either
 * the queued cell or the receiver's obligation (until the reply, or the
 * receiver's teardown). A dead asker's reply is published into a cell nobody
 * awaits and reclaimed at the last release (its region/owned storage with
 * it). A receiver that ends owing a reply FAILS the future in
 * @ref velo_lang_reqstate_fini, and a cell still queued when the channel is
 * CLOSED (the ask arms velo_chan_set_drop_on_close, so the close
 * drops the queue — and any call that races the close in from another core
 * — through the slot destructor), when the run is QUIESCENT with its entry
 * parked (1 (c): no task could ever receive it;
 * velo_chan_quiesce_drop, driven by the lang cluster) or when its pool is
 * freed fails its future in @ref velo_lang_call_slot_dtor — so an asker
 * never parks forever on a call nobody will deliver.
 *
 * Owner-thread only, like a task's pools: the obligation table and @c asking
 * are touched only by their task. The future's own refcount and resolve are
 * the cross-core-safe hand-off (the hold-and-drop discipline).
 */
#ifndef VELO_LANG_REQCHAN_H
#define VELO_LANG_REQCHAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h" /* velo_future_t */

struct velo_chan;
struct velo_chan_rx; /* velo/chan.h's velo_chan_rx_t */

/** One in-flight call: the request payload's raw slot bits (exactly what a
 * plain `send` would have enqueued), the payload's destructor for the
 * undelivered path (NULL for a scalar payload), and the slot's reference to
 * the reply future. Heap-allocated by the asker; freed by the receiver at
 * @ref velo_lang_reqstate_accept, or by @ref velo_lang_call_slot_dtor when it
 * is never received. */
typedef struct velo_lang_call {
    int64_t bits;
    void (*payload_dtor)(int64_t bits);
    velo_future_t *reply;
} velo_lang_call_t;

/** One owed reply: the request channel a call was taken from, and the
 * reference to that call's reply future the obligation holds. */
/* Keyed on the channel POINTER, holding no reference to the channel: a
 * channel lives in its minting task's pool until that task ends, and every
 * task that can owe on it is a borrower the minting scope joins first, so an
 * owed entry never outlives its channel and an address cannot be reused
 * under a live entry (the borrowed-pointer rule of velo/chan.h). */
typedef struct velo_lang_owed {
    const struct velo_chan *chan;
    velo_future_t *reply;
} velo_lang_owed_t;

/** A task's request-channel state, zero-initialised with the task (the VM's
 * vm_state, the native task struct) and settled by
 * @ref velo_lang_reqstate_fini on every task-end path. */
typedef struct velo_lang_reqstate {
    velo_lang_owed_t *owed; /**< the owed replies (a small array) */
    size_t nowed;           /**< live entries in @c owed */
    size_t cap;             /**< allocated entries in @c owed */
    /** The in-flight `ask`'s reply future — this task's reference — or NULL
     * when no ask is in flight. A task asks one call at a time (an ask
     * parks), so one slot suffices; non-NULL at an ask site means "resuming
     * this same ask". */
    velo_future_t *asking;
    /** The C backend's request payload BUILT but not yet posted — an ask
     * evaluates its value FIRST (the VM's CHAN_ASK runs after its operands),
     * then checks the channel, and a full bounded channel parks between the
     * two, so the built bits must survive the park. Owned here while
     * @c pending is set: posted by velo_lang_reqchan_ask_post_pending, or
     * freed through @c pending_dtor by velo_lang_reqstate_drop_pending /
     * velo_lang_reqstate_fini (a task cancelled while parked on the full
     * channel). The VM keeps its operands on its stack instead. */
    int64_t pending_bits;
    void (*pending_dtor)(int64_t bits);
    bool pending;
    /** Set by velo_lang_reqstate_ask_take when the reply FAILED: true if the
     * call was never taken (VELO_ERROR_CHAN_CLOSED -- the channel was
     * closed, or its owner freed it, with the call still queued), false for
     * a receiver that ended owing the reply (VELO_ERROR_FUTURE_BROKEN). It
     * picks the asker's fault wording. */
    bool ask_not_taken;
    /** The receiver holds this task took at its spawn
     * (@ref velo_lang_reqstate_rx_hold), released by
     * @ref velo_lang_reqstate_fini — so at quiescence a channel counts this
     * task as a possible receiver exactly while it lives. */
    struct velo_chan_rx **rx;
    size_t nrx;
    size_t rx_cap;
} velo_lang_reqstate_t;

/* No run-time "is this a request channel" test exists, deliberately: both
 * backends know it STATICALLY (the checker's `Chan[Req, Resp]`, the one
 * predicate velo_lang_chan_type_is_request in velo/lang/chan.h), and the core
 * channel carries no such flag. */

/** The per-slot destructor every request channel installs at its first ask
 * (velo_chan_set_slot_dtor, with velo_chan_set_drop_on_close): frees the
 * cell's payload through its own destructor, FAILS the reply future
 * (VELO_ERROR_CHAN_CLOSED — the call was never taken), drops the slot's
 * reference and frees the cell. Runs at the close (on the closing thread),
 * on a push that lands after it (the pushing thread), at a quiescent run's
 * drop (the detecting thread), or at the pool free —
 * the fail publishes before the release, so a remote asker's wake carries
 * the failed state (the hold-and-drop discipline). */
void velo_lang_call_slot_dtor(int64_t bits);

/** `ask(ch, v)`'s post half: mint the reply future into @p rs->asking (the
 * asker's reference) plus the slot's reference, and enqueue a call cell
 * carrying @p bits / @p payload_dtor onto @p chan, waking a parked receiver.
 * The caller has already checked the channel is open and RESERVED its slot
 * (velo_chan_send_reserve answered true); the push consumes the reservation,
 * and every failure arm gives it back. false on OOM, with nothing posted and
 * @p rs->asking left NULL — the payload is then still the CALLER's to free.
 * @p rs->asking must be NULL on entry. */
bool velo_lang_reqchan_ask_post(velo_lang_reqstate_t *rs,
                                struct velo_chan *chan, int64_t bits,
                                void (*payload_dtor)(int64_t bits));

/** Hold a built request payload (@p bits, freed by @p payload_dtor — NULL for
 * a scalar) until velo_lang_reqchan_ask_post_pending posts it. */
void velo_lang_reqstate_hold(velo_lang_reqstate_t *rs, int64_t bits,
                             void (*payload_dtor)(int64_t bits));

/** Free a held payload (if any) and clear it — the closed-channel, faulted
 * and OOM edges of an ask that never posts. */
void velo_lang_reqstate_drop_pending(velo_lang_reqstate_t *rs);

/** velo_lang_reqchan_ask_post for the HELD payload: on success the payload
 * is the call cell's and nothing is held; on OOM the payload is dropped
 * (freed) and false returned. */
bool velo_lang_reqchan_ask_post_pending(velo_lang_reqstate_t *rs,
                                        struct velo_chan *chan);

/** A timed ask past its deadline: drop the held unposted payload (if any)
 *  and the asker's reference to an in-flight call (if any), leaving
 *  @p rs with no ask in flight. A posted call stays queued or taken; its
 *  late reply is dropped at the future's last release. */
void velo_lang_reqstate_ask_abandon(velo_lang_reqstate_t *rs);

/** True once the in-flight ask's reply has settled (fulfilled or failed). */
bool velo_lang_reqstate_ask_ready(const velo_lang_reqstate_t *rs);

/** The C backend's reply take: copy the settled reply's 64-bit slot into
 * @p out_bits, TAKE its region record (the caller adopts that region through
 * the envelope the bits point at), drop the asker's reference and clear
 * @p rs->asking. Returns false — @p out_bits untouched, the reference still
 * dropped — when the reply FAILED (the receiver ended without replying, or
 * the call was never taken). Call only once velo_lang_reqstate_ask_ready. */
bool velo_lang_reqstate_ask_take(velo_lang_reqstate_t *rs, int64_t *out_bits);

/** After a false velo_lang_reqstate_ask_take: was the call never TAKEN
 * (closed channel) rather than taken and left unanswered? */
bool velo_lang_reqstate_ask_not_taken(const velo_lang_reqstate_t *rs);

/** True if a reply is owed on @p chan — a `recv` there is then a fault. */
bool velo_lang_reqstate_owes(const velo_lang_reqstate_t *rs,
                             const struct velo_chan *chan);

/** `recv(ch)` on a request channel, after the raw pop: @p cell_bits is the
 * popped slot (a velo_lang_call_t pointer). Records the call's reply future
 * as owed on @p chan (the obligation takes over the slot's reference), frees
 * the cell and returns the request payload's bits for the backend to unpack
 * exactly as a plain recv would. On OOM growing the table the call is FAILED
 * at once (its asker faults rather than waiting) and the payload is still
 * returned; the receiver then owes nothing. */
int64_t velo_lang_reqstate_accept(velo_lang_reqstate_t *rs,
                                  const struct velo_chan *chan,
                                  int64_t cell_bits);

/** `reply(ch, v)`'s take: remove the obligation owed on @p chan and return
 * its future, whose reference passes to the caller (fulfil, then
 * velo_future_release). NULL when nothing is owed on @p chan — the caller's
 * "no call owed" fault (a second reply lands here too). */
velo_future_t *velo_lang_reqstate_reply_take(velo_lang_reqstate_t *rs,
                                             const struct velo_chan *chan);

/** Count @p rs's task as a live receiver of @p chan until its fini — the
 * spawn of a child the checker proved may take a call off that argument
 * (TASK_DECL rx_params). Called by the spawning parent before the child
 * runs; a hold that cannot be recorded (OOM) stays counted for good (an
 * over-count only keeps a queue). NULL @p chan is a no-op. */
void velo_lang_reqstate_rx_hold(velo_lang_reqstate_t *rs,
                                struct velo_chan *chan);

/** Settle @p rs at its task's end (return, fault, cancel, teardown): FAIL
 * every still-owed reply (VELO_ERROR_FUTURE_BROKEN, so its asker faults
 * instead of parking forever), drop every reference this task holds — the
 * obligations' and an in-flight ask's — free a held unposted payload,
 * release every receiver hold and free the tables. Idempotent and
 * NULL-safe. */
void velo_lang_reqstate_fini(velo_lang_reqstate_t *rs);

#endif /* VELO_LANG_REQCHAN_H */
