/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_exit.c
 * @brief VM compiler: exit edges, defers, loop scopes and landings.
 *
 * What an escape owes (read from the shared exit and fault plans): its
 * defers and joins, the loop scope marks and rewinds, the generator frees,
 * and the cancel and generator-close landings emitted after HALT.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h" /* the cancel chain */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/exit_plan.h"  /* every escape's obligations */
#include "velo/lang/fault_plan.h" /* every statement's fault position (S5) */
#include "velo/lang/gen_plan.h"   /* the NAME row, the S1 recorder */
#include "velo/lang/gen_trace.h"  /* GEN_FREE's why */

/* THE EXIT EDGE, read from the plan (exit_plan.h, design
 * docs/convergence-root-cause-design.md §2.3 (a)). What an escape owes and
 * in what order — per scope being left, innermost first, its armed defers
 * LIFO (errdefers only on an error edge) and then its DOMAIN_JOIN; then the
 * task-level defers for a return / fail / `!` — is the plan's ordered
 * obligation list for the escaping node. This compiler emits each
 * obligation's OUTPUT (a defer body through compile_block, a join through
 * emit_join_park) and does not derive the list from its own defer and
 * Domain stacks; no per-scope defer marks or loop domain depths exist.
 *
 * Why every scope being left is joined (the bug the per-level order fixed):
 * without the join, control leaves a block with children outstanding — the
 * hazard the old ban on `return`/`fail`/`!` inside a Domain existed for, and
 * which an under-counted nested edge reintroduced silently (the un-joined
 * outer scope fell through to lang_vm_unwind, which CANCELS it).
 *
 * DOMAIN_JOIN is position-independent, which is what makes it legal at an
 * arbitrary edge: it drains, and when children are outstanding it parks by
 * re-running ITSELF (pc - 1) off a heap-resident operand stack. So a pending
 * return value sitting on the stack survives the park, exactly as it survives
 * the defer bodies (which are stack-neutral). */

/* The plan's exit for the escaping @p esc; a missing one is an internal
 * error (the planner walks every escape this compiler emits). */
const velo_lang_exit_t *
plan_exit(compiler_t *co, const velo_ast_node_t *esc)
{
    const velo_lang_exit_t *x = velo_lang_exit_plan_find(co->xplan, esc);
    if (x == NULL && !co->failed) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, esc,
                "internal: the exit plan has no entry for this escape");
    }
    return x;
}

/* Note that from the next emitted pc on a fault runs the chain from
 * obligation @p ob (-1 = nothing): a row of the fault-head table, merged
 * with the previous row when it adds nothing. */
void
fault_note(compiler_t *co, int32_t ob)
{
    if (co->cplan == NULL || co->failed) {
        return;
    }
    uint32_t pc = (uint32_t)co->chunk->count;
    if (co->nfnotes > 0 && co->fnotes[co->nfnotes - 1].pc == pc) {
        co->fnotes[co->nfnotes - 1].ob = ob;
        if (co->nfnotes > 1 && co->fnotes[co->nfnotes - 2].ob == ob) {
            co->nfnotes--;
        }
        return;
    }
    if (co->nfnotes > 0 && co->fnotes[co->nfnotes - 1].ob == ob) {
        return;
    }
    if (co->nfnotes == co->fnotes_cap) {
        size_t nc = co->fnotes_cap == 0 ? 16 : co->fnotes_cap * 2;
        void *g = realloc(co->fnotes, nc * sizeof *co->fnotes);
        if (g == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        co->fnotes = g;
        co->fnotes_cap = nc;
    }
    co->fnotes[co->nfnotes].pc = pc;
    co->fnotes[co->nfnotes].ob = ob;
    co->nfnotes++;
}

/* The cancel-plan obligation a fault inside exit obligation @p ob still
 * owes (exit_plan.h's fault_next), or -1. */
int32_t
fault_next_of(const compiler_t *co, const velo_lang_exit_ob_t *ob)
{
    return velo_lang_cancel_plan_ob_of(co->cplan, ob->fault_next);
}

/* What a fault inside the defer body @p defer still owes when it runs at a
 * block's fall-through: its chain predecessor (as an exit edge's defer). */
static int32_t
fault_next_of_defer(const compiler_t *co, const velo_ast_node_t *defer)
{
    int32_t at = velo_lang_cancel_plan_ob_of(co->cplan, defer);
    return at >= 0 ? co->cplan->obs[at].prev : co->fault_cur;
}

/* Emit ONE armed defer body (@p defer, the DEFER node) at an edge: a fault
 * inside it skips the rest of the body and runs the chain from @p floor (the
 * obligation it still owes, -1 = nothing), as natively. */
void
emit_one_defer(compiler_t *co, const velo_ast_node_t *defer, int32_t floor)
{
    int saved_defer_loops = co->defer_emit_n_loops;
    co->defer_emit_n_loops = co->n_loops;
    VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                            defer->flag ? VELO_LANG_EXIT_OB_ERRDEFER
                                        : VELO_LANG_EXIT_OB_DEFER,
                            defer, 0);
    int32_t saved_fault = co->fault_cur;
    bool saved_forced = co->fault_forced;
    co->fault_cur = floor;
    co->fault_forced = true;
    fault_note(co, floor);
    compile_block(co, defer->b);
    co->fault_cur = saved_fault;
    co->fault_forced = saved_forced;
    fault_note(co, saved_fault);
    co->defer_emit_n_loops = saved_defer_loops;
}

