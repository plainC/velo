/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's async SPAWN lowering (split from codegen_async.c;
 * the family's overview is codegen_async.c's header, the cross-file seam
 * codegen_async_internal.h): the coroutine spawn, the per-argument
 * region copies a `spawn` makes, the by-ref channel send / request-channel
 * reply envelopes, the sync-call-to-async spawn
 * (lower_native_async_spawn_call) and the protocol-dispatch spawn, and the
 * call root. The child side of the boundary -- fulfilling its result future
 * (lower_child_future_fulfill) -- is codegen_async_fulfill.c. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (region / temp names) */
#include <string.h>

#include "velo/lang/ast.h" /* VELO_AST_RX_MAX_PARAMS */
#include "velo/lang/ast_bind.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/escape.h"      /* velo_lang_hidden_spawn_binds_fresh,
                                 VELO_LANG_LL_DEST_MAX, VELO_LANG_LL_SRC_* */
#include "velo/lang/exit_plan.h"   /* velo_lang_ll_call_t */
#include "velo/lang/extern_plan.h" /* the coroutine argument kinds */
#include "velo/lang/mangle.h"      /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/meta.h" /* velo_lang_meta_extern / _is_coroutine_extern,
                                    velo_lang_meta_priority */
#include "velo/lang/placement.h" /* velo_lang_spawn_placement */
#include "velo/lang/waits.h"     /* plan_call_hides_spawn */
#include "velo/module.h"         /* velo_module_arg_kind_t */
#include "velo/task.h"           /* VELO_TASK_KEEPALIVES_PER_HOLDER_MAX */

/* Emit a single `spawn <task>(args) inside d`: heap-allocate the child state
 * struct, mint + wire its result future when bound to @p bind_name (else the
 * child's future stays NULL), init its header, bind the call arguments into its
 * persisted param fields, then hand it to the nursery (which takes ownership +
 * queues it). */
/* The C type a coroutine extern's parameter @p p is packed from: its
 * velo_module_arg_kind_t in the recorded plan -- the one
 * answer the VM's coroutine table copies too (the former by-NAME twin of
 * compiler.c's coro_param_kind). */
static cg_ctype_t
coroutine_param_ctype(const cg_t *cg, const velo_ast_node_t *child, size_t p)
{
    const velo_lang_extern_decl_plan_t *dp = cg_extplan(cg, child);
    if (dp == NULL || !dp->coroutine || p >= dp->nparams) {
        return CT_INT;
    }
    switch ((velo_module_arg_kind_t)dp->coro_kinds[p]) {
    case VELO_MODULE_ARG_STR:
        return CT_STRING;
    case VELO_MODULE_ARG_FLOAT:
        return CT_FLOAT;
    case VELO_MODULE_ARG_BOOL:
        return CT_BOOL;
    case VELO_MODULE_ARG_CHAN:
        return CT_CHAN;
    case VELO_MODULE_ARG_INT:
        return CT_INT;
    }
    return CT_INT;
}

/* Lower `spawn <coroutine>(args) inside d` to velo_module_spawn_v: pack the
 * call arguments into a velo_module_arg_t vector (a channel / string as a
 * pointer slot; a scalar by value / bits, widened to the parameter type), then
 * spawn the module's typed task under this Domain's nursery. A coroutine is
 * fire-and-serve: the checker types the spawn None and rejects binding /
 * awaiting it, so it only ever appears as a bare statement (no result future).
 */
