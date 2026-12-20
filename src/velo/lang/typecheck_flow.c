/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_flow.c
 * @brief Every edge operation over the checker's per-symbol flow facts
 *        (docs/checker-flow-design.md section 2).
 *
 * A path's state is the symbol table, one `sym_flow_t` per binding. The
 * operations here are the only places that move a fact along an edge:
 * snapshot/restore, the JOIN of two live paths (sym_merge), a defer body's
 * exit (flow_defer_exit), leaving a block (flow_leave_scope), a write to a
 * binding (flow_rebind), a loop's jump edges (flow_loop_*) and its
 * fixpoint (flow_loop_fixpoint), and a defer's exit
 * accumulator (flow_defer_arm / flow_exit / flow_defer_check).
 * Each one
 * EXPANDS TC_FLOW_FACTS (typecheck_flow.h): a fact's rule for an edge is
 * its row's column there, and the rule tokens are defined once below. A row
 * naming an unknown token does not compile.
 */

#include "velo/lang/typecheck_flow.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h" /* tc_check_cancel_moves */
#include "velo/lang/checkstats.h"  /* velo_checkstats_loop */
#include "velo/lang/exit_plan.h"   /* velo_lang_exit_plan_runs_code */
#include "velo/lang/fault_plan.h"  /* tc_check_cancel_moves' fault edge */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_frozen.h" /* tc_origin_owned */
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* ---- the rule tokens: compile-time properties --------------------------- */

/* Can a join rule ever move the current side's value? */
#define TC_FLOW_MOVES_either 1
#define TC_FLOW_MOVES_both 1
#define TC_FLOW_MOVES_fields 1
#define TC_FLOW_MOVES_ty 1
#define TC_FLOW_MOVES_moved 1
#define TC_FLOW_MOVES_conc 1
#define TC_FLOW_MOVES_frozen 1
#define TC_FLOW_MOVES_owned 0
#define TC_FLOW_MOVES_interior 1
#define TC_FLOW_MOVES_reach 1
#define TC_FLOW_MOVES_fn_src 1
#define TC_FLOW_MOVES_lent 1
#define TC_FLOW_MOVES_current 0
#define TC_FLOW_MOVES_with 0

/* Can the row ask a loop for a re-check at all? */
#define TC_FLOW_MAY_WEAKEN_yes 1
#define TC_FLOW_MAY_WEAKEN_handle 1
#define TC_FLOW_MAY_WEAKEN_no 0

/* A row that claims to weaken must have a join that can move; otherwise the
 * claim is dead and a re-check the table promises never happens. */
