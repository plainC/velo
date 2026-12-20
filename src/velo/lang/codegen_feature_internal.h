/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_feature_internal.h
 * @brief C backend seam: program-wide feature latches, spawn graph, @extern.
 *
 * The program_has_* / decl_has_feature latches (codegen_feature.c), the spawn
 * graph build (codegen_feature_spawn.c), and @extern wrapper emission
 * (codegen_extern.c). Map of every seam: codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_FEATURE_INTERNAL_H
#define VELO_LANG_CODEGEN_FEATURE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* The program_is_native gate's own feature-latch predicates and the
 * whole-program passes they read — defined in codegen_feature.c and
 * codegen_feature_spawn.c
 * (program_is_native itself is in codegen_decline.c); the statement family's
 * emitters ask most of them a second time to decide WHAT to emit, not just
 * whether the program lowers at all. */
/* Context-carrying predicate over a single node, the shape @p
 * decl_has_feature_ctx's @p pred takes: @p ctx is whatever a caller with
 * extra state (a target struct decl, an element ctype, ...) needs beside the
 * node itself. */
typedef bool (*decl_node_pred_ctx_t)(const velo_ast_node_t *node,
                                     const void *ctx);

/* THE SPAWN GRAPH — one computed classification over every task decl and
 * struct method, replacing four recursive axis walks that each re-derived a
 * piece of it per query (node_calls_task_async, task_is_child_shape's
 * program scans, spawns_reach, program_spawns_byref_arg's scan-of-scans).
 * Built ONCE at emit_program entry from a single walk per body; every
 * former walk is now a bitmap read.
 *
 * TWO EDGE KINDS, because the old walks were deliberately asymmetric and
 * the asymmetry is behavior:
 *
 *  - an EXPLICIT spawn edge (edge_spawn): a `spawn` statement whose target
 *    RESOLVES (spawn_target_decl) to the callee. Spawns resolve, they do
 *    not name-match: a textual match would classify a
 *    sync METHOD sharing a spawned task's name as child-shaped — a phantom
 *    run_fn, dead region machinery, and an un-latched include — and would
 *    equally match a same-named task in another module.
 *  - an IMPLICIT spawn edge (edge_call): a sync CALL to an async callee
 *    (the sync-call-to-async lowering spawns it implicitly). Resolved via
 *    callee_async_target_decl from the CALLER's module — a name match
 *    would miss the DOTTED `m.slow(…)` form and false-match across
 *    modules (both review-caught). The resolver's METHOD arm is
 *    load-bearing: an async METHOD classified child by this edge
 *    gets every child-axis member, the receiver's snapshot-region field
 *    above all; with the task-only resolver the arg emitter stored into a
 *    region member the struct emitter never declared (uncompilable C).
 *    The callee must be async_eff — an implicit-spawn callee is a CHILD
 *    with the child rules, and it may be an OWNER too:
 *    a Domain-opening callee records this edge and is emitted with both
 *    axes' members (child-ness and owner-ness are independent axes).
 *
 * WHO CONTRIBUTES WHICH EDGE: task bodies and method bodies both contribute
 * both kinds to the child-shape answer: a Domain-opening or protocol-dispatched
 * METHOD may `spawn ... inside d` exactly as a task body can
 * (native_sync_call_domain_callee_method / _dispatch), and every one of those
 * spawns needs its CALLEE marked child-shaped for the same reason a task-body
 * spawn does: the callee gets a task struct + run_fn only if something marks
 * it so. An `!is_method[u]` filter on the explicit-spawn arm would cost
 * exactly the programs where it mattered — a callee spawned ONLY from a method
 * body and never itself async on its own account has no other path to
 * child-shape (its async_eff bit is false, so the implicit-edge arm below never
 * fires either), so its struct/run_fn would never be emitted while the
 * method's own spawn site still named them: uncompilable C, undeclared-symbol
 * errors. Every pin that spawns from a method spawns an INDEPENDENTLY async
 * callee (one with its own `sleep`/`await`), whose async_eff bit alone already
 * forces the lowering and hides the gap; only a program that spawns a
 * purely-synchronous callee from a method body exercises it.
 *
 * THE GRAPH IS RESOLVED WITH g_tsubst UNBOUND — a change of evaluation
 * context, not just of cost: the old walks re-ran per query, and
 * task_is_native's per-instantiation queries ran under that
 * instantiation's binding. Built once before any binding, the resolver
 * chain must not read a substitution-sensitive term; today the only such
 * term reachable from here is callee_method_decl's protocol-receiver test,
 * which no constructible program moves (163 corpus programs emit
 * byte-identical C). Anyone adding a tsubst-sensitive term to a resolver:
 * this caller has NO substitution bound (CHECKED: tsubst_assert_unbound()
 * at cg_spawn_graph_build's entry, codegen_feature_spawn.c, so the prose and
 * the fact cannot drift).
 *
 * The closure replaces spawns_reach's depth-64 recursion with a worklist
 * over the union of both edge kinds, so a spawn chain deeper than 64 —
 * which the bound silently declared unreachable — is now found. */
