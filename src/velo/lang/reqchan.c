/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file reqchan.c
 * @brief Request channels: the call cell and the per-task ask/owed-reply
 *        state (see reqchan.h).
 */

#include "velo/lang/reqchan.h"

#include <stdlib.h>

#include "velo/chan.h"
#include "velo/future.h"

void
velo_lang_call_slot_dtor(int64_t bits)
{
    velo_lang_call_t *call = (velo_lang_call_t *)(intptr_t)bits;
    if (call == NULL) {
        return;
    }
    if (call->payload_dtor != NULL) {
        call->payload_dtor(call->bits);
    }
    /* Never taken: the asker (if still alive) wakes on a failed reply and
     * faults instead of parking forever. A dead asker's reference is already
     * gone, so this release is the last one and frees the cell. */
    (void)velo_promise_fail(call->reply, VELO_ERROR_CHAN_CLOSED);
    velo_future_release(call->reply);
    free(call);
}

bool
velo_lang_reqchan_ask_post(velo_lang_reqstate_t *rs, struct velo_chan *chan,
                           int64_t bits, void (*payload_dtor)(int64_t bits))
{
    velo_lang_call_t *call = malloc(sizeof *call);
    if (call == NULL) {
        velo_chan_send_unreserve(chan);
        return false;
    }
    velo_future_t *reply = velo_future_create(); /* the asker's reference */
    if (reply == NULL) {
        velo_chan_send_unreserve(chan);
        free(call);
        return false;
    }
    velo_future_acquire(reply); /* the slot's reference */
    call->bits = bits;
    call->payload_dtor = payload_dtor;
    call->reply = reply;
    /* Armed at the post, not the mint: idempotent, and nothing can be
     * undelivered before a first ask (the by-ref send's own posture). */
    velo_chan_set_slot_dtor(chan, velo_lang_call_slot_dtor);
    /* A close FAILS the queued calls at once: a
     * closed inbox will take no more calls, so an asker whose call is still
     * queued must fault now, not park until the owner's pool free (which
     * may itself be waiting on that asker — a silent hang). The same arm
     * fails a call that races the close from another core: its push lands
     * on the closed channel and is dropped through the slot destructor, so
     * the asker's reply is already failed when it parks. The arming also
     * lists the channel for the quiescent run's drop (1
     * (c): a resource that returned without closing, nobody left to
     * receive — velo_chan_quiesce_drop). */
    velo_chan_set_drop_on_close(chan);
    /* The caller RESERVED the slot (velo_chan_send_reserve):
     * this push consumes it, and the two failure arms above gave it back. */
    if (!velo_chan_send_reserved_raw(chan, (int64_t)(intptr_t)call)) {
        velo_future_release(reply);
        velo_future_release(reply);
        free(call);
        return false;
    }
    rs->asking = reply;
    return true;
}

void
velo_lang_reqstate_hold(velo_lang_reqstate_t *rs, int64_t bits,
                        void (*payload_dtor)(int64_t bits))
{
    rs->pending_bits = bits;
    rs->pending_dtor = payload_dtor;
    rs->pending = true;
}

void
velo_lang_reqstate_drop_pending(velo_lang_reqstate_t *rs)
{
    if (rs->pending && rs->pending_dtor != NULL) {
        rs->pending_dtor(rs->pending_bits);
    }
    rs->pending = false;
    rs->pending_bits = 0;
    rs->pending_dtor = NULL;
}

void
velo_lang_reqstate_ask_abandon(velo_lang_reqstate_t *rs)
{
    velo_lang_reqstate_drop_pending(rs);
    velo_future_release(rs->asking); /* NULL-safe */
    rs->asking = NULL;
}

bool
velo_lang_reqchan_ask_post_pending(velo_lang_reqstate_t *rs,
                                   struct velo_chan *chan)
{
    if (!rs->pending) {
        /* Nothing held: the emitter bails on this before it reserves, but
         * the reservation contract (every failure arm gives the slot back)
         * must not rest on that ordering. */
        velo_chan_send_unreserve(chan);
        return false;
    }
    if (!velo_lang_reqchan_ask_post(rs, chan, rs->pending_bits,
                                    rs->pending_dtor)) {
        velo_lang_reqstate_drop_pending(rs);
        return false;
    }
    rs->pending = false; /* the call cell owns the payload now */
    rs->pending_bits = 0;
    rs->pending_dtor = NULL;
    return true;
}

bool
velo_lang_reqstate_ask_ready(const velo_lang_reqstate_t *rs)
{
    return rs->asking != NULL && velo_future_is_ready(rs->asking);
}

