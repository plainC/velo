/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file velo_engine.h
 * @brief Top-level master runtime engine interface for the Velo architecture.
 *
 * This module implements the master execution wrapper ("the runner") that
 * treats the underlying task schedulers as yielding coroutines. It provides
 * hierarchical orchestration, letting you multiplex CPU time slices cleanly
 * between task pools, peripheral drivers, and system event loops without thread
 * contention.
 */

#ifndef VELO_ENGINE_H
#define VELO_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "scheduler.h"

/**
 * @brief Global runtime control flag indicating if the engine is running.
 *
 * Set to 1 during @ref velo_init and 0 during @ref velo_shutdown. External
 * code can also write to this flag to signal the engine to shut down
 * gracefully.
 *
 * Defined in engine.c.
 */
extern int g_velo_running;

/* Forward declarations */
typedef struct velo_engine velo_engine_t;

/**
 * @enum velo_engine_status_t
 * @brief Operational status codes returned by the master engine driver loop.
 */
typedef enum {
    VELO_ENGINE_RUNNING =
        0, /**< Engine loop is processing work slices normally. */
    VELO_ENGINE_IDLE =
        1, /**< Engine has no active scheduler work queues to drive. */
    VELO_ENGINE_ERROR =
        2 /**< Engine encountered a critical system hardware or state error. */
} velo_engine_status_t;

/**
 * @struct velo_engine
 * @brief Master runtime context driving sub-schedulers and external subsystems.
 */
struct velo_engine {
    velo_scheduler_t
        *root_scheduler;       /**< This thread's local ready-queue core. */
    uint32_t telemetry_cycles; /**< Diagnostics counter tracking master loop
                                  ticks. */
    uint32_t light_backoffs;   /**< Diagnostics counter: level-1/2 idle
                                  backoff passes (yields + 10 us naps)
                                  taken. A lone engine (routing domain of
                                  one, no termination group) takes none:
                                  it has no peer to wait for. Nor does
                                  one with fd waiters: readiness is
                                  polled at level 3. */
    /** Control flag to trigger graceful shutdowns. _Atomic (Q1b):
     * velo_engine_request_shutdown writes it from ANOTHER thread while
     * the engine's own tick polls it — the plain pair was TSan-reported
     * on 8 suites. Plain-syntax accesses are seq_cst. */
    _Atomic bool should_terminate;

    /* Private to the thread in velo_engine_run. */
    bool slack_lendable;  /**< No bounded wait of this run has come yet. */
    uint64_t saved_slack; /**< The slack to give back; 0 = none was lent. */

    /* MULTICORE STEALING MATRIX */
    uint32_t
        num_schedulers; /**< Total number of active schedulers; used
                             as the iteration bound for work-stealing sweeps.
                             Scheduler pointers are looked up from the global
                             @c g_velo_schedulers[] (task_pipeline.h). */
    uint32_t
        local_core_id; /**< This specific engine's core identifier index. */

    /* THE DOMAIN SPLIT (scheduler-scale S4): num_schedulers above is the
     * ROUTING domain — dispatch and the bus tables span every scheduler,
     * dedicated ones included, because a dedicated scheduler still
     * receives its jobs over the pipeline. steal_domain is the STEAL
     * domain: this engine probes victims only in [0, steal_domain).
     * Defaults to num_schedulers (every core steals everywhere — the
     * pre-S4 behavior); the boot sets it to the ordinary-core count on
     * ordinary engines and to 0 on DEDICATED engines (which never steal:
     * their queued extern jobs are their only work). Idle LIFETIMES
     * split by tier (scheduler-scale Q3, amended): an
     * idle ORDINARY engine has no sync pair; its scheduler is a
     * TERMINATION-GROUP member (velo/termination.h), so it parks
     * passive and every ordinary run loop exits together once the group
     * is quiescent — which is what terminates the cluster's drain-join
     * (a pairless NON-member still exits cleanly when drained); an idle
     * DEDICATED engine shares run_cluster's sync pair and PARKS instead, woken
     * by cross-core dispatch and shut down by the staged join
     * (docs/scheduler-scale.md, S5 prerequisite 1). */
    uint32_t steal_domain;
    /* The CPU velo_engine_run binds its thread to (velo_engine_set_cpu), or
     * VELO_ENGINE_CPU_NONE: the thread keeps the mask it inherited. */
    int32_t bind_cpu;

