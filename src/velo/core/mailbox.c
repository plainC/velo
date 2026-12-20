/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file mailbox.c
 * @brief Out-of-line mailbox lifecycle functions.
 *
 * Holds the mailbox operations that need <stdlib.h>/<assert.h> (allocation and
 * teardown). Keeping them here lets mailbox.h — which is pulled in by task.h
 * and therefore by most of the codebase — stay free of heavy includes. The
 * hot, allocation-free accessors remain inline in the header.
 */

#include "velo/mailbox.h"

#include <assert.h>
#include <stdlib.h>

#include "velo/config.h"

/* Runtime per-task mailbox ring capacity (a power of two), defaulting to the
 * compile-time VELO_CONFIG_MBOX_CAPACITY. Set once at startup — before any task
 * is created — via velo_task_mailbox_set_capacity, then read by every
 * velo_task_mailbox_init. A single global because the capacity is a
 * process-wide sizing knob, not per-task state. */
static size_t g_mbox_capacity = VELO_CONFIG_MBOX_CAPACITY;

void
velo_task_mailbox_set_capacity(size_t capacity)
{
    /* Must be a power of two >= 2: the ring uses mask = capacity - 1 for index
     * wrapping, and head == tail means empty, so one slot is never usable.
     * Reject anything else and keep the prior value, so a bad caller can never
     * wedge the mask arithmetic. */
    if (capacity < 2 || (capacity & (capacity - 1)) != 0) {
        return;
    }
    g_mbox_capacity = capacity;
}

size_t
velo_task_mailbox_capacity(void)
{
    return g_mbox_capacity;
}

bool
velo_task_mailbox_init(velo_task_mailbox_t *mbox)
{
    if (!mbox) {
        return false;
    }
    mbox->head = 0;
    mbox->tail = 0;
    mbox->mask = g_mbox_capacity - 1;
    mbox->storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * g_mbox_capacity);
    assert(mbox->storage != NULL);
    return mbox->storage != NULL;
}

void
velo_task_mailbox_drain(velo_task_mailbox_t *mbox)
{
    while (!velo_task_mailbox_is_empty(mbox)) {
        free(velo_task_mailbox_peek(mbox));
        velo_task_mailbox_pop_discard(mbox);
    }
}

void
velo_task_mailbox_destroy(velo_task_mailbox_t *mbox)
{
    if (!mbox || !mbox->storage) {
        return;
    }
    free((void *)mbox->storage);
    mbox->storage = NULL;
}