/* The defers and joins of exit @p x (escaping node @p esc), in the plan's
 * order. Its loop-structural obligations (GEN_FREE, REWIND) are emitted by
 * their own sites, which interleave them with the frame's operand-stack
 * POPs: emit_return_gen_frees and emit_break_structure. */
void
emit_exit_obs(compiler_t *co, const velo_lang_exit_t *x,
              const velo_ast_node_t *esc)
{
    if (x == NULL) {
        return;
    }
    for (uint32_t k = 0; k < x->count && !co->failed; k++) {
        const velo_lang_exit_ob_t *ob = &co->xplan->obs[x->first + k];
        switch (ob->kind) {
        case VELO_LANG_EXIT_OB_DEFER:
        case VELO_LANG_EXIT_OB_ERRDEFER:
            emit_one_defer(co, ob->node, fault_next_of(co, ob));
            break;
        case VELO_LANG_EXIT_OB_JOIN:
            /* Keyed on (the escaping node, this scope) — the cancel plan's
             * key for an escape's join (§4.3). */
            emit_join_park_owing(co, esc, (int)ob->scope,
                                 fault_next_of(co, ob));
            break;
        case VELO_LANG_EXIT_OB_TXN_ABORT:
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                                    VELO_LANG_EXIT_OB_TXN_ABORT, ob->node, 0);
            emit(co, VELO_OP_TXN_ABORT, 0);
            break;
        case VELO_LANG_EXIT_OB_TXN_COMMIT:
            /* A fall-through's (cc_shared_txn), never an escape's. */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, esc,
                    "internal: an escape the exit plan says commits");
            break;
        case VELO_LANG_EXIT_OB_GEN_CLOSE:
        case VELO_LANG_EXIT_OB_GEN_FREE:
        case VELO_LANG_EXIT_OB_REWIND:
        case VELO_LANG_EXIT_OB_KIND_COUNT:
            break;
        }
    }
}

/* The loops[] level holding @p loop, or -1. */
int
loop_level_of(const compiler_t *co, const velo_ast_node_t *loop)
{
    for (int lvl = co->n_loops - 1; lvl >= 0; lvl--) {
        if (co->loops[lvl].node == loop) {
            return lvl;
        }
    }
    return -1;
}

/* Take the structural obligation of kind @p kind for loop level @p lvl at
 * exit @p x's cursor @p *k, if it is the next one: the plan lists them per
 * level, innermost first, GEN_FREE before REWIND. */
static bool
take_structural(const compiler_t *co, const velo_lang_exit_t *x, uint32_t *k,
                velo_lang_exit_ob_kind_t kind, int lvl)
{
    if (*k >= x->count) {
        return false;
    }
    const velo_lang_exit_ob_t *ob = &co->xplan->obs[x->first + *k];
    if (ob->kind != kind || ob->node != co->loops[lvl].node) {
        return false;
    }
    (*k)++;
    return true;
}

/* Take loop level @p lvl's END at exit @p x's cursor @p *k: its GEN_CLOSE
 * when the plan owes one (always right before the GEN_FREE),
 * then its GEN_FREE. True when the GEN_FREE was taken; @p *close says
 * whether the abandoned instance closes first. */
static bool
take_gen_free(const compiler_t *co, const velo_lang_exit_t *x, uint32_t *k,
              int lvl, bool *close)
{
    uint32_t at = *k;
    *close = take_structural(co, x, &at, VELO_LANG_EXIT_OB_GEN_CLOSE, lvl);
    if (!take_structural(co, x, &at, VELO_LANG_EXIT_OB_GEN_FREE, lvl)) {
        *close = false;
        return false;
    }
    *k = at;
    return true;
}

/* Is obligation @p k of exit @p x a lazy level's end (GEN_CLOSE / GEN_FREE)? */
static bool
ob_is_gen_end(const compiler_t *co, const velo_lang_exit_t *x, uint32_t k)
{
    velo_lang_exit_ob_kind_t kind = co->xplan->obs[x->first + k].kind;
    return kind == VELO_LANG_EXIT_OB_GEN_CLOSE ||
           kind == VELO_LANG_EXIT_OB_GEN_FREE;
}

/* The plan and this compiler's own loop lowering disagree about a level: a
 * GEN_FREE the loop did not leave on the stack (or one it did, unfreed) is
 * an operand-stack imbalance, a REWIND to a slot never marked a fault — so
 * loud, never emitted. */
bool
plan_loop_agrees(compiler_t *co, const velo_ast_node_t *esc, bool planned,
                 bool lowered)
{
    if (planned != lowered && !co->failed) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, esc,
                "internal: the exit plan disagrees with the loop lowering");
    }
    return !co->failed;
}

/* A block's FALL-THROUGH (or the task body's fall-off end, @p down_to 0):
 * its own armed defers, LIFO, down to (not including) index @p down_to,
 * errdefers skipped — the one defer emission that is no escape's, so it
 * reads this compiler's live defer stack rather than the exit plan (a
 * Domain body's fall-through IS a plan exit: compile_domain_body). */
void
emit_fallthrough_defers(compiler_t *co, int down_to)
{
    for (int i = co->n_defers - 1; i >= down_to && !co->failed; i--) {
        if (!co->defers[i]->flag) {
            emit_one_defer(co, co->defers[i],
                           fault_next_of_defer(co, co->defers[i]));
        }
    }
}

/* May a `for` here be a LAZY generator pull? Only in a body compiled against
 * the CHECKED program — the window the exit plan plans a lazy level's
 * GEN_FREE in (exit_plan.c's ep_checked), so the plan and
 * this lowering agree on which levels hold a live instance. An unchecked
 * compile drives a generator through the eager collect path instead. */
