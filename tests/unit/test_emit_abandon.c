/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_emit_abandon.c
 * @brief The Emit fini's ABANDON step (GI 7a review Blocker): a lang
 *        run's fini cannot JOIN the chan host (the TERMINATE only
 *        re-queues it for a later tick), yet the channel pool is freed
 *        immediately after — without abandon, the host's terminate
 *        drain and pending retries kept APPLYING queued sends against
 *        freed channels (an ASan heap-use-after-free on both backends,
 *        five sends into a Chan(1)). This test mirrors the exact fini
 *        sequence both backends emit — stub sends, then
 *        abandon -> terminate -> unregister -> release, then
 *        velo_chan_pool_free, then the host's late tick — and runs
 *        under asan_runtime_tier, the one gate that can see the class.
 */

#include <stdlib.h>

#include "velo/chan.h"
#include "velo/chan_host.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

static velo_scheduler_t *g_sched;

void
setUp(void)
{
    velo_scheduler_reset_ids();
    g_sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(g_sched);
    velo_worker_attach(g_sched);
}

void
tearDown(void)
{
    velo_scheduler_destroy(g_sched);
    g_sched = NULL;
}

void
test_abandoned_host_never_touches_a_freed_pool(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *ch = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(ch);
    velo_chan_set_limit(ch, 1); /* the bounded pressure case */

    velo_chan_host_t *host = calloc(1, sizeof *host);
    TEST_ASSERT_NOT_NULL(host);
    velo_chan_host_init(host, VELO_CHAN_HOST_TASK_TYPE);
    int host_id = velo_task_register(&host->header.base);
    TEST_ASSERT_TRUE(host_id > 0);
    host->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_sched, &host->header.base);
    /* The lang runs KEEP the creation reference until fini (a parked
     * task must be held by more than the ready queue) — mirror that. */

    /* Five events through the REAL stub, exactly as a C event loop
     * would deliver them (same thread = the local-send path); the
     * bounded chan can hold one, so the rest are the terminate drain's
     * problem — the messages sit queued when the fini runs. */
    velo_chan_host_emit_t env = {0};
    env.sender_id = host_id;
    env.host_id = host_id;
    env.chan = ch;
    env.bits = 7;
    env.ret_val = 1;
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_INT(1, velo_chan_host_emit_stub(&env));
    }

    /* THE FINI SEQUENCE, verbatim from both backends (one shape):
     * abandon -> terminate -> unregister -> release. */
    velo_chan_host_abandon(host);
    (void)velo_task_signal(host_id, VELO_TASK_SIGNAL_TERMINATE);
    velo_task_unregister(host_id);
    velo_task_release(&host->header.base);

    /* The pool dies BEFORE the host's next tick — the Blocker's exact
     * ordering. */
    velo_chan_pool_free(&pool);

    /* The late tick: the host wakes into its terminate path and drains
     * its mailbox. Abandoned, it must DISCARD every message without
     * dereferencing the (freed) channel — the run below is the ASan
     * assertion; a revert of the try_apply abandon guard makes it a
     * heap-use-after-free (review-measured). */
    velo_scheduler_run(g_sched);
    /* Reaching here without ASan aborting IS the assertion; the stub's
     * process aggregate must not have counted these (they were SENT
     * fine — the drops are the HOST's, post-abandon). */
    TEST_ASSERT_EQUAL_INT64(0, velo_chan_host_emit_dropped_i64());
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_abandoned_host_never_touches_a_freed_pool);
    return UNITY_END();
}
