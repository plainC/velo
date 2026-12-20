/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_internal.h
 * @brief C backend seam: async state-machine lowering.
 *
 * Split by concern into codegen_async.c (task level: collectors, predicates,
 * struct), codegen_async_census.c (park census, latch guards, fault bail,
 * naming), codegen_async_run.c (the run_fn), codegen_async_top.c (the
 * task-top bind and hoist emitters), codegen_async_domain.c (cancel
 * chain, Domain deadline / joins / block), codegen_async_spawn.c (spawn
 * lowering), codegen_async_fulfill.c (the child's result fulfill),
 * codegen_async_park.c, codegen_async_await.c and codegen_async_net.c (the park
 * emitters), codegen_async_branch.c (the statement walker and its if / match
 * goto machines), codegen_async_loop.c (the resumable loops),
 * codegen_async_gen.c (lazy generators) and codegen_gen_trace.c (the generator
 * trace). The walkers and emitters are mutually recursive; each one's doc
 * comment is on its definition unless it is given here. Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_ASYNC_INTERNAL_H
#define VELO_LANG_CODEGEN_ASYNC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/native.h" /* velo_nat_park_t */

struct velo_lang_exit; /* exit_plan.h: an exit edge */

/* The enclosing resumable loop's break/continue goto targets (task-relative
 * label suffixes, already lid-substituted), threaded down the async walker so a
 * `break`/`continue` STATEMENT in a loop body (any depth of nested `if`s)
 * lowers to the right goto in the manual goto-machine. NULL = no enclosing
 * goto-loop (a break/continue there is a checker error).
 *
 * NOW A CHAIN, not a single overridden struct. Through
 * slice 2 an inner loop's own body_ctx fully REPLACED the incoming lctx
 * (innermost-only targeting, since nothing but the innermost loop could ever
 * be a break/continue's target) — `parent` is what turns that into a proper
 * stack: each nested loop's own context links back to its enclosing loop's,
 * mirroring the VM's `co->loops[]` array (compiler.c) one frame at a time
 * instead of all at once. `loop_ctx_resolve` walks it for the exit plan's
 * TARGET node, as the VM and the sync lowerer do. */
typedef struct loop_ctx {
    const struct loop_ctx *parent; /* the enclosing loop's own context, or
                                    NULL at the outermost resumable loop */
    const char *brk;               /* `break` target: the loop's done label */
    const char *cont; /* `continue` target: the label before the advance */
    /* How many `with Domain()` scopes were OPEN when this loop was entered.
     * A break/continue targeting it leaves every scope opened SINCE — exactly
     * `cg->n_domain_marks - domain_depth` of them — and must join that many,
     * innermost first. Zero means the loop sits outside any Domain, so an
     * escape to it joins every open scope; equal to the current depth means the
     * loop was opened inside the innermost one, so the escape stays in the
     * block and joins nothing.
     *
     * A COUNT, not a bool: a bool is the
     * same single-level trap `domain_defer_mark` was: a `break` crossing TWO
     * scopes joined one and left the other to be cancelled. The joins
     * themselves come from the EXIT PLAN
     * (emit_async_exit_edge); this depth is read only to cross-check the
     * plan's verdict (async_exit_leaves_domain): it is the
     * one live witness the plan's joins are checked against (§8). The plan
     * lists the defers an escape owes. */
    int domain_depth;
    /* This loop's FOR / WHILE node: a break/continue's TARGET is resolved
     * to it (the exit plan's @c target — loop_ctx_resolve
     * walks the chain by NODE, no label search of its own), and the S0
     * recorder's GEN_FREE / REWIND notes name it; @c lazy is a generator
     * delegation loop holding an inner instance (the step walker's `gd`
     * loop). */
    const velo_ast_node_t *node;
    bool lazy;
    /* This loop's own node->flag (a `coop for`/`coop while`). Read by
     * lower_coop_crossing_charge: a named break/continue
     * that crosses this loop to an outer target skips its back-edge budget
     * check, so the jump charges its reduction (DEC-63-5's fairness gap —
     * the shape declined at the gate until S6). Mirrors the VM's own
     * `is_coop` field (compiler.c). */
    bool is_coop;
    /* this loop's iteration-scope rewind — cg_loop_rewinds'
     * CG_SCOPE_REWIND_* answer (0 = none; always 0 for a generator step
     * loop's context) and the persisted-field expressions holding its
     * loop-entry marks (`velo__t->velo__scopeN_amark` / `_fmark` /
     * `_rmark`). Read by the
     * BREAK/CONTINUE arm, never re-derived there, so an edge and the loop it
     * leaves cannot disagree. */
    unsigned rewind;
    const char *amark;
    const char *fmark;
    const char *rmark;
    /* --trace-gen: a DELEGATION loop's (@c lazy) inner
     * instance -- the step's `velo__g->velo__d<gen_di>` -- and its
     * generator, so an edge leaving this level writes the instance's
     * `free` (cg_gen_walker_level_end). gen_decl NULL elsewhere. And
     * whether that generator owes a CLOSE when abandoned
     * (velo_lang_gen_owes_close, read once at the delegation arm): an edge
     * leaving this level calls its velo_gen_<g>___I___close first. */
    int gen_di;
    const velo_ast_node_t *gen_decl;
    bool gen_closes;
    /* A TASK-level lazy pull whose consumer parks
     * (emit_async_lazy_for) keeps its instance in the task's frame: @c
     * gen_inst is its pointer spelling (`velo__t->velo__for<k>_gen`, a
     * handle field),
     * read by cg_gen_walker_level_end in place of the delegation's
     * `velo__g->velo__d<gen_di>`; NULL for every other level. And its
     * INSTANCE scope (cg_instance_rewinds): @c inst_rewind /
     * @c inst_amark, rewound by an edge that leaves the level for good
     * (lower_async_edge_rewinds) and at the loop's end -- never by a
     * `break` of the level itself, whose landing is that end. 0 / NULL
     * elsewhere. */
    const char *gen_inst;
    unsigned inst_rewind;
    const char *inst_amark;
} loop_ctx_t;

/* WHICH SOURCE FORM an await park lowers, and so WHERE a failed future's
 * fault is reported. The two are one emitter but two rulings:
 *   - CG_AWAIT_EXPLICIT: an `await h` (or a select arm) of a SPAWNED child —
 *     reported at the await, with the explicit-await wording, on both
 *     backends ("An awaited child's fault", docs/lang/README.md);
 *   - CG_AWAIT_SYNC_CALL: the await half of a sync-call-to-async ROOT (a
 *     plain `f(...)` of a parking callee, which the VM runs in a frame of the
 *     caller's own VM) — reported at the CALLEE's faulting statement with
 *     its own message, adopted from the future (velo_cgfault_adopt).
 * A complex-extern DISPATCH root takes CG_AWAIT_SYNC_CALL too: it is the same
 * plain-call source form, and its producer (a tier thread) carries no detail,
 * so the adopt declines and the call site stands exactly as before.
 * Passed explicitly by every caller rather than inferred from the future,
 * because the future cannot tell: a spawned child carries the same detail. */
typedef enum cg_await_origin {
    CG_AWAIT_EXPLICIT,
    CG_AWAIT_SYNC_CALL,
} cg_await_origin_t;

/* Defined in codegen_async.c (beside collect_async_locals) — is @p name a
 * `spawn`-bound future in async task @p task? cg_frame_local_ok's own doc
 * explains why the gate needs this. */
bool async_name_is_spawn_future(const cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *task, const char *name,
                                uint32_t len);
/* task_recvs_byref_chan's own single-node half, exported for
 * codegen_feature.c's decl_has_byref_chan. */
bool node_recvs_byref_chan(const velo_ast_node_t *node);

/* Resume states a native async task needs (the gate caps this at 8). Defined
 * in codegen_async_census.c, as is lower_async_run_name. */
int native_async_state_count(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task);
/* The `velo_user_<name>_run` spelling, as a cx node. */
cx_node_t *lower_async_run_name(cg_t *cg, const velo_ast_node_t *task);

/* The task struct / state-machine run_fn of one async task (owner = the
 * Domain-owning `main`; otherwise a suspending child). */

void emit_native_async_struct(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *task, bool is_owner);
void emit_native_async_run(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                           bool is_owner); /* codegen_async_run.c */

/* Defined in codegen_async_census.c. */
int cg_current_nursery_slot(const cg_t *cg);
void emit_latch_guard_open(cg_t *cg, cx_node_t *fn);
void emit_latch_guard_close(cg_t *cg, cx_node_t *fn);
void emit_latch_skip_to(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task,
                        const char *suffix);
void emit_fault_bail_goto(cg_t *cg, cx_node_t *seq,
                          const velo_ast_node_t *task);
void emit_child_fault_print(cg_t *cg, cx_node_t *seq, const char *fut,
                            size_t futlen);
void emit_fault_bail_if_latched(cg_t *cg, cx_node_t *seq,
                                const velo_ast_node_t *task);
void emit_chan_operand_fault_bail(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                  const velo_ast_node_t *task,
                                  const velo_ast_node_t *chexpr);
cx_node_t *lower_async_type_name(cg_t *cg, const velo_ast_node_t *task);

/* Defined in codegen_async.c. */
bool future_is_awaited(const velo_ast_node_t *node, const char *nm,
                       uint32_t nl);
size_t tls_wait_base_arity(velo_nat_park_t kind);
bool tls_call_is_timed(const velo_ast_node_t *call, velo_nat_park_t kind);
bool tls_call_has_deadline(const velo_ast_node_t *call, velo_nat_park_t kind);
cx_node_t *lower_async_persist_locals(cg_t *cg, const local_set_t *all);
/**
 * @brief Does FOR @p n lower as a RESUMABLE lazy pull (F9): a
 * plain (non-coop) `for` over a lazily pulled generator that
 * loop_lowers_resumable claims (its body parks, or it holds a `d.cancel()`) --
 * the instance persists in the task frame across a park.
 *
 * A NAMED PREDICATE (CLAUDE.md): read by the struct emitter
 * (emit_async_scope_mark_fields: the instance / error-cell / mark fields),
 * collect_resumable_loop_temps (no index or stop temp for it) and
 * emit_async_loop (its emit_async_lazy_for arm); the gate's twin is
 * native_park_loop_ok's lazy arm, reached for exactly these loops through
 * classify_async_stmt's CG_STMT_LOOP_PARK.
 */
bool for_lowers_lazy_resumable(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *n);
/**
 * @brief The task-frame field of a resumable lazy pull:
 * `velo__for<N>_<role>`, N the loop's cg_scope_loop_ordinal -- @p role
 * `gen` (the instance) or `gerr` (a fallible pull's error cell); also a
 * resumable Dict / Set loop's `ver` (its entry version, emit_async_loop). The
 * ONE spelling the struct emitter and the loop emitters share. Returns the
 * length written (snprintf).
 */
int lazy_for_field_name(const velo_ast_node_t *task,
                        const velo_ast_node_t *fornode, const char *role,
                        char *out, size_t cap);
cx_node_t *lower_for_iter_read(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *st);

/* Defined in codegen_async_branch.c and codegen_async_loop.c. */
bool async_exit_leaves_domain(cg_t *cg, const struct velo_lang_exit *x,
                              int target_depth);

/* The universal async-statement walker — lower_native_select
 * (codegen_async_park.c) threads arm and timeout bodies through it (the
 * select-arm unification). */
void emit_async_branch(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task,
                       const velo_ast_node_t *block, const local_set_t *all,
                       int *state, int *if_seq, const loop_ctx_t *lctx);
/* The park-bearing MATCH goto machine — emit_async_await_expr_stmt
 * (codegen_async_await.c) routes a `match await h:` through it too, once
 * the subject await(s) are substituted. */
void emit_async_match(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *st,
                      const local_set_t *all, int *state, int *if_seq,
                      const loop_ctx_t *lctx);

void emit_async_if(cg_t *cg, cx_node_t *fn, uint16_t mod,
                   const velo_ast_node_t *task, const velo_ast_node_t *st,
                   const local_set_t *all, int *state, int *if_seq,
                   const loop_ctx_t *lctx);
/* the walker loop-edge emitters the sync lowerer's outer
 * jump (lower_walker_outer_jump) shares with the async walker's own
 * BREAK / CONTINUE arm (codegen_async_branch.c). loop_ctx_resolve: the frame
 * of @p lctx the plan's target names (NULL: none open). lower_walker_goto:
 * `goto velo__[<task>]<suffix>;` (@p task NULL: a generator step label). */
const loop_ctx_t *loop_ctx_resolve(const loop_ctx_t *lctx,
                                   const struct velo_lang_exit *x);
cx_node_t *lower_async_edge_rewinds(cg_t *cg, const struct velo_lang_exit *x,
                                    const loop_ctx_t *lctx,
                                    const loop_ctx_t *target, bool is_break);
cx_node_t *lower_walker_goto(cg_t *cg, const velo_ast_node_t *task,
                             const char *suffix);
/* the sync lowerer's BREAK / CONTINUE @p n (exit @p x)
 * whose target is a walker loop around the sync-lowered statement
 * (cg->sync_outer_lctx): defers, every sync level's rewinds, the walker
 * levels' rewinds and GEN_FREE notes, the coop charge, the goto. A target
 * no open walker frame holds, or a plan JOIN, is a loud internal error. */
cx_node_t *lower_walker_outer_jump(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *n,
                                   const struct velo_lang_exit *x);
bool subtree_targets_this_continue(const velo_ast_node_t *node,
                                   const char *label, uint32_t label_len);
void emit_async_loop(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *task, const velo_ast_node_t *st,
                     bool coop, const local_set_t *all, int *state, int *if_seq,
                     const loop_ctx_t *lctx);
bool emit_async_tryprop_hoist_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *st,
                                   const local_set_t *all, int *state);