bool
lazy_window(const compiler_t *co)
{
    return co->program != NULL && co->task_decl != NULL &&
           co->task_decl->rtype != NULL;
}

/* THE LOOP'S VERDICTS are the exit plan's loop table:
 * whether @p loop is a lazy pull, an eligible ITERATION scope
 * or an eligible INSTANCE scope — computed once, by the same rule
 * the plan's GEN_FREE / REWIND obligations come from, so this loop's
 * lowering and every edge that leaves it read one answer. Every FOR / WHILE
 * this compiler lowers was entered by the plan's walk: a missing entry is a
 * loud internal error. (An unchecked body's table says no lazy pull and no
 * rewind scope — the window lazy_window names.) */
const velo_lang_exit_loop_t *
plan_loop(compiler_t *co, const velo_ast_node_t *loop)
{
    const velo_lang_exit_loop_t *l = velo_lang_exit_plan_loop(co->xplan, loop);
    if (l == NULL && !co->failed) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, loop,
                "internal: the exit plan has no entry for this loop");
    }
    return l;
}

/* The frame's scope-mark slot of loop level @p li: slot 0 is the CALL
 * scope's when the body has one (emit_call_mark), so the loops follow it. */
int
scope_slot(const compiler_t *co, int li)
{
    return co->call_rewinds ? li + 1 : li;
}

/* The CALL scope's entry mark (exit_plan.h's call_rewinds), slot 0, before
 * the body's first statement: the parameters hold the caller's values, so
 * everything the call mints lies above it. */
void
emit_call_mark(compiler_t *co)
{
    if (!co->call_rewinds) {
        return;
    }
    if (co->chunk->nscope_slots < 1) {
        co->chunk->nscope_slots = 1;
    }
    uint32_t saved_line = co->cur_line;
    co->cur_line = 0; /* position-less, as emit_scope_mark's */
    emit(co, VELO_OP_SCOPE_MARK, 0);
    co->cur_line = saved_line;
}

/* The CALL scope's rewind on a normal exit, the result on the operand stack
 * and the exit's defers already run: a `str` / `bytes` result goes through
 * the frame's result slot, carried across the rewind (SCOPE_CARRY), a word
 * stays where it is. Never on an error exit or a fault. */
void
emit_call_rewind(compiler_t *co)
{
    if (!co->call_rewinds) {
        return;
    }
    if (co->xplan != NULL && co->xplan->ll_per_call) {
        emit(co, VELO_OP_LL_ADOPT, 0); /* freed with the call's memory */
    }
    if (co->call_ret_slot >= 0) {
        emit_store(co, co->call_ret_slot);
        emit(co, VELO_OP_SCOPE_CARRY, co->call_ret_slot);
        emit(co, VELO_OP_SCOPE_REWIND, 0);
        emit_load(co, co->call_ret_slot);
        return;
    }
    emit(co, VELO_OP_SCOPE_REWIND, 0);
}

/* Emit the loop-entry SCOPE_MARK for an eligible loop at loops[] index @p li
 * (its static nesting depth in this frame) and size the chunk's slot table. */
void
emit_scope_mark(compiler_t *co, int li)
{
    co->loops[li].rewinds = true;
    emit_scope_mark_slot(co, li);
}

/* The SCOPE_MARK of level @p li's slot alone, its loops[] entry untouched
 * (a store's value scope, which is no loop). */
void
emit_scope_mark_slot(compiler_t *co, int li)
{
    int slot = scope_slot(co, li);
    if ((size_t)slot + 1 > co->chunk->nscope_slots) {
        co->chunk->nscope_slots = (size_t)slot + 1;
    }
    /* POSITION-LESS on purpose: stamped with the loop's own line it would
     * open the loop line's position-table row BEFORE the top label, so the
     * back-edge would land mid-row and a debugger's step would stop on the
     * loop line once per turn fewer (test_lang_debug's stepping pins). With
     * no position it joins the row already in force, and the top label keeps
     * starting its own row exactly as before. */
    uint32_t saved_line = co->cur_line;
    co->cur_line = 0;
    emit(co, VELO_OP_SCOPE_MARK, slot);
    co->cur_line = saved_line;
}

/* Push `v != None` for the value on top, keeping it: DUP, None, NE_REF. */
static void
emit_dup_not_none(compiler_t *co)
{
    emit(co, VELO_OP_DUP, 0);
    emit(co, VELO_OP_CONST, add_const_none(co));
    emit(co, VELO_OP_NE_REF, 0);
}

/* A CARRIED FIELD's owner into slot @p ot: the binding in slot @p root,
 * then each field of the carry's path (docs/outer-mutation-rewind-design.md
 * 7.10), None in @p ot when the binding or a step is None (no field is read
 * through it). */
static void
emit_carried_owner(compiler_t *co, const velo_lang_scope_carry_t *cy, int root,
                   int ot)
{
    int skip[VELO_LANG_CARRY_PATH_MAX + 1];
    uint32_t nskip = 0;
    emit(co, VELO_OP_LOAD, root);
    for (uint32_t s = 0; s < cy->npath; s++) {
        const velo_ast_node_t *pa = cy->path[s];
        emit_dup_not_none(co);
        skip[nskip++] = emit_jump_if_false(co, 0);
        emit(co, VELO_OP_GET_FIELD, field_arg(co, pa, pa->aux, pa->rtype));
    }
    /* a None step jumps here with that None on top: the owner */
    for (uint32_t s = 0; s < nskip; s++) {
        patch_jump(co, skip[s]);
    }
    emit(co, VELO_OP_STORE, ot);
}

