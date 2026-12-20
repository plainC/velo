/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file par_fill.h
 * @brief The fork-join a parallel comprehension runs through
 *        (docs/auto-parallel-design.md section 5.2): one call fills the
 *        index range [0, count) of a pre-sized buffer, on the calling task
 *        and on helper tasks placed on the other cores.
 *
 * THE CALLER DOES NOT PARK. It runs chunks itself; helpers (at most one per
 * other core) claim chunks from the same counter; once the counter is
 * exhausted the caller waits on its own thread only for chunks a helper has
 * already CLAIMED, never for a helper that has not started. A helper that
 * starts late finds the counter exhausted and ends without touching the
 * caller's frame. So the comprehension stays an expression: no park, no
 * cancel point.
 *
 * INLINE: with one core booted, inside another job's chunk (a nested
 * comprehension), or off an ordinary scheduler, the whole range runs on the
 * caller in one @c run call. Otherwise a first stride runs inline, timed,
 * and the rest fans out only when it extrapolates to over
 * VELO_CONFIG_PAR_THRESHOLD_NS of work.
 *
 * FAULTS: a chunk stops at its first faulting element and reports it; no
 * chunk is claimed after a fault, and the call returns the fault of the
 * LOWEST chunk (chunks are claimed in index order, so every lower chunk ran
 * to its end): the fault the sequential loop would raise.
 *
 * The element code is the language's, reached through @ref velo_par_ops_t:
 * the VM runs a sub-VM per worker, the C backend an emitted function.
 */
#ifndef VELO_LANG_PAR_FILL_H
#define VELO_LANG_PAR_FILL_H

#include <stdbool.h>
#include <stdint.h>

/** Bytes of a fault message a record carries (VELO_LANG_EVAL_ERROR_MAX). */
#define VELO_PAR_FAULT_MSG_MAX 160

/** One chunk's fault, in the words the sequential fault would print. */
typedef struct velo_par_fault {
    int32_t code;     /**< the velo_error_code_t */
    int32_t site;     /**< the C backend's fault-site index, 0 = none */
    const char *path; /**< the VM's fault file (program lifetime) or NULL */
    uint32_t line;    /**< the VM's fault position, 0 = none */
    uint32_t col;
    const char *lit; /**< a literal message (static storage), or NULL */
    char msg[VELO_PAR_FAULT_MSG_MAX]; /**< else the message bytes ("" none) */
} velo_par_fault_t;

/** How a job's elements run. */
typedef struct velo_par_ops {
    /** Run elements [@p lo, @p hi) on @p worker, in order, stopping at the
     *  first fault: false then, with @p fault filled. */
    bool (*run)(void *worker, int64_t lo, int64_t hi, velo_par_fault_t *fault);
    /** A worker for a helper, made on the helper's own thread from the
     *  caller's @p env; NULL when it cannot be made (the helper then claims
     *  nothing). */
    void *(*open)(void *env);
    /** Release a worker @c open made, on the same thread. */
    void (*close)(void *worker);
} velo_par_ops_t;

/**
 * @brief Would a velo_par_fill on this thread now fan out at all? False with
 *        one core booted, inside a chunk, or off an ordinary scheduler of
 *        the run: the caller may then run the range itself, directly.
 */
bool velo_par_may_fan_out(void);

/**
 * @brief Fill [0, @p count) through @p ops: @p caller_worker runs the
 *        caller's chunks on this thread; each helper opens its own worker
 *        from @p env. @p env and @p caller_worker stay untouched by any
 *        helper once this returns.
 * @return true when every element ran; false with @p fault holding the
 *         lowest-index fault.
 */
bool velo_par_fill(int64_t count, const velo_par_ops_t *ops, void *env,
                   void *caller_worker, velo_par_fault_t *fault);

#endif /* VELO_LANG_PAR_FILL_H */
