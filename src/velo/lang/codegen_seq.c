/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Evaluation-order sequencing for the C backend (the default
 * sequencer): C has no
 * fixed argument-evaluation order and no `,`-comma-sequenced side effects
 * across an arbitrary expression the way the VM's stack machine does, so an
 * operand with a side effect (a call, an index, an increment-by-any-other-
 * name) that appears more than once in a construct's lowering — or beside a
 * sibling operand whose own lowering could observe it — must be hoisted into
 * a fresh, C-sequenced temp BEFORE the construct reads any of them back. This
 * TU is that hoisting: reserve a temp (cg_arg_temp_new/_emit), decide which
 * operands of a node need one (cg_expr_operands, cg_binary_excludes_seq),
 * and drive the group through a single comma-sequenced pre-assignment
 * (cg_seq_group/_finish/_plain, cg_seq_default_group, cg_seq_call_default).
 * The lowering of what a construct DOES with its (possibly-hoisted) operands
 * stays in codegen.c; this file only decides ordering and produces the
 * pre-sequenced values. See codegen_expr_internal.h's `cg_seq_item_t` doc for
 * the one-item-per-position contract every entry point here shares. */

#include <limits.h> /* INT_MAX (cg_arg_temp_new's growth guard) */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf (cg_arg_temp_new's temp name) */
#include <stdlib.h> /* realloc, free (the arg-temp list) */

#include "velo/arena.h" /* velo_arena_alloc (cg_seq_call_default) */
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h" /* VELO_TENSOR_MAX_RANK (cg_expr_operands' cap) */
#include "velo/lang/token.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* Free the arg-temp list; called once at emit teardown. */
void
cg_arg_temps_fini(cg_t *cg)
{
    free(cg->arg_temps);
    cg->arg_temps = NULL;
    cg->arg_temps_cap = 0;
    cg->n_arg_temps = 0;
}

/* Reserve a fresh arg-sequencing temp of C type (@p ct, @p sdecl, @p ltype)
 * for the statement currently lowering, and return its interned, globally
 * unique C name. The DECLARATION is emitted later by lower_native_stmt (it
 * reads cg->arg_temps); here we only reserve the name and record the type.
 * The pending list has no fixed ceiling: a big @template or builder chain is
 * one statement with a temp per sequenced operand, and the emitted comma
 * chain is flat, so the cost is linear. Returns NULL only when growing the
 * list fails, after cg_fail; the caller just bails. */
const char *
cg_arg_temp_new(cg_t *cg, cg_ctype_t ct, const velo_ast_node_t *sdecl,
                const struct velo_lang_type *ltype)
{
    if (cg->n_arg_temps == cg->arg_temps_cap) {
        struct velo_cg_arg_temp *g = NULL;
        int nc = cg->arg_temps_cap == 0 ? 32 : 0;
        if (cg->arg_temps_cap > 0 && cg->arg_temps_cap <= INT_MAX / 2) {
            nc = cg->arg_temps_cap * 2;
        }
        if (nc > 0) {
            g = realloc(cg->arg_temps, (size_t)nc * sizeof *cg->arg_temps);
        }
        if (g == NULL) {
            cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return NULL;
        }
        cg->arg_temps = g;
        cg->arg_temps_cap = nc;
    }
    char nm[24];
    int nn = snprintf(nm, sizeof nm, "velo__aseq%u", cg->arg_temp_seq++);
    const char *name = cx_intern(cg, nm, (uint32_t)nn);
    struct velo_cg_arg_temp *t = &cg->arg_temps[cg->n_arg_temps++];
    t->name = name;
    t->sdecl = sdecl;
    t->ltype = ltype;
    t->ct = (int)ct;
    return name;
}

/* @ref cg_arg_temp_new. Emit `<name> = (<value>), ` into @p pre (the comma-
 * sequenced pre-assignment run assembled before the call) and push <name> into
 * @p call at the argument position. The comma operator gives the
 * pre-assignments their left-to-right order; @p call then reads the
 * already-evaluated temps, so the call's own (C-unspecified) argument order can
 * observe no side effect. */
void
cg_arg_temp_emit(cg_t *cg, cx_node_t *pre, cx_node_t *call, const char *name,
                 cx_node_t *value)
{
    cx_push(cg, pre, cx_text(cg, name));
    cx_push(cg, pre, cx_text(cg, " = ("));
    cx_push(cg, pre, value);
    cx_push(cg, pre, cx_text(cg, "), "));
    /* @p call is NULL from cg_seq_group's callers: they do
     * not build the surrounding construct incrementally the way a call's own
     * argument list does, so there is no "push the temp reference in right
     * here" site to push into — the caller reads the temp back out of its own
     * `cg_seq_item_t` array instead. */
    if (call != NULL) {
        cx_push(cg, call, cx_text(cg, name));
    }
}