cg_ctype_t emit_goto_match_subject(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *st, unsigned mid,
                                   const local_set_t *all, int *state);
void emit_goto_match_arm_test(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *subj,
                              const velo_ast_node_t *pat,
                              const velo_ast_node_t *guard, cg_ctype_t sct,
                              unsigned mid, size_t alab);
const char *coop_for_len_field(cg_ctype_t ct);
/** The resumable range's HEAD test, for the pre-guard / loop top: does loop
 * variable @p v lie before @p stop in the step's direction? By
 * range_step_literal_sign of range call @p rng: `v < stop` (a positive literal
 * step), `v > stop` (a negative one), or `velo_lang_irange_len(v, stop, step)
 * > 0` (a step only the run knows; a zero step counts 0). Each operand is
 * pushed at most once. The ONE copy: the coop / park walker (emit_coop_cond)
 * and the generator walker (emit_gen_branch's range site) both call it. */
void emit_range_resumable_head(cg_t *cg, cx_node_t *fn,
                               const velo_ast_node_t *rng, cx_node_t *v,
                               cx_node_t *stop, cx_node_t *step);
/** The resumable range's BACK-EDGE test: does the NEXT value stay before the
 * stop? Asked BEFORE the advance, which therefore never overflows: a positive
 * literal step tests `stop - v > step`, a negative one `v - stop > -step`, both
 * computed unsigned (at the back-edge the head test holds, so the difference is
 * the true span in (0, 2^64)); a run-time step tests `velo_lang_irange_len(v,
 * stop, step) > 1`. The same arithmetic velo_lang_irange_len (int_ops.h)
 * counts with, so the loop runs exactly the VM's count. LOAD-BEARING
 * PRECONDITION: @p stop and @p step are FIXED for the whole loop (a literal,
 * a once-evaluated temp, or a bare name for_range_resumable_ok proves the
 * body never reassigns); a stop that moved past v mid-loop would wrap the
 * unsigned span. Called by emit_async_loop and the generator walker. */