static cx_node_t *
lower_native_coroutine_spawn(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *child,
                             const velo_ast_node_t *call)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(child, &ext, NULL) != VELO_SUCCESS) {
        return cx_text(cg, "");
    }
    size_t argc = call->items.count;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (argc > 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "velo_module_arg_t velo__argv[%zu] = {\n", argc));
        cg->indent++;
        for (size_t i = 0; i < argc; i++) {
            const velo_ast_node_t *arg = call->items.items[i];
            cg_ctype_t pct = coroutine_param_ctype(cg, child, i);
            cx_push(cg, seq, cx_indent(cg));
            if (pct == CT_CHAN) {
                cx_push(
                    cg, seq,
                    cx_text(cg, "{VELO_MODULE_ARG_CHAN, (int64_t)(intptr_t)"));
                cx_push(cg, seq, lower_native_expr_to(cg, mod, arg, pct));
                cx_push(cg, seq, cx_text(cg, "},\n"));
            } else if (pct == CT_STRING) {
                cx_push(cg, seq,
                        cx_text(cg, "{VELO_MODULE_ARG_STR, (int64_t)(intptr_t)"
                                    "velo_cgstr_cstr_checked(velo__arena, "));
                cx_push(cg, seq, lower_native_expr_to(cg, mod, arg, pct));
                cx_push(cg, seq, cx_text(cg, ")},\n"));
            } else {
                /* int / float / bool: encode into the raw int64 slot exactly as
                 * a channel does (a float by its bit pattern via an INLINE
                 * union pun, a bool as 0/1) — self-contained, matching the VM's
                 * velo_lang_extern_pack_scalar, with no runtime-helper
                 * dependency. */
                const char *kind = pct == CT_FLOAT  ? "VELO_MODULE_ARG_FLOAT"
                                   : pct == CT_BOOL ? "VELO_MODULE_ARG_BOOL"
                                                    : "VELO_MODULE_ARG_INT";
                cx_push(cg, seq, cx_textf(cg, "{%s, ", kind));
                cx_push(cg, seq, lower_chan_encode(cg, mod, pct, arg));
                cx_push(cg, seq, cx_text(cg, "},\n"));
            }
        }
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "};\n"));
    }
    /* Checked, like the velo-task spawn below: velo_module_spawn_v returns
     * non-zero when the nursery refused the instance (the concurrent-child cap,
     * a full task registry), and the VM's OP_SPAWN_MODULE already raises on
     * exactly that. Discarding it here would have left a coroutine `@extern`
     * spawn silently dropping at the cap while the VM raised — the two backends
     * disagreeing about the same program. No parity case can reach this (it
     * needs a registered module), so nothing would have caught it. */
    cx_push(cg, seq, cx_indent(cg));
    /* A fault while the arguments were evaluated or copied (an out-of-memory
     * str copy, a division by zero) is latched, first wins: the module is not
     * spawned on the value left in the slot, as the VM raises before its
     * spawn, and the refusal fault below is the latch's no-op. */
    cx_push(
        cg, seq,
        cx_text(cg, argc > 0 ? "if (*velo__err != VELO_SUCCESS || " : "if ("));
    cx_push(cg, seq,
            cx_textf(cg, "velo_module_spawn_v(&velo__t->velo__nursery[%d], ",
                     cg_current_nursery_slot(cg)));
    /* module= / name= are emitted verbatim as the C string literals they are in
     * the source (quotes included) — matched against a registered module by
     * strcmp. The meta layer holds each to one plain C identifier
     * (velo_lang_meta_extern), so no escape differs between velo and C and no
     * lexeme can close the literal. */
    cx_push(
        cg, seq,
        cx_text_n(cg, ext.module, ext.module_len)); /* "module", incl. quotes */
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq,
            cx_text_n(cg, ext.name, ext.name_len)); /* "task", incl. quotes */
    if (argc > 0) {
        cx_push(cg, seq, cx_textf(cg, ", velo__argv, %zu) != 0) {\n", argc));
    } else {
        cx_push(cg, seq, cx_text(cg, ", NULL, 0) != 0) {\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgfault_kind(velo__err, "
                        "VELO_LANG_FAULT_SPAWN_REFUSED);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Which deep copy a spawned param's by-reference arg needs when it is
 * snapshotted into a region (the E1/E8 crossing-table cells,
 * codegen_cross.c). A PARALLEL-FOR child's shared result buffer (DEC-79-8)
 * crosses BY POINTER, uncopied — the `pfor_spawn` marker is what tells it apart
 * from an ordinary Array argument (both shapes are CT_ARRAY, so the ctype alone
 * does not), and it is the SAME flag the spawn-site gate and the VM's own
 * snapshot read (ast.h says why it is one flag on both ends of the edge).
 * Returning ARG_COPY_NONE for it is what keeps all four region sites (the
 * child-struct field, the owner's build, the adopt, the destroy) off this
 * parameter at once — param_needs_arg_region is the one predicate they all
 * read. */
static arg_copy_kind_t
param_arg_copy_kind(const cg_t *cg, const velo_ast_node_t *prm)
{
    cg_ctype_t ct = param_ctype(cg, prm);
    cg_cross_ctx_t ctx = {.ct = ct, .t = prm->rtype};
    if (prm->pfor_spawn && velo_lang_cross_pfor_shares(prm->rtype)) {
        return cg_crossing(cg, VELO_LANG_CROSS_PFOR_BUFFER,
                           ct == CT_ARRAY ? CG_CROSS_ARRAY : CG_CROSS_CONTAINER,
                           &ctx)
            .copy;
    }
    cg_cross_class_t cls = cg_cross_classify(ct, prm->rtype);
    return cg_crossing(cg, VELO_LANG_CROSS_SPAWN_ARG, cls, &ctx).copy;
}

/* True if a spawned param's by-ref arg is snapshotted into a region (see
 * param_arg_copy_kind). The owner-side region build, the child struct's region
 * field, the child's adopt, and its terminate destroy all key off this; the
 * program-level program_spawns_byref_arg (codegen_feature_spawn.c) widens the
 * region.h include gate on it.
 *
 * FOUR SITES, ONE SET — and all four must also agree on the AXIS that decides
 * whether the task has them at all, which is the CHILD axis
 * (task_is_child_shape), never `!is_owner`: an owner-child whose member
 * moves without the adopt and the destroy is filled by the spawner and never
 * claimed or released. If you add a fifth site, add it here too. */
bool
param_needs_arg_region(const cg_t *cg, const velo_ast_node_t *prm)
{
    return param_arg_copy_kind(cg, prm) != ARG_COPY_NONE;
}

/* The child-struct field / owner handle for a spawned param's snapshot region:
 * `<param>___I___rgn`. The ___I___ internal joint is lexer-unforgeable, so it
 * never collides with a source identifier or with another param. */
int
spawn_arg_region_name(const char *param, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(param, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "rgn", base);
}

/* The task-struct field for a by-ref binding's per-binding region SLOT:
 * `<name>___I___brgn` (see collect_region_slot_bindings). A DIFFERENT suffix
 * from a spawn param's `___I___rgn`, so a param and a same-named binding can
 * coexist in one struct. */
int
binding_region_name(const char *bind, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(bind, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "brgn", base);
}

/* The task-struct field holding a received-channel binding's pool hold index
 * (`<name>___I___bchn`, see collect_chan_hold_bindings). */
int
binding_chan_hold_name(const char *bind, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(bind, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "bchn", base);
}

/* Push `velo_region_arena(velo__ch-><param>___rgn)` — the arena the owner
 * deep-copies a by-ref spawn arg INTO (the snapshot destination). */
static void
push_arg_region_arena(cg_t *cg, cx_node_t *seq, const char *rdup, uint32_t rlen)
{
    cx_push(cg, seq, cx_text(cg, "velo_region_arena(velo__ch->"));
    cx_push(cg, seq, cx_ident(cg, rdup, rlen));
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* On a region-create OOM while snapshotting a by-ref arg: destroy every by-ref
 * param region built so far for THIS child (created ones are set; the rest are
 * NULL from calloc — velo_region_destroy is NULL-safe and state-agnostic), free
 * the child, and abort to terminate. Uniform across every create-check in the
 * spawn (the same field set each time), so it never leaks a sibling region — a
 * tighter degradation than the existing partial-spawn abort. */
static void
emit_spawn_regions_destroy(cg_t *cg, cx_node_t *seq,
                           const velo_ast_node_t *child)
{
    for (size_t p = 0; p < child->items.count; p++) {
        const velo_ast_node_t *prm = child->items.items[p];
        if (!param_needs_arg_region(cg, prm)) {
            continue;
        }
        char rn[CG_FOR_TEMP_NAME_MAX];
        int m = spawn_arg_region_name(prm->text, prm->text_len, rn, sizeof rn);
        const char *rdup = cx_intern(cg, rn, (uint32_t)m);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_region_destroy(velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, rdup, (uint32_t)m));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
}

/* Free a child that was minted and header-initialised but never published:
 * an owner-shaped child (messaging tier) first gives back the mailbox ring its
 * header init allocated, then the plain free. ONE copy for every
 * unspawn site after the header init. */
static void
emit_spawn_child_free(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *child)
{
    if (task_is_owner_shape(cg, child->mod_id, child)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo_task_mailbox_destroy(&velo__ch->"
                            "velo__header.mailbox);\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    free(velo__ch);\n"));
}

static void
emit_spawn_region_oom_cleanup(cg_t *cg, cx_node_t *seq,
                              const velo_ast_node_t *child)
{
    emit_spawn_regions_destroy(cg, seq, child);
    emit_spawn_child_free(cg, seq, child);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
}

/* The VALUE a spawn argument copies from: @p override when the caller supplied
 * one, else @p arg lowered to @p param's ctype and type (a `T | None`
 * parameter names its None by its type). One place, because
 * emit_native_spawn_arg pushes the value at three per-ctype sites and a
 * fourth reader would drift. */
static cx_node_t *
push_spawn_arg_value(cg_t *cg, uint16_t mod, const velo_ast_node_t *arg,
                     const velo_ast_node_t *param, cg_ctype_t pt,
                     cx_node_t *override)
{
    if (override != NULL) {
        return override;
    }
    return lower_native_expr_to_t(cg, mod, arg, pt,
                                  param->a != NULL ? param->a->rtype : NULL);
}

/* Bind one spawn argument into the child. A scalar / handle / str param stores
 * the arg directly (a str is immutable — sharing the parent's is safe). A
 * by-ref param is SNAPSHOTTED: the owner creates a region, deep-copies the arg
 * into it (the SAME per-ctype helper the child-entry privatisation used, but
 * destination = the region's arena), detaches it, and hands both the copy
 * pointer and the region to the child (which adopts + frees it). The copy
 * happens NOW, on the owner thread, so a later parent mutation of the arg
 * cannot reach the child.
 *
 * @p arg_override, when non-NULL, is the C EXPRESSION to copy from in place of
 * lowering @p arg — the one thing a protocol dispatch needs that an
 * ordinary spawn does not: the `self` it hands the chosen child is that
 * receiver's velo_cgproto `obj` CAST to the arm's concrete struct, which no AST
 * node spells. @p arg is then read only for its position; everything else (the
 * region, the per-ctype copy helper, the detach) is the identical path, which
 * is why this is an override of one push rather than a second emitter.
 *
 * @p borrow_handles, threaded from lower_native_async_spawn_
 * call's own parameter of the same name, is the ONLY thing that changes for
 * a Socket/File param: false (an ordinary spawn) still MOVES the pool-array
 * slot, as for any spawn; true (a sync-call-to-async hidden
 * spawn) stores the raw pointer and stops there — no pool_move call is
 * emitted at all, so the handle stays owned by whichever pool already held
 * it. Every other ctype's copy kind is unaffected by the flag.
 *
 * @p struct_borrow is true for a STRUCT
 * parameter of a sync-call-to-async hidden spawn — the method's `self`, or
 * any struct parameter — when struct_param_cross_mode (codegen.c)
 * answered CG_RECV_BORROW for it; never for an ordinary (non-hidden)
 * spawn, which always deep-copies regardless (an explicit `spawn` does not
 * suspend its caller, so a borrow there would be a genuine data race, not
 * merely an unproven one). When true it forces @p kind to ARG_COPY_NONE
 * below, which is already exactly the shape a borrow needs: a bare pointer
 * assignment, no region, no copy helper — the same code the handle arm
 * (byref_copy_kind's own ARG_COPY_NONE answer for an `@extern` handle)
 * already emits for the identical reason, one ctype over.
 *
 * A List/Set/Dict PARAMETER sets it too when container_param_cross_mode
 * answers BORROW (written through, or read beside a written borrow); a
 * read-only one keeps `param_arg_copy_kind`'s ordinary deep copy. */
static void
emit_native_spawn_arg(cg_t *cg, cx_node_t *seq, uint16_t mod,
                      const velo_ast_node_t *child,
                      const velo_ast_node_t *param, const velo_ast_node_t *arg,
                      cx_node_t *arg_override, bool borrow_handles,
                      bool struct_borrow)
{
    arg_copy_kind_t kind =
        struct_borrow ? ARG_COPY_NONE : param_arg_copy_kind(cg, param);
    cg_ctype_t pt = param_ctype(cg, param);
    if (kind == ARG_COPY_NONE) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq,
                push_spawn_arg_value(cg, mod, arg, param, pt, arg_override));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        /* A field the checker LENT (arg->spawn_borrow, DEC-1573-1 (b))
         * stays in the spawner's pool like a hidden spawn's handle. */
        bool lent = arg != NULL && arg->spawn_borrow;
        if (!borrow_handles && !lent && (pt == CT_SOCKET || pt == CT_FILE)) {
            /* MOVED, not shared. The checker (mark_moved_spawn_
             * args) has already proved the parent never reads this binding
             * again, so its own embedded pool must stop owning the fd too —
             * otherwise both the parent's and this child's terminate would
             * close/free the same struct. Reuses the region-OOM cleanup path
             * (both leave the child struct as the only thing to unwind): on
             * an OOM growing the CHILD pool's array, the handle stays put in
             * the parent's own pool (pool_move leaves both sides untouched
             * on failure), so nothing here is left half-transferred.
             *
             * skipped ENTIRELY when @p borrow_handles is true —
             * the hidden sync-call-to-async child's `velo__ch-><param>`
             * assignment right above is the whole story: a raw copy of the
             * pointer, still owned by whichever pool it already lives in.
             * No pool_move call is emitted, so nothing here ever searches
             * (and fails to find it in) this child's own, never-populated
             * pool array.
             *
             * guarded on non-NULL, mirroring vm.c's VELO_OP_SPAWN
             * arm (`slot->as.sock/file != NULL`) — a Socket/File PARAMETER is
             * never optional today (no Optional[T]; a sum type's members are
             * struct-only, so neither can ride one), so this is currently
             * unreachable on the checked path, the same "nothing enforces
             * that here" posture the VM comment names. Kept symmetric anyway:
             * unguarded, a NULL arg here would reach velo_lang_socket_pool_
             * move/velo_lang_file_pool_move, which pushes it into the child
             * pool and then dereferences it (`s->owner = to`) — a crash
             * instead of a graceful no-op. */
            const char *pool =
                pt == CT_SOCKET ? "velo__sockets" : "velo__files";
            const char *fn = pt == CT_SOCKET ? "velo_lang_socket_spawn_move"
                                             : "velo_lang_file_pool_move";
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo__ch->"));
            cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
            cx_push(cg, seq, cx_text(cg, " != NULL) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "    if (!%s(%s, &velo__ch->%s, velo__ch->",
                             fn, pool, pool));
            cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
            cx_push(cg, seq, cx_text(cg, ")) {\n"));
            emit_spawn_region_oom_cleanup(cg, seq, child);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    }\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        return;
    }
    char rn[CG_FOR_TEMP_NAME_MAX];
    int mm = spawn_arg_region_name(param->text, param->text_len, rn, sizeof rn);
    uint32_t rlen = (uint32_t)mm;
    const char *rdup = cx_intern(cg, rn, rlen);
    /* region = velo_region_create(0); if NULL -> cleanup. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo__ch->"));
    cx_push(cg, seq, cx_ident(cg, rdup, rlen));
    cx_push(cg, seq, cx_text(cg, " = velo_region_create(0);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__ch->"));
    cx_push(cg, seq, cx_ident(cg, rdup, rlen));
    cx_push(cg, seq, cx_text(cg, " == NULL) {\n"));
    emit_spawn_region_oom_cleanup(cg, seq, child);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    /* A value behind a protocol that holds a File / Socket is refused by the
     * copy (velo_cgrefuse_proto, DEC-ND-6): clear the note first, read it
     * after. */
    bool refuses = (kind == ARG_COPY_CGPROTO || kind == ARG_COPY_STRUCT) &&
                   program_has_refusal_capable(cg);
    if (refuses) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_cgcross_open(false);\n"));
    }
    /* velo__ch-><param> = <copy>(velo_region_arena(...region...), <arg>[,
     * seen]); */
    if (kind == ARG_COPY_CONTAINER_REC) {
        const velo_ast_node_t *es = container_elem_struct_of(param->rtype);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo_cgdict_ii *velo__seen = "
                            "velo_cgdict_ii_new("));
        push_arg_region_arena(cg, seq, rdup, rlen);
        cx_push(cg, seq,
                cx_text(cg, ", (const int64_t *)0, (const int64_t *)0, "
                            "0);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, es->mod_id, es,
                             container_copy_pfx(pt), NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec("));
        push_arg_region_arena(cg, seq, rdup, rlen);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                push_spawn_arg_value(cg, mod, arg, param, pt, arg_override));
        cx_push(cg, seq, cx_text(cg, ", velo__seen);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else if (kind == ARG_COPY_CONTAINER_CC) {
        /* a container no flat dup copies (a container of
         * containers / of str Dict values / of containers of structs) --
         * the minted copy generator's CROSSING helper into the region,
         * under a fresh seen map so aliases inside the argument stay
         * aliases in the child's copy. */
        char ccn[CG_CNAME_BUF_MAX];
        if (!cg_copy_minted_name(cg, param->rtype, CG_COPY_CROSSING, ccn,
                                 sizeof ccn)) {
            cg_fail(cg, param, VELO_CG_UNSUPPORTED,
                    "a container spawn arg has no minted copy");
            return;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
        cx_push(cg, seq,
                cx_textf(cg, " = %s(",
                         cx_intern(cg, ccn, (uint32_t)strlen(ccn) + 1)));
        push_arg_region_arena(cg, seq, rdup, rlen);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                push_spawn_arg_value(cg, mod, arg, param, pt, arg_override));
        cx_push(cg, seq, cx_text(cg, ", velo_cgdict_ii_new("));
        push_arg_region_arena(cg, seq, rdup, rlen);
        cx_push(cg, seq,
                cx_text(cg, ", (const int64_t *)0, (const int64_t *)0, "
                            "0));\n"));
    } else if (kind == ARG_COPY_CONTAINER_DC) {
        /* A GUARD, NOT SUPPORT: the DEEP-mode helper is the DEEPCOPY edge's
         * alone (cross_deepcopy) -- a spawn argument's cell
         * answers the CROSSING mode. */
        cg_fail(cg, arg, VELO_CG_UNSUPPORTED,
                "internal: a deepcopy-only container copy reached a spawn "
                "argument");
    } else {
        const char *array_dt = NULL;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, param->text, param->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        if (kind == ARG_COPY_STRUCT) {
            const velo_ast_node_t *sd = nominal_decl(param->rtype);
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_copy_cname,
                                 sd != NULL ? sd->mod_id : 0, sd, NULL,
                                 param->rtype, 0, NULL));
        } else if (kind == ARG_COPY_CGPROTO) {
            cx_push(cg, seq, cx_text(cg, "velo_cgproto_copy"));
        } else if (kind == ARG_COPY_TUPLE) {
            /* The per-shape helper emitted beside the typedef; the gate
             * admitted only shapes tup_cname_buf renders, so a miss here is
             * a drifted gate — fail loudly. */
            char tun[CG_CNAME_BUF_MAX];
            if (!tup_cname_buf(cg, param->rtype, tun, sizeof tun)) {
                cg_fail(cg, param, VELO_CG_UNSUPPORTED,
                        "a tuple spawn arg could not be named natively");
                return;
            }
            /* cx_intern NUL-terminates; the +1 is now redundant, not load-
             * bearing (kept only to avoid churning working call sites). */
            cx_push(cg, seq,
                    cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "copy",
                             cx_intern(cg, tun, (uint32_t)strlen(tun) + 1)));
        } else if (kind == ARG_COPY_CLOSURE) {
            /* A function value (p17): its record re-minted in
             * the region through the signature's dispatcher
             * (velo_cgclosure_copy_<m>, the forward block), which reads the
             * per-lambda copy off the record's layout word; a capture-less
             * static record comes back as itself. The E1 cell COPIES, so a
             * heap capture is private to the child from here on. */
            cx_push(cg, seq,
                    cx_textf(cg, "velo_cgclosure_copy_%s",
                             fn_mangle_of(cg, param->rtype)));
        } else if (kind == ARG_COPY_CONTAINER_FN) {
            /* A List / Dict of function values (p36): the
             * signature's per-element dup, which re-mints every record. */
            cx_push(
                cg, seq,
                cx_textf(cg, "%s%s", container_fn_dup_pfx(pt),
                         fn_mangle_of(cg, container_elem_type_of(
                                              tsubst_resolve(param->rtype)))));
        } else if (kind == ARG_COPY_ARRAY) {
            /* THE one crossing copy (velo_cgarray_copy, cgarray.h). Its
             * element format goes BETWEEN the arena and the value — the
             * descriptor does not carry one — so the dtype token is pushed
             * into the shared argument tail below rather than this arm
             * writing a second copy of it. */
            array_dt = cg_array_dtype_name(param->rtype);
            if (array_dt == NULL) {
                cg_fail(cg, param, VELO_CG_UNSUPPORTED,
                        "an Array spawn arg could not be named natively");
                return;
            }
            cx_push(cg, seq, cx_text(cg, "velo_cgarray_copy"));
        } else { /* ARG_COPY_CONTAINER_DUP */
            /* An ARRAY-element container's dup takes the element format in
             * the SAME position the bare-array copy above takes it, so it
             * rides the shared argument tail rather than a second spelling
             * (container_dup_dtype_name is the one owner of the decision;
             * NULL for every other element kind, which writes nothing). */
            array_dt = container_dup_dtype_name(param->rtype);
            cx_push(cg, seq,
                    cx_text(cg, container_dup_fn(pt, container_elem_ctype_of(
                                                         param->rtype))));
        }
        cx_push(cg, seq, cx_text(cg, "("));
        push_arg_region_arena(cg, seq, rdup, rlen);
        cx_push(cg, seq, cx_text(cg, ", "));
        if (array_dt != NULL) {
            cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", array_dt));
        }
        cx_push(cg, seq,
                push_spawn_arg_value(cg, mod, arg, param, pt, arg_override));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    if (refuses) {
        /* Latch the refusal as the spawn's fault: the statement's own fault
         * guard below drops the region and the child and stamps the site, as
         * for an argument expression that faulted. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo_cgcross_close()) {\n"
                            "    velo_cgcross_fault(\"spawn argument\", "
                            "velo__err);\n}\n"));
    }
    /* Seal: ownership transfers to the child, which adopts at first entry. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_region_detach(velo__ch->"));
    cx_push(cg, seq, cx_ident(cg, rdup, rlen));
    cx_push(cg, seq, cx_text(cg, ");\n"));
}

/* The wrapper push_byref_copy_call puts around the copied value to open the
 * channel element's refusal window once the value is evaluated (set by
 * push_chan_env_build_open, taken by the next copy it emits). */
static const char *g_elem_arm;

/* @ref push_byref_copy_call (codegen_async_internal.h). */
void
push_byref_copy_call(cg_t *cg, cx_node_t *seq, uint16_t mod,
                     arg_copy_kind_t kind, cg_ctype_t ct,
                     const struct velo_lang_type *t, const velo_ast_node_t *v,
                     const char *arena)
{
    if (kind == ARG_COPY_NONE) {
        /* An `@extern` handle: a bare C-owned pointer, SHARED by
         * value as the VM's typed copy shares it -- there is no copy to make
         * (a channel element's only NONE answer: a string answers STR there,
         * copy_str is true). */
        cx_push(cg, seq, lower_native_expr_to(cg, mod, v, ct));
        return;
    }
    if (kind == ARG_COPY_CONTAINER_REC) {
        const velo_ast_node_t *es = container_elem_struct_of(t);
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, es->mod_id, es,
                             container_copy_pfx(ct), NULL, 0, NULL));
        cx_push(cg, seq,
                cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "rec(%s, ", arena));
        cx_push(cg, seq, lower_native_expr_to(cg, mod, v, ct));
        cx_push(cg, seq,
                cx_textf(cg,
                         ", velo_cgdict_ii_new(%s, (const int64_t *)0, "
                         "(const int64_t *)0, 0))",
                         arena));
        return;
    }
    if (kind == ARG_COPY_CONTAINER_DC || kind == ARG_COPY_CONTAINER_CC) {
        /* the minted copy generator's helper in the
         * kind's mode, under a FRESH seen map (aliases inside the value
         * stay aliases). */
        char dcn[CG_CNAME_BUF_MAX];
        if (!cg_copy_minted_name(
                cg, t,
                kind == ARG_COPY_CONTAINER_DC ? CG_COPY_DEEP : CG_COPY_CROSSING,
                dcn, sizeof dcn)) {
            cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                    "a deep-copied container could not be named natively");
            return;
        }
        cx_push(cg, seq,
                cx_textf(cg, "%s(%s, ",
                         cx_intern(cg, dcn, (uint32_t)strlen(dcn) + 1), arena));
        cx_push(cg, seq, lower_native_expr_to(cg, mod, v, ct));
        cx_push(cg, seq,
                cx_textf(cg,
                         ", velo_cgdict_ii_new(%s, (const int64_t *)0, "
                         "(const int64_t *)0, 0))",
                         arena));
        return;
    }
    /* The dtype argument an Array copy (or an Array-element container's
     * dup) takes between the arena and the value. */
    const char *dt = NULL;
    if (kind == ARG_COPY_STRUCT) {
        const velo_ast_node_t *sd = nominal_decl(t);
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_copy_cname,
                             sd != NULL ? sd->mod_id : 0, sd, NULL, t, 0,
                             NULL));
    } else if (kind == ARG_COPY_CGPROTO) {
        cx_push(cg, seq, cx_text(cg, "velo_cgproto_copy"));
    } else if (kind == ARG_COPY_TUPLE) {
        /* The per-shape helper; the gate admitted only shapes tup_cname_buf
         * renders, so a miss is a drifted gate — fail loudly. */
        char tun[CG_CNAME_BUF_MAX];
        if (!tup_cname_buf(cg, t, tun, sizeof tun)) {
            cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                    "a copied tuple could not be named natively");
            return;
        }
        cx_push(cg, seq,
                cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "copy",
                         cx_intern(cg, tun, (uint32_t)strlen(tun) + 1)));
    } else if (kind == ARG_COPY_CLOSURE) {
        /* A function value: its record through the
         * signature's dispatcher, which reads the per-lambda copy off the
         * record's layout word; a capture-less static record is itself. */
        cx_push(cg, seq,
                cx_textf(cg, "velo_cgclosure_copy_%s", fn_mangle_of(cg, t)));
    } else if (kind == ARG_COPY_CONTAINER_FN) {
        /* A List / Dict of function values: the signature's per-element
         * dup, which re-mints every record. */
        cx_push(cg, seq,
                cx_textf(cg, "%s%s", container_fn_dup_pfx(ct),
                         fn_mangle_of(cg, container_elem_type_of(t))));
    } else if (kind == ARG_COPY_ARRAY) {
        dt = cg_array_dtype_name(t);
        if (dt == NULL) {
            cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                    "a copied Array could not be named natively");
            return;
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgarray_copy"));
    } else if (kind == ARG_COPY_STR) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_dup"));
    } else { /* ARG_COPY_CONTAINER_DUP */
        /* A `List[Array[…]]` element: its dup takes the
         * element format in the same position every array helper takes it
         * (container_dup_dtype_name, NULL for every other element). */
        dt = container_dup_dtype_name(t);
        cx_push(cg, seq,
                cx_text(cg, container_dup_fn(ct, container_elem_ctype_of(t))));
    }
    cx_push(cg, seq, cx_textf(cg, "(%s, ", arena));
    if (dt != NULL) {
        cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", dt));
    }
    /* The element's refusal window opens once the value is evaluated, so a
     * copy made while evaluating it sees no window. */
    const char *arm = g_elem_arm;
    g_elem_arm = NULL;
    if (arm != NULL) {
        cx_push(cg, seq, cx_textf(cg, "%s(", arm));
    }
    cx_push(cg, seq, lower_native_expr_to(cg, mod, v, ct));
    if (arm != NULL) {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* @ref push_byref_copy_call_armed (codegen_async_internal.h). */
void
push_byref_copy_call_armed(cg_t *cg, cx_node_t *seq, uint16_t mod,
                           arg_copy_kind_t kind, cg_ctype_t ct,
                           const struct velo_lang_type *t,
                           const velo_ast_node_t *v, const char *arena,
                           const char *arm)
{
    g_elem_arm = arm;
    push_byref_copy_call(cg, seq, mod, kind, ct, t, v, arena);
    g_elem_arm = NULL;
}

/* Push the deep copy of a by-reference value @p v (static type @p t, ctype
 * @p ct) INTO the region held by C variable `velo__rgn`, using the same
 * per-shape helper the spawn-arg snapshot and the result fulfill use
 * (push_byref_copy_call, the mechanism `.deepcopy()` shares).
 * A sum/protocol yields a velo_cgproto BY VALUE, so the caller stores it
 * through a region-allocated slot; every other shape yields a pointer into the
 * region. The two guards below are this CHANNEL edge's own. */
static void
push_region_copy_expr(cg_t *cg, cx_node_t *seq, uint16_t mod,
                      arg_copy_kind_t kind, cg_ctype_t ct,
                      const struct velo_lang_type *t, const velo_ast_node_t *v)
{
    if (kind == ARG_COPY_CONTAINER_DC) {
        /* A GUARD, NOT SUPPORT: deepcopy-only (cross_deepcopy);
         * the E7 cell answers the CROSSING mode (ARG_COPY_CONTAINER_CC,
         * which push_byref_copy_call below performs). */
        cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                "internal: a deepcopy-only container copy reached the channel "
                "send copy");
        return;
    }
    if (kind == ARG_COPY_CONTAINER_FN) {
        /* A GUARD, NOT SUPPORT: a function value NESTED in a container is
         * refused at any depth by the checker (chan_elem_boundary_ok's
         * tc_type_reaches_func walk); only a bare pure function value
         * (ARG_COPY_CLOSURE) is a channel element. */
        cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                "internal: a function value nested in a channel element "
                "reached the channel send copy");
        return;
    }
    if (kind == ARG_COPY_ARRAY) {
        /* A GUARD, NOT SUPPORT, and the distinction is the point. This
         * function is the CHANNEL SEND's copy (its only callers are in
         * lower_chan_byref_send); the spawn ARGUMENT has its own emitter,
         * emit_native_spawn_arg. `byref_copy_kind` answers ARG_COPY_ARRAY for
         * any CT_ARRAY, but a bare `Chan[Array[…]]` ELEMENT is refused by the
         * checker's array_fence, so no program reaches here.
         *
         * It is written as a loud failure rather than as a copy because an
         * emitter arm nothing can reach is an arm nothing can PIN — a
         * codegen-parity case cannot exercise what the gate declines — and a
         * plausible-looking unreachable copy is indistinguishable from working
         * support when someone later widens the channel fence. (Proven dead:
         * an `abort()` planted here left the whole suite green.) When a
         * Chan[Array] is admitted, this guard goes and the shared mechanism's
         * ARRAY arm (push_byref_copy_call, pinned by `.deepcopy()`) copies
         * it, in the same commit. */
        cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                "an Array/Tensor channel element does not cross a channel "
                "boundary natively yet (as a struct field, a spawn argument or "
                "a spawned result it does cross a task boundary)");
        return;
    }
    push_byref_copy_call(cg, seq, mod, kind, ct, t, v,
                         "velo_region_arena(velo__rgn)");
}