/* THE FUNCTION-SCOPE SEQUENCING WINDOW. The ordinary
 * sequencer (cg_seq_group, the call/ctor argument arms) fires only while
 * cg->arg_seq_active, i.e. inside a window that will DECLARE the temps it
 * reserves. lower_native_stmt opens one per statement, but a state-machine
 * body's walker (the async run_fn's, the lazy generator step-fn's) lowers a
 * large set of expressions straight into the function body, outside every
 * statement window -- so those expressions must not lower UNSEQUENCED and
 * inherited C's unspecified operand order: `if h(1) <= (-1 | h(2)):` with a
 * `break` out of a `with Domain()` ran `h:2 h:1` natively, `h:1 h:2` on the
 * VM.
 *
 * The fix is one window for the whole walk, not one per site: cg_fn_seq_open
 * pushes a declaration SINK into @p fn (call it at function scope, BEFORE the
 * resume dispatch -- a temp is never live across a park, since every parking
 * operand is hoisted and awaited before its expression is evaluated -- the
 * gate DECLINES anything else (codegen_gate_domain.c's "await-in-expression:
 * not park-order-insensitive" decline; a widening there must revisit this) --
 * so a function-scope `= 0` re-declaration on each resume is exact) and turns
 * sequencing on; cg_fn_seq_drain moves the pending reservations into the
 * sink at a walker statement boundary (so each statement declares only its
 * own temps); cg_fn_seq_close drains the rest and restores
 * the enclosing state. Inner windows (lower_native_stmt, the spawn-argument
 * window) still declare their own temps in their own block -- they bump
 * cg->arg_seq_depth, and a drain only runs at the window's own depth.
 *
 * THE SITES (every expression lowered straight into a state-machine body or
 * an expression-bodied function, outside a lower_native_stmt window -- each
 * now sequences exactly as the same expression does in a sync statement;
 * the census that found them is the commit message's):
 *   codegen_async_branch.c -- emit_async_if's head (and each elif's, by its
 *     recursion); the Domain-body RETURN value and `x = ...!` edge in
 *     emit_async_branch; the async match's subject (emit_goto_match_subject)
 *     and arm guards / pattern keys (emit_async_list_arm_test,
 *     emit_async_eu_arm_test, emit_async_dict_arm_test,
 *     emit_goto_match_arm_test); emit_coop_cond and emit_async_loop's
 *     while head, range start/stop/step and iterable;
 *   codegen_async_domain.c -- emit_async_domain_block's deadline / return
 *     values;
 *   codegen_async_run.c, codegen_async_census.c -- the top-level walk's own
 * heads and values, and the channel operand of emit_chan_operand_fault_bail;
 *   codegen_async_park.c, _await.c, _net.c -- each parking statement's
 * non-parking operands (socket/channel/timeout arguments, the select-arm
 * heads), whose CROSS-operand order is already fixed by their
 * one-C-statement-each emission (the VM's own operand order, see each site);
 *   codegen_async_gen.c -- emit_gen_if's head, emit_gen_match's subject,
 *     emit_gen_branch's yield / return values and range bounds.
 * Opened by emit_native_async_run (codegen_async_run.c, before the
 * TERMINATING jump), emit_native_gen_machinery (codegen_async_gen.c, before
 * the step dispatch) and emit_closure_helpers (codegen_struct_closure.c, around
 * a lambda's `return <body>`). Drained at each walker statement boundary
 * (emit_native_async_run's top-level loop, emit_async_branch,
 * emit_gen_branch). Pinned by the native_eval_order_async_* /
 * _gen_step_head / _lambda_body codegen cases. */
void
cg_fn_seq_open(cg_t *cg, cx_node_t *fn, uint16_t mod, cg_fn_seq_saved_t *saved)
{
    saved->sink = cg->fn_seq_sink;
    saved->base = cg->fn_seq_base;
    saved->depth = cg->fn_seq_depth;
    saved->indent = cg->fn_seq_indent;
    saved->mod = cg->fn_seq_mod;
    saved->active = cg->arg_seq_active;
    cx_node_t *sink = cx_seq(cg);
    cx_push(cg, fn, sink);
    cg->fn_seq_sink = sink;
    cg->fn_seq_base = cg->n_arg_temps;
    cg->fn_seq_depth = cg->arg_seq_depth;
    cg->fn_seq_indent = cg->indent;
    cg->fn_seq_mod = mod;
    cg->arg_seq_active = 1;
}

