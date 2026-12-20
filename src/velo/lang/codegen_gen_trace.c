/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's generator TRACE hooks (docs/generators-design.md §3.3):
 * what `--emit-c --trace-gen` adds to the emitted unit so the native program
 * writes the VM's `--trace-gen` stream line for line. Every function here
 * returns an EMPTY sequence unless cg->trace_gen (the hooks exist only in C
 * emitted under the flag; a unit emitted without it is byte-identical to one
 * from a build that has no trace at all) -- except the LEVEL ENDS
 * (cg_gen_level_end and its two siblings), which also emit the abandoned
 * instance's velo_gen_<g>___I___close call, flag or no flag, because the
 * trace's `free` and the close sit at the one exit-edge position (the VM's
 * GEN_FREE).
 *
 * The VM hooks the same events at the same edges (vm_gen.inc's gen_mint /
 * gen_pull / gen_release, vm.c's gen_trace_close, the GEN_* opcodes); the
 * formatter both call is the ONE out-of-line writer, gen_trace.c. The mapping,
 * edge for edge:
 *
 *   mint     GEN_MAKE / gen_collect_into / the spawn harness's first run
 *            <-> after cg_gen_fill_params at a lazy or delegation site; the
 *            eager collect function's and the spawned form's entry
 *   yield    gen_pull's VALUE arm <-> the pull site's VALUE outcome; the
 *            collect forms' append
 *   outcome  gen_pull's DONE/FAILED/FAULT arms <-> the pull site's non-VALUE
 *            outcome (a latched step returns DONE: the latch says FAULT)
 *   free     gen_release's why / GEN_FREE's operand <-> the pull site's
 *            outcome and every exit edge's lazy levels (the exit plan's
 *            GEN_FREE, which natively frees nothing and here writes the line)
 */

#include <stdio.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/exit_plan.h" /* velo_lang_exit_t's kind (the free why) */
#include "velo/lang/gen_plan.h"  /* the NAME row */
#include "velo/lang/gen_trace.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

/* The generator's backend-neutral name as a C string literal: the VM's own
 * spelling (the gen plan's NAME row, velo_lang_gen_plan_decl_name, one
 * copy). The name holds only
 * identifier bytes, `.`, `[`, `,` and `]`, so it needs no escaping. */
static cx_node_t *
gen_trace_name_lit(cg_t *cg, const velo_ast_node_t *gen)
{
    char name[VELO_LANG_GEN_NAME_MAX];
    velo_lang_gen_plan_decl_name(cg->prog, gen, name, sizeof name);
    return cx_textf(cg, "\"%s\"", name);
}

const char *
cg_gen_trace_parent(const cg_t *cg)
{
    /* The instance whose body is being emitted: a step's own record, or a
     * collect form's local; a task has none. The VM's twin is the minting
     * vm_state's gen_trace_inst. */
    if (cg->in_gen_step) {
        return "velo__g->velo__tr.inst";
    }
    if (cg->cur_native_task != NULL && cg->cur_native_task->is_generator) {
        return "velo__gtr.inst";
    }
    return "0";
}

cx_node_t *
cg_gen_trace_mint(cg_t *cg, const velo_ast_node_t *gen, const char *rec,
                  int mode, const char *parent)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->trace_gen) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "velo_gen_trace_mint(%s, ", rec));
    cx_push(cg, seq, gen_trace_name_lit(cg, gen));
    cx_push(cg, seq, cx_textf(cg, ", %d, %s);\n", mode, parent));
    return seq;
}

cx_node_t *
cg_gen_trace_yield(cg_t *cg, const char *rec)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->trace_gen) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "velo_gen_trace_yield(%s);\n", rec));
    return seq;
}

/* `velo_gen_<g>___I___tclose(<inst>, <why>);` on one line, no indent. */
static cx_node_t *
gen_trace_tclose_call(cg_t *cg, const velo_ast_node_t *gen, const char *inst,
                      int why)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(
        cg, seq,
        cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "tclose(%s, %d);", inst, why));
    return seq;
}

cx_node_t *
cg_gen_trace_depth_fault(cg_t *cg, const velo_ast_node_t *gen, const char *inst)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->trace_gen) {
        return seq;
    }
    /* The refused instance's pull FAULTS (the VM's gen_pull refuses it the
     * same way, and its consumer's outcome arm ends it). Inline: it sits
     * inside the one-line refusal block. */
    cx_push(cg, seq,
            cx_textf(cg, "velo_gen_trace_outcome(&(%s)->velo__tr, %d); ", inst,
                     VELO_GEN_TRACE_FAULT));
    cx_push(cg, seq,
            gen_trace_tclose_call(cg, gen, inst, VELO_GEN_TRACE_WHY_FAULT));
    cx_push(cg, seq, cx_text(cg, " "));
    return seq;
}

