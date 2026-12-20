/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_par.c
 * @brief C backend: the `velo_par_` entry of a parallel comprehension's
 *        chunk task (typecheck_derive_par.c, velo/lang/par_fill.h).
 *
 * A par_fill CALL names `velo_par_<chunk>` instead of `velo_user_<chunk>`;
 * the entry takes the same parameters. When velo_par_may_fan_out() it packs
 * them into an env record and runs velo_par_fill over [0, hi) with three
 * emitted callbacks: `run` calls the chunk task over one index range under
 * its own error latch, fault site and message (those slots are per
 * translation unit, so only emitted code can read them: velo/lang/cgpar.h),
 * `open` gives a helper thread its own arena, `close` frees it. A fault
 * comes back as the lowest chunk's record and is latched on the caller's
 * slots, so it prints as the sequential loop's would. Otherwise (one core, a
 * nested job) the entry calls the chunk task once, directly.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

bool
cg_task_is_par_chunk(const velo_ast_node_t *task)
{
    static const char pfx[] = "__par" VELO_MANGLE_JOINT_INTERNAL;
    return task != NULL && task->kind == VELO_AST_TASK_DECL && task->derived &&
           task->text_len > sizeof pfx - 1 &&
           memcmp(task->text, pfx, sizeof pfx - 1) == 0;
}

/* The chunk task's arguments: @p arena for the arena, `<base><pool>` for each
 * pool, @p err for the latch, then `<base><param>` for each parameter, with
 * `lo` / `hi` (parameters 1 and 2) replaced when @p lo is non-NULL. */
static void
par_args(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *task,
         const char *arena, const char *base, const char *err, const char *lo,
         const char *hi)
{
    bool first = true;
    if (native_uses_arena(cg)) {
        cx_push(cg, seq, cx_text(cg, arena));
        first = false;
    }
    const char *ty[3];
    const char *nm[3];
    size_t np = cg_pool_prefix_rows(cg, ty, nm);
    for (size_t i = 0; i < np; i++) {
        cx_push(cg, seq,
                cx_textf(cg, "%s%s%s", first ? "" : ", ", base, nm[i]));
        first = false;
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_textf(cg, "%s%s", first ? "" : ", ", err));
        first = false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
        first = false;
        if (lo != NULL && (i == 1 || i == 2)) {
            cx_push(cg, seq, cx_text(cg, i == 1 ? lo : hi));
        } else {
            cx_push(cg, seq, cx_text(cg, base));
            cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
        }
    }
}

bool
cg_program_has_par(const cg_t *cg)
{
    const velo_ast_node_t *prog = cg->prog;
    for (size_t i = 0; prog != NULL && i < prog->items.count; i++) {
        if (cg_task_is_par_chunk(prog->items.items[i])) {
            return true;
        }
    }
    return false;
}