/* Level @p li's REWIND with its CARRIED bindings: a SCOPE_CARRY per binding
 * the plan's loop table names, then the SCOPE_REWIND that puts them back.
 * Every rewind of an ITERATION or INSTANCE scope is emitted here, so no edge
 * rewinds without its carries. */
void
emit_carried_rewind(compiler_t *co, int li)
{
    const velo_lang_exit_loop_t *pl = plan_loop(co, co->loops[li].node);
    if (pl == NULL) {
        return; /* plan_loop failed the compile: no rewind without its table */
    }
    /* A CARRIED FIELD rides a temporary: read out before the rewind,
     * carried as a binding is, and stored back into the field after it;
     * its owner (the binding, or the end of its path) in another, None
     * when there is no owner to read (then neither happens). */
    int st[VELO_LANG_SCOPE_MAX_CARRY];
    int tmp[VELO_LANG_SCOPE_MAX_CARRY];
    uint32_t n = pl->carries.count;
    for (uint32_t k = 0; k < n; k++) {
        const velo_lang_scope_carry_t *cy = &pl->carries.at[k];
        const velo_ast_node_t *fa = cy->field;
        if (fa != NULL && cy->npath > 0 && cy->root_type == NULL) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, co->loops[li].node,
                    "internal: a carried path field has no root type");
            return;
        }
        const velo_lang_type_t *bt =
            fa == NULL
                ? cy->type
                : (cy->npath == 0 && cy->root_type == NULL ? fa->a->rtype
                                                           : cy->root_type);
        int slot = local_get_kind(co, cy->name, cy->len, type_slot_kind(bt));
        if (slot < 0 && fa == NULL) {
            /* An edge ahead of the binding's first write in source order (a
             * `break` above it) defines its row here: frames start zeroed
             * (frame_block_init), so a pass that has not written it carries
             * NULL and the rewind keeps nothing. */
            slot = local_define(co, cy->name, cy->len, cy->type);
            if (slot < 0) {
                return; /* out of memory: co->failed is set */
            }
        }
        if (slot < 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, co->loops[li].node,
                    "internal: a carried binding has no local slot");
            return;
        }
        if (fa == NULL) {
            emit(co, VELO_OP_SCOPE_CARRY, slot);
            continue;
        }
        st[k] = cy->npath == 0 ? slot
                               : local_temp(co, cy->path[cy->npath - 1]->rtype);
        tmp[k] = local_temp(co, cy->type);
        if (st[k] < 0 || tmp[k] < 0) {
            return; /* out of memory: co->failed is set */
        }
        if (cy->npath > 0) {
            emit_carried_owner(co, cy, slot, st[k]);
        }
        emit(co, VELO_OP_LOAD, st[k]);
        emit_dup_not_none(co);
        int none = emit_jump_if_false(co, 0);
        emit(co, VELO_OP_GET_FIELD, field_arg(co, fa, fa->aux, fa->rtype));
        int done = emit(co, VELO_OP_JUMP, 0);
        patch_jump(co, none);
        /* no owner: the temporary holds an empty str, carried like the
         * field would be so it never names freed memory (every path writes
         * it), and nothing is stored back */
        emit(co, VELO_OP_POP, 0);
        int lit = add_str_lit(co, "", 0);
        if (lit < 0) {
            return; /* out of memory: co->failed is set */
        }
        emit(co, VELO_OP_MAKE_STRING, lit);
        patch_jump(co, done);
        emit(co, VELO_OP_STORE, tmp[k]);
        emit(co, VELO_OP_SCOPE_CARRY, tmp[k]);
    }
    emit(co, VELO_OP_SCOPE_REWIND, scope_slot(co, li));
    for (uint32_t k = 0; k < n; k++) {
        const velo_ast_node_t *fa = pl->carries.at[k].field;
        if (fa != NULL) {
            emit(co, VELO_OP_LOAD, st[k]);
            emit_dup_not_none(co);
            int none = emit_jump_if_false(co, 0);
            emit(co, VELO_OP_LOAD, tmp[k]);
            emit(co, VELO_OP_SET_FIELD, field_arg(co, fa, fa->aux, fa->rtype));
            int done = emit(co, VELO_OP_JUMP, 0);
            patch_jump(co, none);
            emit(co, VELO_OP_POP, 0);
            patch_jump(co, done);
        }
    }
}

/* One rewind per eligible level @p li — the fall-through tail and every
 * break/continue edge that leaves or re-enters that level. */
void
emit_scope_rewind(compiler_t *co, int li)
{
    if (co->loops[li].rewinds) {
        emit_carried_rewind(co, li);
    }
}

/* Discard loop level @p lvl's operand-stack residue when @p pop (a
 * `continue` to its own target keeps it). The last slot of a `for` header's
 * own range is the range itself: POP_RANGE frees it. */
static void
emit_loop_residue_pops(compiler_t *co, int lvl, bool pop)
{
    int n = pop ? co->loops[lvl].pop_on_break : 0;
    for (int p = 0; p < n; p++) {
        bool last = p == n - 1;
        emit(co,
             last && co->loops[lvl].range_owned ? VELO_OP_POP_RANGE
                                                : VELO_OP_POP,
             0);
    }
}

/* GEN_FREE's operand: the exit edge @p x's `free why=`,
 * from the one table both backends read (velo_gen_trace_why_of_exit). */
static int
gen_free_why(const velo_lang_exit_t *x)
{
    return velo_gen_trace_why_of_exit((int)x->kind);
}

