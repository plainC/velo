/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_stmt_internal.h
 * @brief C backend seam: statement lowering through program assembly.
 *
 * Split by concern into codegen_stmt.c (blocks, loops, comprehensions, scope
 * rewinds), codegen_stmt_match.c (`match` lowering), codegen_stmt_exit.c (the
 * exit edges: error bails, defers, exit plans, return / fail values),
 * codegen_stmt_lower.c (the lower_native_stmt dispatcher), codegen_stmt_fuse.c
 * (elementwise fusion), codegen_task.c (per-task function emission),
 * codegen_struct.c (enum / struct / protocol-dispatch declaration emission,
 * with codegen_struct_keyed.c, codegen_struct_closure.c and
 * codegen_struct_proto.c), codegen_export.c (the --emit-lib surface, with
 * codegen_export_convert.c and codegen_export_wrap.c), codegen_module.c (the
 * `--emit-module` surface) and codegen_program.c (program assembly and the
 * public entry points). Each
 * function's doc comment is on its definition unless it is given here. The
 * exit-plan readers are codegen_plan_internal.h. Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_STMT_INTERNAL_H
#define VELO_LANG_CODEGEN_STMT_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/escape.h"     /* velo_lang_store_keep_t */
#include "velo/lang/exit_plan.h"  /* velo_lang_ll_call_t */
#include "velo/lang/fault_plan.h" /* velo_lang_fault_tclass_t */

struct velo_lang_exit;      /* exit_plan.h: an exit edge */
struct velo_lang_exit_plan; /* exit_plan.h: a declaration's plan */

/* Initial capacity of the FAULT-SITE table (T2b). The table GROWS (doubling
 * realloc, cg_fault_sites_fini frees it): one row per distinct `path:line:col`
 * a fault edge reports from, bounded by the program's fallible STATEMENTS, and
 * the old fixed 2048 was reachable from valid input (the fuzz
 * generator, tools/fuzz/gen.velo, tripped the Debug assert). 128 covers most
 * programs without a regrow (apps-velo/velofmt.velo emits ~400). */
#define VELO_CG_FAULT_SITES_INIT 128
/* The NATIVE loop-iteration scope
 * (docs/scoped-pools-design.md §2.2). What a rewinding loop reclaims at
 * each pass's exit edge: the task arena, the task's future pool, the
 * regions the pass adopted (only with the arena), or a mix. */
#define CG_SCOPE_REWIND_ARENA 1u   /**< velo_arena_rewind(velo__arena, …) */
#define CG_SCOPE_REWIND_FUTURES 2u /**< velo_lang_future_pool_rewind(…) */
#define CG_SCOPE_REWIND_REGIONS 4u /**< velo_lang_region_pool_rewind(…) */
/* The suffix of a loop arena mark's CARRY FLOOR (`<amark>_cf`, the same C
 * kind: a local beside a local mark, a task field beside a field), which
 * lower_carried_rewind hands velo_cgstr_carry_rewind. Every site that sets
 * a loop's mark sets its floor to it. */
#define CG_CARRY_FLOOR_SFX "_cf"

/* The SYNC backend's own per-loop label chain. See the
 * doc comment on cg_t's sync_loop_chain field (codegen_internal.h) for why
 * this is a small, separate struct rather than the async walker's loop_ctx_t
 * reused: the two backends' EMISSION MODELS differ, not just their data.
 * Async has no real C loop under it at all — every break/continue there,
 * named or not, already lowers to a goto (loop_ctx_t's brk/cont are always
 * live label strings), so its chain carries what every emission needs
 * (domain_depth for the Domain-join count, is_coop for DEC-63-5's decline).
 * Sync keeps its real C `for`/`while`, so an UNNAMED or SAME-LEVEL-named
 * break/continue stays the literal C keyword — byte-
 * identical, and covering the overwhelming majority of every loop in the
 * corpus — and only a genuinely multi-level jump ever needs a label at all.
 * Sync also has no `with Domain()` and no `coop` loop to carry a
 * domain_depth/is_coop FOR: VELO_AST_WITH and a `flag`-marked FOR/WHILE both
 * unconditionally force task_is_async_eff (node_has_async_impl), so a task
 * that reaches this backend's break/continue case at all can contain
 * neither — both async fields would be permanent dead weight here. What IS
 * shared is the two AST-shape PREDICATES that decide whether a label is
 * needed at all (subtree_has_named_ctrl_to / subtree_has_named_ctrl_beneath_
 * nested_loop, codegen_gate_park.c): those have no cg or emission-model
 * dependency, so they are the one copy this slice and codegen_async.c's own
 * need_cont now share, rather than two hand-kept twins.
 *
 * Defined here rather than in codegen_stmt.c because two files need the
 * complete type: codegen_stmt.c (lower_native_loop_open / lower_native_for
 * read cg->sync_loop_chain to splice a `cont` label at the right internal
 * point) and codegen_stmt_lower.c (lower_native_stmt_body's WHILE/FOR cases
 * push it). */
struct sync_loop_ctx {
    const struct sync_loop_ctx *parent;
    /* This loop's FOR / WHILE node — the key the exit plan's REWIND /
     * GEN_FREE obligations name it by, and the one a
     * break/continue's TARGET is resolved to (the plan's @c target, S4: no
     * label search of this backend's own). */
    const velo_ast_node_t *node;
    /* The plan's loop-table entry for @c node (cg_plan_loop; NULL outside a
     * task), and whether THIS lowering pulls it lazily
     * (native_gen_lazy_callee, checked against the entry at the FOR arm) —
     * read by the S0 recorder's GEN_FREE / REWIND notes. */
    const struct velo_lang_exit_loop *pl;
    bool lazy;
    /* This loop's own C LOOP DEPTH: 0 for an outermost loop, parent->depth+1
     * for a nested one — the C-loop-depth notion,
     * read by cg_t's eu_defer_entry_loop_depth guard (codegen_internal.h) to
     * tell a break/continue that escapes a defer body's own governing scope
     * from one targeting a loop the defer body opened itself (which is
     * always STRICTLY deeper than the floor recorded when that body's
     * current re-lowering began). */
    int depth;
    const char *brk_label;  /* non-NULL only if a multi-level break targets
                              this loop from beneath a nested one */
    const char *cont_label; /* same, for continue */
    /* this loop's iteration-scope rewind — cg_loop_rewinds'
     * answer (CG_SCOPE_REWIND_ARENA or 0: a sync C loop never parks, so it
     * mints no future) and the C local holding its loop-entry arena mark.
     * The BREAK/CONTINUE arm reads these, never the predicate, so an edge
     * and the loop it leaves cannot disagree. */
    unsigned rewind;
    const char *amark;
    /* a LAZY generator loop's INSTANCE scope —
     * cg_instance_rewinds' answer and the C local holding the mark
     * lower_native_for's lazy arm takes before the instance's arguments. The
     * instance ends at the loop's own end (exhaustion and a raw `break;`
     * both land on the rewind after the C loop); an edge that leaves this
     * level for an OUTER target rewinds it itself (lower_sync_edge_rewinds),
     * a `goto <brk>` to this loop's own break label included (that label
     * sits after the instance block). */
    unsigned inst_rewind;
    const char *inst_amark;
    /* --trace-gen: a LAZY loop's instance -- the C local
     * `velo__gsi<gen_k>` lower_native_for declares -- and its generator, so
     * an edge leaving this level can write the instance's `free`. Set by
     * lower_native_for's lazy arm; gen_decl NULL otherwise. @c gen_closes:
     * that generator owes a CLOSE when abandoned
     * (velo_lang_gen_owes_close) -- every edge leaving this level calls
     * velo_gen_<g>___I___close on the instance first (cg_gen_level_end). */
    unsigned gen_k;
    const velo_ast_node_t *gen_decl;
    bool gen_closes;
};