/* @ref cg_fn_seq_open. A no-op outside a window or inside an inner one. */
void
cg_fn_seq_drain(cg_t *cg)
{
    if (cg->fn_seq_sink == NULL || cg->arg_seq_depth != cg->fn_seq_depth ||
        cg->n_arg_temps <= cg->fn_seq_base) {
        return;
    }
    int indent = cg->indent;
    cg->indent = cg->fn_seq_indent;
    cg_arg_temp_flush(cg, cg->fn_seq_mod, cg->fn_seq_sink, cg->fn_seq_base);
    cg->indent = indent;
}

/* @ref cg_fn_seq_open. */
void
cg_fn_seq_close(cg_t *cg, const cg_fn_seq_saved_t *saved)
{
    cg_fn_seq_drain(cg);
    cg->fn_seq_sink = saved->sink;
    cg->fn_seq_base = saved->base;
    cg->fn_seq_depth = saved->depth;
    cg->fn_seq_indent = saved->indent;
    cg->fn_seq_mod = saved->mod;
    cg->arg_seq_active = saved->active;
}

/* Guard a FALLIBLE CT_TUPLE container read (an out-of-range list/dict index,
 * or an empty-list pop) against the 0-slot hazard lower_slot_read_open's
 * plain CT_TUPLE arm cannot see: the underlying get() bounds/key-checks
 * before returning, latching *velo__err and returning 0 on failure — but a
 * plain open/close pair derefs that slot UNCONDITIONALLY as the tuple's
 * minted-pointer type, so a 0 slot is a NULL deref (the backlog bug: an
 * out-of-range `List[Tuple[…]]` index segfaults natively where the VM faults
 * cleanly). Unlike ct_is_cgproto's 0-slot (DEC-LG-7: a MEANINGFUL None
 * value), a tuple has no such reading of 0 to fall back on — the fix is to
 * check whether the read actually SUCCEEDED, not to reinterpret its failure
 * as a value.
 *
 * Emits `(*(<name> *)velo_cg_slot_guard(<get>, velo__err, &(<name>)
 * {<fault positions>}))` (emit_tuple_fault_init) — see cgobj.h's
 * velo_cg_slot_guard for why this needs no statement-scoped temp (an EARLIER
 * version here hoisted @p get into one via cg_arg_temp_new, but that temp's
 * DECLARATION is emitted only by lower_native_stmt, so a call from a
 * non-statement expression position — an async `while`/`if` condition, a
 * `match` scrutinee, a `spawn` argument, all of which lower OUTSIDE that window
 * — referenced an undeclared identifier: uncompilable C for a program that
 * lowered and ran fine before this fix. Caught by review, pinned by
 * native_tuple_list_oob_index_in_async_cond).
 * @p get is still evaluated exactly once, as velo_cg_slot_guard's own
 * first argument — C sequences every argument's evaluation before the
 * call, so *velo__err reflects THIS read by the time the function body
 * checks it, with no ordering dependency on the other (side-effect-free)
 * arguments. Called only where @p n's ctype is CT_TUPLE; @p n's OWN AST node
 * (not the read node's rtype at any other site) names the shape via
 * cx_emit_tup_cname, same as lower_slot_read_open's CT_TUPLE arm. */
static cx_node_t *
lower_tuple_slot_read_guarded(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                              cx_node_t *get)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "(*("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL, n->rtype,
                         CT_TUPLE, NULL));
    cx_push(cg, seq, cx_text(cg, " *)velo_cg_slot_guard("));
    cx_push(cg, seq, get);
    /* The fallback is the shape's FAULT record (emit_native_zero), not
     * `{0}`: a container / str position must hold its singleton, never
     * NULL, for the next helper of the statement. */
    cx_push(cg, seq, cx_text(cg, ", velo__err, &"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_zero, mod, NULL, NULL, n->rtype,
                         CT_TUPLE, NULL));
    cx_push(cg, seq, cx_text(cg, "))"));
    return seq;
}

/* The FAULT VALUE a faulted read of @p n's by-pointer type hands back in the
 * 0 slot's place, as a `void *` expression, or NULL for a type that has none
 * (a scalar, a float, a cell, a function, a file/socket/channel handle, and a
 * STRUCT: it stays a typed NULL, as emit_native_zero says -- every struct
 * consumer already NULL-guards (velo_cgnullchk, the `!= NULL ?` field read),
 * and an opaque @extern handle has no definition to build a literal of):
 * the container singletons cgobj.h/cgarray.h already use as the OOM values
 * (empty, never written -- see their roll-call). The value is
 * emit_native_zero's own (delegated, gated by ct_fault_value_nonzero), so a new
 * container ctype is one row there. ONE reader: lower_fallible_slot_read. */