    /* BOUNDED-PROBE STEAL STATE (scheduler-scale S2). Per-engine, so the
     * probe sequence needs no lock and no shared state; only this
     * engine's own thread reads or writes either field. */
    uint32_t steal_last_victim; /**< Affinity probe: the peer the last
                                     successful steal came from, probed
                                     first next time (temporal locality).
                                     Any value >= num_schedulers (init
                                     UINT32_MAX) means "no affinity";
                                     cleared when the probe comes back
                                     empty. */
    uint64_t steal_rng;         /**< xorshift64 state for the per-attempt
                                     random ring-walk start; seeded
                                     deterministically per core, never
                                     zero (a zero xorshift state is a
                                     fixpoint). */
};

/* -------------------------------------------------------------------------- */
/*                               ENGINE CORE API                              */
/* -------------------------------------------------------------------------- */

/**
 * @brief Initializes the Velo runtime system.
 *
 * Sets the running flag and clears the global shutdown request. Logging is
 * configured separately through the log module
 * (@ref velo_log_set_level_from_string, @ref velo_log_set_destination), so the
 * engine does not depend on the CLI; the executable parses arguments and
 * configures logging before calling this.
 */
void velo_init(void);

/**
 * @brief Shuts down the Velo runtime system gracefully.
 *
 * Flushes pending logs and signals the runtime to terminate.
 */
void velo_shutdown(void);

/**
 * @brief Instantiates and configures the master runtime engine context.
 *
 * @param root_scheduler Pointer to an initialized scheduler instance to act as
 * core task pool.
 * @param num_schedulers Total number of schedulers across all OS threads.
 * @param local_core_id The scheduler ID for this engine's thread.
 * @return Fully initialized pointer to a velo_engine_t, or NULL if allocation
 * fails.
 */
velo_engine_t *velo_engine_create(velo_scheduler_t *root_scheduler,
                                  uint32_t num_schedulers,
                                  uint32_t local_core_id);

/**
 * @brief Teardown the master runtime engine instance.
 * @note This does not automatically destroy the root scheduler passed during
 * creation.
 * @param engine Pointer to the target engine instance to destroy.
 *               No-op if NULL.
 */
void velo_engine_destroy(velo_engine_t *engine);

/**
 * @brief Restrict this engine's work-stealing to victims in
 * [0, @p steal_domain) — the STEAL half of the S4 domain split (the field
 * doc above). Clamped to the routing domain; 0 disables stealing
 * entirely (a DEDICATED engine). Call before the engine's thread starts.
 */
void velo_engine_set_steal_domain(velo_engine_t *engine, uint32_t steal_domain);

/** No binding: the thread that runs the engine keeps its inherited mask. */
#define VELO_ENGINE_CPU_NONE (-1)

/**
 * @brief Make velo_engine_run bind the thread that runs this engine to @p cpu
 * for the length of the run (VELO_ENGINE_CPU_NONE, the default: no affinity
 * call at all). A refused bind warns and the run continues unpinned. Call
 * before the engine runs.
 */
void velo_engine_set_cpu(velo_engine_t *engine, int32_t cpu);