void emit_range_resumable_next(cg_t *cg, cx_node_t *fn,
                               const velo_ast_node_t *rng, cx_node_t *v,
                               cx_node_t *stop, cx_node_t *step);

/* Defined in codegen_async_domain.c. */
/** Release the cancel-chain state codegen_emit's cg_t accumulated: the
 * callee memo, and any plan / head table a failed emission
 * left behind. NULL-safe on every field. */
void cg_cancel_fini(cg_t *cg);

/* Does THIS task carry the scope-deadline machinery? Both terms are
 * required and keying on only the first is a defect this shipped once: the
 * program-wide flag says the FEATURE is in use, while the per-task slot count
 * says whether THIS task's struct actually has the `velo__domain_deadline[]`
 * and `velo__nursery[]` members — they are emitted on the OWNER axis. A `recv`
 * lives happily in a NON-owner consumer child, and an arm keyed on the flag
 * alone wrote to members that task does not have: emitted C that does not
 * compile, invisible to `--emit-c` (which exits 0) and to
 * examples_lower_natively (which only checks emission).
 *
 * A NAMED PREDICATE because FOUR emitter sites ask it — the shared park, the
 * select's clamp, the recv's failing arm and the send's — and a member, its
 * writer and its guard drifting apart on two different axes is this epic's
 * recorded four-Blocker shape, which this slice then hit TWICE (the second time
 * on velo__err rather than on the nursery members). */