/* Defined in codegen_stmt_exit.c. */
cx_node_t *lower_eu_tryprop_hoist(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *prop, unsigned *out_k);
cx_node_t *lower_eu_rewrap_store(cg_t *cg, uint16_t mod, unsigned k);
/* Defined in codegen_stmt_match.c. */
/* The C spelling of a match-pattern CAPTURE's store site
 * (codegen_stmt_match.c): bound through cg_alloc_bind at the identity the
 * checker stamped on @p cap
 * -- a sync body's (name, identity) variable, a frame's member. Every
 * capture write site, sync and goto-match alike. */
cx_node_t *lower_match_capture_target(cg_t *cg, const velo_ast_node_t *cap);
/* `if (<step> == 0 && no fault yet) fault RANGE_STEP_ZERO`, the VM's "range()
 * step must not be zero", for a range step only the run knows; @p step names
 * the once-evaluated step. The ONE copy: the sync for-range
 * (lower_native_loop_open), the resumable walker (emit_async_loop) and the
 * generator walker (emit_gen_branch) each emit it at the loop's setup. */
cx_node_t *lower_range_step_zero_fault(cg_t *cg, const char *step);
/* A SUM, PROTOCOL or (@p tagged false) concrete-STRUCT subject's arm TEST in
 * the goto form both goto machines share (emit_goto_match_arm_test): on no
 * match (a wrong tag, a None obj or pointer, a literal field that differs, a
 * false guard) jump to velo__match<mid>_a<alab>; on a match the captures are
 * bound. The sync twins are lower_any_match_arm / lower_struct_match_arm. */
cx_node_t *lower_goto_any_arm_test(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *pat,
                                   const velo_ast_node_t *guard, unsigned mid,
                                   size_t alab, bool tagged);
/* A heterogeneous-TUPLE subject's arm TEST in the same goto form: on no
 * match (a literal position that differs, no or alternative matching, a
 * false guard) jump to velo__match<mid>_a<alab>; on a match the captures are
 * bound. The sync twin is lower_tuple_match_arm. */
cx_node_t *lower_goto_tuple_arm_test(cg_t *cg, uint16_t mod,
                                     const velo_ast_node_t *pat,
                                     const velo_ast_node_t *guard, unsigned mid,
                                     size_t alab);
/* Defined in codegen_stmt_exit.c. */
/* The sync TRYPROP-root preamble (hoist, error-exit defers, re-wrapped
 * store, jump); the ok value is `velo__eu<k>.velo__ok` afterwards. Shared
 * with the async walker's hoisted-park `!` edge. */
cx_node_t *lower_eu_tryprop_preamble(cg_t *cg, uint16_t mod,
                                     const velo_ast_node_t *prop,
                                     unsigned *out_k);
cx_node_t *lower_eu_rewrap_store_named(cg_t *cg, uint16_t mod, const char *nm,
                                       uint32_t nl);
cx_node_t *lower_eu_tryprop_ok_bind(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *st, unsigned k);
cx_node_t *lower_eu_ok_bind_named(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *st, const char *nm,
                                  uint32_t nl);
/* A TRYPROP's ok half @p ok_val (already lowered) for a slot of ctype
 * @p slot, lang type @p slot_t: an int @p src the checker widened is cast
 * to double first, then a T into a `T | None` slot wraps as
 * lower_optional_wrap wraps any other value (a widened int's payload is
 * f64), and a None ok half into a slot that holds None is spelled as a
 * `None` literal there (lower_native_expr_to_t: an absent record, a None
 * tag, NULL); else @p ok_val unchanged. Read by lower_eu_ok_bind and the
 * `return f() !` arm (codegen_stmt_lower.c). */
cx_node_t *lower_eu_ok_into(cg_t *cg, uint16_t mod, const velo_ast_node_t *src,
                            cg_ctype_t slot,
                            const struct velo_lang_type *slot_t,
                            cx_node_t *ok_val);
/* Defined in codegen_stmt.c. */
/* The list/set element-bind RHS `(<container>)->velo__items[<idx>]`, decoded
 * per the element ctype (float bit-reinterpret / by-ptr cast / plain int slot).
 * @p container is an already-lowered cx expr for the velo_list_i64* (a plain
 * loop's temp, or a coop async for's inlined bare-name iterable). Shared by the
 * plain for (lower_native_loop_open) and the coop async for so the element
 * decode cannot drift. */
cx_node_t *lower_list_elem_read(cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *iter,
                                cx_node_t *container, const char *idx);
/* Defined in codegen_stmt_match.c. */
/* The C condition testing an int (or enum) `match` PATTERN (literal / or /
 * wildcard / capture) against the subject temp `velo__match<seq_id>` — an
 * `== <member>` compare. Shared by the sync match arm (lower_int_match_arm) and
 * the async match emitter (emit_async_match) so both spell the test
 * identically. */
cx_node_t *lower_int_pattern_cond(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *pat, unsigned seq_id);
/* The same for a STR subject: a literal / or-alternative compares by VALUE
 * (velo_cgstr_eq), a wildcard is `1`; the gate admits no capture. Shared by the
 * sync str arm (lower_str_match_arm) and the async match emitter. */
cx_node_t *lower_str_pattern_cond(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *pat, unsigned seq_id);

/* Defined in codegen_stmt.c. */
/* hoist a comprehension used directly as a `for`'s iterable or a
 * bare `return`'s value into a fresh statement-scoped temp — @ref
 * hoist_comprehension_stmt's own doc (codegen_stmt.c) for the full mechanism
 * (cg_t's comp_hoist_node/_name one-shot substitution). Called from
 * lower_native_for/lower_native_loop_open and lower_native_stmt_body's
 * RETURN case (codegen_stmt*.c), and from codegen_async.c's own
 * `return`-that-leaves-a-Domain edge, which bypasses lower_native_stmt. */
cx_node_t *hoist_comprehension_stmt(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *comp);
/** Open a block around the code that reads @p comps (cg_comp_hoists): each is
 * built into its own temp in order, and the rest runs only while no fault
 * latched; the temps stand in for the nodes in lower_native_expr. Returns
 * the substitution mark hoist_comprehensions_close takes. */
int hoist_comprehensions_open(cg_t *cg, uint16_t mod, cx_node_t *seq,
                              const velo_ast_node_t *const *comps, int n);
