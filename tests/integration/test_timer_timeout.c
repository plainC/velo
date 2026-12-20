/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_timer_timeout.c
 * @brief Integration tests for #15 Phase 2: timeouts on receive and io_wait,
 * the timed_out flag, and eager cancellation of the losing wait.
 *
 * These drive a single owner scheduler directly (queue, run a slice to park the
 * task, then fire the rival source) so the timeout/cancel races are exercised
 * deterministically without real sleeping:
 *  - velo_task_receive_timeout: a message wins (timer cancelled) vs the timer
 *    fires (timed_out set);
 *  - VELO_TASK_IO_WAIT_TIMEOUT: the fd wins (timer cancelled) vs the
 * timer fires (fd waiter cancelled);
 *  - terminating a task parked on a timer cancels that timer (no stale
 * re-wake).
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"
#include "velo/types.h"

#include "unity.h"

#define FAR_FUTURE_NS (2ull * 1000ull * 1000ull * 1000ull) /* 2 s */

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* receive-with-timeout consumer (messaging tier) */
/* ========================================================================== */

VELO_TASK_STATES_2(RCV_WAIT, RCV_WOKE);

typedef struct {
    velo_messaging_task_header_t header;
    uint32_t timeout_ms;
    int resumed;
    int timed_out;
    int got_msg;
} rcv_t;

static velo_task_status_t
rcv_run(velo_task_header_t *self)
{
    rcv_t *t = VELO_CONTAINER_OF(self, rcv_t, header.base);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, RCV_WAIT, RCV_WOKE);

RCV_WAIT_label:
    self->user_state = RCV_WOKE;
    return velo_task_receive_timeout(self, t->timeout_ms);

RCV_WOKE_label:
    t->resumed++;
    if (velo_task_timed_out(self)) {
        t->timed_out = 1;
    } else {
        velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);
        if (mbox && !velo_task_mailbox_is_empty(mbox)) {
            /* The canonical consumer frees the envelope it pops
             * (docs/mailbox-consumer.md): pop_discard alone drops the
             * POINTER off the ring and orphans the allocation — the 152 B
             * leak the ASan runtime tier measured on this very case. */
            free(velo_task_mailbox_peek(mbox));
            velo_task_mailbox_pop_discard(mbox);
            t->got_msg = 1;
        }
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static void
rcv_init(rcv_t *t, uint32_t timeout_ms)
{
    velo_messaging_task_header_init(&t->header, 40, rcv_run);
    t->header.base.sched_state = VELO_TASK_STATUS_READY;
    t->timeout_ms = timeout_ms;
    t->resumed = 0;
    t->timed_out = 0;
    t->got_msg = 0;
}

void
test_receive_timeout_fires_when_no_message(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    rcv_t c;
    rcv_init(&c, 1000);
    int id = velo_task_register(&c.header.base);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(owner, &c.header.base);

    /* First slice parks it in BLOCKED_RECEIVE with a timer armed. */
    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* Fire the timer (deadline reached): wakes the task with timed_out set. */
    velo_scheduler_timer_drain(owner, velo_clock_now_ns() + FAR_FUTURE_NS);
    velo_scheduler_as_coroutine_run(&owner->header);

    TEST_ASSERT_EQUAL_INT(1, c.resumed);
    TEST_ASSERT_EQUAL_INT(1, c.timed_out);
    TEST_ASSERT_EQUAL_INT(0, c.got_msg);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_task_unregister(id);
    velo_task_mailbox_drain(&c.header.mailbox);
    velo_task_mailbox_destroy(&c.header.mailbox);
    velo_scheduler_destroy(owner);
}

void
test_receive_timeout_message_wins_and_cancels_timer(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    rcv_t c;
    rcv_init(&c, 1000);
    int id = velo_task_register(&c.header.base);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(owner, &c.header.base);

    velo_scheduler_as_coroutine_run(&owner->header); /* park */
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* A local delivery wakes the parked task AND cancels its timer. */
    int64_t value = 42;
    TEST_ASSERT_TRUE(velo_task_send(0, id, 7, &value, sizeof(value)));
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner)); /* timer cancelled */

    velo_scheduler_as_coroutine_run(&owner->header); /* resume + drain */
    TEST_ASSERT_EQUAL_INT(1, c.resumed);
    TEST_ASSERT_EQUAL_INT(0, c.timed_out);
    TEST_ASSERT_EQUAL_INT(1, c.got_msg);

    velo_task_unregister(id);
    velo_task_mailbox_drain(&c.header.mailbox);
    velo_task_mailbox_destroy(&c.header.mailbox);
    velo_scheduler_destroy(owner);
}

/* ========================================================================== */
/* terminate cancels a parked task's timer (no stale re-wake) */
/* ========================================================================== */

VELO_TASK_STATES_1(SLP_WAIT);

typedef struct {
    velo_task_header_t header;
    int ran_terminate;
} slp_t;

