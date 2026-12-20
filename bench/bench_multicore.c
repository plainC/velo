/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_multicore.c
 * @brief Scheduler-count scaling benchmarks for the engine (gitea #336,
 *        pass 1): how much does adding schedulers (one per OS thread) buy?
 *
 * Every series is swept over 1, 2, 4, 8, 16 schedulers, capped at the machine's
 * logical CPU count (read at run time) and at argv[2]. Each row prints the
 * wall time, the throughput and the SPEEDUP against the same series' first
 * row. Four series:
 *
 *  - yield     many CPU-bound tasks that YIELD between slices, dealt
 *              round-robin over the schedulers before the cluster starts (a
 *              task that has begun is never stolen -- scheduler.h/engine.c --
 *              so this is the embarrassingly-parallel baseline: no stealing
 *              needed, just N dispatch loops). ops = slices executed.
 *  - spawn     a binary spawn tree: one root, every node spawns two children
 *              onto the scheduler it is running on, so ALL work enters through
 *              one scheduler's queue and the other schedulers can only get
 *              any by WORK STEALING (fan-out); every node folds a value into
 *              one atomic accumulator (fan-in) that is checked against the
 *              closed form. ops = nodes.
 *  - pingpong  K/2 ping/pong task pairs (one pair for K = 1, then both ends
 *              share a scheduler and the local mailbox shortcut is taken),
 *              each pair's two tasks on DIFFERENT schedulers, so every
 *              message crosses the zero-alloc SPSC inbound bus and wakes a
 *              parked receiver. Reports round-trip latency per pair and the
 *              aggregate message rate.
 *  - imbalance every task of a skewed workload (10% are 20x heavier) queued on
 *              ONE scheduler as never-started tasks, so only stealing can
 *              rebalance it. Each n > 1 is run twice: stealing on, and
 *              stealing off (velo_engine_set_steal_domain 0) -- the off run is
 *              the "no rebalancing" reference, the on/off ratio is what
 *              stealing buys.
 *
 * PAIRED vs UNPAIRED (pass 2). The default harness gives every scheduler the
 * cluster's shared sync pair (mutex + cond), so EVERY enqueue -- a spawn, a
 * YIELD re-queue -- takes that mutex and broadcasts; an idle core PARKS on the
 * cond. The `velo` driver's ordinary cores (main.c run_cluster_impl) have NO
 * pair: no mutex on enqueue, and an idle core backs off (yield x3, 10 us nap
 * x4, one full steal sweep) and then — since gitea #449 — parks PASSIVE on
 * its own wake as a member of the cluster's TERMINATION GROUP
 * (velo/termination.h), ending only when the whole group is quiescent; the
 * unpaired mode here enrols its schedulers the same way. The third
 * argument picks `paired`, `unpaired` or `both` (default); unpaired rows are
 * tagged `/u`, print `vs paired` (this row's rate over the paired row of the
 * same shape) and `idled-out k/n` (core threads that returned before the work
 * was done — 0 since #449; before it an idle core's thread exited for
 * good). Indicative on a loaded 32-CPU box (an -O2 probe, load
 * 11-17, so ratios only): yield/u 1.06-1.14x paired up to n=8; spawn/u
 * 1.2-1.3x at n=1 and 1.5-2.4x at n=8..16; imbalance/u 0.93-1.1x (the steal
 * lock, not the pair, is what it measures). So the pair costs ~10% on
 * yield and 20-50% on spawn, growing with the core count (every enqueue is a
 * broadcast that wakes every parked core, which then re-take the one mutex).
 * Pingpong/u was OPT-IN until gitea #449: an unpaired core whose only task
 * was a parked receiver exited after a few hundred us of backoff, so a peer
 * that stalled that long STRANDED the exchange for good (10000 round trips at
 * n=2 hung the cluster on a loaded box where 1000 had passed). Termination
 * detection closed that, so it runs in every unpaired sweep (a 4th argument
 * `pp` is still accepted and changes nothing).
 *
 * SCALING HYPOTHESES (gitea #336 pass 2, read from engine.c; loaded-box
 * indicative -- a hypothesis until a patch that changes the cause moves the
 * number, and this slice changes no engine behaviour):
 *
 *  - The yield series scales near-linearly (10-14x at n=16 unpaired): no
 *    stealing, no shared lock but the pair. The ceilings below are therefore
 *    the STEAL PATH, not the dispatch loop.
 *  - spawn / imbalance saturate at ~3-6 Mops/s and imbalance FALLS at n=16
 *    (5.3x at n=8 -> 2.4x at n=16, 0.025 s -> 0.054 s; spawn flat 2.8x from
 *    8 to 16). Every task enters through scheduler 0, so every steal is
 *    velo_scheduler_steal() on ONE victim: it takes the victim's queue_lock
 *    (a spinlock, the same one the victim itself takes to dequeue) and pops
 *    ONE task. Imbalance tasks are ~1.5 us (90%) so one lock handoff per task
 *    is the same order as the work: throughput is capped by the lock's
 *    handoff rate, and at n=16 fifteen thieves' failed probes plus the
 *    cache-line traffic on that lock and on ready_count slow the victim's own
 *    dequeues, so adding schedulers REDUCES throughput. The on/off ratio at
 *    n=16 matching the n=16 speedup says stealing still helps -- it just stops
 * scaling. Candidates to test (a follow-up, not this slice): steal a BATCH
 * (half the victim's INIT tail) per lock acquisition; per-thief back-off once a
 * probe loses the lock. On a loaded box n=16 also competes with other processes
 * for CPUs, so read the n=16 row only on an idle machine.
 *  - pingpong round-trip latency grows with the pair count (paired,
 *    loaded: ~5 us at 1 pair, 5-60 us at 2..8 pairs; 400 ns at n=1 is the
 *    local-mailbox shortcut and no cross-core number). Per message the
 *    receiver is woken through the SHARED work cond: the sender's
 *    queue/send broadcasts on the one global_work_cond, so a message wakes
 *    EVERY parked core, each re-takes the shared mutex and re-runs its
 *    backoff (a thundering herd that grows with n); a core that waits
 *    longer than that for the reply has already reached the deep cond
 *    wait, so the next message pays a futex wake + reschedule (tens of us
 *    when CPUs are contended). Stealing is NOT the cause: with stealing off
 *    the growth was the same or worse (17/27/44 us vs 16/21/34 us at
 *    2/4/8 pairs, noisy). The unpaired variant avoids the herd by
 *    construction (nobody sleeps on a cond) at the price of the strand
 *    above.
 *
 * EVERY ROW VERIFIES ITS OWN RESULT and the program exits non-zero on a wrong
 * answer or a hung cluster, so a broken scheduler cannot report a fast number:
 * yield checks every task's slice count AND its accumulator chain against an
 * independently recomputed value (a lost, repeated or state-corrupting slice
 * lands a different acc); spawn checks the fan-in closed form, that each node
 * ran exactly once and a sample of node results; pingpong checks every
 * message's type, size, sender and payload against the protocol (docs/
 * mailbox-consumer.md loop, VELO_TASK_BLOCK_RECEIVE park) plus the exact
 * message count; imbalance checks the summed work, that each task ran once and
 * a sample of results. The ctest case `bench_multicore_runs` gates that EXIT
 * STATUS only -- never a timing (CLAUDE.md's bench rule). SCALING NUMBERS ARE
 * ONLY MEANINGFUL ON AN IDLE MACHINE with at least as many free cores as the
 * largest row: a contended or oversubscribed box measures the contention. The
 * real numbers come from tools/bench_report.sh.
 *
 * PROGRAM-LEVEL SWEEPS (not here): tools/cores_sweep.sh runs the language
 * programs (`parallel for`, Domain fan-out) and the stdlib web server under
 * `velo --cores N`. FINDING: today `--cores N` has no effect on a .velo
 * program (the VM and the native driver both boot ONE core), so those sweeps
 * report ~1.0x; the script is the harness for when that changes.
 *
 * `VELO_CPU_AFFINITY` (off, compact, spread, or a CPU list like `0-7`) binds
 * the schedulers exactly as the `velo` driver does, so these rows compare
 * placements directly.
 *
 * Usage: bench_multicore [scale percent (default 100)] [max schedulers
 *        (default 16)] [paired|unpaired|both (default)] [pp (no-op)]
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "velo/core/cpu_topology.h"
#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/mailbox.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/termination.h"
#include "velo/timer.h"

#define MAX_SWEEP 16
#define HANG_LIMIT_S 180.0

static double
now_s(void)
{
    return (double)velo_clock_now_ns() / 1e9;
}

static void
die(const char *what, uint64_t got, uint64_t want)
{
    fprintf(stderr,
            "bench_multicore: WRONG RESULT in %s: got %llu, want %llu\n", what,
            (unsigned long long)got, (unsigned long long)want);
    exit(1);
}

static void
expect(const char *what, uint64_t got, uint64_t want)
{
    if (got != want) {
        die(what, got, want);
    }
}

static uint32_t
logical_cpus(void)
{
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (uint32_t)si.dwNumberOfProcessors : 1u;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (uint32_t)n : 1u;
#endif
}

/** Deterministic CPU work the optimiser cannot fold away: a dependent LCG
 *  chain, result returned (and folded into a checked counter by callers). */
static uint64_t
spin(uint64_t x, uint32_t iters)
{
    for (uint32_t i = 0; i < iters; i++) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
    }
    return x;
}