bool task_has_domain_deadline(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *task);
bool task_has_cancel_chain(cg_t *cg, const velo_ast_node_t *task);
void cg_cancel_note(cg_t *cg, int state, const velo_ast_node_t *node,
                    int32_t joining_scope);
void cg_cancel_note_call(cg_t *cg, int state, const velo_ast_node_t *call,
                         const char *futnm);
void cg_cancel_note_none(cg_t *cg, int state);
/**
 * @brief Number the resume state of the park keyed (@p node,
 * @p joining_scope) -- the cancel plan's key -- FROM THE PLAN:
 * the RESUME STATES row of the task's generator plan (gen_plan.h) numbers
 * every native resume state of the body 1..N in walk order, and this sets
 * @p *state to that number. The walk must take them in the plan's order:
 * a state the plan does not list, or one taken out of order (not
 * @p *state + 1), fails the emission loudly. ONE numbering for both native
 * suspend/resume machines: the generator step walker's `case N` is the
 * plan's RESUME POINT ordinal (S2), the coroutine walker's `_s<N>_label`
 * this row's.
 *
 * READERS (every native resume-label site of the coroutine walker): the
 * select / sleep / send / await / accept / timed-accept / socket read /
 * timed write / tls / recv parks (codegen_async_park.c, codegen_async_await.c,
 * codegen_async_net.c), the coop loop
 * (codegen_async_loop.c emit_async_loop) and the Domain drain / escape
 * join (codegen_async_domain.c emit_domain_drain_join). The states taken
 * AFTER the walk (the implicit owner's end drain, the cancel-join
 * landings, the terminate-phase join) are no AST position; they number on
 * from N.
 */
void cg_resume_state(cg_t *cg, int *state, const velo_ast_node_t *node,
                     int32_t joining_scope);
void cg_cancel_reserve_joins(cg_t *cg, const velo_ast_node_t *task, int *state);
cx_node_t *emit_fault_record_takes(cg_t *cg);
cx_node_t *emit_cancel_chain(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task, int nstates,
                             const local_set_t *all, bool snapshot,
                             bool *took_cancelled);

/* Declares a Domain-deadline local under a fresh name and returns the name;
 * see the definition (codegen_async_domain.c). */
const char *cg_ddl_declare(cg_t *cg, cx_node_t *fn, int slots);
/* The BOUNDED arm the CANCEL-AND-RETRY waits emit before their flat park;
 * see the definition. THREE of them, not the five bounded waits: the bare
 * select, the await prologue and the Domain drain-join share this shape, while
 * the recv, the send and the select-WITH-timeout each need something different
 * and emit their own arm (the first two FAIL on expiry, the third clamps
 * against its own deadline). */
void emit_domain_deadline_park(cg_t *cg, cx_node_t *fn,
                               const velo_ast_node_t *task, uint16_t mod,
                               const local_set_t *all, int state);
void emit_domain_deadline_park_on(cg_t *cg, cx_node_t *fn,
                                  const velo_ast_node_t *task, uint16_t mod,
                                  const local_set_t *all, int state,
                                  const velo_ast_node_t *readable);
/* THE ASYNC EXIT EDGE from the exit plan: @p x's defers /
 * errdefers and Domain drain-joins in the plan's order; see the definition
 * (codegen_async_domain.c) and cg_plan_exit's contract
 * (codegen_plan_internal.h). */
void emit_async_exit_edge(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task, const local_set_t *all,
                          int *state, const struct velo_lang_exit *x);
void emit_async_domain_block(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *st, const local_set_t *all,
                             int *state, int *if_seq, const loop_ctx_t *lctx);
