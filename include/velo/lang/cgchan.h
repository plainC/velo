/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgchan.h
 * @brief The C backend's BY-REFERENCE channel element envelope, and
 *        the Emit host runtime (GI 7a: boot / envelope chain / fini).
 *
 * A core channel slot is a raw @c int64_t, which holds a scalar element
 * directly (see the encode/decode pun in codegen.c). A str / list / set / dict
 * / struct / sum / protocol element does not fit, and it cannot be shared
 * either: the sender's arena dies with the sender, possibly long before a
 * receiver takes the value. So the SENDER deep-copies it into a transferable
 * @ref velo_region_t and the slot carries a pointer to one of these envelopes;
 * the RECEIVER adopts the region into its own region pool, where it lives as
 * long as the receiver does.
 *
 * The value is a bare @c void * — a pointer INTO the region for every element
 * shape, including a sum/protocol, whose {tag, obj} velo_cgproto the sender
 * allocates in the region too. That keeps ONE envelope layout (and so one
 * destructor) for every element type, and keeps this header independent of the
 * per-program velo_cgproto typedef.
 *
 * Ownership transfers with the envelope, and the two free points are disjoint:
 * a DELIVERED value is freed by its receiver (at recv for the envelope shell,
 * at terminate for the adopted region), while an UNDELIVERED one — sent but
 * never received — is still queued when the minting task frees its channel
 * pool, and goes through @ref velo_cgchan_env_free as that pool's per-slot
 * destructor. A delivered slot has been popped out of the channel's `count`, so
 * teardown never sees it: no double free.
 *
 * ### Cost, and two things a reader should not misread
 *
 * One region PER MESSAGE, each a fresh arena chunk, and the receiver holds
 * every one it adopted until it terminates — so a long-lived recv loop
 * accumulates them. (Today the native count is still bounded by the spawn
 * count, since a `send` inside a loop declines to the VM, but that is a
 * property of the current gate, not of this design.)
 *
 * A NULL @c velo__v is not an error: an element may legitimately BE None (a
 * None struct/sum/protocol copies to a NULL pointer). That is exactly why an
 * out-of-memory copy cannot be distinguished here and rides through as a None
 * rather than being dropped — the sender's only other OOM response, dropping
 * the value, is what it does when the region or the envelope itself fails.
 */
#ifndef VELO_LANG_CGCHAN_H
#define VELO_LANG_CGCHAN_H

#include <stdint.h>
#include <stdlib.h>

#include "velo/chan.h"          /* velo_chan_pool_t: the counted members */
#include "velo/chan_host.h"     /* the Emit host + envelope + stub (GI 7a) */
#include "velo/region.h"        /* velo_region_t + destroy */
#include "velo/scheduler.h"     /* velo_scheduler_self/queue: the host's boot */
#include "velo/task_pipeline.h" /* register/signal/unregister the host */

/** One in-flight by-reference channel element: the copied value, the region
 *  holding it, and a counted reference to every channel inside the value
 *  (the copy's velo_chan_copy_hold pool, allocated at the first one: a Chan
 *  member is shared, never copied). Heap-allocated by the sender; freed by
 * whichever end takes ownership: the receiver takes the references into its own
 * channel pool (velo_chan_pool_take), an undelivered envelope releases them. */
typedef struct velo_cgchan_env {
    velo_region_t *velo__rgn;
    void *velo__v;
    velo_chan_pool_t *velo__held; /* NULL: no channel inside */
    /* A reply refused behind a protocol: the note its asker faults with
     * (velo_cgcross_keep), never the value. NULL on every other envelope. */
    const char *velo__note;
} velo_cgchan_env;

/** Release the channel references @p velo__e counted (an undelivered or a
 *  discarded element). */
static inline void
velo_cgchan_env_drop_held(velo_cgchan_env *velo__e)
{
    if (velo__e->velo__held != NULL) {
        velo_chan_pool_free(velo__e->velo__held);
        free(velo__e->velo__held);
        velo__e->velo__held = NULL;
    }
}

/** Hand the channel references @p velo__e counted to @p velo__pool, the
 *  receiving task's: a failed take LEAKS what did not fit, never releases. */
