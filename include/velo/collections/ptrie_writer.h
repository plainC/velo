/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ptrie_writer.h
 * @brief Owner-scheduler write routing for a @ref velo_ptrie_t.
 *
 * The trie is single-writer: only one thread may call @ref velo_ptrie_insert at
 * a time. This module removes that burden from callers by funnelling writes to
 * a dedicated owner task. Any thread submits a key/value via
 * @ref velo_ptrie_writer_submit; the message is routed over the normal Velo
 * pipeline to the writer task, which runs on the trie's owner scheduler and
 * applies the inserts one at a time. Reads stay lock-free from any thread.
 *
 * ### Wiring
 * @code
 * velo_ptrie_writer_t writer;
 * velo_ptrie_writer_init(&writer, trie);
 * int wid = velo_task_register(&writer.header.base); // routable task id
 * velo_scheduler_queue_task(owner_scheduler, &writer.header.base);
 * // From any thread (with its scheduler attached):
 * velo_ptrie_writer_submit(my_task_id, wid, key, value);
 * @endcode
 *
 * Defined in its own header so the core trie (@ref ptrie.h) stays free of the
 * task/pipeline dependency.
 */
#ifndef VELO_COLLECTIONS_PTRIE_WRITER_H
#define VELO_COLLECTIONS_PTRIE_WRITER_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/collections/ptrie.h"
#include "velo/task.h"

/** @brief Task discriminator stamped into the writer's @c header.type. */
#define VELO_PTRIE_WRITER_TASK_TYPE 0x57 /* 'W' */

/** @brief Message-type tag carried by an insert request envelope. */
#define VELO_PTRIE_WRITE_MSG_TYPE 0x5701

/**
 * @struct velo_ptrie_write_msg_t
 * @brief Payload of one insert request (fits the pipeline payload block).
 */
typedef struct {
    uint64_t key;
    uintptr_t value;
} velo_ptrie_write_msg_t;

/**
 * @struct velo_ptrie_writer_t
 * @brief Embeddable owner task that serialises writes to one trie.
 *
 * Embeds @ref velo_messaging_task_header_t first (the messaging tier, so the
 * writer owns a mailbox) so the scheduler can drive it polymorphically. It
 * parks in @ref VELO_TASK_STATUS_BLOCKED_RECEIVE and wakes to drain its mailbox
 * whenever an insert request arrives.
 *
 * @warning The writer is caller-owned storage that lives outside the task
 *          refcount lifetime. It must be parked (drained, not in any ready
 *          queue) before its owning scheduler is destroyed — otherwise the
 *          scheduler's teardown would drop the task's last reference and free
 *          caller memory. In practice it parks itself after every drain, so
 *          stop submitting and run the scheduler idle before destroying it.
 */
typedef struct {
    velo_messaging_task_header_t header; /* MUST be first member */
    velo_ptrie_t *trie;                  /* trie this writer owns */
} velo_ptrie_writer_t;

_Static_assert(sizeof(velo_ptrie_write_msg_t) <= VELO_CONFIG_PAYLOAD_MAX,
               "ptrie write message must fit the pipeline payload block");

/**
 * @brief Initialises (does not allocate) a writer task bound to @p trie.
 *
 * Sets up the embedded task header and its mailbox. The caller owns @p writer's
 * storage; register it with @ref velo_task_register and queue it on the owning
 * scheduler to begin serving writes.
 *
 * @param writer Writer task to initialise. No-op if NULL.
 * @param trie   Trie that submitted writes are applied to.
 */
void velo_ptrie_writer_init(velo_ptrie_writer_t *writer, velo_ptrie_t *trie);

/**
 * @brief Submits an insert request to a trie's writer task from any thread.
 *
 * Routes a @p key / @p value pair to the writer over the Velo pipeline (a local
 * mailbox hand-off if the writer lives on the calling thread, otherwise the
 * cross-core SPSC bus). The insert is applied later, on the owner scheduler.
 *
 * @param sender_id      Task id of the submitter (stamped into the envelope).
 * @param writer_task_id Routable id returned by @ref velo_task_register for the
 *                       writer.
 * @param key            64-bit key to insert.
 * @param value          Opaque value word.
 * @return true if the request was enqueued; false if the destination queue is
 *         full (retry after a pause) or the target is unknown.
 */
bool velo_ptrie_writer_submit(int sender_id, int writer_task_id, uint64_t key,
                              uintptr_t value);

#endif /* VELO_COLLECTIONS_PTRIE_WRITER_H */
