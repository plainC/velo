/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file schedstats.h
 * @brief Opt-in scheduler latency histograms (`VELO_SCHEDSTATS=1`).
 *
 * Reporting, not policy: with `VELO_SCHEDSTATS=1` in the
 * environment, each scheduler records, per dispatch,
 *   - the SLICE length (the wall time of one `run_fn` call), and
 *   - the READY-QUEUE WAIT (enqueue to dispatch),
 * into fixed log2 histograms (bucket b holds values in [2^b, 2^(b+1)) ns), and
 * a report is printed to stderr at process exit, one line per scheduler and
 * kind. `tools/latency_report.sh` aggregates those lines.
 *
 * ZERO COST WHEN OFF. The dispatch loop already reads the clock around every
 * `run_fn` for the per-task `cpu_ns` and the watchdog; the slice length reuses
 * that read, and the dispatch timestamp doubles as the end of the wait. Off,
 * the only addition is one load and a not-taken branch on @ref
 * velo_schedstats_enabled in the enqueue path and the dispatch loop. On,
 * enqueue takes one extra clock read (the wait's start), which is acceptable
 * for a report.
 *
 * Mirrors the shape of the memory-stats hook (#388): opt-in environment
 * variable, ONE init function both executables call, a report at exit. The
 * report reads plain counters at `atexit`, so a program that calls `exit()`
 * while other scheduler threads still run may print a slightly torn report,
 * and a forked child inherits the hook and prints its own.
 */
#ifndef VELO_SCHEDSTATS_H
#define VELO_SCHEDSTATS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/** @brief Number of log2 histogram buckets (covers every uint64_t). */
#define VELO_SCHEDSTATS_BUCKETS 64

/** @brief The on/off flag; written only by @ref velo_schedstats_init. */
extern atomic_bool velo_schedstats_on_;

/** @brief True once @ref velo_schedstats_init enabled recording. A relaxed
 *         load (a plain load on the supported targets): the flag is written
 *         before any scheduler thread starts. */
static inline bool
velo_schedstats_enabled(void)
{
    return atomic_load_explicit(&velo_schedstats_on_, memory_order_relaxed);
}

/**
 * @brief Enable recording if `VELO_SCHEDSTATS` is set to a non-empty, non-"0"
 *        value, and register the at-exit report.
 *
 * Call once at process start, before the engine runs. A no-op when the
 * variable is unset. Allocation failure leaves recording off.
 */
void velo_schedstats_init(void);

/**
 * @brief Stamp a task's enqueue time (the start of its ready-queue wait).
 *
 * Called by the enqueuing scheduler, only when @ref velo_schedstats_enabled.
 * Index 0 is the shared "unregistered" slot (e.g. a program's own main task)
 * and contributes no wait sample.
 * A stolen task is restamped on its re-queue, so its wait counts from the
 * LAST enqueue.
 *
 * @param task_index Registry index of the task being enqueued.
 */
void velo_schedstats_note_enqueue(uint64_t task_index);

/**
 * @brief Consume and return a task's enqueue stamp (0 = none).
 *
 * Called by the dispatcher right after the pop, before `run_fn` (which may
 * re-register the task under another index), only when @ref
 * velo_schedstats_enabled.
 *
 * @param task_index Registry index of the task about to run.
 * @return The clock reading at its enqueue, or 0.
 */
uint64_t velo_schedstats_take_enqueue(uint64_t task_index);

/**
 * @brief Record one dispatch on a scheduler.
 *
 * Called by the owning scheduler thread after `run_fn` returns, only when
 * @ref velo_schedstats_enabled.
 *
 * @param sched_id       The dispatching scheduler's id.
 * @param enqueue_ns     The stamp from @ref velo_schedstats_take_enqueue.
 * @param slice_start_ns Clock reading taken just before `run_fn`.
 * @param slice_ns       The slice's wall time.
 * @param over_budget    True when the watchdog counts the slice as an overrun.
 */
void velo_schedstats_note_slice(uint32_t sched_id, uint64_t enqueue_ns,
                                uint64_t slice_start_ns, uint64_t slice_ns,
                                bool over_budget);

/**
 * @brief Print the histograms recorded so far to @p out, in the exact line
 *        format of the at-exit report (the shell's `stats` command).
 *
 * Callable mid-run from any thread: the counters are single-writer relaxed
 * atomics, so the read is race-free, though the buckets of one line are not
 * sampled at one instant. The at-exit report is this function on stderr.
 *
 * @return false (printing nothing) when recording is off.
 */
bool velo_schedstats_dump(FILE *out);

#endif /* VELO_SCHEDSTATS_H */