/**
 * Does the async run being emitted enter its cancel chain on a FAULT
 * (§10)? True inside emit_native_async_run of a task with a cancel plan.
 * A NAMED PREDICATE: read by lower_fault_defers (which records heads),
 * emit_cancel_chain (which emits the fault entry) and the task struct
 * (`velo__fhead` / `velo__fsave`, cg_task_has_fault_fields).
 */
bool cg_fault_chain_on(const cg_t *cg);
/** Mark obligation @p ob a FAULT head of the run being emitted, so its
 * chain gets landings (emit_cancel_chain). False on allocation failure. */
bool cg_fault_note(cg_t *cg, int32_t ob);
/** Does @p task's struct carry the fault chain's `velo__fhead` /
 * `velo__fsave` (a fallible program, a body with a `defer`)? Read by the
 * struct emitter and task_has_cancel_chain. */
bool cg_task_has_fault_fields(const cg_t *cg, const velo_ast_node_t *task);

/* Defined in codegen_async_gen.c. */
/* Struct + step emission for every lazily-pulled generator
 * (codegen_async_gen.c); called by emit_native_program after struct
 * definitions, before task bodies. The for-in site lowering lives in
 * codegen_stmt.c (lower_native_for). */
void emit_native_gen_machinery(cg_t *cg);
cx_node_t *cg_gen_name(cg_t *cg, const velo_ast_node_t *gen);
/* `velo_gen_<g>___I___close(<inst>, <threads>[, <why>]);`
 * (codegen_async_gen.c): one call of @p gen's close function on instance
 * pointer @p inst, the step's threaded arguments, and @p why -- the --trace-gen
 * `free why=` its inner instances are written with -- only under the flag. */
cx_node_t *cg_gen_close_call(cg_t *cg, const velo_ast_node_t *gen,
                             const char *inst, const char *why);
/* Assign a pull-site instance's parameter members (receiver, then every
 * bound argument), then refuse a None STRUCT receiver with the method-on-None
 * latch followed by @p bail — read by lower_native_for and the
 * delegation emitter. */
cx_node_t *cg_gen_fill_params(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *call,
                              const velo_ast_node_t *gen, const char *lv,
                              const char *bail);

/* Defined with the generator naming (both need the owner lookup). */
const velo_ast_node_t *cg_method_owner_struct(const cg_t *cg,
                                              const velo_ast_node_t *fn);

/* Defined in codegen_async_await.c. */
/* True if a value of ctype @p ct crosses a task boundary BY REFERENCE (in a
 * region the consumer adopts) rather than by value; @p proto is set for the
 * sum/protocol case, whose value is a velo_cgproto. Shared by the await/select
 * result and the channel element, and by the gate that admits each. */
bool boundary_value_is_byref(cg_ctype_t ct, bool *proto);
/* Defined in codegen_async_park.c. */
void emit_select_io_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *readable, const char *budget);
cx_node_t *lower_native_select(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *sel, int *state,
                               const local_set_t *all, int *if_seq,
                               const loop_ctx_t *lctx);
void emit_async_sleep_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state);
void emit_async_io_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const local_set_t *all, int *state);
/* Defined in codegen_served.c: a CG_STMT_SERVED_PARK statement. */
void emit_async_served_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *st, const local_set_t *all,
                            int *state);
void emit_async_send_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *st, const local_set_t *all,
                          int *state);
void emit_extern_predispatch_deadline_guard(cg_t *cg, cx_node_t *fn,
                                            const velo_ast_node_t *task,
                                            uint16_t mod,
                                            const velo_ast_node_t *call);
/* Defined in codegen_async_await.c. */
void emit_async_complex_dispatch(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *call, const char *futnm,
                                 uint32_t futnl);
void emit_async_await_park_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                   const velo_ast_node_t *task,
                                   const char *futnm, uint32_t futnl,
                                   const local_set_t *all, int *state,
                                   const velo_ast_node_t *call);
void emit_async_await_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const char *dest, const velo_ast_node_t *bind, const char *nm, uint32_t nl,
    cg_ctype_t dct, const velo_ast_node_t *dsdecl,
    const struct velo_lang_type *dltype, const char *futnm, uint32_t futnl,
    const local_set_t *all, int *state, bool registry_park,
    const velo_ast_node_t *call, cg_await_origin_t origin);
void emit_async_await_park_named(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *bind, const char *nm, uint32_t nl, const char *futnm,
    uint32_t futnl, const local_set_t *all, int *state, bool registry_park,
    const velo_ast_node_t *call, cg_await_origin_t origin);
/* Declare a fresh `velo__hcall<N>` temp of sync call @p call's own type, with
 * no initialiser, and return its name. It needs no persistence: the resume
 * re-enters at the park that fills it (emit_async_call_temp_park) and the
 * binding reads it in that same re-entry (emit_async_call_temp_bind). */
const char *emit_async_call_temp(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *call);
/* Park on @p call's future @p futnm (already spawned or dispatched) into the
 * temp @p hdest. A @p registry_park future reads here only as a scalar or a
 * handle: its native-struct result writes through a velo local's name. */
void emit_async_call_temp_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *call, const char *hdest,
                               const char *futnm, uint32_t futnl,
                               const local_set_t *all, int *state,
                               bool registry_park);