/* -------------------------------------------------------------------------- */
/*                                  CLUSTER                                   */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint32_t n;
    velo_scheduler_t *sch[MAX_SWEEP];
    velo_engine_t *eng[MAX_SWEEP];
    velo_thread_t th[MAX_SWEEP];
    velo_mutex_t *mu;
    velo_cond_t *cv;
    /* Completion protocol shared by every series: tasks bump `done`; the one
     * that reaches `total` stamps `end_ns`. */
    _Atomic uint64_t done;
    uint64_t total;
    _Atomic uint64_t end_ns;
    /* Engine threads that returned BEFORE `done == total`. Zero in both
     * modes now: paired idle cores park on the pair, unpaired ones park
     * passive in their termination group (gitea #449; before it the
     * pairless clean-exit arm ended an idle unpaired core's thread). */
    _Atomic uint32_t early_exits;
    /* Unpaired mode only: the schedulers' termination group (gitea #449),
     * as run_cluster_impl gives its ordinary cores. NULL when paired. */
    velo_termination_t *group;
} cluster_t;

static cluster_t g_cl;

/** true: every scheduler shares the cluster's sync pair (pass 1). false: no
 *  pair, exactly the `velo` driver's ordinary cores (main.c run_cluster_impl).
 *  Set per sweep by main(). */