#define TC_FLOW_ASSERT_ROW(c_type, field, join, weakens, ...)                  \
    _Static_assert(TC_FLOW_MOVES_##join || !TC_FLOW_MAY_WEAKEN_##weakens,      \
                   "flow fact '" #field "' weakens but its join never moves");
TC_FLOW_FACTS(TC_FLOW_ASSERT_ROW)
#undef TC_FLOW_ASSERT_ROW

/* ---- snapshots ----------------------------------------------------------- */

void
sym_snap(tc_t *tc, sym_snap_t *snap)
{
    snap->nsyms = tc->nsyms;
    snap->syms = NULL;
    if (tc->nsyms > 0) {
        snap->syms = malloc((size_t)tc->nsyms * sizeof(*snap->syms));
        if (snap->syms == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            snap->nsyms = 0;
            return;
        }
        memcpy(snap->syms, tc->syms, (size_t)tc->nsyms * sizeof(*snap->syms));
    }
}

void
sym_restore(tc_t *tc, const sym_snap_t *snap)
{
    if (snap->nsyms > 0) {
        memcpy(tc->syms, snap->syms, (size_t)snap->nsyms * sizeof(*tc->syms));
    }
    tc->nsyms = snap->nsyms;
}

void
sym_snap_free(sym_snap_t *snap)
{
    free(snap->syms);
    snap->syms = NULL;
    snap->nsyms = 0;
}

/* ---- the join: column `join`, column `weakens` --------------------------- */

/* True when @p cur proves a refinement at some NESTED node (a container's
 * element or key, a tuple position, a function signature part) that @p o does
 * not prove at the same node. Both are already inst_type_same. The top node's
 * own refinement is the `ty` join's separate drop; this is the part under it.
 */
static bool
nested_refine_unproven(const type_t *cur, const type_t *o, bool top)
{
    if (cur == NULL || o == NULL) {
        return false;
    }
    if (!top && cur->refine != NULL && cur->refine != o->refine) {
        return true;
    }
    if (cur->kind == TY_FUNC) {
        if (cur->sig == NULL || o->sig == NULL) {
            return false;
        }
        for (int i = 0; i < cur->sig->nparams; i++) {
            if (nested_refine_unproven(&cur->sig->params[i], &o->sig->params[i],
                                       false)) {
                return true;
            }
        }
        return nested_refine_unproven(&cur->sig->ret, &o->sig->ret, false);
    }
    if (cur->kind == TY_TUPLE && cur->elems != NULL && o->elems != NULL) {
        for (uint32_t i = 0; i < cur->nelems; i++) {
            if (nested_refine_unproven(cur->elems[i], o->elems[i], false)) {
                return true;
            }
        }
    }
    return nested_refine_unproven(cur->elem, o->elem, false) ||
           nested_refine_unproven(cur->key, o->key, false);
}

/* do @p cur and @p o (already inst_type_same) differ in the
 * `mut` positions of a function type NESTED in them (an element, key,
 * tuple position, or a signature's parameter / result)? The top node is
 * flow_join_ty's own arm (it has a join); a nested position has none (an
 * element is invariant, like a nested refinement), so the name poisons. */
static bool
nested_mut_differs(const type_t *cur, const type_t *o, bool top)
{
    if (cur == NULL || o == NULL) {
        return false;
    }
    if (cur->kind == TY_FUNC) {
        if (cur->sig == NULL || o->sig == NULL) {
            return false;
        }
        if (!top && (cur->sig->mut_params != o->sig->mut_params ||
                     tc_fx_cmp(cur->sig) != tc_fx_cmp(o->sig))) {
            return true;
        }
        for (int i = 0; i < cur->sig->nparams && i < o->sig->nparams; i++) {
            if (nested_mut_differs(&cur->sig->params[i], &o->sig->params[i],
                                   false)) {
                return true;
            }
        }
        return nested_mut_differs(&cur->sig->ret, &o->sig->ret, false);
    }
    if (cur->kind == TY_TUPLE && cur->elems != NULL && o->elems != NULL) {
        for (uint32_t i = 0; i < cur->nelems && i < o->nelems; i++) {
            if (nested_mut_differs(cur->elems[i], o->elems[i], false)) {
                return true;
            }
        }
    }
    return nested_mut_differs(cur->elem, o->elem, false) ||
           nested_mut_differs(cur->key, o->key, false);
}

/* `either`: OR, true is the bottom. True when the current side went down. */
static bool
flow_join_either(bool *cur, bool o)
{
    if (o && !*cur) {
        *cur = true;
        return true;
    }
    return false;
}

/* `both`: AND, false is the bottom. */
static bool
flow_join_both(bool *cur, bool o)
{
    if (*cur && !o) {
        *cur = false;
        return true;
    }
    return false;
}

/* `fields`: bitwise AND, 0 is the bottom. */
static bool
flow_join_fields(uint64_t *cur, uint64_t o)
{
    uint64_t met = *cur & o;
    if (met != *cur) {
        *cur = met;
        return true;
    }
    return false;
}

/* `ty`: the type with its refinements, ONE combined join. Runs after the
 * `poisoned` row (it poisons, and its nested half reads the poison).
 * - Two paths that leave the name at DIFFERENT types poison it. The
 *   comparator is the monomorphization identity (inst_type_same): the
 *   shared type_same is deliberately argument-blind for structs, under
 *   which a Box[int]/Box[str] divergence would slip through and crash
 *   exactly like a scalar one.
 * - A REFINEMENT is not part of inst_type_same's identity (it compares the
 *   erased base), so two paths that disagree only on it are not poisoned
 *   above, and the entry's refined type would win over a back edge or a
 *   sibling arm that rebound the name to a plain base value (`want(p: Pos)`
 * then received -5). The merged name holds only what BOTH paths prove, which is
 * the BASE: drop the refinement (nominal refinements have no join; Pos and Neg
 * meet at int), exactly the verdict a straight-line rebind to an unrefined
 * value gets.
 * - A refinement INSIDE the structure: a List[Pos] entry and a
 *   back edge that rebound it to a List[int] agree on inst_type_same, but
 *   the element is not proven Pos. Unlike the top node, a nested
 *   difference has NO sound join in either direction (an element/value/key
 *   position is invariant: the name may alias the refined object, and a
 *   mutation through the plainer view breaks it; a signature parameter is
 *   contravariant), so the name is POISONED, conservatively also for the
 *   shapes that would have a join (a tuple (Pos, int) vs (int, Pos)).
 * - A function type's `mut` positions NESTED in the type (*
 * nested_mut_differs): poisoned the same way, so `fs = [grow]` met with `fs =
 * [show]` is refused in either arm order. */
static bool
flow_join_ty(sym_flow_t *cur, const sym_flow_t *o)
{
    bool weakened = false;
    if (!cur->poisoned && !inst_type_same(&cur->ty, &o->ty)) {
        cur->poisoned = true;
        weakened = true;
    }
    /* a function value's `mut` positions are not part of the
     * monomorphization identity (one ABI, one clone name). A name that holds
     * a mutating function on one path takes the side whose `mut` positions
     * CONTAIN the other's (a read-only function fits a `(mut T)` slot, so
     * the merged name is checked as the mutating one); two paths whose
     * positions neither contains have no single type a call can be checked
     * against, so the name is poisoned. The EFFECT SET joins the same way,
     * as one pair with the `mut` positions: the side whose positions AND
     * effects contain the other's stands for both. */
    if (!cur->poisoned && cur->ty.kind == TY_FUNC && o->ty.kind == TY_FUNC &&
        cur->ty.sig != NULL && o->ty.sig != NULL &&
        (cur->ty.sig->mut_params != o->ty.sig->mut_params ||
         tc_fx_cmp(cur->ty.sig) != tc_fx_cmp(o->ty.sig))) {
        uint32_t cm = cur->ty.sig->mut_params;
        uint32_t om = o->ty.sig->mut_params;
        uint32_t ce = tc_fx_cmp(cur->ty.sig);
        uint32_t oe = tc_fx_cmp(o->ty.sig);
        if ((cm & om) == cm && (ce & oe) == ce) {
            cur->ty.sig = o->ty.sig; /* o's positions contain cur's */
            weakened = true;
        } else if ((cm & om) != om || (ce & oe) != oe) {
            cur->poisoned = true;
            weakened = true;
        } /* else cur's positions already contain o's: cur stands */
    }
    if (cur->ty.refine != o->ty.refine && cur->ty.refine != NULL) {
        cur->ty.refine = NULL;
        weakened = true;
    }
    /* A future contained on one path only is not contained after the join. */
    if (cur->ty.kind == TY_FUTURE && o->ty.kind == TY_FUTURE &&
        cur->ty.contained && !o->ty.contained) {
        cur->ty.contained = false;
        weakened = true;
    }
    if (!cur->poisoned && nested_mut_differs(&cur->ty, &o->ty, true)) {
        cur->poisoned = true;
        weakened = true;
    }
    if (!cur->poisoned && (nested_refine_unproven(&cur->ty, &o->ty, true) ||
                           nested_refine_unproven(&o->ty, &cur->ty, true))) {
        cur->poisoned = true;
        weakened = true;
    }
    return weakened;
}

/* `moved`: OR, the way `poisoned` merges and for the same reason:
 * a Socket/File revived (rebound) on only ONE of two
 * mutually-exclusive paths must NOT read as revived after the join. That is
 * what makes a rebind's revival BLOCK-LOCAL: `c = accept(s)` inside one arm
 * (or a loop body, merged against its own zero-iterations entry) revives `c`
 * inside that block, but the join marks it moved again after the block
 * unless EVERY arm rebound it. The line the error names is the current
 * side's when it already moved, else the other's. */
static bool
flow_join_moved(sym_flow_t *cur, const sym_flow_t *o)
{
    if (o->moved && !cur->moved) {
        cur->moved = true;
        cur->moved_line = o->moved_line;
        return true;
    }
    return false;
}

/* `conc`: a concrete holding survives a join only if BOTH paths agree on it. */
static bool
flow_join_conc(sym_flow_t *cur, const sym_flow_t *o)
{
    if (cur->has_conc &&
        (!o->has_conc || !inst_type_same(&cur->conc, &o->conc))) {
        cur->has_conc = false;
        return true;
    }
    return false;
}

/* `frozen`: OR, the way `moved` merges -- a name frozen on
 * ANY live path is frozen past the join (an immutability fact joins toward
 * the more restricted side, order-independently), and the origin the
 * diagnostic names comes with it: the current side's when it was already
 * frozen, else the other's; a higher-ranked origin wins (tc_origin_rank). */
static bool
flow_join_frozen(sym_flow_t *cur, const sym_flow_t *o)
{
    if (o->frozen && (!cur->frozen ||
                      tc_origin_better(cur->frozen_origin, o->frozen_origin))) {
        cur->frozen = true;
        cur->frozen_origin = o->frozen_origin;
        return true;
    }
    return false;
}

/* `interior` (docs/mutability-design.md 1.7): OR with the origin, the
 * `frozen` join's twin for a value whose MEMBERS are frozen. */
static bool
flow_join_interior(sym_flow_t *cur, const sym_flow_t *o)
{
    if (o->interior_frozen &&
        (!cur->interior_frozen ||
         tc_origin_better(cur->interior_origin, o->interior_origin))) {
        cur->interior_frozen = true;
        cur->interior_origin = o->interior_origin;
        return true;
    }
    return false;
}

/* `reach` (docs/mutability-design.md DEC-802-4 (b)): bitwise OR, a root
 * reached on any live path is reached past the join. */
static bool
flow_join_reach(tc_reach_t *cur, const tc_reach_t *o)
{
    tc_reach_t j = {.own_exact = cur->own_exact | o->own_exact,
                    .own_deep = cur->own_deep | o->own_deep,
                    .below_exact = cur->below_exact | o->below_exact,
                    .below_deep = cur->below_deep | o->below_deep};
    bool moved = memcmp(&j, cur, sizeof j) != 0;
    *cur = j;
    return moved;
}

/* `owned_below`: an owned origin on either path survives the join. */
static bool
flow_join_owned(const velo_ast_node_t **cur, const velo_ast_node_t *o)
{
    if (*cur == NULL && o != NULL) {
        *cur = o;
        return true;
    }
    return false;
}

/* `fn_src`: the callable a function value is known to be, kept only when
 * both paths agree (NULL, unknown, is the bottom). */
static bool
flow_join_fn_src(const velo_ast_node_t **cur, const velo_ast_node_t *o)
{
    if (*cur != o && *cur != NULL) {
        *cur = NULL;
        return true;
    }
    return false;
}

/* `lent`: bitwise OR, with the depth and line of whichever side lent first
 * (every live lend of one name belongs to one open Domain body: a second
 * Domain's lend of it is refused, mark_moved_spawn_args). */
static bool
flow_join_lent(sym_flow_t *cur, const sym_flow_t *o)
{
    if ((o->lent & ~cur->lent) == 0) {
        return false;
    }
    if (cur->lent == 0) {
        cur->lent_depth = o->lent_depth;
        cur->lent_line = o->lent_line;
    }
    cur->lent |= o->lent;
    return true;
}

/* `current` and `with`: the join leaves the current side's value (`with`:
 * the row it follows joined it). */
static bool
flow_join_keep(void)
{
    return false;
}

#define TC_FLOW_JOIN_either(c, o, f) flow_join_either(&(c)->f, (o)->f)
#define TC_FLOW_JOIN_both(c, o, f) flow_join_both(&(c)->f, (o)->f)
#define TC_FLOW_JOIN_fields(c, o, f) flow_join_fields(&(c)->f, (o)->f)
#define TC_FLOW_JOIN_ty(c, o, f) flow_join_ty(c, o)
#define TC_FLOW_JOIN_moved(c, o, f) flow_join_moved(c, o)
#define TC_FLOW_JOIN_conc(c, o, f) flow_join_conc(c, o)
#define TC_FLOW_JOIN_frozen(c, o, f) flow_join_frozen(c, o)
#define TC_FLOW_JOIN_owned(c, o, f) flow_join_owned(&(c)->f, (o)->f)
#define TC_FLOW_JOIN_interior(c, o, f) flow_join_interior(c, o)
#define TC_FLOW_JOIN_reach(c, o, f) flow_join_reach(&(c)->f, &(o)->f)
#define TC_FLOW_JOIN_fn_src(c, o, f) flow_join_fn_src(&(c)->f, (o)->f)
#define TC_FLOW_JOIN_lent(c, o, f) flow_join_lent(c, o)
#define TC_FLOW_JOIN_current(c, o, f) flow_join_keep()
#define TC_FLOW_JOIN_with(c, o, f) flow_join_keep()

/* The `weakens` column: does a drop of this row ask a loop for a re-check?
 * Read on the JOINED record. `handle`: only a Socket/File name's ownership
 * is a fact a re-check can act on (every parameter owns its value, and an
 * ordinary one re-assigned in a loop must not force one). */
static bool
flow_weakens_yes(const sym_flow_t *f)
{
    (void)f;
    return true;
}

static bool
flow_weakens_no(const sym_flow_t *f)
{
    (void)f;
    return false;
}

static bool
flow_weakens_handle(const sym_flow_t *f)
{
    return f->ty.kind == TY_SOCKET || f->ty.kind == TY_FILE;
}

/* Join @p o (another live path's record for the same name) into @p cur, row
 * by row in table order. True when a row whose `weakens` holds went down. */
static bool
flow_join(sym_flow_t *cur, const sym_flow_t *o)
{
    bool weakened = false;
#define TC_FLOW_JOIN_ROW(c_type, field, join, weakens, ...)                    \
    if (TC_FLOW_JOIN_##join(cur, o, field) && flow_weakens_##weakens(cur)) {   \
        weakened = true;                                                       \
    }
    TC_FLOW_FACTS(TC_FLOW_JOIN_ROW)
#undef TC_FLOW_JOIN_ROW
    return weakened;
}

/* ---- a name only one path bound: column `one_sided` ---------------------- */

#define TC_FLOW_HERE_keep(c, f) (void)0
#define TC_FLOW_HERE_define(c, f) (void)0
#define TC_FLOW_HERE_unassigned(c, f) ((c)->f = true)

/* Bound on the current (live) path only: the other path's live exit never
 * assigns it. */
static void
flow_one_sided_here(sym_flow_t *cur)
{
#define TC_FLOW_HERE_ROW(c_type, field, join, weakens, one_sided, ...)         \
    TC_FLOW_HERE_##one_sided(cur, field);
    TC_FLOW_FACTS(TC_FLOW_HERE_ROW)
#undef TC_FLOW_HERE_ROW
}

#define TC_FLOW_CARRY_keep(d, o, f) ((d)->f = (o)->f)
#define TC_FLOW_CARRY_define(d, o, f) (void)0
#define TC_FLOW_CARRY_unassigned(d, o, f) ((d)->f = true)

/* Bound on the OTHER path only and just re-defined here by sym_define (which
 * gave @p dst a fresh binding's record at @p o's type): carry the rest. */
static void
flow_one_sided_carry(sym_flow_t *dst, const sym_flow_t *o)
{
#define TC_FLOW_CARRY_ROW(c_type, field, join, weakens, one_sided, ...)        \
    TC_FLOW_CARRY_##one_sided(dst, o, field);
    TC_FLOW_FACTS(TC_FLOW_CARRY_ROW)
#undef TC_FLOW_CARRY_ROW
}

/* Merge the CURRENT table (one path's exit) against @p other (another
 * mutually-exclusive path's exit). @p entry_count is the table size at the
 * branch point: entries below it are index-aligned by construction; entries
 * at or above it (added inside an arm) are matched BY NAME. Each matched
 * name's record is joined row by row (flow_join).
 *
 * A name found on only ONE side is the `one_sided` column. For
 * `maybe_unassigned` (DEFINITE ASSIGNMENT) that is the hole it
 * closes: the VM's locals are zero-init and the C backend emits an
 * uninitialized local, so a fall-through read of a name only one path bound
 * would type-check clean and then read garbage (a VM SIGSEGV in the
 * reported repro). This merge always assumes BOTH `cur` and @p other are
 * LIVE, reachable exits: the caller's job (the IF/MATCH/SELECT arms of
 * check_stmt, and stmt_diverts) is never to call it for a path that DIVERTS
 * (return/fail/break/continue) before the join, restoring the other (live)
 * side's snapshot outright instead (a break/continue's state is folded into
 * its target loop's edge accumulators, which IS a live join: tc_loop_edges_t).
 *
 * The OTHER path's arm-added bindings the current path lacks are carried:
 * flat scope hoists a name function-wide (zero-init on the untaken path), so
 * it survives regardless of WHICH arm bound it -- without this a then-only
 * binding would vanish while an else-only one persisted (asymmetric).
 *
 * Returns true when merging in @p other WEAKENED a fact of the current table
 * (a row whose `weakens` holds went down), which the loop fixpoint reads as
 * "the back edge diverged: re-check the body under the merged state"
 * (flow_loop_fixpoint). */
bool
sym_merge(tc_t *tc, const sym_snap_t *other, int entry_count)
{
    bool weakened = false;
    /* An EMPTY @p other snapshot (sym_snap never allocates for nsyms == 0)
     * is NOT a no-op: every name in `cur` is then bound on the
     * live `cur` path only, so it must still fall into the loop below and
     * take its `one_sided` rule. Do NOT special-case it away; every `o`
     * lookup below simply misses.
     *
     * Every loop below over `other->nsyms` is additionally guarded on
     * `other->syms != NULL`, redundant with `nsyms == 0` whenever `syms`
     * is NULL (sym_snap's own invariant) but not visible to clang-tidy's
     * analyzer across the two functions. */
    for (int i = 0; i < tc->nsyms; i++) {
        sym_t *cur = &tc->syms[i];
        const sym_t *o = NULL;
        if (i < entry_count && i < other->nsyms && other->syms != NULL) {
            o = &other->syms[i];
        } else {
            for (int j = entry_count; other->syms != NULL && j < other->nsyms;
                 j++) {
                if (other->syms[j].len == cur->len &&
                    memcmp(other->syms[j].name, cur->name, cur->len) == 0) {
                    o = &other->syms[j];
                    break;
                }
            }
        }
        if (o == NULL) {
            flow_one_sided_here(&cur->flow);
            continue;
        }
        if (flow_join(&cur->flow, &o->flow)) {
            weakened = true;
        }
    }
    int had = tc->nsyms;
    assert(entry_count >= 0); /* the caller passes a saved nsyms — teaches
                                 the analyzer the index cannot precede the
                                 array (a re-analysis flagged the path) */
    for (int j = entry_count; other->syms != NULL && j < other->nsyms; j++) {
        const sym_t *o = &other->syms[j];
        bool found = false;
        for (int i = entry_count; i < had && !found; i++) {
            found = tc->syms[i].len == o->len &&
                    memcmp(tc->syms[i].name, o->name, o->len) == 0;
        }
        if (!found) {
            sym_define(tc, o->name, o->len, o->flow.ty, o->flow.annotated,
                       o->flow.mutable);
            if (tc->nsyms > 0) {
                flow_one_sided_carry(&tc->syms[tc->nsyms - 1].flow, &o->flow);
            }
        }
    }
    return weakened;
}

/* ---- a defer body's exit: column `defer_exit` ---------------------------- */

#define TC_FLOW_DEFER_keep(p, e, f) (void)0
#define TC_FLOW_DEFER_with(p, e, f) (void)0
#define TC_FLOW_DEFER_restore(p, e, f) ((p)->f = (e)->f)
#define TC_FLOW_DEFER_both(p, e, f) ((p)->f = (e)->f && (p)->f)
#define TC_FLOW_DEFER_fields(p, e, f) ((p)->f = (e)->f & (p)->f)
#define TC_FLOW_DEFER_sticky(p, e, f) flow_defer_sticky_moved(p, e)
#define TC_FLOW_DEFER_either(p, e, f) ((p)->f = (e)->f || (p)->f)
#define TC_FLOW_DEFER_frozen(p, e, f) (void)flow_join_frozen(p, e)
#define TC_FLOW_DEFER_owned(p, e, f) (void)flow_join_owned(&(p)->f, (e)->f)
#define TC_FLOW_DEFER_interior(p, e, f) (void)flow_join_interior(p, e)
#define TC_FLOW_DEFER_reach(p, e, f) (void)flow_join_reach(&(p)->f, &(e)->f)
#define TC_FLOW_DEFER_fn_src(p, e, f) (void)flow_join_fn_src(&(p)->f, (e)->f)
#define TC_FLOW_DEFER_lent(p, e, f) (void)flow_join_lent(p, e)

/* `sticky`: moved if either side moved, the entry's line first. */
static void
flow_defer_sticky_moved(sym_flow_t *post, const sym_flow_t *entry)
{
    if (entry->moved) {
        post->moved = true;
        post->moved_line = entry->moved_line;
    }
}

/* The body runs at scope exit, after the code that follows it in its block,
 * but BEFORE the code after the enclosing block, which sees its effects too.
 * So an assignment in it must not make a declared-but-unassigned outer name
 * definitely assigned for the code that follows (`restore`), a
 * rebinding of a moved handle in it must not revive the name there, and a
 * body aliasing a handle away clears its ownership for good (`sticky`,
 * `both`), and a body rebinding a frozen name to a fresh value must not
 * unfreeze the code that runs before it (`frozen`, `either`). */
void
flow_defer_exit(sym_flow_t *post, const sym_flow_t *entry)
{
#define TC_FLOW_DEFER_ROW(c_type, field, join, weakens, one_sided, rebind,     \
                          defer_exit, ...)                                     \
    TC_FLOW_DEFER_##defer_exit(post, entry, field);
    TC_FLOW_FACTS(TC_FLOW_DEFER_ROW)
#undef TC_FLOW_DEFER_ROW
}

