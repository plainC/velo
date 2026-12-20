/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* src/velo/spsc_queue.c */
#include "utils/spsc_queue.h"

#include <stdatomic.h>
#include <stdlib.h>

velo_spsc_queue_t *
velo_spsc_init(size_t capacity)
{
    // Capacity MUST be a power of two
    if ((capacity & (capacity - 1)) != 0 || capacity == 0) {
        return NULL;
    }

    velo_spsc_queue_t *queue =
        (velo_spsc_queue_t *)malloc(sizeof(velo_spsc_queue_t));
    if (!queue) {
        return NULL;
    }

    queue->ring_buffer = (void **)malloc(sizeof(void *) * capacity);
    if (!queue->ring_buffer) {
        free(queue);
        return NULL;
    }

    queue->capacity_mask = capacity - 1;
    atomic_init(&queue->head, 0);
    atomic_init(&queue->tail, 0);
    return queue;
}

void
velo_spsc_free(velo_spsc_queue_t *queue)
{
    if (queue) {
        free((void *)queue->ring_buffer);
        free(queue);
    }
}
