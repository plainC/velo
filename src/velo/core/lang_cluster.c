/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file lang_cluster.c
 * @brief The multi-core engine a `.velo` program runs on.
 *
 * See lang_cluster.h for the contract. The boot mirrors run_cluster_impl's
 * ordinary half (schedulers -> bus tables -> engines -> termination group
 * -> threads) with the extern tier booted ABOVE the ordinary cores through
 * velo_extern_tier_boot_above, and the teardown mirrors its staged join —
 * one behaviour per concern, the shapes shared via the same primitives
 * (velo_termination_*, velo_engine_set_steal_domain, the tier's own
 * shutdown). run_cluster keeps its own copy because its seed/thread model
 * (every core on a spawned thread) differs from a lang run's (core 0 on
 * the caller's thread, with the caller's result plumbing around it).
 */

#include "velo/core/lang_cluster.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h" /* the quiescence drop */
#include "velo/config.h"
#include "velo/core/cpu_topology.h"
#include "velo/core/launcher_hook.h" /* a requested launcher */
#include "velo/core/thread.h"
#include "velo/decimal.h"
#include "velo/engine.h"
#include "velo/extern_pool.h" /* velo_extern_pool_noreturn_claims */
#include "velo/macros.h"      /* VELO_THREAD_LOCAL */
#include "velo/scheduler.h"
#include "velo/stop_signal.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"
#include "velo/termination.h"
#include "velo/timer.h" /* velo_clock_is_virtual: one core */
#include "velo/utils/log.h"

/** Descriptor slots the table is grown to at boot (the soft limit caps it). */
#define VELO_LANG_FD_TABLE_SLOTS 4096u

/* Written once by the executable before the cluster's threads start, read-only
 * after; plain (not atomic) for that reason. */
static uint32_t g_lang_cluster_cores;

/* The BOOTED cluster's core count — what velo_lang_cluster_place reads.
 * Written by the boot before any other core's thread starts and cleared
 * by the join AFTER the last one has ended (never before: on the stop-
 * request path a core may still be running a child that spawns while core
 * 0 is already in the teardown — review-found). Atomic, relaxed: the
 * value itself is the whole message and the spawn/join edges order the
 * writes against every reader; an atomic makes the stop-path read a
 * documented one rather than a race. One cluster per process (the tier's
 * fresh-process contract), so a single slot is the whole state. */
static _Atomic uint32_t g_lang_cluster_booted_cores;

/* The round-robin placement cursor: per thread, so two spawning cores
 * never share a counter and a spawner's sequence of targets depends on
 * its own spawn order alone. */
static VELO_THREAD_LOCAL uint32_t tl_lang_cluster_place_cursor;

void
velo_lang_cluster_set_cores(uint32_t cores)
{
    g_lang_cluster_cores = cores;
}

uint32_t
velo_lang_cluster_cores(void)
{
    return g_lang_cluster_cores;
}

uint32_t
velo_lang_cluster_cores_from_env(void)
{
    /* Plain libc getenv, NOT velo_os_getenv: that wrapper lives in
     * velo_lib and this file is velo_core (the extern tier's note). */
    const char *raw = getenv("VELO_CORES");
    if (raw == NULL || raw[0] == '\0') {
        return 1;
    }
    /* A leading '-' gets its own message; the digits-only parse refuses it
     * (and '+' and blanks) as the CLI does. */
    if (raw[0] == '-') {
        VELO_WARNING("VELO_CORES=\"%s\" is negative; running on one core", raw);
        return 1;
    }
    uint32_t parsed = 0;
    if (!velo_parse_decimal(raw, &parsed)) {
        VELO_WARNING("VELO_CORES=\"%s\" is not a number; running on one core",
                     raw);
        return 1;
    }
    unsigned long v = parsed;
    if (v == 0) {
        /* The CLI REFUSES --cores 0 outright (the spec's validator, before
         * anything runs); an emitted binary has no option parser to refuse
         * with, so the env spelling says so and runs single-core — the one
         * place the two spellings cannot be identical, named here. */
        VELO_WARNING("VELO_CORES=0 is not a core count; running on one core");
        return 1;
    }
    if (v > VELO_CONFIG_MAX_SCHEDULERS) {
        VELO_WARNING("VELO_CORES=%lu clamped to %u (the scheduler ceiling)", v,
                     VELO_CONFIG_MAX_SCHEDULERS);
        v = VELO_CONFIG_MAX_SCHEDULERS;
    }
    return (uint32_t)v;
}