/* ---- leaving a block: column `scope_exit` -------------------------------- */

#define TC_FLOW_SCOPE_keep(s, d, f) (void)0
#define TC_FLOW_SCOPE_with(s, d, f) (void)0
#define TC_FLOW_SCOPE_lent(s, d, f)                                            \
    do {                                                                       \
        if ((s)->lent != 0 && (s)->lent_depth >= (d)) {                        \
            (s)->lent = 0;                                                     \
        }                                                                      \
    } while (0)
#define TC_FLOW_SCOPE_pin(s, d, f)                                             \
    do {                                                                       \
        if ((s)->defer_line != 0 && (s)->defer_depth >= (d)) {                 \
            (s)->defer_line = 0;                                               \
        }                                                                      \
    } while (0)

/* A `defer` pin lives until the block it was declared in ends:
 * the defer has run by then (on the fall-through edge, or on a jump that
 * leaves the block), so the names it read may be retyped again. */
void
flow_leave_scope(tc_t *tc, int depth)
{
    for (int i = 0; i < tc->nsyms; i++) {
        sym_flow_t *s = &tc->syms[i].flow;
#define TC_FLOW_SCOPE_ROW(c_type, field, join, weakens, one_sided, rebind,     \
                          defer_exit, scope_exit)                              \
    TC_FLOW_SCOPE_##scope_exit(s, depth, field);
        TC_FLOW_FACTS(TC_FLOW_SCOPE_ROW)
#undef TC_FLOW_SCOPE_ROW
    }
}