/* Emit loop level @p lvl's GEN_FREE on exit @p x -- closing the abandoned
 * instance first when @p close (the plan's GEN_CLOSE) --
 * with the S0 recorder's notes in the plan's order. The instance is TOS. */
static void
emit_gen_free(compiler_t *co, const velo_lang_exit_t *x, int lvl, bool close)
{
    if (close) {
        VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                                VELO_LANG_EXIT_OB_GEN_CLOSE,
                                co->loops[lvl].node, (uint32_t)lvl);
    }
    VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                            VELO_LANG_EXIT_OB_GEN_FREE, co->loops[lvl].node,
                            (uint32_t)lvl);
    /* A fault in a close-time defer owes what the plan says this edge has
     * left (exit_plan.h's fault_next). */
    int32_t saved_fault = co->fault_cur;
    if (close && x != NULL) {
        for (uint32_t k = 0; k < x->count; k++) {
            const velo_lang_exit_ob_t *ob = &co->xplan->obs[x->first + k];
            if (ob->kind == VELO_LANG_EXIT_OB_GEN_CLOSE &&
                ob->node == co->loops[lvl].node) {
                fault_note(co, fault_next_of(co, ob));
                break;
            }
        }
    }
    emit(co, VELO_OP_GEN_FREE,
         gen_free_why(x) | (close ? VELO_GEN_FREE_CLOSE : 0));
    if (close) {
        fault_note(co, saved_fault);
    }
}

/* The outermost open loop level whose `for` header owns its range, or -1. */
static int
outermost_range_owned(const compiler_t *co)
{
    for (int lvl = 0; lvl < co->n_loops; lvl++) {
        if (co->loops[lvl].range_owned) {
            return lvl;
        }
    }
    return -1;
}

/* Retention class (b): a `return` / `fail` statement leaves
 * every enclosing loop of this frame for good, and a lazy generator loop's
 * instance would otherwise stay linked in the minting vm_state's gens pool
 * until TASK end (a frame return discards the operand stack, not the husk).
 * Run, innermost first, the same per-level structural cleanup a `break` to
 * the outermost lazy or range-owned level runs (GEN_FREE for a lazy level, the
 * POPs of an indexed one) — BEFORE the statement's value is compiled, so the
 * cleanup pops exactly the loop residue a break at this point would (a
 * statement position holds no other operand-stack residue — the break edge
 * relies on the same invariant). No rewind: a frame-ending edge frees nothing
 * (§2.2). Emits nothing when no enclosing loop of this frame is a lazy pull or
 * a `for` over its own `range(...)` (whose range the POPs free), so every other
 * program's bytecode is unchanged. WHICH levels are lazy is the exit plan's
 * GEN_FREE list for the edge @p x, checked level by level against the loop's
 * own lowering (gen_on_break). */
void
emit_return_gen_frees(compiler_t *co, const velo_lang_exit_t *x)
{
    if (x == NULL) {
        return;
    }
    /* The plan lists the edge's GEN_FREEs first, innermost first; the
     * outermost lazy level is the last one's. */
    uint32_t ngf = 0;
    while (ngf < x->count && ob_is_gen_end(co, x, ngf)) {
        ngf++;
    }
    if (co->n_loops < 0 || co->n_loops > VELO_LANG_MAX_LOOP_DEPTH) {
        return; /* a nesting the loop compiler already refused */
    }
    int lowest = co->n_loops;
    if (ngf > 0) {
        lowest = loop_level_of(co, co->xplan->obs[x->first + ngf - 1].node);
        if (lowest < 0) {
            plan_loop_agrees(co, x->node, true, false);
            return;
        }
    }
    /* A `for` header's own range is freed on the way out too: pop down to
     * the outermost such level. */
    int owned = outermost_range_owned(co);
    if (owned >= 0 && owned < lowest) {
        lowest = owned;
    }
    uint32_t k = 0;
    for (int lvl = co->n_loops - 1; lvl >= 0 && !co->failed; lvl--) {
        bool close = false;
        bool gf = lvl >= lowest && take_gen_free(co, x, &k, lvl, &close);
        if (!plan_loop_agrees(co, x->node, gf, co->loops[lvl].gen_on_break)) {
            return;
        }
        if (lvl < lowest) {
            continue;
        }
        if (gf) {
            emit_gen_free(co, x, lvl, close);
        }
        emit_loop_residue_pops(co, lvl, true);
    }
    plan_loop_agrees(co, x->node, k == ngf, true);
}

/* A `!` edge @p x leaves the frame like a `return`, so it frees
 * every lazy level's instance (the plan's GEN_FREE list, innermost first,
 * checked level by level against the loop's own lowering) — but from
 * mid-expression, where the handle is buried under the expression's
 * operands: each level's GEN_FREE LOADs the copy its GEN_MAKE kept
 * (gen_slot). Stack-neutral (LOAD then GEN_FREE's pop); emitted after the
 * error value is taken and before the chain, the plan's order. A `!` edge
 * does not free a header's own range: the handle-style LOAD does not apply
 * to a stack-only iterator, so that range waits for the pool's rewind. */
void
emit_propagate_gen_frees(compiler_t *co, const velo_lang_exit_t *x)
{
    if (x == NULL) {
        return;
    }
    uint32_t k = 0;
    for (int lvl = co->n_loops - 1; lvl >= 0 && !co->failed; lvl--) {
        bool close = false;
        bool gf = take_gen_free(co, x, &k, lvl, &close);
        if (!plan_loop_agrees(co, x->node, gf, co->loops[lvl].gen_on_break) ||
            !plan_loop_agrees(co, x->node, gf, co->loops[lvl].gen_slot >= 0)) {
            return;
        }
        if (gf) {
            emit(co, VELO_OP_LOAD, co->loops[lvl].gen_slot);
            emit_gen_free(co, x, lvl, close);
        }
    }
    uint32_t ngf = 0;
    while (ngf < x->count && ob_is_gen_end(co, x, ngf)) {
        ngf++;
    }
    plan_loop_agrees(co, x->node, k == ngf, true);
}