static void *
cluster_thread_main(void *arg)
{
    velo_engine_run((struct velo_engine *)arg);
    return NULL;
}

/* Did the run END ON ITS OWN, rather than being asked to stop? Only then
 * is a parked task a deadlock (a stop leaves tasks parked by design). */
static bool
cluster_drained(const velo_lang_cluster_t *cluster)
{
    return !velo_engine_global_shutdown_requested() &&
           cluster->engines != NULL && cluster->engines[0] != NULL &&
           !atomic_load(&cluster->engines[0]->should_terminate);
}

/* Is @p entry parked? Every wake rewrites sched_state to READY. */
static bool
entry_parked(const velo_task_header_t *entry)
{
    return entry != NULL &&
           (entry->sched_state == VELO_TASK_STATUS_BLOCKED ||
            entry->sched_state == VELO_TASK_STATUS_BLOCKED_RECEIVE);
}

/* The run filter of the quiescence list: a channel armed on one of THIS
 * run's ordinary cores (velo_chan_set_drop_on_close tags it with the arming
 * scheduler's id; live schedulers' ids are unique, and the run forgets its
 * tags before its ids can be reused). */
static bool
cluster_owns_tag(uint32_t tag, void *ctx)
{
    const velo_lang_cluster_t *cluster = ctx;
    for (uint32_t i = 0; i < cluster->cores; i++) {
        if (cluster->scheds[i] != NULL &&
            cluster->scheds[i]->header.task_id == tag) {
            return true;
        }
    }
    return false;
}

/* THE NO-RECEIVER RULE, as QUIESCENCE. A
 * request call still QUEUED when the run is quiescent — every task parked,
 * nothing can wake one — with its ENTRY parked (the owner joining,
 * ultimately: a run whose main returned is finished) will never be
 * received unless failing some OTHER call wakes its receiver. The EXACT
 * pass fails only the calls on channels no live task may still receive on
 * (velo_chan_rx_held: the checker's receive summary, held by the minting
 * task and counted per spawned receiver); a program whose receives the
 * summary cannot track holds every channel, so its exact pass fails
 * nothing. When the exact pass fails nothing the run is still quiescent,
 * and the coarse pass fails EVERY queued call (the askers fault, as at a
 * close) rather than report the deadlock. A resource that returned while
 * a SUCCESSOR could still come (DEC-207-7 (a)) is never quiescent: the
 * supervisor that would spawn it is runnable. True = calls were failed, so
 * the run goes on. */
static bool
cluster_fail_unreceivable(velo_lang_cluster_t *cluster)
{
    if (!cluster_drained(cluster) || !entry_parked(cluster->entry)) {
        return false;
    }
    return velo_chan_quiesce_drop(cluster_owns_tag, cluster, true) > 0 ||
           velo_chan_quiesce_drop(cluster_owns_tag, cluster, false) > 0;
}

/* The finalizer a cluster's deadlock queues on the entry's home core:
 * the cross-core twin of velo_lang_cluster_settle_deadlock's terminate,
 * applied on the home thread (a parked task's registrations are its home
 * scheduler's owner-only state). */
#define LANG_CLUSTER_SETTLER_TASK_TYPE 0x46 /* 'F' (finalize) */

typedef struct {
    velo_task_header_t header;
    velo_lang_cluster_t *cluster;
} cluster_settler_t;