/* ---- a write to a binding: column `rebind` ------------------------------- */

#define TC_FLOW_REBIND_keep(f, r, x) (void)0
#define TC_FLOW_REBIND_clear(f, r, x)                                          \
    do {                                                                       \
        if ((r)->how != TC_REBIND_WRITE) {                                     \
            (f)->x = false;                                                    \
        }                                                                      \
    } while (0)
#define TC_FLOW_REBIND_wipe(f, r, x) ((f)->x = false)
#define TC_FLOW_REBIND_define_clears(f, r, x)                                  \
    do {                                                                       \
        if ((r)->how == TC_REBIND_DEFINE || (r)->how == TC_REBIND_INFERRED) {  \
            (f)->x = false;                                                    \
        }                                                                      \
    } while (0)
#define TC_FLOW_REBIND_define_sets(f, r, x)                                    \
    do {                                                                       \
        if ((r)->how == TC_REBIND_DEFINE) {                                    \
            (f)->x = (r)->annotated;                                           \
        }                                                                      \
    } while (0)
#define TC_FLOW_REBIND_retype(f, r, x)                                         \
    do {                                                                       \
        if ((r)->how == TC_REBIND_DEFINE || (r)->how == TC_REBIND_INFERRED) {  \
            (f)->x = (r)->ty;                                                  \
        }                                                                      \
    } while (0)
#define TC_FLOW_REBIND_site(f, r, x)                                           \
    do {                                                                       \
        if ((r)->how != TC_REBIND_WRITE) {                                     \
            (f)->x = (r)->x;                                                   \
        }                                                                      \
    } while (0)
#define TC_FLOW_REBIND_owns(f, r, x)                                           \
    do {                                                                       \
        if ((r)->how == TC_REBIND_DEFINE) {                                    \
            (f)->x = false;                                                    \
        } else if ((r)->how != TC_REBIND_WRITE) {                              \
            (f)->x = (r)->owns;                                                \
        }                                                                      \
    } while (0)

/* The ONE place a write resets facts. A fresh binding revives a moved name
 * and is definitely assigned on this path; only a fresh
 * UNANNOTATED binding un-poisons -- a `let` (DEFINE) or a plain rebind of an
 * inferred local (INFERRED, it re-infers one fresh type from the
 * new value, exactly like a let). An assignment to a FIXED type does not
 * (it validates the new value against the type ONE
 * poisoned path left, which is no fact about what a reader may assume);
 * ownership is re-proved by the site; any write forgets a held concrete
 * type; frozen-ness and borrowed-ness are the site's answer for the
 * new value. Mutability is set once, at birth. */
void
flow_rebind(sym_flow_t *f, const tc_rebind_t *r)
{
#define TC_FLOW_REBIND_ROW(c_type, field, join, weakens, one_sided, rebind,    \
                           ...)                                                \
    TC_FLOW_REBIND_##rebind(f, r, field);
    TC_FLOW_FACTS(TC_FLOW_REBIND_ROW)
#undef TC_FLOW_REBIND_ROW
}

/* ---- an edge ACCUMULATOR: the join of every state an edge kind leaves
 *      with (the loop's jumps, a defer's exits) -------------------------- */

/* Fold @p here (the CURRENT table) into the accumulator @p acc, which holds a
 * state only when @p *have: the ordinary join of two live paths
 * (sym_merge), aligned on the first @p entry_nsyms entries. When
 * @p leave_depth >= 0 the folded state also leaves every block at that depth
 * or deeper (flow_leave_scope). The table is @p here again on return. */
static void
flow_acc_fold(tc_t *tc, sym_snap_t *acc, bool *have, int entry_nsyms,
              const sym_snap_t *here, int leave_depth)
{
    if (*have) {
        sym_restore(tc, acc);
        sym_merge(tc, here, entry_nsyms);
        sym_snap_free(acc);
    }
    if (leave_depth >= 0) {
        flow_leave_scope(tc, leave_depth);
    }
    sym_snap(tc, acc);
    *have = !tc->failed;
    sym_restore(tc, here);
}

/* ---- a loop's jump edges (tc_loop_edges_t) ------------------- */

void
flow_loop_edge_record(tc_t *tc, tc_loop_edges_t *e, bool is_break)
{
    if (tc->failed) {
        return;
    }
    sym_snap_t here;
    sym_snap(tc, &here);
    /* The jump leaves every block inside the body, running their defers:
     * their scopes are over on this edge (check_block leaves them on the
     * fall-through edge). */
    flow_acc_fold(tc, is_break ? &e->brk : &e->cont,
                  is_break ? &e->have_brk : &e->have_cont, e->entry_nsyms,
                  &here, e->outer_depth + 1);
    sym_snap_free(&here);
}

/* ---- a defer's exit accumulator (tc_defer_acc_t) ---- */

void
flow_defer_arm(tc_t *tc, const velo_ast_node_t *defer)
{
    tc_defer_scope_t *ds = tc->defer_scope;
    if (ds == NULL || tc->failed || tc->quiet) {
        return; /* the quiet pre-pass runs no defer re-check */
    }
    if (ds->n == ds->cap) {
        int cap = ds->cap > 0 ? ds->cap * 2 : 4;
        tc_defer_acc_t *grown = realloc(ds->accs, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, defer, "out of memory");
            return;
        }
        ds->accs = grown;
        ds->cap = cap;
    }
    ds->accs[ds->n++] = (tc_defer_acc_t){
        .defer = defer, .arm_loops = tc->n_loops, .entry_nsyms = tc->nsyms};
}

/* Does an exit of @p kind run the armed defer @p d? An `errdefer` runs only
 * on an ERROR exit (a bare `return` is the ok exit even when it carries a
 * union); a `break`/`continue` runs only the defers armed inside the loop it
 * targets. The backends' copy of the rule is exit_plan.c's ep_on_escape /
 * ep_add_chain (`error_exit`), built after the check: change both together.
 */
static bool
flow_exit_runs(const tc_defer_acc_t *d, tc_exit_kind_t kind, int target_loop)
{
    switch (kind) {
    case TC_EXIT_ERROR:
    case TC_EXIT_CANCEL: /* README: a cancel runs defers AND errdefers */
        return true;
    case TC_EXIT_RETURN:
        return !d->defer->flag;
    case TC_EXIT_JUMP:
        return !d->defer->flag && d->arm_loops > target_loop;
    }
    return true;
}