static bool g_paired = true;

static void
cluster_boot(uint32_t n, uint64_t total, bool steal)
{
    memset(&g_cl, 0, sizeof g_cl);
    g_cl.n = n;
    g_cl.total = total;
    velo_scheduler_reset_ids();
    g_cl.mu = velo_mutex_create();
    g_cl.cv = velo_cond_create();
    if (g_cl.mu == NULL || g_cl.cv == NULL) {
        fprintf(stderr, "bench_multicore: sync create failed\n");
        exit(1);
    }
    for (uint32_t i = 0; i < n; i++) {
        g_cl.sch[i] = velo_scheduler_create();
        if (g_cl.sch[i] == NULL) {
            fprintf(stderr, "bench_multicore: scheduler create failed\n");
            exit(1);
        }
        if (g_paired) {
            velo_scheduler_set_sync(g_cl.sch[i], g_cl.mu, g_cl.cv);
        }
        velo_worker_attach(g_cl.sch[i]);
    }
    /* Size every scheduler's inbound-bus table (the cross-scheduler send
     * routes through it) before any thread starts. */
    for (uint32_t i = 0; i < n; i++) {
        if (!velo_scheduler_set_cluster_size(g_cl.sch[i], n)) {
            fprintf(stderr, "bench_multicore: set_cluster_size failed\n");
            exit(1);
        }
    }
    /* This thread registered them all; it runs none of them. */
    velo_worker_unbind();
    for (uint32_t i = 0; i < n; i++) {
        g_cl.eng[i] = velo_engine_create(g_cl.sch[i], n, i);
        if (g_cl.eng[i] == NULL) {
            fprintf(stderr, "bench_multicore: engine create failed\n");
            exit(1);
        }
        if (!steal) {
            velo_engine_set_steal_domain(g_cl.eng[i], 0);
        }
    }
    int32_t *cpus = velo_cpu_affinity_assign(n);
    if (cpus != NULL) {
        for (uint32_t i = 0; i < n; i++) {
            velo_engine_set_cpu(g_cl.eng[i], cpus[i]);
        }
        free(cpus);
    }
    if (!g_paired) {
        g_cl.group = velo_termination_create(n);
        if (g_cl.group == NULL) {
            fprintf(stderr, "bench_multicore: termination group failed\n");
            exit(1);
        }
        for (uint32_t i = 0; i < n; i++) {
            if (!velo_termination_add(g_cl.group, g_cl.sch[i])) {
                fprintf(stderr, "bench_multicore: group enrolment failed\n");
                exit(1);
            }
        }
    }
}

