/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#ifndef VELO_SPSC_QUEUE_H
#define VELO_SPSC_QUEUE_H

#include <stdatomic.h>
#include <stddef.h>

#include "velo/config.h"

typedef struct velo_spsc_queue velo_spsc_queue_t;

/**
 * @struct velo_spsc_queue_t
 * @brief A lock-free, single-producer single-consumer ring buffer.
 *
 * This structure implements an asynchronous bounded queue requiring no locks,
 * spinlocks, or mutexes. It is safe to use ONLY when exactly one
 * thread/coroutine writes (calls push) and exactly one thread/coroutine reads
 * (calls pop/is_empty).
 */
// head and tail sit on separate cache lines on purpose (false-sharing
// avoidance); the padding is the point.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
struct velo_spsc_queue {
    /** @brief Array of untyped pointers storing the queue elements. */
    void **ring_buffer;

    /** @brief Mask used for fast bitwise modulo operations (capacity - 1). */
    size_t capacity_mask;

    /**
     * @brief Index of the next element to be read.
     * Owned by the consumer. Aligned to prevent false sharing with tail.
     */
    _Alignas(VELO_CACHE_LINE_SIZE) atomic_size_t head;

    /**
     * @brief Index of the next element slot to be written.
     * Owned by the producer. Aligned to prevent false sharing with head.
     */
    _Alignas(VELO_CACHE_LINE_SIZE) atomic_size_t tail;
};

/**
 * @brief Allocates and initializes an SPSC queue instance.
 *
 * @param capacity The maximum element capacity. Must be a power of two
 * (e.g., 64, 512, 1024).
 * @return velo_spsc_queue_t* Pointer to the allocated queue, or NULL if
 *         capacity is invalid or malloc fails.
 *
 * @note This function performs dynamic memory allocation and should be called
 * during the initialization phase of your task scheduler system, not in the hot
 * loop. Defined out of line in spsc_queue.c.
 */
velo_spsc_queue_t *velo_spsc_init(size_t capacity);

/**
 * @brief Deallocates all resources associated with the SPSC queue.
 *
 * @param queue Pointer to the queue instance to destroy. Can safely be NULL.
 *
 * @warning Ensure that the queue is empty and neither the producer nor the
 * consumer are concurrently accessing it when this function is called.
 */
void velo_spsc_free(velo_spsc_queue_t *queue);

/**
 * @brief Pushes a data pointer into the queue (Lock-Free).
 *
 * This function inserts a data reference at the current tail pointer. It
 * utilizes `memory_order_release` to guarantee that all writes to the payload
 * memory structure are fully synchronized and visible to the consumer before
 * the tail index updates.
 *
 * @param queue Pointer to the target SPSC queue instance.
 * @param data  The pointer to the object/message to queue. Must not be NULL.
 * @return int  Returns 1 on successful push, or 0 if the queue is completely
 * full.
 *
 * @warning Thread-safety rule: Must only be invoked by the single producer
 * thread/task.
 */
static inline int
velo_spsc_push(velo_spsc_queue_t *queue, void *data)
{
    size_t current_tail =
        atomic_load_explicit(&queue->tail, memory_order_relaxed);
    size_t current_head =
        atomic_load_explicit(&queue->head, memory_order_acquire);

    // Check if queue is full
    if ((current_tail + 1 - current_head) > queue->capacity_mask) {
        return 0;
    }

    queue->ring_buffer[current_tail & queue->capacity_mask] = data;
    atomic_store_explicit(&queue->tail, current_tail + 1, memory_order_release);
    return 1;
}

/**
 * @brief Pops a data pointer from the queue (Lock-Free).
 *
 * This function extracts the next available message reference from the head of
 * the queue. It features `memory_order_acquire` semantics to enforce a hardware
 * barrier, ensuring the local core does not read the underlying message payload
 * until the producer's sequence write is structurally validated.
 *
 * @param queue Pointer to the target SPSC queue instance.
 * @return void* The pointer stored in the queue, or NULL if the queue is
 * completely empty.
 *
 * @warning Thread-safety rule: Must only be invoked by the single consumer
 * thread/task.
 */
static inline void *
velo_spsc_pop(velo_spsc_queue_t *queue)
{
    size_t current_head =
        atomic_load_explicit(&queue->head, memory_order_relaxed);
    size_t current_tail =
        atomic_load_explicit(&queue->tail, memory_order_acquire);

    // Check if queue is empty
    if (current_head == current_tail) {
        return NULL;
    }

    void *data = queue->ring_buffer[current_head & queue->capacity_mask];
    atomic_store_explicit(&queue->head, current_head + 1, memory_order_release);
    return data;
}

/**
 * @brief Checks if the queue is currently empty.
 *
 * Provides a lightweight, relaxed check of the queue status. This is ideal for
 * scheduler engines trying to quickly determine if a yielding task coroutine
 * should be skipped or reassessed.
 *
 * @param queue Pointer to the target SPSC queue instance.
 * @return int  Returns 1 if the queue has no items, or 0 if it contains
 * elements.
 *
 * @note Because this function uses relaxed atomic memory indexing, the result
 * is immediately accurate for the consumer, but might temporarily lag for the
 * producer.
 */
static inline int
velo_spsc_is_empty(velo_spsc_queue_t *queue)
{
    size_t current_head =
        atomic_load_explicit(&queue->head, memory_order_relaxed);
    size_t current_tail =
        atomic_load_explicit(&queue->tail, memory_order_relaxed);
    return current_head == current_tail;
}

#endif // VELO_SPSC_QUEUE_H