static cx_node_t *
lower_fault_value_of(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t ct = ctype_of(n);
    if (ct == CT_TUPLE || !ct_fault_value_nonzero(ct)) {
        return NULL;
    }
    /* ONE copy of "the zero value of a native type": emit_native_zero. */
    return cx_delegate2(cg, cx_emit_native_zero, mod, NULL, NULL, n->rtype,
                        (int)ct, NULL);
}

/* The one dispatch point for a FALLIBLE container slot read (a list/dict
 * index, or list.pop()): @p get is the C expression that performs the
 * bounds-/key-checked get() itself (already latching *velo__err and
 * returning 0 on failure). Every ctype but CT_TUPLE tolerates that 0
 * unguarded — a float bit-reinterprets it as 0.0, a by-pointer scalar/struct
 * becomes a NULL nobody dereferences before the fault edge leaves — so only
 * CT_TUPLE (whose read is a DEREF, not a reinterpret) needs
 * lower_tuple_slot_read_guarded; everything else keeps the plain
 * lower_slot_read_open/_close pair. ONE copy of this branch for the three
 * call sites that can see a fault, per CLAUDE.md's shared-predicate rule —
 * three inline copies keyed on the same axis is the drift shape,
 * and the single copy is also where a FOURTH fallible get() (should one ever
 * be added) cannot forget the guard. */
cx_node_t *
lower_fallible_slot_read(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         cx_node_t *get)
{
    cg_ctype_t ct = ctype_of(n);
    if (ct == CT_TUPLE) {
        return lower_tuple_slot_read_guarded(cg, mod, n, get);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_node_t *fault = lower_fault_value_of(cg, mod, n);
    cx_push(cg, seq, lower_slot_read_open(cg, mod, n));
    if (fault != NULL) {
        /* THE ONE RULE (cgobj.h velo_cg_slot_guard): a FAULTED
         * read of a by-pointer container value yields that type's
         * FAULT value, never the NULL its 0 slot casts to -- so every
         * consumer in the same expression (len, `in`, an iteration entry, a
         * helper argument) sees an empty object, whatever
         * helper it is. */
        cx_push(cg, seq, cx_text(cg, "velo_cg_slot_guard("));
        cx_push(cg, seq, get);
        cx_push(cg, seq, cx_text(cg, ", velo__err, "));
        cx_push(cg, seq, fault);
        cx_push(cg, seq, cx_text(cg, ")"));
    } else {
        cx_push(cg, seq, get);
    }
    cx_push(cg, seq, lower_slot_read_close(cg, n));
    return seq;
}

/* An argument the sequencer never hoists: a compile-time constant literal has
 * no side effect and observes none, so its evaluation position relative to a
 * side-effecting sibling is immaterial. Leaving these inline keeps the emitted
 * C — and the diff against it — small. Everything else (an ident read, an
 * index, a call, arithmetic over them) is hoisted when the call sequences,
 * because a bare read after a mutating sibling would otherwise diverge. */
bool
cg_arg_is_const_literal(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
        return true;
    default:
        return false;
    }
}

/* Build a cg_seq_group item for an operand lowered PLAINLY — an ordinary
 * lower_native_expr, described by its own static type (ctype_of/expr_struct/
 * rtype) — the shape a binary operand, an INDEX base/subscript, a SLICE
 * bound, a tensor operand, or a str/struct literal element all share
 * verbatim. Not every position takes this: a list/set/dict SLOT element
 * (lower_slot_store, always CT_INT/NULL/NULL) or a per-field coerced value
 * (lower_native_expr_to at a struct ctor's own field ctype) still builds its
 * own item by hand. Folds the identical 5-field literal that recurs at
 * each plain call site. */
cg_seq_item_t
cg_seq_plain(cg_t *cg, uint16_t mod, const velo_ast_node_t *node)
{
    return (cg_seq_item_t){node, lower_native_expr(cg, mod, node),
                           ctype_of(node), expr_struct(node), node->rtype};
}

/* @ref cg_seq_key (codegen_expr_internal.h). */
cg_seq_item_t
cg_seq_key(cg_t *cg, uint16_t mod, const velo_ast_node_t *c,
           const velo_ast_node_t *key)
{
    const struct velo_lang_type *kt = keyed_opt_key_type(c);
    if (kt == NULL) {
        return cg_seq_plain(cg, mod, key);
    }
    return (cg_seq_item_t){
        key, lower_native_expr_to_t(cg, mod, key, CT_OPTIONAL, kt), CT_OPTIONAL,
        NULL, kt};
}

