/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file plan_walk.h
 * @brief PRIVATE: the ONE lexical walk behind the lowering plans
 *        (docs/convergence-root-cause-design.md §5).
 *
 * cancel_plan.c's walk holds, at every point of a task body, the state a
 * backend holds there: the obligation chain (armed defers and open Domain
 * scopes, as a tree of @ref velo_lang_cancel_ob_t whose root-ward path from
 * the current head IS the ordered cleanup owed), the open scopes and the
 * enclosing loops. The exit plan (exit_plan.c) needs exactly that state at
 * every ESCAPE, so rather than a second walker keeping its own floors (the
 * K3 duplication the design round counts), the cancel walk reports each
 * escape to a callback and the exit plan reads the chain it was handed.
 *
 * READERS (keep this list exact):
 *   - cancel_plan.c  defines velo_lang_plan_walk and reports every escape
 *   - exit_plan.c    velo_lang_exit_plan_create builds its tables from it
 *   - fault_plan.c   velo_lang_fault_plan_create builds its site table from
 *                    the statement / head / lambda reports
 *   - gen_plan.c     velo_lang_gen_plan_create builds its resume points from
 *                    the yield reports and its instance sites from the loop
 *                    reports, and a task body's RESUME
 *                    STATES row from velo_lang_plan_walk_resume's reports
 *
 */
#ifndef VELO_LANG_PLAN_WALK_H
#define VELO_LANG_PLAN_WALK_H

#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h"
#include "velo/lang/waits.h"
#include "velo/types.h"

/** One enclosing loop of the frame, as the walk holds it. */
typedef struct velo_lang_plan_loop {
    const velo_ast_node_t *node; /**< the FOR / WHILE */
    uint32_t entry_scopes;       /**< open Domain scopes when it was entered */
    int32_t entry_head;          /**< the chain head when it was entered */
} velo_lang_plan_loop_t;

/** One escape, reported while the walk stands on it. */
typedef struct velo_lang_plan_escape {
    /** RETURN / FAIL / TRYPROP / BREAK / CONTINUE — or the WITH whose body
     * falls through (its drain-join edge). */
    const velo_ast_node_t *node;
    /** The chain the edge runs: from @c head (an index into @c obs, -1 =
     * nothing armed) down to, NOT including, @c floor (-1 = the chain end).
     * A task exit's floor is -1; a break/continue's is its target loop's
     * entry head; a fall-through's is its scope's entry head, so the scope's
     * own join is the chain's last obligation. Always an ancestor of
     * @c head (or -1): the walk is lexical. */
    int32_t head;
    int32_t floor;
    /** The obligations @c head indexes. Valid only during the callback. */
    const velo_lang_cancel_ob_t *obs;
    /** The frame's enclosing loops, outermost first. Valid only during the
     * callback. A lambda body is its own frame: none. */
    const velo_lang_plan_loop_t *loops;
    uint32_t nloops;
    /** BREAK / CONTINUE: the index into @c loops of the target; -1 for
     * every other kind (and for a target the checker would reject). */
    int32_t target;
    /** Non-NULL inside that DEFER's / LAMBDA's body. */
    const velo_ast_node_t *in_defer;
    const velo_ast_node_t *in_lambda;
} velo_lang_plan_escape_t;

/** Called once per escape, in source (evaluation) order. */
typedef void (*velo_lang_plan_escape_fn)(void *ctx,
                                         const velo_lang_plan_escape_t *esc);

/** Called once per loop the walk ENTERS (after its iterable, before its
 * body), with the loop @p node at frame level @p level — before any escape
 * inside it is reported. */
typedef void (*velo_lang_plan_loop_fn)(void *ctx, const velo_ast_node_t *node,
                                       uint32_t level);

/** What a FAULT-SITE report keys (fault_plan.h). */
typedef enum velo_lang_plan_site_kind {
    /** A statement — every node a backend's statement walker dispatches (a
     * nested BLOCK and a chained `elif` too); @c owner is the statement it
     * is written in, NULL at the body's top. */
    VELO_LANG_PLAN_SITE_STMT,
    /** A statement's HEAD — an `if` / `elif` / `while` condition, a `for`
     * iterable, a `match` scrutinee or arm guard, a `with` deadline /
     * isolate, a `select` arm's future or handle; @c owner is that
     * statement. */
    VELO_LANG_PLAN_SITE_HEAD,
    /** A lambda (its body is its own frame); @c owner is the statement it
     * is written in. */
    VELO_LANG_PLAN_SITE_LAMBDA,
} velo_lang_plan_site_kind_t;