static velo_task_status_t
cluster_settler_run(velo_task_header_t *self)
{
    cluster_settler_t *s = VELO_CONTAINER_OF(self, cluster_settler_t, header);
    uint32_t on_mailbox = 0;
    uint32_t on_future = 0;

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    /* A wake from outside the group (none is expected at a proven
     * quiescence) leaves nothing to finalize. */
    if (!entry_parked(s->cluster->entry)) {
        VELO_TASK_SUCCEED(self);
    }
    velo_scheduler_parked_counts(velo_scheduler_self(), &on_mailbox,
                                 &on_future);
    /* At least 1: the stuck entry proves the deadlock (see the single-core
     * census in velo_lang_cluster_settle_deadlock). */
    s->cluster->finalized =
        on_mailbox + on_future > 0 ? on_mailbox + on_future : 1u;
    velo_task_terminate_local(s->cluster->entry);
    VELO_TASK_SUCCEED(self);

terminate:
    /* A stop before it ran: the run is ending anyway, nothing to undo. */
    return VELO_TASK_STATUS_SUCCESS;
}

/* THE DEADLOCK across cores, FINALIZED: the run is quiescent with its
 * entry parked and no call left to fail, so cancel the entry and let its
 * cleanup cancel and join its whole tree on every core, as one core does.
 * The terminate cannot be applied from here (this thread may be any
 * member), so a settler task is queued on the entry's home core — a
 * foreign enqueue the member's own wake counts. ONCE per run: a cleanup
 * that itself deadlocks ends the group at the next quiescence, its tasks
 * abandoned to the teardown (counted by velo_termination_abandoned). True =
 * the settler was queued. */
static bool
cluster_finalize_deadlock(velo_lang_cluster_t *cluster)
{
    if (cluster->finalize_queued || !cluster_drained(cluster) ||
        !entry_parked(cluster->entry)) {
        return false;
    }
    uint32_t home = VELO_TASK_SCHED_ID(cluster->entry->task_id);
    if (home >= cluster->cores || cluster->scheds[home] == NULL) {
        return false;
    }
    cluster_settler_t *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return false; /* the group's abandon path, which still reports it */
    }
    velo_task_header_init(&s->header, LANG_CLUSTER_SETTLER_TASK_TYPE,
                          cluster_settler_run);
    s->cluster = cluster;
    s->header.sched_state = VELO_TASK_STATUS_READY;
    cluster->finalize_queued = true;
    velo_scheduler_queue_task(cluster->scheds[home], &s->header);
    velo_task_release(&s->header); /* the queue holds its own */
    return true;
}

/* The termination group's quiescence hook (cores > 1): the same rule at
 * the group's detection, then the deadlock's finalize. Runs under the
 * group's hook mutex with every member passive. */
static bool
cluster_quiesce_hook(void *ctx)
{
    velo_lang_cluster_t *cluster = ctx;
    return cluster_fail_unreceivable(cluster) ||
           cluster_finalize_deadlock(cluster);
}

/* Free everything @p cluster holds except the caller's core-0 scheduler,
 * joining any threads already spawned. Safe on every partial-boot state
 * (calloc'd arrays; creation order is the field order). ORDER: the
 * ordinary cores' threads are joined first (they end together at the
 * group's detection, or on the stop request the caller sent), THEN the
 * tier's staged shutdown (run_cluster's step 5: while an ordinary core
 * lives it may still dispatch to the tier, so the tier parks until the
 * last one is gone), and only then does any scheduler the lanes hang off
 * die. The booted count is cleared after the join, when no thread can
 * place any more. */