/** Account one finished unit of work; the last one stamps the end time. */
static void
cluster_done_one(void)
{
    uint64_t d = atomic_fetch_add(&g_cl.done, 1) + 1;
    if (d == g_cl.total) {
        atomic_store(&g_cl.end_ns, velo_clock_now_ns());
    }
}

static void *
cluster_thread(void *arg)
{
    velo_engine_run((velo_engine_t *)arg);
    if (atomic_load(&g_cl.done) < g_cl.total) {
        atomic_fetch_add(&g_cl.early_exits, 1);
    }
    return NULL;
}

/** Starts every scheduler's thread, waits for `done == total` (bounded), stops
 *  and joins them. Returns the elapsed seconds, start to the last unit. */
static double
cluster_run(void)
{
    uint64_t t0 = velo_clock_now_ns();
    for (uint32_t i = 0; i < g_cl.n; i++) {
        if (velo_thread_spawn(&g_cl.th[i], cluster_thread, g_cl.eng[i]) != 0) {
            fprintf(stderr, "bench_multicore: thread spawn failed\n");
            exit(1);
        }
    }
    double deadline = now_s() + HANG_LIMIT_S;
    while (atomic_load(&g_cl.done) < g_cl.total) {
        if (now_s() > deadline) {
            fprintf(stderr,
                    "bench_multicore: HUNG: %llu of %llu units after %.0f s "
                    "(n=%u)\n",
                    (unsigned long long)atomic_load(&g_cl.done),
                    (unsigned long long)g_cl.total, HANG_LIMIT_S, g_cl.n);
            exit(1);
        }
        velo_thread_sleep_ns(200000);
    }
    for (uint32_t i = 0; i < g_cl.n; i++) {
        velo_engine_request_shutdown(g_cl.eng[i]);
    }
    if (g_paired) {
        velo_mutex_lock(g_cl.mu);
        velo_cond_broadcast(g_cl.cv);
        velo_mutex_unlock(g_cl.mu);
    }
    for (uint32_t i = 0; i < g_cl.n; i++) {
        velo_thread_join(&g_cl.th[i]);
    }
    return (double)(atomic_load(&g_cl.end_ns) - t0) / 1e9;
}

static void
cluster_fini(void)
{
    for (uint32_t i = 0; i < g_cl.n; i++) {
        velo_engine_destroy(g_cl.eng[i]);
        velo_scheduler_destroy(g_cl.sch[i]);
    }
    velo_mutex_destroy(g_cl.mu);
    velo_cond_destroy(g_cl.cv);
    velo_termination_destroy(g_cl.group); /* NULL-safe (paired) */
}

enum { SER_YIELD, SER_SPAWN, SER_PINGPONG, SER_IMBALANCE, SER_COUNT };

/** Rate of every (mode, series, sweep index) row, so an unpaired row can print
 *  its ratio to the paired row of the same shape. */
static double g_rate[2][SER_COUNT][5];

static void
row(int sid, const char *series, uint32_t k, uint32_t n, const char *what,
    uint64_t ops, double dt, double *base_rate, const char *extra)
{
    double rate = (double)ops / dt;
    if (*base_rate == 0.0) {
        *base_rate = rate;
    }
    g_rate[g_paired ? 0 : 1][sid][k] = rate;
    char tag[16];
    (void)snprintf(tag, sizeof tag, "%s%s", series, g_paired ? "" : "/u");
    char vs[32] = "";
    if (!g_paired && g_rate[0][sid][k] > 0.0) {
        (void)snprintf(vs, sizeof vs, "  vs paired %5.2fx",
                       rate / g_rate[0][sid][k]);
    }
    printf("%-11s n=%-2u %-22s %9.4f s %9.3f Mops/s  speedup %5.2fx%s%s%s\n",
           tag, n, what, dt, rate / 1e6, rate / *base_rate, vs,
           extra != NULL ? "  " : "", extra != NULL ? extra : "");
}

/** The unpaired note: how many core threads idled out before the work was
 *  done (they are gone for the rest of the run). Empty for a paired run. */
static const char *
idle_note(char *buf, size_t cap)
{
    if (g_paired) {
        return NULL;
    }
    (void)snprintf(buf, cap, "idled-out %u/%u", atomic_load(&g_cl.early_exits),
                   g_cl.n);
    return buf;
}

/* -------------------------------------------------------------------------- */
/*                                  YIELDING                                  */
/* -------------------------------------------------------------------------- */

typedef struct {
    velo_task_header_t header;
    uint32_t slices_left;
    uint32_t slices_run;
    uint64_t acc;
} yield_task_t;