/* The names a defer body binds ITSELF in an expression (lambda parameters, a
 * comprehension variable), innermost last: a read of one is NOT a read of the
 * outer binding of the same spelling. A `for` target or `let`
 * in the body is deliberately NOT here: the defer's lexical check defines it
 * in the ENCLOSING table (a same-typed one rebinds the outer name, a
 * differently-typed one is refused as a retype), so it is no separate
 * binding. */
typedef struct {
    struct {
        const char *name;
        uint32_t len;
    } v[32];
    int n;
} flow_shadow_t;

static bool
flow_shadowed(const flow_shadow_t *sh, const char *name, uint32_t len)
{
    for (int i = 0; i < sh->n; i++) {
        if (sh->v[i].len == len && memcmp(sh->v[i].name, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* A full table never SHADOWS: the read stays refused (conservative). */
static void
flow_shadow_push(flow_shadow_t *sh, const char *name, uint32_t len)
{
    if (name != NULL && sh->n < (int)(sizeof sh->v / sizeof sh->v[0])) {
        sh->v[sh->n].name = name;
        sh->v[sh->n].len = len;
        sh->n++;
    }
}

static const velo_ast_node_t *
flow_moved_walk(const velo_ast_node_t *n, flow_shadow_t *sh,
                bool (*is_moved)(const void *ctx, const char *name,
                                 uint32_t len),
                const void *ctx)
{
    if (n == NULL) {
        return NULL;
    }
    const velo_ast_node_t *r = NULL;
    int saved = sh->n;
    switch (n->kind) {
    case VELO_AST_IDENT:
        if (!flow_shadowed(sh, n->text, n->text_len) &&
            is_moved(ctx, n->text, n->text_len)) {
            return n;
        }
        return NULL;
    case VELO_AST_LAMBDA:
        for (size_t i = 0; i < n->items.count; i++) {
            flow_shadow_push(sh, n->items.items[i]->text,
                             n->items.items[i]->text_len);
        }
        r = flow_moved_walk(n->a, sh, is_moved, ctx);
        sh->n = saved;
        return r;
    case VELO_AST_COMPREHENSION:
        r = flow_moved_walk(n->c, sh, is_moved, ctx);
        flow_shadow_push(sh, n->text, n->text_len);
        r = r != NULL ? r : flow_moved_walk(n->a, sh, is_moved, ctx);
        r = r != NULL ? r : flow_moved_walk(n->b, sh, is_moved, ctx);
        for (size_t i = 0; r == NULL && i < n->items.count; i++) {
            r = flow_moved_walk(n->items.items[i], sh, is_moved, ctx);
        }
        sh->n = saved;
        return r;
    default:
        break;
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop. If the
         * child list cannot be allocated the spine is walked top-down with no
         * allocation instead: every read is still checked (so the answer is
         * sound), only the order -- which read is reported first -- differs. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            const velo_ast_node_t *c = n;
            while (r == NULL && velo_ast_is_chain(c)) {
                r = flow_moved_walk(c->b, sh, is_moved, ctx);
                r = r != NULL ? r : flow_moved_walk(c->c, sh, is_moved, ctx);
                for (size_t i = 0; r == NULL && i < c->items.count; i++) {
                    r = flow_moved_walk(c->items.items[i], sh, is_moved, ctx);
                }
                c = c->a;
            }
            return r != NULL ? r : flow_moved_walk(c, sh, is_moved, ctx);
        }
        for (size_t i = 0; r == NULL && i < nk; i++) {
            r = flow_moved_walk(kids[i], sh, is_moved, ctx);
        }
        free((void *)kids);
        return r;
    }
    r = flow_moved_walk(n->a, sh, is_moved, ctx);
    if (r == NULL) {
        r = flow_moved_walk(n->b, sh, is_moved, ctx);
    }
    if (r == NULL) {
        r = flow_moved_walk(n->c, sh, is_moved, ctx);
    }
    for (size_t i = 0; r == NULL && i < n->items.count; i++) {
        r = flow_moved_walk(n->items.items[i], sh, is_moved, ctx);
    }
    return r;
}

const velo_ast_node_t *
flow_defer_moved_read(const velo_ast_node_t *body,
                      bool (*is_moved)(const void *ctx, const char *name,
                                       uint32_t len),
                      const void *ctx)
{
    flow_shadow_t sh = {.n = 0};
    return flow_moved_walk(body, &sh, is_moved, ctx);
}

/* The first moved-handle read under a defer body, against the first @c lim
 * entries of @c syms (the bindings visible where the defer was armed,
 * innermost first): the cancel edge's resolver for flow_defer_moved_read. */
typedef struct {
    const sym_t *syms;
    int lim;
} flow_syms_ctx_t;

static const sym_t *
flow_syms_find(const flow_syms_ctx_t *c, const char *name, uint32_t len)
{
    for (int i = c->lim - 1; i >= 0; i--) {
        if (c->syms[i].len == len && memcmp(c->syms[i].name, name, len) == 0) {
            return &c->syms[i];
        }
    }
    return NULL;
}

static bool
flow_syms_is_moved(const void *ctx, const char *name, uint32_t len)
{
    const sym_t *s = flow_syms_find(ctx, name, len);
    return s != NULL && s->flow.moved;
}

static const velo_ast_node_t *
flow_moved_read(const velo_ast_node_t *n, const sym_t *syms, int lim)
{
    flow_syms_ctx_t c = {.syms = syms, .lim = lim};
    return flow_defer_moved_read(n, flow_syms_is_moved, &c);
}

/* The moved line of the binding @p read resolves to (flow_moved_read's
 * find). */
static uint32_t
flow_moved_line(const velo_ast_node_t *read, const sym_t *syms, int lim)
{
    flow_syms_ctx_t c = {.syms = syms, .lim = lim};
    const sym_t *s = flow_syms_find(&c, read->text, read->text_len);
    return s != NULL ? s->flow.moved_line : 0;
}

static void
flow_cancel_record(tc_t *tc, const tc_cancel_pending_t *p)
{
    for (size_t i = 0; i < tc->n_cancel_pending; i++) {
        const tc_cancel_pending_t *q = &tc->cancel_pending[i];
        if (q->decl == p->decl && q->at == p->at && q->defer == p->defer &&
            q->fault == p->fault) {
            return; /* a loop's later pass, a re-entered call check */
        }
    }
    if (tc->n_cancel_pending == tc->cancel_pending_cap) {
        size_t cap = tc->cancel_pending_cap ? tc->cancel_pending_cap * 2 : 8;
        tc_cancel_pending_t *grown =
            realloc(tc->cancel_pending, cap * sizeof *grown);
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, p->at, "out of memory");
            return;
        }
        tc->cancel_pending = grown;
        tc->cancel_pending_cap = cap;
    }
    tc->cancel_pending[tc->n_cancel_pending++] = *p;
}

/* THE CANCEL EDGE. A cancel observed at @p at runs every armed
 * defer and errdefer whose chain still holds it -- so, for each armed defer
 * that reads a handle moved in the state (@p syms, @p nsyms), record a
 * pending exit. Not folded into the accumulator here: whether @p at parks at
 * all (a call reaches a wait only through callee bodies checked later) and
 * which armed defers its chain runs (a Domain's join runs after the block's
 * own defers) are the shared cancel plan's answers, read after the check by
 * tc_check_cancel_moves. A cheap no-op unless some binding is moved and a
 * defer is armed. Nothing is recorded inside a defer body (a park there
 * runs at an exit, whose state the accumulator already holds), a lambda (its
 * own frame: nothing armed) or a generator (it never parks). */
static void
flow_park_in(tc_t *tc, const velo_ast_node_t *at, const sym_t *syms, int nsyms,
             bool fault)
{
    if (tc->failed || tc->quiet || at == NULL || tc->cur_body == NULL ||
        tc->in_defer || tc->in_lambda || tc->in_generator) {
        return;
    }
    for (tc_defer_scope_t *ds = tc->defer_scope; ds != NULL && !tc->failed;
         ds = ds->outer) {
        for (int i = 0; i < ds->n && !tc->failed; i++) {
            const tc_defer_acc_t *d = &ds->accs[i];
            if (!flow_exit_runs(d, TC_EXIT_CANCEL, -1)) {
                continue;
            }
            int lim = d->entry_nsyms < nsyms ? d->entry_nsyms : nsyms;
            bool any = false;
            for (int k = 0; k < lim && !any; k++) {
                any = syms[k].flow.moved;
            }
            if (!any) {
                continue;
            }
            const velo_ast_node_t *read =
                flow_moved_read(d->defer->b, syms, lim);
            if (read != NULL) {
                tc_cancel_pending_t p = {.decl = tc->cur_body,
                                         .at = at,
                                         .defer = d->defer,
                                         .read = read,
                                         .moved_line =
                                             flow_moved_line(read, syms, lim),
                                         .fault = fault};
                flow_cancel_record(tc, &p);
            }
        }
    }
}

/* Every park kind of the shared cancel plan is reached by a flow_park
 * site (the call wrapper, an await, sleep, select, a Domain's fall-through
 * join, a loop's head and pass end, flow_exit's escape joins) and pinned by
 * a test_tc_defer_cancel_edge row. A new kind keyed on a node no site visits
 * would be silently unmodelled: add its site and its row, then this count. */
_Static_assert(VELO_LANG_CANCEL_PARK_KIND_COUNT == 10,
               "a new cancel park kind needs a flow_park site (gitea #799)");

void
flow_park(tc_t *tc, const velo_ast_node_t *at)
{
    flow_exit(tc, TC_EXIT_CANCEL, -1, at);
}

/** flow_park with the state @p snap instead of the current table (a loop
 *  head the fixpoint holds as a snapshot). */
static void
flow_park_snap(tc_t *tc, const velo_ast_node_t *at, const sym_snap_t *snap)
{
    flow_park_in(tc, at, snap->syms, snap->nsyms, false);
}

/* THE FAULT EDGE (DEC-99-3): a fault may be raised in a statement, and it
 * runs every armed defer and errdefer the fault plan's chain still owes
 * there -- the same pending record as a cancel's, resolved against the
 * fault plan and the may-fault rule (fault_check_decl). */
void
flow_fault_at(tc_t *tc, const velo_ast_node_t *at)
{
    if (tc->failed || tc->quiet) {
        return;
    }
    flow_park_in(tc, at, tc->syms, tc->nsyms, true);
}

void
flow_exit(tc_t *tc, tc_exit_kind_t kind, int target_loop,
          const velo_ast_node_t *at)
{
    if (tc->failed || tc->quiet) {
        return;
    }
    /* A CANCEL exit records its pending re-checks, and so does every
     * escape: it joins each Domain it leaves (the cancel plan's ESCAPE_JOIN
     * parks, keyed on the escaping node). */
    flow_park_in(tc, at, tc->syms, tc->nsyms, false);
    if (kind == TC_EXIT_CANCEL) {
        return;
    }
    sym_snap_t here = {0};
    bool snapped = false;
    for (tc_defer_scope_t *ds = tc->defer_scope; ds != NULL && !tc->failed;
         ds = ds->outer) {
        for (int i = 0; i < ds->n && !tc->failed; i++) {
            tc_defer_acc_t *d = &ds->accs[i];
            if (!flow_exit_runs(d, kind, target_loop)) {
                continue;
            }
            if (!snapped) {
                sym_snap(tc, &here);
                snapped = true;
            }
            flow_acc_fold(tc, &d->acc, &d->have, d->entry_nsyms, &here, -1);
        }
    }
    if (snapped) {
        sym_snap_free(&here);
    }
}

/* The block's end. The fall-through joins the accumulator for an errdefer
 * too, although no fall-through runs one: it is what the re-check always
 * read (no verdict is relaxed). The CANCELLATION edge, which runs every
 * armed defer and errdefer at a park, is TC_EXIT_CANCEL's (*
 * tc_check_cancel_moves). */
void
flow_defer_check(tc_t *tc, tc_defer_acc_t *d, sym_snap_t *later,
                 bool *have_later,
                 void (*check)(tc_t *tc, const velo_ast_node_t *body,
                               int arm_nsyms))
{
    if (tc->failed) {
        return;
    }
    sym_snap_t here;
    sym_snap(tc, &here);
    flow_acc_fold(tc, &d->acc, &d->have, d->entry_nsyms, &here, -1);
    if (d->have) {
        sym_restore(tc, &d->acc);
        if (*have_later) {
            (void)sym_merge(tc, later, d->entry_nsyms);
        }
        check(tc, d->defer->b, d->entry_nsyms);
        sym_snap_free(later);
        sym_snap(tc, later);
        *have_later = !tc->failed;
        sym_restore(tc, &here);
    }
    sym_snap_free(&here);
}

/* Does a cancel landing at @p park run @p defer on either backend that parks
 * there? The chain from the backend's head (velo_lang_cancel_plan_run_head,
 * the one copy both backends read) walks every obligation still owed: a
 * Domain join's chain omits the block's already-run defers, and a defer
 * armed after the park is never on it. */
static bool
cancel_chain_runs(const velo_lang_cancel_plan_t *plan,
                  const velo_lang_cancel_park_t *park,
                  const velo_ast_node_t *defer)
{
    static const unsigned backends[] = {VELO_LANG_CANCEL_ON_NATIVE,
                                        VELO_LANG_CANCEL_ON_VM};
    for (size_t b = 0; b < sizeof backends / sizeof backends[0]; b++) {
        if ((park->backends & backends[b]) == 0) {
            continue;
        }
        for (int32_t i =
                 velo_lang_cancel_plan_run_head(plan, park, backends[b]);
             i >= 0 && (size_t)i < plan->n_obs; i = plan->obs[i].prev) {
            if (plan->obs[i].node == defer) {
                return true;
            }
        }
    }
    return false;
}

/* The may-fault rule's type classes (fault_plan.h), read off the recorded
 * type. A type variable is OTHER: conservative. */
static velo_lang_fault_tclass_t
tc_fault_tclass(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = n != NULL ? n->rtype : NULL;
    if (t == NULL) {
        return VELO_LANG_FAULT_TCLASS_OTHER;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_CHAR:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
        return VELO_LANG_FAULT_TCLASS_SCALAR;
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        return VELO_LANG_FAULT_TCLASS_HANDLE;
    case VELO_LT_DICT:
    case VELO_LT_SET:
        return VELO_LANG_FAULT_TCLASS_KEYED;
    default:
        return VELO_LANG_FAULT_TCLASS_OTHER;
    }
}

/* Is the statement @p at a fault position at all: may it fault itself, or
 * may the code its exit edge runs (a defer body; a fault there owes the rest
 * of the chain, the errdefers the edge skipped included)? @p eplan is built
 * on first need. */
static bool
fault_position_may_fault(tc_t *tc, const velo_ast_node_t *program,
                         const velo_ast_node_t *decl, const velo_ast_node_t *at,
                         velo_lang_exit_plan_t **eplan)
{
    if (velo_lang_fault_stmt_may_fault(at, tc_fault_tclass)) {
        return true;
    }
    if (at->kind != VELO_AST_RETURN && at->kind != VELO_AST_BREAK &&
        at->kind != VELO_AST_CONTINUE) {
        return false;
    }
    if (*eplan == NULL &&
        velo_lang_exit_plan_create(program, decl, eplan) != VELO_SUCCESS) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
        return true;
    }
    return velo_lang_exit_plan_runs_code(*eplan, at);
}