/** Close what hoist_comprehensions_open(@p n comps) opened. */
void hoist_comprehensions_close(cg_t *cg, cx_node_t *seq, int n, int mark);
cx_node_t *lower_block_stmts_scoped(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *block);
/* Defined in codegen_stmt_exit.c. */
/* The VALUE of a `return <val>` in a task whose return ctype is CT_ERRUNION,
 * in its TWO arms — an ok value gets wrapped
 * (`( velo_cgeu_X ){ .velo__is_err = 0, .velo__ok = <val> }` into @p ut), a
 * value that IS ALREADY the union passes straight through. Shared by all four
 * return sites (plain sync, the defer hoist, the main/spawned-task result
 * store, and the async Domain-ESCAPE return), which must agree: a fallible
 * owner's result slot is the union either way. ONE COPY of the
 * choice, because a site that wrapped what it should pass through emits C that
 * does not compile and nothing but a parity case can see it. */
cx_node_t *lower_eu_return_value(cg_t *cg, uint16_t mod,
                                 const struct velo_lang_type *ut,
                                 const velo_ast_node_t *val);
/* A value stored into union @p ut (a List element, a field): passed through,
 * its ok half wrapped, or one of its errors wrapped as the error half, as
 * cg_eu_value_role answers. */
cx_node_t *lower_eu_value(cg_t *cg, uint16_t mod,
                          const struct velo_lang_type *ut,
                          const velo_ast_node_t *val);

/* A `fail`'s error value, shared by the SYNC FAIL arm and the Domain-escape
 * one (see codegen_stmt_exit.c). _open emits `{` + the velo__dfail hoist and
 * leaves the indent raised; _union_expr emits the union literal that reads it.
 * The callers differ only in where the block closes. */
cx_node_t *lower_fail_value_open(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *err);
/* `if (*velo__err != VELO_SUCCESS) { velo_cgsite(<cur site>); }`
 * — the fault SITE of a `return`/`fail` value @p val, which the statement
 * fault edge exempts (codegen_stmt_exit.c has the contract and the caller list:
 * the valued RETURN arms and lower_fail_value_open's three FAIL emitters).
 * Empty without a latch, a position, or a value that can fault. */
cx_node_t *lower_return_fault_site(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *val);
cx_node_t *lower_fail_union_expr(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *err);
/* Contracts above their definitions in codegen_stmt_exit.c. */
cx_node_t *lower_gen_step_failed(cg_t *cg, cx_node_t *proto);
cx_node_t *cg_gen_acc_value(cg_t *cg, uint16_t mod, const velo_ast_node_t *gen);

cx_node_t *lower_eu_defer_bodies_down_to(cg_t *cg, uint16_t mod, int down_to,
                                         bool error_exit);
/* One armed defer / errdefer body (@p defer, an errdefer when @p err) lowered
 * for a generator's CLOSE function (velo_gen_<g>___I___close): the
 * exit edges' defer re-lowering, with no S0 recorder key (the close is no
 * exit-plan edge; the VM's close landings are recorded by neither). */
cx_node_t *lower_gen_close_defer(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *defer, bool err);
/* The sync RETURN / FAIL arms and the sync `!`
 * preamble call this on their plan entry — an escape that owes a Domain JOIN
 * is the walker's own edge, so reaching the sync lowerer with one is
 * gate/emitter drift: a loud cg_fail, never a silently unjoined scope (the
 * defer-run check in lower_exit_defers_range catches it only when the edge
 * also owes a defer). */
void cg_sync_edge_join_belt(cg_t *cg, const struct velo_lang_exit *x);

/* The latch conjunct a CONDITION is AND-ed with, so a faulted task stops
 * testing conditions: `*velo__err == VELO_SUCCESS && `, or "" for a program
 * with nothing fallible (which has no velo__err to read).
 *
 * ONE SPELLING, because it had six — across two TUs, related by nothing but a
 * grep for the string. This is a condition read at more than one emitter site,
 * which by this project's rule is a named predicate rather than a literal. The
 * conjunct TEXT was identical at all six, but the literals were not: one had it
 * fused with the opening paren of a parenthesised condition, and one had been
 * split across two adjacent literals by clang-format. Nothing was keeping them
 * in step, and a drifted copy is invisible to the compiler.
 *
 * NO CENSUS HERE ON PURPOSE — `grep cg_latch_conjunct` is the live one, and
 * codegen_async.c's fault-bail comment ("DO NOT PUT A COUNT HERE"; it once said
 * SIX sites and was wrong by half) is this codebase's own precedent for why a
 * written-down list rots. That it HAD six cannot go stale, so that stays.
 *
 * NOT the same thing as emit_latch_skip_to / emit_latch_guard_open, which emit
 * a whole GUARD (`if (...) { ... }` or a `goto`). This is a fragment spliced
 * into a condition the caller is already building, which is why those two could
 * not absorb these sites. */
const char *cg_latch_conjunct(const cg_t *cg);

/* A statement HEAD (an `if`/`elif`/`while` condition,
 * a `match` scrutinee) lowered so a fault raised INSIDE it is stamped with the
 * statement's own site right after the head evaluates -- before any nested
 * statement's edge can observe the latch first. A condition rides as
 * `velo_cghead(<cond>, velo__err, N)` (the _Bool the C `if` would test anyway);
 * a match scrutinee is taken through lower_native_head_leave. Plain
 * lower_native_expr output without a latch or a position (nothing fallible).
 * Callers: the sync IF/WHILE arms of lower_native_stmt_body and the async
 * if/loop emitters; first-wins, so an inner stamp stands. */
cx_node_t *lower_native_head_cond(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *cond);
/* A `match` scrutinee's fault edge, after it is stored into its temp: on a
 * latched fault, the HEAD row's site (the statement's, never read from the
 * cursor), the fault's cleanup and the leave (lower_native_fault_jump), so
 * no arm runs on a faulted subject (the VM's fault ends the task at the
 * head). Empty without a latch or a position, for a plain name or literal
 * (return_needs_fault_site), or where the plan says the head cannot fault;
 * inside a defer body (where nothing jumps) only the site is stamped.
 * Callers: lower_native_match and lower_opt_match_subject
 * (codegen_stmt_match.c), emit_goto_match_subject (codegen_async_branch.c). */
cx_node_t *lower_native_head_leave(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *head);
/* A statement's fault edge: `if (*velo__err != VELO_SUCCESS) { <site>
 * <cleanup> <leave> }`, the site the cursor's (cg->cur_fault_site), the
 * cleanup lower_fault_defers, the leave lower_native_error_bail. Callers:
 * lower_native_stmt (after a statement), lower_native_head_leave. */
cx_node_t *lower_native_fault_jump(cg_t *cg, uint16_t mod);
/* A Dict / Set loop's step check conjunct (cg_iter_changed_fault), for
 * @p loop a FOR or a COMPREHENSION over collection temp @p coll whose entry
 * version is @p ver: `velo_cgiter_same(velo_cgkeyed_ver((<coll>)->velo__index),
 * <ver>, velo__err, <kind>) && `, wrapped in velo_cghead with the `for` head's
 * site where the fault plan's FOR-STEP rule says a step can fault and the
 * program keeps positions (a comprehension's fault keeps its statement's, the
 * cursor's); empty for any other iterable. */
