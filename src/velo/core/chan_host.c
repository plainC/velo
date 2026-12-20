/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file chan_host.c
 * @brief The channel host task (see chan_host.h): remote sends arrive as
 * mailbox messages; the host enqueues them locally on the channel's own
 * scheduler. The drain loop is the canonical mailbox-consumer pattern
 * (docs/mailbox-consumer.md) — copy the payload out, frame by message_type,
 * park with BLOCK_RECEIVE.
 */

#include "velo/chan_host.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h"
#include "velo/mailbox.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"

/* Try to apply one send. Returns false ONLY when the channel is full (the
 * caller stashes or stops draining); every other disposition is final and
 * counted. */
static bool
chan_host_try_apply(velo_chan_host_t *host, const velo_chan_host_msg_t *msg)
{
    if (host->abandoned) {
        /* The owner is freeing (or has freed) the channel pool: the
         * pointer in this message may already dangle, so it must not be
         * DEREFERENCED — not even by the read-only predicates below
         * (review Blocker: the pending-retry loop kept applying past
         * velo_chan_pool_free — an ASan heap-use-after-free on both
         * backends, five sends into a Chan(1)). Discarded and counted,
         * the same posture as a closed-channel late send. */
        host->dropped++;
        return true;
    }
    if (msg->chan == NULL || velo_chan_is_closed(msg->chan)) {
        /* Fire-and-forget past the bus: the remote sender cannot observe
         * the local closed fault, so a late send is dropped, counted. */
        host->dropped++;
        return true;
    }
    /* RESERVE, don't peek: a placed sender on another core
     * may take the last slot between an is_full check and the push; the
     * reservation is the locked check-and-claim a bounded channel honours
     * at every core count. Refused = full and open: stash and retry. */
    if (!velo_chan_send_reserve(msg->chan)) {
        return false;
    }
    if (velo_chan_is_closed(msg->chan)) {
        /* Closed since the check above (a race the reservation admits and
         * the fault-less remote contract drops, counted). */
        velo_chan_send_unreserve(msg->chan);
        host->dropped++;
        return true;
    }
    if (velo_chan_send_reserved_raw(msg->chan, msg->bits)) {
        host->forwarded++;
    } else {
        host->dropped++; /* OOM growing the ring: counted drop */
    }
    return true;
}

static velo_task_status_t
chan_host_run(velo_task_header_t *self)
{
    velo_chan_host_t *host =
        VELO_CONTAINER_OF(self, velo_chan_host_t, header.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);

    /* Retry the stashed full-channel sends first (order preserved). */
    uint32_t kept = 0;
    for (uint32_t i = 0; i < host->npending; i++) {
        if (!chan_host_try_apply(host, &host->pending[i])) {
            host->pending[kept++] = host->pending[i];
        }
    }
    host->npending = kept;

    /* Drain the mailbox — but NEVER feed it from inside this loop (the
     * first cut self-sent deferred messages and spun forever), and STOP
     * when the pending buffer fills: the mailbox then backs up,
     * velo_task_send refuses, and the bounded channel's backpressure
     * reaches the remote senders. */
    while (host->npending < VELO_CHAN_HOST_PENDING &&
           !velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
        if (env->message_type == VELO_CHAN_HOST_SEND &&
            env->payload_size >= sizeof(velo_chan_host_msg_t)) {
            velo_chan_host_msg_t msg;
            memcpy(&msg, env->payload, sizeof msg);
            if (!chan_host_try_apply(host, &msg)) {
                host->pending[host->npending++] = msg;
                host->deferred_full++;
            }
        } else {
            host->dropped_malformed++;
        }
        velo_task_mailbox_pop_discard(mbox);
        free(env);
    }

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    if (host->npending > 0) {
        /* Poll the full channel once per later slice — the documented
         * retry posture; parking would sleep through the local recv that
         * frees a slot. */
        self->sched_state = VELO_TASK_STATUS_YIELD;
        return VELO_TASK_STATUS_YIELD;
    }
    VELO_TASK_BLOCK_RECEIVE(self);
}

void
velo_chan_host_abandon(velo_chan_host_t *host)
{
    if (host == NULL) {
        return;
    }
    /* HOME-thread only (the same thread that runs the host, so a plain
     * store is ordered with every later slice). The pending buffer is
     * counted out rather than silently zeroed — those sends were
     * accepted and are now being dropped. */
    host->dropped += host->npending;
    host->npending = 0;
    host->abandoned = true;
}

void
velo_chan_host_init(velo_chan_host_t *host, uint8_t type)
{
    velo_messaging_task_header_init(&host->header, type, chan_host_run);
    /* A host outlives whoever made it; it must not hold a pipe end open. */
    velo_task_stdio_release(&host->header.base);
    host->forwarded = 0;
    host->deferred_full = 0;
    host->dropped = 0;
    host->dropped_malformed = 0;
    host->npending = 0;
    host->abandoned = false;
}

bool
velo_chan_host_send(int sender_id, int host_id, struct velo_chan *chan,
                    int64_t bits)
{
    velo_chan_host_msg_t msg = {chan, bits};
    return velo_task_send(sender_id, host_id, VELO_CHAN_HOST_SEND, &msg,
                          sizeof msg);
}

/* The process-wide stub-drop aggregate `emit.dropped()` reads. */
static _Atomic uint64_t g_emit_dropped;

int
velo_chan_host_emit_stub(void *env)
{
    velo_chan_host_emit_t *e = env;
    if (e == NULL) {
        /* a failed envelope alloc registered NULL user_data — nothing to
         * send; count it where the program can see it */
        atomic_fetch_add_explicit(&g_emit_dropped, 1, memory_order_relaxed);
        return 0;
    }
    if (!velo_chan_host_send(e->sender_id, e->host_id, e->chan, e->bits)) {
        /* The callback thread must never block or retry-loop (it is a
         * foreign event loop's slice) — a refused send is a LOUD drop,
         * not a wait. Atomic: the reader is a velo task elsewhere. */
        atomic_fetch_add_explicit(&e->dropped, 1, memory_order_relaxed);
        atomic_fetch_add_explicit(&g_emit_dropped, 1, memory_order_relaxed);
    }
    return e->ret_val;
}

int64_t
velo_chan_host_emit_dropped_i64(void)
{
    return (int64_t)atomic_load_explicit(&g_emit_dropped, memory_order_relaxed);
}
