/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_loop.c
 * @brief C backend async walker: the resumable loops.
 *
 * The goto machines of the resumable loops emit_async_branch hands a
 * park-bearing loop to: the indexed and range `coop for` (coop_for_len_field,
 * the range stop and step, emit_coop_cond), the channel and file `for`, the
 * lazy-generator `for` and emit_async_loop itself (`for` / `while` / `coop`).
 * The statement walker is codegen_async_branch.c; the seam is
 * codegen_async_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (label suffixes) */
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/exit_plan.h" /* the exit plan's entries */
#include "velo/lang/gen_plan.h"  /* the S1 recorder's SITE note */
#include "velo/lang/gen_trace.h" /* --trace-gen's mint mode */
#include "velo/lang/mangle.h"    /* VELO_MANGLE_FOR_TEMP_STOP */

/* @ref coop_for_iter_ctype_ok. The C field an indexed `coop for`/lazy
 * generator for-in compares its persisted index against: a list/set/string/
 * dict's `velo__len`, or a rank-1 Array/Tensor's axis-0 extent
 * `velo__shape[0]` — `len()`'s own ARRAY rule (codegen.c), NOT `velo__count`
 * (the whole block's element total, which only agrees with axis 0 at rank 1
 * and this predicate never admits a higher rank anyway). ONE spelling so
 * emit_coop_cond's pre-guard/back-edge and the lazy generator's step-fn
 * emitter cannot name two different lengths for the same ctype. */
const char *
coop_for_len_field(cg_ctype_t ct)
{
    return ct == CT_ARRAY ? "velo__shape[0]" : "velo__len";
}

/* The range loop's STOP operand: a computed stop is read from its
 * once-evaluated persisted temp (filled at setup); a literal/bare-name stop
 * is re-read inline. Read by the pre-guard / head (emit_coop_cond) and the
 * back-edge test (emit_range_resumable_next). */
static cx_node_t *
lower_range_stop(cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                 const velo_ast_node_t *stop_e)
{
    if (range_resumable_computed_stop(cg, mod, st) != NULL) {
        char stop[CG_FOR_TEMP_NAME_MAX];
        coop_for_temp_name(st, VELO_MANGLE_FOR_TEMP_STOP, stop, sizeof stop);
        /* cx_textf copies; cx_text would BORROW this stack buffer
         * (dangles). */
        return cx_textf(cg, "%s", stop);
    }
    return lower_native_expr(cg, mod, stop_e);
}

/* The range loop's STEP operand: a step only the run knows is read from its
 * once-evaluated persisted temp (range_resumable_computed_step); a literal
 * step is written inline, an absent one is 1. */
static cx_node_t *
lower_range_step(cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                 const velo_ast_node_t *step_e)
{
    if (range_resumable_computed_step(cg, mod, st) != NULL) {
        char step[CG_FOR_TEMP_NAME_MAX];
        coop_for_temp_name(st, VELO_MANGLE_FOR_TEMP_STEP, step, sizeof step);
        return cx_textf(cg, "%s", step);
    }
    return step_e != NULL ? lower_native_expr(cg, mod, step_e)
                          : cx_text(cg, "1");
}

/* `if faulted { stamp the statement's site; goto <task><suffix>; }` after a
 * range loop's once-evaluated setup (its stop / step temps): the latch skip
 * plus the position, which nothing else on that edge records. The site is
 * first-wins, so a fault that stamped its own keeps it. */
static void
emit_range_setup_fault_skip(cg_t *cg, cx_node_t *fn,
                            const velo_ast_node_t *task, const char *suffix)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    if (cg->cur_fault_site > 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "    velo_cgsite(%d);\n", cg->cur_fault_site));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    if (task != NULL) {
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    }
    cx_push(cg, fn, cx_textf(cg, "%s;\n", suffix));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* @ref emit_range_resumable_head (codegen_async_internal.h). */
void
emit_range_resumable_head(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *rng,
                          cx_node_t *v, cx_node_t *stop, cx_node_t *step)
{
    int sign = range_step_literal_sign(rng);
    if (sign == 0) {
        cx_push(cg, fn, cx_text(cg, "velo_lang_irange_len("));
        cx_push(cg, fn, v);
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, stop);
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, step);
        cx_push(cg, fn, cx_text(cg, ") > 0"));
        return;
    }
    cx_push(cg, fn, v);
    cx_push(cg, fn, cx_text(cg, sign > 0 ? " < " : " > "));
    cx_push(cg, fn, stop);
}

/* @ref emit_range_resumable_next (codegen_async_internal.h). */
void
emit_range_resumable_next(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *rng,
                          cx_node_t *v, cx_node_t *stop, cx_node_t *step)
{
    int sign = range_step_literal_sign(rng);
    if (sign == 0) {
        cx_push(cg, fn, cx_text(cg, "velo_lang_irange_len("));
        cx_push(cg, fn, v);
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, stop);
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, step);
        cx_push(cg, fn, cx_text(cg, ") > 1"));
        return;
    }
    cx_push(cg, fn, cx_text(cg, "(uint64_t)("));
    cx_push(cg, fn, sign > 0 ? stop : v);
    cx_push(cg, fn, cx_text(cg, ") - (uint64_t)("));
    cx_push(cg, fn, sign > 0 ? v : stop);
    cx_push(cg, fn,
            cx_text(cg, sign > 0 ? ") > (uint64_t)("
                                 : ") > (uint64_t)0 - (uint64_t)("));
    cx_push(cg, fn, step);
    cx_push(cg, fn, cx_text(cg, ")"));
}

/* A resumable `for`'s loop variable: the FRAME MEMBER its own
 * binding (the FOR node) lives in -- the one per-occurrence spelling every
 * frame write takes (cg_frame_bind_spelling), so a loop variable whose name
 * the task also binds at another type writes and tests the member of ITS
 * identity, never the bare first-type one. Every loop-variable site of the
 * resumable range / indexed loop reads it: the init, the element bind, the
 * head test, the back-edge test and the advance. */