/* Open the BY-REFERENCE payload build every value-shipping channel op shares
 * — a by-ref `send`, an `ask`'s request, a `reply`'s answer:
 * a fresh region, @p v deep-copied into it by the E7 cell's mechanism for the
 * payload type (@p pt / @p pct), and a velo_cgchan_env naming both, sealed.
 *
 * Emits `velo_cgchan_env *velo__env` and LEAVES OPEN, indent bumped, the
 * `else {` of its NULL test, so the caller emits what is done with a built
 * envelope and closes it with one `}`: on OOM the region is destroyed and
 * `velo__env` is NULL (the caller's own OOM posture follows the close). The
 * envelope SHELL is heap memory (@p env_in_region false: a channel slot,
 * freed by its receiver or the slot destructor) or region memory (@p
 * env_in_region true: a reply, whose region the asker adopts or the reply
 * future's last release reclaims — so the shell must die with the region
 * and nothing frees it separately). Returns false (cg failed) only when a
 * tuple payload cannot be named. */
bool
push_chan_env_build_open(cg_t *cg, cx_node_t *seq, uint16_t mod,
                         const struct velo_lang_type *pt, cg_ctype_t pct,
                         const velo_ast_node_t *v, bool env_in_region)
{
    /* the same cell the gate's chan_payload_crosses_
     * boundary_ok already proved admits this payload (codegen_cross.c), read
     * again here only for its MECHANISM (.copy) — the gate and this emitter
     * cannot drift apart on which payloads are by-ref, because both read the
     * payload's own ctype/type. */
    cg_cross_ctx_t cctx = {.ct = pct, .t = pt};
    arg_copy_kind_t kind = cg_crossing(cg, VELO_LANG_CROSS_CHAN_ELEM,
                                       cg_cross_classify(pct, pt), &cctx)
                               .copy;
    /* A value behind a protocol that holds a File / Socket / Chan / shared
     * collection is refused by the copy (velo_cgrefuse_proto, DEC-ND-6):
     * the window opens before the copy and is read after it. */
    const bool refuses =
        (kind == ARG_COPY_CGPROTO || kind == ARG_COPY_STRUCT) &&
        program_has_refusal_capable(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_region_t *velo__rgn = velo_region_create(0);\n"));
    /* a `T | None` record crosses by value (its E7 cell shares the slot),
     * but at 16 bytes it does not fit one: it rides the envelope as is */
    bool opt = pct == CT_OPTIONAL;
    bool byval = kind == ARG_COPY_CGPROTO || kind == ARG_COPY_TUPLE || opt;
    char sslot[CG_CNAME_BUF_MAX];
    if ((kind == ARG_COPY_TUPLE || opt) &&
        !chan_byval_payload_cname_buf(cg, pt, sslot, sizeof sslot)) {
        cg_fail(cg, v, VELO_CG_UNSUPPORTED,
                "a channel tuple or optional element could not be named "
                "natively");
        return false;
    }
    if (byval) {
        /* A by-VALUE element (a {tag, obj} velo_cgproto, a per-shape tuple,
         * an optional record) needs a slot of its own in the region — that
         * keeps the envelope's value one uniform `void *` for every element
         * shape. Allocated BEFORE the envelope so a failure here joins the
         * single OOM path below, rather than publishing a NULL the receiver
         * would dereference. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(
            cg, seq,
            cx_textf(cg,
                     "%s *velo__pv = velo__rgn != NULL "
                     "? velo_region_alloc(velo__rgn, "
                     "sizeof *velo__pv) : NULL;\n",
                     kind == ARG_COPY_CGPROTO
                         ? "velo_cgproto"
                         : cx_intern(cg, sslot, (uint32_t)strlen(sslot) + 1)));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgchan_env *velo__env = %s != NULL "
                     "? %s : NULL;\n",
                     byval ? "velo__pv" : "velo__rgn",
                     env_in_region
                         ? "velo_region_alloc(velo__rgn, sizeof *velo__env)"
                         : "malloc(sizeof *velo__env)"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__env == NULL) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    velo_region_destroy(velo__rgn);\n"));
    if (cg->chan_send_reserved) {
        /* A RESERVED send whose envelope failed: the slot
         * goes back (an ask reserves AFTER this build, so its flag is off). */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo_chan_send_unreserve(velo__sch);\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo__env->velo__rgn = velo__rgn;\n"));
    /* The copy counts a reference to every Chan member it shares into the
     * envelope (velo_chan_copy_share, reached from the per-shape copy
     * helpers): the value may outlive every other holder of the channel.
     * The window also spans the value's own evaluation; a copy made there
     * counts a reference the envelope releases with the rest. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo__env->velo__held = NULL;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo__env->velo__note = NULL;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_chan_pool_t **velo__hprev = "
                        "velo_chan_copy_hold(&velo__env->velo__held);\n"));
    if (refuses) {
        g_elem_arm = kind == ARG_COPY_CGPROTO ? "velo_cgcross_arm_proto"
                                              : "velo_cgcross_arm_ptr";
    }
    if (byval) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "*velo__pv = "));
        if (opt) {
            cx_push(cg, seq, lower_native_expr_to_t(cg, mod, v, pct, pt));
        } else {
            push_region_copy_expr(cg, seq, mod, kind, pct, pt, v);
        }
        g_elem_arm = NULL;
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__env->velo__v = velo__pv;\n"));
    } else {
        cx_push(cg, seq, cx_indent(cg));
        /* The envelope slot is a plain `void *`: a `const T *` @extern
         * handle (name="const char *") would DISCARD its qualifier on the
         * bare assignment (-Wdiscarded-qualifiers, fatal under
         * codegen_parity.cflags). Only a bare handle element can
         * carry one (a List / struct / sum is our own non-const pointer), so
         * the (void *) cast is limited to it and any other element keeps the
         * type check. The typed read-back (void * -> the bound name's
         * pointer type) restores the qualifier implicitly. */
        bool handle =
            pt != NULL && velo_lang_type_is_extern_handle(tsubst_resolve(pt));
        cx_push(cg, seq,
                cx_text(cg, handle ? "velo__env->velo__v = (void *)("
                                   : "velo__env->velo__v = ("));
        push_region_copy_expr(cg, seq, mod, kind, pct, pt, v);
        g_elem_arm = NULL;
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "(void)velo_chan_copy_hold(velo__hprev);\n"));
    if (refuses && env_in_region) {
        /* A reply refused: the replier goes on, the note rides the reply to
         * the asker, which faults with it (the VM's result holder note). */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo_cgcross_close()) {\n"
                            "    velo__env->velo__note = velo_cgcross_keep("
                            "velo_region_alloc(velo__rgn, "
                            "sizeof(velo_lang_cross_what_t)));\n}\n"));
    } else if (refuses) {
        /* The refusal is the operation's fault: the caller's latched arm
         * frees the envelope, as for a value that faulted while built. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo_cgcross_close()) {\n"
                            "    velo_cgcross_fault(\"channel element\", "
                            "velo__err);\n}\n"));
    }
    /* Seal: ownership transfers with the envelope. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_region_detach(velo__rgn);\n"));
    return true;
}

/* Lower `send(ch, v)` for a BY-REFERENCE element: snapshot the value into a
 * fresh region, publish {region, copy} through a heap envelope whose pointer is
 * the channel's raw slot, and arm the channel's undelivered-slot destructor so
 * anything never received is freed at the minting task's teardown.
 *
 * The channel expression is evaluated ONCE into a local (it is named three
 * times here). On OOM the value is dropped after freeing whatever was built —
 * deliberately matching the scalar send, whose velo_chan_send_raw result is
 * likewise discarded; a channel send has no failure channel of its own. */
cx_node_t *
lower_chan_byref_send(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *chn = n->items.items[0];
    const velo_ast_node_t *v = n->items.items[1];
    const struct velo_lang_type *et = container_elem_type_of(chn->rtype);
    cg_ctype_t ect = container_elem_ctype_of(chn->rtype);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "struct velo_chan *velo__sch = "));
    cx_push(cg, seq, lower_native_expr(cg, mod, chn));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    /* LATCH-FIRST, twice. A faulted CHANNEL expression is its
     * fault edge's NULL — skip the whole build, which names it three times,
     * and the value too (the VM never evaluates it). A faulted VALUE is the
     * fault edge's empty singleton, so the send below refuses it rather than
     * publish it to a live receiver; the envelope is freed exactly as on a
     * refused send. */
    const bool latch = cg->native_has_fallible;
    /* A RESERVED send (the bounded-send park took the slot):
     * the push consumes the reservation; every arm that does not push —
     * latched, closed, envelope OOM — gives it back, or the channel would
     * read full forever. */
    const bool reserved = cg->chan_send_reserved;
    const char *unreserve =
        reserved ? "velo_chan_send_unreserve(velo__sch);\n" : "";
    if (latch) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
        cg->indent++;
    }
    if (cg->native_has_chan_close) {
        /* Close-aware (the program contains a close): fault with the VM's
         * exact code and skip the whole region/envelope build. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo_chan_is_closed(velo__sch)) {\n"));
        if (reserved) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, cx_text(cg, unreserve));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                            "VELO_ERROR_CHAN_CLOSED, "
                            "VELO_LANG_FAULT_CHAN_SEND_CLOSED);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "} else {\n"));
        cg->indent++;
    }
    if (!push_chan_env_build_open(cg, seq, mod, et, ect, v,
                                  /*env_in_region=*/false)) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_chan_set_slot_dtor(velo__sch, "
                        "velo_cgchan_env_free);\n"));
    cx_push(cg, seq, cx_indent(cg));
    if (latch && reserved) {
        /* The latched arm must give the slot back and skip the push: two
         * arms rather than the `||` below, so the unreserve runs only there. */
        cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, cx_text(cg, unreserve));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo_cgchan_env_free("
                            "(int64_t)(intptr_t)velo__env);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "} else if ("));
    } else if (latch) {
        cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS ||\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    "));
    } else {
        cx_push(cg, seq, cx_text(cg, "if ("));
    }
    cx_push(cg, seq,
            cx_text(cg, reserved ? "!velo_chan_send_reserved_raw(velo__sch, "
                                   "(int64_t)(intptr_t)velo__env)) {\n"
                                 : "!velo_chan_send_raw(velo__sch, "
                                   "(int64_t)(intptr_t)velo__env)) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgchan_env_free("
                        "(int64_t)(intptr_t)velo__env);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    if (cg->native_has_chan_close) {
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    if (latch) {
        cg->indent--;
        if (reserved) {
            /* The outer latched arm skipped the whole send: give the slot
             * back (today unreachable — the park emitter bails on a latched
             * fault before its label and the gate keeps the channel a bare
             * name, so nothing latches between reserve and send — but the
             * balance must not rest on that invariant alone). */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, cx_text(cg, unreserve));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Lower `reply(ch, v)` — statement position only, inside a
 * task state machine (velo__t's request state is in scope: a reply rides the
 * async classification, node_has_async_impl). The VM's order exactly: the
 * value is built FIRST (VELO_OP_CHAN_REPLY runs after both operands), then
 * the owed call is taken — none owed faults (VELO_LANG_FAULT_REPLY_NONE) and
 * drops what was built — then the reply future is fulfilled in the shape
 * the ASK side unpacks: a scalar's channel bits, or a velo_cgchan_env
 * pointer whose shell lives IN its region, recorded on the future
 * (velo_promise_fulfill_region) so a reply nobody takes — a cancelled
 * asker — is reclaimed whole at the future's last release. A faulted value
 * (the latch set while it was built) takes nothing: the call stays owed and
 * the task's teardown fails it, as on the VM, where the opcode never runs. */
cx_node_t *
lower_chan_reply(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *chn = n->items.items[0];
    const velo_ast_node_t *v = n->items.items[1];
    const struct velo_lang_type *pt = chan_op_payload_type(n);
    cg_ctype_t pct = ctype_of_type(pt);
    bool byref = chan_payload_rides_envelope(pct);
    cx_node_t *seq = cx_seq(cg);
    if (cg->reply_render) {
        /* A render symbol owes no call (str_render_reply_only): the channel
         * and the value are built in the normal path's order, then nothing
         * is owed. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    (void)"));
        cx_push(cg, seq, lower_native_expr(cg, mod, chn));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "        (void)"));
        cx_push(cg, seq, lower_native_expr(cg, mod, v));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "        if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "            (void)velo_cgfault_kind_code("
                            "velo__err, VELO_ERROR_LANG_RUNTIME, "
                            "VELO_LANG_FAULT_REPLY_NONE);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "        }\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    }\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "struct velo_chan *velo__rch = "));
    cx_push(cg, seq, lower_native_expr(cg, mod, chn));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    /* A reqchan op always latches native_has_fallible (node_has_fallible). */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
    cg->indent++;
    if (byref) {
        if (!push_chan_env_build_open(cg, seq, mod, pt, pct, v,
                                      /*env_in_region=*/true)) {
            return seq;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_future_t *velo__rf = *velo__err != "
                            "VELO_SUCCESS ? NULL : "
                            "velo_lang_reqstate_reply_take("
                            "velo__owed, velo__rch);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__rf == NULL) {\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_region_destroy(velo__rgn);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                            "VELO_ERROR_LANG_RUNTIME, "
                            "VELO_LANG_FAULT_REPLY_NONE);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "} else {\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "int64_t velo__rb = "
                            "(int64_t)(intptr_t)velo__env;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "(void)velo_promise_fulfill_region(velo__rf, "
                            "&velo__rb, sizeof velo__rb, velo__rgn);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_future_release(velo__rf);\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        /* close push_chan_env_build_open's `else {`; its NULL arm is the
         * OOM: the call stays owed and teardown fails it — an asker never
         * reads a half-built reply. */
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "int64_t velo__rb = "));
        cx_push(cg, seq, lower_chan_encode(cg, mod, ctype_of(v), v));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_future_t *velo__rf = *velo__err != "
                            "VELO_SUCCESS ? NULL : "
                            "velo_lang_reqstate_reply_take("
                            "velo__owed, velo__rch);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__rf != NULL) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    (void)velo_promise_fulfill(velo__rf, "
                            "&velo__rb, sizeof velo__rb);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_future_release(velo__rf);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "} else if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                            "VELO_ERROR_LANG_RUNTIME, "
                            "VELO_LANG_FAULT_REPLY_NONE);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* A spawn whose arguments are not its call's own (a call through a function
 * value, fnval_arm_bind): the vector bound to the child's parameters, and per
 * parameter the C text that replaces its argument (a capture read from the
 * record), or NULL to lower the bound argument as usual. */
typedef struct {
    velo_bind_result_t res;
    cx_node_t *over[VELO_AST_BIND_MAX];
} cg_spawn_force_t;

static cx_node_t *lower_native_async_spawn_call(
    cg_t *cg, uint16_t mod, const velo_ast_node_t *child,
    const velo_ast_node_t *call, const velo_ast_node_t *prio,
    const char *bind_name, uint32_t bind_len, cx_node_t *self_override,
    bool borrow_handles, const velo_ast_node_t *spawn_site,
    const cg_spawn_force_t *force);

cx_node_t *
lower_native_async_spawn(cg_t *cg, uint16_t mod, const velo_ast_node_t *spawn,
                         const char *bind_name, uint32_t bind_len)
{
    /* spawn->b is the optional `priority <expr>` clause (NULL when absent).
     * An ORDINARY spawn always MOVES a Socket/File argument --
     * borrow_handles=false -- see lower_native_async_spawn_call's own doc
     * for why the sync-call-to-async callers below pass true instead. */
    return lower_native_async_spawn_call(
        cg, mod, spawn_target_decl(cg, mod, spawn), spawn->a, spawn->b,
        bind_name, bind_len, /*self_override=*/NULL, /*borrow_handles=*/false,
        /*spawn_site=*/spawn, /*force=*/NULL);
}

/* The receiver holds of a SPAWNED child (the checker's TASK_DECL rx_params):
 * one per argument the child may take a call off, taken by the parent after
 * the argument fault edge (whose plain free never reaches the child's
 * reqstate) and before the child can run, released by the child's
 * velo_lang_reqstate_fini on every exit path. A sync-call child takes none:
 * its caller, alive across the call, holds what it passes. The VM's SPAWN
 * arm is the twin. */
static void
emit_spawn_rx_holds(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *child,
                    size_t self_off, bool borrow_handles)
{
    if (borrow_handles || child->rx_params == 0 || !cg->native_has_reqchan) {
        return;
    }
    for (size_t k = 0;
         k < VELO_AST_RX_MAX_PARAMS && self_off + k < child->items.count; k++) {
        if ((child->rx_params & (1u << k)) == 0) {
            continue;
        }
        const velo_ast_node_t *p = child->items.items[self_off + k];
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_lang_reqstate_rx_hold(&velo__ch->velo__rq, "
                            "velo__ch->"));
        cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
}

/* THE FAULT EDGE OF A SPAWN STATEMENT. The child's
 * ARGUMENTS are evaluated in the PARENT, before the child starts, so an
 * argument that faults (`spawn f(d["zz"])`: a missing key, an out-of-range
 * index, a zero divisor) is the SPAWN statement's fault -- the VM stamps it
 * there and never spawns. These emitters bypass the sync lowerer's
 * per-statement wrap (lower_native_stmt's `jump` edge, see the latch-guard note
 * in lower_native_async_spawn_call), so without this edge nothing observed the
 * latch until the NEXT park's already-latched bail, which stamped ITS
 * statement. The site is the cursor (cg->cur_fault_site): the statement in
 * force, which the shared fault plan (fault_plan.c) assigns to the spawn; an
 * inline `await (spawn ...)` is its enclosing statement's. First-wins, so a
 * refused spawn's own latch is not overwritten.
 *
 * THE EDGE RUNS BEFORE THE ENQUEUE: a child placed on another
 * scheduler (VELO_CORES>1) could otherwise start on the neutral argument
 * value before the parent cancels it, a side effect the VM never shows. The
 * minted child is then UNSPAWNED, the way a rejected spawn leaves it: every
 * argument region is destroyed (NULL-safe), a moved Socket/File handle is
 * closed with the child's pool, the result future is settled and the child's
 * own reference on it given back, and the plain free() of the child is
 * right because it was never published (an owner-shaped child also gives back
 * its mailbox ring, emit_spawn_child_free). Emitted by
 * lower_native_async_spawn_call, so every spawn form reaches it. */
static void
emit_spawn_arg_fault_edge(cg_t *cg, cx_node_t *seq,
                          const velo_ast_node_t *child, bool bound,
                          const char *bind_name, uint32_t bind_len,
                          bool borrow_handles)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    emit_spawn_regions_destroy(cg, seq, child);
    if (!borrow_handles) {
        bool sock_done = false;
        bool file_done = false;
        for (size_t p = 0; p < child->items.count; p++) {
            cg_ctype_t pt = param_ctype(cg, child->items.items[p]);
            bool *done = pt == CT_SOCKET ? &sock_done : &file_done;
            if ((pt == CT_SOCKET || pt == CT_FILE) && !*done) {
                *done = true;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, pt == CT_SOCKET
                                        ? "    velo_lang_socket_pool_free("
                                          "&velo__ch->velo__sockets);\n"
                                        : "    velo_lang_file_pool_free("
                                          "&velo__ch->velo__files);\n"));
            }
        }
    }
    if (bound) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_promise_fail("));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, ", VELO_ERROR_LANG_RUNTIME);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_future_release("));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    emit_spawn_child_free(cg, seq, child);
    cx_push(cg, seq, cx_indent(cg));
    emit_fault_bail_goto(cg, seq, NULL);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* Does a hidden spawn of @p child COPY its parameter @p j (@p prm) into a
 * region that joins the caller's pool (arg_region_joins_frame) where the
 * escape walk does not bind the parameter as minted in the pass
 * (velo_lang_hidden_spawn_binds_fresh)? Then the pass's proof does not
 * cover the region, so the caller fails. */
static bool
copy_joins_pool_unproved(const cg_t *cg, const velo_ast_node_t *child, size_t j,
                         const velo_ast_node_t *prm)
{
    return prm != NULL && param_arg_copy_kind(cg, prm) != ARG_COPY_NONE &&
           arg_region_joins_frame(cg, child, prm) &&
           !velo_lang_hidden_spawn_binds_fresh(child, j);
}

/* velo_lang_call_hides_spawn for @p call: the fact the escape walk binds a
 * hidden spawn's copied parameters by, over the emission's one census.
 * Out of memory answers no, so the caller fails. */
static bool
plan_call_hides_spawn(cg_t *cg, const velo_ast_node_t *call)
{
    while (call != NULL && call->kind == VELO_AST_TRYPROP) {
        call = call->a; /* `f(...)!`: the census keys the CALL */
    }
    if (cg->hspawn_waits == NULL) {
        cg->hspawn_waits = velo_lang_waits_create(cg->prog);
    }
    return cg->hspawn_waits != NULL &&
           velo_lang_call_hides_spawn(cg->hspawn_waits, call);
}

_Static_assert(VELO_LANG_LL_DEST_MAX + 1 < VELO_TASK_KEEPALIVES_PER_HOLDER_MAX,
               "a child's frame keepalive and one per destination fit");

/* A hidden spawn hands its child the regions the call names for the child's
 * destination parameters (the exit plan's ll_calls row,
 * docs/outer-mutation-rewind-design.md 7.11): `velo__dst<j>`, the task whose
 * struct holds that region (`velo__dsth<j>`: this task for its own
 * velo__ll, else the holder of the destination it forwards), and a
 * keepalive on that holder, so a child an owner gives up on never writes a
 * freed task struct. Emitted after the argument-fault edge (which frees the
 * child bare), so a rejected child's last release drops the keepalives.
 * False after a cg_fail. */
static bool
emit_spawn_ll_dests(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *child,
                    const velo_ast_node_t *call, bool child_is_owner)
{
    while (call != NULL && call->kind == VELO_AST_TRYPROP) {
        call = call->a;
    }
    const velo_lang_ll_call_t *row = cg_ll_call(cg, call);
    if (row == NULL) {
        return true;
    }
    const velo_ast_node_t *caller = cg->frame_decl;
    if (row->callee != child || !cg_task_ll_child(cg, child) ||
        cg_task_ll_dests(cg, child) != row->dests ||
        !task_borrows_caller_frame(cg, child)) {
        /* every hop from the holder down to the writer works in its
         * caller's frame, so a give-up reports to the owner of the arena
         * the holder's region was borrowed from (task_borrows_caller_frame) */
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "internal: a hidden spawn's destinations do not match a "
                "frame-borrowing per-call child");
        return false;
    }
    uint16_t own =
        cg_task_ll_child(cg, caller) ? cg_task_ll_dests(cg, caller) : 0;
    for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
        int src = row->src[j];
        if (((row->dests >> j) & 1u) == 0 || src == VELO_LANG_LL_SRC_NONE) {
            continue;
        }
        bool holds =
            src == VELO_LANG_LL_SRC_OWN
                ? cg_task_has_ll(cg, caller) || cg_task_ll_child(cg, caller)
                : src >= 0 && src < VELO_LANG_LL_DEST_MAX &&
                      ((own >> src) & 1u) != 0;
        if (!holds) {
            /* the region must live in an owner's task struct, which the
             * keepalive below keeps */
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "internal: a hidden spawn names a destination its "
                    "caller's struct does not hold");
            return false;
        }
        cx_push(cg, seq, cx_indent(cg));
        if (src == VELO_LANG_LL_SRC_OWN) {
            cx_push(cg, seq,
                    cx_textf(cg, "velo__ch->velo__dst%d = velo__ll;\n", j));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "velo__ch->velo__dsth%d = velo__self;\n", j));
        } else {
            cx_push(
                cg, seq,
                cx_textf(cg, "velo__ch->velo__dst%d = velo__dst%d;\n", j, src));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo__ch->velo__dsth%d = "
                             "velo__t->velo__dst%d != NULL ? "
                             "velo__t->velo__dsth%d : velo__self;\n",
                             j, src, src));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_task_keepalive(&velo__ch->velo__dstka%d, "
                         "&velo__ch->velo__header%s, "
                         "velo__ch->velo__dsth%d);\n",
                         j, child_is_owner ? ".base" : "", j));
    }
    return true;
}