cx_node_t *
cg_gen_trace_outcome(cg_t *cg, const velo_ast_node_t *gen, const char *inst,
                     const char *outcome)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->trace_gen) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "if (%s == VELO_GEN_VALUE) { "
                     "velo_gen_trace_yield(&(%s)->velo__tr); }\n",
                     outcome, inst));
    if (cg->native_has_fallible) {
        /* A latched step returns DONE ("stop", not "finished"): the latch
         * is what tells a fault from an exhaustion. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "else if (*velo__err != VELO_SUCCESS) { "
                         "velo_gen_trace_outcome(&(%s)->velo__tr, %d); ",
                         inst, VELO_GEN_TRACE_FAULT));
        cx_push(cg, seq,
                gen_trace_tclose_call(cg, gen, inst, VELO_GEN_TRACE_WHY_FAULT));
        cx_push(cg, seq, cx_text(cg, " }\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "else if (%s == VELO_GEN_FAILED) { "
                     "velo_gen_trace_outcome(&(%s)->velo__tr, %d); ",
                     outcome, inst, VELO_GEN_TRACE_FAIL));
    cx_push(cg, seq,
            gen_trace_tclose_call(cg, gen, inst, VELO_GEN_TRACE_WHY_FAIL));
    cx_push(cg, seq, cx_text(cg, " }\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg, "else { velo_gen_trace_outcome(&(%s)->velo__tr, %d); ",
                     inst, VELO_GEN_TRACE_DONE));
    cx_push(cg, seq,
            gen_trace_tclose_call(cg, gen, inst, VELO_GEN_TRACE_WHY_EXHAUST));
    cx_push(cg, seq, cx_text(cg, " }\n"));
    return seq;
}

int
cg_gen_trace_why(const velo_lang_exit_t *x)
{
    /* The one exit-kind table both backends read (gen_trace.c); a NULL
     * edge is the plain break the plan always names. */
    return x != NULL ? velo_gen_trace_why_of_exit((int)x->kind)
                     : VELO_GEN_TRACE_WHY_BREAK;
}

/* THE LEVEL END (codegen_async_internal.h): @p gen's instance @p inst leaves
 * the edge -- closed first when @p closes, then its `free`
 * (--trace-gen) -- the whole of it skipped once the latch is set, as the
 * VM's GEN_FREE is never reached past a fault (a consumer defer that
 * faulted on a break edge; a close-time defer of an inner level). */
static cx_node_t *
gen_level_end(cg_t *cg, const velo_ast_node_t *gen, bool closes,
              const char *inst, int why)
{
    cx_node_t *seq = cx_seq(cg);
    if (!closes && !cg->trace_gen) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) { "));
    }
    if (closes) {
        char whys[16];
        snprintf(whys, sizeof whys, "%d", why);
        cx_push(cg, seq, cg_gen_close_call(cg, gen, inst, whys));
    }
    if (cg->trace_gen) {
        if (closes) {
            cx_push(cg, seq, cx_text(cg, " "));
        }
        cx_push(cg, seq, gen_trace_tclose_call(cg, gen, inst, why));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, " }"));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    return seq;
}

cx_node_t *
cg_gen_level_end(cg_t *cg, const struct sync_loop_ctx *p, int why)
{
    if (!p->lazy || p->gen_decl == NULL) {
        return cx_seq(cg);
    }
    char inst[32];
    snprintf(inst, sizeof inst, "(&velo__gsi%u)", p->gen_k);
    return gen_level_end(cg, p->gen_decl, p->gen_closes, inst, why);
}

