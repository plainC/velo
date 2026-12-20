/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file exit_plan.h
 * @brief The shared EXIT PLAN (design in
 *        docs/convergence-root-cause-design.md §2.3 (a), §2.4, §5): for one
 *        task body, every ESCAPE and the ordered obligations it owes.
 *
 * THE PROBLEM IT NAMES (§2.3 (a)). The order an escape runs its cleanup in —
 * the value first, then this scope's defers, then its join, then the outer
 * scopes' defers and joins, then the task-level defers, then rewinds, then
 * the jump — is written today in three emitters (the VM's
 * `emit_exit_defers`, native sync's RETURN arm, native async's
 * `emit_async_branch`), each from its OWN lexical floors (`n_defers` /
 * `domains[]` vs `n_eu_defers` / `domain_marks[]`), and agrees with the
 * others by discipline. This plan computes that order ONCE, over the
 * CHECKED AST, from the same lexical walk the cancel plan performs
 * (plan_walk.h: one walker) — the K3 "lowering plan" of DEC-563-1.
 *
 * THE VM CONSUMES IT (S1): compiler.c emits every escape's obligations
 * from this list — the defers / errdefers and joins in order, the GEN_FREEs
 * and REWINDs checked level by level against its own loop lowering — and
 * keeps no defer marks or Domain depths of its own. NATIVE SYNC CONSUMES IT
 * (S2): every sync escape's defers / errdefers come from this list
 * (lower_exit_defers), and a break/continue's per-level rewinds are the ones
 * it names (lower_sync_edge_rewinds; a rewind the loop has and the plan does
 * not owe is a loud internal error). NATIVE ASYNC CONSUMES IT (S3): the
 * async walkers' own RETURN / FAIL / `!` / BREAK / CONTINUE arms and the
 * generator step's break and fallible-pull edges, and the top-level
 * `v = slow()!` / `slow()!` sync-call-to-async propagate edges (*
 * codegen_async_run.c), emit their defers AND their Domain drain-joins from
 * this list (emit_async_exit_edge: the defer runs between the joins, each join
 * the scope the entry names), and whether an escape leaves a Domain at all is
 * the plan's verdict (async_exit_leaves_domain: the plan's joins must be
 * exactly the scopes the walker has open above the target depth, a loud
 * internal error otherwise). The native emitters keep no defer floors of their
 * own. THE REMAINING EDGE KINDS (S4): a break/continue's TARGET level is the
 * plan's (@c target: the VM's loop_level_of, the sync lowerer's
 * sync_loop_ctx_resolve and the async walker's loop_ctx_resolve find that node
 * — no label search of their own); every loop head's verdicts — lazy pull,
 * ITERATION scope, INSTANCE scope — are the plan's LOOP TABLE (@ref
 * velo_lang_exit_loop_t: the VM's plan_loop, native cg_plan_loop /
 * cg_loop_rewinds / cg_instance_rewinds), the same answers the GEN_FREE /
 * REWIND obligations are computed from, each backend's own lazy classification
 * kept as a witness (a disagreement is loud); the async break/continue emits a
 * level's rewind only where the plan owes it; the generator step's exhaustion
 * `return` emits the plan's defers. Natively a GEN_FREE frees nothing (the
 * instance is a C block local or an arena cell): it is NOTED for the
 * cross-check from the lowering's own lazy frames. For native edges the
 * cross-check below is circular for CONTENT (the emission notes the plan's own
 * nodes) but still pins emission ORDER, the defer/join interleaving (an emitter
 * that joined before its scope's defers fails it) and the native GEN_FREE set
 * (noted from the lowering's own frames); the content teeth are the shape
 * table, the absolute-expectation pins and plants. The Debug-only recorder
 * below lets tests/unit/test_lang_exit_plan.c capture the obligation list each
 * backend actually emits at every escape and compare it against the plan, over
 * a shape table and the corpus.
 *
 * THE ESCAPES (@ref velo_lang_exit_kind_t), each keyed on its node:
 * `return`, `fail`, `!` (the TRYPROP), `break` / `continue` (with a label:
 * any enclosing level), and a `with Domain()` body's FALL-THROUGH (the WITH
 * node; its body's own defers, then its drain-join).
 *
 * THE OBLIGATIONS of one escape, in the order the VM emits them (the order
 * the native emitters are cross-checked against):
 * - `return` / `fail`: first a GEN_FREE for every enclosing lazy generator
 *   loop from the innermost out to the outermost lazy one (retention class
 *   (b), emitted BEFORE the value), then the chain: per
 *   open scope, innermost first, that scope's armed defers LIFO and then its
 *   JOIN; then the task-level defers. `fail` runs errdefers, `return` skips
 *   them.
 * - `!`: the same GEN_FREEs as `return` / `fail` (every
 *   escape out of a lazy pull frees its instance), then the chain,
 *   errdefers included.
 * - `break` / `continue`: the chain down to the TARGET loop's entry (the
 *   defers armed since, and a join per Domain opened since), never an
 *   errdefer; then, per level strictly inside the target, innermost first,
 *   its GEN_FREE (a lazy level) and its REWIND (an eligible iteration or
 *   instance scope); then the target's own: `continue` its
 *   iteration REWIND, `break` its GEN_FREE and its iteration REWIND.
 * - a transaction's fall-through: its one TXN_COMMIT; a `!` / `fail` out of
 *   a transaction body runs its TXN_ABORT first (the body holds no defer).
 * - fall-through: the body's armed defers LIFO, then the JOIN. @c dead when
 *   the body always diverts first (velo_ast_block_diverts): emitted by the
 *   backends, never run.
 *
 * Every GEN_FREE of a loop whose generator owes a close is
 * preceded by that loop's GEN_CLOSE: the abandoned instance's armed defers
 * run before it is freed -- innermost level first, before the edge's own
 * chain on a frame-ending edge, after it on a break / continue.
 *
 * Each escape also carries its POSITION (the node's line:col — the fault
 * site the edge's own faults are blamed on) and each obligation its node's.
 *
 * READERS (keep this list exact — CLAUDE.md's named-predicate rule):
 *   - exit_plan.c  velo_lang_exit_plan_trace (`--dump-exit-plan`) — S0
 *   - tests/unit/test_lang_exit_plan.c (the shape table, and the
 *     cross-check of every escape against BOTH backends' recorded
 *     emission) — S0
 *   - compiler.c  compile_one builds one per body; plan_exit /
 *     emit_exit_obs / emit_return_gen_frees / emit_break_structure /
 *     compile_domain_body emit every escape from it — S1;
 *     emit_propagate_gen_frees / velo_lang_exit_plan_propagate_frees (a
 *     `!`'s GEN_FREEs through the handle copy its lazy loop keeps)
 *   - gen_plan.c  velo_lang_gen_plan_create reads the loop table (the lazy
 *     sites, the scope-mark slots), every edge's defers (the live set) and
 *     velo_lang_exit_plan_propagate_frees (the GEN_SLOT entries)
 *   - codegen_stmt_exit.c  cg_plan_exit (one plan per emitted body, cached in
 *     cg_t), cg_exit_obs / cg_exit_owes_join, lower_exit_defers(_range);
 *     codegen_stmt.c  lower_sync_edge_rewinds; read by codegen_stmt_lower.c's
 *     RETURN / FAIL / BREAK / CONTINUE arms, lower_eu_tryprop_preamble and the
 *     fallible lazy pull — S2
 *   - codegen_async_domain.c  emit_async_exit_edge (the defers and joins
 *     of an async escape); codegen_async_branch.c  async_exit_leaves_domain
 *     and emit_async_branch's RETURN / FAIL / `!` / BREAK / CONTINUE arms,
 *     emit_async_tryprop_edge; codegen_async_gen.c  the step walker's
 *     BREAK / CONTINUE arm and the delegation's failed edge;
 *     codegen_async_run.c  the top-level `v = slow()!` / `slow()!` propagate
 *     edges — S3
 *   - compiler.c  plan_loop (the FOR / WHILE heads' lazy / rewind /
 *     instance verdicts), the BREAK / CONTINUE arm's target level — S4;
 *     codegen_stmt.c  cg_plan_loop, cg_loop_rewinds, cg_instance_rewinds,
 *     sync_loop_ctx_resolve; codegen_stmt_lower.c  the FOR arm's lazy
 *     agreement check and the loop frames; codegen_async_branch.c
 *     loop_ctx_resolve, lower_async_edge_rewinds; codegen_async_gen.c  the
 *     step walker's exhaustion `return` — S4
 *   - compiler.c / codegen_stmt*.c / codegen_async*.c  the Debug-only
 *     recorder notes (VELO_LANG_EXIT_REC_*): they WRITE to the recorder — S0
 */
#ifndef VELO_LANG_EXIT_PLAN_H
#define VELO_LANG_EXIT_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape.h"    /* velo_lang_scope_carries_t, _store_keep_t */
#include "velo/lang/exit_kind.h" /* velo_lang_exit_kind_t */
#include "velo/types.h"

/** What one obligation of an exit does. */
typedef enum velo_lang_exit_ob_kind {
    /** Run a `defer:` body (@c node is the DEFER). */
    VELO_LANG_EXIT_OB_DEFER,
    /** Run an `errdefer:` body — on an error exit only (the DEFER). */
    VELO_LANG_EXIT_OB_ERRDEFER,
    /** Join a `with Domain()` scope being left (@c node is the WITH,
     * @c scope its 0-based depth). */
    VELO_LANG_EXIT_OB_JOIN,
    /** Free a lazy generator loop's instance (@c node is the FOR, @c scope
     * its loop level in the frame, 0 = outermost). */
    VELO_LANG_EXIT_OB_GEN_FREE,
    /** Rewind a loop's scoped pool (@c node is the FOR / WHILE, @c scope
     * its loop level). */
    VELO_LANG_EXIT_OB_REWIND,
    /** CLOSE a lazy generator loop's ABANDONED instance (DEC-568-1 (b); @c
     * node the FOR, @c scope its loop level): run the defers and errdefers
     * armed at the resume point it is suspended at, its own live delegation
     * levels first (gen_plan.h's close row). Always immediately BEFORE that
     * level's GEN_FREE, and only for a loop whose generator owes one (@ref
     * velo_lang_exit_loop_t::closes). */
    VELO_LANG_EXIT_OB_GEN_CLOSE,
    /** ABORT a transaction block being left by `!` / `fail` (@c node is the
     * TRANSACTION): discard its writes, release its commit gate
     * (docs/shared-collections-transactions.md §4.3). Always the edge's first
     * chain obligation: the body holds no defer. */
    VELO_LANG_EXIT_OB_TXN_ABORT,
    /** COMMIT a transaction block at its fall-through (@c node is the
     * TRANSACTION), the exit's one obligation: validate and publish; when a
     * key it read has changed, the RERUN edge goes back to the block's start
     * (a fresh snapshot; after one re-run the commit gate, §7.1). */
    VELO_LANG_EXIT_OB_TXN_COMMIT,
    VELO_LANG_EXIT_OB_KIND_COUNT
} velo_lang_exit_ob_kind_t;

/** One obligation. */
typedef struct velo_lang_exit_ob {
    velo_lang_exit_ob_kind_t kind;
    const velo_ast_node_t *node;
    uint32_t scope;
    /** What a FAULT inside this obligation still owes
     * (docs/defer-on-cancel-design.md §10): the cancel chain's obligation it
     * runs first, by node (the DEFER / errdefer, or the WITH of a scope
     * join; velo_lang_cancel_plan_ob_of), or NULL for nothing. A chain
     * obligation's is its chain predecessor; a loop-structural one's is the
     * chain obligation the edge runs next, else the edge's floor. The edge's
     * own finished obligations are never owed again. */
    const velo_ast_node_t *fault_next;
} velo_lang_exit_ob_t;

/** One escape and its obligations. */
typedef struct velo_lang_exit {
    velo_lang_exit_kind_t kind;
    /** The escaping node (see each kind) — the key. */
    const velo_ast_node_t *node;
    /** True for `fail` and `!`: errdefers run. */
    bool error_exit;
    /** FALL_THROUGH only: the body always diverts before its end. */
    bool dead;
    /** Non-NULL inside that DEFER's / LAMBDA's body. */
    const velo_ast_node_t *in_defer;
    const velo_ast_node_t *in_lambda;
    /** BREAK / CONTINUE: the FOR / WHILE it targets (its label resolved, or
     * the innermost loop) — the level every backend jumps to.
     * NULL for every other kind, and for a break/continue with no
     * enclosing target (the checker rejects that). */
    const velo_ast_node_t *target;
    /** Its obligations: @c count entries of the plan's @c obs from
     * @c first, in run order. */
    uint32_t first;
    uint32_t count;
} velo_lang_exit_t;

/** One loop of the body and the loop-head verdicts every backend lowers it
 * by: the same answers the plan's GEN_FREE / REWIND
 * obligations are computed from, so a loop's lowering and the edges that
 * leave it cannot disagree. */
typedef struct velo_lang_exit_loop {
    /** The FOR / WHILE. */
    const velo_ast_node_t *node;
    /** Its nesting level in its frame (0 = outermost). */
    uint32_t level;
    /** A LAZY generator pull: the loop holds an instance a GEN_FREE ends
     * (escape.c's velo_lang_for_lazy_pull_lowered, checked window only). */
    bool lazy;
    /** An eligible ITERATION scope: a non-lazy loop whose
     * pass mints nothing that escapes it; every pass ends in a REWIND. */
    bool rewinds;
    /** The bindings and struct fields every REWIND of this ITERATION scope,
     * or of this INSTANCE scope, copies out before it and back in after it
     * (escape.h's velo_lang_scope_carry_t); empty unless @c rewinds or
     * @c instance (a loop is never both). Read at each rewind site: the
     * VM's emit_carried_rewind, the C backend's lower_scope_rewind; and by
     * exit_plan.c's ep_store_carried (a carried field's stores are no
     * long-lived stores). */
    velo_lang_scope_carries_t carries;
    /** An eligible INSTANCE scope: a lazy loop whose
     * instance's values do not escape it, but for its @c carries. */
    bool instance;
    /** A lazy loop whose generator owes a CLOSE when abandoned
     * (@ref velo_lang_gen_owes_close): every GEN_FREE of it is preceded
     * by a GEN_CLOSE. */
    bool closes;
} velo_lang_exit_loop_t;

/** A call that names a region for its callee's destination parameters
 * (MM v4 slice C, docs/mm-v4-design.md §7.1; the exit plan's
 * @c ll_calls). */
typedef struct velo_lang_ll_call {
    const velo_ast_node_t *call;   /**< the CALL node */
    const velo_ast_node_t *callee; /**< its TASK_DECL */
    uint16_t dests;                /**< the callee's destination parameters */
    /** Per callee parameter: @c VELO_LANG_LL_SRC_NONE (none named: the
     * callee keeps into its own region), @c VELO_LANG_LL_SRC_OWN (the
     * caller's own long-lived region) or the index of the caller's
     * destination parameter it forwards. */
    int16_t src[VELO_LANG_LL_DEST_MAX];
} velo_lang_ll_call_t;

/** The exit plan of one task / method body. */
typedef struct velo_lang_exit_plan {
    /** The TASK_DECL (a task, a method, a generator). */
    const velo_ast_node_t *decl;
    velo_lang_exit_t *exits;
    size_t n_exits;
    velo_lang_exit_ob_t *obs;
    size_t n_obs;
    /** Every loop of the body (lambda frames have none), in entry order. */
    velo_lang_exit_loop_t *loops;
    size_t n_loops;
    /** An eligible CALL scope (escape.h's velo_lang_call_scope_escapes):
     * every call of the body marks at entry and rewinds at each `return`
     * and at the end of the body, after that exit's defers, its result
     * already computed. An error exit (`fail`, `!`) and a fault keep the
     * call's memory. Read by the VM's emit_call_rewind and the C backend's
     * lower_call_rewind; a task the C backend lowers as an async frame
     * does not rewind (a leak there, never a wrong free). */
    bool call_rewinds;
    /** ... and its `str` / `bytes` result is copied across that rewind. */
    bool call_carries;
    /** The LONG-LIVED stores of the body (docs/memory-management-v3-design.md
     * §2): each store inside a rewinding loop whose shape escape.h's
     * velo_lang_store_long_lived_shape admits, in a task with a long-lived
     * region (escape.h's velo_lang_task_ll_region), except a
     * store of a field that loop carries (@c carries). Both
     * backends copy a `str` such a store keeps into the task's long-lived
     * region (unless its value is placed there, @c ll_placed), store a
     * kept-as-is value as it is (@c ll_keeps), and grow its container
     * there. Asked through
     * velo_lang_exit_plan_store_long_lived. */
    const velo_ast_node_t **ll_stores;
    /** How each of @c ll_stores keeps its value (escape.h's
     * velo_lang_store_long_lived_keep), parallel to it. Asked through
     * velo_lang_exit_plan_store_keep. */
    velo_lang_store_keep_t *ll_keeps;
    size_t n_ll_stores;
    /** The VALUES of @c ll_stores built straight in the long-lived region
     * (destination placement, docs/memory-management-v3-design.md §2): a
     * fresh `str` concatenation (`a + b`, an f-string) that is a store's own
     * value operand (a Dict value, a struct field, an appended element), and
     * every `+` of an append onto the stored place (`s = s + a`, `b.s =
     * b.s + a`, `xs[1] = xs[1] + a`: velo_ast_stamp_str_append), which
     * appends onto its buffer in the long-lived region; and the struct
     * constructor of a @c VELO_LANG_KEEP_BUILT store with every constructor
     * nested in its arguments (MM v4 T2), each allocated there.
     * A Dict key and a Set element keep copy-on-insert. Asked through
     * velo_lang_exit_plan_value_placed. */
    const velo_ast_node_t **ll_placed;
    size_t n_ll_placed;
    /** The store operands that read a value-first temporary
     * (`order___I___N`, the checker's tc_order_value_first) whose held value
     * is in @c ll_placed: the store keeps that value without a copy. Asked
     * through velo_lang_exit_plan_value_placed. */
    const velo_ast_node_t **ll_placed_names;
    size_t n_ll_placed_names;
    /** Where each of @c ll_stores keeps (MM v4 slice C), parallel to it: -1
     * for the task's own long-lived region, else the index of the
     * destination parameter (@c ll_dest_params) whose region its caller
     * names. @c ll_placed_dests and @c ll_placed_name_dests are the same,
     * for @c ll_placed and @c ll_placed_names (a placed value is built in
     * its store's region). Asked through velo_lang_exit_plan_store_dest and
     * velo_lang_exit_plan_placed_dest. */
    int16_t *ll_dests;
    int16_t *ll_placed_dests;
    int16_t *ll_placed_name_dests;
    /** The task's destination parameters (escape.h's
     * velo_lang_task_ll_dests): each takes a hidden region from the caller,
     * natively a `velo_arena_t *velo__dst<i>` of the body, on the VM a
     * hidden local holding a frame index. */
    uint16_t ll_dest_params;
    /** The calls that name a region for a callee's destination parameter
     * (velo_lang_ll_dest_source). Asked through
     * velo_lang_exit_plan_ll_call. */
    velo_lang_ll_call_t *ll_calls;
    size_t n_ll_calls;
    /** The task keeps into its own long-lived region: it has
     * @c ll_stores, or a call names that region for a destination. */
    bool ll_used;
    /** The task's region is made PER CALL (VELO_LANG_LL_CALL,
     * docs/memory-management-v3-design.md §2.2) and it has @c ll_used or
     * destination parameters (whose default region it is): every
     * exit of a call adopts it into the arena the call allocates in, a CALL
     * scope before its rewind (only when @c ll_call_borrows holds, on
     * both backends). False otherwise, and for a region
     * root (whose region lives with the task's arena). Read by the C
     * backend's cg_task_ll_per_call and the VM compiler (LL_ADOPT and
     * the chunk's ll_per_call). */
    bool ll_per_call;
    /** A call naming no destination needs a region of its own: the task
     * has @c ll_per_call and a rewinding loop, is a CALL scope as
     * @c call_rewinds says, or names a region at a call, an entry of
     * @c ll_calls. When false, what such a call keeps goes straight into
     * the arena the call allocates in: nothing rewinds that arena below it
     * before the call returns, and no callee is handed it as a destination.
     * Read by the C backend's cg_task_ll_borrows and the VM compiler (the
     * chunk's ll_call_borrows). */
    bool ll_call_borrows;
    /** The `append` / `add` entries of @c ll_stores whose `str` value is a
     * call (or `!` over one) the store's statement gives back once it has
     * copied the result: the callee cannot park and passes
     * velo_lang_call_result_scope_escapes, every parameter gets a written
     * argument, the receiver and arguments mint nothing, and what the store
     * copies cannot land in the memory it gives back (the task is a region
     * root, or its per-call region is borrowed: @c ll_call_borrows). Asked
     * through velo_lang_exit_plan_store_rewinds_value. */
    const velo_ast_node_t **ll_value_scopes;
    size_t n_ll_value_scopes;
} velo_lang_exit_plan_t;

/**
 * @brief Build the exit plan of @p decl, a TASK_DECL with a body of
 * @p program.
 *
 * For a program the RECORDING check (velo_lang_typecheck_types) ran over,
 * call it while its typeinfo is alive — the plan reads @c rtype and
 * @c resolved_decl (the lazy-loop and rewind rules ask escape.c's
 * predicate). @p program may be NULL, or unchecked (@p decl has no
 * @c rtype): the plan then has every escape's defers and joins (lexical)
 * and no GEN_FREE or REWIND — the window in which the VM lowers no lazy
 * pull and no rewind scope. The plan holds only AST
 * pointers. Exits are listed in source (evaluation) order.
 *
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_exit_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a NULL
 * @p decl / @p out or a body-less decl; VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_exit_plan_create(const velo_ast_node_t *program,
                                             const velo_ast_node_t *decl,
                                             velo_lang_exit_plan_t **out);

/**
 * @brief Does an exit of @p kind owe a loop's REWIND? Only `break` and
 *        `continue`: a `return`, `fail` or `!` ends the activation whose
 *        marks those are, so a value it carries out of a pass outlives every
 *        rewind to them. The plan's frame-ending arm refuses to build a plan
 *        for a kind this answers true for; the escape walk reads it for the
 *        return / fail / propagate rules of an ITERATION scope.
 */
bool velo_lang_exit_rewinds_loops(velo_lang_exit_kind_t kind);

/** Release @p plan. NULL-safe. */
void velo_lang_exit_plan_destroy(velo_lang_exit_plan_t *plan);

/** The exit keyed on @p node in @p plan, or NULL. */
const velo_lang_exit_t *
velo_lang_exit_plan_find(const velo_lang_exit_plan_t *plan,
                         const velo_ast_node_t *node);

/** The loop entry of @p loop (a FOR / WHILE of the body) in @p plan, or
 * NULL — a loop the walk never entered. */
const velo_lang_exit_loop_t *
velo_lang_exit_plan_loop(const velo_lang_exit_plan_t *plan,
                         const velo_ast_node_t *loop);

/**
 * @brief Does store @p node (an ASSIGN, or a builtin `append` / `add` CALL)
 * keep what it stores in the task's LONG-LIVED region (@p plan's
 * @c ll_stores)? Then the store copies a `str` it keeps into that region (a
 * Dict key or a Set element only when it is new; nothing when its value is
 * placed there, @c ll_placed), and the C backend grows
 * the container there; the VM's containers own their growth already.
 * READERS (keep this list exact):
 *   - compiler_stmt.c  the INDEX store arm, compiler_expr_call.c  the
 *     `append` / `add` arm (VELO_OP_LL_COPY of a `str`)
 *   - codegen_stmt_lower.c  the Dict store arm, codegen_expr_builtin.c  the
 *     Set `add` arm (through cg_store_long_lived)
 * The ATTR store arm and the other native arms ask
 * velo_lang_exit_plan_store_keep.
 */
bool velo_lang_exit_plan_store_long_lived(const velo_lang_exit_plan_t *plan,
                                          const velo_ast_node_t *node);

/**
 * @brief How store @p node keeps its value when it is one of @p plan's
 * @c ll_stores (@c ll_keeps), else @c VELO_LANG_KEEP_NONE. A
 * @c VELO_LANG_KEEP_SHARED store copies nothing: its value is stored as it
 * is, its container grows in the long-lived region and, natively, a sum or
 * protocol element's cell is minted there; the VM's cells live in the
 * container's own storage. A @c VELO_LANG_KEEP_BUILT store does the same
 * with a record its constructor built in the region (@c ll_placed).
 * READERS (keep this list exact):
 *   - compiler_stmt.c  the ATTR store arm (no LL_COPY of a kept-as-is field)
 *   - codegen_stmt.c  cg_store_keep (codegen_stmt_lower.c's Dict store, List
 *     element store and field store arms, codegen_expr_builtin.c
 *     lower_call_append)
 */
velo_lang_store_keep_t
velo_lang_exit_plan_store_keep(const velo_lang_exit_plan_t *plan,
                               const velo_ast_node_t *node);

/**
 * @brief The region store @p node keeps into (@p plan's @c ll_dests): the
 * index of the task's destination parameter whose region the caller named,
 * or -1 for the task's own long-lived region (and for a node that is no
 * long-lived store).
 * READERS (keep this list exact):
 *   - codegen_stmt.c  cg_store_ll_arena
 *   - compiler_emit.c  ll_dest_arg (the LL ops' destination operand)
 */
int velo_lang_exit_plan_store_dest(const velo_lang_exit_plan_t *plan,
                                   const velo_ast_node_t *node);

/**
 * @brief The region placed value @p node is built in (@p plan's
 * @c ll_placed_dests / @c ll_placed_name_dests), as
 * velo_lang_exit_plan_store_dest answers for its store.
 * READERS (keep this list exact):
 *   - codegen_stmt.c  cg_placed_ll_arena
 *   - compiler_emit.c  ll_placed_dest_arg
 */
int velo_lang_exit_plan_placed_dest(const velo_lang_exit_plan_t *plan,
                                    const velo_ast_node_t *node);

/**
 * @brief The entry of @p plan's @c ll_calls for CALL @p call, or NULL: the
 * call then names no region and the callee keeps into its own.
 * READERS (keep this list exact):
 *   - codegen_stmt.c  cg_ll_call
 *   - compiler_expr.c  compile_task_call_with_fn (VELO_INSTR_LL_DESTS)
 *   - compiler_expr_call.c  compile_call_expr (a method's destination call,
 *     compile_method_dest_call)
 */
const velo_lang_ll_call_t *
velo_lang_exit_plan_ll_call(const velo_lang_exit_plan_t *plan,
                            const velo_ast_node_t *call);

/**
 * @brief Is @p node (a str `+` BINARY) the value of one of @p plan's
 * long-lived stores, built straight in the task's long-lived region
 * (@c ll_placed)? Its final concatenation then allocates there (its operands
 * stay in the pass's scratch: the concatenation copies their bytes), and
 * the store keeps it without a copy; an accumulator's append appends onto
 * its buffer there. For a struct constructor (MM v4 T2) the record is
 * allocated there and each `str` field copied there.
 * READERS (keep this list exact):
 *   - compiler_expr_call.c  compile_ctor_fields, emit_make_struct (the two
 *     constructor arms; VELO_OP_LL_MAKE_STRUCT)
 *   - codegen_expr_call.c  lower_call_struct_ctor (through
 *     cg_value_placed_long_lived)
 *   - compiler_expr_core.c  the str `+` arm, compiler_expr.c
 *     compile_str_chain (VELO_OP_LL_CONCAT; an append's VELO_OP_APPEND_STR
 *     arg 1); compiler_stmt.c  the ATTR and
 *     INDEX store arms, compiler_expr_call.c  the `append` arm (no LL_COPY)
 *   - codegen_expr_binary.c  lower_binary_str; codegen_stmt_lower.c  the
 *     Dict store, List element store and field store arms,
 *     codegen_expr_builtin.c
 *     lower_call_append (no copy) (through cg_value_placed_long_lived)
 */
bool velo_lang_exit_plan_value_placed(const velo_lang_exit_plan_t *plan,
                                      const velo_ast_node_t *node);

/**
 * @brief Does long-lived store @p node (an `append` / `add` CALL) give back
 * what its value's call minted once it has copied the result (@p plan's
 * @c ll_value_scopes)? The store's statement marks the task's pools after
 * the receiver, before the value, and rewinds them after the store; an error
 * or a fault leaving the call skips the rewind.
 * READERS (keep this list exact):
 *   - compiler_expr_call.c  the `append` / `add` arm (SCOPE_MARK and
 *     SCOPE_REWIND around the value); the C backend keeps the call's
 *     memory until its own scope ends
 */
bool velo_lang_exit_plan_store_rewinds_value(const velo_lang_exit_plan_t *plan,
                                             const velo_ast_node_t *node);

/**
 * @brief Does leaving through @p node (a `return` / `break` / `continue`)
 * run code that may fault: a defer or errdefer body, or a generator's close?
 * A scope JOIN is not counted: what it raises is a failed child's fault,
 * and that edge runs a subset of what a cancel at the same join runs (an
 * escape join is a cancel park the checker already resolves). True for such
 * a node the plan does not list; false for any other node kind. Read by
 * typecheck_flow.c fault_check_decl beside velo_lang_fault_stmt_may_fault.
 */
bool velo_lang_exit_plan_runs_code(const velo_lang_exit_plan_t *plan,
                                   const velo_ast_node_t *node);

/**
 * @brief Does a `!` edge of @p plan free lazy loop @p loop's instance (a
 * PROPAGATE exit owing a GEN_FREE on it)? Then the VM keeps a hidden copy of
 * the instance handle (the edge leaves mid-expression, the
 * handle buried under the operands). One copy of the rule; readers:
 * compiler.c (the GEN_MAKE's hidden local) and gen_plan.c (that local is a
 * GEN_SLOT entry of the live set).
 */
bool velo_lang_exit_plan_propagate_frees(const velo_lang_exit_plan_t *plan,
                                         const velo_ast_node_t *loop);

/** The stable kebab-case id of @p kind (`return`, `fall-through`, …); never
 * NULL. */
const char *velo_lang_exit_kind_id(velo_lang_exit_kind_t kind);

/** The stable id of @p kind (`defer`, `errdefer`, `join`, `gen-free`,
 * `rewind`, `gen-close`); never NULL. */
const char *velo_lang_exit_ob_kind_id(velo_lang_exit_ob_kind_t kind);

/**
 * @brief Print @p plan, @p owner (a method's struct / enum, or NULL) naming
 * the declaration: a header line, then one line per exit —
 *
 *     exit-plan: <decl>@<line>: <n> exit(s)
 *     exit: <decl>@<line>:<col> <kind>[ '<label>'][ error][ dead]
 *         [ in-defer@<line>][ in-lambda@<line>]: <obligations>
 *
 * (each exit on ONE line), where <obligations> is `gen-close@<line>`,
 * `gen-free@<line>`,
 * `defer@<line>`, `errdefer@<line>`, `join <d>@<line>` / `join@<line>` or
 * `rewind@<line>`, comma-separated, or `none`.
 */
void velo_lang_exit_plan_print(const velo_lang_exit_plan_t *plan,
                               const velo_ast_node_t *owner, FILE *out);

/**
 * @brief `--dump-exit-plan`: print the plan of every task and struct/enum
 * method with a body of module @p mod_id (0: the main module; generators
 * included; generic templates skipped, their checked clones printed), in
 * declaration order. @p program must have been through the recording check.
 * Returns the number of plans printed, or (size_t)-1 on an allocation
 * failure.
 */
size_t velo_lang_exit_plan_trace(const velo_ast_node_t *program,
                                 uint16_t mod_id, FILE *out);

/* ------------------------------------------------ the S0 recorder --- */

/** @ref velo_lang_exit_rec_sink_t backend ids. */
#define VELO_LANG_EXIT_REC_VM 0u
#define VELO_LANG_EXIT_REC_NATIVE 1u

/**
 * THE CROSS-CHECK RECORDER (S0; Debug builds only). Both backends announce,
 * as they EMIT an escape, each obligation they emit for it: `begin` opens a
 * new emission of the edge keyed @p key (one escape can be emitted several
 * times — a `!` once per error variant on the VM, a defer body's own edges
 * once per inlined copy), `note` appends one obligation to the latest
 * emission of @p key. The key is the escaping node; a block's FALL-THROUGH
 * defers are keyed on the BLOCK and a Domain's fall-through join on its
 * WITH. A JOIN note carries the scope depth in @p scope and a NULL @p node;
 * a GEN_FREE / REWIND note the loop node (both backends since S4). Installed
 * only by a test; with none installed (always, outside one) a note costs a NULL
 * test, and in a Release build the backends' notes compile to nothing
 * (VELO_LANG_EXIT_REC_*).
 */
typedef struct velo_lang_exit_rec_sink {
    void (*begin)(void *ctx, unsigned backend, const velo_ast_node_t *key);
    void (*note)(void *ctx, unsigned backend, const velo_ast_node_t *key,
                 velo_lang_exit_ob_kind_t kind, const velo_ast_node_t *node,
                 uint32_t scope);
    void *ctx;
} velo_lang_exit_rec_sink_t;

/** Install @p sink (NULL uninstalls). Single-threaded use: a test. */
void velo_lang_exit_rec_install(const velo_lang_exit_rec_sink_t *sink);

/** A backend's `begin` (no-op with no sink, or a NULL @p key). */
void velo_lang_exit_rec_begin(unsigned backend, const velo_ast_node_t *key);

/** A backend's `note` (no-op with no sink, or a NULL @p key). */
void velo_lang_exit_rec_note(unsigned backend, const velo_ast_node_t *key,
                             velo_lang_exit_ob_kind_t kind,
                             const velo_ast_node_t *node, uint32_t scope);

#ifndef NDEBUG
#define VELO_LANG_EXIT_REC_BEGIN(backend, key)                                 \
    velo_lang_exit_rec_begin((backend), (key))
#define VELO_LANG_EXIT_REC_NOTE(backend, key, kind, node, scope)               \
    velo_lang_exit_rec_note((backend), (key), (kind), (node), (scope))
#else
#define VELO_LANG_EXIT_REC_BEGIN(backend, key) ((void)0)
#define VELO_LANG_EXIT_REC_NOTE(backend, key, kind, node, scope) ((void)0)
#endif

#endif /* VELO_LANG_EXIT_PLAN_H */