/* Resolve @p decl's pending FAULT exits (flow_fault_at) against its fault
 * plan: a fault in a statement runs the cancel chain from the row's @c armed
 * head (the backends' fault entry), so a defer on that chain runs on the
 * moved handle. A statement that cannot fault (fault_position_may_fault) is
 * no such exit. Rows in source order: the first error is the earliest. */
static void
fault_check_decl(tc_t *tc, const velo_ast_node_t *program,
                 const velo_ast_node_t *decl,
                 const velo_lang_cancel_plan_t *plan)
{
    bool any = false;
    for (size_t i = 0; i < tc->n_cancel_pending && !any; i++) {
        any = tc->cancel_pending[i].decl == decl && tc->cancel_pending[i].fault;
    }
    if (!any || tc->failed) {
        return;
    }
    velo_lang_fault_plan_t *fplan = NULL;
    if (velo_lang_fault_plan_create(program, decl, &fplan) != VELO_SUCCESS) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
        return;
    }
    velo_lang_exit_plan_t *eplan = NULL;
    for (size_t k = 0; k < fplan->n_sites && !tc->failed; k++) {
        const velo_lang_fault_site_t *site = &fplan->sites[k];
        int position = -1; /* unknown until a record asks */
        for (size_t i = 0; i < tc->n_cancel_pending && !tc->failed; i++) {
            const tc_cancel_pending_t *p = &tc->cancel_pending[i];
            if (p->decl != decl || !p->fault || p->at != site->node) {
                continue;
            }
            if (position < 0) {
                position = fault_position_may_fault(tc, program, decl,
                                                    site->node, &eplan)
                               ? 1
                               : 0;
            }
            if (position == 0 || tc->failed) {
                continue;
            }
            bool runs = false;
            for (int32_t at = velo_lang_cancel_plan_ob_of(plan, site->armed);
                 at >= 0 && !runs; at = plan->obs[at].prev) {
                runs = plan->obs[at].node == p->defer;
            }
            if (!runs) {
                continue;
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p->read,
                    "'%.*s' was moved into a spawned task at line %u; a "
                    "fault on line %u would run this %s on it (do not read "
                    "a spawn-moved handle in a defer)",
                    (int)p->read->text_len, p->read->text, p->moved_line,
                    site->node->line, p->defer->flag ? "errdefer" : "defer");
        }
    }
    velo_lang_exit_plan_destroy(eplan);
    velo_lang_fault_plan_destroy(fplan);
}

