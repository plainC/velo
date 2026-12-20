/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_repl.h
 * @brief Read-eval-print convenience: drive a Lisp source line to a stream.
 *
 * This is the small orchestration the value layer (@ref lisp.h) and evaluator
 * (@ref lisp_eval.h) leave to the caller: read every form in a source string,
 * evaluate each against a caller-owned heap, and print the last result (or an
 * error) to a @c FILE*. It is the seam the shell's `eval` command uses, and is
 * written so later phases reuse it unchanged — a persistent session supplies
 * its own long-lived heap, and the spawned-task path reuses the same step cap.
 *
 * @note This header intentionally pulls in @c <stdio.h>: it is the I/O-facing
 *       convenience layer, deliberately separate from the stdio-free value and
 *       evaluator headers.
 */
#ifndef VELO_LISP_REPL_H
#define VELO_LISP_REPL_H

#include <stdint.h>
#include <stdio.h>

#include "velo/formats/lisp.h"
#include "velo/formats/lisp_eval.h"

/** @brief Outcome of evaluating one source line. */
typedef enum {
    VELO_LISP_REPL_OK = 0,     /**< Forms evaluated; the result was printed. */
    VELO_LISP_REPL_EMPTY,      /**< Input held no forms (blank/comment only). */
    VELO_LISP_REPL_READ_ERROR, /**< The reader rejected the input. */
    VELO_LISP_REPL_EVAL_ERROR, /**< A form failed during evaluation. */
    VELO_LISP_REPL_STEP_LIMIT, /**< Aborted: exceeded @p max_steps reductions.
                                */
} velo_lisp_repl_status_t;

/** @brief Default reduction ceiling for one eval line (bounds runaway code). */
#define VELO_LISP_REPL_MAX_STEPS 5000000u

/**
 * @brief Reads, evaluates, and prints every form in @p src against @p heap.
 *
 * Forms are evaluated in order sharing @p heap, so definitions earlier in the
 * line are visible to later forms. The value of the final form is printed to
 * @p out followed by a newline; on a read or evaluation error (or on exceeding
 * @p max_steps total reductions) a diagnostic is written to @p out instead and
 * evaluation stops. The heap is caller-owned: this function neither creates nor
 * destroys it.
 *
 * @param heap      Caller-owned, already-initialised heap backing all values.
 * @param src       NUL-terminated source text (zero or more forms).
 * @param out       Stream for the result or diagnostics. Must not be NULL.
 * @param max_steps Upper bound on total reductions before aborting; guards
 *                  against runaway/non-terminating programs.
 * @return The outcome of the line (see @ref velo_lisp_repl_status_t).
 */
velo_lisp_repl_status_t velo_lisp_eval_to_stream(lisp_heap_t *heap,
                                                 const char *src, FILE *out,
                                                 uint32_t max_steps);

/**
 * @brief Reads, evaluates, and prints every form in @p src on a ready task.
 *
 * The shared drive core behind @ref velo_lisp_eval_to_stream: it does not
 * allocate or initialise anything, but runs against an already-initialised
 * @p task (using its @c heap). Because the task's global environment persists
 * between calls, a session can invoke this repeatedly so `define`s survive
 * across lines. Each form is loaded via @ref velo_lisp_task_set_expr (which
 * resets the work stacks but preserves the environment) and driven to
 * completion, bounded by @p max_steps total reductions.
 *
 * @param task      An initialised Lisp task (see @ref velo_lisp_task_init).
 * @param src       NUL-terminated source text (zero or more forms).
 * @param out       Stream for the result or diagnostics. Must not be NULL.
 * @param max_steps Upper bound on total reductions before aborting.
 * @return The outcome of the line (see @ref velo_lisp_repl_status_t).
 */
velo_lisp_repl_status_t velo_lisp_run_line(velo_lisp_task_t *task,
                                           const char *src, FILE *out,
                                           uint32_t max_steps);

#endif /* VELO_LISP_REPL_H */