cx_node_t *lower_iter_step_check(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *loop, cx_node_t *coll,
                                 const char *ver);
/* An ASYNC park operand's head (a `with Domain(<deadline>)` duration, a
 * `select` `timeout <ms>` duration): after it is
 * evaluated, `if (*velo__err != VELO_SUCCESS) { velo_cgsite(N); goto
 * velo__terminate; }`, N the site the fault plan's HEAD row blames (the
 * `with`, the `timeout` arm). The stamp names the operand's own statement
 * (first-wins, so an inner stamp stands) and the bail leaves before the
 * operand's latched value is used: a park cannot skip itself, it WAITS
 * (emit_fault_bail_if_latched), and a deadline's range check would replace
 * the fault's message. Empty where lower_native_head_leave is (no latch, no
 * position, a head that cannot fault). Callers: emit_async_domain_block's
 * deadline (codegen_async_domain.c), lower_native_select's timeout
 * (codegen_async_park.c). */
cx_node_t *lower_native_head_bail(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *task,
                                  const velo_ast_node_t *head);
/* Defined in codegen_stmt.c. */
/* An indentation run at cg->indent, as a cx node. */
cx_node_t *cx_indent(cg_t *cg);

/**
 * Does store @p n (an ASSIGN, or a builtin `append` / `add` CALL) of the
 * current task keep what it stores in the task's LONG-LIVED arena
 * (`velo__ll`; the exit plan's velo_lang_exit_plan_store_long_lived)? It
 * then grows its container there and copies a `str` it keeps there.
 * READERS (keep this list exact): codegen_stmt_lower.c  the Dict store arm;
 * codegen_expr_builtin.c  the Set `add` arm (the List and field arms ask
 * cg_store_keep).
 */
bool cg_store_long_lived(cg_t *cg, const velo_ast_node_t *n);

/**
 * How long-lived store @p n of the current task keeps its value (the exit
 * plan's velo_lang_exit_plan_store_keep): @c VELO_LANG_KEEP_STR copies a
 * `str` into `velo__ll`, @c VELO_LANG_KEEP_SHARED stores the value as it is
 * and mints a sum or protocol element's cell in `velo__ll`, as
 * @c VELO_LANG_KEEP_BUILT does with a record its constructor built there;
 * @c VELO_LANG_KEEP_NONE outside the plan's long-lived stores.
 * READERS (keep this list exact): codegen_stmt_lower.c  the Dict store, the
 * List element store and the field store arms; codegen_expr_builtin.c
 * lower_call_append.
 */
velo_lang_store_keep_t cg_store_keep(cg_t *cg, const velo_ast_node_t *n);

/**
 * The C name of the long-lived region @p dest names (the exit plan's
 * @c ll_dests): `velo__ll` for -1, the task's own; `velo__dst<i>` for the
 * body's destination parameter i (MM v4 slice C).
 * READERS (keep this list exact): codegen_stmt.c  cg_store_ll_arena,
 * cg_placed_ll_arena; codegen_task.c  the body's signature and its
 * wrappers; codegen_expr_call.c  call_push_context.
 */
const char *cg_ll_arena_name(int dest);

/**
 * The C name of the region long-lived store @p n of the current task keeps
 * into (cg_ll_arena_name of its @c ll_dests entry).
 * READERS (keep this list exact): codegen_expr_builtin.c
 * lower_call_append, the Set `add` arm; codegen_stmt_lower.c  the Dict
 * store, the List element store and the field store arms (the Dict value
 * and List element stores also for a sum or protocol element's cell,
 * lower_slot_store_in).
 */
const char *cg_store_ll_arena(cg_t *cg, const velo_ast_node_t *n);

/**
 * The C name of the region placed value @p n of the current task is built
 * in (cg_ll_arena_name of its @c ll_placed_dests entry).
 * READERS (keep this list exact): codegen_expr_binary.c  lower_binary_str;
 * codegen_expr_call.c  lower_call_struct_ctor.
 */
const char *cg_placed_ll_arena(cg_t *cg, const velo_ast_node_t *n);

/**
 * The current task's exit-plan entry for CALL @p call when it names a
 * region for a callee's destination parameter, else NULL.
 * READERS (keep this list exact): codegen_expr_call.c  call_push_callee,
 * call_push_context.
 */
const velo_lang_ll_call_t *cg_ll_call(cg_t *cg, const velo_ast_node_t *call);

/**
 * @p task's destination parameters (the exit plan's @c ll_dest_params) when
 * its region is made per call, else 0: its body then takes a
 * `velo_arena_t *velo__dst<i>` for each, and a `velo_lld_` entry takes them
 * from a call that names them.
 * READERS (keep this list exact): codegen_task.c  lower_native_signature,
 * emit_ll_call_wrapper, emit_native_task_one; codegen_program.c  the forward
 * declarations; codegen_expr_call.c  call_push_callee.
 */
uint16_t cg_task_ll_dests(cg_t *cg, const velo_ast_node_t *task);

/**
 * Is @p n (a str `+` BINARY, or a struct constructor) of the current task
 * the value of a long-lived store, built straight in `velo__ll` (the exit
 * plan's velo_lang_exit_plan_value_placed)? Its final concatenation (or the
 * record) then allocates there and the store keeps it without a copy.
 * READERS (keep this list exact): codegen_expr_binary.c  lower_binary_str;
 * codegen_expr_call.c  lower_call_struct_ctor;
 * codegen_stmt_lower.c  the Dict store, the List element store and the
 * field store arms; codegen_expr_builtin.c  lower_call_append.
 */
bool cg_value_placed_long_lived(cg_t *cg, const velo_ast_node_t *n);

/**
 * Does @p task hold a LONG-LIVED arena (`velo__ll`, a task member beside
 * `velo__arena`, brought up and freed with it): its plan has a long-lived
 * store and its region is the task's (a region root, not ll_per_call)? A
 * body emitted as its own C function takes it as a parameter after
 * `velo__arena` (a region root's only caller is its run wrapper).
 * READERS (keep this list exact): codegen_task.c  the member, the init and
 * alias, the fini, the signature; codegen_async.c  the member;
 * codegen_async_run.c  the init and alias, the settle and terminate finis,
 * the sync body's call.
 */
bool cg_task_has_ll(cg_t *cg, const velo_ast_node_t *task);

/**
 * Is @p task's long-lived region made PER CALL (the exit plan's ll_per_call,
 * escape.h VELO_LANG_LL_CALL)? Its body is then emitted as a static
 * `velo_llb_` function taking `velo__ll`, behind a wrapper of the task's own
 * name that borrows the region from `velo__arena` and adopts it back when
 * the body returns, whichever way it returns (natively only when
 * cg_task_ll_borrows holds; the VM always adopts).
 * READERS (keep this list exact): codegen_task.c  emit_native_task_one (the
 * body's signature and the wrapper); codegen_stmt.c  cg_task_ll_borrows.
 */
bool cg_task_ll_per_call(cg_t *cg, const velo_ast_node_t *task);