static void
cluster_teardown(velo_lang_cluster_t *cluster, uint32_t n_scheds,
                 uint32_t n_engines)
{
    /* Before anything dies: a stop's wake walks the scheduler registry. */
    velo_stop_signal_engines_gone();
    /* (velo_lang_cluster_shutdown_join joins the members itself first —
     * it must read the group's abandoned total between the join and the
     * free below — so this loop is a no-op on that path; keep both.) */
    for (uint32_t i = 1; i <= cluster->threads_live; i++) {
        (void)velo_thread_join(&cluster->threads[i]);
    }
    cluster->threads_live = 0;
    atomic_store_explicit(&g_lang_cluster_booted_cores, 0,
                          memory_order_relaxed);
    /* The discrimination lines: one per
     * core, read after its thread ended, so a cluster whose children were
     * never placed — a lost REMOTE bit, a neutered SPAWN arm — shows as
     * every count but core 0's at zero while every checksum still passes.
     * The `cores_boot_line` system row asserts two cores ran. INFO, like
     * the boot line. */
    if (cluster->cores > 1) {
        for (uint32_t i = 0; i < n_scheds; i++) {
            if (cluster->scheds[i] != NULL) {
                VELO_INFO(
                    "lang cluster: core %u ran %llu task slices", i,
                    (unsigned long long)cluster->scheds[i]->dispatch_count);
            }
        }
    }
    velo_extern_tier_shutdown_join(&cluster->tier);
    for (uint32_t i = 0; i < n_engines; i++) {
        velo_engine_destroy(cluster->engines[i]);
    }
    for (uint32_t i = 1; i < n_scheds; i++) {
        velo_scheduler_destroy(cluster->scheds[i]);
    }
    /* After the schedulers: their destroy detached each member (either
     * order is legal per termination.h; this is run_cluster's). */
    velo_termination_destroy(cluster->group);
    free(cluster->threads);
    free((void *)cluster->engines);
    free((void *)cluster->scheds);
    memset(cluster, 0, sizeof(*cluster));
}