const char *
cg_chain_temp_of(const cg_t *cg, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return NULL;
    }
    if (n == cg->chain_subst_node) {
        return cg->chain_subst_name;
    }
    for (size_t k = 0; k < cg->n_chain_pre; k++) {
        if (cg->chain_pre_nodes[k] == n) {
            return cg->chain_pre_names[k];
        }
    }
    return NULL;
}

/* The one per-operand reading of the mutator guard: can evaluating @p n
 * latch a fault in this program? Read by cg_seq_group (which also skips a
 * flat chain's already-evaluated temp) and cg_seq_operands_may_fault. */
static bool
seq_node_may_fault(const cg_t *cg, const velo_ast_node_t *n)
{
    return cg->native_has_fallible && !cg_arg_is_const_literal(n) &&
           !velo_lang_fault_expr_cannot_fault(n, cg_fault_tclass);
}

/* THE ONE SHARED SEQUENCER past a single call's own fixed/vararg/kwargs
 * argument list (cg_arg_temp_new/emit above, which this reuses) — for any
 * OTHER native C construct built from two or more already-lowered sibling
 * sub-expressions whose relative evaluation order C leaves UNSPECIFIED: a
 * binary operator's two operands, an index's base + subscript(s), or a
 * compound-literal array/struct initializer's elements (C11 6.7.9p23 leaves
 * an initializer list's element order unspecified too, exactly like a
 * function call's argument list — the reasoning the vararg/kwargs extras
 * arm above already turns on).
 *
 * @p items must already be in the VM's own evaluation order (each call site's
 * own comment says what that is — usually left-to-right source order, but see
 * the `in` operator's reversed one). When @p n < 2, or none of the items'
 * ORIGINAL nodes contains a call (node_has_call — the same "any nested call
 * is an effect" approximation cg_arg_temp_new's other callers use), every
 * item is left exactly as given: no temp, no `pre`, zero cost on the common
 * (no-side-effect) path. Under a mutator guard (cg_seq_guard_begin) an operand
 * that may fault is hoisted too. Otherwise every item whose node is not a
 * compile- time constant literal (cg_arg_is_const_literal) is hoisted into a
 * fresh temp — declared type `items[i].ct` — assigned from its already-lowered
 * value, via the comma operator, IN THE ORDER GIVEN; `items[i].value` is then
 * overwritten with a reference to that temp, so the caller reads back exactly
 * the same array to build the final construct, whether or not hoisting
 * happened. Returns false (having already called cg_fail) only when growing
 * the temp list fails (out of memory). */
bool
cg_seq_group(cg_t *cg, const velo_ast_node_t *at, cg_seq_item_t *items,
             size_t n, cx_node_t **out_pre)
{
    *out_pre = NULL;
    if (!cg->arg_seq_active || n < 2) {
        return true;
    }
    /* A flat chain's temp (cg_chain_temp_of) is already evaluated and
     * nothing can write it, so when every temp precedes the one other
     * operand in this order, that operand has nothing to be ordered
     * against. */
    size_t others = 0;
    size_t other_at = 0;
    size_t temps = 0;
    size_t last_temp = 0;
    for (size_t i = 0; i < n; i++) {
        if (cg_chain_temp_of(cg, items[i].node) != NULL) {
            temps++;
            last_temp = i;
        } else if (!cg_arg_is_const_literal(items[i].node)) {
            others++;
            other_at = i;
        }
    }
    if (temps > 0 && (others == 0 || (others == 1 && last_temp < other_at))) {
        return true;
    }
    bool any_effect = false;
    for (size_t i = 0; !any_effect && i < n; i++) {
        any_effect = cg_chain_temp_of(cg, items[i].node) == NULL &&
                     node_has_call(items[i].node);
    }
    bool may_fault = false;
    for (size_t i = 0; cg->seq_guard && !may_fault && i < n; i++) {
        may_fault = cg_chain_temp_of(cg, items[i].node) == NULL &&
                    seq_node_may_fault(cg, items[i].node);
    }
    if (!any_effect && !may_fault) {
        return true;
    }
    cx_node_t *pre = cx_seq(cg);
    bool used = false;
    for (size_t i = 0; i < n; i++) {
        if (cg_arg_is_const_literal(items[i].node) ||
            cg_chain_temp_of(cg, items[i].node) != NULL) {
            continue;
        }
        const char *tn =
            cg_arg_temp_new(cg, items[i].ct, items[i].sdecl, items[i].ltype);
        if (tn == NULL) {
            return false;
        }
        cg_arg_temp_emit(cg, pre, NULL, tn, items[i].value);
        items[i].value = cx_text(cg, tn);
        used = true;
    }
    if (used) {
        *out_pre = pre;
        cg->seq_guard_hit = cg->seq_guard_hit || may_fault;
    }
    return true;
}

