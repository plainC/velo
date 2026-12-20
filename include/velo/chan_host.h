/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file chan_host.h
 * @brief The channel HOST: a task-backed façade for CROSS-CORE sends
 *        (docs/channel-lifetime.md 4c/4c′ — "route the send, not the
 *        memory").
 *
 * Written when a @ref velo_chan was single-core by contract (a plain ring,
 * no atomics). The ring itself is now spinlocked and a
 * scheduler thread may send on it directly (chan.h "Cross-core"); the host
 * STAYS as the `@extern` Emit façade — the route for a callback that fires
 * on a thread the runtime does not own, with its dropped/deferred counters
 * and the "route the send, not the memory" delivery contract below, which a
 * direct send does not give. The host is a MESSAGING-tier task living on
 * the channel's home scheduler; a remote sender ships `{chan, bits}`
 * through the existing SPSC bus fabric (@ref velo_chan_host_send → @ref
 * velo_task_send), and the host performs the enqueue LOCALLY — parked local
 * receivers wake exactly as for a local send. Per-sender FIFO order rides
 * the per-core bus lane; no global order across senders is promised (none
 * is for local sends either).
 *
 * Delivery semantics, deliberately explicit:
 * - The bus is BOUNDED (VELO_CONFIG_BUS_CAPACITY slots): a full lane makes
 *   @ref velo_chan_host_send return false — the caller retries with a
 *   pause, the same posture as a full bounded channel.
 * - A remote send is FIRE-AND-FORGET past that point: a send applied to a
 *   channel that has meanwhile CLOSED is dropped and counted (@c dropped)
 *   — the remote sender cannot observe the local fault a local sender
 *   gets. An out-of-memory enqueue lands in the same counter (the causes
 *   are documented, the count is the pressure signal).
 * - A send arriving at a FULL bounded channel is STASHED in the host's
 *   bounded pending buffer (@c deferred_full counts the stashes) and
 *   retried at the top of every later slice; while anything is pending the
 *   host YIELDS (polls once per slice — the same documented posture a
 *   refused remote sender uses) instead of parking. When the pending
 *   buffer itself fills, the host STOPS draining its mailbox: the mailbox
 *   backs up, @ref velo_task_send starts refusing, and the bounded
 *   channel's backpressure propagates end-to-end to the remote senders.
 *   (The first cut re-sent to ITSELF instead — a reproduced infinite loop:
 *   the self-send landed in the very mailbox the drain loop was iterating,
 *   and the slice never returned.)
 *
 * REMOTE SIDE CONTRACT (the host's users): a sender on another thread does
 * exactly ONE thing with the channel — pass its pointer to @ref
 * velo_chan_host_send. (Since #447 S3 the velo_chan_* calls are themselves
 * safe from any scheduler thread; the host's users keep this discipline so
 * every Emit send takes the one counted, ordered route.)
 *
 * LIFETIME AND TEARDOWN ORDER: the message carries a raw channel pointer
 * the host dereferences, so the channel's POOL must outlive every message
 * in flight or queued — stop the remote senders, then terminate AND join
 * the host, and only then velo_chan_pool_free. On terminate the host
 * drains and APPLIES what is queued (sends still land during shutdown);
 * anything left in the mailbox when the host is finally destroyed is freed
 * by the mailbox drain WITHOUT being applied or counted — a silent drop
 * the teardown order above avoids.
 *
 * The host follows the canonical mailbox-consumer pattern
 * (docs/mailbox-consumer.md); its lifetime is its owner's business exactly
 * like any task (spawn it under a nursery on the channel's scheduler).
 */
#ifndef VELO_CHAN_HOST_H
#define VELO_CHAN_HOST_H

#include <stdatomic.h> /* the emit envelope's dropped counter */
#include <stdbool.h>
#include <stdint.h>

#include "velo/types.h"

struct velo_chan;

/** The host's message protocol (message_type). */
enum {
    VELO_CHAN_HOST_SEND = 1, /**< payload: one velo_chan_host_msg_t */
};

/** The host task's type tag ('Y') — ONE constant for both lang boots
 * (the VM's emit context and the emitted C's velo_cgrt_emit_boot), so
 * ps/proc show the same thing for the same task. */
#define VELO_CHAN_HOST_TASK_TYPE 0x59

/** The remote-send payload: which channel, and the raw 64-bit slot. The
 * CALLER owns the element encoding exactly as for a local send_raw. */
typedef struct {
    struct velo_chan *chan;
    int64_t bits;
} velo_chan_host_msg_t;

/** Bounded pending buffer: full-channel sends stashed for later slices.
 * When it fills the host stops draining (see the semantics above). */
#define VELO_CHAN_HOST_PENDING 16

/** The host task: a messaging-tier header (it consumes its mailbox) plus
 * observability counters. Init with velo_chan_host_init, queue on the
 * CHANNEL'S scheduler, destroy like any task. */
typedef struct {
    velo_messaging_task_header_t header; /**< MUST be first. */
    uint64_t forwarded;                  /**< sends applied locally */
    uint64_t deferred_full;              /**< bounded-full stashes */
    uint64_t dropped;           /**< closed-drop + OOM-drop (documented) */
    uint64_t dropped_malformed; /**< unknown type / undersized payload */
    velo_chan_host_msg_t pending[VELO_CHAN_HOST_PENDING];
    uint32_t npending;
    /** ABANDONED: the owner is about to free the channel pool, so the
     * host must never DEREFERENCE a channel again — every queued or
     * later-arriving message is discarded (counted in @c dropped)
     * instead of applied, pending retries included. Set by
     * velo_chan_host_abandon on the HOME thread only (the same thread
     * that runs the host — no atomics needed), strictly BEFORE
     * velo_chan_pool_free. This is what makes a fini that cannot JOIN
     * (the engine ticks the terminate later) safe: the teardown-order
     * contract above demands stop-then-join-then-free, and abandon is
     * the "stop" a lang run can actually guarantee. */
    bool abandoned;
} velo_chan_host_t;

/** Initialize @p host in place (a messaging-tier task; no allocation beyond
 * the mailbox ring). @p type is the application task type tag. */
void velo_chan_host_init(velo_chan_host_t *host, uint8_t type);

/** Ship one raw slot to @p host_id's channel from ANY scheduler. Returns
 * false when the bus lane (or mailbox) is full or the host is gone — retry
 * with a pause, exactly like velo_task_send. @p sender_id names the sending
 * task for the envelope header. */
bool velo_chan_host_send(int sender_id, int host_id, struct velo_chan *chan,
                         int64_t bits);

/** Stop the host from ever dereferencing a channel again (see the
 * `abandoned` field): call on the HOME thread, before freeing the
 * channel pool. Discards the pending buffer; later deliveries are
 * counted and dropped, never applied. */
void velo_chan_host_abandon(velo_chan_host_t *host);

/** The EMIT envelope (GI slice 7a, docs/gi-binder.md "callbacks are
 * channel sends"): everything a C-invoked callback stub needs, baked at
 * registration time on the chan's home scheduler. The registration owns
 * it (in the lang runtimes: the RUN owns it — freed at run teardown,
 * strictly after the event source stopped firing). */
typedef struct {
    int sender_id;            /**< the registering task, for the envelope
                                 header (informational; routing uses the
                                 CALLING thread's scheduler id) */
    int host_id;              /**< the chan host to forward through */
    struct velo_chan *chan;   /**< the destination channel (host-only
                                 deref — the stub never touches it) */
    int64_t bits;             /**< the caller-chosen discriminant sent
                                 per event */
    int ret_val;              /**< the bind-time constant the stub
                                 returns (e.g. G_SOURCE_CONTINUE) */
    _Atomic uint64_t dropped; /**< events the host-send refused (full
                                 lane/mailbox) — dropped LOUDLY here:
                                 the callback thread must never block
                                 or retry-loop */
    void *reg_next; /**< the REGISTRAR's intrusive chain of envelopes it
                       owns (freed at its fini, after the loops quit);
                       never read by the stub. */
} velo_chan_host_emit_t;

/** The one fixed-signature callback stub (GSourceFunc-shaped:
 * `int (*)(void *)` — gboolean is int, gpointer is void *; no GLib
 * dependency). Forwards the envelope's discriminant through the chan
 * host and returns the envelope's constant; a refused send bumps
 * `dropped` and the event is gone — by contract, never a block. Runs
 * on whatever velo-ATTACHED thread invokes the callback (the extern
 * tier's mainloop thread in 7a); a thread with no scheduler id cannot
 * send and counts a drop — NOTE velo_task_send also logs a WARNING per
 * refusal, so a hot callback on such a thread floods the log as well
 * as counting (recorded; rate-limiting is that path's own concern). */
int velo_chan_host_emit_stub(void *env);

/** The PROCESS-WIDE count of events the stub could not forward (a full
 * bus lane / mailbox, or a NULL envelope) — the loud half of the Emit
 * drop contract, surfaced to velo as `emit.dropped()`. NEVER RESET, so
 * an in-process multi-run reader is order-dependent (fine for the
 * fresh-process system row; a unit test must not assert absolutes
 * after other cases ran). Per-envelope
 * counts ride each envelope's own `dropped`; the chan host's generic
 * counters (forwarded / deferred_full / dropped) stay per-host struct
 * fields — their velo surface is recorded for the signals slice, when
 * per-pump reads become meaningful. */
int64_t velo_chan_host_emit_dropped_i64(void);

#endif /* VELO_CHAN_HOST_H */