static cx_node_t *
async_loop_var(cg_t *cg, const velo_ast_node_t *st)
{
    return cg_frame_bind_spelling(cg, st, st->text, st->text_len);
}

/* Emit a coop loop's continue condition, evaluated at the pre-guard AND the
 * back-edge: a range `coop for` tests the persisted loop var against the stop
 * in the step's direction (emit_range_resumable_head); an
 * indexed (list/string/set/dict/Array) `coop for` compares the synthetic
 * persisted index against the re-read iterable's length
 * `<idx> < (<iter>)->{velo__len,velo__shape[0]}` (coop_for_len_field); a `coop
 * while` lowers its bool condition. All bounds are side-effect-free (gated).
 */
static void
emit_coop_cond(cg_t *cg, cx_node_t *fn, uint16_t mod,
               const velo_ast_node_t *task, const velo_ast_node_t *st,
               bool is_for, const velo_ast_node_t *cond,
               const velo_ast_node_t *stop_e)
{
    if (is_for && coop_for_iter_ctype_ok(ctype_of(st->b))) {
        char idx[CG_FOR_TEMP_NAME_MAX];
        /* Return discarded: the buffer is sized so truncation is unreachable
         * (see coop_for_index_name); collect_resumable_loop_temps guards it
         * defensively. */
        coop_for_index_name(st, idx, sizeof idx);
        if (cg_iter_changed_fault(ctype_of(st->b)) != NULL) {
            /* a Dict / Set step: the entry version emit_async_loop read */
            char ver[CG_FOR_TEMP_NAME_MAX];
            int m = snprintf(ver, sizeof ver, "velo__t->");
            (void)lazy_for_field_name(task, st, "ver", ver + m,
                                      sizeof ver - (size_t)m);
            cx_push(cg, fn,
                    lower_iter_step_check(
                        cg, mod, st, lower_for_iter_read(cg, mod, task, st),
                        cx_intern(cg, ver, (uint32_t)strlen(ver))));
        }
        cx_push(cg, fn, cx_textf(cg, "%s < (", idx));
        cx_push(cg, fn, lower_for_iter_read(cg, mod, task, st));
        cx_push(cg, fn,
                cx_textf(cg, ")->%s", coop_for_len_field(ctype_of(st->b))));
    } else if (is_for) {
        const velo_ast_node_t *step_e =
            st->b->items.count == 3 ? st->b->items.items[2] : NULL;
        emit_range_resumable_head(cg, fn, st->b, async_loop_var(cg, st),
                                  lower_range_stop(cg, mod, st, stop_e),
                                  lower_range_step(cg, mod, st, step_e));
    } else {
        cx_push(cg, fn, lower_native_head_cond(cg, mod, cond));
    }
}

/* A coop loop's per-pass budget check: charge a reduction and, when the
 * slice is spent, persist the locals and yield with the loop's resume state
 * @p lid (a resume lands at the loop top). Read by the range / indexed path of
 * emit_async_loop and by emit_async_chan_for. */
static void
emit_coop_yield(cg_t *cg, cx_node_t *fn, const local_set_t *all, int lid)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo_coop_tick(&velo__coop)) {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", lid));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo__self->sched_state = "
                        "VELO_TASK_STATUS_YIELD;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "return VELO_TASK_STATUS_YIELD;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* `for x in ch:` over a channel as a resumable loop (PLAIN, or @p coop with
 * a per-pass budget yield, resume state its top): the
 * loop head is a recv park (emit_async_recv_park_into, the loop var as its
 * destination) whose closed-and-drained edge jumps to the done label instead
 * of faulting -- the VM's CHAN_FOR_NEXT false edge. Everything else is
 * emit_async_loop's path: a plain loop's structural `_loop%d_*` labels (the
 * resume state belongs to the head's own park), a coop loop's `_s%d_*` labels
 * with its own top state (the head bail covers a faulted resume), the iteration
 * scope's marks and rewind, and the exit plan's break/continue through the
 * body's loop_ctx. No range/index setup and no pre-guard: nothing is read
 * until the first recv, and a faulted task leaves through the latch skip. */
static void
emit_async_chan_for(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task, const velo_ast_node_t *st,
                    bool coop, const local_set_t *all, int *state, int *if_seq,
                    const loop_ctx_t *lctx)
{
    const velo_ast_node_t *body = st->c;
    int lid;
    if (coop) {
        /* the loop's resume state, numbered before the head's own park and
         * the body's (the plan's order, cp_loop) */
        cg_resume_state(cg, state, body, -1);
        lid = *state;
        cg_cancel_note(cg, lid, body, -1);
    } else {
        lid = (*if_seq)++;
    }
    const char *fmt_top = coop ? "_s%d_label:;\n" : "_loop%d_top:;\n";
    const char *fmt_top_goto = coop ? "_s%d_label;\n" : "_loop%d_top;\n";
    const char *fmt_done = coop ? "_s%d_done:;\n" : "_loop%d_done:;\n";
    char brk[24];
    char cont[24];
    snprintf(brk, sizeof brk, coop ? "_s%d_done" : "_loop%d_done", lid);
    snprintf(cont, sizeof cont, coop ? "_s%d_cont" : "_loop%d_cont", lid);
    (void)cg_plan_loop(cg, task, st);
    unsigned rewind = cg_loop_rewinds(cg, task, st, cg->async_scope_pools);
    char amark[48];
    char fmark[48];
    char rmark[48];
    if (rewind != 0) {
        int ord = cg_scope_loop_ordinal(task, st);
        snprintf(amark, sizeof amark, "velo__t->velo__scope%d_amark", ord);
        snprintf(fmark, sizeof fmark, "velo__t->velo__scope%d_fmark", ord);
        snprintf(rmark, sizeof rmark, "velo__t->velo__scope%d_rmark", ord);
    }
    loop_ctx_t body_ctx = {
        .parent = lctx,
        .brk = brk,
        .cont = cont,
        .domain_depth = cg->n_domain_marks,
        .node = st,
        .lazy = false,
        .is_coop = coop,
        .rewind = rewind,
        .amark = rewind != 0 ? amark : NULL,
        .fmark = rewind != 0 ? fmark : NULL,
        .rmark = rewind != 0 ? rmark : NULL,
    };
    bool need_cont =
        subtree_targets_this_continue(body, st->label, st->label_len);
    /* A faulted task does not enter the loop (emit_async_loop's rule). */
    emit_latch_skip_to(cg, fn, task, brk);
    if ((rewind & CG_SCOPE_REWIND_ARENA) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_arena_mark(velo__arena);\n"
                         "%s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark, amark));
    }
    if ((rewind & CG_SCOPE_REWIND_FUTURES) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "%s = velo__t->velo__futures.count;\n", fmark));
    }
    if ((rewind & CG_SCOPE_REWIND_REGIONS) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_lang_region_pool_mark(velo__regions);\n",
                         rmark));
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_top, lid));
    emit_async_recv_park_into(cg, fn, mod, task, /*cond=*/NULL, st, st,
                              /*body=*/NULL, /*dest=*/NULL, st->text,
                              st->text_len, " = ", /*discard=*/false, all,
                              state, brk);
    emit_async_branch(cg, fn, mod, task, body, all, state, if_seq, &body_ctx);
    if (need_cont) {
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn,
                cx_textf(cg, coop ? "_s%d_cont:\n" : "_loop%d_cont:\n", lid));
    }
    cx_push(cg, fn,
            lower_scope_rewind(cg, rewind, body_ctx.amark, body_ctx.fmark,
                               body_ctx.rmark, body_ctx.node));
    if (coop) {
        emit_coop_yield(cg, fn, all, lid);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_top_goto, lid));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_done, lid));
}