/**
 * @brief Drives a single step slice of the master loop.
 *
 * This function triggers the coroutine-based task processing quantum slice of
 * the underlying root scheduler once, then allows adjacent peripheral loops to
 * cycle.
 *
 * @param engine Pointer to the active master engine instance. Returns
 *               VELO_ENGINE_IDLE if NULL or engine should terminate.
 * MUST BE CALLED ON THE THREAD BOUND TO @p engine's root scheduler (see
 * @ref velo_worker_attach — velo_engine_run attaches before its first tick).
 * A tick drains the inbound buses, and delivering a message can wake a
 * receiver, which writes that task's single-owner header; a tick from another
 * thread is a data race. Debug builds assert it at the drain's entry, so the
 * FIRST tick from a wrong thread aborts — not only one that happens to wake a
 * parked receiver.
 *
 * @return The operational status reflecting the state of the system queues.
 */
velo_engine_status_t velo_engine_tick(velo_engine_t *engine);

/**
 * @brief Executes the master engine blocking execution wrapper.
 *
 * Runs a continuous loop invoking velo_engine_tick() until the underlying
 * coroutine queues drain completely or should_terminate is flagged. When the
 * root scheduler is a TERMINATION-GROUP member (velo/termination.h, gitea
 * #449), "drained" means the whole GROUP is quiescent: an idle member parks
 * instead of returning, and a member stopped by a shutdown request withdraws
 * from the group so the others can still end.
 *
 * A STOP (@ref velo_engine_request_shutdown, the global request) runs the
 * cancel chain before returning: every task the root scheduler holds gets
 * TERMINATE (@ref velo_scheduler_terminate_tasks) and the scheduler is driven
 * while a task is still owed its cleanup (queued, or parked on a timer), so
 * parked tasks run their cleanup before teardown. The drain is bounded by the
 * shutdown deadline plus VELO_CONFIG_STOP_DRAIN_GRACE_MS: a cleanup that
 * never settles delays the stop by that much and is then released at
 * teardown with a warning. A cleanup parked with no timer (a join on a child
 * elsewhere) ends the drain at once and is released at teardown, except that
 * under the global request a termination-group member stays, within the same
 * bound, until the group has settled (@ref velo_termination_stop_settled), and
 * sweeps whatever is placed on it meanwhile. An IDLE exit runs no chain.
 *
 * @param engine Pointer to the active master engine instance. No-op if NULL.
 */
void velo_engine_run(velo_engine_t *engine);

/**
 * @brief Forces the master engine runner loop to exit on its next cycle break.
 * @param engine Pointer to the active master engine instance. No-op if NULL.
 */
void velo_engine_request_shutdown(velo_engine_t *engine);

/**
 * @brief Requests a graceful shutdown of every engine in the process.
 *
 * Sets the process-wide shutdown-request flag and broadcasts the shared work
 * condition so that all cores — including any parked in deep-sleep backoff —
 * exit their run loops on the next cycle. Intended for global "stop the
 * runtime" commands (e.g. the interactive shell's `exit`) where the caller has
 * no handle to the other engines. Safe to call from any scheduler thread, and
 * from any other thread while no scheduler is being destroyed: the wake walks
 * the scheduler registry (velo/stop_signal.h's watcher holds that line).
 */
void velo_engine_request_global_shutdown(void);

/**
 * @brief Clear the process-wide shutdown request (the cross-generation
 * reset).
 *
 * For a caller whose @ref velo_engine_request_global_shutdown targeted a
 * BOUNDED set of engines it has since joined (the extern tier's
 * teardown): without this, the next engine booted in the same process —
 * a test case, an embedding that never calls velo_init — exits idle
 * immediately and reports a zeroed result as success. Requesters whose
 * process is ending anyway (the shell REPL's end) have no reason to call
 * it.
 */
void velo_engine_clear_global_shutdown(void);

/** True while a global shutdown is requested
 * (@ref velo_engine_request_global_shutdown, not yet cleared). A host that
 * must tell a run that ENDED from one that was STOPPED reads it (the lang
 * runs' deadlock report). */
bool velo_engine_global_shutdown_requested(void);

