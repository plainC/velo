/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main.c
 * @brief Production entry point for the Velo runtime application architecture.
 *
 * Boots the master engine cluster. With `--shell` it runs the velo shell's
 * REPL as the cluster's seed task, in this process, on every platform.
 *
 * Split by concern: this file keeps the cluster, cross-core self-test and shell
 * modes and the mode dispatch; main_lang.c the language front end and run
 * modes; main_emit.c the C emission modes. What they call across is declared
 * in main_internal.h.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

#if defined(__GLIBC__)
#include <gnu/libc-version.h>
#endif

#if defined(VELO_LIB_HAVE_TLS) && VELO_LIB_HAVE_TLS
#include <openssl/crypto.h>
#include <openssl/opensslv.h>
#endif

#include "velo/apps/builtins.h"
#include "velo/apps/daemon.h"
#include "velo/apps/debug_shell.h"
#include "velo/apps/scaffold.h"
#include "velo/apps/shell_host.h"
#include "velo/cli.h"
#include "velo/collections/ptrie.h" /* --ptrie-reserve-gb */
#include "velo/config.h"
#include "velo/core/cpu_topology.h" /* --cpu-affinity */
#include "velo/core/sync.h" /* the dedicated schedulers' shared sync pair */
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/extern_pool.h"
#include "velo/file.h"            /* velo_file_set_root */
#include "velo/hashkey.h"         /* velo_hash_init, --hash */
#include "velo/lang/checkstats.h" /* VELO_CHECK_STATS */
#include "velo/lang/codegen.h"
#include "velo/lang/front_stack.h" /* the compile modes' stack */
#include "velo/lang/gen_trace.h"   /* --trace-gen */
#include "velo/lang/par_verdict.h" /* velo_lang_par_rewrite_set */
#include "velo/lang/vm.h"          /* velo_lang_macro_set_memory_limit */
#include "velo/launcher.h"
#include "velo/macros.h" /* VELO_CONTAINER_OF-family; VELO_TASK_MAKE_ID */
#include "velo/mailbox.h"
#include "velo/memstats.h" /* VELO_MEMSTATS */
#include "velo/module.h"
#include "velo/profile.h"    /* --profile */
#include "velo/schedstats.h" /* VELO_SCHEDSTATS */
#include "velo/scheduler.h"
#include "velo/stop_signal.h"
#include "velo/task.h" /* task init + the VELO_TASK_* run_fn macros */
#include "velo/task_pipeline.h"
#include "velo/task_stdio.h"  /* velo_stdio_binary_streams */
#include "velo/termination.h" /* the ordinary cores' group (#449) */
#include "velo/text_out.h"
#include "velo/timer.h" /* velo_task_sleep_ms: the selftest's hold delay */
#include "velo/types.h" /* velo_task_status_t, velo_message_envelope_t */
#include "velo/utils/log.h"

#include "main_internal.h"

/* Array-sizing bound for a scheduler cluster; the runtime upper limit. The
 * per-option range check on --cores lives in cli_options.spec, expressed
 * against this same constant, so the documented and enforced bounds can't
 * drift apart. */
#define MAX_CORES VELO_CONFIG_MAX_SCHEDULERS

/* Structure package handed to each scheduler's OS thread */
typedef struct {
    uint32_t core_id;
    velo_engine_t *engine;
} thread_payload_t;

/* Was one of the query family asked for? */
static bool
cli_asks_query(const CliConfig *cli)
{
    return cli->outline != NULL || cli->slice != NULL || cli->facts != NULL ||
           cli->uses != NULL || cli->callers != NULL || cli->match != NULL;
}

static void *
worker_thread_main(void *arg)
{
    thread_payload_t *payload = (thread_payload_t *)arg;
    velo_engine_run(payload->engine);
    return NULL;
}

/*
 * Build an engine cluster of `num_cores` ordinary schedulers plus
 * `num_extern` DEDICATED ones at the indices above them (scheduler-scale
 * S4), optionally queue `seed` onto scheduler 0, run every core to
 * completion, and tear everything down. The domain split: ROUTING (bus
 * tables, dispatch, threads) spans all `num_cores + num_extern`
 * schedulers; the STEAL domain is `[0, num_cores)` — ordinary engines
 * probe only there, dedicated engines never steal at all (their work
 * arrives by explicit dispatch via velo_extern_pool). LIFETIME SPLIT
 * (scheduler-scale Q3, amended): ORDINARY schedulers get no
 * sync pair; they form one TERMINATION GROUP (velo/termination.h), so an
 * idle ordinary engine parks PASSIVE on its own wake and every ordinary
 * thread ends together once the group is provably quiescent — which is
 * what terminates the drain-join below (a pair on every core would park
 * them all forever and the cluster would never join; the pre-#449 idle
 * clean exit joined too, but stranded a message that arrived after a
 * core had idled out). DEDICATED schedulers share ONE sync pair, so an idle
 * dedicated engine PARKS instead of exiting (before Q3 it clean-exited ~0.3 ms
 * after boot, measured — a dispatch could then land on a scheduler no
 * thread would ever run again); it wakes on cross-core dispatch —
 * queue_task broadcasts the target's cond, and a pipeline send is
 * covered by the deep-sleep predicate's velo_scheduler_has_inbound term
 * (the broadcast alone can be sent before the consumer waits, so the
 * predicate re-checks the buses under the mutex; Q3 review) — and is
 * shut down by the staged join once every ordinary core has drained,
 * after which nothing can ORIGINATE a dispatch (already-dispatched work
 * is not drained — see step 5). Takes ownership of `seed`: the
 * reference returned by the seed's factory is released here once the
 * cluster has drained (the scheduler only holds the queue's own reference).
 * Returns 0 on success, 1 on a setup failure.
 */
