/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cpu_affinity.c
 * @brief A bound scheduler really runs on its CPU; `off` makes no affinity
 *        call; a narrowed mask bounds the placement (gitea #677).
 *
 * Each scheduler runs a probe task that reads the CPU it is on across many
 * yields of the OS thread. Skips on a box too small to prove anything, or one
 * whose topology cannot be read.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/prctl.h>
#include <unistd.h>
#endif

#include "velo/core/cpu_topology.h"
#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/io.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/timer.h"

#include "unity.h"

#define MAX_PROBES 4u
#define PROBE_SLICES 2000u

typedef struct {
    velo_task_header_t header;
    uint32_t slices;
    int32_t want;
    uint32_t wrong;
    atomic_bool ran;
} probe_t;

static probe_t g_probe[MAX_PROBES];
static velo_cpu_topology_t g_topo;

static velo_task_status_t
probe_run(velo_task_header_t *self)
{
    probe_t *p = VELO_CONTAINER_OF(self, probe_t, header);
    if (p->want != VELO_ENGINE_CPU_NONE &&
        velo_thread_current_cpu() != p->want) {
        p->wrong++;
    }
    velo_thread_yield();
    if (++p->slices < PROBE_SLICES) {
        return VELO_TASK_STATUS_YIELD;
    }
    atomic_store(&p->ran, true);
    return VELO_TASK_STATUS_SUCCESS;
}

static void
probe_init(probe_t *p, int32_t want)
{
    memset(p, 0, sizeof *p);
    velo_task_header_init(&p->header, 'p', probe_run);
    p->want = want;
}

static void *
engine_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    return NULL;
}

/* One scheduler per CPU of `cpus` (NULL: unbound), each with a probe. */
static void
run_probes(uint32_t n, const int32_t *cpus)
{
    velo_scheduler_t *sch[MAX_PROBES];
    velo_engine_t *eng[MAX_PROBES];
    velo_thread_t th[MAX_PROBES];

    for (uint32_t i = 0; i < n; i++) {
        sch[i] = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(sch[i]);
        velo_worker_attach(sch[i]);
    }
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(velo_scheduler_set_cluster_size(sch[i], n));
    }
    velo_worker_unbind();
    for (uint32_t i = 0; i < n; i++) {
        eng[i] = velo_engine_create(sch[i], n, i);
        TEST_ASSERT_NOT_NULL(eng[i]);
        velo_engine_set_steal_domain(eng[i], 0);
        if (cpus != NULL) {
            velo_engine_set_cpu(eng[i], cpus[i]);
        }
        probe_init(&g_probe[i], cpus != NULL ? cpus[i] : VELO_ENGINE_CPU_NONE);
        velo_scheduler_queue_task(sch[i], &g_probe[i].header);
    }
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[i], engine_thread, eng[i]));
    }
    for (uint32_t i = 0; i < n; i++) {
        while (!atomic_load(&g_probe[i].ran)) {
            velo_thread_sleep_ns(100000);
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        velo_engine_request_shutdown(eng[i]);
    }
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
        velo_engine_destroy(eng[i]);
        velo_scheduler_destroy(sch[i]);
    }
}

/* The usable count, or 0 when the box cannot prove a binding: that takes two
 * CPUs and a readable topology. */
static uint32_t
usable_or_skip(void)
{
    if (!velo_cpu_topology_read(&g_topo) || g_topo.count < 2) {
        return 0;
    }
    return g_topo.count;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    velo_cpu_affinity_set(VELO_CPU_AFFINITY_OFF);
}

void
tearDown(void)
{
    velo_cpu_affinity_set(VELO_CPU_AFFINITY_OFF);
}

void
test_off_makes_no_affinity_call(void)
{
    uint64_t before = velo_thread_bind_calls();
    int32_t *cpus = velo_cpu_affinity_assign(2);
    TEST_ASSERT_NULL(cpus);
    run_probes(2, cpus);
    TEST_ASSERT_EQUAL_UINT64(before, velo_thread_bind_calls());
}

static void
assert_policy_binds(velo_cpu_affinity_t policy)
{
    uint32_t usable = usable_or_skip();
    if (usable == 0) {
        TEST_IGNORE_MESSAGE("needs 2 CPUs and a readable topology");
    }
    uint32_t n = usable < MAX_PROBES ? usable : MAX_PROBES;
    velo_cpu_affinity_set(policy);
    int32_t *cpus = velo_cpu_affinity_assign(n);
    TEST_ASSERT_NOT_NULL(cpus);
    uint64_t before = velo_thread_bind_calls();
    run_probes(n, cpus);
    TEST_ASSERT_EQUAL_UINT64(before + n, velo_thread_bind_calls());
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(0u, g_probe[i].wrong,
                                         "a scheduler ran off its CPU");
        for (uint32_t j = 0; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL(cpus[j], cpus[i]);
        }
    }
    free(cpus);
}