cg_seq_guard_saved_t
cg_seq_guard_begin(cg_t *cg)
{
    cg_seq_guard_saved_t saved = {cg->seq_guard, cg->seq_guard_hit};
    cg->seq_guard = true;
    cg->seq_guard_hit = false;
    return saved;
}

bool
cg_seq_guard_end(cg_t *cg, cg_seq_guard_saved_t saved)
{
    bool hit = cg->seq_guard_hit;
    cg->seq_guard = saved.active;
    cg->seq_guard_hit = saved.hit;
    return hit;
}

bool
cg_seq_operands_may_fault(const cg_t *cg, const velo_ast_node_t *const *nodes,
                          size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (seq_node_may_fault(cg, nodes[i])) {
            return true;
        }
    }
    return false;
}

cx_node_t *
cg_seq_finish_guarded(cg_t *cg, cx_node_t *pre, cx_node_t *seq, bool guarded)
{
    if (!guarded || pre == NULL) {
        return cg_seq_finish(cg, pre, seq);
    }
    cx_node_t *wrap = cx_seq(cg);
    cx_push(cg, wrap, cx_text(cg, "("));
    cx_push(cg, wrap, pre);
    cx_push(cg, wrap, cx_text(cg, "*velo__err == VELO_SUCCESS ? (void)("));
    // NOLINTNEXTLINE(readability-suspicious-call-argument)
    cx_push(cg, wrap, seq);
    cx_push(cg, wrap, cx_text(cg, ") : (void)0)"));
    return wrap;
}

/* @ref cg_seq_group. Wrap the finished construct @p seq in @p pre's comma-
 * sequenced pre-assignments when @p pre is non-NULL (cg_seq_group hoisted
 * something); otherwise return @p seq unchanged — a caller may pass a NULL
 * `pre` unconditionally (an excluded operator that never sequences, or a
 * group that turned out to need no hoisting) and this is a no-op. */
cx_node_t *
cg_seq_finish(cg_t *cg, cx_node_t *pre, cx_node_t *seq)
{
    if (pre == NULL) {
        return seq;
    }
    cx_node_t *wrap = cx_seq(cg);
    cx_push(cg, wrap, cx_text(cg, "("));
    cx_push(cg, wrap, pre);
    /* `seq` is the CHILD (the finished construct), pushed into `wrap` after
     * the pre-assignments; the arguments are not swapped. */
    // NOLINTNEXTLINE(readability-suspicious-call-argument)
    cx_push(cg, wrap, seq);
    cx_push(cg, wrap, cx_text(cg, ")"));
    return wrap;
}

/* Shared by lower_expr_binary's `excluded` and
 * cg_expr_operands' BINARY arm below -- ONE copy of which operators are
 * excluded from the default sequencer, so the two can never drift apart. A
 * drift here would silently un-guard exactly the ops found
 * unsafe to hoist (short-circuit `and`/`or`, and the checked int/float ops
 * whose only shared effect is an order-independent first-wins latch); see
 * lower_expr_binary's own comment for the full argument, including the `/`
 * tensor carve-out (velo_ast_tensor_binop maps `/ // % **` to an elementwise
 * op too, which is NOT excluded). */
bool
cg_binary_excludes_seq(const velo_ast_node_t *n)
{
    bool tensor_op = ctype_of(n->a) == CT_ARRAY || ctype_of(n->b) == CT_ARRAY;
    return n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR ||
           (!tensor_op &&
            (n->op == VELO_TOK_SLASH || n->op == VELO_TOK_SLASHSLASH ||
             n->op == VELO_TOK_PERCENT)) ||
           n->op == VELO_TOK_SHL || n->op == VELO_TOK_SHR ||
           (!tensor_op && n->op == VELO_TOK_STARSTAR &&
            ctype_of(n->a) != CT_FLOAT && ctype_of(n->b) != CT_FLOAT);
}

