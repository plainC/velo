/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_mailbox_consumer_reference.c
 * @brief The canonical mailbox-consumer reference task (and its driver).
 *
 * This is the citable, compiled, sanitiser-clean worked example referenced by
 * docs/mailbox-consumer.md. It shows the *only* sanctioned way for a task to
 * consume a stream of messages from its mailbox. The production gold standard
 * is src/velo/lib/ptrie_writer.c; this file is the minimal stand-alone version
 * that additionally demonstrates message_type end-of-stream framing.
 *
 * The contract it embodies (see the doc for the rationale of each point):
 *   1. Be a messaging-tier task (velo_messaging_task_header_t); reach the
 *      mailbox only through velo_task_mailbox_of.
 *   2. Use the public mailbox API: velo_task_mailbox_is_empty / _peek /
 *      _pop_discard — never poke mbox->head/tail/storage/mask.
 *   3. Drain the whole mailbox on every entry and every exit path (TERMINATING
 *      included): each envelope is heap-owned by the task and must be freed.
 *   4. Copy payloads OUT (memcpy) before discarding the envelope. Never retain
 * a pointer into envelope memory across pop_discard / free / a yield.
 *   5. Frame protocol events (data vs end-of-stream) by message_type, not by
 *      payload structure.
 *   6. Park with VELO_TASK_BLOCK_RECEIVE when drained; the runtime re-queues
 * the task onto its home scheduler when the next message lands (no manual
 *      wakeup).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/macros.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/types.h"

#include "unity.h"

/* Application message protocol: a stream of signed integers terminated by an
 * explicit end-of-stream marker. Framed by message_type. */
enum {
    REF_MSG_DATA = 1, /* payload: one int64_t to accumulate */
    REF_MSG_EOF = 2,  /* no payload: the producer is done    */
};

#define REF_TASK_TYPE 42

/* Concrete consumer task: a messaging-tier header (so it owns a mailbox) plus
 * the accumulated state. The header MUST be the first member. */
typedef struct {
    velo_messaging_task_header_t header;
    int64_t sum;       /* running total of all REF_MSG_DATA values */
    uint32_t received; /* number of data messages applied          */
    bool eof;          /* an end-of-stream marker has been consumed */
} ref_consumer_t;

/*
 * The canonical consume loop. Re-entrant from the top (no resume label): every
 * entry drains the mailbox, applies each message by type, then parks.
 */
static velo_task_status_t
ref_consumer_run(velo_task_header_t *self)
{
    ref_consumer_t *c = VELO_CONTAINER_OF(self, ref_consumer_t, header.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);

    /* (3) Drain on every entry and every path, shutdown included. */
    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);

        /* (5) Frame by message_type, not by payload shape. */
        switch (env->message_type) {
        case REF_MSG_DATA:
            /* (4) Copy the payload OUT before the envelope is discarded; never
             * alias envelope memory past pop_discard/free. */
            if (env->payload_size >= sizeof(int64_t)) {
                int64_t value;
                memcpy(&value, env->payload, sizeof(value));
                c->sum += value;
                c->received++;
            }
            break;
        case REF_MSG_EOF:
            c->eof = true;
            break;
        default:
            /* Unknown type: ignore (a stricter protocol could RAISE here). */
            break;
        }

        /* (2) Public API: advance past the consumed slot, then free the
         * envelope the pipeline handed us. */
        velo_task_mailbox_pop_discard(mbox);
        free(env);
    }

    /* External termination: we have drained, so exit cleanly. */
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }

    /* (6) Park until the next message arrives. Even after EOF we park and let
     * the owner reclaim us, rather than returning SUCCESS (which would have the
     * scheduler destroy the task — fine only for a heap task that has published
     * its result; see docs/mailbox-consumer.md). */
    VELO_TASK_BLOCK_RECEIVE(self);
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Drives the reference consumer end to end on a single owner scheduler, exactly
 * as ptrie_writer is driven: queue it, run a slice to park it, then deliver
 * messages with velo_task_send and run a slice per delivery (the local hand-off
 * wakes the parked task). */
void
test_mailbox_consumer_reference(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner); /* this thread owns it: tl scheduler id set */

    ref_consumer_t consumer;
    velo_messaging_task_header_init(&consumer.header, REF_TASK_TYPE,
                                    ref_consumer_run);
    consumer.sum = 0;
    consumer.received = 0;
    consumer.eof = false;

    int id = velo_task_register(&consumer.header.base);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(owner, &consumer.header.base);

    /* First slice parks the consumer in BLOCKED_RECEIVE (mailbox empty). */
    velo_scheduler_as_coroutine_run(&owner->header);

    const int64_t values[] = {10, 20, 30, 40};
    int64_t expected = 0;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        expected += values[i];
        TEST_ASSERT_TRUE(
            velo_task_send(0, id, REF_MSG_DATA, &values[i], sizeof(values[i])));
        /* Delivery woke the parked task; this slice drains and re-parks it. */
        velo_scheduler_as_coroutine_run(&owner->header);
    }

    TEST_ASSERT_EQUAL_INT(4, consumer.received);
    TEST_ASSERT_EQUAL_INT64(expected, consumer.sum);
    TEST_ASSERT_FALSE(consumer.eof);

    /* End-of-stream marker (zero-length payload; pass a valid pointer). */
    char eof_marker = 0;
    TEST_ASSERT_TRUE(velo_task_send(0, id, REF_MSG_EOF, &eof_marker, 0));
    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_TRUE(consumer.eof);
    TEST_ASSERT_EQUAL_INT64(expected, consumer.sum); /* unchanged by EOF */

    /* Teardown: the consumer is caller-owned stack memory parked off every
     * queue, so reclaim it directly (unregister, free its mailbox, drop the
     * scheduler) — the same shape as the ptrie_writer test. */
    velo_task_unregister(id);
    velo_task_mailbox_drain(&consumer.header.mailbox);
    velo_task_mailbox_destroy(&consumer.header.mailbox);
    velo_scheduler_destroy(owner);
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_mailbox_consumer_reference);

    return UNITY_END();
}