static int
run_cluster_impl(uint32_t num_cores, uint32_t num_extern,
                 velo_task_header_t *seed, velo_thread_t *thread_pool,
                 thread_payload_t *payloads, velo_scheduler_t **system_topology)
{
    uint32_t total = num_cores + num_extern;
    if (total < num_cores) {
        /* Arithmetic-overflow guard — unreachable behind run_cluster's range
         * check, but this function indexes total-sized arrays and must not
         * trust its caller for memory safety. Also the analyzer-visible bail
         * the staged join needs: its `i < num_cores` loop is in-bounds only
         * because num_cores <= total (the core-riders lesson — a raw-array
         * read's bound must be provable HERE, not in the caller). */
        VELO_FATAL("run_cluster: core count overflow");
        return 1;
    }

    /* 1. Instantiate the schedulers and register them in g_velo_schedulers[].
     */
    for (uint32_t i = 0; i < total; i++) {
        system_topology[i] = velo_scheduler_create();
        if (!system_topology[i]) {
            VELO_FATAL("Failed to create scheduler %u", i);
            return 1;
        }
        velo_worker_attach(system_topology[i]);
    }
    /* The loop above exists to POPULATE the registry — work-stealing and
     * shutdown walk g_velo_schedulers[] directly, so every core must be in it
     * before any core runs. Its thread-local side effect is not wanted: this
     * thread runs none of these schedulers, and leaving it bound to the last
     * one would have it claiming a scheduler that a spawned thread is really
     * running. Each runner binds itself in velo_engine_run. */
    velo_worker_unbind();

    /* 1b. Size the cross-core bus tables — the LAZY half of the wiring
     * (scheduler-scale S1): each scheduler gets a cluster-sized table of
     * NULL lanes, and a pair's bus is minted on its first cross-core
     * send/signal, so a pair that never messages costs nothing (the eager
     * N x (N-1) mint W0 wired here measured 2.9 -> 19.4 MB at --cores 64
     * and ~87 GiB at the ~3072 target). THE WIRING ITSELF WAS MISSING for
     * the project's first two years — only tests called the pipeline
     * init, so every shipped binary refused cross-core send/signal while
     * the suite stayed green (the scheduler-scale design review's
     * headline). Failure is FATAL, not a degrade; --xcore-selftest is the
     * pin that goes red if this loop is ever lost, and it now exercises
     * the LAZY mint end to end. MUST run before the threads start (the
     * table's written-once invariant, task_pipeline.h). */
    for (uint32_t i = 0; i < total; i++) {
        if (!velo_scheduler_set_cluster_size(system_topology[i], total)) {
            VELO_FATAL("run_cluster: bus-table sizing failed (out of "
                       "memory?)");
            return 1;
        }
    }

    /* 2. Instantiate the engine runners. ROUTING domain = total (a
     * dedicated scheduler still receives its jobs over the pipeline);
     * STEAL domain = the ordinary cores for ordinary engines, 0 for
     * dedicated ones (never steal — queued extern jobs are their only
     * work). */
    for (uint32_t i = 0; i < total; i++) {
        payloads[i].core_id = i;
        payloads[i].engine = velo_engine_create(system_topology[i], total, i);
        if (!payloads[i].engine) {
            VELO_FATAL("Failed to create engine %u", i);
            return 1;
        }
        velo_engine_set_steal_domain(payloads[i].engine,
                                     (i < num_cores) ? num_cores : 0);
    }

    /* The ordinary cores only: a dedicated scheduler keeps the inherited
     * mask. */
    int32_t *cpus = velo_cpu_affinity_assign(num_cores);
    if (cpus != NULL) {
        for (uint32_t i = 0; i < num_cores; i++) {
            velo_engine_set_cpu(payloads[i].engine, cpus[i]);
        }
        free(cpus);
    }

    /* 2b. The free pool of dedicated ids, before any thread can dispatch
     * to one. Empty (count 0) when --extern-schedulers is unset. */
    if (!velo_extern_pool_init(num_cores, num_extern)) {
        VELO_FATAL("run_cluster: extern-scheduler pool init failed");
        return 1;
    }

    /* 2c. The dedicated schedulers' shared sync pair (scheduler-scale Q3:
     * hold a dedicated engine ALIVE to receive dispatch). Dedicated ONLY —
     * see the lifetime split in the function comment. Must be wired before
     * the threads start; a FATAL arm here leaks the pair exactly as it
     * leaks the schedulers above (the process is exiting). */
    velo_mutex_t *extern_mutex = NULL;
    velo_cond_t *extern_cond = NULL;
    if (num_extern > 0) {
        extern_mutex = velo_mutex_create();
        extern_cond = velo_cond_create();
        if (extern_mutex == NULL || extern_cond == NULL) {
            VELO_FATAL("run_cluster: dedicated sync-pair allocation failed");
            return 1;
        }
        for (uint32_t i = num_cores; i < total; i++) {
            velo_scheduler_set_sync(system_topology[i], extern_mutex,
                                    extern_cond);
        }
    }

    /* 2d. The ordinary cores' termination group: before the
     * threads start (the member count is the detector's quorum). The
     * dedicated schedulers are NOT members — they hold the pair above and
     * are shut down by the staged join. */
    velo_termination_t *ordinary_group = velo_termination_create(num_cores);
    if (ordinary_group == NULL) {
        VELO_FATAL("run_cluster: termination group allocation failed");
        return 1;
    }
    for (uint32_t i = 0; i < num_cores; i++) {
        if (!velo_termination_add(ordinary_group, system_topology[i])) {
            VELO_FATAL("run_cluster: termination group enrolment failed");
            return 1;
        }
    }

    /* 3. Optional seed task: the shell, the server control task, or the client
     * relay task, queued onto core 0. */
    if (seed) {
        velo_scheduler_queue_task(system_topology[0], seed);
    }

    /* What a stop's wake walks now exists. A no-op unless a shell installed. */
    velo_stop_signal_watch();

    /* 4. Ignition: fire up the execution threads. */
    for (uint32_t i = 0; i < total; i++) {
        int ret = velo_thread_spawn_sized(&thread_pool[i], worker_thread_main,
                                          &payloads[i],
                                          VELO_CONFIG_SCHEDULER_STACK_BYTES);
        if (ret != 0) {
            VELO_FATAL("Failed to create thread %u: %d", i, ret);
            return 1;
        }
    }

    /* 5. STAGED join (scheduler-scale Q3). First wait for every ORDINARY
     * core to drain and exit — together, once their termination group is
     * quiescent (a group whose cores still hold parked tasks
     * ends too, with a per-core warning) — while any of them lives, it may
     * still dispatch to a dedicated scheduler, so the dedicated engines must
     * keep parking. Once the last ordinary core is gone nothing can
     * ORIGINATE a dispatch, so request global shutdown (sets the flag,
     * then velo_scheduler_wake_all — the parked dedicated engines wake,
     * re-check the flag under the pair's mutex, and fall out) and join
     * them too. NOTE THE LIMIT of that argument (Q3 review, measured):
     * work ALREADY dispatched to a dedicated scheduler — a queued task,
     * a pending timer, a bus envelope — is DISCARDED if the shutdown
     * flag beats the dedicated engine's tick (~1-2 ms of wakeup latency
     * is the margin). Today's only dispatcher is the selftest, whose ACK
     * handshake waits out the race; S6's extern dispatch must add a
     * completion join (the caller parks on a future, so an extern job in
     * flight keeps its caller — and thus an ordinary core — alive) or a
     * drain-before-shutdown here. The lost-WAKEUP shape, by contrast, is
     * closed: the flag is set BEFORE the broadcast, and the deep-sleep
     * predicate re-checks it under the same mutex before committing to
     * the wait. This is the SAME request-then-join-a-bounded-set shape
     * tier_teardown carries (extern_tier.c keeps its own copy of these
     * Q3a shapes by design), so it clears the flag after the join for
     * the same reason (Q-TIER-RESIDUE): a later engine generation in
     * this process must not inherit a request aimed at THESE threads.
     * One cluster per process holds for the CLI today, but the clear
     * makes the shape correct rather than correct-by-usage. */
    for (uint32_t i = 0; i < num_cores; i++) {
        int ret = velo_thread_join(&thread_pool[i]);
        if (ret != 0) {
            VELO_FATAL("Failed to join thread %u: %d", i, ret);
            return 1;
        }
    }
    if (num_extern > 0) {
        velo_engine_request_global_shutdown();
        for (uint32_t i = num_cores; i < total; i++) {
            int ret = velo_thread_join(&thread_pool[i]);
            if (ret != 0) {
                VELO_FATAL("Failed to join thread %u: %d", i, ret);
                return 1;
            }
        }
        velo_engine_clear_global_shutdown(); /* see the comment above */
    }

    velo_stop_signal_engines_gone();

    /* 6. Graceful teardown of the resource allocations. The buses go first,
     * while every scheduler they hang off is still alive. */
    velo_pipeline_destroy((int)total);
    for (uint32_t i = 0; i < total; i++) {
        velo_engine_destroy(payloads[i].engine);
        velo_scheduler_destroy(system_topology[i]);
    }
    /* The pair outlives every scheduler that points at it (destroy order
     * above); NULL-safe when num_extern was 0. */
    velo_cond_destroy(extern_cond);
    velo_mutex_destroy(extern_mutex);
    /* After the schedulers: their destroy detached each member. The exit
     * status deliberately ignores velo_termination_abandoned (DEC-449-3):
     * the per-core warnings already named the deadlock, and the commands
     * that boot this cluster keep their own status contracts. */
    velo_termination_destroy(ordinary_group);

    /* Release the seed task's creation reference. The scheduler dropped the
     * queue's reference when the task terminated (or when its queue was drained
     * during teardown above), so this frees it. */
    if (seed) {
        velo_task_destroy(seed);
    }

    VELO_INFO("Engine cluster finished cleanly");
    return 0;
}