/* THE ORDER TABLE: for an expression AST kind lower_native_expr
 * dispatches on, this fills @p out (capacity @p cap) with @p n's own
 * SEQUENCEABLE OPERAND subtrees -- children whose relative evaluation order
 * the VM fixes (compiler.c's own compile order for the same kind/op) but
 * which C leaves unspecified as siblings of a call argument list or an
 * initializer list, and which lower_native_expr's own case for this kind
 * independently lowers with two or more separate lower_native_expr /
 * cg_seq_plain calls -- in that VM order, and returns the true count (which
 * may exceed @p cap; nothing beyond @p cap is written, matching the
 * snprintf convention every caller here already follows for a
 * statically-bounded kind).
 *
 * EXHAUSTIVE OVER velo_ast_kind_t, NO default (-Werror=switch is enabled
 * tree-wide, src/CMakeLists.txt): a new AST kind that reaches this switch
 * unclassified fails the BUILD rather than silently returning 0 -- which every
 * caller reads as "nothing to sequence", exactly the silent per-construct
 * divergence. A statement/declaration/type/pattern/meta kind
 * lower_native_expr's own switch never dispatches on can never actually reach
 * this function, and FSTRING is always desugared to STRING/BINARY concatenation
 * before either backend ever sees a tree (ast.h's own doc on VELO_AST_FSTRING)
 * -- but the switch stays total anyway, so a new EXPRESSION kind's operand
 * order is decided HERE, once, rather than left to whichever existing case body
 * a future author happens to copy from -- as a GENERATED row below for a kind
 * whose shape is NONE or ITEMS (add it to tools/tables/expr_operands.velo and
 * regenerate -- tools/check_table_gen_fresh.sh --fix), or a hand-written case
 * here for one whose result needs the live node, the way BINARY/INDEX/SLICE
 * do. */
static size_t
cg_expr_operands(const velo_ast_node_t *n, const velo_ast_node_t *out[],
                 size_t cap)
{
    switch (n->kind) {
        /* GENERATED: the NONE/ITEMS half of this switch --
         * every kind whose cg_expr_operands answer is pure per-kind data, not
         * per-node logic. Source: tools/tables/expr_operands.velo. Regenerate:
         * tools/check_table_gen_fresh.sh --fix <velo-binary>
         * tools/tables/manifest.txt. See docs/codegen-tables.md. */
#include "velo/lang/codegen_seq_operands.gen.inc"

    case VELO_AST_BINARY: {
        if (cg_binary_excludes_seq(n)) {
            return 0;
        }
        bool in_op = n->op == VELO_TOK_KW_IN;
        /* `in`'s ONE exception: the container (`n->b`) is
         * evaluated before the key (`n->a`), matching MATCH_HASKEY/OP_IN
         * wanting the key on top. */
        if (cap > 0) {
            out[0] = in_op ? n->b : n->a;
        }
        if (cap > 1) {
            out[1] = in_op ? n->a : n->b;
        }
        return 2;
    }
    case VELO_AST_INDEX: {
        if (ctype_of(n->a) == CT_TUPLE) {
            /* The constant-fold field-read shape: `n->b` is read at COMPILE
             * time (tuple_const_pos), never lowered -- one dynamic operand. */
            if (cap > 0) {
                out[0] = n->a;
            }
            return 1;
        }
        bool arr_multi = ctype_of(n->a) == CT_ARRAY;
        size_t nix = arr_multi ? 1 + n->items.count : 1;
        size_t nops = 1 + nix;
        if (cap > 0) {
            out[0] = n->a;
        }
        if (nix > 0 && cap > 1) {
            out[1] = n->b;
        }
        for (size_t i = 1; i < nix && 1 + i < cap; i++) {
            out[1 + i] = n->items.items[i - 1];
        }
        return nops;
    }
    case VELO_AST_SLICE: {
        if (velo_ast_tensor_slice_is_rows(n)) {
            /* `t[lo:hi]`: base, lo, hi -- no step, both bounds
             * mandatory. */
            const velo_ast_node_t *trop_nodes[3] = {n->a, n->b, n->c};
            for (size_t i = 0; i < 3 && i < cap; i++) {
                out[i] = trop_nodes[i];
            }
            return 3;
        }
        bool has_start = n->b != NULL;
        bool has_stop = n->c != NULL;
        bool has_step = n->items.count > 0;
        size_t nops =
            1 + (has_start ? 1 : 0) + (has_stop ? 1 : 0) + (has_step ? 1 : 0);
        size_t nsi = 0;
        if (nsi < cap) {
            out[nsi] = n->a;
        }
        nsi++;
        if (has_start) {
            if (nsi < cap) {
                out[nsi] = n->b;
            }
            nsi++;
        }
        if (has_stop) {
            if (nsi < cap) {
                out[nsi] = n->c;
            }
            nsi++;
        }
        if (has_step) {
            if (nsi < cap) {
                out[nsi] = n->items.items[0];
            }
            nsi++;
        }
        return nops;
    }
    }
    /* Unreachable: every velo_ast_kind_t value has a case above. Not a
     * `default:` -- see this function's own doc for why omitting one is the
     * point -- but a non-void function still needs an instruction after an
     * exhaustive switch for a compiler that cannot itself see that
     * -Werror=switch already proved every path above returns. */
    return 0;
}