static velo_task_status_t
slp_run(velo_task_header_t *self)
{
    slp_t *t = VELO_CONTAINER_OF(self, slp_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_1(self, SLP_WAIT);

SLP_WAIT_label:
    self->user_state = SLP_WAIT;
    return velo_task_sleep_ms(self, 100000); /* long sleep */

terminate:
    t->ran_terminate = 1;
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_terminate_cancels_parked_timer(void)
{
    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    slp_t t;
    velo_task_header_init(&t.header, 41, slp_run);
    t.header.sched_state = VELO_TASK_STATUS_READY;
    t.ran_terminate = 0;
    int id = velo_task_register(&t.header);
    TEST_ASSERT_TRUE(id > 0);
    velo_scheduler_queue_task(owner, &t.header);

    velo_scheduler_as_coroutine_run(&owner->header); /* parks on the sleep */
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* Terminating the parked task must cancel its timer so it cannot re-wake
     * the task after it has run its terminate path. */
    TEST_ASSERT_TRUE(velo_task_signal(id, VELO_TASK_SIGNAL_TERMINATE));
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_scheduler_as_coroutine_run(&owner->header); /* runs terminate path */
    TEST_ASSERT_EQUAL_INT(1, t.ran_terminate);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_task_unregister(id);
    velo_scheduler_destroy(owner);
}

/* ========================================================================== */
/* io_wait-with-timeout (both platforms: velo_ipc_pair fixture, gitea #129 S2)
 */
/* ========================================================================== */

VELO_TASK_STATES_2(IOT_WAIT, IOT_WOKE);

typedef struct {
    velo_task_header_t header;
    int fd;
    uint32_t timeout_ms;
    int resumed;
    int timed_out;
    long nread;
    char buf[32];
} iot_t;

static velo_task_status_t
iot_run(velo_task_header_t *self)
{
    iot_t *t = VELO_CONTAINER_OF(self, iot_t, header);

    static const velo_task_io_t iot_io[] = {{"fd", VELO_IO_READ}};
    VELO_TASK_INFO(0, 1, 0, "io-timeout", "Test fd wait with timeout",
                   .io = iot_io, .io_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, IOT_WAIT, IOT_WOKE);

IOT_WAIT_label:
    self->user_state = IOT_WOKE;
    return VELO_TASK_IO_WAIT_TIMEOUT(self, t->fd, VELO_IO_READ, t->timeout_ms);

IOT_WOKE_label:
    t->resumed++;
    if (velo_task_timed_out(self)) {
        t->timed_out = 1;
    } else {
        uint32_t got = 0;
        t->nread = velo_ipc_read(t->fd, t->buf, (uint32_t)(sizeof(t->buf) - 1),
                                 &got) == 0
                       ? (long)got
                       : -1;
    }
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static void
iot_init(iot_t *t, int fd, uint32_t timeout_ms)
{
    velo_task_header_init(&t->header, 42, iot_run);
    t->header.sched_state = VELO_TASK_STATUS_READY;
    t->fd = fd;
    t->timeout_ms = timeout_ms;
    t->resumed = 0;
    t->timed_out = 0;
    t->nread = 0;
}

void
test_io_wait_timeout_fires_and_cancels_waiter(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    iot_t t;
    iot_init(&t, sv[0], 1000); /* sv[0] never written */
    velo_scheduler_queue_task(owner, &t.header);

    velo_scheduler_as_coroutine_run(
        &owner->header); /* park: io waiter + timer */
    TEST_ASSERT_TRUE(velo_scheduler_has_io(owner));
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* Fire the timer: wakes with timed_out set AND cancels the fd waiter. */
    velo_scheduler_timer_drain(owner, velo_clock_now_ns() + FAR_FUTURE_NS);
    TEST_ASSERT_FALSE(velo_scheduler_has_io(owner));
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner));

    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_EQUAL_INT(1, t.resumed);
    TEST_ASSERT_EQUAL_INT(1, t.timed_out);

    velo_scheduler_destroy(owner);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

void
test_io_wait_timeout_fd_wins_and_cancels_timer(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    /* make sv[0] readable */
    uint32_t wrote = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(sv[1], "hi", 2, &wrote));
    TEST_ASSERT_EQUAL_UINT32(2, wrote);

    velo_scheduler_t *owner = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(owner);
    velo_worker_attach(owner);

    iot_t t;
    iot_init(&t, sv[0], 1000);
    velo_scheduler_queue_task(owner, &t.header);

    velo_scheduler_as_coroutine_run(
        &owner->header); /* park: io waiter + timer */
    TEST_ASSERT_TRUE(velo_scheduler_has_io(owner));
    TEST_ASSERT_TRUE(velo_scheduler_has_timers(owner));

    /* The fd is ready: poll wakes the task AND cancels its timer. */
    velo_scheduler_io_poll(owner, 0);
    TEST_ASSERT_FALSE(velo_scheduler_has_timers(owner)); /* timer cancelled */
    TEST_ASSERT_FALSE(velo_scheduler_has_io(owner));

    velo_scheduler_as_coroutine_run(&owner->header);
    TEST_ASSERT_EQUAL_INT(1, t.resumed);
    TEST_ASSERT_EQUAL_INT(0, t.timed_out);
    TEST_ASSERT_EQUAL_INT(2, t.nread);

    velo_scheduler_destroy(owner);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_receive_timeout_fires_when_no_message);
    RUN_TEST(test_receive_timeout_message_wins_and_cancels_timer);
    RUN_TEST(test_terminate_cancels_parked_timer);
    RUN_TEST(test_io_wait_timeout_fires_and_cancels_waiter);
    RUN_TEST(test_io_wait_timeout_fd_wins_and_cancels_timer);
    return UNITY_END();
}