void
test_compact_binds_each_scheduler(void)
{
    assert_policy_binds(VELO_CPU_AFFINITY_COMPACT);
}

void
test_spread_binds_each_scheduler(void)
{
    assert_policy_binds(VELO_CPU_AFFINITY_SPREAD);
}

/* An explicit list binds scheduler i to list[i], in the order written (not
 * the order of the topology), and the schedulers really run there. */
void
test_a_list_binds_each_scheduler_to_its_cpu(void)
{
    uint32_t usable = usable_or_skip();
    if (usable == 0) {
        TEST_IGNORE_MESSAGE("needs 2 CPUs and a readable topology");
    }
    uint32_t n = usable < MAX_PROBES ? usable : MAX_PROBES;
    /* The usable CPUs from the highest down: no policy's order. */
    char spec[64] = "";
    size_t used = 0;
    for (uint32_t i = 0; i < n; i++) {
        used += (size_t)snprintf(spec + used, sizeof spec - used,
                                 i == 0 ? "%u" : ",%u",
                                 g_topo.cpus[usable - 1 - i].cpu);
    }
    TEST_ASSERT_TRUE(velo_cpu_affinity_set_spec(spec));
    int32_t *cpus = velo_cpu_affinity_assign(n);
    TEST_ASSERT_NOT_NULL(cpus);
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT32((int32_t)g_topo.cpus[usable - 1 - i].cpu,
                                cpus[i]);
    }
    uint64_t before = velo_thread_bind_calls();
    run_probes(n, cpus);
    TEST_ASSERT_EQUAL_UINT64(before + n, velo_thread_bind_calls());
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(0u, g_probe[i].wrong,
                                         "a scheduler ran off its CPU");
    }
    free(cpus);
}

/* More schedulers than listed CPUs: the rest stay unpinned. Fewer: the
 * extra CPUs go unused. Either way the assignment is the list's prefix. */
void
test_a_list_of_another_length_than_the_schedulers(void)
{
    uint32_t usable = usable_or_skip();
    if (usable == 0) {
        TEST_IGNORE_MESSAGE("needs 2 CPUs and a readable topology");
    }
    char spec[32];
    (void)snprintf(spec, sizeof spec, "%u", g_topo.cpus[usable - 1].cpu);
    TEST_ASSERT_TRUE(velo_cpu_affinity_set_spec(spec));
    int32_t *cpus = velo_cpu_affinity_assign(3);
    TEST_ASSERT_NOT_NULL(cpus);
    TEST_ASSERT_EQUAL_INT32((int32_t)g_topo.cpus[usable - 1].cpu, cpus[0]);
    TEST_ASSERT_EQUAL_INT32(VELO_ENGINE_CPU_NONE, cpus[1]);
    TEST_ASSERT_EQUAL_INT32(VELO_ENGINE_CPU_NONE, cpus[2]);
    free(cpus);

    (void)snprintf(spec, sizeof spec, "%u,%u", g_topo.cpus[usable - 1].cpu,
                   g_topo.cpus[0].cpu);
    TEST_ASSERT_TRUE(velo_cpu_affinity_set_spec(spec));
    cpus = velo_cpu_affinity_assign(1);
    TEST_ASSERT_NOT_NULL(cpus);
    TEST_ASSERT_EQUAL_INT32((int32_t)g_topo.cpus[usable - 1].cpu, cpus[0]);
    free(cpus);
}

/* Core 0 of a lang run is the caller's own thread: it binds for the run, and
 * the caller gets its mask back. */
void
test_lang_cluster_binds_the_callers_thread_for_the_run(void)
{
    uint32_t usable = usable_or_skip();
    if (usable == 0) {
        TEST_IGNORE_MESSAGE("needs 2 CPUs and a readable topology");
    }
    velo_cpu_affinity_set(VELO_CPU_AFFINITY_COMPACT);
    int32_t *cpus = velo_cpu_affinity_assign(2);
    TEST_ASSERT_NOT_NULL(cpus);

    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 2, 0));
    TEST_ASSERT_EQUAL_INT32(cpus[0], cluster.engines[0]->bind_cpu);
    TEST_ASSERT_EQUAL_INT32(cpus[1], cluster.engines[1]->bind_cpu);
    velo_worker_attach(core0);
    probe_init(&g_probe[0], cpus[0]);
    velo_scheduler_queue_task(core0, &g_probe[0].header);
    velo_engine_run(cluster.engines[0]);
    TEST_ASSERT_TRUE(atomic_load(&g_probe[0].ran));
    TEST_ASSERT_EQUAL_UINT32(0u, g_probe[0].wrong);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);