typedef struct cg_spawn_graph {
    const velo_ast_node_t **decls; /* task decls + methods, program order */
    uint16_t *mods;                /* the resolving (declaring) module */
    unsigned char *is_method;
    size_t count;
    unsigned char *edge_spawn; /* [u*count+v]: u explicitly spawns v */
    unsigned char *edge_call;  /* [u*count+v]: u sync-calls async v */
    unsigned char *child;      /* v is child-shaped (see derivation) */
    unsigned char *reach;      /* main transitively spawns v */
    /* v is EFFECTIVELY ASYNC — task_is_async_eff's whole answer, a bitmap
     * built by cg_async_eff_build BEFORE edge_call above (edge_call's own
     * derivation reads it) and before anything else in the codegen.c family may
     * call task_is_async_eff at all. See cg_async_eff_build's doc for what this
     * replaces (a per-query, depth-bounded call-graph walk) and
     * why a whole-program closure is the fix rather than a bigger bound. */
    unsigned char *async_eff;
    /* task_is_native's memo: 0 = not yet computed, 1 = computed
     * FALSE, 2 = computed TRUE, indexed exactly like async_eff (same table,
     * same spawn_graph_index lookup). UNLIKE async_eff this is NOT a
     * whole-program closure built up front — task_inst_is_native_impl asks
     * questions (field/param/return ctypes, boundary-copyability, local
     * rebinding...) no O(1) reachability scan answers, so it stays a real
     * recursive gate. This is a LAZY per-declaration memo of that gate's own
     * result: task_inst_is_native (codegen_native.c) fills a slot the first
     * time a declaration is gated to completion (never on the cycle-guard's own
     * short-circuit — see that function's doc for why a cycle's answer is
     * safe to memoize anyway) and every later query of the same declaration,
     * from ANY caller, is an O(1)-after-the-linear-index read instead of a
     * re-walk of its whole downstream call graph. Without this, a chain
     * `main -> f1 -> ... -> fn -> g` re-derives fn's whole downstream gate
     * once per statement-walk site that asks "is this callee native" AND
     * once per top-level program_is_native entry for every f_i — MEASURED
     * (a counting build): 466030 task_inst_is_native calls at
     * n=8, 1864131 at n=9 (~4x per added hop), 1.77s -> 7.10s wall. */
    unsigned char *native_verdict;
    /* The TENTATIVE half of that memo (the review's cost
     * finding): a verdict computed while its frame leaned on a PROVISIONAL
     * (in-progress) answer is not final until the frame it leaned on
     * closes, but it is still a verdict every later query INSIDE that open
     * frame may reuse — without this a dense parking cycle re-derived each
     * member once per call site, exponential in the cycle's length
     * (measured: 7.9 s at ten members with two call sites each, a timeout
     * at fourteen).
     * Indexed like native_verdict: `native_tent_epoch[i]` is the epoch of
     * the gate frame the entry depends on (0 = no tentative entry),
     * `native_tent_index[i]` that frame's stack index, `native_tent_ok[i]`
     * the verdict. task_inst_is_native's doc has the lifecycle (read, tag,
     * re-tag, promote). */
    uint32_t *native_tent_epoch;
    int *native_tent_index;
    unsigned char *native_tent_ok;
    /* How many entries carry a nonzero native_tent_epoch RIGHT NOW: the frame
     * close in task_inst_is_native promotes / re-tags the entries tagged with
     * its own epoch, which would otherwise scan every declaration per computed
     * frame (O(decls^2) in all). With no tentative
     * entry live the scan finds nothing, so it is skipped. Maintained at the
     * three places an entry becomes nonzero or returns to zero. */
    size_t native_tent_live;
} cg_spawn_graph_t;