/* The spawn lowering proper, callable with a bare CALL node too (the
 * sync-call-to-async ruling spawns the callee with no SPAWN node in the
 * source).
 *
 * @p borrow_handles is false for every ORDINARY spawn
 * (lower_native_async_spawn, above) and true for every sync-call-to-async
 * caller (lower_native_proto_dispatch_spawn and lower_native_async_call_root,
 * below) -- in effect it marks a SYNC-CALL-TO-ASYNC spawn, and it has three
 * readers: emit_native_spawn_arg's Socket/File borrow (below), the receiver
 * borrow of a method form, and the spawn-function choice (*
 * velo__nursery_spawn_sync_call, which a sibling's fault does not cancel). The
 * first: whether a Socket/File argument's pool-array slot MOVES into the hidden
 * child's own pool (an ordinary spawn: the checker's mark_moved_spawn_args has
 * proved the parent never reads it again) or is BORROWED, left in whichever
 * pool truly owns it (a sync-call-to-async spawn: the caller is merely
 * suspended, not relinquishing the handle -- async_call_inputs_alias_free's
 * node_spawns_with_bare_name is the gate that already refused every shape this
 * flag would make unsound). Threaded as one bool rather than re-derived per
 * call: `self_override != NULL` alone cannot tell the two apart (a
 * protocol-dispatch spawn is sync-call-to-async with a non-NULL override; the
 * plain sync-call-to-async root passes NULL, same as an ordinary spawn's
 * non-method form). */