#if defined(__linux__) /* Windows reads the process mask, which never moved */
    uint32_t after[VELO_CPU_TOPOLOGY_MAX];
    TEST_ASSERT_EQUAL_UINT32(
        usable, velo_thread_usable_cpus(after, VELO_CPU_TOPOLOGY_MAX));
#endif
    free(cpus);
}

#if defined(__linux__)
#define HOST_SLACK 50000

static int g_slack_seen;

static int
current_slack(void)
{
    return prctl(PR_GET_TIMERSLACK, 0, 0, 0, 0);
}

static velo_task_status_t
slack_probe_run(velo_task_header_t *self)
{
    (void)self;
    g_slack_seen = current_slack();
    return VELO_TASK_STATUS_SUCCESS;
}

/* Reads the slack after one timer wait. */
static velo_task_status_t
slack_sleeper_run(velo_task_header_t *self)
{
    if (self->user_state == 0) {
        self->user_state = 1;
        return velo_task_sleep_ms(self, 20);
    }
    g_slack_seen = current_slack();
    return VELO_TASK_STATUS_SUCCESS;
}

/* One engine on the caller's thread, one task on it. `tick` drives it the way a
 * host does, without velo_engine_run. */
static void
run_one_task(velo_task_run_fn_t run, bool tick)
{
    TEST_ASSERT_EQUAL_INT(0,
                          prctl(PR_SET_TIMERSLACK, (long)HOST_SLACK, 0, 0, 0));
    g_slack_seen = 0;

    velo_scheduler_t *sch = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sch);
    velo_worker_attach(sch);
    velo_engine_t *eng = velo_engine_create(sch, 1, 0);
    TEST_ASSERT_NOT_NULL(eng);
    static velo_task_header_t task;
    velo_task_header_init(&task, 's', run);
    velo_scheduler_queue_task(sch, &task);
    if (tick) {
        while (velo_engine_tick(eng) != VELO_ENGINE_IDLE) {
        }
    } else {
        velo_engine_run(eng);
    }
    velo_engine_destroy(eng);
    velo_scheduler_destroy(sch);
}

/* A bounded wait runs on 1 ns of timer slack; the caller's thread, which
 * outlives the run, gets its own value back. */
void
test_a_wait_lends_the_thread_a_short_timer_slack(void)
{
    run_one_task(slack_sleeper_run, false);
    TEST_ASSERT_EQUAL_INT(1, g_slack_seen);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, current_slack());
}

/* The slack is two system calls each way: a run that never waits owes none. */
void
test_a_run_that_never_waits_leaves_the_slack_alone(void)
{
    run_one_task(slack_probe_run, false);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, g_slack_seen);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, current_slack());
}

/* Nothing gives a slack back to a host that ticks by hand. */
void
test_a_tick_outside_a_run_lends_nothing(void)
{
    run_one_task(slack_sleeper_run, true);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, g_slack_seen);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, current_slack());
}

static int g_slack_pipe[2];
static velo_thread_t g_slack_writer;
static int g_slack_written;

static void *
slack_pipe_writer(void *arg)
{
    (void)arg;
    velo_thread_sleep_ns(20000000u);
    char byte = 'x';
    g_slack_written = (int)write(g_slack_pipe[1], &byte, 1);
    return NULL;
}

/* Reads the slack after one fd wait; a lone engine has no ladder before it. The
 * writer starts here so its delay outlasts the wait's first non-blocking poll.
 */
static velo_task_status_t
slack_fd_waiter_run(velo_task_header_t *self)
{
    if (self->user_state == 0) {
        self->user_state = 1;
        if (velo_thread_spawn(&g_slack_writer, slack_pipe_writer, NULL) != 0) {
            return VELO_TASK_STATUS_FAILURE;
        }
        return velo__io_wait(self, g_slack_pipe[0], VELO_IO_READ);
    }
    g_slack_seen = current_slack();
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_a_blocking_poll_runs_on_the_short_slack(void)
{
    TEST_ASSERT_EQUAL_INT(0, pipe(g_slack_pipe));
    run_one_task(slack_fd_waiter_run, false);
    velo_thread_join(&g_slack_writer);
    TEST_ASSERT_EQUAL_INT(1, g_slack_written);
    close(g_slack_pipe[0]);
    close(g_slack_pipe[1]);
    TEST_ASSERT_EQUAL_INT(1, g_slack_seen);
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, current_slack());
}