/*
 * Build an engine cluster of `num_cores` schedulers (see run_cluster_impl).
 * The per-core bookkeeping arrays moved OFF THE STACK when the scheduler
 * ceiling rose 64 -> 4096 (scheduler-scale S3): MAX-sized stack arrays
 * would be ~150 KB of frame — the one raise cost class that CRASHES
 * rather than costing BSS — and are heap blocks sized to the ACTUAL
 * cluster instead. FATAL boot paths inside the impl still return through
 * here, so the arrays are freed on every exit.
 */
static int
run_cluster(uint32_t num_cores, uint32_t num_extern, velo_task_header_t *seed)
{
    /* Defensive bound: the per-option range checks live in the CLI spec,
     * but the cores + externs SUM has no single option to hang a check on,
     * and this helper sizes and indexes per-core arrays and must not trust
     * its caller for memory safety. */
    if (num_cores < 1 || num_extern > MAX_CORES ||
        num_cores > MAX_CORES - num_extern) {
        VELO_FATAL("run_cluster: %u cores + %u extern schedulers out of "
                   "range (cores >= 1, sum <= %d; see --extern-schedulers)",
                   num_cores, num_extern, MAX_CORES);
        return 1;
    }
    uint32_t total = num_cores + num_extern;

    /* A bookkeeping-allocation failure below leaks `seed` exactly as the
     * impl's own FATAL boot arms do (schedulers and engines included) —
     * the process is exiting on every such path. */
    velo_thread_t *thread_pool = calloc(total, sizeof(*thread_pool));
    thread_payload_t *payloads = calloc(total, sizeof(*payloads));
    velo_scheduler_t **system_topology =
        (velo_scheduler_t **)calloc(total, sizeof(*system_topology));
    int rc = 1;
    if (thread_pool == NULL || payloads == NULL || system_topology == NULL) {
        VELO_FATAL("run_cluster: cluster bookkeeping allocation failed");
    } else {
        rc = run_cluster_impl(num_cores, num_extern, seed, thread_pool,
                              payloads, system_topology);
    }
    velo_extern_pool_fini(); /* idempotent; covers the FATAL arms too */
    free((void *)system_topology);
    free(payloads);
    free(thread_pool);
    return rc;
}

/* ========================================================================== */
/* --xcore-selftest: prove cross-core delivery through the REAL boot          */
/* ========================================================================== */

/* The pin for run_cluster's velo_pipeline_init call (which was missing for
 * the project's first two years while every test wired its own pipeline —
 * see the call site above). A unit or integration test cannot hold this:
 * they drive their own boots by construction, so only a run through the
 * actual binary can go red when main.c loses the wiring. The seed task
 * (core 0) mints and registers a messaging receiver, queues it on core 1,
 * and sends one message; the receiver prints the line the system row
 * asserts. Without the wiring the send is refused and the line never
 * appears. */

/* Task-type discriminators, visible in ps/proc output. */
#define XCORE_TASK_TYPE_SEND 7
#define XCORE_TASK_TYPE_RECV 8

/* Message types on the selftest's bus traffic (data tier — below the
 * signal base). */
#define XCORE_MSG_PROBE 1
#define XCORE_MSG_ACK 2

typedef struct {
    velo_messaging_task_header_t header;
} xcore_recv_task_t;

/* The receiver's park keeper. A mailbox park registers with nobody, so a
 * task whose only reference is the ready queue's is FREED at its own
 * VELO_TASK_BLOCK_RECEIVE (the scheduler drops the queue's ref on park) —
 * measured as a 1-in-10 abort in Debug and a heap-use-after-free under
 * NDEBUG+ASan before this keeper existed. The creation reference is held
 * HERE for the cluster's lifetime, exactly as run_cluster holds its
 * seed's, and released after the join. */
static xcore_recv_task_t *g_xcore_recv;

/* Set by the receiver before it prints; read after velo_thread_join (the
 * join is the happens-before edge), so the selftest's EXIT STATUS reflects
 * delivery — a self-test that exits 0 on failure is a trap for every hand
 * run. */
static bool g_xcore_ok;

/* Selftest routing, set by run_xcore_selftest before the boot: which
 * scheduler index receives the probe task, and how long the sender parks
 * first. The plain selftest targets core 1 with no hold; with
 * --extern-schedulers the target is the LAST DEDICATED scheduler and the
 * hold delay is what gives the Q3 hold pin its teeth (see XCORE_HOLD). */
static uint32_t g_xcore_target = 1;
static uint32_t g_xcore_hold_ms = 0;

static velo_task_status_t
xcore_recv_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);
    if (mbox == NULL) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC,
                             "xcore receiver has no mailbox");
        VELO_TASK_FAIL(self);
    }
    if (velo_task_mailbox_is_empty(mbox)) {
        /* No lost wakeup to fear: delivery (dispatch_inbound) and this park
         * both run on this task's own core, so they interleave whole. */
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
    int ack_to = env->sender_task_id;
    velo_task_mailbox_pop_discard(mbox);
    free(env);
    g_xcore_ok = true;
    velo_text_printf(stdout, "xcore selftest: ok\n");
    fflush(stdout);
    /* ACK back to the sender (review, Q3): the sender BLOCKS on this, so
     * the seed — and with it core 0 — cannot terminate before the
     * receiver has provably run. That is what makes the hold row
     * deterministic against the staged-shutdown discard race (an
     * already-dispatched task is not drained at shutdown — see
     * run_cluster_impl step 5). Best-effort: a refused ACK surfaces as
     * the sender's receive timeout, with its own FAILED line. */
    (void)velo_task_send((int)VELO_TASK_INDEX(self->task_id), ack_to,
                         XCORE_MSG_ACK, NULL, 0);
    VELO_TASK_SUCCEED(self);
}

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* Messaging tier: the sender parks for the receiver's ACK (see below), so
 * it needs a mailbox of its own. ack_waits counts the 50 ms wait windows
 * spent on that park (core 0 is deliberately pairless, so a wait's own
 * timer is what wakes it — short windows keep the wall time near the
 * ACK's actual arrival while the window count keeps the 2 s ceiling a
 * contended box needs). */
typedef struct {
    velo_messaging_task_header_t header;
    uint32_t ack_waits;
} xcore_send_task_t;

VELO_TASK_STATES_4(XCORE_HOLD, XCORE_SEND, XCORE_ACK, XCORE_FINISH);

static velo_task_status_t
xcore_send_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_4(self, XCORE_HOLD, XCORE_SEND, XCORE_ACK,
                            XCORE_FINISH);

XCORE_HOLD_label:
    /* The HOLD delay (dedicated variant only): park well past the window
     * in which a pre-Q3 dedicated engine had already clean-exited
     * (~0.3 ms measured; the delay is ~150x that), so the dispatch below
     * can only succeed if the dedicated engine is genuinely HELD parked
     * and woken by the cross-core broadcast — the teeth of the hold pin.
     * Zero (no park at all) for the plain 2-core selftest. */
    if (g_xcore_hold_ms > 0) {
        self->user_state = XCORE_SEND;
        return velo_task_sleep_ms(self, g_xcore_hold_ms);
    }
    /* fall through */