static cx_node_t *
lower_native_async_spawn_call(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *child,
                              const velo_ast_node_t *call,
                              const velo_ast_node_t *prio,
                              const char *bind_name, uint32_t bind_len,
                              cx_node_t *self_override, bool borrow_handles,
                              const velo_ast_node_t *spawn_site,
                              const cg_spawn_force_t *force)
{
    if (velo_lang_meta_is_coroutine_extern(child)) {
        return lower_native_coroutine_spawn(cg, mod, child, call);
    }
    bool bound = cg->native_has_futures && bind_name != NULL;
    cx_node_t *seq = cx_seq(cg);
    /* Where the child runs: the checker's one placement
     * predicate, read again at the spawn call below. A placed child that
     * BORROWS its caller's handles (the sync-call hidden spawn) is not a
     * shape the predicate admits — it passes no spawn site and is answered
     * PINNED — so reaching it is emitter drift, failed loudly before
     * anything is emitted. A placed child that binds a result future is
     * admitted since S2: the child holds its OWN reference on the cell
     * (acquired at the mint below, dropped after its terminate-time
     * settle), so the pool's recycle / rewind never frees a cell a remote
     * producer is still resolving (future_pool.h). */
    bool placed = velo_lang_spawn_placement(spawn_site, NULL) ==
                  VELO_LANG_PLACE_REMOTE_SAFE;
    if (placed && borrow_handles) {
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a placed (remote-safe) spawn borrows its caller's handles "
                "(the placement predicate admits no such shape)");
        return seq;
    }
    for (size_t i = 0; placed && i < call->items.count; i++) {
        const velo_ast_node_t *a = call->items.items[i];
        if (a != NULL && a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        if (a != NULL && a->spawn_borrow) {
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "a placed (remote-safe) spawn borrows a Socket field "
                    "(placement pins every such site, `arg-borrow`)");
            return seq;
        }
    }
    /* THE LATCH GUARD LIVES HERE, not at the call sites. FIVE emitters reach
     * this function — a bound spawn, a bare spawn, an inline `await (spawn …)`,
     * a compound `+= await (spawn …)`, and both sync-call-to-async arms — and
     * every one of them evaluates the child's ARGUMENTS through it while
     * bypassing the sync lowerer's per-statement wrap. Guarding one caller left
     * four crashing, which is precisely CLAUDE.md's rule about a condition read
     * at two or more emitter sites: one copy, or it drifts.
     *
     * It also stops a latched owner reserving a registry slot, running
     * velo_nursery_init / velo_region_create and handing a child a NULL by-ref
     * argument — masked today only by the owner reaching terminate before the
     * child could be dispatched. */
    emit_latch_guard_open(cg, seq);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    /* PRE-FLIGHT the child-registry slot before building anything. The check
     * after the spawn call is the authority (it also covers a full task
     * registry and an unbound thread), but by the time IT rejects, the core has
     * taken ownership and freed the child with a plain free() — which reclaims
     * neither the arg REGIONS snapshotted below nor, on the VM side, the
     * child's interpreter state. Reserving first makes that moot: no child, no
     * argument copies, no region. The VM's OP_SPAWN pre-flights identically.
     * velo_nursery_reserve is idempotent, so the spawn's own reserve is then
     * just a comparison. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "if (!velo_nursery_reserve("
                     "&velo__t->velo__nursery[%d])) {\n",
                     cg_current_nursery_slot(cg)));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgfault_kind(velo__err, "
                        "VELO_LANG_FAULT_SPAWN_RESERVE_OOM);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, lower_async_type_name(cg, child));
    cx_push(cg, seq,
            cx_text(cg, " *velo__ch = calloc(1, sizeof *velo__ch);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__ch == NULL) {\n"));
    /* OOM minting a child: bail to terminate (which fini's the nursery). Any
     * earlier sibling already spawned runs detached — acceptable degradation on
     * an allocation failure; a partial spawn is not unwound. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    if (bound) {
        /* Mint the pool-owned result future, store it in the binding local, and
         * hand it to the child to fulfill. On OOM free the not-yet-spawned
         * child. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq,
                cx_text(cg, " = velo_lang_future_new(&velo__t->velo__futures);"
                            "\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, " == NULL) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    free(velo__ch);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, cg_fault_head_set(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        if (borrow_handles &&
            cg_result_keeps_sessions(cg, task_ret_type(child))) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_lang_handle_sessions_return("));
            cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
        }
        if (borrow_handles && cg->native_has_set_stdio) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_stdio_call_begin("));
            cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__ch->velo__future = "));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        /* THE CHILD'S OWN REFERENCE (the hold-and-drop of
         * docs/multicore-runtime-design.md §4.3): taken HERE, on the
         * spawner's thread before the child is published, and dropped by
         * the child after its terminate-time settle (the emitted
         * velo_future_release beside the settle). The pool's reference is
         * the owner's: the await's recycle or a loop rewind may drop it
         * while a PLACED child is still inside future_resolve (the trailing
         * home_sched load after the state store) — this reference is what
         * keeps the cell alive through that window, the extern dispatch's
         * own pattern (future_pool.h). Taken unconditionally, placed or
         * not: one shape, nothing to drift. A REJECTED spawn frees the
         * child without running its terminate, so the rejection arm below
         * gives this reference back. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_future_acquire(velo__ch->velo__future);\n"));
    }
    /* No owner-arena handoff: a by-ref result is built in a REGION the child
     * owns and transferred through the future (lower_child_future_fulfill),
     * which the owner adopts — so nothing is shared with the child's arena. */
    /* Init at the CHILD's own tier. A child that opens a Domain of its own is
     * messaging-tier and its velo__header is the messaging header, so the light
     * init would not even typecheck in the emitted C. Natively the tier is
     * known at compile time (unlike the VM, which promotes at DOMAIN_OPEN), so
     * it is embedded eagerly and no runtime promotion is needed. */
    /* The CHILD's own module, not the spawner's — every other call site passes
     * the task's own mod_id. It matters: a spawn target may be an owner via
     * task_has_async_call_root, which resolves callees THROUGH the module. A
     * difference with no reason behind it is what rots. */
    bool child_is_owner = task_is_owner_shape(cg, child->mod_id, child);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, child_is_owner
                            ? "velo_messaging_task_header_init(&velo__ch->"
                              "velo__header, 'U', "
                            : "velo_task_header_init(&velo__ch->velo__header, "
                              "'U', "));
    cx_push(cg, seq, lower_async_run_name(cg, child));
    cx_push(cg, seq, cx_text(cg, ");\n"));
    /* WHICH child, if it faults: the line of this spawn, read by
     * the child's terminate for its Domain's join text. The hidden spawn of a
     * sync call (no SPAWN node) records the CALL's line, as the VM does (its
     * position table at the spawning op). */
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "velo__ch->velo__spawn_line = %u;\n",
                         (unsigned)(spawn_site != NULL ? spawn_site->line
                                                       : call->line)));
    }
    /* `@priority[BAND]` on the spawned task: set the band BEFORE the child is
     * queued, which is the one moment the runtime sanctions for a task other
     * than the one running (velo_task_set_priority's contract — `priority`
     * shares a non-atomic word with state the runtime writes while the task
     * is live; see its @warning). The scheduler reads it when the child is
     * enqueued, just below. */
    if (prio != NULL) {
        /* A per-spawn `priority <expr>` OVERRIDES the callee's `@priority`:
         * the spawn site is the more specific statement about this one child,
         * and the same task is legitimately bulk in one place and urgent in
         * another. The expression is TaskPriority-typed (the checker's rule),
         * which lowers to the C enum whose values ARE the engine's bands. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_task_set_priority(&velo__ch->velo__header%s,"
                         " (velo_task_priority_t)",
                         child_is_owner ? ".base" : ""));
        cx_push(cg, seq, lower_native_expr(cg, mod, prio));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    } else if (!borrow_handles) {
        /* The callee's declared band, for a real spawn only: a sync call
         * skips this arm, since its hidden child runs in the caller's band
         * (velo__nursery_spawn_sync_call), as a VM frame runs in its caller's
         * task (docs/lang/README.md, `@priority`). */
        int band = VELO_LANG_META_PRIORITY_NONE;
        velo_lang_eval_diag_t pd = {0};
        if (velo_lang_meta_priority(child, &band, &pd) == VELO_SUCCESS &&
            band != VELO_LANG_META_PRIORITY_NONE) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo_task_set_priority(&velo__ch->velo__header%s,"
                             " (velo_task_priority_t)%d);\n",
                             child_is_owner ? ".base" : "", band));
        }
    }
    if (borrow_handles && task_borrows_caller_frame(cg, child) &&
        cg_task_has_ll(cg, child)) {
        /* a region root's velo__ll is linked to the child's own arena,
         * which a borrowing child does not allocate in; a sync call's
         * callee has none (velo_lang_task_ll_region: a region root is only
         * spawned, and a parking per-call task borrows its region from the
         * arena it allocates in, cg_task_ll_child) */
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a frame-borrowing child has a long-lived region");
        return seq;
    }
    if (borrow_handles && task_borrows_caller_frame(cg, child)) {
        /* the child borrows a struct it may write, so it works in THIS
         * task's frame: arena, pools, and where a give-up reports a live
         * grandchild (task_borrows_caller_frame). The local pool pointers
         * are this task's effective ones, so a chain of borrows lands in the
         * frame's owner. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo__ch->velo__borrow_arena = velo__arena;\n"));
        if (velo_async_needs_regions(cg, child, child_is_owner)) {
            if (!plan_call_hides_spawn(cg, call)) {
                /* the escape walk binds the child's copied parameters as
                 * minted in the pass only at a call the plan names a hidden
                 * spawn (escape.c's user_call); a region handed to this pool
                 * from any other call would outlive a rewind */
                cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                        "a frame-borrowing call the cancel plan does not "
                        "name a hidden spawn");
                return seq;
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "velo__ch->velo__borrow_regions = "
                                "velo__regions;\n"));
        }
        if (cg->native_has_sockets) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "velo__ch->velo__borrow_sockets = "
                                "velo__sockets;\n"));
        }
        if (cg->native_has_files) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "velo__ch->velo__borrow_files = "
                                "velo__files;\n"));
        }
    }
    if (borrow_handles && cg->native_has_channels &&
        task_borrows_caller_chans(cg, child)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo__ch->velo__borrow_chans = velo__chans;\n"));
    }
    if (borrow_handles && task_borrows_caller_owed(cg, child)) {
        /* the caller's owed replies are the child's to take and answer, as
         * a VM frame's are its task's (task_borrows_caller_owed) */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo__ch->velo__borrow_rq = velo__owed;\n"));
    }
    if (borrow_handles && task_borrows_caller_memory(cg, child)) {
        /* where the child's give-up reports a live grandchild: the owner of
         * the memory it borrows. That is this task, unless this task works in
         * its own caller's frame; a read-only borrower owns its arena and
         * passes a report up through its own velo__frame_leak fold. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, task_borrows_caller_frame(cg, cg->frame_decl)
                                ? "velo__ch->velo__borrow_leak = "
                                  "velo__t->velo__borrow_leak != NULL ? "
                                  "velo__t->velo__borrow_leak : "
                                  "&velo__t->velo__frame_leak;\n"
                                : "velo__ch->velo__borrow_leak = "
                                  "&velo__t->velo__frame_leak;\n"));
    }
    /* Bind each positional argument into the child. A scalar/handle/str param
     * stores the arg directly (coerced to the PARAM ctype, so a concrete struct
     * arg to a SUM/protocol param widens into a {tag, obj} velo_cgproto); a
     * by-ref param is SNAPSHOTTED into a region the owner builds here and the
     * child adopts (emit_native_spawn_arg) — a spawn-time copy, so a later
     * parent mutation of the arg stays private (call-by-value) and cannot race
     * the child.
     *
     * A METHOD child takes its RECEIVER first: the method's
     * param list already carries `self` as items[0] (a measured front-end
     * fact, not a convention this site invents), and the receiver expression
     * is the ATTR callee's base — an ordinary struct spawn arg, snapshotted
     * through the same region path as any other. The remaining call args bind
     * to the params past it (an ATTR callee whose declaration is no hoisted
     * static method), so the five emitters that reach this function agree. */
    /* THE ARG-SEQUENCING WINDOW FOR A SPAWN / SYNC-CALL-TO-ASYNC ARGUMENT
     * Each argument (and the receiver, first) becomes its own straight-line
     * C STATEMENT below: in evaluation order when effects would swap or a
     * copy would cross an effect (velo_ast_bind_copy_moves), else in
     * parameter order; a hidden spawn first evaluates its effects into
     * temps (the ahead block below). What this window adds is a
     * DECLARATION window for a call NESTED inside a single
     * argument's own expression (`add(noisy(1), noisy(2))` as one spawn
     * argument): the ordinary call/binop/ctor sequencer
     * (`cg->arg_seq_active`, cg_seq_group) only fires inside
     * lower_native_stmt's per-statement window, so a nested multi-effect
     * call inside a spawn argument would diverge from the VM exactly as an
     * un-sequenced plain call does (`spawn child(0,
     * add(noisy(1), noisy(2)))` would print native's `n2 n1` against the
     * VM's `n1 n2`). This function already opens (and closes,
     * below) its own braced `{ ... }` block for the whole spawn, so it can
     * safely host that declaration window itself, rather than borrowing
     * lower_native_stmt's: the argument-binding statements are built into
     * `argseq` instead of `seq` directly, and any temp `arg_seq_active`
     * caused THEM to reserve is flushed into `seq` (cg_arg_temp_flush)
     * right before `argseq` is appended — declared, then used, same as
     * lower_native_stmt's own prepend. */
    int arg_temp_start = cg->n_arg_temps;
    int arg_seq_saved = cg->arg_seq_active;
    cg->arg_seq_active = 1;
    cg->arg_seq_depth++; /* an inner window: see cg_fn_seq_drain */
    cx_node_t *argseq = cx_seq(cg);
    size_t self_off = 0;
    if (force == NULL && call->a != NULL && call->a->kind == VELO_AST_ATTR &&
        call->a->aux != VELO_AST_ATTR_MODULE_MEMBER &&
        child->static_of == NULL && child->items.count > 0) {
        /* @p borrow_handles is true for exactly the sync-call-to-async
         * callers — an ordinary
         * `spawn obj.run()` never suspends its caller, so a receiver borrow
         * would race the child; ANDing on it is what keeps this a hidden-
         * spawn-only mode, exactly as it already does for a Socket/File
         * argument two lines below `emit_native_spawn_arg`'s own borrow_
         * handles arm. */
        bool recv_borrow =
            borrow_handles &&
            struct_param_cross_mode(cg, child, child->items.items[0]) ==
                CG_RECV_BORROW;
        if (!recv_borrow && borrow_handles &&
            copy_joins_pool_unproved(cg, child, 0, child->items.items[0])) {
            cg->arg_seq_active = arg_seq_saved;
            cg->arg_seq_depth--;
            cg->n_arg_temps = arg_temp_start;
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "a frame borrower copies its receiver into a region "
                    "that joins its caller's pool, unproved by the escape "
                    "walk");
            return seq;
        }
        emit_native_spawn_arg(cg, argseq, mod, child, child->items.items[0],
                              call->a->a, self_override, borrow_handles,
                              recv_borrow);
        self_off = 1;
    }
    /* Bound through velo_ast_bind_call, exactly as the gate that admitted
     * this call proved it binds (native_spawn_ok / async_callee_fences_ok):
     * a KEYWORD argument (any order) and an OMITTED TRAILING
     * DEFAULT both resolve to the parameter they fill, the same as an
     * ordinary call's, a method's past its receiver (self_off=1); through a
     * protocol against the slot, whose parameters line up with the
     * implementation's by position. */
    velo_bind_result_t bres;
    char binderr[128];
    const velo_ast_node_t *bind_at = call;
    const velo_ast_node_t *slot =
        self_off == 1 ? proto_dispatch_slot(cg, call) : NULL;
    const velo_ast_node_t *bind_decl = slot != NULL ? slot : child;
    if (force != NULL) {
        bres = force->res;
    } else if (velo_ast_bind_call(call, bind_decl, self_off, VELO_AST_BIND_MAX,
                                  &bres, binderr, sizeof binderr,
                                  &bind_at) < 0) {
        /* The gate already proved this call binds; unreachable on a program
         * admitted this far. Fail loudly rather than emit past a drift.
         * Reset BOTH halves of the window (review nit): a bare
         * flag restore without the matching `n_arg_temps` rewind would leave
         * a dangling reservation if this arm ever became reachable, the same
         * symmetry the success path below keeps via cg_arg_temp_flush. */
        cg->arg_seq_active = arg_seq_saved;
        cg->arg_seq_depth--;
        cg->n_arg_temps = arg_temp_start;
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a spawn argument list failed to bind after the gate "
                "admitted it");
        return seq;
    }
    for (int i = 0; i < bres.nfixed; i++) {
        if (bres.fixed[i] == NULL) {
            /* An Out[T] param: unreachable -- a spawn/sync-call-to-async
             * callee is never `@extern`. Named rather than dereferenced. */
            cg->arg_seq_active = arg_seq_saved;
            cg->arg_seq_depth--;
            cg->n_arg_temps = arg_temp_start;
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "a spawn parameter bound to no argument (an Out[T] "
                    "param on a non-extern callee)");
            return seq;
        }
    }
    int order[VELO_AST_BIND_UNITS];
    bool reorder = false;
    int norder = velo_ast_bind_eval_order(&bres, order, &reorder);
    bool arg_borrow[VELO_AST_BIND_UNITS] = {false};
    bool copied[VELO_AST_BIND_UNITS] = {false};
    for (int i = 0; i < bres.nfixed; i++) {
        const velo_ast_node_t *cprm = child->items.items[self_off + (size_t)i];
        /* A STRUCT parameter of a sync-call-to-async hidden spawn borrows
         * exactly when its receiver twin would: the mode is
         * struct_param_cross_mode's, the same predicate the gate
         * (async_call_inputs_alias_free) read; a List/Set/Dict parameter
         * borrows on container_param_cross_mode's answer, else
         * param_arg_copy_kind's ordinary copy stands. */
        arg_borrow[i] =
            borrow_handles &&
            ((param_ctype(cg, cprm) == CT_STRUCT &&
              struct_param_cross_mode(cg, child, cprm) == CG_RECV_BORROW) ||
             container_param_cross_mode(cg, child, cprm) == CG_RECV_BORROW);
        copied[i] =
            !arg_borrow[i] && param_arg_copy_kind(cg, cprm) != ARG_COPY_NONE;
        if (copied[i] && borrow_handles &&
            copy_joins_pool_unproved(cg, child, self_off + (size_t)i, cprm)) {
            cg->arg_seq_active = arg_seq_saved;
            cg->arg_seq_depth--;
            cg->n_arg_temps = arg_temp_start;
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "a frame borrower copies an argument into a region "
                    "that joins its caller's pool, unproved by the escape "
                    "walk");
            return seq;
        }
    }
    /* Each argument's statement below evaluates it and takes its copy.
     * Statements in parameter order are the evaluation order unless two
     * effects swap (reorder) or an effect and a copy do (copy_moves). */
    int layout[VELO_AST_BIND_UNITS];
    for (int k = 0; k < norder; k++) {
        layout[k] = k;
    }
    bool in_order =
        reorder || velo_ast_bind_copy_moves(&bres, order, norder, copied);
    const int *seq_order = in_order ? order : layout;
    /* only whether any copy shows matters here: every effect is hoisted */
    bool unused_shows[VELO_AST_BIND_UNITS];
    /* A hidden spawn stands in for the VM's plain call, which shares its
     * arguments: a copy must see every argument's effect. When one would
     * not, each argument with an effect is evaluated first, in order, into
     * a temp, and the statements below copy after all of them. The receiver
     * statement above is not among them: a receiver crossing by copy is
     * declined by the gate (async_call_inputs_alias_free). */
    cx_node_t *ahead[VELO_AST_BIND_UNITS] = {NULL};
    if (borrow_handles && velo_ast_bind_copy_shows(&bres, seq_order, norder,
                                                   copied, unused_shows)) {
        for (int k = 0; k < norder; k++) {
            int u = order[k];
            if (u >= bres.nfixed || velo_ast_arg_is_inert(bres.fixed[u])) {
                continue;
            }
            const velo_ast_node_t *arg = bres.fixed[u];
            const velo_ast_node_t *cprm =
                child->items.items[self_off + (size_t)u];
            cg_ctype_t pt = param_ctype(cg, cprm);
            const struct velo_lang_type *ptt =
                cprm->a != NULL ? cprm->a->rtype : NULL;
            const char *tn = cg_arg_temp_new(cg, pt, expr_struct(arg),
                                             ptt != NULL ? ptt : arg->rtype);
            if (tn == NULL) {
                cg->arg_seq_active = arg_seq_saved;
                cg->arg_seq_depth--;
                cg->n_arg_temps = arg_temp_start;
                return seq;
            }
            cx_push(cg, argseq, cx_indent(cg));
            cx_push(cg, argseq, cx_text(cg, tn));
            cx_push(cg, argseq, cx_text(cg, " = "));
            cx_push(cg, argseq,
                    lower_native_expr_to_t(cg,
                                           bound_arg_mod(cprm, arg, child, mod),
                                           arg, pt, ptt));
            cx_push(cg, argseq, cx_text(cg, ";\n"));
            ahead[u] = cx_text(cg, tn);
        }
    }
    for (int u = 0; force != NULL && u < bres.nfixed; u++) {
        if (force->over[u] != NULL) {
            ahead[u] = force->over[u];
        }
    }
    for (int k = 0; k < norder; k++) {
        int u = seq_order[k];
        if (u >= bres.nfixed) {
            continue; /* the gate admits no `*args` / `**kwargs` callee */
        }
        size_t i = (size_t)u;
        const velo_ast_node_t *cprm = child->items.items[self_off + i];
        const velo_ast_node_t *arg = bres.fixed[i];
        /* An omitted DEFAULT resolves in the CHILD's own module. */
        uint16_t amod = bound_arg_mod(cprm, arg, child, mod);
        emit_native_spawn_arg(cg, argseq, amod, child, cprm, arg, ahead[u],
                              borrow_handles, arg_borrow[u]);
    }
    /* Close the arg-sequencing window: restore the flag, flush any
     * reserved temp's DECLARATION into `seq` (still inside this function's
     * own `{ ... }` block, at the current indent), then append the
     * argument-binding statements built above. */
    cg->arg_seq_active = arg_seq_saved;
    cg->arg_seq_depth--;
    cg_arg_temp_flush(cg, mod, seq, arg_temp_start);
    cx_push(cg, seq, argseq);
    emit_spawn_arg_fault_edge(cg, seq, child, bound, bind_name, bind_len,
                              borrow_handles);
    emit_spawn_rx_holds(cg, seq, child, self_off, borrow_handles);
    /* A REJECTED spawn (the child array could not grow, or a full task
     * registry) frees the child, so there is nothing to clean up — but there is
     * also no child, and the future minted above would never be fulfilled.
     * Ignoring this result is what let reaching the cap corrupt the heap: the
     * owner went on to await a result that could not arrive. Mirrors the VM's
     * OP_SPAWN arm, which raises the same way. */
    /* a sync-call-to-async spawn (borrow_handles is true for
     * exactly those callers — see this function's doc) records its child as
     * the nursery's sync call, which a SIBLING's fault does not cancel: on
     * the VM the callee is frames of the caller, never a child, so nothing
     * there cuts it either. A deadline or the owner's own cancel still does
     * (velo_nursery_cancel spares nothing). */
    const char *spawn_fn = borrow_handles ? "velo__nursery_spawn_sync_call"
                                          : "velo__nursery_spawn";
    /* A str crosses a spawn by pointer, and a child may hand it to C: no
     * append may touch the byte past its end from here on. */
    if (native_uses_arena(cg)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo_arena_tail_close(velo__arena);\n"));
    }
    /* PLACEMENT — the native twin of the VM's SPAWN
     * arm, from the SAME checker predicate (velo/lang/placement.h lists
     * this as a reader), so a program places its children identically
     * whichever backend runs it. A REMOTE-SAFE site (a `parallel for`
     * child, or since S2 a parking child — placement.h's rule) is queued
     * on the core velo_cg_place names (the emitted unit's spelling of
     * velo_lang_cluster_place, cg_engine.h) — NULL, i.e. the old local
     * spawn, whenever one core is booted, so the single-core run is
     * unchanged; a PINNED site keeps the plain spawn. The sync-call hidden
     * spawn passes no SPAWN node (@p spawn_site NULL), which the predicate
     * answers PINNED (it borrows the caller's receiver). A placed
     * child that binds a future is fine since S2: it holds its own
     * reference on the cell (the acquire at the mint above, the release
     * after its terminate-time settle), so the pool's recycle/rewind never
     * frees under a remote resolve (future_pool.h). */
    if (borrow_handles && task_borrows_caller_memory(cg, child)) {
        /* The child keeps alive the owner of the memory it borrows (this
         * task, or the owner of the frame this task itself borrows), so an
         * owner that gives up on it and returns cannot free that memory
         * under it (velo_task_keepalive). Taken BEFORE the spawn, while this
         * task still owns the child: a rejected child's last release drops it
         * again. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(
            cg, seq,
            cx_textf(cg,
                     "velo_task_keepalive(&velo__ch->velo__frame_keepalive, "
                     "&velo__ch->velo__header%s, %s);\n",
                     child_is_owner ? ".base" : "",
                     task_borrows_caller_frame(cg, cg->frame_decl)
                         ? "velo__t->velo__frame_keepalive.kept != NULL ? "
                           "velo__t->velo__frame_keepalive.kept : velo__self"
                         : "velo__self"));
    }
    if (borrow_handles && spawn_site == NULL &&
        !emit_spawn_ll_dests(cg, seq, child, call, child_is_owner)) {
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    if (placed) {
        cx_push(cg, seq,
                cx_textf(cg,
                         child_is_owner ? "if (!velo__nursery_spawn_on("
                                          "&velo__t->velo__nursery[%d], "
                                          "&velo__ch->velo__header.base, "
                                          "velo_cg_place())) {\n"
                                        : "if (!velo__nursery_spawn_on("
                                          "&velo__t->velo__nursery[%d], "
                                          "&velo__ch->velo__header, "
                                          "velo_cg_place())) {\n",
                         cg_current_nursery_slot(cg)));
    } else {
        cx_push(cg, seq,
                cx_textf(cg,
                         child_is_owner
                             ? "if (!%s(&velo__t->velo__nursery[%d], "
                               "&velo__ch->velo__header.base)) {\n"
                             : "if (!%s(&velo__t->velo__nursery[%d], "
                               "&velo__ch->velo__header)) {\n",
                         spawn_fn, cg_current_nursery_slot(cg)));
    }
    if (bound) {
        /* Settle the orphan future. Natively this is SYMMETRY, not a live
         * path: the fault below is an unconditional goto, there is no handler
         * to resume in, and a spawn inside `try` declines native lowering
         * outright. It is load-bearing on the VM, whose error IS catchable —
         * emitting it here keeps the two backends' spawn-rejection shape the
         * same rather than subtly different for a reason no reader would
         * guess. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_promise_fail("));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, ", VELO_ERROR_LANG_RUNTIME);\n"));
        /* ...and give back the child's own reference (taken at the mint
         * above): the core freed the rejected child with a plain free, so
         * its terminate-time release never runs. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_future_release("));
        cx_push(cg, seq, cx_ident(cg, bind_name, bind_len));
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    /* Report it. node_has_fallible counts a SPAWN, so velo__err is threaded
     * wherever this can be emitted — without the fault the program would exit
     * quietly where the VM raises, and the two backends would disagree. A
     * sync call's refused child (a full registry, or out of memory) is
     * reported as the VM's call depth: there the callee is frames of the
     * caller. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, borrow_handles ? "    velo_cgfault_kind(velo__err, "
                                         "VELO_LANG_FAULT_CALL_DEPTH);\n"
                                       : "    velo_cgfault_kind(velo__err, "
                                         "VELO_LANG_FAULT_SPAWN_REFUSED);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    emit_latch_guard_close(cg, seq);
    return seq;
}

/* The BLOCK-LOCAL temp holding a protocol dispatch's receiver.
 * Hoisted because the receiver expression is read TWICE — once for the tag the
 * switch selects on, once for the `obj` the chosen arm casts into the child's
 * `self` — and a receiver with a side effect must not run twice. Block-local,
 * not persisted: nothing between the hoist and the spawn parks, so it never has
 * to survive a slice (which is also why it takes no collect_locals field).
 * Minted from the BINDING name plus the unforgeable internal joint, so two
 * dispatches in one C scope cannot collide. */
static int
dispatch_recv_name(const char *bind, uint32_t len, char *out, size_t cap)
{
    char base[CG_FOR_TEMP_BASE_MAX];
    (void)cg_name_clamped_base(bind, len, NULL, 0, base, sizeof base);
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "dsp", base);
}