cx_node_t *
cg_gen_frame_levels_end(cg_t *cg, const velo_ast_node_t *key)
{
    cx_node_t *seq = cx_seq(cg);
    /* A frame-ending edge (return / fail / `!`) ends every lazy level open
     * in this function, innermost first -- the exit plan's GEN_FREE list,
     * the VM's emit_return_gen_frees / emit_propagate_gen_frees. A fallible
     * pull's own `!` (keyed on the loop's iterable) is not one of them: its
     * instance already ended at its FAILED outcome. The recorder's
     * GEN_CLOSE / GEN_FREE notes for the edge are cg_exit_rec_gen_frees'
     * (at the edge's cg_exit_rec_enter). */
    const velo_lang_exit_t *x = cg_plan_exit(cg, key);
    int why = cg_gen_trace_why(x);
    for (const struct sync_loop_ctx *p = cg->sync_loop_chain; p != NULL;
         p = p->parent) {
        if (p->lazy && p->node->b != key) {
            cx_push(cg, seq, cg_gen_level_end(cg, p, why));
        }
    }
    /* Then the step walker's open delegation levels (an edge inside a
     * generator body), innermost first -- the recorder's own walk
     * (cg_exit_rec_gen_frees). */
    for (const loop_ctx_t *l = cg->rec_lctx; l != NULL; l = l->parent) {
        cx_push(cg, seq, cg_gen_walker_level_end(cg, l, why));
    }
    return seq;
}

cx_node_t *
cg_gen_walker_level_end(cg_t *cg, const loop_ctx_t *l, int why)
{
    if (!l->lazy || l->gen_decl == NULL) {
        return cx_seq(cg);
    }
    if (l->gen_inst != NULL) {
        /* a task-frame instance (emit_async_lazy_for). */
        return gen_level_end(cg, l->gen_decl, l->gen_closes, l->gen_inst, why);
    }
    char inst[32];
    snprintf(inst, sizeof inst, "velo__g->velo__d%d", l->gen_di);
    return gen_level_end(cg, l->gen_decl, l->gen_closes, inst, why);
}

cx_node_t *
cg_gen_trace_collect_end(cg_t *cg, const velo_ast_node_t *task,
                         const char *is_err)
{
    cx_node_t *seq = cx_seq(cg);
    if (!cg->trace_gen) {
        return seq;
    }
    /* A collect form's (eager or spawned) outcome and end, the VM's
     * gen_collect_into / lang_vm_child_finish arms in their order: the
     * latch says FAULT, the union's flag @p is_err FAIL, else DONE. Each
     * writer is a no-op once the record is freed. */
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "if (*velo__err != VELO_SUCCESS) { "
                         "velo_gen_trace_outcome(&velo__gtr, %d); "
                         "velo_gen_trace_free(&velo__gtr, %d); }\n",
                         VELO_GEN_TRACE_FAULT, VELO_GEN_TRACE_WHY_FAULT));
    }
    if (cg_gen_is_fallible(task)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "if (%s) { velo_gen_trace_outcome(&velo__gtr, %d); "
                         "velo_gen_trace_free(&velo__gtr, %d); }\n",
                         is_err, VELO_GEN_TRACE_FAIL, VELO_GEN_TRACE_WHY_FAIL));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_gen_trace_outcome(&velo__gtr, %d); "
                     "velo_gen_trace_free(&velo__gtr, %d);\n",
                     VELO_GEN_TRACE_DONE, VELO_GEN_TRACE_WHY_EXHAUST));
    return seq;
}

void
cg_gen_trace_emit_tclose_proto(cg_t *cg, const velo_ast_node_t *gen)
{
    if (!cg->trace_gen) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static void "));
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "tclose("));
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t *, int);\n"));
    cx_write(cg, seq);
}

void
cg_gen_trace_emit_tclose(cg_t *cg, const velo_ast_node_t *gen,
                         const velo_ast_node_t *const *inners, int ninners)
{
    if (!cg->trace_gen) {
        return;
    }
    /* The VM's gen_trace_close: an instance's end ends every delegation
     * level it is still pulling, innermost first. The slots are numbered in
     * PREORDER (gen_collect_dsites: an enclosing delegation loop before the
     * ones in its body), so DESCENDING is innermost first; a finished or
     * abandoned sibling's record is already freed (its exit edge wrote it),
     * and a never-allocated slot is NULL. */
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static void\n"));
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "tclose("));
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "t *velo__g, int velo__why)\n{\n"));
    for (int di = ninners - 1; di >= 0; di--) {
        cx_push(
            cg, seq,
            cx_textf(cg, "    if (velo__g->velo__d%d != (void *)0) { ", di));
        char inst[32];
        snprintf(inst, sizeof inst, "velo__g->velo__d%d", di);
        cx_push(cg, seq, cg_gen_name(cg, inners[di]));
        cx_push(cg, seq,
                cx_textf(
                    cg, VELO_MANGLE_JOINT_INTERNAL "tclose(%s, velo__why); }\n",
                    inst));
    }
    cx_push(cg, seq,
            cx_text(cg, "    velo_gen_trace_free(&velo__g->velo__tr, "
                        "velo__why);\n}\n\n"));
    cx_write(cg, seq);
}