/**
 * @brief Bound how long a task's `terminate:` cleanup may WAIT, in ms.
 *
 * Cleanup can suspend (see the termination contract in task.h), which is what
 * lets an owner join children it has cancelled. The rule that keeps that
 * bounded — wait only on something you arranged and can yourself cancel — is
 * bounded by CONSTRUCTION, not absolutely: a cancelled child that itself waits
 * gives an unbounded chain. This is the escape hatch for that case.
 *
 * On expiry the remaining WAIT is abandoned and cleanup proceeds to release
 * what it can, with a warning through the log module. The task is NOT failed:
 * the deadline exists precisely for the case where waiting is worse than
 * leaking, so reporting a cleanup problem as a task error would be louder and
 * less honest. See docs/async-terminate.md.
 *
 * It is a TOTAL budget for one task's cleanup, stamped when that cleanup first
 * suspends — not a per-wait timeout, which a trickle of progress could extend
 * forever.
 *
 * @param ms Budget in milliseconds. 0 (the default) means NO deadline, so an
 *           embedder that never calls this is unaffected and no timer is ever
 *           armed for a cleanup wait.
 *
 * @note Process-wide policy, deliberately set through this seam rather than
 *       parsed here: `velo_init` does core-only init and the executable owns
 *       CLI policy (cf. velo_log_set_level_from_string). The `--shutdown-
 *       deadline-ms` row in cli_options.spec calls this before velo_init.
 */
void velo_engine_set_shutdown_deadline_ms(uint32_t ms);

/**
 * @brief The configured cleanup-wait budget in ms, or 0 for none.
 * @see velo_engine_set_shutdown_deadline_ms
 */
uint32_t velo_engine_shutdown_deadline_ms(void);

/**
 * @brief Nanoseconds since this runtime generation's epoch was recorded —
 * at @ref velo_init if it has run, otherwise lazily at the first call to
 * this function.
 *
 * MONOTONIC (@ref velo_clock_now_ns), not wall-clock — this answers "how long
 * has the engine been running", not "what time is it" (that is
 * `datetime.now()`). Recorded once per generation — by @ref velo_init when it
 * runs, else by one atomic compare-exchange on the first read — so a
 * re-initialised runtime (the test suite) restarts the clock rather than
 * accumulating across generations, the same way @ref g_velo_running does.
 *
 * The lazy claim exists because a natively compiled program's entry never
 * calls @ref velo_init (deliberately — see codegen.c's emit_export_boot
 * comment), while the `velo` binary always does before running any user
 * code — so without it, this always answered 0 on the native backend: a
 * silent VM/native divergence. It can still read 0 for the instant of the
 * very first call in a generation (the epoch and the read land in the same
 * clock tick); every call after that, on either backend, is a real,
 * monotonically increasing duration.
 *
 * The one consumer today is the `debug` stdlib module's uptime accessor
 * (@ref velo/debug.h), for the shell's `uptime` command
 * (`modules/uptime/uptime.velo`) — named here for the reason
 * @ref velo_debug_scheduler_ready_count's header comment gives: the engine
 * owns the timestamp, so a wrapper one layer up is what lets a consumer avoid
 * a second edge into this header.
 */
uint64_t velo_engine_uptime_ns(void);

/**
 * @brief Starts this generation's uptime epoch now, as @ref velo_init does,
 *        without its log line: for a process forked after its velo_init to
 *        begin a run of its own (the velo daemon's cached run).
 */
void velo_engine_restart_epoch(void);

/**
 * @brief Attempts to steal a single task from the back of a victim's scheduler
 * queue.
 * @param victim  The busy scheduler core context being robbed. Returns NULL if
 *                NULL, queue is empty, or theft failed.
 * @return Pointer to the stolen task header with next and prev set to NULL, or
 * NULL if theft failed, queue was empty, or victim is NULL.
 */
velo_task_header_t *velo_scheduler_steal(velo_scheduler_t *victim);

#endif /* VELO_ENGINE_H */