/* The SPAWN half of a sync-call-to-async whose callee is chosen by
 * a PROTOCOL receiver's tag. The park half is shared unchanged: the caller's
 * own `emit_async_await_park_named` reads the ONE future every arm fulfils, so
 * from the awaiting side a dispatched async call is indistinguishable from a
 * direct one.
 *
 * THE CONSERVATIVE FORM, and deliberately so. The dispatch THUNK
 * (`emit_native_dispatch_helpers`) is a plain C function and therefore cannot
 * park in its own frame — there is no state machine to resume it into — so it
 * could never be the thing that awaits. What the tag chooses here is only WHICH
 * concrete child to mint; the CALLER parks, exactly where it already did. Two
 * alternatives were weighed and rejected: (1) a spawn-and-return-the-future
 * helper per (protocol, method), which needs the caller's nursery, future pool
 * and arena threaded through a signature and buys only code size, since the
 * arms differ in the child TYPE and so cannot be folded anyway; (2) a per-arm
 * split that calls a non-parking implementation's plain symbol and fulfils the
 * future inline, which would need a second, hand-written result hand-off beside
 * `lower_child_future_fulfill` for every crossing shape (a region-transferred
 * str among them) — two copies of the crossing rule on two axes, the drift
 * class the named-predicate rule exists to prevent. Spawning every arm reuses
 * the ONE child machinery, and a non-parking implementation simply runs to
 * completion inside its first slice.
 *
 * The emitted shape:
 *
 *     {
 *         velo_cgproto <bind>___I___dsp = <receiver>;
 *         if (<dsp>.velo__obj == NULL) { fault; goto terminate; }
 *         switch (<dsp>.velo__tag) {
 *         case <struct index>:
 *             <the ordinary spawn block, self = (struct <S> *)<dsp>.velo__obj>
 *             break;
 *         ...
 *         default: fault; goto terminate;
 *         }
 *     }
 *
 * The None check mirrors the thunk's, for the thunk's reason: a None STRUCT
 * widened into a protocol keeps its implementor's real tag with a NULL obj, so
 * it hits a real `case` rather than `default`, and testing obj is what covers
 * both None forms — the same refusal the VM makes when asked to call a method
 * on a None value. `default:` is the thunk's too: the checker guarantees a
 * satisfying concrete type, so it is unreachable, and a fault there is the
 * honest answer if a struct that satisfies by NAME but not by ctype ever sits
 * behind the value (protocol_dispatch_ok's membership note). */