/* Lower binding @p st with its call @p call read from the temp @p hdest, so
 * the binding's ordinary conversion applies (int into float, a variant into
 * its sum, T into T | None). */
void emit_async_call_temp_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *st,
                               const velo_ast_node_t *call, const char *hdest);
/* Park binding @p st (`v = slow(7)`) on its call's future @p futnm, already
 * spawned or dispatched: straight into the binding, or, when
 * async_call_bind_converts, into a temp of the call's type that the
 * binding's ordinary lowering converts. The one park of a sync call bound to
 * a name: the task-top arm and the branch walker's arm. */
void emit_async_call_park_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *st, const char *nm,
                               uint32_t nl, const velo_ast_node_t *call,
                               const char *futnm, uint32_t futnl,
                               const local_set_t *all, int *state);
void emit_async_discard_call(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *st, const local_set_t *all,
                             int *state);
bool emit_async_call_subst_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *st,
                                const local_set_t *all, int *state);
void emit_async_call_subst_close(cg_t *cg);
void emit_async_await_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *bind, const char *nm,
                           uint32_t nl, const velo_ast_node_t *rhs,
                           const local_set_t *all, int *state);
void emit_async_inline_await_spawn(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *bind, const char *nm,
                                   uint32_t nl, const velo_ast_node_t *rhs,
                                   const local_set_t *all, int *state);
void emit_async_compound_await(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *st,
                               const local_set_t *all, int *state);
void emit_async_await_expr_stmt(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *st,
                                const local_set_t *all, int *state, int *if_seq,
                                const loop_ctx_t *lctx);
/* Defined in codegen_async_net.c. */
void emit_async_socket_connect_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state);
void emit_async_socket_connect_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                    const velo_ast_node_t *task,
                                    const velo_ast_node_t *st,
                                    const local_set_t *all, int *state);
void emit_async_socket_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *task,
                                 const velo_ast_node_t *site,
                                 const velo_ast_node_t *rhs, const char *dest,
                                 const char *nm, uint32_t nl,
                                 const local_set_t *all, int *state);
void emit_async_socket_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *st, const local_set_t *all,
                            int *state);
void emit_async_socket_accept_timeout_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state);
void emit_async_socket_accept_timeout_park(cg_t *cg, cx_node_t *fn,
                                           uint16_t mod,
                                           const velo_ast_node_t *task,
                                           const velo_ast_node_t *st,
                                           const local_set_t *all, int *state);
void emit_async_socket_read_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state);
void emit_async_socket_read_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *task,
                                 const velo_ast_node_t *st,
                                 const local_set_t *all, int *state);
void emit_async_socket_park_any_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state);
void emit_async_socket_park_any(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *st,
                                const local_set_t *all, int *state);
void emit_async_tls_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *site,
                              const velo_ast_node_t *rhs, const char *dest,
                              const char *nm, uint32_t nl,
                              const local_set_t *all, int *state);
void emit_async_tls_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task, const velo_ast_node_t *st,
                         const local_set_t *all, int *state);
void emit_timeout_operand(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *e, const char *dflt,
                          const char *pad);
/* Defined in codegen_async_park.c. */
void emit_async_recv_loop(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *st, const local_set_t *all,
                          int *state);
/* cond == NULL / body == NULL is the STANDALONE recv; see the definition. */
void emit_async_recv_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *cond,
                          const velo_ast_node_t *bind,
                          const velo_ast_node_t *body, const local_set_t *all,
                          int *state);
/* a bare, discarded `recv(ch)` statement — emit_async_branch
 * (codegen_async_branch.c) hoists a nested one straight into this. */
void emit_async_recv_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *st, const local_set_t *all,
                             int *state);
/* emit_goto_match_subject (codegen_async_branch.c) hoists a
 * `match recv(ch):` subject straight into this. */
void emit_async_recv_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *cond, const velo_ast_node_t *site,
    const velo_ast_node_t *recvcall, const velo_ast_node_t *body,
    const char *dest, const char *nm, uint32_t nl, const char *opstr,
    bool discard, const local_set_t *all, int *state, const char *closed_end);

/* Defined in codegen_async_spawn.c and codegen_async_fulfill.c. */
/* True if a spawned task's parameter @p prm takes a by-reference argument that
 * is snapshotted into a velo_region_t at the spawn call (struct / sum /
 * protocol / boundary-copyable List/Set/Dict; NOT a scalar/handle/str). Drives
 * the owner-side region build, the child's region field + adopt + terminate
 * destroy, and program_spawns_byref_arg's region.h include gate. */
bool param_needs_arg_region(const cg_t *cg, const velo_ast_node_t *prm);

/* Lower a by-reference `send(ch, v)` statement: snapshot the value into a
 * region, publish it through a heap envelope, arm the undelivered-slot
 * destructor, enqueue. */
cx_node_t *lower_chan_byref_send(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *n);
/* `reply(ch, v)` on a request channel, statement position,
 * inside a task state machine. */
