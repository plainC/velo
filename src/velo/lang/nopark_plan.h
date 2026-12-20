/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file nopark_plan.h
 * @brief The shared NO-PARK WRITE PLAN: which `print` and `write` calls of a
 *        pipe-latched program the VM runs WITHOUT parking
 *        (docs/task-stdio-design.md, docs/native-declines-design.md E2a).
 *        PRIVATE to the lang library.
 *
 * Under the pipe latch a print is a park, except where the VM sets
 * `no_park`: a generator body, a `__str__` the render path runs in a
 * sub-VM, and a defer body run at a cancel or fault landing. There a full
 * pipe faults and a write to a gone reader is dropped (or, in a task being
 * cancelled, silently discarded). The native backend does the same, so such a
 * call is no park position for it: the wait classification (waits.h, NATIVE
 * mode) answers NONE for it, the gate and the emitters read it through
 * @ref velo_lang_nopark_plan_has, and the VM keeps its own flag.
 *
 * A context counts only where EVERY way into it is a no-park one:
 * - a generator: its whole body;
 * - `__str__`: when no `.__str__(...)` call exists anywhere (an explicit call
 *   is a frame the VM parks in);
 * - a defer or errdefer written directly in a task body, when every exit of
 *   the task that runs it is unreachable (the task ends only by a cancel or a
 *   fault, as a writer that loops for ever does): an ordinary exit would run
 *   the body inline, where the VM parks.
 *
 * READERS (keep this list exact): typecheck_defer.c's dw_no_park_write (the
 * NATIVE wait answer, which cancel_plan.c and gen_plan.c consume),
 * codegen_classify.c's cg_io_no_park (node_is_pipe_io, stmt_is_io_park),
 * codegen_render.c / codegen_expr_builtin.c (the print and write lowering),
 * codegen_render_desc.c (cg_io_no_park_count: the print helper's parameter).
 */
#ifndef VELO_LANG_NOPARK_PLAN_H
#define VELO_LANG_NOPARK_PLAN_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"
#include "velo/types.h"

/** The no-park calls of one checked PROGRAM. */
typedef struct velo_lang_nopark_plan velo_lang_nopark_plan_t;

/**
 * @brief Builds the plan of @p program (empty unless @p latched: the pipe
 *        latch, velo_lang_program_pipe_latched, the caller already knows).
 *
 * @return VELO_SUCCESS with @p *out set (release with
 *         @ref velo_lang_nopark_plan_destroy); VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_nopark_plan_create(const velo_ast_node_t *program,
                                               bool latched,
                                               velo_lang_nopark_plan_t **out);

/** Release @p plan. NULL-safe. */
void velo_lang_nopark_plan_destroy(velo_lang_nopark_plan_t *plan);

/** Is the print or write CALL @p call one the VM runs without parking? */
bool velo_lang_nopark_plan_has(const velo_lang_nopark_plan_t *plan,
                               const velo_ast_node_t *call);

/** True while a plan is being built on this thread: a wait query then
 *  answers as if no call were a no-park one. */
bool velo_lang_nopark_plan_building(void);

/** How many calls the plan holds. */
size_t velo_lang_nopark_plan_count(const velo_lang_nopark_plan_t *plan);

#endif /* VELO_LANG_NOPARK_PLAN_H */