static uint32_t g_yield_iters;
static uint32_t g_yield_slices;
static _Atomic uint64_t g_yield_slices_run;

static velo_task_status_t
yield_run(velo_task_header_t *self)
{
    yield_task_t *t = VELO_CONTAINER_OF(self, yield_task_t, header);
    t->acc = spin(t->acc + 1, g_yield_iters);
    t->slices_run++;
    if (--t->slices_left > 0) {
        return VELO_TASK_STATUS_YIELD;
    }
    atomic_fetch_add(&g_yield_slices_run, t->slices_run);
    cluster_done_one();
    return VELO_TASK_STATUS_SUCCESS;
}

static void
series_yield(const uint32_t *ns, uint32_t nn, uint64_t scale)
{
    uint64_t tasks = 32768 * scale / 100;
    if (tasks < 64) {
        tasks = 64;
    }
    g_yield_slices = 20;
    g_yield_iters = 1500;
    double base = 0.0;
    for (uint32_t k = 0; k < nn; k++) {
        uint32_t n = ns[k];
        yield_task_t *pool = calloc(tasks, sizeof *pool);
        if (pool == NULL) {
            exit(1);
        }
        atomic_store(&g_yield_slices_run, 0);
        cluster_boot(n, tasks, true);
        for (uint64_t i = 0; i < tasks; i++) {
            velo_task_header_init(&pool[i].header, 'y', yield_run);
            pool[i].slices_left = g_yield_slices;
            velo_scheduler_queue_task(g_cl.sch[i % n], &pool[i].header);
        }
        double dt = cluster_run();
        cluster_fini();
        expect("yield slices", atomic_load(&g_yield_slices_run),
               tasks * g_yield_slices);
        /* The slice count above is the sum of counters the tasks bump
         * themselves, so it cannot catch a slice that ran with stale state.
         * Every task starts at acc 0 and folds acc = spin(acc + 1) once per
         * slice, so after exactly `slices` slices every task holds the same
         * value, computed here independently: a lost, repeated or
         * state-corrupting slice (a migrated task, a requeue that dropped the
         * frame) lands a different acc. */
        uint64_t want_acc = 0;
        for (uint32_t s = 0; s < g_yield_slices; s++) {
            want_acc = spin(want_acc + 1, g_yield_iters);
        }
        for (uint64_t i = 0; i < tasks; i++) {
            expect("yield task slices_run", pool[i].slices_run, g_yield_slices);
            expect("yield task acc chain", pool[i].acc, want_acc);
        }
        free(pool);
        char what[48];
        (void)snprintf(what, sizeof what, "%llu tasks x %u",
                       (unsigned long long)tasks, g_yield_slices);
        char nb[32];
        row(SER_YIELD, "yield", k, n, what, tasks * g_yield_slices, dt, &base,
            idle_note(nb, sizeof nb));
    }
}

/* -------------------------------------------------------------------------- */
/*                             SPAWN TREE (STEALING)                          */
/* -------------------------------------------------------------------------- */

typedef struct {
    velo_task_header_t header;
    uint64_t index;
    uint64_t acc; /* the spin result lands here so the work is not elided */
    uint32_t ran; /* times this node's body ran: must end at exactly 1 */
} node_task_t;

static node_task_t *g_nodes;
static uint64_t g_node_count;
static uint32_t g_node_iters;
static _Atomic uint64_t g_node_fold;

static velo_task_status_t
node_run(velo_task_header_t *self)
{
    node_task_t *t = VELO_CONTAINER_OF(self, node_task_t, header);
    t->acc = spin(t->index, g_node_iters);
    t->ran++;
    /* Fan-in: fold a value that depends only on the index into one shared
     * accumulator. */
    atomic_fetch_add(&g_node_fold, t->index * 3u + 1u);
    velo_scheduler_t *me = velo_scheduler_self();
    for (uint64_t c = 2 * t->index + 1; c <= 2 * t->index + 2; c++) {
        if (c < g_node_count) {
            velo_task_header_init(&g_nodes[c].header, 'n', node_run);
            g_nodes[c].index = c;
            velo_scheduler_queue_task(me, &g_nodes[c].header);
        }
    }
    cluster_done_one();
    return VELO_TASK_STATUS_SUCCESS;
}