/* `for line in f` as a plain resumable loop. The File's own cursor is the
 * state, so nothing but the marks persists. Under the pipe latch the head fills
 * first, a File read's park (emit_async_io_park); otherwise only the body parks
 * and the head reads as the sync loop does. velo_cg_for_file_done tells a blank
 * line from the end of the file, and it faults a read error. */
static void
emit_async_file_for(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task, const velo_ast_node_t *st,
                    const local_set_t *all, int *state, int *if_seq,
                    const loop_ctx_t *lctx)
{
    const velo_ast_node_t *body = st->c;
    int lid = (*if_seq)++;
    char brk[24];
    char cont[24];
    snprintf(brk, sizeof brk, "_loop%d_done", lid);
    snprintf(cont, sizeof cont, "_loop%d_cont", lid);
    (void)cg_plan_loop(cg, task, st);
    unsigned rewind = cg_loop_rewinds(cg, task, st, cg->async_scope_pools);
    char amark[48];
    char fmark[48];
    char rmark[48];
    if (rewind != 0) {
        int ord = cg_scope_loop_ordinal(task, st);
        snprintf(amark, sizeof amark, "velo__t->velo__scope%d_amark", ord);
        snprintf(fmark, sizeof fmark, "velo__t->velo__scope%d_fmark", ord);
        snprintf(rmark, sizeof rmark, "velo__t->velo__scope%d_rmark", ord);
    }
    loop_ctx_t body_ctx = {
        .parent = lctx,
        .brk = brk,
        .cont = cont,
        .domain_depth = cg->n_domain_marks,
        .node = st,
        .lazy = false,
        .is_coop = false,
        .rewind = rewind,
        .amark = rewind != 0 ? amark : NULL,
        .fmark = rewind != 0 ? fmark : NULL,
        .rmark = rewind != 0 ? rmark : NULL,
    };
    bool need_cont =
        subtree_targets_this_continue(body, st->label, st->label_len);
    emit_latch_skip_to(cg, fn, task, brk);
    if ((rewind & CG_SCOPE_REWIND_ARENA) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_arena_mark(velo__arena);\n"
                         "%s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark, amark));
    }
    if ((rewind & CG_SCOPE_REWIND_FUTURES) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "%s = velo__t->velo__futures.count;\n", fmark));
    }
    if ((rewind & CG_SCOPE_REWIND_REGIONS) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_lang_region_pool_mark(velo__regions);\n",
                         rmark));
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_loop%d_top:;\n", lid));
    if (cg_file_for_parks(cg, st)) {
        cg_resume_state(cg, state, st, -1);
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
        cg_cancel_note(cg, *state, st, -1);
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "{\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    int velo__iofd = velo_cg_fill("));
        cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
        cx_push(cg, fn, cx_text(cg, ", 0, 0, velo__err);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__iofd == VELO_CG_IO_AWAIT) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        return velo_future_await(velo__self, "
                            "velo_cg_io_future("));
        cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
        cx_push(cg, fn, cx_text(cg, "));\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    if (velo__iofd >= 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        return VELO_TASK_IO_WAIT(velo__self, "
                            "velo__iofd, VELO_IO_READ);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo_cg_for_file_done("));
    cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
    cx_push(cg, fn,
            cx_text(cg, ", velo__err) && "
                        "*velo__err == VELO_SUCCESS) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "%s;\n", brk));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, NULL, st, st->text, st->text_len));
    cx_push(cg, fn, cx_text(cg, " = velo_cg_for_file_line(velo__arena, "));
    cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    emit_fault_bail_if_latched(cg, fn, task);
    emit_async_branch(cg, fn, mod, task, body, all, state, if_seq, &body_ctx);
    if (need_cont) {
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_loop%d_cont:\n", lid));
    }
    cx_push(cg, fn,
            lower_scope_rewind(cg, rewind, body_ctx.amark, body_ctx.fmark,
                               body_ctx.rmark, body_ctx.node));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_loop%d_top;\n", lid));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_loop%d_done:;\n", lid));
}