/* Resolve @p decl's pending cancel exits against its cancel plan. */
static void
cancel_check_decl(tc_t *tc, const velo_ast_node_t *program,
                  const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL) {
        return;
    }
    bool any = false;
    for (size_t i = 0; i < tc->n_cancel_pending && !any; i++) {
        any = tc->cancel_pending[i].decl == decl;
    }
    if (!any) {
        return;
    }
    velo_lang_cancel_plan_t *plan = NULL;
    if (velo_lang_cancel_plan_create(program, decl, &plan) != VELO_SUCCESS) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
        return;
    }
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = decl->mod_id;
    /* Parks in source order, so the first error is the earliest park. */
    for (size_t k = 0; k < plan->n_parks && !tc->failed; k++) {
        const velo_lang_cancel_park_t *park = &plan->parks[k];
        for (size_t i = 0; i < tc->n_cancel_pending && !tc->failed; i++) {
            const tc_cancel_pending_t *p = &tc->cancel_pending[i];
            if (p->decl != decl || p->fault || p->at != park->node ||
                !cancel_chain_runs(plan, park, p->defer)) {
                continue;
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p->read,
                    "'%.*s' was moved into a spawned task at line %u, and a "
                    "cancel at the %s on line %u runs this %s on it (bind it "
                    "again before the park)",
                    (int)p->read->text_len, p->read->text, p->moved_line,
                    velo_lang_cancel_park_kind_id(park->kind), park->node->line,
                    p->defer->flag ? "errdefer" : "defer");
        }
    }
    fault_check_decl(tc, program, decl, plan);
    tc->cur_mod = saved_mod;
    velo_lang_cancel_plan_destroy(plan);
}

void
tc_check_cancel_moves(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL || tc->n_cancel_pending == 0) {
        return;
    }
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            cancel_check_decl(tc, program, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                cancel_check_decl(tc, program, d->b->items.items[m]);
            }
        }
    }
}

void
flow_defer_scope_free(tc_defer_scope_t *ds)
{
    for (int i = 0; i < ds->n; i++) {
        sym_snap_free(&ds->accs[i].acc);
    }
    free(ds->accs);
    ds->accs = NULL;
    ds->n = 0;
    ds->cap = 0;
}

void
flow_loop_back_edge(tc_t *tc, bool body_falls_through, const tc_loop_edges_t *e,
                    const sym_snap_t *entry)
{
    if (tc->failed) {
        return;
    }
    if (body_falls_through) {
        if (e->have_cont) {
            sym_merge(tc, &e->cont, e->entry_nsyms);
        }
    } else if (e->have_cont) {
        sym_restore(tc, &e->cont);
    } else {
        sym_restore(tc, entry);
    }
}

void
flow_loop_edges_finish(tc_t *tc, tc_loop_edges_t *e)
{
    if (e->have_brk && !tc->failed) {
        sym_merge(tc, &e->brk, e->entry_nsyms);
    }
    sym_snap_free(&e->cont);
    sym_snap_free(&e->brk);
    e->have_cont = false;
    e->have_brk = false;
}

/* ---- the loop fixpoint (design 2.4) ----------------------- */

/* Widening at the cap (design 2.4, as built). Only the rows that can ask a
 * loop for a pass (`weakens`) matter, and they split in two:
 * - a fact that a plain READ carries along a chain (the top refinement,
 *   F1's `p = q`) can drop once per hop, so a long chain keeps asking: it
 *   is widened to what its join would reach, the BASE type. That is sound
 *   (the join itself gives exactly that) and keeps the type;
 * - ownership and a held concrete type only lose precision when dropped,
 *   so they are widened to their bottom too;
 * - `poisoned`, `moved`, `annotated` and the immutability facts (`frozen`,
 *   `borrowed`, `interior_frozen`, `shared`) are NOT widened (`stop`): each has
 *   height 1 per name and READING a weakened name is an error (for `annotated`,
 *   assigning another type to the newly fixed name is), so none forms a chain.
 *   Widening them would refuse a valid program (an annotated counter
 *   "has no single type") with a message that is not true; the remaining
 *   passes stay bounded by the lattice height and the budget.
 * Every weakening row must name one of the two (the _Static_assert). */
#define TC_FLOW_WIDENS_either 1 /* poisoned, annotated: stop (see above) */
#define TC_FLOW_WIDENS_both 1
#define TC_FLOW_WIDENS_fields 1
#define TC_FLOW_WIDENS_ty 1
#define TC_FLOW_WIDENS_moved 1 /* stop (see above) */
#define TC_FLOW_WIDENS_conc 1
#define TC_FLOW_WIDENS_frozen 1 /* frozen: stop (height 1, like moved) */
#define TC_FLOW_WIDENS_owned 0
#define TC_FLOW_WIDENS_interior 1 /* stop, like frozen */
#define TC_FLOW_WIDENS_reach 1    /* every root (the top) */
#define TC_FLOW_WIDENS_fn_src 1   /* unknown (the bottom) */
#define TC_FLOW_WIDENS_lent 0     /* never weakens */
#define TC_FLOW_WIDENS_current 0
#define TC_FLOW_WIDENS_with 0

/* A row that may ask for a pass must have a widening rule (possibly `stop`),
 * so a new weakening join cannot be added without deciding it. */