static void
series_spawn(const uint32_t *ns, uint32_t nn, uint64_t scale)
{
    uint64_t count = 1048575ull * scale / 100; /* 2^20 - 1 at full scale */
    if (count < 1023) {
        count = 1023;
    }
    g_node_count = count;
    g_node_iters = 400;
    double base = 0.0;
    for (uint32_t k = 0; k < nn; k++) {
        uint32_t n = ns[k];
        g_nodes = calloc(count, sizeof *g_nodes);
        if (g_nodes == NULL) {
            exit(1);
        }
        atomic_store(&g_node_fold, 0);
        cluster_boot(n, count, true);
        velo_task_header_init(&g_nodes[0].header, 'n', node_run);
        g_nodes[0].index = 0;
        velo_scheduler_queue_task(g_cl.sch[0], &g_nodes[0].header);
        double dt = cluster_run();
        cluster_fini();
        uint64_t want = 0;
        for (uint64_t i = 0; i < count; i++) {
            want += i * 3u + 1u;
            /* The closed-form fan-in cannot tell a node that ran twice from
             * one that did not run, so check each ran exactly once, and
             * re-derive the spin result for a sample of them. */
            expect("spawn node ran once", g_nodes[i].ran, 1);
            if (i % 1021 == 0) {
                expect("spawn node acc", g_nodes[i].acc, spin(i, g_node_iters));
            }
        }
        free(g_nodes);
        expect("spawn fan-in", atomic_load(&g_node_fold), want);
        char what[48];
        (void)snprintf(what, sizeof what, "%llu nodes",
                       (unsigned long long)count);
        char nb[32];
        row(SER_SPAWN, "spawn", k, n, what, count, dt, &base,
            idle_note(nb, sizeof nb));
    }
}

/* -------------------------------------------------------------------------- */
/*                         CROSS-SCHEDULER PING-PONG                          */
/* -------------------------------------------------------------------------- */

typedef struct {
    velo_messaging_task_header_t header;
    int peer_id;
    int my_id;
    bool initiator;
    bool started;
    uint64_t recvd;
    uint64_t rounds;
} pp_task_t;

static _Atomic uint64_t g_pp_failed;

/** The one message type a ping and a pong both carry. */
#define PP_MSG_TYPE 7

static bool
pp_send(pp_task_t *t)
{
    uint64_t payload = t->recvd;
    return velo_task_send(t->my_id, t->peer_id, PP_MSG_TYPE, &payload,
                          sizeof payload);
}

/** A task that has hit a wrong message or a refused send counts the failure
 *  and ends the whole run at once (done := total), so a protocol error fails
 *  the bench in milliseconds rather than after the hang limit; the exit
 *  status is what reports it. */
static velo_task_status_t
pp_abort(void)
{
    atomic_fetch_add(&g_pp_failed, 1);
    atomic_store(&g_cl.done, g_cl.total);
    atomic_store(&g_cl.end_ns, velo_clock_now_ns());
    return VELO_TASK_STATUS_SUCCESS;
}

/* Each task's mailbox is consumed per docs/mailbox-consumer.md: public API,
 * the payload COPIED out before the envelope is freed, the frame checked by
 * message_type, and a park with VELO_TASK_BLOCK_RECEIVE once drained. The
 * payload a message must carry is fixed by the protocol: the initiator's k-th
 * ping carries k-1 (its reply count so far) and the responder's k-th pong
 * carries k, so the n-th message the initiator receives carries n and the
 * n-th the responder receives carries n-1 -- a dropped, duplicated, reordered
 * or mis-routed message lands a different number. */
static velo_task_status_t
pp_run(velo_task_header_t *self)
{
    pp_task_t *t = VELO_CONTAINER_OF(self, pp_task_t, header.base);
    velo_task_mailbox_t *mb = velo_task_mailbox_of(self);
    if (t->initiator && !t->started) {
        t->started = true;
        if (!pp_send(t)) {
            return pp_abort();
        }
    }
    while (!velo_task_mailbox_is_empty(mb)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mb);
        uint64_t got = 0;
        bool good = env->message_type == PP_MSG_TYPE &&
                    env->payload_size == sizeof got &&
                    env->sender_task_id == t->peer_id;
        if (good) {
            memcpy(&got, env->payload, sizeof got);
        }
        velo_task_mailbox_pop_discard(mb);
        free(env);
        t->recvd++;
        uint64_t want = t->initiator ? t->recvd : t->recvd - 1;
        if (!good || got != want) {
            return pp_abort();
        }
        if (t->initiator && t->recvd >= t->rounds) {
            cluster_done_one();
            return VELO_TASK_STATUS_SUCCESS;
        }
        if (!pp_send(t)) {
            return pp_abort();
        }
        if (!t->initiator && t->recvd >= t->rounds) {
            return VELO_TASK_STATUS_SUCCESS;
        }
    }
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;
    }
    VELO_TASK_BLOCK_RECEIVE(self);
}