XCORE_SEND_label: {
    /* Mint the receiver HERE, not before boot: the target scheduler exists
     * only once run_cluster has built the cluster this task is seeded
     * into. The target probe comes BEFORE the register, so no failure arm
     * ever leaves a registered slot naming freed memory. */
    if (g_velo_schedulers[g_xcore_target] == NULL) {
        velo_text_printf(stderr, "xcore selftest: FAILED (no target core %u)\n",
                         g_xcore_target);
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC, "no target core");
        VELO_TASK_FAIL(self);
    }
    xcore_recv_task_t *recv = calloc(1, sizeof(*recv));
    if (recv == NULL) {
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        VELO_TASK_FAIL(self);
    }
    velo_messaging_task_header_init(&recv->header, XCORE_TASK_TYPE_RECV,
                                    xcore_recv_run);
    if (velo_task_mailbox_of(&recv->header.base) == NULL) {
        /* The ring allocation failed and the init left the task LIGHT — a
         * refused send here would otherwise blame the pipeline wiring. */
        free(recv);
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_OUT_OF_MEMORY,
                             "receiver mailbox allocation failed");
        VELO_TASK_FAIL(self);
    }
    int rid = velo_task_register(&recv->header.base);
    if (rid <= 0) {
        velo_text_printf(stderr, "xcore selftest: FAILED (no registry slot)\n");
        velo_task_release(&recv->header.base);
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC, "no registry slot");
        VELO_TASK_FAIL(self);
    }
    /* READY before queue: (a) the first dispatch enters the ENTRY macro's
     * READY arm; (b) it is what
     * gives the PIN its teeth — velo_scheduler_steal takes only INIT-state
     * tails, so a READY task cannot be stolen back to core 0, where the
     * send would take the local-mailbox shortcut and print `ok` with the
     * pipeline un-wired. queue_task binds the home; no hand MAKE_ID. */
    recv->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(g_velo_schedulers[g_xcore_target],
                              &recv->header.base);
    /* The creation reference is NOT dropped: it is the park keeper (see
     * g_xcore_recv). run_xcore_selftest releases it after the join. */
    g_xcore_recv = recv;

    int sid = velo_task_register(self);
    if (sid <= 0) {
        velo_text_printf(stderr, "xcore selftest: FAILED (no registry slot)\n");
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC, "no registry slot");
        VELO_TASK_FAIL(self);
    }
    uint64_t payload = 42;
    if (!velo_task_send(sid, rid, XCORE_MSG_PROBE, &payload, sizeof payload)) {
        velo_text_printf(
            stderr, "xcore selftest: FAILED (cross-core send refused — the "
                    "boot did not wire the pipeline)\n");
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC,
                             "cross-core send refused");
        VELO_TASK_FAIL(self);
    }
    /* Block for the receiver's ACK (review, Q3): while this task is
     * parked, core 0 stays in the cluster, so the staged shutdown cannot
     * fire before the receiver has provably run — the determinism the
     * hold row needs in BOTH directions (an already-dispatched task is
     * discarded at shutdown; see run_cluster_impl step 5). Ceiling-
     * bounded so a lost ACK is a loud FAILED, never a hang. */
    self->user_state = XCORE_ACK;
    return velo_task_receive_timeout(self, 50);
}

XCORE_ACK_label: {
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);
    if (mbox == NULL || velo_task_mailbox_is_empty(mbox)) {
        xcore_send_task_t *st =
            VELO_CONTAINER_OF(self, xcore_send_task_t, header.base);
        if (mbox != NULL && ++st->ack_waits < 40) { /* 40 x 50 ms = 2 s */
            self->user_state = XCORE_ACK;
            return velo_task_receive_timeout(self, 50);
        }
        velo_text_printf(stderr,
                         "xcore selftest: FAILED (no ACK within 2 s)\n");
        VELO_RAISE_EXCEPTION(self, VELO_ERROR_GENERIC, "no ACK");
        VELO_TASK_FAIL(self);
    }
    velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);
    velo_task_mailbox_pop_discard(mbox);
    free(env);
    if (g_xcore_hold_ms == 0) {
        VELO_TASK_SUCCEED(self);
    }
    /* Hold ~20 ms more (review, Q3): the dedicated engine has finished
     * the receiver and must have RE-PARKED by the time core 0 drains, so
     * the staged shutdown deterministically exercises the park->wake->
     * exit path — losing the shutdown half is then a certain hang, not a
     * 77% one. */
    self->user_state = XCORE_FINISH;
    return velo_task_sleep_ms(self, 20);
}

XCORE_FINISH_label:
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* Boot a REAL 2-core cluster through run_cluster and prove one cross-core
 * delivery. The exit status reflects delivery (g_xcore_ok), not just the
 * cluster's clean shutdown; the system row additionally asserts the
 * receiver's printed line, which no un-wired boot can produce.
 *
 * With `--extern-schedulers N` (the Q3 HOLD variant) the probe instead
 * targets the LAST DEDICATED scheduler, and the sender first parks 50 ms —
 * far past the ~0.3 ms window in which a pre-Q3 dedicated engine had
 * already clean-exited — so the printed `ok` proves the dedicated engine
 * was HELD parked, woken by the dispatch broadcast, and shut down by the
 * staged join afterwards (the run would HANG there instead if the
 * shutdown half were lost). */
static int
run_xcore_selftest(uint32_t num_extern)
{
    xcore_send_task_t *send = calloc(1, sizeof(*send));
    if (send == NULL) {
        return 1;
    }
    if (num_extern > 0) {
        g_xcore_target = 2 + num_extern - 1;
        g_xcore_hold_ms = 50;
    }
    velo_messaging_task_header_init(&send->header, XCORE_TASK_TYPE_SEND,
                                    xcore_send_run);
    if (velo_task_mailbox_of(&send->header.base) == NULL) {
        /* The ACK wait needs the mailbox; without it the run would only
         * fail 2 s later on the timeout. */
        free(send);
        return 1;
    }
    send->header.base.sched_state = VELO_TASK_STATUS_READY;
    int rc = run_cluster(2, num_extern, &send->header.base);
    if (g_xcore_recv != NULL) {
        /* The cluster joined, so the receiver ran to completion (or the
         * teardown drained it); drop the park keeper's reference. */
        velo_task_destroy(&g_xcore_recv->header.base);
        g_xcore_recv = NULL;
    }
    if (rc == 0 && !g_xcore_ok) {
        /* The mirror of the exit-0-on-failure trap: a silent exit 1 makes
         * every hand run start from nothing (review nit). The racy arms
         * above print their own FAILED lines; this covers "the cluster
         * ran clean but delivery never happened". */
        velo_text_printf(stderr, "xcore selftest: FAILED (no delivery)\n");
    }
    return (rc != 0 || !g_xcore_ok) ? 1 : 0;
}

#if !defined(_WIN32)

/* A write to a socket (plain or TLS) whose peer has already closed raises
 * SIGPIPE, whose default disposition kills the process outright rather than
 * letting the write return EPIPE for the caller to handle -- verified with
 * strace on both a TLS write and a plain socket write.
 * Called once, from main, before any mode can reach a socket write: a
 * velo-written program, a shell line and a script all can. */
static void
ignore_broken_pipe(void)
{
    signal(SIGPIPE, SIG_IGN);
}

#endif /* !_WIN32 */

/* Runs a task of the velo shell to its end; the exit code is its status. A
 * `dbg` session it left ends here, since no later line can. */
static int
run_shell_task(const CliConfig *cli, velo_task_header_t *task)
{
    if (task == NULL) {
        velo_text_printf(stderr, "velo: cannot start the shell\n");
        return 126;
    }
    int rc = run_cluster((uint32_t)cli->num_cores, 0, task);
    velo_apps_debug_shell_shutdown();
    int stop = velo_stop_signal_finish();
    if (stop != 0 || rc != 0) {
        return stop != 0 ? stop : rc;
    }
    /* A line that faults never reports, and must not read as a success. */
    return velo_apps_shell_status_noted() ? (int)velo_apps_shell_last_status()
                                          : 126;
}

/* `--shell-cmd`: one line on this process's own streams, in the velo shell. */
static int
run_shell_cmd(const CliConfig *cli)
{
    (void)velo_stop_signal_install();
    velo_launcher_request();
    (void)velo_launcher_boot();
    return run_shell_task(cli, velo_apps_shell_exec_create(
                                   cli->shell_cmd, (uint32_t)cli->num_cores));
}