/* A PARKING consumer of a lazy generator pull -- `for v in
 * g(...):` whose body parks -- as a plain resumable loop whose cursor is the
 * generator INSTANCE, persisted in the task frame (the gen plan's
 * `async-frame` storage): the sync site's stack instance
 * (lower_native_for's lazy arm) would die at the first park, since a park
 * returns from the run_fn. The instance is zeroed and its parameters bound
 * ONCE, at loop entry (lazy_for_field_name's `gen` field); every pass pulls
 * one element at the loop top (`_loop<k>_top`, a structural label: the
 * loop itself takes no resume state, its body's parks do) through the same
 * step call, depth bracket and trace hooks the sync site emits; a non-VALUE
 * outcome leaves for `_loop<k>_done`. The body is the walker's, with this
 * level's loop_ctx marked @c lazy and its instance spelled @c gen_inst, so
 * every edge that leaves the level for good -- a walker or sync `break` /
 * named jump (lower_async_edge_rewinds), a frame-ending `return` / `fail`
 * / `!` (cg_gen_frame_levels_end through cg->rec_lctx) -- closes the
 * abandoned instance first when its generator owes a close and
 * writes its trace `free`, as the sync site's edges do. A cancel or a fault
 * while parked runs no close (DEC-568-1 (iii)): the instance dies with the
 * task. A FALLIBLE pull keeps its error cell in the frame too (`gerr`); a
 * failed step propagates through the sync site's PROPAGATE PATH and the
 * async exit edge, emitted ABOVE the loop top (`_loop<k>_fail`) because the
 * plan numbers that edge's resume states (a join per Domain the `!` leaves)
 * at the iterable, before the body's parks. The
 * INSTANCE scope (cg_instance_rewinds) marks before the arguments and
 * rewinds at the loop's end and on an edge leaving the level for good. */
