/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_plan_internal.h
 * @brief C backend seam: the native readers of the shared exit/fault plans.
 *
 * Every native exit edge, loop head and fault site reads the plan built from
 * the one walk both backends share (exit_plan.h, fault_plan.h); these are
 * its readers (defined in codegen_stmt.c and codegen_stmt_exit.c), asked by the
 * gates, the sync lowerer and the async walkers alike. Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_PLAN_INTERNAL_H
#define VELO_LANG_CODEGEN_PLAN_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* Defined in codegen_stmt.c. */
/* THE NATIVE EXIT EDGE, read from the exit plan (sync and async;
 * exit_plan.h, docs/convergence-root-cause-design.md §2.3 (a), §5).
 *
 * cg_plan_exit: the plan entry of the escaping @p esc (a RETURN / FAIL /
 * BREAK / CONTINUE, a TRYPROP, a fallible lazy pull's TRYPROP) in the plan
 * of the body being emitted (cg->cur_native_task), built on first read; a
 * stack copy of the open escape (the RETURN arm's) reads
 * its original's. A missing entry is a loud internal error (cg_fail), never
 * a silently empty edge.
 *
 * cg_exit_obs: @p x's obligations in run order (@p *n of them; NULL and 0
 * for a NULL @p x). cg_exit_owes_join: does @p x leave a `with Domain()`
 * (owe a JOIN)? -- the async walkers' routing test (an escape that leaves
 * a Domain is the walker's own edge; one that does not is the sync
 * lowerer's).
 *
 * lower_exit_defers_range: the defer / errdefer bodies among @p x's
 * obligations [@p from, @p to), in the plan's order; lower_exit_defers is
 * the whole list. A JOIN in the range is an internal error (a sync edge
 * owes none; emit_async_exit_edge splits an async edge into the defer runs
 * between its joins); the loop-structural GEN_FREE / REWIND are
 * lower_sync_edge_rewinds' / lower_async_edge_rewinds' (rewinds; natively a
 * GEN_FREE frees nothing — the instance is a C block local or an arena
 * cell — and is only NOTED for the S0 recorder).
 *
 * READERS: codegen_stmt_lower.c's RETURN / FAIL / BREAK / CONTINUE arms,
 * lower_eu_tryprop_preamble (codegen_stmt_exit.c) and the fallible lazy pull
 * (codegen_stmt.c), lower_sync_edge_rewinds (codegen_stmt.c);
 * emit_async_exit_edge (codegen_async_domain.c)
 * and the async walkers' RETURN / FAIL / `!` / BREAK / CONTINUE and
 * fallible-pull arms (codegen_async_branch.c, codegen_async_gen.c,
 * codegen_async.c). */
struct velo_lang_exit;
struct velo_lang_exit_ob;
/* Defined in codegen_stmt_exit.c. */
const struct velo_lang_exit *cg_plan_exit(cg_t *cg, const velo_ast_node_t *esc);
const struct velo_lang_exit_ob *
cg_exit_obs(const cg_t *cg, const struct velo_lang_exit *x, uint32_t *n);
bool cg_exit_owes_join(const cg_t *cg, const struct velo_lang_exit *x);
/* THE GATE'S READ OF THE EXIT PLAN: the plan entry of
 * @p esc in the plan of the body being GATED (cg_decline_scope_decl, else
 * the body being emitted — a routing predicate both sides ask reads the
 * same plan either way), built on first read and cached with the emitter's.
 * NULL, silently, when no plan holds @p esc (no declaration in scope, or a
 * node of another body): every caller treats NULL as "the plan does not
 * vouch for this edge" and declines or keeps the old lowering — never a
 * cg_fail from a gate. READERS: plan_jump_leaves_defer (codegen_gate_park.c,
 * the defer-buried jump row of the coop / park / generator loop gates),
 * stmt_has_joining_escape (codegen_gate_spawn.c, the Domain body's buried
 * escape routing), sync_region_jump_owes_join (codegen_gate_park.c, a jump
 * from a sync-lowered statement into the walker's loops). */
const struct velo_lang_exit *cg_gate_plan_exit(const cg_t *cg,
                                               const velo_ast_node_t *esc);
cx_node_t *lower_exit_defers_range(cg_t *cg, uint16_t mod,
                                   const struct velo_lang_exit *x,
                                   uint32_t from, uint32_t to);
cx_node_t *lower_exit_defers(cg_t *cg, uint16_t mod,
                             const struct velo_lang_exit *x);
/* The exit plan's loop-table entry (exit_plan.h) of
 * @p loop, a FOR / WHILE of @p task's body: the loop-head verdicts — lazy
 * pull, ITERATION scope, INSTANCE scope — every native loop head reads
 * (cg_loop_rewinds, cg_instance_rewinds, the sync FOR arm's lazy agreement
 * check) and caches in its loop frame for the edges that leave it. NULL for
 * a NULL @p task; a loop the plan never entered is a loud internal error
 * (NULL after a cg_fail). */
struct velo_lang_exit_loop;
/* Defined in codegen_stmt.c. */
const struct velo_lang_exit_loop *cg_plan_loop(cg_t *cg,
                                               const velo_ast_node_t *task,
                                               const velo_ast_node_t *loop);
/* Defined in codegen_stmt_exit.c. */
/* Release every plan cg_plan_exit built. */
void cg_exit_plans_fini(cg_t *cg);

/* The exit plan's S0 recorder key (exit_plan.h): set @p key
 * and open a new emission of it; returns the key to restore. */
const struct velo_ast_node *cg_exit_rec_enter(cg_t *cg,
                                              const struct velo_ast_node *key);
/* The key a statement walker sets for statement @p n: an escaping statement
 * keys its own edge (a re-dispatch of the same statement — a copy the RETURN
 * arm recurses on — keeps the open one), any other statement none. */
const struct velo_ast_node *cg_exit_rec_stmt(cg_t *cg,
                                             const struct velo_ast_node *n);
struct velo_lang_fault_site;
/* The fault plan's row for @p n in the plan of @p decl (built on first read,
 * cached in cg_t; a NULL @p decl or a failure to build is a decline with
 * cg->failed set); NULL for a node the plan's walk never reported. */
const struct velo_lang_fault_site *
cg_plan_site(cg_t *cg, const velo_ast_node_t *decl, const velo_ast_node_t *n);
/* Whether the plan of @p decl is FRAMELESS (a prelude body, fault_plan.h):
 * its fault sites intern as 0 so the caller's stamp stands. Read by
 * cg_fault_site_index only. */
bool cg_fault_plan_frameless(cg_t *cg, const velo_ast_node_t *decl);

#endif /* VELO_LANG_CODEGEN_PLAN_INTERNAL_H */