/* Defined in codegen_feature.c and codegen_feature_spawn.c. */
bool task_body_emitted(const cg_t *cg, const velo_ast_node_t *d);
/* Does the call @p call need the recursion guard (velo_cg_call_depth or
 * velo_lang_call_depth_end, velo/lang/fault_print.h)? Never in a library unit
 * (its @export runs on its host's threads, which set no stack floor); else
 * when the guard has a form
 * in this program (cg_t.native_has_fallible or native_depth_fatal) and the
 * shared recursion plan (cg_t.recursion, velo/lang/recursion_plan.h) names the
 * call a guard point: the calls at which the VM checks its frame budget.
 * Read by lower_call_general and lower_call_func_value. */
bool cg_call_needs_depth_guard(const cg_t *cg, const velo_ast_node_t *call);
/* Does the method @p decl check the recursion guard at its entry? Exactly
 * when the shared recursion plan names it a guarded dunder (the runtime may
 * enter it with no call in the source), outside a library unit. A program
 * with one is fallible (program_refuses_fatal_guard), so the check latches.
 * Read by the plain-function emitter's entry guard (codegen_task.c). */
bool cg_dunder_needs_entry_guard(const cg_t *cg, const velo_ast_node_t *decl);
/* Has the program a guard point or a guarded dunder at all (the recursion
 * plan names one)? Read by emit_native_program, which picks the guard's form.
 */
bool program_can_recurse(const cg_t *cg);
/* May the program NOT take the guard's fatal form: has it anything a fault
 * unwinds (a spawn, a defer, a `with` block), or a guard point with no
 * statement of its own to name (in a lambda's body, or a prelude body, which
 * is frameless)? */
bool program_refuses_fatal_guard(cg_t *cg);
/* True if @p n contains a CALL anywhere (a call may have a side effect);
 * defined in codegen_feature.c, needed by cg_seq_group's (codegen_seq.c)
 * any_effect test. */
bool node_has_call(const velo_ast_node_t *n);
bool decl_is_extern(const velo_ast_node_t *d);
bool program_any_fn_all(const cg_t *cg, bool (*pred)(const velo_ast_node_t *));
bool program_any_fn(const cg_t *cg, bool (*pred)(const velo_ast_node_t *));
bool program_has_native_lists(const cg_t *cg);
bool program_has_native_arrays(const cg_t *cg);
bool program_has_native_strings(const cg_t *cg);
bool program_has_native_tuples(const cg_t *cg);
bool program_has_native_sets(const cg_t *cg);
bool program_has_native_dicts(const cg_t *cg);
bool program_has_native_dicts_ii(const cg_t *cg);
bool program_has_native_math(const cg_t *cg);
bool program_has_native_floats(const cg_t *cg);
bool program_has_flags_in(const cg_t *cg);
bool program_has_bitcmp_guard(const cg_t *cg);
bool program_has_selfcmp_guard(const cg_t *cg);
bool program_has_boolcmp_guard(const cg_t *cg);
bool program_has_native_range(const cg_t *cg);
bool program_has_hash(const cg_t *cg);
bool program_has_format(const cg_t *cg);
bool node_has_chan_close(const velo_ast_node_t *n);
/* Task @p n binds a `Chan()` mint to a name velo/lang/chan_bind_plan.h
 * admits: its velo_cgchan_rebind_mint (lower_chan_mint_bind) is cgrt.h's. */