/**
 * Is @p task a per-call task whose BODY is a child task's run_fn natively
 * (task_is_async_eff: it reaches a native park position, a `reply` or a TLS
 * position included; docs/outer-mutation-rewind-design.md 7.5, 7.11)? The
 * task then holds a `velo__dst<j>` member per destination parameter (set by
 * a hidden spawn naming a region, else NULL) and `velo__ll` beside
 * `velo__arena`, borrowed at the first entry from the arena the child
 * allocates in (its own, or its caller's frame it borrows) and adopted back
 * into that arena at the terminate, whichever way the child ends; a settle
 * frees it with the arena without unlinking it from its lender's tail
 * chain, sound only because a settle proves the lender is never used again.
 * READERS (keep this list exact): codegen_async.c  the members;
 * codegen_async_run.c  the run_fn belt, the borrow and aliases, the
 * settle's fini, the terminate's adoption; codegen_async_spawn.c  the hidden
 * spawn's destinations.
 */
bool cg_task_ll_child(cg_t *cg, const velo_ast_node_t *task);

/**
 * Does a call of per-call @p task that names no destination borrow a region
 * for it (the exit plan's ll_call_borrows)? When not, the wrapper hands the
 * body `velo__arena` as `velo__ll` and as each destination its caller names
 * none for: a call per op pays no borrow and adoption.
 * READERS (keep this list exact): codegen_task.c  emit_ll_call_wrapper;
 * codegen_stmt.c  lower_call_rewind (a CALL scope must have borrowed).
 */
bool cg_task_ll_borrows(cg_t *cg, const velo_ast_node_t *task);

/**
 * @brief THE native answer to "does @p loop's ITERATION scope rewind, and
 * what": a CG_SCOPE_REWIND_* bit set, 0 = it does not rewind.
 *
 * Nonzero only when the exit plan's loop table (cg_plan_loop; its verdict
 * is velo_lang_scope_value_escapes_carrying, escape.c, the ONE proof both
 * backends read, computed once per loop) rules @p loop an eligible ITERATION
 * scope of @p task AND the emitted function has something to rewind: the task
 * arena (in scope as `velo__arena` iff native_uses_arena) and, among the
 * @p pools the function's task struct declares (cg_async_scope_pools: a
 * CG_SCOPE_REWIND_FUTURES / _REGIONS set, 0 for a sync C loop), the future
 * pool and the adopted-region pool (the latter only with the arena, and never
 * in a task that borrows its caller's frame). Always 0 for a task the
 * recording check never stamped (no rtype) and with no checked program. A
 * GENERATOR's body is asked like any other since S4: a loop whose pass yields
 * is declined by the predicate (yield-in-scope — while suspended, the consumer
 * mints into the same arena), and the step machine lowers a yielding loop
 * itself without ever asking; a yield-free loop runs inside one step call (or
 * one eager-collect call) and rewinds there.
 *
 * READERS (CLAUDE.md's named-predicate rule — keep exact):
 *   - codegen_stmt_lower.c  the WHILE arm (sync C loop: the C-local mark)
 *   - codegen_stmt_lower.c  the FOR arm (sync C loop: the mark inside
 *                      lower_native_loop_open, after the iterable)
 *   - codegen_async_loop.c  emit_async_loop, emit_async_chan_for and
 *                      emit_async_file_for (the persisted-field mark, the
 *                      `_cont` rewind, the loop_ctx_t the BREAK/CONTINUE arm
 *                      reads)
 *   - codegen_async_park.c  emit_async_recv_loop (S4: the recv loop's persisted
 *                      mark before its pre-guard; the rewind before its back
 *                      edge, through cg->recv_loop_amark / _rmark),
 *                      asked with cg_recv_loop_pools(cg->async_scope_pools)
 *   - codegen_async.c  emit_async_scope_mark_fields, emit_native_async_
 *                      struct's helper (declares the persisted
 *                      `velo__scopeN_amark` / `_fmark` / `_rmark` fields
 *                      for exactly the loops this admits AMONG those
 *                      classify_async_stmt sends to emit_async_loop or
 *                      emit_async_recv_loop — it MUST pass the same @p pools
 *                      the run emitter will: the task's
 *                      (cg_async_scope_pools) for the former,
 *                      cg_recv_loop_pools of them for the latter).
 *
 * The sync and async BREAK/CONTINUE lowerings never call it: they read the
 * answer cached in their loop frame (sync_loop_ctx / loop_ctx_t), so an edge
 * and its loop cannot disagree.
 */
unsigned cg_loop_rewinds(cg_t *cg, const velo_ast_node_t *task,
                         const velo_ast_node_t *loop, unsigned pools);

/**
 * @brief THE native answer to "is the lazy generator loop @p loop an INSTANCE
 * scope that rewinds" (docs/scoped-pools-design.md §2.3):
 * CG_SCOPE_REWIND_ARENA, or 0 = it does not rewind.
 *
 * Nonzero only when the exit plan's loop table (cg_plan_loop:
 * velo_lang_scope_value_escapes_carrying, computed once per loop) rules @p loop
 * (a `for` whose iterable is a lazy generator pull — the caller has
 * classified it with native_gen_lazy_callee) an eligible INSTANCE scope of @p
 * task and the emitted function has a task arena. Never the future pool: a
 * native lazy loop is a park-free sync C loop (a parking body declines the
 * program), so no cell it could mint is ever settled-and-consumed inside it. 0
 * for a task the recording check never stamped and with no checked program.
 * Inside a generator's body (an instance whose `for` does not yield runs within
 * one step call) it is asked like anywhere else; a `for` that yields is
 * declined by the predicate (yield-in-scope).
 *
 * READERS (CLAUDE.md's named-predicate rule — keep exact):
 *   - codegen_stmt_lower.c  the FOR arm (decides it; caches it in the loop's
 *                      sync_loop_ctx frame, which lower_native_for's lazy arm
 *                      — the mark at the instance block's open and the
 *                      rewind at its end — and lower_sync_edge_rewinds — the
 *                      break/continue edges that leave the level — read)
 */
unsigned cg_instance_rewinds(cg_t *cg, const velo_ast_node_t *task,
                             const velo_ast_node_t *loop);

/** The preorder ordinal of @p loop among every FOR/WHILE node of @p task's
 * body (-1 when absent) — the stable id that names an ASYNC loop's persisted
 * mark fields, computed identically by the struct and run emitters. */
int cg_scope_loop_ordinal(const velo_ast_node_t *task,
                          const velo_ast_node_t *loop);

/** One loop level's rewind statement(s): `velo_arena_rewind(velo__arena,
 * <amark>);` when @p what has CG_SCOPE_REWIND_ARENA and
 * `velo_lang_future_pool_rewind(&velo__t->velo__futures, <fmark>);` when it
 * has CG_SCOPE_REWIND_FUTURES, and `velo_lang_region_pool_rewind(…, <rmark>);`
 * after the arena's when it has CG_SCOPE_REWIND_REGIONS (@p rmark may be NULL
 * otherwise). Empty for @p what == 0. @p loop is the
 * ITERATION or INSTANCE scope's FOR/WHILE: the arena rewind then carries the
 * plan's CARRIED bindings across it (each copied out before it and back in
 * after it), so every rewind of every edge passes its loop here. */
cx_node_t *lower_scope_rewind(cg_t *cg, unsigned what, const char *amark,
                              const char *fmark, const char *rmark,
                              const velo_ast_node_t *loop);