/* The loop-structural tail of a break/continue edge @p x (@p esc) to the
 * target level @p li, after its defers and joins, then its jump.
 *
 * What is genuinely loop-structural, and needs one entry per intervening
 * level, is each level's own OPERAND-STACK residue: the lazy generator
 * handle a for-generator loop leaves live (gen_on_break), or the [iterable,
 * idx] pair a for-array loop leaves (pop_on_break) — state the exit plan's
 * chain knows nothing about, at a distinct stack position per nesting
 * level. Every level strictly between here and the target is being left FOR
 * GOOD, never re-entered, so it runs its own BREAK-shaped cleanup whether
 * the statement is `break` or `continue` (DEC-63-3's continue-exemption
 * belongs to the TARGET level alone). Walked innermost first, matching the
 * runtime stack's own top-to-bottom order.
 *
 * The GEN_FREE and REWIND of each level are the exit plan's,
 * checked against the level's own lowering (gen_on_break, rewinds,
 * instance); the POPs are this compiler's.
 *
 * DEC-63-5's aside asked whether a crossed `coop` level's tick should be
 * charged here, since control never returns to its back-edge. Censused and
 * found NOT to apply — see the `is_coop` field's doc comment: no
 * VELO_OP_COOP_TICK is emitted for it. */
void
emit_break_structure(compiler_t *co, const velo_lang_exit_t *x,
                     const velo_ast_node_t *esc, int li)
{
    uint32_t k = 0;
    while (k < x->count && !ob_is_gen_end(co, x, k) &&
           co->xplan->obs[x->first + k].kind != VELO_LANG_EXIT_OB_REWIND) {
        k++; /* past the chain emit_exit_obs ran */
    }
    for (int lvl = co->n_loops - 1; lvl > li && !co->failed; lvl--) {
        bool close = false;
        bool gf = take_gen_free(co, x, &k, lvl, &close);
        if (!plan_loop_agrees(co, esc, gf, co->loops[lvl].gen_on_break)) {
            return;
        }
        if (gf) {
            emit_gen_free(co, x, lvl, close);
        }
        emit_loop_residue_pops(co, lvl, true);
        /* a level left for good ends its pass here — after
         * every defer and Domain join of the edge — and, S4, a lazy level's
         * instance ends with it (after its GEN_FREE). */
        bool rw = take_structural(co, x, &k, VELO_LANG_EXIT_OB_REWIND, lvl);
        if (!plan_loop_agrees(co, esc, rw,
                              co->loops[lvl].rewinds ||
                                  co->loops[lvl].instance)) {
            return;
        }
        if (rw) {
            VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                                    VELO_LANG_EXIT_OB_REWIND,
                                    co->loops[lvl].node, (uint32_t)lvl);
            emit_carried_rewind(co, lvl); /* an ITERATION or INSTANCE scope */
        }
    }
    if (co->failed) {
        return;
    }
    bool brk = esc->kind == VELO_AST_BREAK;
    /* The TARGET: a `continue` reuses its iteration state, so neither the
     * GEN_FREE nor the POPs run for it; it re-enters BELOW the loop's mark
     * (its top holds no rewind), so its pass ends here. A `break` frees and
     * pops, and its last pass ends here too. */
    bool close = false;
    bool gf = brk && take_gen_free(co, x, &k, li, &close);
    if (!plan_loop_agrees(co, esc, gf, brk && co->loops[li].gen_on_break)) {
        return;
    }
    if (gf) {
        emit_gen_free(co, x, li, close);
    }
    emit_loop_residue_pops(co, li, brk);
    bool rw = take_structural(co, x, &k, VELO_LANG_EXIT_OB_REWIND, li);
    if (!plan_loop_agrees(co, esc, rw, co->loops[li].rewinds) ||
        !plan_loop_agrees(co, esc, k == x->count, true)) {
        return;
    }
    if (rw) {
        VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, co->exit_rec_key,
                                VELO_LANG_EXIT_OB_REWIND, co->loops[li].node,
                                (uint32_t)li);
        emit_carried_rewind(co, li);
    }
    if (!brk) {
        emit(co, VELO_OP_JUMP, co->loops[li].continue_target);
        return;
    }
    int j = emit(co, VELO_OP_JUMP, co->loops[li].break_chain);
    co->loops[li].break_chain = j;
}

/* Called right before a loop's top label, once its iterable (an OUTER value)
 * is evaluated: decide the NEXT loops[] level's eligibility and emit its mark.
 * Resets the reused loops[] entry's flag either way. */
void
begin_loop_scope(compiler_t *co, const velo_ast_node_t *loop)
{
    if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
        return; /* the arm reports "loops nested too deep" */
    }
    co->loops[co->n_loops].rewinds = false;
    co->loops[co->n_loops].instance = false;
    const velo_lang_exit_loop_t *pl = plan_loop(co, loop);
    if (pl != NULL && pl->rewinds) {
        emit_scope_mark(co, co->n_loops);
    }
}

/* THE FAULT PLAN'S ROW for @p node: a statement, a head or
 * a lambda this compiler is lowering. Every one was reported by the plan's
 * walk; a missing row is a loud internal error, never a silently wrong (or
 * silently absent) position. */