static cx_node_t *
lower_native_proto_dispatch_spawn(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *call,
                                  const char *bind_name, uint32_t bind_len)
{
    const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
    const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
    size_t count =
        proto_dispatch_impls(cg, call, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
    cx_node_t *seq = cx_seq(cg);
    if (count == 0 || count > VELO_CG_MAX_PROTO_IMPLS) {
        /* The gate (proto_async_dispatch_ok) refuses both, by name. Reaching
         * here means gate and emitter have drifted — fail loudly rather than
         * write a switch with no arms or a truncated one. */
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a protocol dispatch reached the emitter with an "
                "unrepresentable implementation set");
        return seq;
    }
    /* proto_dispatch_impls returned a non-zero count, so proto_dispatch_slot
     * resolved and the callee IS an ATTR with a receiver — restated for the
     * analyzer, which does not carry that fact across the call. */
    assert(call->a != NULL && call->a->a != NULL);
    char dn[CG_FOR_TEMP_NAME_MAX];
    int dm = dispatch_recv_name(bind_name, bind_len, dn, sizeof dn);
    const char *ddup = cx_intern(cg, dn, (uint32_t)dm);
    uint32_t dl = (uint32_t)dm;
    emit_latch_guard_open(cg, seq);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_cgproto "));
    cx_push(cg, seq, cx_ident(cg, ddup, dl));
    cx_push(cg, seq, cx_text(cg, " = "));
    cx_push(cg, seq, lower_native_expr_to(cg, mod, call->a->a, CT_PROTOCOL));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq, cx_ident(cg, ddup, dl));
    cx_push(cg, seq, cx_text(cg, ".velo__obj == NULL) {\n"));
    if (cg->native_has_fallible) {
        /* The VM's wording names the method — known statically here,
         * so it is baked into the emitted literal. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq,
                cx_method_on_none_latch(cg, call->a->text, call->a->text_len));
        cx_push(cg, seq, cx_text(cg, "\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "switch ("));
    cx_push(cg, seq, cx_ident(cg, ddup, dl));
    cx_push(cg, seq, cx_text(cg, ".velo__tag) {\n"));
    for (size_t i = 0; i < count; i++) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "case %d:\n", (int)struct_index(cg, sds[i])));
        cg->indent++;
        cx_node_t *self = cx_seq(cg);
        cx_push(cg, self, cx_text(cg, "(struct "));
        cx_push(cg, self,
                cx_delegate2(cg, cx_emit_struct_cname, sds[i]->mod_id, sds[i],
                             NULL, NULL, 0, NULL));
        cx_push(cg, self, cx_text(cg, " *)"));
        cx_push(cg, self, cx_ident(cg, ddup, dl));
        cx_push(cg, self, cx_text(cg, ".velo__obj"));
        cx_push(cg, seq,
                lower_native_async_spawn_call(cg, mod, mds[i], call,
                                              /*prio=*/NULL, bind_name,
                                              bind_len, self,
                                              /*borrow_handles=*/true,
                                              /*spawn_site=*/NULL,
                                              /*force=*/NULL));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "break;\n"));
        cg->indent--;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "default:\n"));
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo_cgfault(velo__err);\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    cx_push(cg, seq, cg_fault_head_set(cg));
    cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    emit_latch_guard_close(cg, seq);
    /* The dispatch's own receiver / None / default faults latch outside the
     * inner spawn's argument edge (which a latched owner skips), so the
     * statement still bails here, stamping its own site. */
    emit_fault_bail_if_latched(cg, seq, NULL);
    return seq;
}