static void
series_pingpong(const uint32_t *ns, uint32_t nn, uint64_t scale)
{
    uint64_t rounds = 50000ull * scale / 100;
    if (rounds < 200) {
        rounds = 200;
    }
    double base = 0.0;
    for (uint32_t k = 0; k < nn; k++) {
        uint32_t n = ns[k];
        uint32_t pairs = n >= 2 ? n / 2 : 1;
        pp_task_t *pool = calloc(2 * (size_t)pairs, sizeof *pool);
        if (pool == NULL) {
            exit(1);
        }
        atomic_store(&g_pp_failed, 0);
        cluster_boot(n, pairs, true);
        for (uint32_t p = 0; p < pairs; p++) {
            pp_task_t *a = &pool[2 * (size_t)p];
            pp_task_t *b = &pool[2 * (size_t)p + 1];
            velo_messaging_task_header_init(&a->header, 'p', pp_run);
            velo_messaging_task_header_init(&b->header, 'q', pp_run);
            a->initiator = true;
            a->rounds = b->rounds = rounds;
            a->my_id = velo_task_register(&a->header.base);
            b->my_id = velo_task_register(&b->header.base);
            if (a->my_id < 0 || b->my_id < 0) {
                fprintf(stderr, "bench_multicore: task register failed\n");
                exit(1);
            }
            a->peer_id = b->my_id;
            b->peer_id = a->my_id;
            /* Different schedulers whenever there are two to use. */
            velo_scheduler_queue_task(g_cl.sch[(2 * p) % n], &a->header.base);
            velo_scheduler_queue_task(g_cl.sch[(2 * p + 1) % n],
                                      &b->header.base);
        }
        double dt = cluster_run();
        cluster_fini();
        uint64_t recvd = 0;
        for (uint32_t p = 0; p < pairs; p++) {
            recvd += pool[2 * (size_t)p].recvd + pool[2 * (size_t)p + 1].recvd;
        }
        free(pool);
        expect("pingpong protocol errors", atomic_load(&g_pp_failed), 0);
        /* Initiator receives `rounds` replies; the responder `rounds` pings
         * (its last reply is sent before it exits). */
        expect("pingpong messages", recvd, 2 * (uint64_t)pairs * rounds);
        char what[48];
        (void)snprintf(what, sizeof what, "%u pair%s x %llu rt", pairs,
                       pairs == 1 ? "" : "s", (unsigned long long)rounds);
        char extra[64];
        (void)snprintf(extra, sizeof extra, "rt latency %7.0f ns%s",
                       dt * 1e9 / (double)rounds,
                       n == 1 ? " (local mailbox, no bus)" : " (via bus)");
        row(SER_PINGPONG, "pingpong", k, n, what, 2 * (uint64_t)pairs * rounds,
            dt, &base, extra);
    }
}

/* -------------------------------------------------------------------------- */
/*                         IMBALANCE (STEALING REBALANCES)                    */
/* -------------------------------------------------------------------------- */

typedef struct {
    velo_task_header_t header;
    uint32_t iters;
    uint32_t ran; /* times the body ran: must end at exactly 1 */
    uint64_t acc;
} imb_task_t;

static _Atomic uint64_t g_imb_iters;

static velo_task_status_t
imb_run(velo_task_header_t *self)
{
    imb_task_t *t = VELO_CONTAINER_OF(self, imb_task_t, header);
    t->acc = spin(t->iters, t->iters);
    t->ran++;
    atomic_fetch_add(&g_imb_iters, t->iters);
    cluster_done_one();
    return VELO_TASK_STATUS_SUCCESS;
}

static double
imbalance_once(uint32_t n, uint64_t tasks, bool steal, uint32_t *early)
{
    imb_task_t *pool = calloc(tasks, sizeof *pool);
    if (pool == NULL) {
        exit(1);
    }
    atomic_store(&g_imb_iters, 0);
    cluster_boot(n, tasks, steal);
    uint64_t want = 0;
    for (uint64_t i = 0; i < tasks; i++) {
        velo_task_header_init(&pool[i].header, 'i', imb_run);
        pool[i].iters = (i % 10 == 0) ? 20000u : 1000u;
        want += pool[i].iters;
        /* Never-started tasks, all on scheduler 0. */
        velo_scheduler_queue_task(g_cl.sch[0], &pool[i].header);
    }
    double dt = cluster_run();
    cluster_fini();
    if (early != NULL) {
        *early = atomic_load(&g_cl.early_exits);
    }
    expect("imbalance work", atomic_load(&g_imb_iters), want);
    /* The summed work cannot tell a task that ran twice from one that was
     * lost against a heavier one, so check each ran exactly once. */
    for (uint64_t i = 0; i < tasks; i++) {
        expect("imbalance task ran once", pool[i].ran, 1);
        if (i % 257 == 0) {
            expect("imbalance task acc", pool[i].acc,
                   spin(pool[i].iters, pool[i].iters));
        }
    }
    free(pool);
    return dt;
}