const velo_lang_fault_site_t *
plan_site(compiler_t *co, const velo_ast_node_t *node)
{
    const velo_lang_fault_site_t *s =
        velo_lang_fault_plan_find(co->fplan, node);
    if (s == NULL && !co->failed) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: the fault plan has no row for this node");
    }
    return s;
}

/* THE CANCEL LANDINGS (docs/defer-on-cancel-design.md
 * §4.5): after the body's HALT, one LANDING per obligation some keyed park's
 * chain reaches — a defer's body, compiled by the same compile_block every
 * exit edge inlines it through, or (S3) a Domain scope's `CANCEL_JOIN
 * <depth>` — then a JUMP to the obligation that runs next (its `prev`), the
 * last one to the chain END: one `CANCEL_END`, compiled first, which pops
 * the frame and hands control back to the cancel driver, so a caller
 * frame's chain runs after its callee frames' (S4 — the HALT the S2/S3
 * chains ended on would have RESUMED a caller frame past its call).
 * Emitted in ASCENDING obligation order, so every `prev` (always a lower
 * index) already has its address and no jump needs patching. Then the
 * parks' notes become the chunk's cancel_heads.
 *
 * A landing is compiled in an EMPTY compile context: no defer is armed in
 * it, no loop or Domain encloses it — it runs once the task has stopped
 * being anywhere in its body (a CANCEL_JOIN names its scope by depth, not
 * through the compiler's Domain stack). errdefer bodies included
 * (DEC-DC-3 (b)). */
void
compile_cancel_landings(compiler_t *co, int halt_at)
{
    const velo_lang_cancel_plan_t *plan = co->cplan;
    if ((co->ncnotes == 0 && co->nfnotes == 0) || halt_at < 0) {
        return;
    }
    /* calloc: every live head is assigned below before it is read. */
    uint32_t *landing =
        calloc(plan->n_obs > 0 ? plan->n_obs : 1, sizeof *landing);
    bool *live = calloc(plan->n_obs > 0 ? plan->n_obs : 1, sizeof *live);
    if (landing == NULL || live == NULL) {
        free(landing);
        free(live);
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return;
    }
    bool any = false;
    for (size_t i = 0; i < co->ncnotes; i++) {
        for (int32_t at = co->cnotes[i].head; at >= 0 && !live[at];
             at = plan->obs[at].prev) {
            live[at] = true;
            any = true;
        }
    }
    /* The fault heads' chains too (§10): a fault runs the same landings. */
    for (size_t i = 0; i < co->nfnotes; i++) {
        for (int32_t at = co->fnotes[i].ob; at >= 0 && !live[at];
             at = plan->obs[at].prev) {
            live[at] = true;
            any = true;
        }
    }
    /* An obligation inside a live defer's body (a transaction, a `with`, a
     * nested defer) is a head the LANDING copy of that body notes while the
     * landings compile, after this census: its chain gets a landing too.
     * Descending, since a body's obligations precede its defer's. */
    for (size_t i = plan->n_obs; i-- > 0;) {
        const velo_ast_node_t *d = plan->obs[i].in_defer;
        int32_t at_defer =
            d != NULL ? velo_lang_cancel_plan_ob_of(plan, d) : -1;
        if (at_defer < 0 || !live[at_defer]) {
            continue;
        }
        for (int32_t at = (int32_t)i; at >= 0 && !live[at];
             at = plan->obs[at].prev) {
            live[at] = true;
        }
    }
    int saved_defers = co->n_defers;
    int saved_loops = co->n_loops;
    int saved_domains = co->n_domains;
    int saved_defer_loops = co->defer_emit_n_loops;
    co->n_defers = 0;
    co->n_loops = 0;
    co->n_domains = 0;
    co->defer_emit_n_loops = 0; /* a break/continue may not leave the body */
    co->in_landing = true;
    int32_t saved_fault = co->fault_cur;
    bool saved_forced = co->fault_forced;
    co->fault_cur = -1;
    co->fault_forced = false;
    /* Only a chunk with a landing needs an end: one whose every park owes
     * nothing keeps its pre-S4 bytecode. */
    int end_at = any ? emit(co, VELO_OP_CANCEL_END, 0) : -1;
    for (size_t i = 0; i < plan->n_obs && !co->failed; i++) {
        if (!live[i]) {
            continue;
        }
        landing[i] = (uint32_t)co->chunk->count;
        /* A fault in a landing — a secondary fault while a FAULT runs the
         * chain — continues with the obligation after it (DEC-99-2). */
        fault_note(co, plan->obs[i].prev);
        co->fault_cur = plan->obs[i].prev;
        if (plan->obs[i].kind == VELO_LANG_CANCEL_OB_SCOPE_JOIN) {
            /* a scope's CANCEL-JOIN — drain/park until its
             * (already signalled) children settle, then close it. The plan's
             * scope depth is this frame's scope index. */
            emit(co, VELO_OP_CANCEL_JOIN, (int32_t)plan->obs[i].scope);
        } else if (plan->obs[i].kind == VELO_LANG_CANCEL_OB_TXN_ABORT) {
            /* a fault inside a transaction body: discard the attempt (and
             * its gate) before anything armed outside runs. */
            emit(co, VELO_OP_TXN_ABORT, 0);
        } else {
            compile_block(co, plan->obs[i].node->b);
        }
        int32_t prev = plan->obs[i].prev;
        emit(co, VELO_OP_JUMP, prev >= 0 ? (int32_t)landing[prev] : end_at);
    }
    fault_note(co, -1); /* nothing after the landings owes a chain */
    co->in_landing = false;
    co->fault_cur = saved_fault;
    co->fault_forced = saved_forced;
    co->n_defers = saved_defers;
    co->n_loops = saved_loops;
    co->n_domains = saved_domains;
    co->defer_emit_n_loops = saved_defer_loops;
    if (!co->failed && co->nfnotes > 0) {
        velo_cancel_head_t *rows = malloc(co->nfnotes * sizeof *rows);
        if (rows == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        } else {
            for (size_t i = 0; i < co->nfnotes; i++) {
                int32_t h = co->fnotes[i].ob;
                if (h >= 0 && !live[h]) {
                    /* A head noted inside the landings whose chain got no
                     * landing: running it would resume the chunk at pc 0.
                     * (Heads noted in the generator close landings, emitted
                     * after this table, are never rows: a close landing's
                     * fault runs no chain.) */
                    co_fail(co, VELO_ERROR_LANG_RUNTIME, NULL,
                            "internal: a fault head has no landing");
                    break;
                }
                rows[i].resume_pc = co->fnotes[i].pc;
                rows[i].landing_pc = h >= 0 ? landing[h] : VELO_CANCEL_HEAD_END;
            }
            if (co->failed) {
                free(rows);
            } else {
                co->chunk->fault_heads = rows;
                co->chunk->nfault_heads = co->nfnotes;
            }
        }
    }
    if (!co->failed && co->ncnotes > 0) {
        velo_cancel_head_t *rows = malloc(co->ncnotes * sizeof *rows);
        if (rows == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        } else {
            for (size_t i = 0; i < co->ncnotes; i++) {
                int32_t h = co->cnotes[i].head;
                rows[i].resume_pc = co->cnotes[i].resume_pc;
                rows[i].landing_pc = h >= 0 ? landing[h] : VELO_CANCEL_HEAD_END;
            }
            co->chunk->cancel_heads = rows;
            co->chunk->ncancel_heads = co->ncnotes;
        }
    }
    free(landing);
    free(live);
}