/* `--shell`: the REPL, in this process, on every platform. A Ctrl-C is the
 * running line's (velo_apps_shell_catch_interrupts); the session's end is the
 * process's, with `exit`'s status or, at EOF, the last line's, unless a signal
 * stopped it. */
static int
run_shell_repl(const CliConfig *cli)
{
    /* Logs go to stderr, so none lands in the middle of a line's output. */
    g_velo_log_stream = stderr;
    (void)velo_stop_signal_install();
    velo_apps_shell_catch_interrupts();
    velo_task_header_t *task =
        velo_apps_shell_repl_create((uint32_t)cli->num_cores);
    if (task == NULL) {
        velo_text_printf(stderr, "velo: cannot start the shell\n");
        return 1;
    }
    /* No dedicated schedulers: --extern-schedulers is the plain cluster's. */
    int rc = run_cluster((uint32_t)cli->num_cores, 0, task);
    if (rc == 0) {
        rc = (int)velo_apps_shell_last_status();
    }
    velo_apps_debug_shell_shutdown();
    int stop = velo_stop_signal_finish();
    return stop != 0 ? stop : rc;
}

/* Extension that marks a Velo shell script (a file of shell-command lines). */
#define VELO_SCRIPT_EXT ".velosh"

/* Extension that marks a domain.velo language program. */
#define VELO_LANG_EXT ".velo"

static bool
has_suffix(const char *str, const char *suffix)
{
    size_t len_str = strlen(str);
    size_t len_suf = strlen(suffix);
    return len_str >= len_suf && strcmp(str + len_str - len_suf, suffix) == 0;
}

/* Run a Velo shell script non-interactively, on the velo shell. Script mode is
 * selected by the file's extension. Returns the process exit code. */
static int
run_script(const CliConfig *cli)
{
    if (!has_suffix(cli->script_path, VELO_SCRIPT_EXT)) {
        velo_text_printf(stderr,
                         "velo: '%s': not a Velo script (expected a %s file)\n",
                         cli->script_path, VELO_SCRIPT_EXT);
        return 1;
    }

    (void)velo_stop_signal_install();
    velo_launcher_request();
    (void)velo_launcher_boot();
    return run_shell_task(cli, velo_apps_shell_script_create(
                                   cli->script_path, (uint32_t)cli->num_cores));
}

static void
log_version_info(void)
{
#if defined(__GLIBC__)
    VELO_INFO("Velo version %s (glibc static %d.%d, dynamic %s)", VELO_VERSION,
              __GLIBC__, __GLIBC_MINOR__, gnu_get_libc_version());
#elif defined(_WIN32)
    VELO_INFO("Velo version %s (Windows)", VELO_VERSION);
#else
    VELO_INFO("Velo version %s", VELO_VERSION);
#endif

#if defined(VELO_LIB_HAVE_TLS) && VELO_LIB_HAVE_TLS
    const char *ssl_runtime = OpenSSL_version(OPENSSL_VERSION);
#if defined(OPENSSL_VERSION_TEXT)
    if (strcmp(ssl_runtime, OPENSSL_VERSION_TEXT) != 0) {
        VELO_INFO("Crypto/SSL: %s (built with %s)", ssl_runtime,
                  OPENSSL_VERSION_TEXT);
    } else {
        VELO_INFO("Crypto/SSL: %s", ssl_runtime);
    }
#else
    VELO_INFO("Crypto/SSL: %s", ssl_runtime);
#endif
#endif
}

typedef int (*compile_mode_fn_t)(const CliConfig *cli);

/* The `.velo` modes that compile and never run the program, or NULL for a
 * run. All of one sits on the compiler's stack, since it calls the plan
 * builders and dumps directly as well as the self-hopping entry points; a run
 * keeps the host thread, which is where the VM runs. */
static compile_mode_fn_t
compile_mode_of(const CliConfig *cli)
{
    return cli->include_flags       ? run_include_flags
           : cli->link_libs         ? run_link_libs
           : cli->why_not_rewind    ? run_why_not_rewind
           : cli->why_pinned        ? run_why_pinned
           : cli->why_parallel      ? run_why_parallel
           : cli->dump_cancel_plan  ? run_dump_cancel_plan
           : cli->dump_exit_plan    ? run_dump_exit_plan
           : cli->dump_fault_plan   ? run_dump_fault_plan
           : cli->dump_extern_plan  ? run_dump_extern_plan
           : cli->dump_capture_plan ? run_dump_capture_plan
           : cli->dump_gen_plan     ? run_dump_gen_plan
           : cli->dump_bytecode     ? run_dump_bytecode
#if !defined(_WIN32)
           : cli->ast_roundtrip ? run_ast_roundtrip
#endif
           : cli->emit_lib    ? run_emit_lib
           : cli->emit_module ? run_emit_module
           : cli->emit_exe    ? run_emit_exe
           : cli->emit_c      ? run_emit_c
                              : NULL;
}

typedef struct {
    compile_mode_fn_t mode;
    const CliConfig *cli;
    int rc;
} lang_mode_call_t;

static void
lang_mode_call(void *arg)
{
    lang_mode_call_t *call = arg;
    call->rc = call->mode(call->cli);
}

/* Set in a daemon's child: the request's --attach (or VELO_ATTACH) is the
 * client's, already served, and --serve is never a request's. */
static bool g_daemon_child;

static int velo_main(int argc, char *argv[]);

static int
daemon_child_main(int argc, char **argv)
{
    g_daemon_child = true;
    /* The daemon's load-time velo_hash_init read the DAEMON's environment;
     * this process reads the request's (VELO_HASH, VELO_HASH_SEED,
     * VELO_PROFILE) and draws its own key. Nothing has hashed in it yet. A
     * program process's cache
     * key holds every VELO_ variable and velo's options, so the runs it
     * serves share these settings. */
    velo_hash_state.ready = false;
    return velo_main(argc, argv);
}

/* Whether an attached request names something to run; says why not. Asked
 * by the client and again in the daemon's child, so a client that is not
 * velo (veloattach) is held to the same rule. */
static bool
attach_has_work(const CliConfig *cli)
{
    if (cli->script_path == NULL && cli->shell_cmd == NULL && !cli->shell &&
        !cli_asks_query(cli) && !cli->xcore_selftest) {
        velo_text_printf(stderr, "velo: --attach needs a program or a mode "
                                 "to run (an attached session is a later "
                                 "phase)\n");
        return false;
    }
    return true;
}

/* `--attach`: runs this invocation in the daemon (docs/daemon-design.md).
 * Returns -1 when the run stays here: Windows has no daemon yet. */
static int
run_attach(const CliConfig *cli, int argc, char *argv[])
{
    if (!attach_has_work(cli)) {
        return 1;
    }
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    return -1;
#else
    /* Everything but --attach itself, which only velo's own options may
     * spell: after the program, an argument is the program's. The strip is
     * textual; what stops a request recursing is the child's own
     * g_daemon_child, which drops attach however it was spelled. */
    char **fwd = (char **)malloc(sizeof *fwd * ((size_t)argc + 1));
    if (fwd == NULL) {
        return VELO_DAEMON_EXIT_UNREACHABLE;
    }
    int n = 0;
    bool in_options = true;
    for (int i = 0; i < argc; i++) {
        if (i > 0 && argv[i] == cli->script_path) {
            in_options = false;
        }
        if (i > 0 && in_options && strcmp(argv[i], "--attach") == 0) {
            continue;
        }
        fwd[n++] = argv[i];
    }
    fwd[n] = NULL;
    int rc = velo_apps_daemon_attach(n, fwd, cli->attach_caged);
    free((void *)fwd);
    return rc;
#endif
}