/* Defined in codegen_stmt_exit.c. */
/* The PROPAGATE edge's store of error cgproto @p proto (codegen_stmt_exit.c):
 * a failed step's, a task's result union, or an eager collect's return,
 * by the enclosing shape. Read by the error-union machinery, the sync lazy
 * pull's propagate path and emit_async_lazy_for's. */
cx_node_t *lower_eu_propagate_proto(cg_t *cg, uint16_t mod, cx_node_t *proto);

/* Defined in codegen_stmt.c. */
void cx_emit_lead_comment(cg_t *cg, const cx_node_t *self);
void cx_emit_trail_comment(cg_t *cg, const cx_node_t *self);
cx_node_t *lower_native_block(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *block);
cx_node_t *lower_sync_scope_mark(cg_t *cg, const char *amark);
cx_node_t *lower_call_mark(cg_t *cg);
cx_node_t *lower_call_rewind(cg_t *cg, const char *result);
cx_node_t *lower_sync_edge_rewinds(cg_t *cg, const struct velo_lang_exit *x,
                                   const struct sync_loop_ctx *target,
                                   bool with_target, bool target_instance);
const struct sync_loop_ctx *
sync_loop_ctx_resolve(const struct sync_loop_ctx *chain,
                      const struct velo_lang_exit *x);
bool defer_body_break_escapes(const cg_t *cg,
                              const struct sync_loop_ctx *target);
cx_node_t *lower_native_for(cg_t *cg, uint16_t mod, struct sync_loop_ctx *frame,
                            const velo_ast_node_t *node);
/* Defined in codegen_stmt_match.c. */
/* The payload temp `velo__match<seq_id>` of a match over a `T | None`
 * already in `velo__mopt<seq_id>`: its value field, or (a pointer payload)
 * the pointer itself. Shared by the sync and goto match prologues. */
/* The test of a `T | None` match temp `velo__mopt<seq_id>`: present, or
 * (@p present false) absent; a pointer payload's None is NULL. Read by the
 * sync arm (lower_opt_match_arm) and the goto arm test
 * (emit_goto_match_arm_test). */
cx_node_t *opt_presence_cond(cg_t *cg, unsigned seq_id, bool niche,
                             bool present);
cx_node_t *lower_opt_match_payload(cg_t *cg, uint16_t mod,
                                   const struct velo_lang_type *payload,
                                   cg_ctype_t pct, unsigned seq_id);
cx_node_t *lower_native_match(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *node);
/* The dead fall-through edge of a TOTAL match; see its
 * definition. Read by lower_native_match, emit_async_match, emit_gen_match. */
void emit_match_dead_edge(cg_t *cg, cx_node_t *seq,
                          const velo_ast_node_t *match);
/* Defined in codegen_stmt.c. */
/* The comprehension-hoist seam (hoist_comprehension_stmt) needs it
 * from lower_native_loop_open, which codegen_stmt.c defines above it; the
 * LET/ASSIGN bound-comprehension arms (codegen_stmt_lower.c) call it too. */
cx_node_t *lower_native_comprehension(cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *root,
                                      const char *tgt, uint32_t tgtlen);
/* Defined in codegen_stmt_exit.c. */
cx_node_t *lower_native_error_bail(cg_t *cg, uint16_t mod);
/**
 * The FAULT edge's cleanup (docs/defer-on-cancel-design.md §10), emitted
 * right before a fault bail's leave (lower_native_error_bail /
 * emit_fault_bail_goto) and nothing else: in a SYNC body every armed defer
 * and errdefer inline, innermost first, each under a clear latch, a fault
 * inside one dropped (velo_cgfault_drop), then the original fault restored;
 * in an ASYNC run with a chain (cg_fault_chain_on) only the chain head
 * (`velo__fhead`), terminate runs the cancel chain's landings in fault mode
 * (emit_cancel_chain). Empty with nothing armed, in a generator body
 * (DEC-DC-8: a generator's armed defers run on close, never on a fault) and
 * inside a defer body. Callers: lower_native_stmt's statement bail,
 * lower_return_fault_site, emit_fault_bail_goto.
 */
cx_node_t *lower_fault_defers(cg_t *cg, uint16_t mod);
/** `velo__t->velo__fhead = <head>; ` — the fault chain's head for a fault at
 * cur_fault_node (or what an edge owes, fault_owed_on), on the line of a
 * `goto velo__terminate` — or an empty node outside an async run with a
 * chain (cg_fault_chain_on) or with nothing armed. Read by
 * emit_fault_bail_goto and every raw fault goto of the spawn emitters
 * (codegen_async_spawn.c). */
cx_node_t *cg_fault_head_set(cg_t *cg);
/* Defined with the error-union machinery; the fallible lazy pull's propagate
 * edge (lower_native_for) needs it above its definition. */
cx_node_t *lower_eu_defer_bodies(cg_t *cg, uint16_t mod, bool error_exit);
bool return_needs_fault_site(const cg_t *cg, const velo_ast_node_t *val);
/** Native's classification of @p n's type for the may-fault rule
 * (fault_plan.h); read by head_cannot_fault and lower_native_stmt. */
velo_lang_fault_tclass_t cg_fault_tclass(const velo_ast_node_t *n);
cx_node_t *lower_fail_proto_expr(cg_t *cg, const velo_ast_node_t *err);

/* Defined in codegen_stmt_lower.c. */
cx_node_t *lower_native_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);

/* Defined in codegen_stmt_expr.c. */
/** An EXPR_STMT's native lowering, the dispatcher's arm for it (read by
 *  lower_native_stmt_body). */
cx_node_t *lower_native_expr_stmt(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n);

/** Free the fault-site table; called once at emit teardown. */
void cg_fault_sites_fini(cg_t *cg);
/* Intern the fault site of statement (or head, or lambda) @p n and return
 * its index into the emitted `velo__sites[]` (0 = nothing to report, and
 * nothing to emit) — the value @c cur_fault_site is set to (T2b).
 *
 * THE POSITION IS THE FAULT PLAN'S (fault_plan.h): the row
 * keyed on @p n in the plan of @c cur_native_task (cg_plan_site) names the
 * node whose start is interned — the statement's own, a head's statement,
 * nothing for a lambda — so this emitter re-derives no position from the
 * node. A node with no row is a loud internal error (assert, then a
 * decline), except a stack COPY of the open escape (the RETURN arm's
 * shapes), keyed on its original exactly as cg_plan_exit keys it.
 *
 * THE MODULE COMES FROM @p mod, NOT from the node. The loader stamps `mod_id`
 * on DECLARATIONS only, so a statement inside an imported task reads 0 — which
 * would name the entry file for exactly the fault whose file matters most.
 * `mod` is the module whose body is being lowered, the same term the checker's
 * own cross-module diagnostics use (b2289def).
 *
 * De-duplicated on (path, line, col): a statement can emit more than one fault
 * edge, and the table is meant to be one row per source position. */
int cg_fault_site_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* The node @p n's fault blames, and in @p path_out its file, without a row:
 * cg_fault_site_index's resolution, which it reads. NULL when the fault has
 * no position of its own (a lambda, a bare desugar, a prelude body) or on a
 * failure. */
