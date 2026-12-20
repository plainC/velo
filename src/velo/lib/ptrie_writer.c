/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/collections/ptrie_writer.h"

#include <stdlib.h>
#include <string.h>

#include "velo/macros.h"
#include "velo/mailbox.h"
#include "velo/task_pipeline.h"

/* Drain every queued insert request and apply it to the trie, then park until
 * the next request arrives. Running only on the owner scheduler, this is the
 * trie's single writer, so callers never have to serialise writes themselves.
 */
static velo_task_status_t
velo_ptrie_writer_run(velo_task_header_t *self)
{
    velo_ptrie_writer_t *writer =
        VELO_CONTAINER_OF(self, velo_ptrie_writer_t, header.base);

    /* Drain on every path, including TERMINATING: the envelopes are heap-owned
     * by this task and must be freed even when shutting down. */
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);
    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
        if (env->message_type == VELO_PTRIE_WRITE_MSG_TYPE &&
            env->payload_size >= sizeof(velo_ptrie_write_msg_t)) {
            velo_ptrie_write_msg_t msg;
            memcpy(&msg, env->payload, sizeof(msg));
            velo_ptrie_insert(writer->trie, msg.key, msg.value);
        }
        velo_task_mailbox_pop_discard(mbox);
        free(env);
    }

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    VELO_TASK_BLOCK_RECEIVE(self);
}

void
velo_ptrie_writer_init(velo_ptrie_writer_t *writer, velo_ptrie_t *trie)
{
    if (!writer) {
        return;
    }
    velo_messaging_task_header_init(
        &writer->header, VELO_PTRIE_WRITER_TASK_TYPE, velo_ptrie_writer_run);
    writer->trie = trie;
}

bool
velo_ptrie_writer_submit(int sender_id, int writer_task_id, uint64_t key,
                         uintptr_t value)
{
    velo_ptrie_write_msg_t msg = {.key = key, .value = value};
    return velo_task_send(sender_id, writer_task_id, VELO_PTRIE_WRITE_MSG_TYPE,
                          &msg, sizeof(msg));
}
