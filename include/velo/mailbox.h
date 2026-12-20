/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file mailbox.h
 * @brief Per-task private message queue for thread-local message consumption.
 *
 * Each task owns exactly one mailbox. Because a mailbox is only ever accessed
 * by the OS worker thread that currently owns the task, all operations are
 * completely non-atomic and carry zero multi-core synchronization overhead.
 *
 * Messages arrive via the cross-thread SPSC bus (velo_zero_alloc_bus_t) and
 * are copied into the mailbox by the scheduler's dispatch step. The task then
 * drains its mailbox at its own pace during execution.
 *
 * @note Header weight: the per-message accessors (@ref
 * velo_task_mailbox_is_empty,
 *       @ref velo_task_mailbox_peek, @ref velo_task_mailbox_pop_discard) stay
 *       inline here because they are hot and depend only on the mailbox struct.
 *       The lifecycle functions that need <stdlib.h>/<assert.h>
 *       (@ref velo_task_mailbox_init, @ref velo_task_mailbox_drain,
 *       @ref velo_task_mailbox_destroy) live in mailbox.c, so this header — and
 *       everything that includes it via task.h — stays free of heavy includes.
 */
#ifndef VELO_MAILBOX_H
#define VELO_MAILBOX_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/types.h"

/**
 * @brief Sets the per-task mailbox ring capacity for all mailboxes created
 *        afterwards.
 *
 * The capacity defaults to the compile-time @ref VELO_CONFIG_MBOX_CAPACITY; the
 * executable's CLI (`--mbox-capacity`) calls this once at startup to override
 * it. @p capacity must be a power of two >= 2 — any other value is ignored and
 * the previous capacity is kept (so the ring's mask arithmetic stays valid).
 *
 * Process-wide and not synchronised: call it once before any task is created
 * (i.e. before the engine runs). Already-initialised mailboxes are unaffected.
 *
 * @param capacity Desired ring capacity (power of two, >= 2).
 */
void velo_task_mailbox_set_capacity(size_t capacity);

/**
 * @brief Returns the current per-task mailbox ring capacity.
 *
 * @return The capacity @ref velo_task_mailbox_init will use for new mailboxes.
 */
size_t velo_task_mailbox_capacity(void);

/**
 * @brief Initialises a mailbox and allocates its pointer storage array.
 *
 * Must be called once before the owning task is queued. The capacity is the
 * current @ref velo_task_mailbox_capacity (a power of two), which defaults to
 * @ref VELO_CONFIG_MBOX_CAPACITY and may be overridden once at startup via
 * @ref velo_task_mailbox_set_capacity.
 *
 * The allocation is asserted in a debug build — every task that is messaging
 * from birth treats it as infallible and has no error path to take. The
 * returned bool is for the one caller that does:
 * @ref velo_task_promote_messaging, which raises a task's tier at runtime and
 * must leave it LIGHT rather than hand @ref velo_task_mailbox_of a mailbox with
 * no ring behind it.
 *
 * @param mbox Pointer to the mailbox embedded in the task header.
 *             No-op if NULL.
 * @return true if the ring was allocated; false on allocation failure (or a
 *         NULL @p mbox), leaving @p mbox with NULL storage.
 */
bool velo_task_mailbox_init(velo_task_mailbox_t *mbox);

/**
 * @brief Returns true if the mailbox contains no unread messages.
 *
 * @param mbox Pointer to the mailbox to inspect.
 * @return true  The mailbox is empty.
 * @return false At least one message is waiting.
 */
static inline bool
velo_task_mailbox_is_empty(const velo_task_mailbox_t *mbox)
{
    return mbox->head == mbox->tail;
}

/**
 * @brief Returns true if the mailbox has no room for another message.
 *
 * THE ONE SPELLING OF "FULL", read by three producers into a mailbox that
 * must never disagree about it:
 * - @ref velo_task_send's local path, which REFUSES the delivery;
 * - @c send_space_probe (task_pipeline.c), the single classifier behind BOTH
 *   @ref velo_task_send_wait (which parks the producer) and
 *   @ref velo_scheduler_send_notify (which wakes it once this reads false) —
 *   one function, so the park and the wake cannot drift apart by
 *   construction;
 * - @ref velo_scheduler_dispatch_inbound, the bus-to-mailbox handoff, which
 *   backs off and leaves the message in the lane.
 *
 * That last one is why this is a function and not three expressions: it used
 * to push unconditionally while the local send refused, and past capacity the
 * ring wraps onto live slots — the overwritten envelopes leak AND one pointer
 * lands in several slots, which @ref velo_task_mailbox_drain then frees more
 * than once. The park has its own stake: a producer waiting on a condition
 * its waker evaluates differently waits forever.
 *
 * The ring leaves one slot unused (@c mask is capacity-1), so "full" is
 * @c tail-head == mask; the @c tail != head term keeps an EMPTY mailbox —
 * where the masked difference is also 0 — out of the answer.
 *
 * @param mbox Pointer to the mailbox to inspect.
 * @return true  A further push would overrun the ring.
 * @return false There is room for at least one more message.
 */
static inline bool
velo_task_mailbox_is_full(const velo_task_mailbox_t *mbox)
{
    return ((mbox->tail + 1 - mbox->head) & mbox->mask) == 0 &&
           mbox->tail != mbox->head;
}

/**
 * @brief Returns a pointer to the message at the front of the queue without
 *        consuming it.
 *
 * The caller must check @ref velo_task_mailbox_is_empty first; the return value
 * is undefined when the mailbox is empty.
 *
 * @param mbox Pointer to the mailbox to inspect.
 * @return Pointer to the front envelope. Undefined if the mailbox is empty.
 */
static inline velo_message_envelope_t *
velo_task_mailbox_peek(const velo_task_mailbox_t *mbox)
{
    return mbox->storage[mbox->head & mbox->mask];
}

/**
 * @brief Discards the front message, advancing the read cursor by one slot.
 *
 * Does not free the envelope — the caller is responsible for freeing the
 * pointer obtained via @ref velo_task_mailbox_peek before calling this
 * function.
 *
 * @param mbox Pointer to the mailbox to advance.
 */
static inline void
velo_task_mailbox_pop_discard(velo_task_mailbox_t *mbox)
{
    mbox->head++;
}

/**
 * @brief Frees every pending envelope in the mailbox.
 *
 * Iterates the mailbox with @ref velo_task_mailbox_peek / @ref
 * velo_task_mailbox_pop_discard and calls @c free on each envelope pointer.
 * Safe to call on an empty mailbox. Does not free or touch the storage array
 * itself.
 *
 * @param mbox Pointer to the mailbox to drain.
 */
void velo_task_mailbox_drain(velo_task_mailbox_t *mbox);

/**
 * @brief Releases the storage array allocated by @ref velo_task_mailbox_init.
 *
 * Must be called only after the mailbox has been drained (any pending envelopes
 * freed). Call @ref velo_task_mailbox_drain first if there may be unconsumed
 * messages.
 *
 * @param mbox Pointer to the mailbox to destroy.
 */
void velo_task_mailbox_destroy(velo_task_mailbox_t *mbox);

#endif // VELO_MAILBOX_H