const velo_ast_node_t *cg_fault_blame(cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *n,
                                      const char **path_out);
/* Emit the C declaration for every arg-sequencing temp reserved since index
 * @p start (cg_arg_temp_new -- `cg->arg_temps[start..n_arg_temps)`), in
 * reservation order, appended to @p seq at the current indent; then reset
 * `cg->n_arg_temps` back to @p start. @p mod is used only to resolve a
 * temp's own struct/type name (cx_emit_native_type), same as any other
 * declaration site. The ONE place that turns a pending cg->arg_temps entry
 * into a C declaration, shared by lower_native_stmt's own per-statement
 * window (codegen_stmt_lower.c) and lower_native_async_spawn_call's per-spawn
 * window (codegen_async_spawn.c) -- each opens its own declaration
 * scope but neither should carry a second copy of this loop. A no-op (besides
 * the reset) when nothing was reserved. */
void cg_arg_temp_flush(cg_t *cg, uint16_t mod, cx_node_t *seq, int start);

/* Defined in codegen_task.c. */
/* A module entry's exit into its result slot: after every release, as the last
 * thing the epilogue does to the task. Both entries call it. */
void emit_module_result_finish(cg_t *cg, cx_node_t *fn,
                               const velo_ast_node_t *task);

/* Latch a terminate signal on arrival: a suspending cleanup resumes in another
 * state, so the epilogue cannot read it off sched_state. */
void emit_module_cancel_note(cg_t *cg, cx_node_t *fn);

/* A FALLIBLE `main`'s error-half render into velo__t->velo__err_msg,
 * emitted FIRST at velo__terminate — by emit_native_main_task
 * for a sync main and emit_native_async_run for an async one. */
void emit_main_error_render(cg_t *cg, cx_node_t *fn,
                            const velo_ast_node_t *task);
/* Task/node shape predicates. */
bool is_main_task(const velo_ast_node_t *task);
bool is_entry_task(const cg_t *cg, const velo_ast_node_t *task);
/* The entry's `args: str` parameter (EMB5), or NULL if it declares none. The
 * ONE predicate behind every site that emits, fills or reads that parameter —
 * in BOTH entry emitters, which is the whole reason it is shared rather than a
 * file static: a sync entry's filler lives in emit_native_main_task and an
 * async one's in codegen_async.c's start-once block, and an async entry with
 * the parameter but no filler SEGFAULTED (measured, parity rc=139). */
const velo_ast_node_t *entry_args_param(const cg_t *cg,
                                        const velo_ast_node_t *task);
/* Does entry_args_param's (non-NULL) parameter name `List[str]` rather than
 * `str`? NULL-safe (false for no parameter at all), so a
 * caller may pass entry_args_param's own result straight through. */
bool entry_args_is_list(const velo_ast_node_t *param);
/* THE ARGV-LIST PROLOGUE, shared by emit_native_main_task's
 * sync fill and codegen_async.c's async start-once fill — see its own doc in
 * codegen_task.c. @p lhs_prefix is "" (sync, a bare local) or "velo__t->"
 * (async, a persisted member); @p declare prepends the `velo_list_i64 *` type
 * for the sync caller's not-yet-declared local; @p arena_expr is the arena C
 * expression already in scope at the caller's own point in its prologue. */
void emit_entry_argv_list_fill(cg_t *cg, cx_node_t *fn, const char *lhs_prefix,
                               bool declare, const velo_ast_node_t *param,
                               const char *arena_expr);

/* Defined in codegen_task.c. */
cx_node_t *lower_native_signature(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *task,
                                  const velo_ast_node_t *owner, bool decl_only);
void emit_native_task(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                      const velo_ast_node_t *owner);
void emit_native_main_task(cg_t *cg, uint16_t mod, const velo_ast_node_t *task);

/* Defined in codegen_struct.c. */
/* The PROTOCOL slot a struct provides for method @p m, or NULL — moved OUT
 * to codegen_struct.c with the rest of the protocol-dispatch machinery;
 * declared here (rather than a local forward declaration) because
 * codegen_classify.c's proto_dispatch_impls still calls it. */
bool struct_provides_slot(const cg_t *cg, const velo_ast_node_t *s,
                          const velo_ast_node_t *m);
/* The generated-name prefix of a container-of-struct copy helper for ctype @p
 * ft (velo_cguser_copylist_ / copydict_si_ / copydict_ii_); NULL if not a
 * container. The full name is <pfx><ElemStruct>__rec. */
const char *container_copy_pfx(cg_ctype_t ft);
/* Defined in codegen_struct_closure.c. */
/* The generated-name prefix of a container-of-FUNCTION-VALUE dup helper:
 * `<pfx><m>` / `<pfx><m>___I___rec` for a List (CT_LIST_I64), a
 * str-keyed Dict (CT_DICT_SI) or an int-keyed Dict (CT_DICT_II) whose
 * element / value is a function value of signature <m>; NULL otherwise.
 * Emitted per registered signature in the forward block
 * (emit_fn_forward_typedefs), referenced by the struct-field copy, the
 * spawn-arg snapshot and the result fulfill. */
const char *container_fn_dup_pfx(cg_ctype_t ft);
/* The registered mangle of function type @p t (the tail of velo_cgfn_<m> /
 * velo_cgclosure_<m> / velo_cgclosure_copy_<m>), or "" after a cg_fail. */
const char *fn_mangle_of(cg_t *cg, const struct velo_lang_type *t);
/* Defined in codegen_struct.c. */
/** The None-receiver method-call latch (error code + the VM's wording with
 *  @p name baked in); see codegen_struct.c. */
cx_node_t *cx_method_on_none_latch(cg_t *cg, const char *name, size_t len);
/** The `if (self == NULL)` prologue of a struct method; NULL without `self`. */
cx_node_t *cx_method_none_guard(cg_t *cg, const velo_ast_node_t *task,
                                cx_node_t *bail);

/* Defined in codegen_struct.c. */
void emit_native_enum_def(cg_t *cg, uint16_t mod, const velo_ast_node_t *edecl);
void emit_extern_handle_pins(cg_t *cg);
void emit_size_pins(cg_t *cg);
uint32_t struct_requested_align(const velo_ast_node_t *sdecl);
cx_node_t *cx_struct_alloc(cg_t *cg, const velo_ast_node_t *sdecl,
                           const char *arena);
void emit_native_struct_def(cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *sdecl);
void emit_native_ctor(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl);
void emit_native_struct_copy_rec_proto(cg_t *cg, uint16_t mod,
                                       const velo_ast_node_t *sdecl,
                                       const struct velo_lang_type *inst);
/* Defined in codegen_struct_keyed.c. */
bool program_uses_struct_set_of(const cg_t *cg, const velo_ast_node_t *sdecl);
void emit_native_struct_keyed_ops(cg_t *cg, const velo_ast_node_t *sdecl);
void emit_native_struct_set_helpers(cg_t *cg, const velo_ast_node_t *sdecl);
bool program_uses_struct_dict_of(const cg_t *cg, const velo_ast_node_t *sdecl);
/* The unmemoized walks the two memoized answers above must equal. */
bool program_uses_struct_set_of_walk(const cg_t *cg,
                                     const velo_ast_node_t *sdecl);
