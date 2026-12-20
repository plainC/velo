/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file gen_plan_xcheck.h
 * @brief The generator plan's cross-check (gitea #568 S1), linked into
 *        test_lang_exit_plan so it rides the exit plan's corpus harness: one
 *        compile of every corpus program under both recorders.
 *
 * Around a program's two compiles: @ref gen_xcheck_begin builds the gen plan
 * of every body (BEFORE the C backend re-checks and frees the types the plan
 * reads) and installs the gen_plan.h recorder; @ref gen_xcheck_end
 * uninstalls it and compares what each backend lowered against the plans:
 *
 * - RESUME POINTS: the VM's GEN_YIELDs in emission order, and native's
 *   `case N` states by number, are the plan's points in order (a yield in a
 *   defer body -- F8, VM-only -- is emitted at least once, out of order);
 *   the loops each backend has open at a point are the plan's.
 * - LIVE SET: the VM bytecode's OWN backward liveness after every GEN_YIELD
 *   (LOAD / COW_LOCAL read a slot, STORE kills it; SCOPE_REWIND reads a
 *   scope-mark slot, SCOPE_MARK kills it) must be INSIDE the plan's set: a
 *   named slot is a LOCAL entry, an anonymous one the GEN_SLOT the VM
 *   noted for it, a scope-mark slot the enclosing loop's SCOPE_MARK entry
 *   -- any other live slot fails. Natively the step persists at each
 *   point EXACTLY the plan's set (gitea #568 S2): its LOCAL entries plus
 *   each enclosing range `for`'s loop variable (the CURSOR), nothing more;
 *   and what a step loop's head re-reads every pass (an indexed iterable,
 *   a range's step) is live at every point inside the loop -- the native
 *   read the VM witness cannot see.
 * - STORAGE: every instance either backend places is a plan site with that
 *   backend's verdict (an eager collect form's is `stack`), and the VM
 *   places every site of a body it compiled.
 *
 * Failures are recorded while the backends run (a sink must not longjmp out
 * of a compiler) and reported by gen_xcheck_end. Debug builds only.
 */
#ifndef VELO_TEST_GEN_PLAN_XCHECK_H
#define VELO_TEST_GEN_PLAN_XCHECK_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"

/** Running totals, for the corpus floors. */
typedef struct gen_xcheck_stats {
    size_t plans;            /**< generator plans compared on the VM */
    size_t vm_points;        /**< resume points compared on the VM */
    size_t native_points;    /**< ... natively */
    size_t witness_locals;   /**< named slots the bytecode keeps live */
    size_t plan_locals;      /**< LOCAL entries of the compared points */
    size_t witness_hidden;   /**< anonymous + scope-mark slots kept live */
    size_t native_persisted; /**< plan locals persisted at their point */
    size_t native_exact;     /**< persisted locals found in the plan */
    size_t native_rereads;   /**< step-loop head re-reads found live */
    size_t vm_sites;         /**< instance placements compared, VM */
    size_t native_sites;     /**< ... natively */
    size_t close_landings;   /**< VM close landings read (gitea #568 S4) */
} gen_xcheck_stats_t;

/** Build the gen plan of every body of checked program @p prog and install
 * the recorder. */
void gen_xcheck_begin(const char *what, const velo_ast_node_t *prog);

/** Uninstall the recorder and compare; @p vm_ok / @p native_ok say which
 * backend compiled the program (a failed one is not compared). Fails the
 * current test on the first disagreement. */
void gen_xcheck_end(const char *what, bool vm_ok, bool native_ok);

/** The totals so far. */
const gen_xcheck_stats_t *gen_xcheck_stats(void);

/** Release the harness's buffers (end of the test binary). */
void gen_xcheck_fini(void);

#endif /* VELO_TEST_GEN_PLAN_XCHECK_H */
