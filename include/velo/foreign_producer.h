/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file foreign_producer.h
 * @brief The FOREIGN-PRODUCER HOLD: keep an idle engine alive while a
 *        thread the runtime does not drive may still send to it.
 *
 * A pairless engine (the lang boots' single core, run_cluster's ordinary
 * cores) whose only tasks are parked on a receive takes its idle exit: no
 * ready task, no IO, no timer means nothing can wake it. That is false when
 * the producer is a FOREIGN thread (a C library's worker, a GLib callback
 * thread) that will send later: the late send is lost with the exited
 * engine. The hold is how such a producer says "I may still send".
 *
 * Delivery is the existing route: the foreign thread ATTACHES as a sender
 * first (@ref velo_worker_attach to a scheduler of its own, inside every
 * target's cluster size, so it owns a bus lane) and sends with
 * @ref velo_chan_host_send / @ref velo_task_send. The hold only decides
 * whether the target engine is still there to drain it.
 *
 * While the count is non-zero, a pairless engine's idle exit POLLS every
 * 500 us instead (its timer nap is bounded to the same 500 us), and a
 * termination group is never declared quiescent, so a member does not end
 * with its group either. The count is PROCESS-GLOBAL and atomic, exactly
 * like velo_extern_job_begin's: every idle pairless engine in the process
 * polls while any hold is held.
 *
 * REGISTRANT CONTRACT:
 *  1. TAKE THE HOLD WHILE THE TARGET IS PROVABLY LIVE: before the receiver
 *     can go idle (e.g. before the engine starts, or from a velo task
 *     before it parks). A hold taken after an engine already exited, or
 *     after its group was declared quiescent, revives nothing.
 *  2. SEND, THEN RELEASE: a send published before the release is drained
 *     (the release is a RELEASE store and the engine's read an ACQUIRE;
 *     the exit arm re-checks its inbound lanes after reading 0).
 *  3. EVERY HOLD IS RELEASED, on every path. A LEAKED HOLD SPINS THE
 *     ENGINE: it polls at 2 kHz forever and the program never ends. The
 *     release assert catches only the opposite error, and only in Debug.
 *     A hold a TASK takes is that task's resource: release it in its
 *     `terminate:` label too, or a cancelled task leaks it.
 *
 * Process-global by design, so it is neither a per-task registration nor
 * a per-task reference: no task owns it, the cancel set
 * (velo_task_apply_signal) has nothing to cancel, and the scheduler
 * teardown finalizers have nothing to release. A terminated or shutting
 * down engine ignores the count (the stop checks run first).
 */

#ifndef VELO_FOREIGN_PRODUCER_H
#define VELO_FOREIGN_PRODUCER_H

#include <stdint.h>

/** @brief Take one foreign-producer hold (see the file comment). Any
 * thread. */
void velo_foreign_producer_hold(void);

/** @brief Drop one foreign-producer hold, AFTER the producer's last send.
 * Any thread. */
void velo_foreign_producer_release(void);

/** @brief Foreign-producer holds held right now (an ACQUIRE load). */
uint32_t velo_foreign_producer_holds(void);

#endif /* VELO_FOREIGN_PRODUCER_H */
