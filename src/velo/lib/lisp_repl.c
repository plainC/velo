/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_repl.c
 * @brief Read-eval-print convenience over the value layer and evaluator.
 *
 * Drives a caller-owned heap synchronously: each form is read, evaluated to
 * completion by repeatedly invoking the task's run_fn (yields are transparent
 * here, but bounded by a total-reduction ceiling), and the final result
 * printed. See docs/lisp/README.md, "Shell integration" (phase 3a).
 */

#include "velo/formats/lisp_repl.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/formats/lisp_eval.h"
#include "velo/task.h"
#include "velo/text_out.h"

/* Buffer for the printed result; oversized renderings truncate cleanly via
 * lisp_format's snprintf semantics. */
#define VELO_LISP_REPL_RESULT_CAP 1024

/*
 * Drives one already-loaded form to completion, charging each slice against the
 * shared @p slices_left budget. Writes a diagnostic to @p out on failure or on
 * exceeding the budget. Returns OK, EVAL_ERROR, or STEP_LIMIT.
 */
static velo_lisp_repl_status_t
drive_to_completion(velo_lisp_task_t *task, FILE *out, uint64_t *slices_left,
                    uint32_t max_steps)
{
    for (;;) {
        velo_task_status_t st = task->header.run_fn(&task->header);
        if (st == VELO_TASK_STATUS_SUCCESS) {
            return VELO_LISP_REPL_OK;
        }
        if (st == VELO_TASK_STATUS_FAILURE) {
            const char *msg = velo_task_get_error_msg(&task->header);
            velo_text_printf(
                out, "eval: error: %s\n",
                (msg != NULL && *msg != '\0') ? msg : "evaluation failed");
            return VELO_LISP_REPL_EVAL_ERROR;
        }
        /* Otherwise YIELD: charge one slice and stop if the budget runs out. */
        (*slices_left)--;
        if (*slices_left == 0) {
            velo_text_printf(out, "eval: evaluation exceeded %u steps\n",
                             max_steps);
            return VELO_LISP_REPL_STEP_LIMIT;
        }
    }
}

velo_lisp_repl_status_t
velo_lisp_run_line(velo_lisp_task_t *task, const char *src, FILE *out,
                   uint32_t max_steps)
{
    /* Each run_fn slice performs up to step_budget reductions; bound the total
     * work for the whole line by capping the number of slices. */
    uint32_t budget = task->step_budget;
    uint64_t slices_left = ((uint64_t)max_steps + budget - 1) / budget;
    if (slices_left == 0) {
        slices_left = 1;
    }

    lisp_value_t result = LISP_NIL;
    bool produced = false;
    const char *cursor = src;

    for (;;) {
        lisp_value_t form;
        lisp_status_t rs = lisp_read(task->heap, cursor, &cursor, &form);
        if (rs == LISP_END) {
            break;
        }
        if (rs != LISP_OK) {
            velo_text_puts("eval: syntax error\n", out);
            return VELO_LISP_REPL_READ_ERROR;
        }

        produced = true;
        velo_lisp_task_set_expr(task, form);

        velo_lisp_repl_status_t drive =
            drive_to_completion(task, out, &slices_left, max_steps);
        if (drive != VELO_LISP_REPL_OK) {
            return drive;
        }

        result = velo_lisp_task_result(task);
    }

    if (!produced) {
        return VELO_LISP_REPL_EMPTY;
    }

    char buf[VELO_LISP_REPL_RESULT_CAP];
    lisp_format(buf, sizeof(buf), result);
    velo_text_printf(out, "%s\n", buf);

    /* The line is done and its result rendered, so the global environment is
     * the only live root — reclaim this line's garbage to keep a session
     * bounded. */
    lisp_gc_maybe_collect(task->heap, &task->global_env, 1);
    return VELO_LISP_REPL_OK;
}

velo_lisp_repl_status_t
velo_lisp_eval_to_stream(lisp_heap_t *heap, const char *src, FILE *out,
                         uint32_t max_steps)
{
    lisp_frame_t *ctrl = malloc(VELO_LISP_DEFAULT_STACK_DEPTH * sizeof(*ctrl));
    /* Held as void* because lisp_value_t is itself void* (so lisp_value_t* is
     * void**); the single cast to the typed buffer happens at the init call. */
    void *val = malloc(VELO_LISP_DEFAULT_STACK_DEPTH * sizeof(lisp_value_t));
    if (ctrl == NULL || val == NULL) {
        free(ctrl);
        free(val);
        velo_text_puts("eval: out of memory\n", out);
        return VELO_LISP_REPL_EVAL_ERROR;
    }

    velo_lisp_task_t task;
    velo_lisp_task_init(&task, heap, ctrl, VELO_LISP_DEFAULT_STACK_DEPTH,
                        (lisp_value_t *)val, VELO_LISP_DEFAULT_STACK_DEPTH);

    velo_lisp_repl_status_t status =
        velo_lisp_run_line(&task, src, out, max_steps);

    free(ctrl);
    free(val);
    return status;
}