bool
velo_lang_reqstate_ask_take(velo_lang_reqstate_t *rs, int64_t *out_bits)
{
    velo_future_t *f = rs->asking;
    rs->asking = NULL;
    if (f == NULL) {
        return false;
    }
    bool ok = !velo_future_failed(f);
    rs->ask_not_taken = !ok && velo_future_error(f) == VELO_ERROR_CHAN_CLOSED;
    if (ok) {
        int64_t bits = 0;
        (void)velo_future_get(f, &bits, sizeof bits);
        /* The caller adopts the region through the envelope the bits point
         * at; clearing the record keeps the last release from reclaiming a
         * region that is now the caller's. NULL (a scalar reply) is fine. */
        (void)velo_future_take_region(f);
        *out_bits = bits;
    }
    velo_future_release(f);
    return ok;
}

bool
velo_lang_reqstate_ask_not_taken(const velo_lang_reqstate_t *rs)
{
    return rs->ask_not_taken;
}

bool
velo_lang_reqstate_owes(const velo_lang_reqstate_t *rs,
                        const struct velo_chan *chan)
{
    for (size_t i = 0; i < rs->nowed; i++) {
        if (rs->owed[i].chan == chan) {
            return true;
        }
    }
    return false;
}

int64_t
velo_lang_reqstate_accept(velo_lang_reqstate_t *rs,
                          const struct velo_chan *chan, int64_t cell_bits)
{
    velo_lang_call_t *call = (velo_lang_call_t *)(intptr_t)cell_bits;
    int64_t bits = call->bits;
    velo_future_t *reply = call->reply;
    free(call);
    if (rs->nowed == rs->cap) {
        size_t ncap = rs->cap == 0 ? 4 : rs->cap * 2;
        velo_lang_owed_t *grown = realloc(rs->owed, ncap * sizeof *grown);
        if (grown == NULL) {
            (void)velo_promise_fail(reply, VELO_ERROR_OUT_OF_MEMORY);
            velo_future_release(reply);
            return bits;
        }
        rs->owed = grown;
        rs->cap = ncap;
    }
    rs->owed[rs->nowed].chan = chan;
    rs->owed[rs->nowed].reply = reply;
    rs->nowed++;
    return bits;
}

velo_future_t *
velo_lang_reqstate_reply_take(velo_lang_reqstate_t *rs,
                              const struct velo_chan *chan)
{
    for (size_t i = 0; i < rs->nowed; i++) {
        if (rs->owed[i].chan == chan) {
            velo_future_t *reply = rs->owed[i].reply;
            rs->owed[i] = rs->owed[rs->nowed - 1];
            rs->nowed--;
            return reply;
        }
    }
    return NULL;
}

void
velo_lang_reqstate_rx_hold(velo_lang_reqstate_t *rs, struct velo_chan *chan)
{
    if (chan == NULL) {
        return;
    }
    velo_chan_rx_t *rx = velo_chan_rx_hold(chan);
    if (rx == NULL) {
        return; /* held for the channel's life instead */
    }
    if (rs->nrx == rs->rx_cap) {
        size_t ncap = rs->rx_cap == 0 ? 2 : rs->rx_cap * 2;
        velo_chan_rx_t **grown = (velo_chan_rx_t **)realloc(
            (void *)rs->rx, ncap * sizeof(velo_chan_rx_t *));
        if (grown == NULL) {
            return; /* never released: an over-count, never an under */
        }
        rs->rx = grown;
        rs->rx_cap = ncap;
    }
    rs->rx[rs->nrx++] = rx;
}

void
velo_lang_reqstate_fini(velo_lang_reqstate_t *rs)
{
    if (rs == NULL) {
        return;
    }
    for (size_t i = 0; i < rs->nowed; i++) {
        (void)velo_promise_fail(rs->owed[i].reply, VELO_ERROR_FUTURE_BROKEN);
        velo_future_release(rs->owed[i].reply);
    }
    free(rs->owed);
    rs->owed = NULL;
    rs->nowed = 0;
    rs->cap = 0;
    velo_future_release(rs->asking); /* NULL-safe */
    rs->asking = NULL;
    velo_lang_reqstate_drop_pending(rs);
    for (size_t i = 0; i < rs->nrx; i++) {
        velo_chan_rx_release(rs->rx[i]);
    }
    free((void *)rs->rx);
    rs->rx = NULL;
    rs->nrx = 0;
    rs->rx_cap = 0;
}