static void
series_imbalance(const uint32_t *ns, uint32_t nn, uint64_t scale)
{
    uint64_t tasks = 200000ull * scale / 100;
    if (tasks < 200) {
        tasks = 200;
    }
    double base = 0.0;
    for (uint32_t k = 0; k < nn; k++) {
        uint32_t n = ns[k];
        uint32_t early = 0;
        double on = imbalance_once(n, tasks, true, &early);
        char what[48];
        (void)snprintf(what, sizeof what, "%llu tasks, steal on",
                       (unsigned long long)tasks);
        char extra[96] = "";
        if (n > 1) {
            double off = imbalance_once(n, tasks, false, NULL);
            int w = snprintf(extra, sizeof extra,
                             "steal off %.4f s (on/off %.2fx)", off, off / on);
            if (!g_paired && w > 0 && (size_t)w < sizeof extra) {
                (void)snprintf(extra + w, sizeof extra - (size_t)w,
                               " idled-out %u/%u", early, n);
            }
        }
        row(SER_IMBALANCE, "imbalance", k, n, what, tasks, on, &base,
            extra[0] != '\0' ? extra : NULL);
    }
}

int
main(int argc, char **argv)
{
    uint64_t scale = argc > 1 ? strtoull(argv[1], NULL, 10) : 100;
    uint32_t cap = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : MAX_SWEEP;
    if (cap < 1) {
        fprintf(stderr, "bench_multicore: max schedulers must be >= 1\n");
        return 2;
    }
    if (scale == 0) {
        scale = 1;
    }
    const char *mode = argc > 3 ? argv[3] : "both";
    bool run_paired = strcmp(mode, "paired") == 0 || strcmp(mode, "both") == 0;
    bool run_unpaired =
        strcmp(mode, "unpaired") == 0 || strcmp(mode, "both") == 0;
    if (!run_paired && !run_unpaired) {
        fprintf(stderr,
                "bench_multicore: mode must be paired, unpaired or both\n");
        return 2;
    }
    uint32_t cpus = logical_cpus();
    uint32_t limit = cap < cpus ? cap : cpus;
    _Static_assert(MAX_SWEEP == 16, "ns[] below holds 1,2,4,8,16");
    uint32_t ns[5];
    uint32_t nn = 0;
    for (uint32_t n = 1; n <= MAX_SWEEP; n *= 2) {
        if (n <= limit) {
            ns[nn++] = n;
        }
    }
    velo_cpu_affinity_set(velo_cpu_affinity_from_env());
    char placement[256];
    velo_cpu_affinity_format(placement, sizeof placement);
    printf("bench_multicore: %u logical CPUs, sweep up to %u schedulers, "
           "scale %llu%%, cpu affinity %s\n",
           cpus, limit, (unsigned long long)scale, placement);

    if (limit < 2) {
        printf("bench_multicore: NOTE only 1 scheduler available; no scaling "
               "rows\n");
    }
    velo_init();
    if (run_paired) {
        g_paired = true;
        printf("---- paired: every scheduler shares the cluster sync pair "
               "----\n");
        series_yield(ns, nn, scale);
        series_spawn(ns, nn, scale);
        series_pingpong(ns, nn, scale);
        series_imbalance(ns, nn, scale);
    }
    if (run_unpaired) {
        g_paired = false;
        printf("---- unpaired (/u): no sync pair, the velo driver's ordinary "
               "cores; an idle core parks passive in a termination group "
               "----\n");
        series_yield(ns, nn, scale);
        series_spawn(ns, nn, scale);
        /* Every series, pingpong included since gitea #449 (it was opt-in
         * while an idle unpaired core's exit could strand the exchange). */
        series_pingpong(ns, nn, scale);
        series_imbalance(ns, nn, scale);
    }
    printf("bench_multicore: all results verified\n");
    return 0;
}