static inline void
velo_cgchan_env_take_held(velo_chan_pool_t *velo__pool,
                          velo_cgchan_env *velo__e)
{
    if (velo__e->velo__held != NULL) {
        (void)velo_chan_pool_take(velo__pool, velo__e->velo__held);
        free(velo__e->velo__held);
        velo__e->velo__held = NULL;
    }
}

/** Free one in-flight envelope, given its raw channel slot. Installed as the
 * channel's per-slot destructor (velo_chan_set_slot_dtor) at the first
 * by-reference send, so velo_chan_pool_free reclaims every UNDELIVERED value at
 * the minting task's teardown. */
static inline void
velo_cgchan_env_free(int64_t velo__bits)
{
    velo_cgchan_env *velo__e = (velo_cgchan_env *)(intptr_t)velo__bits;
    velo_cgchan_env_drop_held(velo__e);
    velo_region_destroy(velo__e->velo__rgn);
    free(velo__e);
}

/* --- Emit: callbacks are channel sends (GI 7a) --------------------------
 * The native mirror of the VM's emit context: ONE chan host per run,
 * booted in the main prologue, terminated at main's terminate; run-
 * lifetime envelopes from the main arena. The three keep the SAME
 * ownership shape as velo_lang_emit_ctx (extern_ffi.c) — the host holds
 * the creation reference until fini (a parked task must be held by more
 * than the ready queue), and fini runs only after the program's loops
 * quit (the documented order). */

static inline velo_chan_host_t *
velo_cgrt_emit_boot(int *velo__out_id)
{
    *velo__out_id = 0;
    velo_scheduler_t *velo__sched = velo_scheduler_self();
    if (velo__sched == NULL) {
        return NULL;
    }
    velo_chan_host_t *velo__h = calloc(1, sizeof *velo__h);
    if (velo__h == NULL) {
        return NULL;
    }
    velo_chan_host_init(velo__h, VELO_CHAN_HOST_TASK_TYPE);
    int velo__id = velo_task_register(&velo__h->header.base);
    if (velo__id <= 0) {
        velo_task_destroy(&velo__h->header.base);
        return NULL;
    }
    velo__h->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(velo__sched, &velo__h->header.base);
    *velo__out_id = velo__id;
    return velo__h;
}

/* One registration's envelope: heap-backed and chained through its own
 * reg_next onto the run's list head (run lifetime — the registration
 * outlives the call site; an async main may have no arena, which is why
 * this is not arena storage). NULL-tolerated by the stub, so an OOM
 * here degrades to dropped events, never a crash. */
static inline void *
velo_cgrt_emit_env(int velo__host_id, struct velo_chan *velo__ch,
                   int64_t velo__bits, void **velo__chain)
{
    velo_chan_host_emit_t *velo__e = calloc(1, sizeof *velo__e);
    if (velo__e == NULL) {
        return NULL;
    }
    velo__e->sender_id = velo__host_id;
    velo__e->host_id = velo__host_id;
    velo__e->chan = velo__ch;
    velo__e->bits = velo__bits;
    velo__e->ret_val = 1; /* G_SOURCE_CONTINUE — the 7a constant */
    velo__e->reg_next = *velo__chain;
    *velo__chain = velo__e;
    return velo__e;
}

static inline void
velo_cgrt_emit_fini(velo_chan_host_t *velo__h, int velo__id, void **velo__chain)
{
    velo_chan_host_emit_t *velo__e = *velo__chain;
    while (velo__e != NULL) {
        velo_chan_host_emit_t *velo__n = velo__e->reg_next;
        free(velo__e);
        velo__e = velo__n;
    }
    *velo__chain = NULL;
    if (velo__h == NULL) {
        return;
    }
    /* ABANDON-then-terminate-then-unregister-then-release, exactly as
     * the VM's ctx fini orders it and for the same reasons — the
     * abandon is what keeps the host off the channel pool the caller
     * frees right after this returns (the review's UAF Blocker; the
     * two finis stay ONE shape). */
    velo_chan_host_abandon(velo__h);
    (void)velo_task_signal(velo__id, VELO_TASK_SIGNAL_TERMINATE);
    velo_task_unregister(velo__id);
    velo_task_release(&velo__h->header.base);
}

#endif /* VELO_LANG_CGCHAN_H */