static void
emit_async_lazy_for(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task, const velo_ast_node_t *st,
                    const local_set_t *all, int *state, int *if_seq,
                    const loop_ctx_t *lctx)
{
    const velo_ast_node_t *gcall = NULL;
    const velo_ast_node_t *lgen = native_gen_lazy_callee(st->b, &gcall);
    const velo_ast_node_t *body = st->c;
    if (lgen == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: a resumable lazy pull with no generator");
        return;
    }
    bool fallible = cg_gen_is_fallible(lgen);
    if (VELO_LANG_GEN_REC_ON()) {
        /* The gen plan's STORAGE row: the task frame. */
        velo_lang_gen_rec_event_t ev = {
            .kind = VELO_LANG_GEN_REC_SITE,
            .backend = VELO_LANG_GEN_REC_NATIVE,
            .decl = cg->cur_native_task,
            .node = st,
            .pc = -1,
            .storage = VELO_LANG_GEN_STORAGE_ASYNC_FRAME,
            .eager = false,
            .slot = -1,
        };
        velo_lang_gen_rec_note(&ev);
    }
    int lid = (*if_seq)++;
    char brk[24];
    char cont[24];
    snprintf(brk, sizeof brk, "_loop%d_done", lid);
    snprintf(cont, sizeof cont, "_loop%d_cont", lid);
    char ifield[CG_FOR_TEMP_NAME_MAX];
    char efield[CG_FOR_TEMP_NAME_MAX];
    (void)lazy_for_field_name(task, st, "gen", ifield, sizeof ifield);
    (void)lazy_for_field_name(task, st, "gerr", efield, sizeof efield);
    char inst[CG_FOR_TEMP_NAME_MAX + 16];
    snprintf(inst, sizeof inst, "velo__t->%s", ifield);
    /* Every lowered loop is in the plan's loop table: the
     * plan must call this one lazy, and its instance verdict is the mark. */
    const velo_lang_exit_loop_t *pl = cg_plan_loop(cg, task, st);
    if (pl != NULL && !pl->lazy) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: the exit plan and the loop's own lowering "
                "disagree on a lazy pull");
        return;
    }
    unsigned inst_rewind = cg_instance_rewinds(cg, task, st);
    char amark[48];
    if (inst_rewind != 0) {
        snprintf(amark, sizeof amark, "velo__t->velo__scope%d_amark",
                 cg_scope_loop_ordinal(task, st));
    }
    /* `cx_intern`ed: the loop_ctx below outlives nothing here, but the
     * level-end helpers read the spelling while the body is walked. */
    const char *inst_s = cx_intern(cg, inst, (uint32_t)strlen(inst));
    loop_ctx_t body_ctx = {
        .parent = lctx,
        .brk = brk,
        .cont = cont,
        .domain_depth = cg->n_domain_marks,
        .node = st,
        .lazy = true,
        .is_coop = false,
        .rewind = 0,
        .gen_di = -1,
        .gen_decl = lgen,
        .gen_closes = velo_lang_gen_owes_close(lgen),
        .gen_inst = inst_s,
        .inst_rewind = inst_rewind,
        .inst_amark = inst_rewind != 0 ? amark : NULL,
    };
    bool need_cont =
        subtree_targets_this_continue(body, st->label, st->label_len);
    if (inst_rewind != 0) {
        /* The INSTANCE scope's mark, before the arguments are evaluated
         * (lower_native_for's order): everything the statement mints sits
         * above it. Persisted: a park inside returns from the run_fn. Taken
         * BEFORE the latch skip below (review): the skip lands on
         * `_loop<k>_done`, whose instance-end rewind reads this mark --
         * never one left unset, or stale from an earlier entry. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_arena_mark(velo__arena);\n"
                         "%s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark, amark));
    }
    if (fallible) {
        /* Cleared before the skip too: the propagate check after
         * `_loop<k>_done` reads it on every path there. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "velo__t->%s = (velo_cgproto){0, (void *)0};\n",
                         efield));
    }
    /* A faulted task does not enter the loop (emit_async_loop's rule): the
     * arguments below read locals a fault may have left unset. */
    emit_latch_skip_to(cg, fn, task, brk);
    /* The instance: a cell of the task's arena (the delegation site's
     * representation, CHECKED -- an OOM latches, never a short stream), its
     * handle in the frame. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "%s = velo_cgalloc(velo__arena, sizeof *%s);\n", inst,
                     inst));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s == NULL) {\n", inst));
    cg->indent++;
    cx_push(cg, fn, lower_walker_goto(cg, task, brk));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "*%s = (", inst));
    cx_push(cg, fn, cg_gen_name(cg, lgen));
    cx_push(cg, fn, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t){0};\n"));
    {
        /* Receiver + every bound argument, through the ONE pull-site binder
         * (a None receiver latches; the loop top's check leaves). */
        char lv[CG_FOR_TEMP_NAME_MAX + 16];
        snprintf(lv, sizeof lv, "velo__t->%s->", ifield);
        cx_push(cg, fn, cg_gen_fill_params(cg, mod, gcall, lgen, lv, ""));
    }
    {
        /* --trace-gen: the instance mints after its arguments are bound, and
         * only when the binding did not fault (lower_native_for's rule). */
        char trec[CG_FOR_TEMP_NAME_MAX + 32];
        snprintf(trec, sizeof trec, "&velo__t->%s->velo__tr", ifield);
        bool tguard = cg->trace_gen && cg->native_has_fallible;
        if (tguard) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
            cg->indent++;
        }
        cx_push(cg, fn,
                cg_gen_trace_mint(cg, lgen, trec, VELO_GEN_TRACE_LAZY,
                                  cg_gen_trace_parent(cg)));
        if (tguard) {
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
    }
    if (fallible) {
        /* THE PROPAGATE PATH (lower_native_for's), ABOVE the loop: the plan
         * numbers the `!` edge's resume states (a join per Domain it leaves)
         * at the iterable, before the body's parks, so the walk takes them
         * here. Entered from `_loop<k>_done` only after a FAILED step. */
        char top[24];
        char fail[24];
        snprintf(top, sizeof top, "_loop%d_top", lid);
        snprintf(fail, sizeof fail, "_loop%d_fail", lid);
        cx_push(cg, fn, lower_walker_goto(cg, task, top));
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "%s:;\n", fail));
        /* The enclosing lazy levels end (this one already ended at its
         * FAILED outcome), then the error exit's chain -- its defers and
         * errdefers, and a join per Domain it leaves -- then the store. */
        cx_push(cg, fn, cg_gen_frame_levels_end(cg, st->b));
        const velo_lang_exit_t *x = cg_plan_exit(cg, st->b);
        const velo_ast_node_t *rec = cg_exit_rec_enter(cg, st->b);
        /* The plan's joins checked against the live Domain nesting (a
         * disagreement is a loud internal error). */
        (void)async_exit_leaves_domain(cg, x, 0);
        emit_async_exit_edge(cg, fn, mod, task, all, state, x);
        cg->exit_rec_key = rec;
        cx_push(cg, fn,
                lower_eu_propagate_proto(cg, mod,
                                         cx_textf(cg, "velo__t->%s", efield)));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "goto velo__terminate;\n"));
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_loop%d_top:;\n", lid));
    /* THE PULL, once per pass: lower_native_for's step call, in a block so
     * the outcome temp's scope ends before any jump. */
    emit_latch_skip_to(cg, fn, task, brk);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!velo_gen_depth_enter()) {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_cgfault_kind(velo__err, "
                            "VELO_LANG_FAULT_GEN_DEPTH); "));
        cx_push(cg, fn, cg_gen_trace_depth_fault(cg, lgen, inst));
        cx_push(cg, fn, cx_text(cg, "\n"));
        cx_push(cg, fn, lower_walker_goto(cg, task, brk));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_gen_outcome_t velo__gso = "));
    cx_push(cg, fn, cg_gen_name(cg, lgen));
    cx_push(
        cg, fn,
        cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "step(%s, velo__arena", inst));
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_text(cg, ", velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_text(cg, ", velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_text(cg, ", velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_text(cg, ", velo__err"));
    }
    cx_push(cg, fn, cx_text(cg, ", &"));
    cx_push(cg, fn, async_loop_var(cg, st));
    if (fallible) {
        cx_push(cg, fn, cx_textf(cg, ", &velo__t->%s", efield));
    }
    cx_push(cg, fn, cx_text(cg, ");\n"));
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_gen_depth_leave();\n"));
    }
    cx_push(cg, fn, cg_gen_trace_outcome(cg, lgen, inst, "velo__gso"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, fallible ? "if (velo__gso != VELO_GEN_VALUE) {\n"
                                 : "if (!velo__gso) {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_walker_goto(cg, task, brk));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* The body (its parks are its own resume states). A frame-ending edge
     * inside it -- the walker's own arms or a sync-lowered statement's --
     * ends this level through cg->rec_lctx (cg_gen_frame_levels_end), the
     * chain the generator step walker keeps for its delegation levels. */
    const loop_ctx_t *saved_rec = cg->rec_lctx;
    cg->rec_lctx = &body_ctx;
    emit_async_branch(cg, fn, mod, task, body, all, state, if_seq, &body_ctx);
    cg->rec_lctx = saved_rec;
    if (need_cont) {
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_loop%d_cont:\n", lid));
    }
    {
        char top[24];
        snprintf(top, sizeof top, "_loop%d_top", lid);
        cx_push(cg, fn, lower_walker_goto(cg, task, top));
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_loop%d_done:;\n", lid));
    if (fallible) {
        /* Only a FAILED step writes the error cell's obj; exhaustion and a
         * `break` leave it NULL. */
        char fail[24];
        snprintf(fail, sizeof fail, "_loop%d_fail", lid);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "if (velo__t->%s.velo__obj != (void *)0) {\n",
                         efield));
        cg->indent++;
        cx_push(cg, fn, lower_walker_goto(cg, task, fail));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    /* The instance's END: exhaustion and a `break` of this loop land here; a
     * failed pull left above with its error value's storage intact. */
    cx_push(cg, fn, lower_scope_rewind(cg, inst_rewind, amark, NULL, NULL, st));
}

/* Lower a `coop while`/`coop for` (range) as one self-looping cooperative-yield
 * state — the shared frame for both. The budget-yield resume label sits at the
 * loop top; a pre-guard runs once (skipped on resume); each back-edge charges
 * one tick (velo_coop_tick on velo__coop) and yields to the scheduler when the
 * slice has spent its ticks or its time, resuming at the loop top. `loop_state`
 * is captured BEFORE the body walk because a body park advances `*state` to its
 * own resume state(s) — the back-edge must still refer to THIS loop's state.
 * The body is walked by emit_async_branch (parks allowed). A `coop for`'s
 * persisted loop var IS the index: setup binds it to `start` (once), the
 * back-edge does `v += step`. Shared by the flat top-level loop and the walker
 * (so a coop loop may nest in control flow).
 *
 * `coop` selects two modes. coop=true is the above. coop=false is a PLAIN
 * resumable loop (a plain `for`/`while` whose body PARKS each iteration — e.g.
 * spawn+await in a Domain): the loop itself carries NO resume state and NO
 * budget/yield — its top/done labels come from `if_seq` (`_loop%d_top/_done`,
 * structural, like an if's) and the back-edge is a plain `goto`; the resume
 * state(s) belong to the body's own park(s), walked by emit_async_branch. */
void
emit_async_loop(cg_t *cg, cx_node_t *fn, uint16_t mod,
                const velo_ast_node_t *task, const velo_ast_node_t *st,
                bool coop, const local_set_t *all, int *state, int *if_seq,
                const loop_ctx_t *lctx)
{
    /* The incoming lctx belongs to an ENCLOSING loop; this loop builds its OWN
     * for its body, LINKED to lctx as its `parent` so a
     * NAMED break/continue in the body can still reach an outer loop's own
     * label — an unnamed one keeps resolving to THIS (innermost) loop,
     * unchanged. A break/continue in the body reads the defers it owes
     * from the exit plan, so no loop-entry defer mark is
     * kept here. */
    if (node_is_chan_for(st)) {
        /* a loop-head recv park, not a range/indexed loop. */
        emit_async_chan_for(cg, fn, mod, task, st, coop, all, state, if_seq,
                            lctx);
        return;
    }
    if (!coop && node_is_file_for(st)) {
        emit_async_file_for(cg, fn, mod, task, st, all, state, if_seq, lctx);
        return;
    }
    if (!coop && for_lowers_lazy_resumable(cg, mod, st)) {
        /* A parking consumer of a lazy generator pull. */
        emit_async_lazy_for(cg, fn, mod, task, st, all, state, if_seq, lctx);
        return;
    }
    bool is_for = st->kind == VELO_AST_FOR;
    /* An INDEXED `for` (over a list, a string, a set, a dict, or a rank-1
     * Array/Tensor): the loop var holds the ELEMENT; a synthetic persisted
     * index (its name minted identically here and in
     * collect_resumable_loop_temps) drives iteration. A coop loop (budget
     * yield) OR a plain park loop (body await/sleep each iteration) reaches
     * here indexed — `is_indexed` does not consult `coop`; only the label
     * naming and the budget-yield block below do. A string binds each char via
     * velo_cgstr_char; everything else (a list/set's shared velo_list_i64
     * storage, a dict's keys, an Array's per-dtype-widened element) via
     * lower_list_elem_read — otherwise identical. */
    bool is_indexed = is_for && coop_for_iter_ctype_ok(ctype_of(st->b));
    bool is_str = is_indexed && ctype_of(st->b) == CT_STRING;
    char idx[CG_FOR_TEMP_NAME_MAX];
    if (is_indexed) {
        /* Return discarded: truncation is unreachable at this buffer size (see
         * coop_for_index_name); this is the same name
         * collect_resumable_loop_temps persisted.
         */
        coop_for_index_name(st, idx, sizeof idx);
    }
    const char *latch = cg_latch_conjunct(cg);
    const velo_ast_node_t *cond = is_for ? NULL : st->a;
    const velo_ast_node_t *start_e = NULL;
    const velo_ast_node_t *stop_e = NULL;
    const velo_ast_node_t *step_e = NULL;
    if (is_for && !is_indexed) {
        const velo_ast_node_t *rng = st->b;
        size_t na = rng->items.count;
        start_e = na >= 2 ? rng->items.items[0] : NULL; /* NULL => 0 */
        stop_e = rng->items.items[na >= 2 ? 1 : 0];
        step_e = na == 3 ? rng->items.items[2] : NULL; /* NULL => 1 */
    }
    const velo_ast_node_t *body = is_for ? st->c : st->b;
    /* A COOP loop's top IS a budget-yield resume state (s<lid>), so its label
     * is a numbered resume state; a PLAIN loop (a for/while whose body simply
     * parks on a sleep/await each iteration) has NO resume state of its own —
     * only its body parks — so it uses a structural label loop<lid>_{top,done}
     * from the shared if/loop counter. */
    int lid;
    if (coop) {
        /* The loop top's resume state: the task resume plan's number,
         * taken before the body's. The per-pass yield, keyed
         * on the BODY as the plan keys it. */
        cg_resume_state(cg, state, body, -1);
        lid = *state;
        cg_cancel_note(cg, lid, body, -1);
    } else {
        lid = (*if_seq)++;
    }
    const char *fmt_done_goto = coop ? "_s%d_done;\n" : "_loop%d_done;\n";
    const char *fmt_top_label = coop ? "_s%d_label:;\n" : "_loop%d_top:;\n";
    const char *fmt_top_goto = coop ? "_s%d_label;\n" : "_loop%d_top;\n";
    const char *fmt_done_label = coop ? "_s%d_done:;\n" : "_loop%d_done:;\n";
    /* This loop's break/continue targets for its body: `break` -> the done
     * label; `continue` -> a `_cont` label placed just before the advance (so
     * the loop var / index still advances and, for a coop loop, the back-edge
     * still runs and CHARGES a reduction). NOTE the VM does NOT charge the
     * budget on a continue (its continue_target precedes OP_COOP_TICK), so this
     * charges one extra reduction on a continue iteration — a yield-CADENCE
     * difference only, never a result difference (invisible to the parity
     * suite, which compares printed values); charging is if anything the safer
     * choice, as it stops a continue-only coop loop from starving the
     * scheduler. The suffixes are stack buffers valid for the synchronous body
     * walk below; emit_async_branch copies them (cx_textf) into the goto. The
     * `_cont` label is emitted only when the body actually has a `continue` (an
     * unreferenced C label is a -Werror fault; a loop without one stays
     * byte-identical). */
    char brk[24];
    char cont[24];
    snprintf(brk, sizeof brk, coop ? "_s%d_done" : "_loop%d_done", lid);
    snprintf(cont, sizeof cont, coop ? "_s%d_cont" : "_loop%d_cont", lid);
    /* .parent links to the ENCLOSING loop's own context,
     * so a named break/continue in this loop's body can still resolve to an
     * outer loop. .node / .is_coop are this loop's own — .node read by a
     * break/continue whose plan target is this frame, .is_coop by a named
     * jump crossing it (lower_coop_crossing_charge). */
    /* the iteration scope. Its loop-entry marks are
     * PERSISTED task-struct fields (a park inside the body returns from the
     * run_fn), named by the loop's preorder ordinal so the struct emitter
     * declares exactly these (emit_native_async_struct). */
    /* Every lowered loop is in the plan's loop table: a
     * miss is loud here even when the loop asks it nothing. */
    (void)cg_plan_loop(cg, task, st);
    unsigned rewind = cg_loop_rewinds(cg, task, st, cg->async_scope_pools);
    char amark[48];
    char fmark[48];
    char rmark[48];
    if (rewind != 0) {
        int ord = cg_scope_loop_ordinal(task, st);
        snprintf(amark, sizeof amark, "velo__t->velo__scope%d_amark", ord);
        snprintf(fmark, sizeof fmark, "velo__t->velo__scope%d_fmark", ord);
        snprintf(rmark, sizeof rmark, "velo__t->velo__scope%d_rmark", ord);
    }
    loop_ctx_t body_ctx = {
        .parent = lctx,
        .brk = brk,
        .cont = cont,
        .domain_depth = cg->n_domain_marks,
        .node = st,
        .lazy = false,
        .is_coop = coop,
        .rewind = rewind,
        .amark = rewind != 0 ? amark : NULL,
        .fmark = rewind != 0 ? fmark : NULL,
        .rmark = rewind != 0 ? rmark : NULL,
    };
    bool need_cont =
        subtree_targets_this_continue(body, st->label, st->label_len);
    const char *fmt_cont_label = coop ? "_s%d_cont:\n" : "_loop%d_cont:\n";

    /* A FAULTED TASK DOES NOT ENTER THIS LOOP AT ALL — emitted BEFORE the setup
     * block, which is the whole point of its position.
     *
     * Under the latch model a faulting op does not jump: it sets *velo__err and
     * the statements after it wrap themselves in `if (*velo__err ==
     * VELO_SUCCESS)` and skip. A local whose initialiser was skipped is still
     * NULL — and everything between here and the top label reads such locals
     * without any guard of its own: the range START expression, the computed
     * range STOP hoisted into its persisted temp, and the pre-guard condition.
     * All three segfaulted.
     *
     * ONE BAIL RATHER THAN A TERM PER SITE. The first fix pushed
     * `*velo__err == VELO_SUCCESS &&` into the condition string, which covered
     * the condition and left the two hoists above it still dereferencing —
     * `for i in range(len(xs))`, the natural spelling, still crashed. A
     * standalone jump subsumes all of them and puts the decision in one
     * greppable emission instead of inside two condition strings.
     *
     * SAFE ON THE RESUME PATH because it runs only on FIRST entry: a resume
     * lands at the top label below, past this. And skipping the loop is the
     * right semantics because the latch is STICKY — every statement after the
     * loop skips too, so an unentered loop changes nothing a faulted task would
     * otherwise have done. (A review checked that against break/continue, a
     * following Domain join, defers armed in the body, and the coop
     * budget-yield state.)
     *
     * NOT emit_fault_bail_if_latched: that jumps to velo__terminate, which is
     * for a PARK that must not wait. A condition is not a park; the answer here
     * is "do not enter the loop", and the loop's own done label is where that
     * lands. */
    emit_latch_skip_to(cg, fn, task, brk);
    /* Setup (for only): a range binds the loop var to `start`; an indexed
     * (list/string/set) loop zeroes the synthetic index (the loop var is bound
     * per-iteration below). Runs once — a resume lands at the label below,
     * skipping it. */
    if (is_indexed) {
        if (for_iter_hoists(st)) {
            /* a non-name iterable is evaluated ONCE, here, into
             * its persisted field (for_iter_hoists) — a resume lands at the
             * top label below, past this, so a call/slice/comprehension
             * never re-runs per pass. Braced so a comprehension's hoisted
             * build temp is a block local. The setup itself may FAULT (a
             * call that fails): the second latch bail after it leaves
             * before the pre-guard dereferences a field the fault left
             * unset. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "{\n"));
            cg->indent++;
            if (cg_comp_of(st->b, NULL) != NULL) {
                cx_push(cg, fn, hoist_comprehension_stmt(cg, mod, st->b));
            }
            /* No latch guard: the bail above already left a faulted task. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, lower_for_iter_read(cg, mod, task, st));
            cx_push(cg, fn, cx_text(cg, " = "));
            cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
            cx_push(cg, fn, cx_text(cg, ";\n"));
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
            emit_latch_skip_to(cg, fn, task, brk);
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = 0;\n", idx));
        if (cg_iter_changed_fault(ctype_of(st->b)) != NULL) {
            /* a Dict / Set loop's entry version, read once (emit_coop_cond
             * checks each step against it) */
            char ver[CG_FOR_TEMP_NAME_MAX];
            (void)lazy_for_field_name(task, st, "ver", ver, sizeof ver);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg, "velo__t->%s = velo_cgkeyed_ver((", ver));
            cx_push(cg, fn, lower_for_iter_read(cg, mod, task, st));
            cx_push(cg, fn, cx_text(cg, ")->velo__index);\n"));
        }
    } else if (is_for) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, async_loop_var(cg, st));
        cx_push(cg, fn, cx_text(cg, " = "));
        if (start_e != NULL) {
            cx_push(cg, fn, lower_native_expr(cg, mod, start_e));
        } else {
            cx_push(cg, fn, cx_text(cg, "0"));
        }
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    /* A COMPUTED range stop is evaluated ONCE here into its persisted temp; the
     * pre-guard and every back-edge then compare against the temp, not the live
     * expression — matching the VM (range materialised once) and immune to a
     * body that mutates the bound's inputs (e.g. len(xs) with an appending
     * body). A literal/bare-name stop stays inline (cstop is NULL). */
    const velo_ast_node_t *cstop = range_resumable_computed_stop(cg, mod, st);
    if (cstop != NULL) {
        char stop[CG_FOR_TEMP_NAME_MAX];
        coop_for_temp_name(st, VELO_MANGLE_FOR_TEMP_STOP, stop, sizeof stop);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = ", stop));
        cx_push(cg, fn, lower_native_expr(cg, mod, cstop));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    /* A step only the run knows, likewise ONCE into its temp, after the
     * bounds (the VM's argument order); a zero one faults. */
    const velo_ast_node_t *cstep = range_resumable_computed_step(cg, mod, st);
    if (cstep != NULL) {
        char step[CG_FOR_TEMP_NAME_MAX];
        coop_for_temp_name(st, VELO_MANGLE_FOR_TEMP_STEP, step, sizeof step);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = ", step));
        cx_push(cg, fn, lower_native_expr(cg, mod, cstep));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, lower_range_step_zero_fault(cg, step));
    }
    if (cstop != NULL || cstep != NULL) {
        /* A faulted bound or step leaves before the pre-guard reads it,
         * stamped with the loop's own site (the VM blames the `for`). */
        emit_range_setup_fault_skip(cg, fn, task, brk);
    }
    /* the loop-entry marks, taken ONCE (a resume lands at a
     * label past here) after the setup above and before the first pass. */
    if ((rewind & CG_SCOPE_REWIND_ARENA) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_arena_mark(velo__arena);\n"
                         "%s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark, amark));
    }
    if ((rewind & CG_SCOPE_REWIND_FUTURES) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "%s = velo__t->velo__futures.count;\n", fmark));
    }
    if ((rewind & CG_SCOPE_REWIND_REGIONS) != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_lang_region_pool_mark(velo__regions);\n",
                         rmark));
    }
    /* Pre-guard: skip the loop entirely if not entered up front. No latch term
     * needed — the bail above already left for a faulted task, before any of
     * the setup this condition might read. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!("));
    emit_coop_cond(cg, fn, mod, task, st, is_for, cond, stop_e);
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_done_goto, lid));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_top_label, lid));
    /* An indexed loop binds the element from the re-read iterable at the
     * current index — placed AFTER the label so a budget-resume-at-top re-binds
     * it from the restored index. A string yields a fresh 1-char string
     * (velo_cgstr_char, arena-allocated); a list decodes its slot
     * (lower_list_elem_read). */
    if (is_indexed) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, async_loop_var(cg, st));
        cx_push(cg, fn, cx_text(cg, " = "));
        if (is_str) {
            /* A bytes iterable binds the byte as an int (type_is_bytes reader
             * 4), a str a fresh 1-char str. */
            cx_push(cg, fn,
                    cx_text(cg, type_is_bytes(st->b->rtype)
                                    ? "velo_cgstr_byte_at(("
                                    : "velo_cgstr_char(velo__arena, ("));
            cx_push(cg, fn, lower_for_iter_read(cg, mod, task, st));
            cx_push(cg, fn, cx_textf(cg, "), %s)", idx));
        } else {
            cx_push(cg, fn,
                    lower_list_elem_read(cg, mod, st->b,
                                         lower_for_iter_read(cg, mod, task, st),
                                         idx));
        }
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    /* The loop body (may contain parks — each its own resume state; a
     * break/continue for THIS loop via body_ctx). */
    emit_async_branch(cg, fn, mod, task, body, all, state, if_seq, &body_ctx);
    /* The `continue` target: before the advance + back-edge, so a continue
     * still advances the index and (for a coop loop) re-tests / charges the
     * budget. */
    if (need_cont) {
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, fmt_cont_label, lid));
    }
    /* the pass ends here — after the body's own defers
     * (emit_async_branch's fall-through) and on every `continue` (its goto
     * lands on the label above), before the advance and the back-edge. */
    cx_push(cg, fn,
            lower_scope_rewind(cg, rewind, body_ctx.amark, body_ctx.fmark,
                               body_ctx.rmark, body_ctx.node));
    /* Advance: an indexed (list/string/set) loop steps the synthetic index
     * here; a range steps the loop var INSIDE the back-edge's taken branch
     * (below), after the test that the next value does not pass the
     * stop. */
    bool is_range = is_for && !is_indexed;
    if (is_indexed) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s += 1;\n", idx));
    }
    /* Back-edge: loop again while the condition holds (a fault exits via the
     * latch) -- for a range, while the NEXT value does not pass the stop
     * (emit_range_resumable_next). A coop loop also charges a reduction and
     * yields when the per-slice budget is spent; a plain loop just goes back
     * to the top (its body park is what yields the core). */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s", latch));
    if (is_range) {
        emit_range_resumable_next(cg, fn, st->b, async_loop_var(cg, st),
                                  lower_range_stop(cg, mod, st, stop_e),
                                  lower_range_step(cg, mod, st, step_e));
    } else {
        emit_coop_cond(cg, fn, mod, task, st, is_for, cond, stop_e);
    }
    cx_push(cg, fn, cx_text(cg, ") {\n"));
    cg->indent++;
    if (is_range) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, async_loop_var(cg, st));
        cx_push(cg, fn, cx_text(cg, " += "));
        cx_push(cg, fn, lower_range_step(cg, mod, st, step_e));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    if (coop) {
        emit_coop_yield(cg, fn, all, lid);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_top_goto, lid));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, fmt_done_label, lid));
}