bool
velo_lang_cluster_boot(velo_lang_cluster_t *cluster, velo_scheduler_t *core0,
                       uint32_t cores, uint32_t tier_count)
{
    if (cluster == NULL) {
        return false;
    }
    memset(cluster, 0, sizeof(*cluster));
    /* A new run: the last run's settle proof does not cover its tasks. */
    velo_task_settle_set_proved(NULL, 0);
    cluster->noreturn_claims = velo_extern_pool_noreturn_claims();
    if (core0 == NULL) {
        VELO_FATAL("lang cluster: no core-0 scheduler");
        return false;
    }
    /* Before the tier and the cores: the one point both backends and the
     * single-core shape all pass with no scheduler thread running. A launcher
     * that failed to start is reported by each spawn. */
    (void)velo_launcher_hook_boot();
    /* Virtual time is deterministic on one core only (timer.h); the CLI and
     * the native boot say so before they get here. */
    if (cores == 0 || velo_clock_is_virtual()) {
        cores = 1;
    }
    if (cores > VELO_CONFIG_MAX_SCHEDULERS ||
        tier_count > VELO_CONFIG_MAX_SCHEDULERS - cores) {
        VELO_FATAL("lang cluster: %u cores + %u dedicated schedulers exceed "
                   "the %u-scheduler ceiling",
                   cores, tier_count, VELO_CONFIG_MAX_SCHEDULERS);
        return false;
    }
    if (cores > 1 && (uint32_t)core0->header.task_id != 0) {
        /* The single-core shape tolerates any id (its tier-less boot always
         * did); a cluster needs the contiguity the tier and the placement
         * cursor index by. */
        VELO_FATAL("lang cluster: core 0 holds scheduler id %u, not 0 — a "
                   "multi-core lang run boots only in a fresh process (see "
                   "lang_cluster.h)",
                   (uint32_t)core0->header.task_id);
        return false;
    }

    /* Before the scheduler threads start: a table grown later waits on
     * an RCU grace period while every thread is held up in open/accept. */
    (void)velo_thread_grow_fd_table(VELO_LANG_FD_TABLE_SLOTS);

    cluster->scheds =
        (velo_scheduler_t **)calloc(cores, sizeof(*cluster->scheds));
    cluster->engines =
        (struct velo_engine **)calloc(cores, sizeof(*cluster->engines));
    cluster->threads = calloc(cores, sizeof(*cluster->threads));
    if (cluster->scheds == NULL || cluster->engines == NULL ||
        cluster->threads == NULL) {
        VELO_FATAL("lang cluster: bookkeeping allocation failed");
        cluster_teardown(cluster, 0, 0);
        return false;
    }
    cluster->scheds[0] = core0;
    cluster->cores = cores;

    /* 1. The extra ordinary schedulers, registered at ids 1..cores-1
     * (velo_worker_attach populates the registry — work-stealing, delivery
     * and placement all walk g_velo_schedulers[] by id). The attach loop's
     * thread-local side effect is unwanted; the caller re-attaches core 0
     * after the boot, exactly as after the tier's. */
    uint32_t n_scheds = 1;
    for (uint32_t i = 1; i < cores; i++) {
        cluster->scheds[i] = velo_scheduler_create();
        if (cluster->scheds[i] == NULL) {
            VELO_FATAL("lang cluster: scheduler %u creation failed (id space "
                       "full or out of memory)",
                       i);
            cluster_teardown(cluster, n_scheds, 0);
            return false;
        }
        n_scheds++;
        velo_worker_attach(cluster->scheds[i]);
        if ((uint32_t)cluster->scheds[i]->header.task_id != i) {
            VELO_FATAL("lang cluster: scheduler landed at id %u, expected %u "
                       "(non-contiguous id space)",
                       (uint32_t)cluster->scheds[i]->header.task_id, i);
            cluster_teardown(cluster, n_scheds, 0);
            return false;
        }
    }

    /* 2. The dedicated tier above the cores: it sizes EVERY host's bus
     * table to the whole cluster, primes the pool with (cores, tier) and
     * starts its own threads. A tier-less single-core boot is the
     * historical no-op. Leaves this thread unbound. */
    if (!velo_extern_tier_boot_above(&cluster->tier, cluster->scheds, cores,
                                     tier_count)) {
        cluster_teardown(cluster, n_scheds, 0);
        return false;
    }
    cluster->total = cores + cluster->tier.count;
    if (cores > 1 && cluster->tier.count == 0) {
        /* No tier sized the tables: do it here, before any thread starts
         * (the written-once invariant). The tier-less single-core boot
         * keeps its unsized table — the historical shape. */
        for (uint32_t i = 0; i < cores; i++) {
            if (!velo_scheduler_set_cluster_size(cluster->scheds[i], cores)) {
                VELO_FATAL("lang cluster: bus-table sizing failed for "
                           "scheduler %u",
                           i);
                cluster_teardown(cluster, n_scheds, 0);
                return false;
            }
        }
    }
    velo_worker_unbind();

    /* 3. The engines. Single-core, tier-less: velo_lang_vm_run's
     * historical engine — the same calls with the same arguments (routing
     * 1, no steal domain call; it is now created before the caller re-
     * attaches core 0, which velo_engine_create does not read). With
     * a tier or more cores: ROUTING domain = total (dispatch reaches the
     * dedicated schedulers), STEAL domain = the ordinary cores (1 beside
     * a tier, as before — this core must never steal a dedicated
     * scheduler's queued extern jobs). Language children are queued READY
     * and are never stolen either way; the steal domain only shapes idle
     * probing. */
    uint32_t n_engines = 0;
    for (uint32_t i = 0; i < cores; i++) {
        cluster->engines[i] =
            (cluster->total > 1)
                ? velo_engine_create(cluster->scheds[i], cluster->total, i)
                : velo_engine_create(cluster->scheds[i], 1, 0);
        if (cluster->engines[i] == NULL) {
            VELO_FATAL("lang cluster: engine %u creation failed", i);
            cluster_teardown(cluster, n_scheds, n_engines);
            return false;
        }
        n_engines++;
        if (cluster->total > 1) {
            velo_engine_set_steal_domain(cluster->engines[i], cores);
        }
    }
    int32_t *cpus = velo_cpu_affinity_assign(cores);
    if (cpus != NULL) {
        for (uint32_t i = 0; i < cores; i++) {
            velo_engine_set_cpu(cluster->engines[i], cpus[i]);
        }
        free(cpus);
    }

    /* 4. The ordinary cores' termination group: every
     * member enrolled BEFORE any member's engine thread starts (the member
     * count is the detector's quorum). Core 0 is a member too — the caller
     * runs it, and its engine returning is how the caller learns the
     * program ended. Single-core: NO group — its idle exit is the
     * program's termination, byte-identical to before (DEC-449-4). */
    if (cores > 1) {
        cluster->group = velo_termination_create(cores);
        if (cluster->group == NULL ||
            !velo_termination_set_quiesce_hook(cluster->group,
                                               cluster_quiesce_hook, cluster)) {
            VELO_FATAL("lang cluster: termination group allocation failed");
            cluster_teardown(cluster, n_scheds, n_engines);
            return false;
        }
        for (uint32_t i = 0; i < cores; i++) {
            if (!velo_termination_add(cluster->group, cluster->scheds[i])) {
                VELO_FATAL("lang cluster: termination group enrolment "
                           "failed for scheduler %u",
                           i);
                cluster_teardown(cluster, n_scheds, n_engines);
                return false;
            }
        }
    }

    /* All the stop's wake walks now exists, no member runs yet, and the fork
     * and the fd table's growth are behind: this is the run's second thread. */
    velo_stop_signal_watch();

    /* 5. Ignition for cores 1..cores-1; core 0 is the caller's. The
     * placement cursor's readers are these threads and the caller's, so
     * the booted count is published before the first spawn. */
    atomic_store_explicit(&g_lang_cluster_booted_cores, cores,
                          memory_order_relaxed);
    for (uint32_t i = 1; i < cores; i++) {
        if (velo_thread_spawn_sized(&cluster->threads[i], cluster_thread_main,
                                    cluster->engines[i],
                                    VELO_CONFIG_SCHEDULER_STACK_BYTES) != 0) {
            VELO_FATAL("lang cluster: thread spawn failed for scheduler %u "
                       "(the realistic refusal: thread or memory limits)",
                       i);
            /* The started members must be told to stop (they would park
             * passive forever waiting for a quorum that never forms);
             * cluster_teardown joins them. */
            for (uint32_t j = 1; j <= cluster->threads_live; j++) {
                velo_engine_request_shutdown(cluster->engines[j]);
            }
            cluster_teardown(cluster, n_scheds, n_engines);
            return false;
        }
        cluster->threads_live = i;
    }
    if (cores > 1) {
        /* The system row's discrimination line (the tier's pattern): INFO
         * so --log-level info surfaces it without touching a quiet run. */
        VELO_INFO("lang cluster: booted %u cores%s", cores,
                  cluster->tier.count > 0 ? " + the extern tier" : "");
    }
    return true;
}