#define TC_FLOW_ASSERT_WIDEN_ROW(c_type, field, join, weakens, ...)            \
    _Static_assert(TC_FLOW_WIDENS_##join || !TC_FLOW_MAY_WEAKEN_##weakens,     \
                   "flow fact '" #field "' weakens but has no widening rule");
TC_FLOW_FACTS(TC_FLOW_ASSERT_WIDEN_ROW)
#undef TC_FLOW_ASSERT_WIDEN_ROW

#define TC_FLOW_WIDEN_either(f, x) (void)0 /* stop */
#define TC_FLOW_WIDEN_both(f, x) ((f)->x = false)
#define TC_FLOW_WIDEN_fields(f, x) ((f)->x = 0)
#define TC_FLOW_WIDEN_ty(f, x) ((f)->ty.refine = NULL)
#define TC_FLOW_WIDEN_moved(f, x) (void)0 /* stop */
#define TC_FLOW_WIDEN_conc(f, x) ((f)->has_conc = false)
#define TC_FLOW_WIDEN_frozen(f, x) (void)0 /* stop */
#define TC_FLOW_WIDEN_owned(f, x) (void)0
#define TC_FLOW_WIDEN_interior(f, x) (void)0 /* stop */
#define TC_FLOW_WIDEN_reach(f, x)                                              \
    ((f)->x = (tc_reach_t){UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX})
#define TC_FLOW_WIDEN_fn_src(f, x) ((f)->x = NULL)
#define TC_FLOW_WIDEN_lent(f, x) (void)0
#define TC_FLOW_WIDEN_current(f, x) (void)0
#define TC_FLOW_WIDEN_with(f, x) (void)0

/* Widen one name's record by the rules above. */
static void
flow_widen(sym_flow_t *f)
{
#define TC_FLOW_WIDEN_ROW(c_type, field, join, weakens, ...)                   \
    if (TC_FLOW_MAY_WEAKEN_##weakens && flow_weakens_##weakens(f)) {           \
        TC_FLOW_WIDEN_##join(f, field);                                        \
    }
    TC_FLOW_FACTS(TC_FLOW_WIDEN_ROW)
#undef TC_FLOW_WIDEN_ROW
}

/* Does @p node's subtree read the bare name @p name anywhere? */
typedef struct {
    const char *name;
    uint32_t len;
} flow_subtree_reads_q_t;

static velo_ast_visit_t
flow_subtree_reads_visit(const velo_ast_node_t *node, void *ctx)
{
    const char *name = ((flow_subtree_reads_q_t *)ctx)->name;
    uint32_t len = ((flow_subtree_reads_q_t *)ctx)->len;
    if (node->kind == VELO_AST_IDENT && node->text_len == len &&
        memcmp(node->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
flow_subtree_reads(const velo_ast_node_t *node, const char *name, uint32_t len)
{
    flow_subtree_reads_q_t q = {name, len};
    return velo_ast_visit(node, flow_subtree_reads_visit, &q);
}

/* Does a `spawn` in @p node's subtree name @p name (and so may MOVE it)? */
typedef struct {
    const char *name;
    uint32_t len;
    bool hit;
} spawn_reads_q_t;

static velo_ast_visit_t
flow_subtree_spawn_reads_visit(const velo_ast_node_t *node, void *ctx)
{
    spawn_reads_q_t *q = ctx;
    if (node->kind != VELO_AST_SPAWN) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (flow_subtree_reads(node, q->name, q->len)) {
        q->hit = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_SKIP;
}

static bool
flow_subtree_spawn_reads(const velo_ast_node_t *node, const char *name,
                         uint32_t len)
{
    spawn_reads_q_t q = {name, len, false};
    if (velo_ast_visit(node, flow_subtree_spawn_reads_visit, &q)) {
        q.hit = true;
    }
    return q.hit;
}

/* The names a loop can change on its back edge: every name its subtree
 * binds or assigns (velo_ast_subtree_writes_name, the language's one
 * write set), and every handle a `spawn` in it may move. A name outside this
 * set keeps its head state on every pass, so widening it would only lose
 * precision. A write form the set misses costs passes, never soundness: the
 * driver still stops only when nothing weakens. */
static bool
flow_loop_writes(const velo_ast_node_t *loop, const sym_t *s)
{
    return velo_ast_subtree_writes_name(loop, s->name, s->len) ||
           (flow_weakens_handle(&s->flow) &&
            flow_subtree_spawn_reads(loop, s->name, s->len));
}

/* The cap was reached: widen every name the loop writes (design 2.4), and
 * say so once at the loop, outside suppress_notes (an outer loop's re-check
 * re-runs this one; tc_note_once drops the repeat). The note must fit the
 * diagnostic buffer (VELO_LANG_EVAL_ERROR_MAX), so the name list is capped
 * and counts the rest. */
static void
flow_loop_widen(tc_t *tc, const tc_loop_fix_t *fx)
{
    char names[64];
    size_t used = 0;
    int listed = 0;
    int more = 0;
    names[0] = '\0';
    for (int i = 0; i < tc->nsyms; i++) {
        sym_t *s = &tc->syms[i];
        if (!flow_loop_writes(fx->loop, s)) {
            continue;
        }
        flow_widen(&s->flow);
        bool seen = false; /* a shadowed name is listed once */
        for (int j = 0; j < i && !seen; j++) {
            seen = tc->syms[j].len == s->len &&
                   memcmp(tc->syms[j].name, s->name, s->len) == 0 &&
                   flow_loop_writes(fx->loop, &tc->syms[j]);
        }
        if (seen) {
            continue;
        }
        size_t need = (size_t)s->len + (listed > 0 ? 4 : 2);
        if (more == 0 && used + need < sizeof names) {
            int w = snprintf(names + used, sizeof names - used, "%s'%.*s'",
                             listed > 0 ? ", " : "", (int)s->len, s->name);
            used += w > 0 ? (size_t)w : 0;
            listed++;
        } else {
            more++;
        }
    }
    if (listed == 0) {
        return;
    }
    if (more > 0) {
        tc_note_once(tc, VELO_ERROR_LANG_TYPE, fx->loop,
                     "loop did not settle in %d checking passes; "
                     "refinements dropped for %s and %d more",
                     TC_LOOP_PASS_CAP, names, more);
    } else {
        tc_note_once(tc, VELO_ERROR_LANG_TYPE, fx->loop,
                     "loop did not settle in %d checking passes; "
                     "refinements dropped for %s",
                     TC_LOOP_PASS_CAP, names);
    }
}

/* The BODY block of the loop @p loop (a FOR's `c`, a WHILE's `b`; NULL for
 * a comprehension, whose element is no block). */
static const velo_ast_node_t *
flow_loop_body(const velo_ast_node_t *loop)
{
    switch (loop->kind) {
    case VELO_AST_FOR:
        return loop->c;
    case VELO_AST_WHILE:
        return loop->b;
    default:
        return NULL;
    }
}

void
flow_loop_fixpoint(tc_t *tc, const tc_loop_fix_t *fx)
{
    const int entry_n = fx->edges->entry_nsyms;
    /* The budget is spent per loop NEST: this loop is already popped, so
     * an empty loop stack means nothing encloses it. */
    const bool outermost = tc->n_loops == 0 && tc->fix_depth == 0;
    /* the loop's two CANCEL positions -- its head (a `for` over
     * a channel parks there, keyed on the loop node) under every pass's
     * head state, and the end of a pass (a coop loop's yield, keyed on the
     * body block) under every back edge. The plan says which loop parks. */
    const velo_ast_node_t *body = flow_loop_body(fx->loop);
    flow_park_snap(tc, fx->loop, fx->entry); /* head(1) */
    /* Pass 1 has run: the current table is its body's end. */
    flow_loop_back_edge(tc, fx->body_falls_through, fx->edges, fx->entry);
    if (fx->body_falls_through || fx->edges->have_cont) {
        flow_park(tc, body);
        /* The next pass's head is a FAULT position under the back edge's
         * state (keyed on the loop, whose row's armed set is the head's).
         * The move rule refuses a back edge carrying a moved handle first
         * (the next pass re-reaches its spawn), so this record is a belt
         * for a future revive-before-spawn shape, not a verdict today. */
        if (body != NULL) {
            flow_fault_at(tc, fx->loop);
        }
    }
    sym_snap_t back;
    sym_snap(tc, &back);
    sym_restore(tc, fx->entry);
    bool weakened = sym_merge(tc, &back, entry_n); /* head(2) */
    sym_snap_t head = {0};
    int passes = 1;
    bool widened = false;
    while (weakened && !tc->failed) {
        if (tc->loop_passes >= TC_LOOP_PASS_BUDGET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, fx->loop,
                    "the loop nest around this loop needs more than %d "
                    "checking passes; simplify it or move a loop into a "
                    "task",
                    TC_LOOP_PASS_BUDGET);
            break; /* a no-op under the quiet pre-pass: stop regardless */
        }
        if (!widened && passes >= TC_LOOP_PASS_CAP) {
            flow_loop_widen(tc, fx);
            widened = true;
        }
        sym_snap_free(&head);
        sym_snap(tc, &head); /* head(k) */
        flow_park(tc, fx->loop);
        passes++;
        tc->loop_passes++;
        bool saved_sn = tc->suppress_notes;
        tc->suppress_notes = true;
        tc->fix_depth++;
        fx->recheck(tc, fx->ctx);
        tc->fix_depth--;
        tc->suppress_notes = saved_sn;
        /* The pass's jumps fold into the SAME accumulators: a join only
         * weakens, so the earlier passes' edges may stay. */
        flow_loop_back_edge(tc, fx->body_falls_through, fx->edges, &head);
        /* Kept for totality, not pinned: a moved state pass 1's pass end did
         * not already record needs a second spawn of a may-moved name,
         * which the move rule refuses first. */
        if (fx->body_falls_through || fx->edges->have_cont) {
            flow_park(tc, body);
            if (body != NULL) {
                flow_fault_at(tc, fx->loop);
            }
        }
        sym_snap_free(&back);
        sym_snap(tc, &back);
        sym_restore(tc, &head);
        weakened = sym_merge(tc, &back, entry_n); /* head(k+1) */
    }
    /* The loop's exit is the LAST pass's back edge (exactly pass 1's when
     * nothing diverged; the caller joins the entry and the breaks). Every
     * earlier back edge is above it: the passes ran under a descending head
     * (design 2.4; a prototype that kept pass 1's exit accepted the
     * post-loop pin refine_loop_two_hop_post_loop_rejected). */
    sym_restore(tc, &back);
    sym_snap_free(&back);
    sym_snap_free(&head);
    if (!tc->quiet) {
        velo_checkstats_loop(passes);
    }
    if (outermost) {
        tc->loop_passes = 0; /* the budget is spent per loop nest */
    }
}