/* THE DEFAULT SEQUENCER: lowers @p n's own
 * sequenceable operands PLAINLY (cg_seq_plain -- the shape every one of
 * BINARY/INDEX/SLICE's operands already share; none of the three ever needs
 * a slot-packed or per-position-coerced operand, unlike LIST/SET/DICT/a
 * struct ctor's fields, which is exactly why those keep their own
 * per-position loops rather than calling this), sequences them with
 * cg_seq_group exactly as every hand-written call site already did, and
 * hands back each (possibly hoisted) value in @p out_values, ready to read
 * in order. @p cap bounds @p out_values -- callers size it to their own
 * known maximum operand count for the kind/shape they are calling this from
 * (VELO_TENSOR_MAX_RANK + 2 for INDEX, 4 for a general SLICE / 3 for the
 * tensor-rows shape, 2 for BINARY). Returns
 * false (having already cg_fail'd) when @p n's true operand count exceeds
 * @p cap -- an internal-error guard, unreachable while every caller's cap
 * matches its own kind's known maximum -- or on the same "too many
 * sequenced temps" exhaustion cg_seq_group itself can hit. */
bool
cg_seq_default_group(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                     cx_node_t *out_values[], size_t cap, size_t *out_count,
                     cx_node_t **out_pre)
{
    const velo_ast_node_t *nodes[VELO_TENSOR_MAX_RANK + 2];
    size_t cnt = cg_expr_operands(
        n, nodes,
        cap < VELO_TENSOR_MAX_RANK + 2 ? cap : VELO_TENSOR_MAX_RANK + 2);
    *out_pre = NULL;
    if (cnt > cap) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: too many operands for the default sequencer");
        return false;
    }
    cg_seq_item_t items[VELO_TENSOR_MAX_RANK + 2];
    for (size_t i = 0; i < cnt; i++) {
        items[i] = cg_seq_plain(cg, mod, nodes[i]);
    }
    if (!cg_seq_group(cg, n, items, cnt, out_pre)) {
        return false;
    }
    for (size_t i = 0; i < cnt; i++) {
        out_values[i] = items[i].value;
    }
    *out_count = cnt;
    return true;
}

/* THE CALL OPERAND-GATHERING STEP -- a companion to
 * cg_seq_default_group above for CALL's own many builtin/method/dispatch
 * shapes, which cg_expr_operands' own CALL arm deliberately does not
 * descend into (see that arm's doc): CALL's operand set depends on WHICH
 * builtin/opcode/method shape is being lowered, not on n->kind alone (every
 * shape shares one AST kind), so there is no single per-kind switch to look
 * the operands up in the way BINARY/INDEX/SLICE do.
 *
 * Instead, each migrated arm below builds its own ORDERED node array --
 * the whole family shares ONE order: a rewritten
 * method call's receiver is read FIRST (the VM's compile_expr(recv) runs
 * before any item), then every remaining operand left-to-right in the VM's
 * own order (compiler.c's generic native dispatch loop, or a dedicated
 * opcode's own fixed compile_expr sequence) -- and hands that array to this
 * ONE function, which lowers every node PLAINLY (cg_seq_plain), sequences
 * the group (cg_seq_group) and reads the (possibly-hoisted) values back into
 * @p out_values -- the three steps every arm needs. @p out_values must have
 * room for @p cnt entries, same contract as
 * @p nodes; both may be a small on-stack array (every FIXED-shape arm below)
 * or an arena allocation sized to a runtime count (RANGE's up-to-3 args,
 * the str-builtin family's up-to-3, min/max's unbounded fold) -- this
 * function does not care which, it only walks @p cnt entries.
 *
 * An arm with one NON-plain operand (dict.get's default, lowered in SLOT
 * form; append's / chan send's value, same) still keeps its own
 * cg_seq_item_t array and calls cg_seq_group directly -- for the same
 * reason a list/tuple/set/dict LITERAL does (cg_expr_operands' own doc):
 * this function only knows how to lower an operand plainly. Its ORDER is
 * still the one this function encodes (receiver-or-none, then items
 * left-to-right); only the FORM of one operand diverges, never the order. */
bool
cg_seq_call_default(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    const velo_ast_node_t *const nodes[], size_t cnt,
                    cx_node_t *out_values[], cx_node_t **out_pre)
{
    cg_seq_item_t *items =
        velo_arena_alloc(&cg->cx_arena, (cnt > 0 ? cnt : 1) * sizeof *items);
    for (size_t i = 0; i < cnt; i++) {
        items[i] = cg_seq_plain(cg, mod, nodes[i]);
    }
    if (!cg_seq_group(cg, n, items, cnt, out_pre)) {
        return false;
    }
    for (size_t i = 0; i < cnt; i++) {
        out_values[i] = items[i].value;
    }
    return true;
}