void
velo_lang_cluster_set_entry(velo_lang_cluster_t *cluster,
                            velo_task_header_t *entry)
{
    if (cluster != NULL) {
        cluster->entry = entry;
    }
    velo_stdio_watch_entry(entry);
}

uint32_t
velo_lang_cluster_settle_deadlock(velo_lang_cluster_t *cluster,
                                  velo_task_header_t *entry)
{
    if (cluster == NULL || entry == NULL || !cluster_drained(cluster)) {
        return 0;
    }
    cluster->entry = entry;
    /* Single-core, the no-receiver rule first (a cluster runs
     * it at the group's detection): fail the calls nobody can receive and
     * run on — the askers fault, their scopes unwind — until the run either
     * ends or is stuck with nothing left to fail. */
    while (cluster->cores == 1 && cluster_fail_unreceivable(cluster)) {
        velo_engine_run(cluster->engines[0]);
    }
    if (!cluster_drained(cluster)) {
        return 0;
    }
    cluster->entry_stuck = entry_parked(entry);
    if (!cluster->entry_stuck || cluster->cores != 1) {
        return 0;
    }
    uint32_t on_mailbox = 0;
    uint32_t on_future = 0;
    velo_scheduler_parked_counts(cluster->scheds[0], &on_mailbox, &on_future);
    /* The stuck entry already proves the deadlock; its own park is in
     * one of the two registries, so the census reads >= 1 — but a park in
     * no registry must not turn a deadlock into a success. */
    uint32_t parked = on_mailbox + on_future;
    if (parked == 0) {
        parked = 1;
    }
    /* Finalize: cancel the entry and drain the cancellation. A cleanup
     * that itself deadlocks just idles out again — its tasks are then
     * abandoned to the scheduler's teardown, as every parked task was
     * before (the count above is the report either way). */
    velo_task_terminate_local(entry);
    velo_engine_run(cluster->engines[0]);
    return parked;
}