/* Whether @p flag is spelled in argv. `--serve` runs before anything a run
 * sets up (the stats hooks, the log, the runtime), so each request's child
 * starts that from a clean process. */
static bool
argv_names(int argc, char *argv[], const char *flag)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], flag) == 0) {
            return true;
        }
    }
    return false;
}

/* --serve takes nothing to run: a program or a mode belongs to a request. A
 * VELO_ATTACH the daemon inherits (a ladder's switch) is not --attach. */
static bool
serve_alone(const CliConfig *cli, int argc, char *argv[])
{
    if (argv_names(argc, argv, "--attach") || cli->script_path != NULL ||
        cli->shell_cmd != NULL || cli->shell || cli_asks_query(cli) ||
        cli->xcore_selftest || cli->new_dir != NULL || cli->list_templates) {
        velo_text_printf(stderr, "velo: --serve takes no program, mode or "
                                 "--attach (send runs with --attach)\n");
        return false;
    }
    return true;
}

int
main(int argc, char *argv[])
{
#if !defined(_WIN32)
    if (argv_names(argc, argv, "--serve")) {
        CliConfig cli;
        if (!cli_parse(&cli, argc, argv)) {
            return 1;
        }
        if (cli.serve) {
            return serve_alone(&cli, argc, argv)
                       ? velo_apps_daemon_serve(
                             daemon_child_main, (uint32_t)cli.serve_memory_mb,
                             (uint32_t)cli.serve_front_end_deadline_ms)
                       : 1;
        }
    }
#endif
    return velo_main(argc, argv);
}

/* Whether a daemon's program process may cache this run (docs/daemon-design.md,
 * "The program cache"): a plain run of a .velo program, and nothing before
 * the run that a cached run's child would not repeat (a log file, a plugin, a
 * file root) or would report differently (the opt-in front-end and memory
 * reports). Asked before anything of the run happens. */
static bool
daemon_cacheable(const CliConfig *cli)
{
    return cli->script_path != NULL &&
           has_suffix(cli->script_path, VELO_LANG_EXT) && !cli->show_version &&
           compile_mode_of(cli) == NULL && !cli_asks_query(cli) &&
           !cli->xcore_selftest && cli->shell_cmd == NULL && !cli->shell &&
           !cli->dump_tokens && !cli->dap && !cli->debug &&
           strcmp(cli->log_file, "stderr") == 0 && !cli->syslog &&
           !cli->stderr_to_syslog && cli->file_root == NULL &&
           cli->plugin_dir == NULL && getenv("VELO_MEMSTATS") == NULL &&
           getenv("VELO_CHECK_STATS") == NULL;
}

/* --profile, --hash-seed and --hash over what velo_hash_init read from the
 * environment: parsing the command line hashes nothing, so the key is still
 * unused. --profile goes first, so --hash wins over the profile's level. */
static void
apply_hash_options(const CliConfig *cli)
{
    velo_profile_t profile = VELO_PROFILE_DEFAULT;
    if (cli->profile_given && velo_profile_parse(cli->profile, &profile)) {
        velo_profile_set(profile);
    }
    uint64_t seed = 0;
    velo_hash_level_t level = (velo_hash_level_t)velo_hash_state.level;
    if (cli->hash_seed_given && velo_hash_parse_seed(cli->hash_seed, &seed)) {
        velo_hash_setup(level, true, seed);
    }
    if (cli->hash_level_given &&
        velo_hash_parse_level(cli->hash_level, &level)) {
        velo_hash_set_level(level);
    }
}

/* --macro-memory-mb, else the profile's figure: the memory budget of every
 * macro run of this process (docs/profile-design.md's table).
 * After apply_hash_options, which sets the profile. */
static void
apply_macro_memory(const CliConfig *cli)
{
    int64_t mb = cli->macro_memory_mb;
    if (!cli->macro_memory_mb_given) {
        switch (velo_profile_current()) {
        case VELO_PROFILE_HARDENED:
            mb = VELO_CONFIG_MACRO_MEMORY_MB_HARDENED;
            break;
        case VELO_PROFILE_TRUSTED:
            mb = 0; /* trusted drops the bounds whose only job is defence */
            break;
        default:
            mb = VELO_CONFIG_MACRO_MEMORY_MB;
            break;
        }
    }
    velo_lang_macro_set_memory_limit(mb << 20);
}