/** Called once per statement (BEFORE its children), head and lambda, in
 * source order. @p armed is the obligation a FAULT there runs first — the
 * DEFER / errdefer or the Domain WITH (its cancel-join) armed last in the
 * frame — or NULL: nothing is armed (fault_plan.h's @c armed). */
typedef void (*velo_lang_plan_site_fn)(void *ctx,
                                       velo_lang_plan_site_kind_t kind,
                                       const velo_ast_node_t *node,
                                       const velo_ast_node_t *owner,
                                       const velo_ast_node_t *armed);

/**
 * @brief Walk @p decl's body (a TASK_DECL with a body — a generator's too)
 * exactly as the cancel plan does, reporting every escape to @p fn, every
 * loop it enters to @p on_loop, every statement, head and lambda to
 * @p on_site and every `yield` to @p on_yield (any of the four may be NULL:
 * not reported).
 *
 * A YIELD is reported AFTER its value expression is walked, as an escape
 * record whose @c node is the YIELD, @c head the chain in force there (the
 * defers and errdefers armed at the suspension — what an abandonment owes,
 * DEC-568-1), @c floor and @c target -1, and @c loops the frame's
 * enclosing loops. A yield is a suspension, not an escape:
 * it is never reported to @p fn.
 * @p waits is the shared call-classification context the walk needs for its
 * park census (velo_lang_waits_create over the checked program), or NULL for
 * a walk that needs no park census: every call is then no park. The ESCAPES
 * do not depend on it (a park's CALL_JOIN only ever heads that park's own
 * chain, never the chain in force at an escape), so the exit plan walks with
 * NULL.
 *
 * @return VELO_SUCCESS, VELO_ERROR_INVALID_ARGUMENT, or
 * VELO_ERROR_OUT_OF_MEMORY (the callbacks already made stand).
 */
velo_error_code_t
velo_lang_plan_walk(const velo_ast_node_t *decl, velo_lang_waits_t *waits,
                    velo_lang_plan_escape_fn fn, velo_lang_plan_loop_fn on_loop,
                    velo_lang_plan_site_fn on_site,
                    velo_lang_plan_escape_fn on_yield, void *ctx);

/** What a RESUME report keys (gen_plan.h's RESUME STATES row). */
typedef enum velo_lang_plan_resume_kind {
    /** A park the NATIVE backend suspends at (a cancel-plan park with the
     * native bit, other than a coop loop's per-pass yield); @c node and
     * @c joining_scope are its cancel-plan key. */
    VELO_LANG_PLAN_RESUME_PARK,
    /** A `coop` loop's per-pass yield, reported where native numbers it:
     * at the loop's ENTRY, before its body (its resume label is the loop's
     * top); @c node the loop's BODY (the cancel plan's COOP_YIELD key). */
    VELO_LANG_PLAN_RESUME_COOP,
    /** A direct `accept_tls` / `connect_tls` (the CALL): natively a resume
     * LABEL whose state `user_state` never holds -- no park, no cancel
     * record (cancel_plan.h's "NOT a park"). */
    VELO_LANG_PLAN_RESUME_LABEL,
} velo_lang_plan_resume_kind_t;

/** Called once per native resume state, in the order the native coroutine
 * walker numbers them. */
typedef void (*velo_lang_plan_resume_fn)(void *ctx,
                                         velo_lang_plan_resume_kind_t kind,
                                         const velo_ast_node_t *node,
                                         int32_t joining_scope);

/**
 * @brief Walk @p decl's body (not a generator) exactly as
 * @ref velo_lang_plan_walk does, with the park census of @p waits (required),
 * reporting every NATIVE coroutine resume state to @p on_resume in the
 * native walker's numbering order: every park the native
 * backend suspends at, in evaluation order, except that a `coop` loop's
 * per-pass yield is reported at the loop's entry (the native state of its
 * loop top is taken before its body's); and every direct `accept_tls` /
 * `connect_tls` LABEL. A park or label inside a lambda is not reported (the
 * C backend declines a lambda that can park).
 *
 * @return VELO_SUCCESS, VELO_ERROR_INVALID_ARGUMENT (a NULL argument, a
 * body-less decl or a generator), or VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_plan_walk_resume(const velo_ast_node_t *decl,
                                             velo_lang_waits_t *waits,
                                             velo_lang_plan_resume_fn on_resume,
                                             void *ctx);

#endif /* VELO_LANG_PLAN_WALK_H */