#define PEER_PROBES 256u
#define PEER_PROBE_GAP_MS 5u

static velo_scheduler_t *g_peer;
static velo_task_header_t g_peer_probe[PEER_PROBES];
static atomic_int g_peer_slack;

/* Counted only on the peer: core 0 has lent by the time it could steal this. */
static velo_task_status_t
peer_probe_run(velo_task_header_t *self)
{
    (void)self;
    if (velo_scheduler_self() == g_peer) {
        atomic_store(&g_peer_slack, current_slack());
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* Core 1 has no timer and no fd: only its nap can lend. No clock says when it
 * reaches one, so core 0 keeps handing it probes until one sees the short slack
 * or the probes run out. */
static velo_task_status_t
slack_hand_over_run(velo_task_header_t *self)
{
    uint32_t sent = (uint32_t)self->user_state;
    if (sent == PEER_PROBES || atomic_load(&g_peer_slack) == 1) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    velo_task_header_init(&g_peer_probe[sent], 'n', peer_probe_run);
    velo_scheduler_queue_task(g_peer, &g_peer_probe[sent]);
    self->user_state = sent + 1;
    return velo_task_sleep_ms(self, PEER_PROBE_GAP_MS);
}

void
test_a_peers_nap_runs_on_the_short_slack(void)
{
    TEST_ASSERT_EQUAL_INT(0,
                          prctl(PR_SET_TIMERSLACK, (long)HOST_SLACK, 0, 0, 0));
    atomic_store(&g_peer_slack, 0);
    velo_scheduler_t *core0 = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(core0);
    velo_lang_cluster_t cluster;
    TEST_ASSERT_TRUE(velo_lang_cluster_boot(&cluster, core0, 2, 0));
    velo_worker_attach(core0);
    g_peer = cluster.scheds[1];
    static velo_task_header_t task;
    velo_task_header_init(&task, 'h', slack_hand_over_run);
    velo_scheduler_queue_task(core0, &task);
    velo_engine_run(cluster.engines[0]);
    velo_lang_cluster_shutdown_join(&cluster);
    velo_scheduler_destroy(core0);
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_peer_slack));
    TEST_ASSERT_EQUAL_INT(HOST_SLACK, current_slack());
}

/* `taskset` to one CPU, the LAST usable so that no policy's first pick could
 * land on it by luck. */
void
test_a_narrowed_mask_is_honoured(void)
{
    uint32_t usable = usable_or_skip();
    if (usable == 0) {
        TEST_IGNORE_MESSAGE("needs 2 CPUs and a readable topology");
    }
    int32_t last = (int32_t)g_topo.cpus[usable - 1].cpu;
    velo_thread_affinity_t saved;
    TEST_ASSERT_EQUAL_INT(0, velo_thread_bind_cpu((uint32_t)last, &saved));

    velo_cpu_affinity_set(VELO_CPU_AFFINITY_COMPACT);
    int32_t *cpus = velo_cpu_affinity_assign(2);
    velo_thread_affinity_restore(&saved);
    TEST_ASSERT_NOT_NULL(cpus);
    TEST_ASSERT_EQUAL_INT32(last, cpus[0]);
    TEST_ASSERT_EQUAL_INT32(VELO_ENGINE_CPU_NONE, cpus[1]);
    free(cpus);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_off_makes_no_affinity_call);
    RUN_TEST(test_compact_binds_each_scheduler);
    RUN_TEST(test_spread_binds_each_scheduler);
    RUN_TEST(test_a_list_binds_each_scheduler_to_its_cpu);
    RUN_TEST(test_a_list_of_another_length_than_the_schedulers);
    RUN_TEST(test_lang_cluster_binds_the_callers_thread_for_the_run);
#if defined(__linux__)
    RUN_TEST(test_a_wait_lends_the_thread_a_short_timer_slack);
    RUN_TEST(test_a_run_that_never_waits_leaves_the_slack_alone);
    RUN_TEST(test_a_tick_outside_a_run_lends_nothing);
    RUN_TEST(test_a_blocking_poll_runs_on_the_short_slack);
    RUN_TEST(test_a_peers_nap_runs_on_the_short_slack);
#endif
#if defined(__linux__)
    RUN_TEST(test_a_narrowed_mask_is_honoured);
#endif
    return UNITY_END();
}