/* The whole of a velo run, after main has ruled out a daemon. */
static int
velo_main(int argc, char *argv[])
{
    /* The opt-in memory high-water report: first, so the arena
     * ledger sees every chunk. A single env read; off costs nothing more. */
    velo_memstats_init();
    /* The hash level and key, before anything hashes (velo/hashkey.h). */
    velo_hash_init();
    velo_stdio_binary_streams();
    /* Parse CLI arguments using the X-macro generated parser. Each option's
     * bounds are validated from its spec row; a failure is already diagnosed.
     */
    CliConfig cli;
    if (!cli_parse(&cli, argc, argv)) {
        return 1;
    }
    apply_hash_options(&cli);
    apply_macro_memory(&cli);
    if (g_daemon_child) {
        cli.attach = false;
        cli.serve = false;
        if (!attach_has_work(&cli)) {
            return 1;
        }
    }
    if (velo_apps_daemon_program_active() && !daemon_cacheable(&cli)) {
        velo_apps_daemon_program_decline();
    }

    /* Opt-in scheduler latency report (VELO_SCHEDSTATS=1); a no-op unset. */
    velo_schedstats_init();
    /* Opt-in front-end phase timings (VELO_CHECK_STATS=1). */
    velo_checkstats_init();
    /* --trace-gen / VELO_GEN_TRACE=1: ONE switch for both
     * run modes -- the VM writes the generator trace when it runs a program,
     * the C backend emits the hooks under --emit-c (DEC-568-2: only then). The
     * env spelling is the one parity.sh and the fuzzer export. */
    {
        const char *ge = getenv("VELO_GEN_TRACE");
        bool trace_gen = cli.trace_gen || (ge != NULL && strcmp(ge, "1") == 0);
        velo_gen_trace_set_enabled(trace_gen);
        velo_lang_codegen_trace_gen(trace_gen);
    }

#if !defined(_WIN32)
    /* See ignore_broken_pipe's comment above: the ordinary CLI path (a
     * velo-written program run via run_lang_file / run_script) can write to a
     * socket or TLS connection as readily as a shell line can, and a
     * peer that has already closed must yield an EPIPE return, not SIGPIPE's
     * default kill. */
    ignore_broken_pipe();
#endif

    /* Handle special options (--help is handled inside cli_parse).
     *
     * cli_parse records the version request itself (`cli.show_version`), and
     * only while still scanning velo's OWN options — the loop there stops the
     * instant it finds the script path, exactly the boundary `prog_argv`
     * already respects, so a script's `-v` reaches `prog_argv` untouched. */
    if (cli.show_version) {
        velo_text_printf(stdout, "Velo version %s\n", VELO_VERSION);
        return 0;
    }

    /* `--new` and `--list-templates` write or print and leave: no engine, no
     * log, no program. A template option with no `--new` is a mistake, not a
     * silent no-op. */
    if ((cli.list_templates || cli.new_dir != NULL) &&
        cli.script_path != NULL) {
        velo_text_printf(stderr, "velo: --new and --list-templates take no "
                                 "program\n");
        return 2;
    }
    if (cli.list_templates) {
        velo_apps_scaffold_list(stdout);
        return 0;
    }
    if (cli.new_dir != NULL) {
        int new_rc = velo_apps_scaffold_new(cli.new_dir, cli.template_name,
                                            cli.force, stderr);
        if (new_rc == 0) {
            velo_text_printf(stdout,
                             "Created %s from the %s template.\n"
                             "Next: cd %s && velo main.velo\n",
                             cli.new_dir, cli.template_name, cli.new_dir);
        }
        return new_rc;
    }
    if (cli.template_name_given || cli.force) {
        velo_text_printf(stderr,
                         "velo: --template and --force go with --new\n");
        return 2;
    }

    /* Configure logging from the parsed CLI before bringing the runtime up, so
     * the engine's own init/shutdown logs land in the chosen stream. --verbose
     * and --quiet are shortcuts for a log level. The default level is warning,
     * so a run's stderr carries the engine's init/shutdown notices only when
     * info (or debug) was asked for; an emitted executable's main does the
     * same (tests/system/codegen_driver.c). */
    const char *log_level = cli.log_level;
    if (cli.verbose) {
        log_level = "debug";
    } else if (cli.quiet) {
        log_level = "warning";
    } else if (cli.emit_c || cli.emit_lib || cli.emit_module || cli.emit_exe ||
               cli.dump_tokens || cli.ast_roundtrip || cli_asks_query(&cli)) {
        /* --emit-c / --emit-lib / --emit-module / --dump-tokens write to
         * stdout, and --ast-roundtrip's own report goes to stderr; either
         * way keep init/shutdown chatter off the stream the mode actually
         * uses. */
        log_level = "error";
    }
    velo_log_set_level_from_string(log_level);
    velo_log_set_destination(cli.log_file);

    if (cli.syslog || cli.stderr_to_syslog) {
#if !defined(_WIN32)
        if (!velo_log_enable_syslog()) {
            velo_text_printf(stderr,
                             "velo: failed to redirect stderr to syslog\n");
            velo_log_cleanup();
            return 1;
        }
#else
        velo_text_printf(stderr,
                         "velo: %s is POSIX-only; not available on Windows\n",
                         cli.syslog ? "--syslog" : "--stderr-to-syslog");
        velo_log_cleanup();
        return 1;
#endif
    }

    if (cli.serve) {
        /* Reached on Windows only: POSIX served from main. */
        int serve_rc =
            serve_alone(&cli, argc, argv)
                ? velo_apps_daemon_serve(
                      daemon_child_main, (uint32_t)cli.serve_memory_mb,
                      (uint32_t)cli.serve_front_end_deadline_ms)
                : 1;
        velo_log_cleanup();
        return serve_rc;
    }
    if (cli.attach) {
        int attach_rc = run_attach(&cli, argc, argv);
        if (attach_rc >= 0) {
            velo_log_cleanup();
            return attach_rc;
        }
    }

    if (cli.verbose) {
        log_version_info();
    }

    /* --file-root (backlog #80 slice 80-1): configured from HERE, before
     * velo_init(), the same string-driven-seam placement as the log
     * destination above — so no task can ever observe an unconfigured
     * window. `cli.file_root` is already env-aware (cli_parse reads
     * VELO_FILE_ROOT like every other option; an explicit flag wins), so
     * this single call is both the flag AND velo's own env path — the
     * core seam's OWN VELO_FILE_ROOT read (file.c) exists only for a
     * generated native binary, which parses no velo CLI at all (DEC-80-5).
     * A bad root is reported and refused OUTRIGHT rather than silently
     * running unrestricted — the one config failure here that must not be
     * swallowed, since "the sandbox flag was ignored" is the opposite of
     * what a security flag may ever do quietly. */
    if (cli.file_root != NULL &&
        velo_file_set_root(cli.file_root) != VELO_SUCCESS) {
        velo_text_printf(stderr,
                         "velo: --file-root %s: not an openable directory\n",
                         cli.file_root);
        velo_log_cleanup();
        return 1;
    }

    /* --why-not-native only has gates to report when the C backend actually
     * RUNS, which is --emit-c. Silence on its own would be read as "the program
     * IS native" — the exact wrong conclusion, on a flag built to prevent wrong
     * conclusions — so say so rather than do nothing. */
    if (cli.check && !cli.emit_c) {
        /* --check compiles --emit-C's output specifically; it is not wired to
         * --emit-lib (whose unit needs the generated header on the include
         * path). Saying "no emitted C" would be untrue under --emit-lib, so
         * the message names what --check actually compiles. */
        velo_text_printf(stderr, "velo: --check has no effect without --emit-c "
                                 "(it compiles --emit-c's output)\n");
    }
    if (cli.why_not_native && !cli.emit_c && !cli.emit_lib &&
        !cli.emit_module && !cli.emit_exe) {
        velo_text_printf(
            stderr, "velo: --why-not-native has no effect without --emit-c, "
                    "--emit-lib, --emit-module or --emit-exe (nothing runs the "
                    "C backend's gates)\n");
    }
    /* A `--param` only a compiled .velo program reads: anywhere else it would
     * silently do nothing, so it is refused. */
    if (cli.param.count > 0 &&
        (cli_asks_query(&cli) || cli.xcore_selftest || cli.shell_cmd != NULL ||
         cli.dump_tokens || cli.script_path == NULL ||
         !has_suffix(cli.script_path, VELO_LANG_EXT))) {
        velo_text_printf(stderr,
                         "velo: --param sets a .velo program's @param, so it "
                         "needs one to run or compile (not a query, a shell "
                         "or --dump-tokens)\n");
        return 1;
    }
    if (cli.json && !cli_asks_query(&cli) && !cli.test && !cli.why_parallel) {
        velo_text_printf(stderr,
                         "velo: --json has no effect without a query\n");
    }
    if (!cli.test &&
        (cli.only != NULL || cli.list_tests || cli.native || cli.both)) {
        velo_text_printf(stderr, "velo: --only, --list, --native and --both "
                                 "have no effect without --test\n");
    }
    if (cli.from != NULL && cli.facts == NULL) {
        velo_text_printf(stderr,
                         "velo: --from has no effect without --facts\n");
    }
    if (cli.uses == NULL && cli.callers == NULL && cli.match == NULL) {
        if (cli.scan_in != NULL) {
            velo_text_printf(stderr, "velo: --in has no effect without --uses, "
                                     "--callers or --match\n");
        }
        if (cli.limit >= 0) {
            velo_text_printf(stderr,
                             "velo: --limit has no effect without --uses, "
                             "--callers or --match\n");
        }
        if (cli.count) {
            velo_text_printf(stderr,
                             "velo: --count has no effect without --uses, "
                             "--callers or --match\n");
        }
    }
    /* --decline-report: same posture as --why-not-native just
     * above, for the same reason — silence would read as "nothing declined"
     * rather than "nothing ran the gates at all". */
    if (cli.decline_report != NULL && !cli.emit_c && !cli.emit_lib &&
        !cli.emit_module && !cli.emit_exe) {
        velo_text_printf(
            stderr, "velo: --decline-report has no effect without --emit-c, "
                    "--emit-lib, --emit-module or --emit-exe (nothing runs the "
                    "C backend's gates)\n");
    }
    if (cli.output != NULL && !cli.emit_exe) {
        velo_text_printf(stderr, "velo: --output has no effect without "
                                 "--emit-exe (nothing is built)\n");
    }
    if (cli.emit_lib_header != NULL && !cli.emit_lib) {
        velo_text_printf(stderr,
                         "velo: --emit-lib-header has no effect without "
                         "--emit-lib (no header is generated)\n");
    }
    if (cli.ast_census != NULL && !cli.ast_roundtrip) {
        velo_text_printf(stderr, "velo: --ast-census has no effect without "
                                 "--ast-roundtrip (nothing runs the round-trip "
                                 "sweep)\n");
    }
    /* Validated only where it is read: a stray VELO_AST_CENSUS_IMPL in the
     * environment must not fail every other `velo` run. */
    if (cli.ast_roundtrip && strcmp(cli.ast_census_impl, "velo") != 0 &&
        strcmp(cli.ast_census_impl, "c") != 0) {
        velo_text_printf(
            stderr, "velo: --ast-census-impl takes 'velo' or 'c', not '%s'\n",
            cli.ast_census_impl);
        velo_log_cleanup();
        return 1;
    }
    if (cli.ast_print_roundtrip && !cli.ast_roundtrip) {
        velo_text_printf(stderr,
                         "velo: --ast-print-roundtrip has no effect without "
                         "--ast-roundtrip (nothing runs the round-trip "
                         "sweep)\n");
    }
#if defined(_WIN32)
    if (cli.ast_roundtrip) {
        velo_text_printf(stderr,
                         "velo: --ast-roundtrip is POSIX-only (its harness "
                         "needs mkstemps); not available on Windows\n");
        velo_log_cleanup();
        return 1;
    }
#endif
    /* Both emit modes write C to stdout, so one of them silently loses.
     * Refused rather than resolved: which one a user meant is not derivable,
     * and the losing flag would look like it had run. */
    if ((cli.emit_lib ? 1 : 0) + (cli.emit_c ? 1 : 0) +
            (cli.emit_module ? 1 : 0) >
        1) {
        velo_text_printf(stderr,
                         "velo: --emit-c, --emit-lib and --emit-module all "
                         "write C to stdout; pass one\n");
        velo_log_cleanup();
        return 1;
    }
    if (cli.emit_exe && (cli.emit_c || cli.emit_lib || cli.emit_module)) {
        velo_text_printf(stderr, "velo: --emit-exe builds an executable and "
                                 "writes no C; pass it without --emit-c, "
                                 "--emit-lib or --emit-module\n");
        velo_log_cleanup();
        return 1;
    }
    if (cli.emit_exe && (cli.script_path == NULL ||
                         !has_suffix(cli.script_path, VELO_LANG_EXT))) {
        velo_text_printf(stderr, "velo: --emit-exe needs a .velo program "
                                 "(usage: velo --emit-exe prog.velo "
                                 "[-o <path>])\n");
        velo_log_cleanup();
        return 1;
    }

    /* A mode that never runs a .velo program has no use for its arguments,
     * so a velo option written after the program file (`--emit-exe prog.velo
     * -o out`) would be silently dropped: refused, with the order that
     * works. */
    if ((compile_mode_of(&cli) != NULL || cli.dump_tokens) &&
        cli.script_path != NULL && has_suffix(cli.script_path, VELO_LANG_EXT)) {
        for (int i = 0; i < cli.prog_argc; i++) {
            if (cli.prog_argv[i][0] == '-') {
                velo_text_printf(
                    stderr,
                    "velo: %s after the program file is the program's "
                    "argument and nothing runs the program; put velo's "
                    "options before the program file\n",
                    cli.prog_argv[i]);
                velo_log_cleanup();
                return 2;
            }
        }
    }
    if (cli_asks_query(&cli)) {
        for (int i = 0; i < cli.prog_argc; i++) {
            if (cli.prog_argv[i][0] == '-') {
                velo_text_printf(
                    stderr,
                    "velo: %s after the query's argument is ignored by a "
                    "query; put velo's options before it\n",
                    cli.prog_argv[i]);
                velo_log_cleanup();
                return 2;
            }
        }
    }

    /* --dap needs a program to debug: v0 is launch-with-the-CLI-program
     * (DEC-D3-LAUNCH's protocol-pure "path from the launch request" is a later
     * refinement — a stateless velo handler has no way to hand a path back to
     * the C driver yet). A bare `velo --dap` would otherwise fall through to
     * the cluster arm and run nothing, so refuse it here with a message. */
    if (cli.dap && cli.script_path == NULL) {
        velo_text_printf(stderr, "velo: --dap needs a .velo program to debug "
                                 "(usage: velo --dap prog.velo)\n");
        velo_log_cleanup();
        return 1;
    }

    /* A debug session shows the program as written: no parallel
     * comprehension rewrite (its chunk frames and minted locals). */
    if (cli.dap || cli.debug) {
        velo_lang_par_rewrite_set(false);
    }

    /* Size per-task mailboxes before any task is created. The CLI validated the
     * value is a power of two >= 2 (the setter re-checks defensively). */
    velo_task_mailbox_set_capacity((size_t)cli.mbox_capacity);

    /* Cleanup-wait budget: policy set from HERE, never parsed by the engine —
     * the same string/value seam the log level uses. 0 (the default) leaves
     * every cleanup wait unbounded, so nothing changes unless asked. */
    velo_engine_set_shutdown_deadline_ms((uint32_t)cli.shutdown_deadline_ms);

    /* Node space for every ptrie in one range, before the first trie write.
     * Refused (no such build, no address space): the default stands, which
     * grows 64 MiB at a time, so a warning is all it costs. */
    if (cli.ptrie_reserve_gb > 0 &&
        !velo_ptrie_reserve_node_space((size_t)cli.ptrie_reserve_gb << 30)) {
        VELO_WARNING("--ptrie-reserve-gb %d: not reserved; ptrie node "
                     "space grows 64 MiB at a time",
                     cli.ptrie_reserve_gb);
    }

    velo_init();

    /* Register statically-linked modules (selected via the VELO_MODULES build
     * option), then load any dynamic plugins from --plugin-dir so their
     * manifests register (and pass the ABI gates) before the one-shot init
     * hooks run for every registered module. */
    velo_modules_register_static();
    if (cli.plugin_dir != NULL) {
        velo_module_load_dir(cli.plugin_dir);
    }

    /* A cached run is forked from the program process after these hooks:
     * whatever one made (a descriptor, a thread, a pid it kept) would not
     * be the run's own, so such a run is not cached
     * (docs/daemon-design.md, "The program cache"). */
    if (velo_module_init_all() > 0 && velo_apps_daemon_program_active()) {
        velo_apps_daemon_program_decline();
    }

    /* The spec row validated the name; empty, which unsets it, is off. */
    (void)velo_cpu_affinity_set_spec(cli.cpu_affinity);

    int rc;
    if (cli_asks_query(&cli)) {
        rc = run_query(&cli);
    } else if (cli.xcore_selftest) {
        rc = run_xcore_selftest((uint32_t)cli.extern_schedulers);
    } else if (cli.shell_cmd != NULL) {
        rc = run_shell_cmd(&cli);
    } else if (cli.test) {
        rc = run_tests(&cli);
    } else if (cli.script_path != NULL) {
        /* A positional path selects non-interactive mode: a .velo program runs
         * on the language VM; a .velosh script runs through the shell. */
        if (has_suffix(cli.script_path, VELO_LANG_EXT)) {
            if (cli.dump_tokens) {
                rc = run_dump_tokens(&cli);
            } else {
                lang_mode_call_t call = {compile_mode_of(&cli), &cli, 0};
                if (call.mode == NULL) {
                    rc = cli.dap ? run_dap(&cli) : run_lang_file(&cli);
                } else {
                    velo_lang_front_stack_call(lang_mode_call, &call);
                    rc = call.rc;
                }
            }
        } else {
            rc = run_script(&cli);
        }
    } else if (cli.shell) {
        rc = run_shell_repl(&cli);
    } else {
        rc = run_cluster((uint32_t)cli.num_cores,
                         (uint32_t)cli.extern_schedulers, NULL);
    }

    /* BEFORE velo_shutdown(), and that ordering is the whole point: a `dbg`
     * debuggee runs a VM on its own OS thread (D2 slice 6), and by here a
     * process-global shutdown has stopped its engine loop — so all that is left
     * is to be sure the thread has RETURNED before the runtime it was using is
     * torn down under it. A no-op unless a shell session started one. */
    velo_apps_debug_shell_join();
    velo_shutdown();
    velo_apps_shutdown();     /* release the eval session, if one was created */
    velo_module_fini_all();   /* run module teardown hooks while still mapped */
    velo_module_unload_all(); /* dlclose plugins; registry is not consulted
                               * again
                               */
    velo_log_cleanup();
    return rc;
}