/* The SPAWN half of `v = f(x)` through a function value that can wait
 * (docs/function-effects-design.md section 8.2): the record's spawn entry
 * chooses the arm.
 *
 *     {
 *         velo_cgclosure_<m> *velo__fv = <callee>;
 *         switch (velo__fv != NULL ? velo__fv->velo__spawn : -1) {
 *         case 0:  <dest> = velo_cgcall_<m>(ctx..., velo__fv, x);
 *                  <bail if latched>; goto <done>;
 *         case <id>: <the hidden spawn of the arm's task>; break;
 *         ...
 *         default: latch a fault; break;
 *         }
 *     }
 *     <bail if latched>
 *
 * then the caller's ordinary await park, then `<done>:;`. Spawn entry 0 is a
 * value whose call cannot wait: it runs in place, as the VM runs it, and its
 * result is written, at the call's own type and with no crossing (a copy
 * would split an identity the VM shares), into the destination it is handed:
 * the binding, or the call-typed temp the binding converts. Each other arm is
 * the sync call of its task (the parking task itself, or the task a forwarding
 * lambda calls with its captures read from the record), bound by fnval_arm_bind
 * as the gate vetted it (fnval_async_dispatch_ok). The callee is read once,
 * first; the arguments are lowered by the one arm that runs, so each is
 * evaluated once. */
static cx_node_t *
lower_native_fnval_dispatch_spawn(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *call, cx_node_t *dest,
                                  const char *done, const char *bind_name,
                                  uint32_t bind_len)
{
    cx_node_t *seq = cx_seq(cg);
    cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
    size_t count =
        fnval_call_arms(cg, call, arms, VELO_CG_MAX_FNVAL_ARMS, false);
    int fi = fn_sig_index(cg, call->a->rtype);
    if (count == 0 || count > VELO_CG_MAX_FNVAL_ARMS || fi < 0) {
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a call through a function value reached the dispatch "
                "emitter with no representable arm set (gate drift)");
        return seq;
    }
    emit_latch_guard_open(cg, seq);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_textf(cg, "velo_cgclosure_%s *velo__fv = ", cg->fnsigs[fi].mangle));
    cx_push(cg, seq, lower_native_expr(cg, mod, call->a));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    /* A NULL record is a faulted callee read, which latched already
     * (velo_cgcall's guard); its latch is the statement's bail below. A
     * program without the latch reads no callee that can fault. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "switch (velo__fv != NULL ? velo__fv->velo__spawn "
                        ": -1) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "case 0: {\n"));
    cg->indent++;
    {
        /* The in-place call, through the plain call-through-value lowering
         * with the callee already read (the call seam), in this statement's
         * own argument window. */
        const velo_ast_node_t *saved_node = cg->call_subst_node;
        const char *saved_name = cg->call_subst_name;
        cg->call_subst_node = call->a;
        cg->call_subst_name = "velo__fv";
        int arg_temp_start = cg->n_arg_temps;
        int arg_seq_saved = cg->arg_seq_active;
        cg->arg_seq_active = 1;
        cg->arg_seq_depth++;
        /* At the call's own type: the destination is the binding when the
         * types match, else the call-typed temp the binding converts. */
        cx_node_t *val = lower_native_expr_unwidened(cg, mod, call);
        cg->arg_seq_active = arg_seq_saved;
        cg->arg_seq_depth--;
        cg->call_subst_node = saved_node;
        cg->call_subst_name = saved_name;
        cg_arg_temp_flush(cg, mod, seq, arg_temp_start);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, dest);
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, val);
        cx_push(cg, seq, cx_text(cg, ";\n"));
        emit_fault_bail_if_latched(cg, seq, NULL);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "goto %s;\n", done));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    for (size_t i = 0; i < count; i++) {
        cg_spawn_force_t force;
        memset(&force, 0, sizeof force);
        if (!fnval_arm_bind(cg, call, &arms[i], &force.res)) {
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "a function value's arm does not bind (gate drift)");
            return seq;
        }
        if (arms[i].lambda >= 0) {
            const velo_ast_node_t *lam = cg->lambdas[arms[i].lambda];
            const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
            for (int u = 0; cs != NULL && u < force.res.nfixed; u++) {
                const velo_ast_node_t *a = force.res.fixed[u];
                if (force.res.fixed_src[u] >= 0 || a->kind != VELO_AST_IDENT) {
                    continue;
                }
                cx_node_t *rd = cx_seq(cg);
                cx_push(cg, rd,
                        cx_textf(cg,
                                 "((struct velo_cgrec_%d *)(void *)velo__fv)"
                                 "->velo__env.",
                                 arms[i].lambda));
                cx_push(cg, rd, cx_ident(cg, a->text, a->text_len));
                force.over[u] = rd;
            }
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "case %d:\n", arms[i].id));
        cg->indent++;
        cx_push(cg, seq,
                lower_native_async_spawn_call(
                    cg, mod, arms[i].child, arms[i].bind_call, /*prio=*/NULL,
                    bind_name, bind_len, /*self_override=*/NULL,
                    /*borrow_handles=*/true, /*spawn_site=*/NULL, &force));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "break;\n"));
        cg->indent--;
    }
    /* No spawn entry of this program: unreachable, and a fault if a record
     * ever carries one (loud, never a silent zero). */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "default:\n"));
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    if (*velo__err == VELO_SUCCESS) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "        *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    }\n"));
    } else {
        /* No latch to carry it: never fall into the park on an unset
         * future. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    abort();\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    break;\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    emit_latch_guard_close(cg, seq);
    emit_fault_bail_if_latched(cg, seq, NULL);
    return seq;
}

/* @ref emit_async_fnval_call_bind (codegen_async_internal.h). */
void
emit_async_fnval_call_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const char *nm,
                           uint32_t nl, const velo_ast_node_t *call,
                           const local_set_t *all, int *state)
{
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    char lbuf[32];
    int ln = snprintf(lbuf, sizeof lbuf, "velo__fxd%u", cg->discard_seq++);
    const char *done =
        cx_intern(cg, lbuf, (ln > 0 && (size_t)ln < sizeof lbuf) ? ln : 0);
    if (async_call_bind_converts(st, call)) {
        /* Bound at a wider type: the in-place arm and the park both fill a
         * temp of the call's type, which the binding converts (as
         * emit_async_call_park_bind does for a direct call). */
        const char *hdest = emit_async_call_temp(cg, fn, mod, call);
        cx_push(cg, fn,
                lower_native_fnval_dispatch_spawn(cg, mod, call,
                                                  cx_text(cg, hdest), done,
                                                  fdup, (uint32_t)m));
        emit_async_call_temp_park(cg, fn, mod, task, call, hdest, fdup,
                                  (uint32_t)m, all, state,
                                  /*registry_park=*/false);
        cx_push(cg, fn, cx_textf(cg, "%s:;\n", done));
        emit_async_call_temp_bind(cg, fn, mod, st, call, hdest);
        return;
    }
    cx_push(cg, fn,
            lower_native_fnval_dispatch_spawn(cg, mod, call,
                                              park_dest(cg, NULL, st, nm, nl),
                                              done, fdup, (uint32_t)m));
    emit_async_await_park_named(
        cg, fn, mod, task, st, nm, nl, fdup, (uint32_t)m, all, state,
        /*registry_park=*/false, call, CG_AWAIT_SYNC_CALL);
    cx_push(cg, fn, cx_textf(cg, "%s:;\n", done));
}

/* THE one spelling of "lower a sync-call-to-async ROOT's spawn half", read by
 * every root emitter (the task-top LET/ASSIGN arm, its TRYPROP twin, the
 * Domain-body binding arm, a hoisted `match` subject, and a
 * hoisted discarded statement). It exists so the choice between
 * a STATIC callee and a tag-selected one is made once: an inline
 * copy of that choice per reader is precisely how a gate and an emitter
 * drift apart. The complex-extern branch stays at the call sites, because it
 * replaces the await park too (dispatch, not spawn) and so is not a choice
 * this function can make. */
cx_node_t *
lower_native_async_call_root(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *call, const char *bind_name,
                             uint32_t bind_len)
{
    if (node_is_proto_async_dispatch(cg, mod, call)) {
        return lower_native_proto_dispatch_spawn(cg, mod, call, bind_name,
                                                 bind_len);
    }
    if (node_is_fnval_async_call(cg, call)) {
        /* Its in-place arm writes a binding: emit_async_fnval_call_bind is
         * its one root (the park hoist binds it everywhere else). */
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a call through a function value that can wait reached a "
                "root that does not bind it (gate drift)");
        return cx_seq(cg);
    }
    return lower_native_async_spawn_call(
        cg, mod, callee_async_target_decl(cg, mod, call), call, /*prio=*/NULL,
        bind_name, bind_len, /*self_override=*/NULL, /*borrow_handles=*/true,
        /*spawn_site=*/NULL, /*force=*/NULL);
}