cx_node_t *lower_chan_reply(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* The child struct (codegen_async.c) names each per-param snapshot-region
 * field with this helper (defined near lower_native_async_spawn). */
int spawn_arg_region_name(const char *param, uint32_t len, char *out,
                          size_t cap);
/* Likewise, the task struct declares each per-binding region slot with it
 * (defined next to spawn_arg_region_name). */
int binding_region_name(const char *bind, uint32_t len, char *out, size_t cap);
/* The task struct's per-binding channel hold (`<name>___I___bchn`, see
 * collect_chan_hold_bindings), named likewise. */
int binding_chan_hold_name(const char *bind, uint32_t len, char *out,
                           size_t cap);
bool push_chan_env_build_open(cg_t *cg, cx_node_t *seq, uint16_t mod,
                              const struct velo_lang_type *pt, cg_ctype_t pct,
                              const velo_ast_node_t *v, bool env_in_region);
/** Push the deep-copy CALL of @p v (static type @p t, ctype @p ct) by the
 *  mechanism @p kind a crossing cell answered (arg_copy_kind_t), into the
 *  arena the C expression @p arena names: the per-shape helper the task
 *  crossings own (velo_cguser_<S>___I___copy, velo_cgproto_copy, the container
 * dups and __rec copies, a tuple's `_copy`, velo_cgclosure_copy_<m>,
 *  velo_cgarray_copy, velo_cgstr_dup), never a new copier. ARG_COPY_NONE
 *  pushes the value itself. Read by the channel send's region copy
 *  (push_region_copy_expr, `velo_region_arena(velo__rgn)`) and by
 *  `x.deepcopy()` (codegen_expr_builtin.c: `velo__arena`, the task's
 *  own arena). Defined in codegen_async_spawn.c. */
void push_byref_copy_call(cg_t *cg, cx_node_t *seq, uint16_t mod,
                          arg_copy_kind_t kind, cg_ctype_t ct,
                          const struct velo_lang_type *t,
                          const velo_ast_node_t *v, const char *arena);
/** push_byref_copy_call with the evaluated value wrapped in the C function
 *  @p arm (`arm(<value>)`), which opens the copy's refusal window once the
 *  value is evaluated (velo_cgcross_arm_deep_ptr: `x.deepcopy()`). */
void push_byref_copy_call_armed(cg_t *cg, cx_node_t *seq, uint16_t mod,
                                arg_copy_kind_t kind, cg_ctype_t ct,
                                const struct velo_lang_type *t,
                                const velo_ast_node_t *v, const char *arena,
                                const char *arm);
cx_node_t *lower_native_async_spawn(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *spawn,
                                    const char *bind_name, uint32_t bind_len);
/* `v = f(x)` through a function value that can wait: the dispatch on the
 * record's spawn entry (an in-place arm writes @p st's binding and jumps past
 * the park), the await park into the binding @p nm, the jump's label. When
 * async_call_bind_converts, both arms fill a temp of the call's type instead
 * (emit_async_call_temp) and the binding converts it after the label. Read
 * by the binding roots (the task top, a branch, a Domain body). */
void emit_async_fnval_call_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *st, const char *nm,
                                uint32_t nl, const velo_ast_node_t *call,
                                const local_set_t *all, int *state);
cx_node_t *lower_native_async_call_root(cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *call,
                                        const char *bind_name,
                                        uint32_t bind_len);
/* The pool arguments of a generated handle move or adopt, sockets then files;
 * a pool the program does not have is a typed NULL. */
const char *cg_handle_pool_args(const cg_t *cg);

cx_node_t *lower_child_future_fulfill(
    cg_t *cg, const velo_ast_node_t *struct_result,
    const velo_ast_node_t *moved_struct,
    const struct velo_lang_type *struct_result_inst,
    cg_ctype_t container_result, const struct velo_lang_type *container_type,
    const velo_ast_node_t *container_elem_struct, bool container_minted,
    bool str_result, bool cgproto_result,
    const struct velo_lang_type *eu_result,
    const struct velo_lang_type *tup_result,
    const struct velo_lang_type *array_result, cg_ctype_t moved_handle,
    const struct velo_lang_type *fn_result, bool is_void);

/* Defined in codegen_gen_trace.c. */
/* --trace-gen hooks (codegen_gen_trace.c). Each returns an
 * EMPTY sequence (writes nothing) unless cg->trace_gen. @p rec is a pointer
 * expression to a velo_gen_trace_t, @p inst one to a step instance. */
const char *cg_gen_trace_parent(const cg_t *cg);
cx_node_t *cg_gen_trace_mint(cg_t *cg, const velo_ast_node_t *gen,
                             const char *rec, int mode, const char *parent);
cx_node_t *cg_gen_trace_yield(cg_t *cg, const char *rec);
/* THE LEVEL END of an exit edge (codegen_gen_trace.c): a lazy
 * level the edge leaves -- a C block local's instance (@p p, the consumer's
 * sync loop) or a step walker delegation's inner one (@p l) -- is CLOSED
 * when its generator owes one (velo_gen_<g>___I___close: the defers armed where
 * it is suspended, the VM's GEN_FREE with the plan's GEN_CLOSE), then its
 * --trace-gen `free` written; both skipped once the latch is set (the VM's
 * GEN_FREE never runs past a fault). Empty when neither applies. The S0
 * recorder's GEN_CLOSE / GEN_FREE notes are the caller's (beside its
 * GEN_FREE note, the edge's own order). */
cx_node_t *cg_gen_walker_level_end(cg_t *cg, const struct loop_ctx *l, int why);
cx_node_t *cg_gen_trace_collect_end(cg_t *cg, const velo_ast_node_t *task,
                                    const char *is_err);