bool node_has_chan_mint_hold(const velo_ast_node_t *n);
/* True if @p n's subtree holds a TOTAL match (velo_ast_match_is_total). */
bool node_has_total_match(const velo_ast_node_t *n);
/* True if @p n's subtree holds a request-channel op. */
bool node_has_reqchan_op(const velo_ast_node_t *n);
/* Is @p n itself a request channel's OBLIGATION op: a reply, or a recv on a
 * request channel (which takes a call)? Each reads or writes the task's owed
 * replies (velo_lang_reqstate_t's owed table); an ask is
 * per-task state too, but its whole life is inside the one call. */
bool node_is_reqchan_obligation_op(const velo_ast_node_t *n);
bool program_has_fallible(const cg_t *cg);
bool program_calls_runtime_extern(const cg_t *cg);
bool program_calls_complex_extern(const cg_t *cg);
bool program_calls_refusable_extern(const cg_t *cg);
bool program_declares_runtime_extern(const cg_t *cg);
/* True if the program has a str / bytes literal, or a reflected task name
 * or docstring, longer than a C string literal may be (VELO_CG_STR_LIT_MAX):
 * velo__long_lit is then declared (cg_str_lit). */
bool program_has_long_literal(const cg_t *cg);
bool program_has_print(const cg_t *cg);
bool program_has_str_render(const cg_t *cg);
bool program_has_print_file(const cg_t *cg);
/* THE GENERATOR DEPTH RULE: true if the program declares a
 * generator (a task, or a struct or enum method). Every generator pull and
 * every EAGER collect then enters the shared VELO_GEN_MAX_PULL_DEPTH counter
 * (gen_depth.h) -- unconditionally, as the VM's gen_pull does -- and a
 * refusal faults, so the program threads the native error latch: it is
 * one of native_has_fallible's disjuncts (codegen_program.c). It subsumed
 * the older delegation-only rule (a delegation site lives in a
 * generator). Without it an eager collect
 * recursing through `xs: List[int] = cd(n - 1)` had no depth check
 * natively: the VM faulted at 200, native returned all 301 elements. READ BY
 * codegen_program.c (the native_has_fallible disjunct); emit_native_task_one's
 * eager-form enter/leave relies on it (asserting native_has_fallible). */
bool program_has_generator(const cg_t *cg);
bool program_has_files(const cg_t *cg);
bool program_has_open(const cg_t *cg);
bool program_has_async(const cg_t *cg);
bool program_spawns_byref_arg(const cg_t *cg);
bool program_has_byref_chan(const cg_t *cg);
bool program_has_bounded_domain(const cg_t *cg);
bool program_has_placed_spawn(const cg_t *cg);
bool program_has_channels(const cg_t *cg);
bool program_has_shared(const cg_t *cg);
bool program_has_served(const cg_t *cg);
bool program_has_emit(const cg_t *cg);
bool program_has_sockets(const cg_t *cg);
bool program_has_futures(const cg_t *cg);
bool decl_has_feature_ctx(const velo_ast_node_t *d, decl_node_pred_ctx_t pred,
                          const void *ctx);
/* decl_has_feature_ctx's plain-predicate convenience wrapper:
 * for a caller whose predicate takes no context beyond the node itself. */
bool decl_has_feature(const velo_ast_node_t *d,
                      bool (*pred)(const velo_ast_node_t *));