void
emit_par_wrapper(cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    char user[CG_CNAME_BUF_MAX];
    user_name_str(user, sizeof user, cg, cg->user_prefix, task);
    const char *sfx = user_name_bare(cg, user);
    const velo_ast_node_t *hi = task->items.items[2];
    /* A chunk with a long-lived region keeps the caller's region: it runs
     * on the caller only. */
    const bool fans =
        !cg_task_has_ll(cg, task) && cg_task_ll_dests(cg, task) == 0;
    cx_node_t *seq = cx_seq(cg);
    const char *ty[3];
    const char *nm[3];
    size_t np = cg_pool_prefix_rows(cg, ty, nm);
    if (fans) {
        cx_push(cg, seq, cx_text(cg, "typedef struct {\n"));
        for (size_t i = 0; i < np; i++) {
            cx_push(cg, seq, cx_textf(cg, "    %s%s;\n", ty[i], nm[i]));
        }
        for (size_t i = 0; i < task->items.count; i++) {
            const velo_ast_node_t *p = task->items.items[i];
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod,
                                 param_struct(cg, p), NULL, p->rtype,
                                 (int)param_ctype(cg, p), NULL));
            cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "} velo_parenv_%s;\n"
                         "typedef struct {\n"
                         "    velo_parenv_%s *velo__e;\n"
                         "    velo_arena_t *velo__arena;\n"
                         "    velo_arena_t velo__own;\n"
                         "} velo_parwk_%s;\n\n"
                         "static bool\n"
                         "velo_parrun_%s(void *velo__w, int64_t velo__lo, "
                         "int64_t velo__hi, velo_par_fault_t *velo__f)\n{\n"
                         "    velo_parwk_%s *velo__k = velo__w;\n"
                         "    velo_parenv_%s *velo__e = velo__k->velo__e;\n"
                         "    velo_error_code_t velo__perr = VELO_SUCCESS;\n"
                         "    velo_cgpar_tls_t velo__s;\n"
                         "    (void)velo__e;\n"
                         "    velo_cgpar_enter(&velo__s, &velo__perr);\n"
                         "    %s(",
                         sfx, sfx, sfx, sfx, sfx, sfx, user));
        par_args(cg, seq, task, "velo__k->velo__arena", "velo__e->",
                 "&velo__perr", "velo__lo", "velo__hi");
        cx_push(cg, seq,
                cx_textf(cg,
                         ");\n"
                         "    return velo_cgpar_leave(&velo__s, velo__perr, "
                         "velo__f);\n}\n\n"
                         "static void *\nvelo_paropen_%s(void *velo__env)\n{\n"
                         "    velo_parwk_%s *velo__k = malloc(sizeof "
                         "*velo__k);\n"
                         "    if (velo__k == NULL) {\n"
                         "        return NULL;\n    }\n"
                         "    velo__k->velo__e = velo__env;\n"
                         "    velo_arena_init(&velo__k->velo__own, 0);\n"
                         "    velo__k->velo__arena = &velo__k->velo__own;\n"
                         "    return velo__k;\n}\n\n"
                         "static void\nvelo_parclose_%s(void *velo__w)\n{\n"
                         "    velo_parwk_%s *velo__k = velo__w;\n"
                         "    velo_arena_fini(&velo__k->velo__own);\n"
                         "    free(velo__k);\n}\n\n"
                         "static const velo_par_ops_t velo_parops_%s = {\n"
                         "    velo_parrun_%s, velo_paropen_%s, "
                         "velo_parclose_%s};\n\n",
                         sfx, sfx, sfx, sfx, sfx, sfx, sfx, sfx));
    }
    cg->sig_par = true;
    cx_push(cg, seq, lower_native_signature(cg, mod, task, NULL, false));
    cg->sig_par = false;
    cx_push(cg, seq, cx_text(cg, "\n{\n"));
    if (fans) {
        cx_push(cg, seq, cx_text(cg, "    if (!velo_par_may_fan_out()) {\n"));
    }
    cx_push(cg, seq, cx_textf(cg, "%s    %s(", fans ? "    " : "", user));
    par_args(cg, seq, task, "velo__arena", "", "velo__err", NULL, NULL);
    cx_push(cg, seq, cx_text(cg, ");\n"));
    if (fans) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "        return;\n    }\n"
                         "    velo_parenv_%s velo__e = {",
                         sfx));
        bool first = true;
        for (size_t i = 0; i < np; i++) {
            cx_push(cg, seq, cx_textf(cg, "%s%s", first ? "" : ", ", nm[i]));
            first = false;
        }
        for (size_t i = 0; i < task->items.count; i++) {
            const velo_ast_node_t *p = task->items.items[i];
            cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
            first = false;
            cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "};\n"
                         "    velo_parwk_%s velo__k = {&velo__e, %s, {0}};\n"
                         "    velo_par_fault_t velo__f;\n"
                         "    if (!velo_par_fill(",
                         sfx, native_uses_arena(cg) ? "velo__arena" : "NULL"));
        cx_push(cg, seq, cx_ident(cg, hi->text, hi->text_len));
        cx_push(cg, seq,
                cx_textf(cg,
                         ", &velo_parops_%s, &velo__e, &velo__k, "
                         "&velo__f)) {\n"
                         "        velo_cgpar_raise(%s, &velo__f);\n"
                         "    }\n",
                         sfx, cg->native_has_fallible ? "velo__err" : "NULL"));
    }
    cx_push(cg, seq, cx_text(cg, "}\n\n"));
    cx_write(cg, seq);
}