/* THE CLOSE LANDINGS of a generator chunk (DEC-568-1 (b)):
 * after the body's HALT, one landing per GEN_YIELD whose CLOSE row (the gen
 * plan's, gen_plan.h) holds a defer -- the row's DEFER / ERRDEFER bodies in
 * the row's order, compiled by the same compile_block every exit edge
 * inlines them through and in the cancel landings' EMPTY context, then a
 * CANCEL_END -- keyed in the chunk's cancel_heads on the yield's resume pc
 * (a yield with nothing armed keys VELO_CANCEL_HEAD_END). The VM's
 * gen_release runs them through the cancel-chain cursor (lang_vm_cchain_run)
 * when it abandons an instance suspended there; the row's INNER entries are
 * the instance's own live delegation instances, which gen_close closes from
 * the sub-VM's gens pool first (not bytecode). A generator never parks, so
 * its cancel plan keys no cancel head and the table is this landing set's
 * alone; emitted after the cancel landings' last fault row (nothing owed), a
 * fault inside one runs no chain (the close's fault wins, gen_close). Unlike
 * a cancel chain's shared landings each point's run is compiled in full: a
 * defer body is inlined at every exit edge anyway. */
void
compile_gen_close_landings(compiler_t *co)
{
    const velo_lang_gen_plan_t *gp = co->gplan;
    if (co->ngyields == 0 || co->failed) {
        return;
    }
    if (co->ngyields != gp->n_points) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, co->task_decl,
                "internal: the generator emitted a different number of "
                "yields than its plan's resume points");
        return;
    }
    velo_cancel_head_t *rows = malloc(co->ngyields * sizeof *rows);
    if (rows == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return;
    }
    int saved_defers = co->n_defers;
    int saved_loops = co->n_loops;
    int saved_domains = co->n_domains;
    int saved_defer_loops = co->defer_emit_n_loops;
    co->n_defers = 0;
    co->n_loops = 0;
    co->n_domains = 0;
    co->defer_emit_n_loops = 0; /* a break/continue may not leave the body */
    co->in_landing = true;
    for (size_t i = 0; i < co->ngyields && !co->failed; i++) {
        const velo_lang_gen_point_t *pt =
            velo_lang_gen_plan_point(gp, co->gyields[i].node);
        if (pt == NULL || pt->ordinal != i + 1) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, co->gyields[i].node,
                    "internal: a GEN_YIELD is not its plan's resume point");
            break;
        }
        rows[i].resume_pc = co->gyields[i].resume_pc;
        rows[i].landing_pc = VELO_CANCEL_HEAD_END;
        for (uint32_t k = 0; k < pt->nclose && !co->failed; k++) {
            const velo_lang_gen_close_t *c = &gp->close[pt->close_first + k];
            if (c->kind == VELO_LANG_GEN_CLOSE_INNER) {
                continue; /* gen_close's pool walk (vm.c), before these */
            }
            if (rows[i].landing_pc == VELO_CANCEL_HEAD_END) {
                rows[i].landing_pc = (uint32_t)co->chunk->count;
            }
            compile_block(co, c->node->b);
        }
        if (rows[i].landing_pc != VELO_CANCEL_HEAD_END) {
            emit(co, VELO_OP_CANCEL_END, 0);
        }
    }
    co->in_landing = false;
    co->n_defers = saved_defers;
    co->n_loops = saved_loops;
    co->n_domains = saved_domains;
    co->defer_emit_n_loops = saved_defer_loops;
    if (co->failed) {
        free(rows);
        return;
    }
    co->chunk->cancel_heads = rows;
    co->chunk->ncancel_heads = co->ngyields;
}