void cg_spawn_graph_build(cg_t *cg);
bool task_reachable(const cg_t *cg, const velo_ast_node_t *task);
bool task_emits_async_run(const cg_t *cg, const velo_ast_node_t *d);
/* Async-shape predicates shared with the gates. */
bool call_is_print(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
bool call_is_set_priority(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *n);
/* call_name_is (codegen_feature.c), but FALSE when a user task shadows the name
 * — what a BUILTIN arm must ask, so a shadowing `task write(…)` is not
 * hijacked. Reads the checker's recorded call kind, so there is no second
 * opinion to drift. */
bool call_is_unshadowed(const velo_ast_node_t *n, const char *name,
                        uint32_t len);
bool print_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* Does @p task lower to a state-machine run_fn? True when it is effectively
 * async OR spawned. Says NOTHING about whether a plain callable also exists —
 * a spawned-but-sync task has both, and a CALL site must gate on
 * task_emits_plain_fn below. */
bool task_needs_async_lowering(const cg_t *cg, const velo_ast_node_t *task);

/* True if a plain `velo_user_<task>` callable is emitted for @p task. NOT the
 * negation of task_needs_async_lowering — a spawned-but-sync task has both (see
 * codegen_feature_spawn.c). A call site must gate on THIS. */
bool task_emits_plain_fn(const cg_t *cg, const velo_ast_node_t *task);
/* Is the struct method @p md a `__str__` whose ONLY reason to be a state
 * machine is a `reply` of a one-word value? An implicit render runs a dunder
 * where no call is owed (the VM's no-park sub-VM has an empty request state),
 * so its reply always faults and it never parks: such a `__str__` keeps its
 * run_fn for an explicit `b.__str__()` call AND gets a plain symbol for the
 * renders, whose reply is the fault (lower_chan_reply under
 * cg_t.reply_render). Readers: struct_parking_str, the plain-symbol
 * forward declaration and body (codegen_program.c), the gate's local-name
 * rule (codegen_native.c). */
bool str_render_reply_only(const cg_t *cg, const velo_ast_node_t *md);
/* The `__str__` of struct @p sdecl when it has no plain symbol (it lowers only
 * as a state-machine run_fn, e.g. it parks), else NULL. Every implicit call
 * (str(), an f-string, print, a container or sum render, a derived `__str__`'s
 * field op) calls the plain symbol, so a render of such a struct declines. A
 * derived field op is covered because the synthesized derived body holds
 * `str(self.<field>)`, which the str() arm checks. Readers: the str() gate arm,
 * render_type_ok's struct and sum arms, and program_is_native's fallible-main
 * error render (codegen_decline.c). */
const velo_ast_node_t *struct_parking_str(const cg_t *cg,
                                          const velo_ast_node_t *sdecl);
/* Is @p task SPAWNED by somebody — explicitly, or implicitly by the
 * sync-call-to-async lowering? A child needs the child-side members (the result
 * future its owner awaits, its by-ref param snapshot regions), and its adopt
 * and destroy sites key off the same axis.
 *
 * This IS the old file-static `is_spawn_target`, renamed and exported rather
 * than wrapped, so there is one name for one predicate.
 *
 * OWNER and CHILD are INDEPENDENT AXES, not alternatives (an owner-else-child
 * branch in the struct and terminate emitters would be wrong): a task can be
 * BOTH — a spawned child with a Domain of its own. Emitting the
 * union is why this predicate is separate from task_is_owner_shape rather than
 * its negation. */
bool task_is_child_shape(const cg_t *cg, const velo_ast_node_t *task);
/* True when the spawn graph collected @p d as a struct METHOD (vs a
 * top-level task). Read by the spawned-but-sync substitution, whose
 * plain-callee name needs the enclosing struct a method's run emitter does
 * not have — a method keeps the inline body walk. */
bool cg_spawn_graph_decl_is_method(const cg_t *cg, const velo_ast_node_t *d);
bool chain_native_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/** True iff some native function runs `x.copy()` on a sum or
 *  protocol value -- the one reader that decides emit_native_proto_shallow. */
bool program_needs_proto_shallow(const cg_t *cg);
/** True iff some declaration runs `x.deepcopy()` on a receiver
 *  whose resolved static type satisfies @p pred (with @p ctx) -- how a copy
 *  helper's emission condition (program_needs_proto_copy,
 *  struct_needs_container_copy) learns that a `.deepcopy()` names it, as a
 *  crossing of that type would. Over-latching (codegen_feature.c). */
bool program_deepcopies(const cg_t *cg,
                        bool (*pred)(const cg_t *,
                                     const struct velo_lang_type *,
                                     const void *),
                        const void *ctx);

/* Defined in codegen_feature.c. */
bool binop_is_literal_bitand_or(const velo_ast_node_t *n);
bool binop_is_pure_selfcmp(const velo_ast_node_t *n);
bool binop_selfcmp_is_ptr(const velo_ast_node_t *n);
bool binop_is_bool_int_cmp(const velo_ast_node_t *n);
/* Defined with node_has_print, which it mirrors. */
bool node_has_set_priority(const velo_ast_node_t *n);
/* Is @p n an `await h ! TaskFault` (the AWAIT's text names the fault view)?
 * Read by the native fence (task_inst_is_native_impl), the binding gate
 * (domain_await_ok), the await park (emit_async_await_park_into) and the
 * error-union typedef scan (program_has_errunions, emit_native_program). */
bool await_is_fault_view(const velo_ast_node_t *n);
/* Is @p n a select `case r = await h ! TaskFault:` arm (its TYPE node `c`
 * names the view)? Read by native_select_ok, the select capture
 * (emit_native_select) and the typedef scan (emit_native_program). */
bool case_is_fault_view(const velo_ast_node_t *n);
/* Does @p n hold a view, in an await or a select arm? Also read by the park
 * hoist, which leaves a statement holding one alone (ph_head_hoists). */
bool node_has_fault_view(const velo_ast_node_t *n);
/* Does @p n hold a view anywhere but a plain binding's whole right side? */
bool node_has_misplaced_fault_view(const velo_ast_node_t *n);

/* Defined in codegen_extern.c. */
bool program_has_coroutine_extern(const cg_t *cg);

/* @extern C-FFI wrapper emission — defined in codegen_extern.c beside the rest
 * of the @extern marshalling machinery; emit_native_program (codegen_program.c)
 * calls each wrapper family to decide what a program's
 * translation unit needs. */
void emit_extern_wrappers(cg_t *cg);
void emit_extern_strdup_helper(cg_t *cg);
void emit_extern_nrt_wrappers(cg_t *cg);
void emit_extern_cpx_wrappers(cg_t *cg);
void emit_extern_includes(cg_t *cg);
void emit_extern_layout_asserts(cg_t *cg);
bool cg_sys_header_seen(cg_t *cg, const velo_ast_node_t *at, const char *header,
                        size_t header_len);
cx_node_t *lower_extern_handle_cname(cg_t *cg, const velo_ast_node_t *sdecl);
/* THE RECORDED @extern PLAN of @p fn (extern_plan.h), from
 * cg_t::extplan; NULL for a declaration the plan does not cover (not an
 * `@extern` task). Every native reader of an `@extern` signature -- the
 * wrapper emitters, the wrapper-shape predicates, the gates, the call site,
 * the coroutine spawn -- asks this rather than the annotation; no struct on
 * the extern path is found by name. */
const struct velo_lang_extern_decl_plan *cg_extplan(const cg_t *cg,
                                                    const velo_ast_node_t *fn);
/* THE VIEW MODEL's native reader: the ABI kind
 * (a velo_extern_ctype_t: VELO_EXTERN_STR, a scalar row, else
 * VELO_EXTERN_HANDLE) of field @p idx of `@extern` view @p sdecl, from
 * velo_lang_extern_view_model -- the one view-field classifier the VM's
 * extern_view_field reads too, so the two backends cannot classify a field
 * apart. Readers: emit_extern_handle_pins (codegen_struct.c: the accessor's
 * return type, conversion and arena parameter) and the view read in
 * lower_native_expr (codegen_expr.c: the arena argument). */
unsigned cg_extern_view_field_kind(const velo_ast_node_t *sdecl, size_t idx);
/* The C type a native (transparent) `@extern` struct wraps in generated C
 * (its `@extern[name=...]` — the header's real struct type): used for a
 * struct ARG passed by pointer, and — scheduler-scale Slice B — a complex
 * extern's struct RESULT, on both the pack side (codegen_extern.c) and the
 * await-read side (codegen_async_await.c). */
cx_node_t *lower_native_struct_c_type(cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *sdecl);
/* THE EXPLICIT ROW CAST a scalar `@extern` argument crosses into its C
 * symbol with: `(int8_t)` for an `i8`
 * parameter, the row's own C spelling (velo/lang/extern_abi.h), for the
 * plan slot kind @p kind (a velo_extern_ctype_t); NULL for a shape (str,
 * struct, handle, buffer, Emit, Out). An
 * explicit conversion is what keeps a constant outside the declared width
 * (`echo_i8(300)`) from tripping -Werror=overflow -- it wraps exactly as
 * the VM's narrowing pack does. Read at every site that hands a velo value
 * to the C symbol: the direct call (codegen_expr_call.c) and the sync,
 * noreturn and complex wrappers' call-throughs (codegen_extern.c). */
cx_node_t *lower_extern_arg_cast(cg_t *cg, int kind);

/* A `List[str]` boundary parameter annotation (T-CAP b) — read by the
 * codegen emitters AND the noreturn call gate (codegen_gate.c), the
 * one-spelling rule. */
bool extern_type_is_str_list(const velo_ast_node_t *ty);

/* Defined in codegen_extern.c. */
void emit_extern_lit(FILE *out, const char *lit, uint32_t len);
/* The extern plan's recorder (extern_plan.h; Debug builds, a test's sink
 * installed): a native lowering of @p fn's C call begins / lowers C argument
 * @p c as @p kind (declared parameter @p p; @p sd the struct it marshals or
 * NULL; @p out / @p out_kind for an `Out[T]`) / lowers its return. Each is a
 * NULL test with no sink installed. */
void cg_xrec_begin(const velo_ast_node_t *fn);
void cg_xrec_slot(const velo_ast_node_t *fn, uint32_t c, int kind, size_t p,
                  const velo_ast_node_t *sd, bool out, int out_kind);
void emit_extern_handle_cname(cg_t *cg, const velo_ast_node_t *sdecl);
/* The list-shaped residue that has NO native lowering (no recorded type, or
 * an element no slot stores). THE ONE condition the gate and the emitter
 * share: emit_extern_wrappers emits no wrapper for it, and the call gate in
 * native_expr_ok declines the CALL (an uncalled declaration lowers). */
bool extern_out_list_declines(const velo_ast_node_t *fn);
/* Does @p fn's velo_extwrap_ take the arena? ONE predicate for the wrapper's
 * signature (emit_extern_wrappers) and the call site's argument
 * (codegen_expr_call.c), which must agree or the C does not compile. */
bool extern_wrapper_takes_arena(const cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *fn);
bool extern_needs_wrapper(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *decl);
void push_emit_cast(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *fn);
bool extern_has_array_buf_param(const cg_t *cg, const velo_ast_node_t *decl);
/* Is a call to @p decl refused in a World (DEC-TEST-36 (a)): a C-function
 * `@extern` not declared contained=True, in a program that calls one? Read
 * by the four sites that emit the refusal: the velo_extwrap_ body, the
 * noreturn and complex dispatch wrappers, and a direct call
 * (codegen_expr_call.c). */
bool extern_world_refusable(const cg_t *cg, const velo_ast_node_t *decl);
/* Does @p decl's velo_extwrap_ take the fault latch first: a by-address
 * `Array` parameter, or extern_world_refusable? ONE predicate for the
 * wrapper's signature and the call site's argument. */
bool extern_wrapper_takes_err(const cg_t *cg, const velo_ast_node_t *decl);
/* The C test that is true, the latch holding a fault, when @p fn's call must
 * not run: an argument faulted, or a World refuses it
 * (velo_lang_extern_world_refused). */
cx_node_t *extern_world_refused_call(cg_t *cg, const velo_ast_node_t *fn);
bool extern_returns_str(const cg_t *cg, const velo_ast_node_t *fn);
const velo_ast_node_t *extern_returns_native_struct(const cg_t *cg,
                                                    uint16_t mod,
                                                    const velo_ast_node_t *fn);

#endif /* VELO_LANG_CODEGEN_FEATURE_INTERNAL_H */