cx_node_t *cg_gen_trace_depth_fault(cg_t *cg, const velo_ast_node_t *gen,
                                    const char *inst);
cx_node_t *cg_gen_trace_outcome(cg_t *cg, const velo_ast_node_t *gen,
                                const char *inst, const char *outcome);
int cg_gen_trace_why(const struct velo_lang_exit *x);
cx_node_t *cg_gen_level_end(cg_t *cg, const struct sync_loop_ctx *p, int why);
/* Every lazy level a frame-ending edge keyed @p key leaves, innermost first
 * (the sync levels, then the step walker's delegation levels): each one's
 * cg_gen_level_end / cg_gen_walker_level_end. */
cx_node_t *cg_gen_frame_levels_end(cg_t *cg, const velo_ast_node_t *key);
void cg_gen_trace_emit_tclose_proto(cg_t *cg, const velo_ast_node_t *gen);
void cg_gen_trace_emit_tclose(cg_t *cg, const velo_ast_node_t *gen,
                              const velo_ast_node_t *const *inners,
                              int ninners);

/* Defined in codegen_async.c, called from codegen_async_run.c. */
void collect_async_locals(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *task, local_set_t *all,
                          local_set_t *futures);
bool task_has_coop_loop(const velo_ast_node_t *node);
bool velo_async_needs_regions(const cg_t *cg, const velo_ast_node_t *task,
                              bool is_owner);
/* The pools @p task's struct declares that a resumable loop's pass may
 * rewind, as a CG_SCOPE_REWIND_FUTURES / _REGIONS set: what cg_loop_rewinds
 * is asked with. READERS (keep exact): codegen_async.c
 * emit_native_async_struct (the persisted mark fields); codegen_async_run.c
 * emit_native_async_run (cg->async_scope_pools, which emit_async_loop,
 * emit_async_chan_for, emit_async_file_for and, through cg_recv_loop_pools,
 * emit_async_recv_loop read). */
unsigned cg_async_scope_pools(const cg_t *cg, const velo_ast_node_t *task,
                              bool is_owner);
/* The subset of @p pools (cg_async_scope_pools) a RECV loop's pass rewinds:
 * the region pool only (its tail mints no future). READERS (keep exact):
 * codegen_async.c scope_mark_fields_visit (the persisted mark fields);
 * codegen_async_park.c emit_async_recv_loop. */
unsigned cg_recv_loop_pools(unsigned pools);

/* Defined in codegen_async_park.c. */
cx_node_t *park_dest(cg_t *cg, const char *dest, const velo_ast_node_t *bind,
                     const char *nm, uint32_t nl);
const char *extern_deadline_msg(cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *call,
                                bool before_dispatch, char *buf, size_t bufcap);
bool emit_domain_deadline_fail_preamble(cg_t *cg, cx_node_t *fn,
                                        const velo_ast_node_t *task,
                                        uint16_t mod, const char *msg,
                                        const char **ddl);

/* Defined in codegen_async_await.c. */
/* Read the future @p futnm under `await h ! TaskFault` (@p aw, an AWAIT or a
 * select CASE) into @p dest / the binding @p nm as the widened union @p vt:
 * a failed future as the prelude's TaskFault, a settled one as the ok half.
 * Shared by the await park and the select capture. */
void emit_await_fault_view_read(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *aw, const char *dest,
                                const velo_ast_node_t *bind, const char *nm,
                                uint32_t nl, const struct velo_lang_type *vt,
                                const char *futnm, uint32_t futnl);
void emit_await_region_read(cg_t *cg, cx_node_t *fn, const char *futnm,
                            uint32_t futnl, const char *dest,
                            const velo_ast_node_t *bind, const char *nm,
                            uint32_t nl, const char *val_type);
/* emit_await_region_read of a protocol result its child's copy may have
 * refused (DEC-ND-6): a refused one faults as @p edge and @p task bails. */
void emit_await_region_read_refusable(
    cg_t *cg, cx_node_t *fn, const char *futnm, uint32_t futnl,
    const char *dest, const velo_ast_node_t *bind, const char *nm, uint32_t nl,
    const char *edge, const velo_ast_node_t *task);
void emit_await_get_bool(cg_t *cg, cx_node_t *fn, const char *futnm,
                         uint32_t futnl, const char *dest,
                         const velo_ast_node_t *bind, const char *nm,
                         uint32_t nl);

/* Defined in codegen_async_top.c. */
bool node_has_socket_park(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *node);
bool emit_top_socket_park_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *st,
                               const local_set_t *all, int *state);
bool emit_top_complex_none_call(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *st,
                                const local_set_t *all, int *state);
bool emit_top_hoisted_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *st, const local_set_t *all,
                              int *state);
bool emit_top_async_call_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *st, const local_set_t *all,
                              int *state);
bool emit_top_tryprop_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state);
bool emit_top_tryprop_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *st, const local_set_t *all,
                              int *state);
bool emit_top_recv_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const local_set_t *all, int *state);
bool emit_top_tryprop_hoist(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *st, const local_set_t *all,
                            int *state);
bool emit_top_return_subst(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state);

#endif /* VELO_LANG_CODEGEN_ASYNC_INTERNAL_H */