bool program_uses_struct_dict_of_walk(const cg_t *cg,
                                      const velo_ast_node_t *sdecl);
void emit_native_struct_dict_helpers(cg_t *cg, const velo_ast_node_t *sdecl);
/* The keyed helpers' pool prefix (between arena and err) in three spellings:
 * decl-only types, named params, call args (codegen_struct_keyed.c). */
void pool_prefix_strings(const cg_t *cg, char *xtypes, size_t tcap,
                         char *xparams, size_t pcap, char *xargs, size_t acap);
/* Defined in codegen_composite_keyed.c: the Set / Dict helper families of
 * every COMPOSITE key the program keys by (docs/composite-keys-design.md),
 * named and shaped as the struct families are. */
void emit_native_composite_keyed_helpers(cg_t *cg);
/* Whether the program keys a Set or a Dict by a composite key: its helpers
 * take the error latch (program_keys_struct_by_value's twin). */
bool program_keys_composite(cg_t *cg);
/* The key lookup of a mapping pattern over native Dict @p subj (a C
 * expression) of ctype @p dct and key type @p kt: `velo_cgdict_find` /
 * `velo_cgdict_ii_find`, or a composite-keyed dict's `find` helper (a
 * `T | None` key's operand lowered to its record); the found index, -1 on a
 * miss (codegen_stmt_match.c; the sync and async dict arms). */
cx_node_t *lower_dict_match_find(cg_t *cg, uint16_t mod, cg_ctype_t dct,
                                 const struct velo_lang_type *kt,
                                 const velo_ast_node_t *key, const char *subj);

/* The @derive'd dunders as shells over velo/lang/cgstruct.h (*
 * codegen_struct_keyed.c): the per-struct layout table + trampolines, emitted
 * once per struct after its keyed helpers; the predicate the method emitter
 * asks (codegen_task.c emit_native_task_one) and the shell body it lowers
 * instead of the synthesized one; the derived method of a struct by name. */
void emit_native_struct_derived_ops(cg_t *cg, const velo_ast_node_t *sdecl);
/* Does @p sdecl have a @derive'd dunder lowered as a shared shell (that is,
 * a layout table emit_native_struct_derived_ops names in fixed buffers)? */
bool struct_has_shared_derived(const cg_t *cg, const velo_ast_node_t *sdecl);
bool task_is_shared_derived(const cg_t *cg, const velo_ast_node_t *task,
                            const velo_ast_node_t *owner);
cx_node_t *lower_shared_derived_body(cg_t *cg, uint16_t mod,
                                     const velo_ast_node_t *task,
                                     const velo_ast_node_t *owner);
/* A STRUCTURAL sum `==` (velo_ast_sum_eq_form): the per-sum helper
 * `velo_cgsumeq_<X>(<the method prefix>, a, b)` over its variants' `__eq__`
 * (emitted once per such sum, after the methods' prototypes), whether the
 * gate may admit one (sum_eq_lowers), and the helper's name for a call. */
void emit_native_sum_eq(cg_t *cg, const velo_ast_node_t *sum);
bool sum_eq_lowers(const cg_t *cg, const velo_ast_node_t *sum,
                   const velo_ast_node_t *site);
void sum_eq_cname(char *buf, size_t cap, cg_t *cg, const velo_ast_node_t *sum);
/* The method prefix a variant `__eq__` (and so the helper) takes, in
 * lower_native_signature's order (arena, the pools, err), as parameters
 * (@p params) or as the same-named arguments: the one chain the helper's
 * definition and every call of it spell. */
void sum_eq_prefix(cg_t *cg, cx_node_t *seq, bool params);
/* The pool parameters on, in that chain's order: each one's C type (ending
 * in its separating space) into @p ty and name into @p nm; their count. */
size_t cg_pool_prefix_rows(const cg_t *cg, const char *ty[3],
                           const char *nm[3]);
/* Defined in codegen_par.c: a parallel comprehension's chunk task
 * (typecheck_derive_par.c) and the `velo_par_` entry its par_fill call names
 * (velo/lang/par_fill.h). */
bool cg_task_is_par_chunk(const velo_ast_node_t *task);
void emit_par_wrapper(cg_t *cg, uint16_t mod, const velo_ast_node_t *task);
/* Does the program hold a chunk task (so the unit includes cgpar.h)? */
bool cg_program_has_par(const cg_t *cg);
/* Defined in codegen_struct.c. */
/* The move a struct_decl_moves_handles struct crosses a sync call by: one
 * velo_cguser_move_<S> per instantiation that moves
 * (struct_inst_moves_handles).
 */
void emit_native_struct_move_proto(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *sdecl);
void emit_native_struct_move(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *sdecl);
/* The name of @p sdecl's move under instantiation @p inst (NULL: a
 * non-generic), suffixed as emit_struct_cname is: the definition and every
 * call site spell it through this. */
cx_node_t *cx_struct_move_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                                const struct velo_lang_type *inst);
void emit_native_struct_copy(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *sdecl);
void emit_native_container_copy_proto(cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *es, cg_ctype_t ft);
void emit_native_container_copy_one(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *es, cg_ctype_t ft);
bool struct_needs_container_copy(const cg_t *cg, const velo_ast_node_t *es,
                                 cg_ctype_t ft);
void emit_native_dispatch_helpers(cg_t *cg);
/* Defined in codegen_struct_closure.c. */
void emit_fn_forward_typedefs(cg_t *cg);
void emit_fn_typedefs(cg_t *cg);
void emit_closure_helpers(cg_t *cg);
/* Defined in codegen_struct_proto.c. */
bool program_needs_proto_copy(const cg_t *cg);
void emit_native_sum_copy(cg_t *cg);
void emit_native_proto_shallow(cg_t *cg);
void emit_native_proto_list_dup(cg_t *cg);
/* Defined in codegen_struct.c. */
void emit_fault_site_table(cg_t *cg);

/* Defined in codegen_export.c. */
bool is_export_task(const velo_ast_node_t *d);
bool export_task_ok(cg_t *cg, const velo_ast_node_t *d);
void emit_export_surface(cg_t *cg);

/* Defined in codegen_module.c. The `--emit-module` gate: false (through
 * cg_fail) when the unit cannot be packaged as a module. */
bool module_entry_ok(cg_t *cg);
/* The module surface, emitted after the fault-site table: the factories, the
 * task table, the result reader and the manifest. */
void emit_module_surface(cg_t *cg);

/* Defined in codegen_stmt.c. */
const struct velo_lang_exit_plan *plan_holding(const cg_t *cg,
                                               const struct velo_lang_exit *x);

/* Defined in codegen_stmt_exit.c. */
const struct velo_lang_exit_plan *cg_plan_of(cg_t *cg,
                                             const velo_ast_node_t *decl);

/* Defined in codegen_stmt_fuse.c. */
cx_node_t *lower_fused_bind(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                            const char *name, uint32_t name_len);

#endif /* VELO_LANG_CODEGEN_STMT_INTERNAL_H */