uint32_t
velo_lang_cluster_shutdown_join(velo_lang_cluster_t *cluster)
{
    if (cluster == NULL || cluster->cores == 0) {
        return 0;
    }
    /* Core 0's engine has returned. At the group's detection every member
     * returned with it; if core 0 left for another reason (a stop
     * request) the rest are parked passive and must be stopped (each
     * RETIRES, DEC-449-7) or the join below never closes. */
    bool detected = cluster->entry_stuck && cluster->group != NULL &&
                    velo_termination_done(cluster->group) &&
                    cluster_drained(cluster);
    if (cluster->group != NULL && !velo_termination_done(cluster->group)) {
        for (uint32_t i = 1; i <= cluster->threads_live; i++) {
            velo_engine_request_shutdown(cluster->engines[i]);
        }
    }
    /* Join the members FIRST: each notes its abandoned count before its
     * engine returns, so the group's total is complete only after every
     * thread is joined — and must be read before the teardown frees the
     * group. */
    for (uint32_t i = 1; i <= cluster->threads_live; i++) {
        (void)velo_thread_join(&cluster->threads[i]);
    }
    cluster->threads_live = 0;
    uint32_t stranded =
        detected ? velo_termination_abandoned(cluster->group) : 0u;
    if (cluster_drained(cluster)) {
        stranded += cluster->finalized;
    }
    /* THE SETTLE PROOF (docs/async-terminate.md section 9.1): the run ended
     * on its own (the settle's precondition, whether or not it then found a
     * deadlock) and every member thread is joined, so nothing dispatches a
     * task of this run again, unless a noreturn extern thread it started is
     * still running. From here a task homed on the run's cores and torn down
     * unfinished may free what its children borrow. A stop is not a proof. */
    if (cluster_drained(cluster) &&
        velo_extern_pool_noreturn_claims() == cluster->noreturn_claims) {
        velo_task_settle_set_proved(cluster->scheds, cluster->cores);
    }
    /* Before any of this run's scheduler ids can be reused: a
     * channel a deadlocked run abandoned stays allocated, and must never
     * read as a later run's. */
    velo_chan_quiesce_forget(cluster_owns_tag, cluster);
    cluster_teardown(cluster, cluster->cores, cluster->cores);
    return stranded;
}

uint32_t
velo_lang_cluster_booted_cores(void)
{
    return atomic_load_explicit(&g_lang_cluster_booted_cores,
                                memory_order_relaxed);
}

velo_scheduler_t *
velo_lang_cluster_sched_at(uint32_t k)
{
    if (k >= velo_lang_cluster_booted_cores()) {
        return NULL;
    }
    return atomic_load_explicit(&g_velo_schedulers[k], memory_order_acquire);
}

velo_scheduler_t *
velo_lang_cluster_place(void)
{
    uint32_t cores = atomic_load_explicit(&g_lang_cluster_booted_cores,
                                          memory_order_relaxed);
    if (cores <= 1) {
        return NULL; /* the historical local spawn, unchanged */
    }
    velo_scheduler_t *self = velo_scheduler_self();
    if (self == NULL) {
        return NULL; /* not on a scheduler thread: the spawn refuses anyway */
    }
    uint32_t home = (uint32_t)self->header.task_id;
    uint32_t k = (home + 1u + tl_lang_cluster_place_cursor++) % cores;
    return atomic_load_explicit(&g_velo_schedulers[k], memory_order_acquire);
}
