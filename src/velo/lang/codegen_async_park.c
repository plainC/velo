/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_park.c
 * @brief C backend, async lowering: select, sleep, send and the request-channel
 * parks.
 *
 * The park emitters that need no I/O handle of their own: `select:`, `sleep`,
 * channel `send`, the extern deadline guards, and the request-channel `ask` and
 * `recv` parks. Its siblings: codegen_async_await.c (the await park) and
 * codegen_async_net.c (socket and tls parks). The family's overview is
 * codegen_async.c's header, the cross-file seam codegen_async_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (label suffixes) */
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h" /* program_has_refusal_capable */
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h" /* case_is_fault_view */
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/faultmsg.h" /* fault rows baked into emitted literals */
#include "velo/lang/meta.h"     /* velo_lang_meta_extern */
#include "velo/lang/native.h"   /* velo_lang_offload_ops_t */
#include "velo/lang/token.h"

/* THE LVALUE every park's result lands in (the one copy of the ternary
 * await_park_dest and async_park_dest share): the RAW C name
 * @p dest when the park was HOISTED (a `match` SUBJECT, a sync-call
 * `if`/`return` temp: never a velo local, so never a frame member), else the
 * velo local @p nm/@p nl's FRAME MEMBER for binding @p bind -- the one
 * per-occurrence spelling every other frame write takes
 * (cg_frame_bind_spelling: a name retyped across the task has one member per
 * identity, and a park bind writes the member ITS binding's identity lives
 * in, never the bare first-type one). @p bind is the binding statement (a
 * LET / ASSIGN), a select CASE arm, or a `for x in ch` FOR; a COMPOUND
 * `x += <park>` / `x -= <park>` target is a READ of the identity the name
 * already holds, spelled by its stamp (cg_alloc_use_ident). A NULL @p bind
 * (a hidden temp named like a local: the `!` root's union) is the bare
 * name. */
cx_node_t *
park_dest(cg_t *cg, const char *dest, const velo_ast_node_t *bind,
          const char *nm, uint32_t nl)
{
    if (dest != NULL) {
        return cx_text(cg, dest);
    }
    if (bind == NULL || nm == NULL) {
        return cx_ident(cg, nm, nl);
    }
    if (bind->kind == VELO_AST_ASSIGN && bind->op != VELO_TOK_ASSIGN &&
        bind->a != NULL && bind->a->kind == VELO_AST_IDENT) {
        return cg_alloc_use_ident(cg, bind->a);
    }
    return cg_frame_bind_spelling(cg, bind, nm, nl);
}

/* the fd a select's `readable` arm parks on, as C — the handle's
 * own descriptor (a Socket's `->fd`, a TlsConn's velo_tls_conn_fd). Read at
 * the PARK only, after the arm's poll (velo_lang_socket_select_ready /
 * velo_tlslang_select_ready) answered "not yet" in this same pass — which it
 * does only for a live handle with an fd, so the descriptor is valid here.
 * The handle is a plain local (the checker's rule), so lowering it twice
 * re-reads a variable, never re-evaluates an expression. */
static cx_node_t *
lower_select_readable_fd(cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *readable)
{
    cx_node_t *seq = cx_seq(cg);
    if (readable->flag) {
        cx_push(cg, seq,
                cx_text(cg, "velo_tls_conn_fd((const velo_tls_conn_t *)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, readable->a));
        cx_push(cg, seq, cx_text(cg, "))"));
    } else {
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_native_expr(cg, mod, readable->a));
        cx_push(cg, seq, cx_text(cg, ")->fd"));
    }
    return seq;
}

/* The park of a select with a `readable` or a `recv` arm @p readable: the
 * arm's fd (`return VELO_TASK_IO_WAIT_RECEIVE(...)`) or its channel's wake
 * future (`return velo_future_await_receive(...)`), OR a mailbox message (a
 * Domain child's completion), OR @p budget ms (the C expression text; "0" =
 * no deadline). The VM's VM_OUTCOME_SELECT_IO / VM_OUTCOME_SELECT_FUTURE
 * twin; the ONE spelling the three park sites of such a select (timed,
 * untimed, the block-deadline-bounded untimed) use. */
void
emit_select_io_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *readable, const char *budget)
{
    if (readable->kind == VELO_AST_RECV_ARM) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return velo_future_await_receive(velo__self, "
                            "velo_chan_recv_future("));
        cx_push(cg, fn, lower_native_expr(cg, mod, readable->a));
        cx_push(cg, fn, cx_text(cg, "), "));
        cx_push(cg, fn, cx_text(cg, budget));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "return VELO_TASK_IO_WAIT_RECEIVE(velo__self, "));
    cx_push(cg, fn, lower_select_readable_fd(cg, mod, readable));
    cx_push(cg, fn, cx_text(cg, ", VELO_IO_READ, "));
    cx_push(cg, fn, cx_text(cg, budget));
    cx_push(cg, fn, cx_text(cg, ");\n"));
}

static bool emit_chan_take_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *recvcall,
                                const struct velo_lang_type *elemt,
                                cg_ctype_t rt, const velo_ast_node_t *site,
                                const char *dest, const char *nm, uint32_t nl,
                                const char *opstr, bool discard, bool ask,
                                bool timed);

/* Open a select's `case v = recv(ch):` arm @p arm (park state @p st),
 * polled in SOURCE order as the VM's SELECT_RECV is:
 *     {
 *         int64_t velo__srv<st>;
 *         if (velo_chan_try_recv_raw(ch, &velo__srv<st>)) {
 *             { int64_t velo__rv = velo__srv<st>; <the take, bound to v> }
 * leaving both blocks open (two indent levels) for the caller's body and
 * goto; emit_select_recv_closed follows them. A select nested in the body
 * has its own state, so its names never shadow these. @p timed clears the
 * select's deadline as the other arms do. False after a cg_fail. */
static bool
emit_select_recv_arm(cg_t *cg, cx_node_t *seq, uint16_t mod,
                     const velo_ast_node_t *task, const velo_ast_node_t *arm,
                     int st, bool timed)
{
    const struct velo_lang_type *et = select_case_bound_type(arm);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "int64_t velo__srv%d;\n", st));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo_chan_try_recv_raw("));
    cx_push(cg, seq, lower_native_expr(cg, mod, arm->a));
    cx_push(cg, seq, cx_textf(cg, ", &velo__srv%d)) {\n", st));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "int64_t velo__rv = velo__srv%d;\n", st));
    if (!emit_chan_take_bind(cg, seq, mod, task, arm, et, ctype_of_type(et),
                             arm, NULL, arm->text, arm->text_len, " = ",
                             /*discard=*/false, /*ask=*/false,
                             /*timed=*/false)) {
        return false;
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    if (timed) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__t->velo__deadline = 0;\n"));
    }
    return true;
}

/* After a select's recv arm @p arm polled empty: a closed (and so drained)
 * channel faults at the select, as recv(ch) does and as the VM's
 * SELECT_RECV does before trying the arms after it. Only a program that
 * closes a channel can see one closed. */
static void
emit_select_recv_closed(cg_t *cg, cx_node_t *seq, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *arm)
{
    if (!cg->native_has_chan_close) {
        return;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo_chan_is_closed("));
    cx_push(cg, seq, lower_native_expr(cg, mod, arm->a));
    cx_push(cg, seq, cx_text(cg, ")) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_CHAN_CLOSED, "
                        "VELO_LANG_FAULT_CHAN_RECV_CLOSED);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, seq, task);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* Emit a `select:` as one re-polling park state: arm the timeout deadline once,
 * poll each case's future (run its body + jump past the select on the first
 * ready one), else run the timeout body if its deadline passed, else park
 * (velo_task_receive_timeout when timed, VELO_TASK_BLOCK_RECEIVE otherwise) and
 * re-poll on wake. @p state is advanced to the new park state. */
cx_node_t *
lower_native_select(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                    const velo_ast_node_t *sel, int *state,
                    const local_set_t *all, int *if_seq, const loop_ctx_t *lctx)
{
    const velo_ast_node_t *timeout = NULL;
    /* the one readable or recv arm (the gate admits at most one of either,
     * never both): the park waits on its fd or its channel too */
    const velo_ast_node_t *readable = NULL;
    for (size_t i = 0; i < sel->items.count; i++) {
        if (sel->items.items[i]->kind == VELO_AST_TIMEOUT) {
            timeout = sel->items.items[i];
        } else if (sel->items.items[i]->kind == VELO_AST_READABLE ||
                   sel->items.items[i]->kind == VELO_AST_RECV_ARM) {
            readable = sel->items.items[i];
        }
    }
    cx_node_t *seq = cx_seq(cg);
    /* Bail if a preceding fallible op ALREADY faulted — the
     * third park to need this and the one found last, by sweeping the park
     * emitters rather than by another repro. The bail below in the arm loop is
     * a DIFFERENT condition (a child FAILED its future, so the owner adopts
     * that error); this one is the owner's own latch, set before the select was
     * ever reached. Without it a faulted owner parked here and waited for
     * children the VM had cancelled. */
    emit_fault_bail_if_latched(cg, seq, task);
    /* The park-state number is allocated at BUILD time by the walk's own
     * counter — the same counter the resume dispatch is later built from. */
    /* The number is the task resume plan's. */
    cg_resume_state(cg, state, sel, -1);
    int st = *state;
    cx_push(cg, seq, cx_text(cg, "velo__"));
    cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, seq, cx_textf(cg, "_s%d_label:;\n", st));
    cg_cancel_note(cg, st, sel, -1);
    if (timeout != NULL) {
        /* The duration once; 0 POLLS (the deadline is now, every case is
         * tried once first); out of range faults as the VM's SELECT_ARM. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__t->velo__deadline == 0) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    int64_t velo__stmo = ("));
        cx_push(cg, seq, lower_native_expr(cg, mod, timeout->a));
        cx_push(cg, seq, cx_text(cg, ");\n"));
        /* A fault in the duration names the `timeout` arm (the plan's HEAD
         * row) and bails before velo__deadline is armed. */
        cg->indent++;
        cx_push(cg, seq, lower_native_head_bail(cg, mod, task, timeout->a));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "if (velo__stmo < 0 || velo__stmo > "
                            "(int64_t)UINT32_MAX) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                         velo_lang_fault_text(
                             VELO_LANG_FAULT_SELECT_TIMEOUT_RANGE)));
        /* Blamed on the `select`, the cursor's site, as the VM's SELECT_ARM
         * fault is. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    "));
        emit_fault_bail_goto(cg, seq, task);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        /* Armed only past both checks; never 0 (the clock is never 0), which
         * reads as not armed. The inline twin of io_timeout.h's
         * velo_lang_timeout_deadline_ns, which a select's prelude does not
         * include. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo__t->velo__deadline = velo_clock_now_ns() + "
                            "(uint64_t)velo__stmo * 1000000ULL;\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    for (size_t i = 0; i < sel->items.count; i++) {
        const velo_ast_node_t *arm = sel->items.items[i];
        if (arm->kind == VELO_AST_READABLE) {
            /* polled in SOURCE order among the futures, exactly
             * as the VM's SELECT_READABLE[_TLS] is. The readiness decision is
             * the shared runtime's (the VM calls the same function), and the
             * TLS one also fires on bytes already decrypted inside the
             * session, which the fd cannot see. The arm binds nothing. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, arm->flag
                                    ? "if (velo_tlslang_select_ready((const "
                                      "velo_tls_conn_t *)("
                                    : "if (velo_lang_socket_select_ready(("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->a));
            cx_push(cg, seq, cx_text(cg, "), NULL)) {\n"));
            cg->indent++;
            if (timeout != NULL) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "velo__t->velo__deadline = 0;\n"));
            }
            emit_async_branch(cg, seq, mod, task, arm->b, all, state, if_seq,
                              lctx);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "goto velo__"));
            cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
            cx_push(cg, seq, cx_textf(cg, "_s%d_done;\n", st));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            continue;
        }
        if (arm->kind == VELO_AST_RECV_ARM) {
            if (!emit_select_recv_arm(cg, seq, mod, task, arm, st,
                                      timeout != NULL)) {
                return seq;
            }
            emit_async_branch(cg, seq, mod, task, arm->b, all, state, if_seq,
                              lctx);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "goto velo__"));
            cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
            cx_push(cg, seq, cx_textf(cg, "_s%d_done;\n", st));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            emit_select_recv_closed(cg, seq, mod, task, arm);
            continue;
        }
        if (arm->kind != VELO_AST_CASE) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo_future_is_ready("));
        cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
        cx_push(cg, seq, cx_text(cg, ")) {\n"));
        cg->indent++;
        /* `case r = await h ! TaskFault:` raises only what the view does
         * not observe, as the await park's prologue does. */
        bool view = case_is_fault_view(arm);
        if (cg->native_has_fallible) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo_future_failed("));
            cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
            if (view) {
                cx_push(cg, seq,
                        cx_text(cg, ") && !velo_lang_task_fault_observable("
                                    "velo_future_error("));
                cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
                cx_push(cg, seq, cx_text(cg, ")"));
            }
            cx_push(cg, seq, cx_text(cg, ")) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    *velo__err = "
                                "(velo_error_code_t)velo_future_error("));
            cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                             velo_lang_fault_text(
                                 VELO_LANG_FAULT_AWAITED_TASK_FAILED)));
            /* The child's own line, as at the await. */
            emit_child_fault_print(cg, seq, arm->a->text, arm->a->text_len);
            cx_push(cg, seq, cx_indent(cg));
            emit_fault_bail_goto(cg, seq, task);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        /* Read the resolved value into the persisted case capture (a function
         * local, restored at entry). A scalar/enum copies by value; a by-ref
         * result (str / sum / protocol — the gate declines container/struct
         * captures) arrives in a region the child owns, so ADOPT + TRACK it,
         * exactly as a by-ref await does. Classify by the future's element
         * type, mirroring native_select_ok. */
        const velo_ast_node_t *csdecl = NULL;
        const struct velo_lang_type *cltype = NULL;
        cg_ctype_t cct = cg_frame_bind_type(cg, mod, task, arm, arm->text,
                                            arm->text_len, &csdecl, &cltype);
        bool cproto = false;
        if (view) {
            if (!cg->native_has_fallible) {
                cg_fail(cg, arm, VELO_CG_UNSUPPORTED,
                        "a select `! TaskFault` arm in a program without "
                        "the fault latch (gate drift)");
                return seq;
            }
            emit_await_fault_view_read(cg, seq, mod, task, arm, /*dest=*/NULL,
                                       arm, arm->text, arm->text_len, cltype,
                                       arm->a->text, arm->a->text_len);
        } else if (cct == CT_ERRUNION) {
            /* A FALLIBLE future's capture: the union arrives {value, region}
             * exactly as an await result does — the same read, with the
             * per-program eu typedef as the payload type. The gate admitted
             * only shapes eu_cname_buf renders; a miss is drift. */
            char eun[CG_CNAME_BUF_MAX];
            if (!eu_cname_buf(cg, cltype, eun, sizeof eun)) {
                cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                        "a selected error union could not be named natively");
                return seq;
            }
            emit_await_region_read(
                cg, seq, arm->a->text, arm->a->text_len, /*dest=*/NULL, arm,
                arm->text, arm->text_len,
                cx_intern(cg, eun, (uint32_t)strlen(eun) + 1));
        } else if (cct == CT_TUPLE) {
            /* A tuple capture: the {value, region} read with the per-shape
             * typedef as the payload type, exactly as an await result. */
            char tun[CG_CNAME_BUF_MAX];
            if (!tup_cname_buf(cg, cltype, tun, sizeof tun)) {
                cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                        "a selected tuple could not be named natively");
                return seq;
            }
            emit_await_region_read(
                cg, seq, arm->a->text, arm->a->text_len, /*dest=*/NULL, arm,
                arm->text, arm->text_len,
                cx_intern(cg, tun, (uint32_t)strlen(tun) + 1));
        } else if (boundary_value_is_byref(cct, &cproto) &&
                   cct == CT_PROTOCOL && program_has_refusal_capable(cg)) {
            /* A protocol result its child's copy may have refused: the
             * capture faults, as the VM's adopt does. */
            emit_await_region_read_refusable(
                cg, seq, arm->a->text, arm->a->text_len, /*dest=*/NULL, arm,
                arm->text, arm->text_len, "select capture", task);
        } else if (boundary_value_is_byref(cct, &cproto)) {
            emit_await_region_read(cg, seq, arm->a->text, arm->a->text_len,
                                   /*dest=*/NULL, arm, arm->text, arm->text_len,
                                   cproto ? "velo_cgproto" : "void *");
        } else if (cct == CT_SOCKET || cct == CT_FILE) {
            /* A moved handle: the pointer by value, then adopted out of the
             * cell's holder into this task's pool, as an await does. */
            bool sock = cct == CT_SOCKET;
            cx_node_t *dst = park_dest(cg, NULL, arm, arm->text, arm->text_len);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_future_get("));
            cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
            cx_push(cg, seq, cx_text(cg, ", &"));
            cx_push(cg, seq, dst);
            cx_push(cg, seq, cx_text(cg, ", sizeof "));
            cx_push(cg, seq,
                    park_dest(cg, NULL, arm, arm->text, arm->text_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "velo_lang_%s_adopt_moved(",
                             sock ? "socket" : "file"));
            cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
            cx_push(cg, seq,
                    cx_textf(cg, ", %s, &",
                             sock ? "velo__sockets" : "velo__files"));
            cx_push(cg, seq,
                    park_dest(cg, NULL, arm, arm->text, arm->text_len));
            cx_push(cg, seq, cx_text(cg, ", sizeof "));
            cx_push(cg, seq,
                    park_dest(cg, NULL, arm, arm->text, arm->text_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
        } else if (cct == CT_BOOL) {
            /* The width-agnostic bool read (emit_await_get_bool). */
            emit_await_get_bool(cg, seq, arm->a->text, arm->a->text_len,
                                /*dest=*/NULL, arm, arm->text, arm->text_len);
        } else {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_future_get("));
            cx_push(cg, seq, cx_ident(cg, arm->a->text, arm->a->text_len));
            cx_push(cg, seq, cx_text(cg, ", &"));
            cx_push(cg, seq,
                    park_dest(cg, NULL, arm, arm->text, arm->text_len));
            cx_push(cg, seq, cx_text(cg, ", sizeof "));
            cx_push(cg, seq,
                    park_dest(cg, NULL, arm, arm->text, arm->text_len));
            cx_push(cg, seq, cx_text(cg, ");\n"));
        }
        if (timeout != NULL) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo__t->velo__deadline = 0;\n"));
        }
        /* THE WALKER, not the sync block lowerer (the select-arm
         * unification): an arm body may now PARK (its resume label sits
         * inside this if-block — the dispatch's goto-into-blocks contract)
         * and ESCAPE via fail/`!` (the walker's escape arms emit the
         * Domain join this emitter could never emit while it took no
         * lctx). `return` lowers too since the joint lift (both
         * backends' fences went together). */
        emit_async_branch(cg, seq, mod, task, arm->b, all, state, if_seq, lctx);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_s%d_done;\n", st));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    if (timeout != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        /* velo__now<st>: the timeout arm's body is emitted inside this
         * block, and a select nested in it declares its own clock read. */
        cx_push(
            cg, seq,
            cx_textf(cg, "uint64_t velo__now%d = velo_clock_now_ns();\n", st));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "if (velo__now%d >= velo__t->velo__deadline) {\n",
                         st));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "velo__t->velo__deadline = 0;\n"));
        emit_async_branch(cg, seq, mod, task, timeout->b, all, state, if_seq,
                          lctx);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "goto velo__"));
        cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, seq, cx_textf(cg, "_s%d_done;\n", st));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "uint32_t velo__rem =\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "    (uint32_t)((velo__t->velo__deadline - "
                         "velo__now%d + 999999ULL) / 1000000ULL);\n",
                         st));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__rem == 0) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "    velo__rem = 1;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        /* TWO DEADLINES ARE LIVE HERE — this select's own timeout arm and the
         * enclosing scope's — and whichever comes first wins.
         *
         * ORDER, stated to match the emission rather than the other way round:
         * the SELECT's own deadline is tested first, above, and runs its arm's
         * body; the scope's expiry is tested here and does something different,
         * CANCELLING the block's children and retrying the poll. That order
         * mirrors the VM's select arm. Whichever deadline is SOONER still wins
         * either way, because a select whose own timeout has not yet passed
         * falls through to here, and the park budget below is then clamped to
         * the sooner of the two.
         *
         * Reuses velo__now<st>, already read for the timeout test above, so the
         * expiry test and both budgets cannot disagree about the clock. */
        if (task_has_domain_deadline(cg, mod, task)) {
            int nslots = task_nursery_slots(cg, mod, task);
            const char *ddl = cg_ddl_declare(cg, seq, nslots);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "if (%s != 0) {\n", ddl));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg, "    if (velo__now%d >= %s) {\n", st, ddl));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "        velo_cgdomain_expire("
                             "velo__t->velo__nursery, "
                             "velo__t->velo__domain_deadline, %d);\n",
                             nslots));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "        goto velo__"));
            cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
            cx_push(cg, seq, cx_textf(cg, "_s%d_label;\n", st));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    }\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    uint32_t velo__drem = "
                             "velo_cgdomain_remaining_ms(%s, velo__now%d);\n",
                             ddl, st));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    if (velo__drem < velo__rem) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "        velo__rem = velo__drem;\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    }\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        cx_push(cg, seq, lower_async_persist_locals(cg, all));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo__self->user_state = %d;\n", st));
        if (readable != NULL) {
            emit_select_io_park(cg, seq, mod, readable, "velo__rem");
        } else {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "return velo_task_receive_timeout(velo__self, "
                                "velo__rem);\n"));
        }
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        /* No timeout arm: park on the mailbox until a child completes, re-poll
         * on wake — bounded by the enclosing scope deadline if there is one,
         * which on expiry cancels and retries this poll unbounded.
         * With a `readable` arm every one of those parks also
         * wakes on the arm's fd. */
        emit_domain_deadline_park_on(cg, seq, task, mod, all, st, readable);
        cx_push(cg, seq, lower_async_persist_locals(cg, all));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "velo__self->user_state = %d;\n", st));
        if (readable != NULL) {
            emit_select_io_park(cg, seq, mod, readable, "0");
        } else {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "VELO_TASK_BLOCK_RECEIVE(velo__self);\n"));
        }
    }
    cx_push(cg, seq, cx_text(cg, "velo__"));
    cx_push(cg, seq, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, seq, cx_textf(cg, "_s%d_done:;\n", st));
    return seq;
}

/* Emit one `time.sleep(<dur>)` park: bail on a pending fault, persist locals,
 * arm the timer resuming at the NEXT state, then drop the resume label.
 * `*state` is bumped to the new resume state. Shared by the flat top-level loop
 * and the recursive if-branch walker so the two park sites never drift. */
void
emit_async_sleep_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *st,
                      const local_set_t *all, int *state)
{
    /* Bail if a preceding fallible op already faulted (don't park). */
    emit_fault_bail_if_latched(cg, fn, task);
    /* The duration is range-checked EXACTLY as the
     * VM's SLEEP op does (0..2^32-1 ms, faultmsg.h row SLEEP_RANGE) before
     * the park; an unchecked `(uint32_t)` cast would turn -1 into a ~49-day
     * sleep. The fault bails at the sleep statement like any other. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    uint32_t velo__sms = velo_cgsleep_ms("));
    cx_push(cg, fn, lower_native_expr(cg, mod, st->a));
    cx_push(cg, fn, cx_text(cg, ", velo__err);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    if (*velo__err != VELO_SUCCESS) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    }\n"));
    /* Persist locals, arm the timer, resume at the next state. */
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "    velo__self->user_state = %d;\n", *state + 1));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(
        cg, fn,
        cx_text(cg, "    return velo_task_sleep_ms(velo__self, velo__sms);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg_resume_state(cg, state, st, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, st, -1);
}

/* An offload row's call or an `open()` at a FILE PARK SITE
 * (stmt_offload_call): at the label a fresh call prepares and begins the
 * task's slot (cgoffload.h), the task parks on the job's future while it
 * runs, and the statement then lowers with the row's finish in place of the
 * call (cg->offload_finish). A resume re-enters at the label with the slot
 * begun. */
static void
emit_async_offload_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const velo_ast_node_t *call, const local_set_t *all,
                        int *state)
{
    const velo_lang_offload_ops_t *ops = call_offload_ops(call);
    emit_fault_bail_if_latched(cg, fn, task);
    cg_resume_state(cg, state, call, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, call, -1);
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__oslot.ctx == NULL) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(
        cg, fn,
        cx_text(cg, ops->step != NULL
                        ? "velo_lang_offload_begin_steps("
                          "&velo__t->velo__oslot, "
                        : "velo_lang_offload_begin(&velo__t->velo__oslot, "));
    cx_push(cg, fn, cx_textf(cg, "%s(", ops->cprepare));
    for (size_t i = 0; i < call->items.count; i++) {
        cx_push(cg, fn, lower_native_expr(cg, mod, call->items.items[i]));
        cx_push(cg, fn, cx_text(cg, ", "));
    }
    if (call_is_open_site(cg, call)) {
        /* open's defaults, as lower_call_open passes them. */
        if (call->items.count < 2) {
            cx_push(cg, fn, cx_text(cg, "(velo_cgstr *)0, "));
        }
        if (call->items.count < 3) {
            cx_push(cg, fn,
                    cx_text(cg, "(int64_t)VELO_LANG_OPEN_PERM_DEFAULT, "));
        }
    }
    if (ops->step != NULL) {
        cx_push(cg, fn, cx_textf(cg, "velo__err), %s);\n", ops->cfree));
    } else {
        cx_push(cg, fn,
                cx_textf(cg, "velo__err), %s, %s, %s);\n", ops->cbody,
                         ops->cfree, ops->chold != NULL ? ops->chold : "NULL"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    if (ops->waits_readable) {
        /* Woken on the descriptor: read on in place, and wait again while
         * it has nothing (velo_lang_offload_waits). */
        cx_push(cg, fn,
                cx_text(cg, "} else if (velo_lang_offload_waits("
                            "&velo__t->velo__oslot)) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    velo_lang_offload_resume(&velo__t->velo__oslot, "
                         "%s);\n",
                         ops->cbody));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo_lang_offload_waits("
                            "&velo__t->velo__oslot)) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    return VELO_TASK_IO_WAIT(velo__self, "
                            "velo_lang_offload_wait_fd("
                            "&velo__t->velo__oslot), VELO_IO_READ);\n"));
    }
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    if (ops->step != NULL) {
        /* A quantum, then a yield while more remains; the resume re-enters
         * at the label and steps on. */
        cx_push(cg, fn,
                cx_textf(cg,
                         "if (velo_lang_offload_step(&velo__t->velo__oslot, "
                         "%s)) {\n",
                         ops->cstep));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo__self->sched_state = "
                            "VELO_TASK_STATUS_YIELD;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    return VELO_TASK_STATUS_YIELD;\n"));
    } else {
        cx_push(cg, fn,
                cx_text(cg,
                        "if (velo_lang_offload_pending(&velo__t->velo__oslot)) "
                        "{\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "    return velo_future_await(velo__self, "
                        "velo_lang_offload_future(&velo__t->velo__oslot));\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->offload_finish = call;
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    cg->offload_finish = NULL;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo_lang_offload_end(&velo__t->velo__oslot);\n"));
    emit_fault_bail_if_latched(cg, fn, task);
}

/* Under the pipe latch a File read fills before its statement and a print or
 * write drains after it, so the statement itself stays the sync lowering and
 * the two sides of a park cost one resume state. The read's operands re-read
 * (stmt_is_io_park). A drain that finds the reader gone ends the task as a
 * cancellation at this state does: the plan has it as this statement's park. */
void
emit_async_io_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                   const velo_ast_node_t *task, const velo_ast_node_t *st,
                   const local_set_t *all, int *state)
{
    const velo_ast_node_t *oc = stmt_offload_call(cg, st);
    if (oc != NULL) {
        emit_async_offload_park(cg, fn, mod, task, st, oc, all, state);
        return;
    }
    const velo_ast_node_t *rd = stmt_io_park_read(st);
    emit_fault_bail_if_latched(cg, fn, task);
    if (rd == NULL) {
        cg->io_park_stmt = true;
        cx_push(cg, fn, lower_native_stmt(cg, mod, st));
        cg->io_park_stmt = false;
    }
    const velo_ast_node_t *site =
        rd != NULL ? rd : stmt_io_park_write(cg, mod, st);
    cg_resume_state(cg, state, site, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, site, -1);
    /* Before the test, not in the park arm: a writer that ends here unwinds
     * from this state with these locals, as a cancel at the park would. */
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    if (rd != NULL) {
        bool chunk = rd->items.count == 2;
        bool line = call_is_unshadowed(rd, "readline", 8);
        cx_push(cg, fn, cx_text(cg, "int velo__iofd = velo_cg_fill("));
        cx_push(cg, fn, lower_native_expr(cg, mod, rd->items.items[0]));
        cx_push(cg, fn, cx_textf(cg, ", %d, ", chunk ? 3 : line ? 0 : 1));
        if (chunk) {
            cx_push(cg, fn, lower_native_expr(cg, mod, rd->items.items[1]));
        } else {
            cx_push(cg, fn, cx_text(cg, "0"));
        }
        cx_push(cg, fn, cx_text(cg, ", velo__err);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__iofd == VELO_CG_IO_AWAIT) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    return velo_future_await(velo__self, "
                            "velo_cg_io_future("));
        cx_push(cg, fn, lower_native_expr(cg, mod, rd->items.items[0]));
        cx_push(cg, fn, cx_text(cg, "));\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, fn,
                cx_text(cg, "int velo__iofd = velo_cg_drain(velo__self, "
                            "velo__err);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__iofd == VELO_CG_IO_AWAIT) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    return velo_future_await(velo__self, "
                            "velo_cg_io_future(NULL));\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__iofd == VELO_CG_IO_ENDED) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    return VELO_TASK_STATUS_YIELD;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__iofd >= 0) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "return VELO_TASK_IO_WAIT(velo__self, velo__iofd, %s);\n",
                     rd != NULL ? "VELO_IO_READ" : "VELO_IO_WRITE"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    if (rd != NULL) {
        cg->io_park_stmt = true;
        cx_push(cg, fn, lower_native_stmt(cg, mod, st));
        cg->io_park_stmt = false;
    }
    emit_fault_bail_if_latched(cg, fn, task);
}

/* A bounded program's SEND is a park point: a full channel awaits the
 * send-side wake future (a recv-from-full or a close fulfils it),
 * re-entering at the label to re-check; a closed channel falls through to
 * the checked send's fault. Emitted only under the chan-cap latch — a
 * bounded-free program's sends stay plain statements (byte-identical
 * emission). The channel is a bare NAME or a struct-field read
 * (chan_park_operand_ok, gate-enforced under the latch): side-effect free, so
 * the repeated emission is safe, and a field read's None fault bails first
 * (emit_chan_operand_fault_bail). */
void
emit_async_send_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *task, const velo_ast_node_t *st,
                     const local_set_t *all, int *state)
{
    /* stmt_is_bounded_send_park -> stmt_is_chan_send (the gate this doc
     * comment names) already proved st->a is non-NULL; restated for the
     * analyzer, which started reporting a null
     * dereference here once an unrelated added branch elsewhere in this
     * TU's dispatch chain gave it its first explicit `st->a` null-test to
     * carry (opaquely) across the cross-TU gate call. */
    assert(st->a != NULL);
    const velo_ast_node_t *chexpr = st->a->items.items[0];
    /* Bail if a preceding fallible op already faulted (don't park) — review S3:
     * without it a faulted task took a park the VM never runs. */
    emit_fault_bail_if_latched(cg, fn, task);
    cg_resume_state(cg, state, st->a, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, st->a, -1);
    emit_chan_operand_fault_bail(cg, fn, mod, task, chexpr);
    /* RESERVE, don't peek: `!is_closed && is_full` off the
     * lock let senders on several cores all pass and all push — measured
     * overfilling a Chan(cap=2) to 6 at 8 cores. velo_chan_send_reserve
     * takes the slot under the ring lock (false only when FULL and open:
     * park), and the send statement lowered below consumes it
     * (cg->chan_send_reserved → the velo_*_reserved twins, which give it
     * back on a closed/latched arm). A closed channel reserves and falls
     * through to the send's own closed fault, as before. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo_chan_send_reserve("));
    cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cg->indent++;
    /* THE FIFTH bounded wait. A `send` on a FULL channel parks exactly like a
     * recv, and the VM bounds it at vm.c's send arm — leaving it flat would
     * hang a bounded block natively where the VM fails at its deadline, with
     * the owner never resuming and being silently dropped at engine idle.
     *
     * Expiry FAILS, like the recv and for the same reason: cancelling the
     * block's children does not DRAIN a channel, so a retry would park again
     * and the bound would mean nothing. Children are cancelled first, so the
     * block does not outlive them. */
    const char *pre_ddl = NULL;
    if (emit_domain_deadline_fail_preamble(
            cg, fn, task, mod,
            velo_lang_fault_text(VELO_LANG_FAULT_DEADLINE_SEND), &pre_ddl)) {
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return velo_future_await_timeout(velo__self, "
                            "velo_chan_send_future("));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn,
                cx_textf(cg,
                         "), velo_cgdomain_remaining_ms(%s, "
                         "velo__dnow));\n",
                         pre_ddl));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "return velo_future_await(velo__self, "
                        "velo_chan_send_future("));
    cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
    cx_push(cg, fn, cx_text(cg, "));\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->chan_send_reserved = true;
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    cg->chan_send_reserved = false;
}

/* Format the deadline-expiry message naming @p call's resolved `@extern`
 * symbol, from one of the two value-baking faultmsg.h rows the VM formats
 * too (VELO_LANG_FAULT_DEADLINE_EXTERN_DISPATCH_FMT /
 * _AWAIT_FMT, vm_ops_call.inc's EXTERN_CALL with `desc->symbol`). The
 * text is RAW: emit_domain_deadline_fail_preamble escapes it. The symbol
 * is `ext.name` (the `name=` kwarg, mandatory on a function extern) --
 * NOT the callee's own task name, which can differ (see the strided-buffer
 * fault's identical fix above in codegen.c). Writes into @p buf (caller-
 * owned) and returns it; falls back to the un-named wording if the callee
 * cannot be resolved (gate drift -- should not happen for an admitted
 * complex-extern call, but a literal must never be left uninitialised). */
const char *
extern_deadline_msg(cg_t *cg, uint16_t mod, const velo_ast_node_t *call,
                    bool before_dispatch, char *buf, size_t bufcap)
{
    const velo_ast_node_t *decl =
        call != NULL ? callee_task_decl(cg, mod, call) : NULL;
    velo_lang_meta_extern_t ext;
    if (decl == NULL ||
        velo_lang_meta_extern(decl, &ext, NULL) != VELO_SUCCESS) {
        /* Unreachable (the gate admits only a resolvable extern): an
         * un-named wording, deliberately outside the faultmsg.h table. */
        return before_dispatch
                   ? "the Domain's deadline expired before dispatching "
                     "runtime=\"complex\" '@extern'"
                   : "the Domain's deadline expired while awaiting "
                     "runtime=\"complex\" '@extern' (the job cannot be "
                     "cancelled and is abandoned)";
    }
    uint32_t symlen = ext.name_len >= 2 ? ext.name_len - 2 : 0;
    const char *sym = ext.name_len >= 2 ? ext.name + 1 : ext.name;
    if (before_dispatch) {
        snprintf(buf, bufcap, VELO_LANG_FAULT_DEADLINE_EXTERN_DISPATCH_FMT,
                 (int)symlen, sym);
    } else {
        snprintf(buf, bufcap, VELO_LANG_FAULT_DEADLINE_EXTERN_AWAIT_FMT,
                 (int)symlen, sym);
    }
    return buf;
}

/* Emit the FAIL-ON-EXPIRY deadline preamble shared by every park whose
 * expiry is the ANSWER rather than a step towards one (the chan send, the
 * chan recv, the extern registry park, and the extern PRE-DISPATCH guard):
 *
 *     uint64_t velo__ddlN = velo_cgdomain_deadline(...);
 *     if (velo__ddlN != 0) {
 *         uint64_t velo__dnow = velo_clock_now_ns();
 *         if (velo__dnow >= velo__ddlN) { expire; fault; bail; }
 *
 * Returns false (emitting nothing) when the task carries no scope-deadline
 * machinery. On true, the `if (velo__ddlN != 0) {` scope is left OPEN with
 * the indent bumped: the caller emits its bounded park (which reads
 * the deadline local named in @p ddl_out, and velo__dnow) and closes it — or
 * closes it immediately for a park-less guard. ONE copy of the expire/fault
 * half, per this file's own named-predicate rule: four sites read it, and the
 * pre-dispatch guard is the one a drifted copy would break
 * silently (a backend divergence: the VM refuses an
 * already-expired dispatch, so the native guard must fault on exactly the
 * same condition). */
bool
emit_domain_deadline_fail_preamble(cg_t *cg, cx_node_t *fn,
                                   const velo_ast_node_t *task, uint16_t mod,
                                   const char *msg, const char **ddl_out)
{
    if (!task_has_domain_deadline(cg, mod, task)) {
        return false;
    }
    int nslots = task_nursery_slots(cg, mod, task);
    const char *ddl = cg_ddl_declare(cg, fn, nslots);
    *ddl_out = ddl;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s != 0) {\n", ddl));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint64_t velo__dnow = velo_clock_now_ns();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (velo__dnow >= %s) {\n", ddl));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "    velo_cgdomain_expire(velo__t->velo__nursery, "
                     "velo__t->velo__domain_deadline, %d);\n",
                     nslots));
    cx_push(cg, fn, cx_indent(cg));
    /* The wording differs per CALLER (a chan wait, a reply wait, an extern
     * dispatch/await): each passes its faultmsg.h row's TEXT (a value-baking
     * row already formatted at emit time), emitted here as an
     * escaped C string literal. */
    cx_push(cg, fn,
            cx_text(cg, "    (void)velo_cgfault_code_msg(velo__err, "
                        "VELO_ERROR_LANG_RUNTIME, "));
    cx_push(cg, fn, cx_copy_n(cg, CX_CSTR, msg, (uint32_t)strlen(msg)));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    return true;
}

/* The extern PRE-DISPATCH deadline guard: the VM's
 * EXTERN_CALL refuses to dispatch when the budget is ALREADY spent, so the
 * native site must fault BEFORE velo_extcpx_ posts the job — checked on
 * opposite sides of the dispatch, a side-effecting extern ran natively and
 * not on the VM (reproduced: sleep past the budget, then putchar — native
 * printed, VM did not, parity exit 5). Wrapped in its own braces, which
 * scope its preamble's locals to the guard. */
void
emit_extern_predispatch_deadline_guard(cg_t *cg, cx_node_t *fn,
                                       const velo_ast_node_t *task,
                                       uint16_t mod,
                                       const velo_ast_node_t *call)
{
    if (!task_has_domain_deadline(cg, mod, task)) {
        return;
    }
    char msgbuf[256];
    const char *msg =
        extern_deadline_msg(cg, mod, call, true, msgbuf, sizeof msgbuf);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    const char *pre_ddl = NULL;
    (void)emit_domain_deadline_fail_preamble(cg, fn, task, mod, msg, &pre_ddl);
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Where a timed ask's expiry writes its TimeoutError: the recv park's
 * destination (emit_async_recv_park_into's @p site / @p dest / @p nm / @p nl;
 * @p discard: none). */
typedef struct {
    const velo_ast_node_t *site;
    const char *dest;
    const char *nm;
    uint32_t nl;
    bool discard;
} timed_wait_dest_t;

/* A timed recv or ask that took its value: disarm. Its union is written
 * when the value is (recv_ok_dest), past the take's own fault edges. */
static void
emit_timed_recv_taken(cg_t *cg, cx_node_t *fn)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__rcv_deadline = 0;\n"));
}

static void emit_timed_recv_arm(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *recvcall);
static void emit_timed_recv_expiry(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                   const velo_ast_node_t *task,
                                   const velo_ast_node_t *site,
                                   const velo_ast_node_t *recvcall,
                                   const char *dest, const char *nm,
                                   uint32_t nl, int loop_state,
                                   const char *on_expiry);
static void emit_chan_wait_return(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                  const char *pfx, const velo_ast_node_t *e,
                                  const char *sfx, bool timed,
                                  const char *pre_ddl);

/* `ask(ch, v)`'s half of the shared recv park: emitted by
 * emit_async_recv_park_into inside its `{ int64_t velo__rv; … }` block, in
 * place of the recv's try-and-park, at the SAME resume state @p state — an
 * ask has two waits (a full bounded channel, then the reply) but needs only
 * the one label, because velo__t->velo__rq.asking records which half it is
 * in (NULL = not posted: re-check the channel; else = the reply is pending).
 * On exit `velo__rv` holds the reply's slot bits, for the recv's own decode.
 *
 * The VM's CHAN_ASK, step for step: the request VALUE is built first —
 * packed exactly as a send packs it (lower_chan_encode, or the by-ref
 * envelope with velo_cgchan_env_free as its undelivered destructor) and HELD
 * in velo__t->velo__rq (`pending`) — then a closed channel faults (dropping
 * it); a FULL one parks on the send side (emit_async_send_park's wait, with
 * its deadline wording) keeping it held; then it is posted; then the reply
 * future is awaited — a bounded Domain fails the wait on expiry, the recv's
 * posture — and taken; a FAILED reply (the receiver ended owing it, or never
 * took the call) faults.
 *
 * @p td non-NULL is a TIMED ask (`ask(ch, v, timeout=d)`, CHAN_ASK_TIMED): the
 * deadline is armed once the value is held, both waits are bounded by it,
 * and past it the wait writes `TimeoutError` to @p td's destination and joins
 * the recv's `_rtdone` label, dropping the held request (full channel) or
 * abandoning the posted call (reply wait) as a Domain deadline does. */
static void
emit_async_ask_post_and_wait(cg_t *cg, cx_node_t *fn, uint16_t mod,
                             const velo_ast_node_t *task,
                             const velo_ast_node_t *ask, const local_set_t *all,
                             int state, const timed_wait_dest_t *td)
{
    const velo_ast_node_t *chexpr = ask->items.items[0];
    const velo_ast_node_t *v = ask->items.items[1];
    const struct velo_lang_type *pt = chan_op_payload_type(ask);
    cg_ctype_t pct = ctype_of_type(pt);
    bool byref = chan_payload_rides_envelope(pct);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__rq.asking == NULL) {\n"));
    cg->indent++;
    /* THE VALUE FIRST (review B2): the VM's CHAN_ASK runs after both its
     * operands, so the request's side effects and its own fault come before
     * any channel check. Built once and HELD in the task's request state, so
     * a full-channel park below resumes without re-evaluating it. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__rq.pending) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    if (byref) {
        /* The send's heap envelope: a call cell carries it exactly as a
         * slot would (the receiver's recv frees the shell, the slot
         * destructor an undelivered one). */
        if (!push_chan_env_build_open(cg, fn, mod, pt, pct, v,
                                      /*env_in_region=*/false)) {
            return;
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_reqstate_hold(&velo__t->velo__rq, "
                            "(int64_t)(intptr_t)velo__env, "
                            "velo_cgchan_env_free);\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "int64_t velo__ab = "));
        cx_push(cg, fn, lower_chan_encode(cg, mod, ctype_of(v), v));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_reqstate_hold(&velo__t->velo__rq, "
                            "velo__ab, NULL);\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* A faulted value: drop what was built and bail — the VM never reaches
     * the opcode. Nothing held (the envelope's OOM): an OOM fault. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    velo_lang_reqstate_drop_pending(&velo__t->"
                        "velo__rq);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__rq.pending) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    if (td != NULL) {
        /* the timeout after the value, the VM's operand order */
        emit_timed_recv_arm(cg, fn, mod, task, ask);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo_chan_is_closed("));
    cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    velo_lang_reqstate_drop_pending(&velo__t->"
                        "velo__rq);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_CHAN_CLOSED, "
                        "VELO_LANG_FAULT_ASK_CLOSED);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* RESERVE the slot: an ask is a send, and askers may be
     * placed on several cores — the reservation is the locked full check
     * velo_lang_reqchan_ask_post's push consumes (it gives the slot back on
     * its own pre-push failures). A cap-free program's reservation always
     * succeeds, so it takes no park block. */
    if (!cg->native_has_chan_cap) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo_chan_send_reserve("));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn, cx_text(cg, ");\n"));
    } else {
        /* emit_async_send_park's wait, verbatim, at this same state: the
         * resume re-enters with asking still NULL and the value HELD, and
         * re-reserves. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!velo_chan_send_reserve("));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn, cx_text(cg, ")) {\n"));
        cg->indent++;
        if (td != NULL) {
            /* nothing posted yet: drop the held request */
            emit_timed_recv_expiry(
                cg, fn, mod, task, td->site, ask, td->dest, td->nm, td->nl,
                state,
                "velo_lang_reqstate_drop_pending(&velo__t->velo__rq);\n");
        }
        const char *pre_ddl = NULL;
        if (emit_domain_deadline_fail_preamble(
                cg, fn, task, mod,
                velo_lang_fault_text(VELO_LANG_FAULT_DEADLINE_SEND),
                &pre_ddl)) {
            cx_push(cg, fn, lower_async_persist_locals(cg, all));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg, "velo__self->user_state = %d;\n", state));
            emit_chan_wait_return(cg, fn, mod, "velo_chan_send_future(", chexpr,
                                  ")", td != NULL, pre_ddl);
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", state));
        emit_chan_wait_return(cg, fn, mod, "velo_chan_send_future(", chexpr,
                              ")", td != NULL, NULL);
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    /* The post (OOM drops the held payload and faults). */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (!velo_lang_reqchan_ask_post_pending(&velo__t->"
                        "velo__rq, "));
    cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* The reply wait. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (!velo_lang_reqstate_ask_ready(&velo__t->"
                        "velo__rq)) {\n"));
    cg->indent++;
    if (td != NULL) {
        emit_timed_recv_expiry(
            cg, fn, mod, task, td->site, ask, td->dest, td->nm, td->nl, state,
            "velo_lang_reqstate_ask_abandon(&velo__t->velo__rq);\n");
    }
    const char *pre_ddl = NULL;
    if (emit_domain_deadline_fail_preamble(
            cg, fn, task, mod,
            velo_lang_fault_text(VELO_LANG_FAULT_DEADLINE_REPLY), &pre_ddl)) {
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", state));
        emit_chan_wait_return(cg, fn, mod, "velo__t->velo__rq.asking", NULL, "",
                              td != NULL, pre_ddl);
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", state));
    emit_chan_wait_return(cg, fn, mod, "velo__t->velo__rq.asking", NULL, "",
                          td != NULL, NULL);
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (!velo_lang_reqstate_ask_take(&velo__t->velo__rq, "
                        "&velo__rv)) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                        "VELO_ERROR_LANG_RUNTIME, "
                        "velo_lang_reqstate_ask_not_taken(&velo__t->"
                        "velo__rq) ? VELO_LANG_FAULT_ASK_NOT_TAKEN : "
                        "VELO_LANG_FAULT_ASK_UNANSWERED);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    if (td != NULL) {
        emit_timed_recv_taken(cg, fn);
    }
}

/* The destination a recv's delivered value is written to: the bound name,
 * or for a timed recv the ok half of its `T ! TimeoutError` union
 * (@p recvcall's type in @p mod), which is first written whole, then the
 * ok half named. Written whole: a member store alone leaves the union
 * "potentially uninitialized" to MSVC (C4701), fatal under the parity
 * flags; here, past the take's fault edges, so a refused value leaves the
 * binding's last value for a defer to read. */
static cx_node_t *
recv_ok_dest(cg_t *cg, uint16_t mod, const velo_ast_node_t *recvcall,
             const char *dest, const velo_ast_node_t *site, const char *nm,
             uint32_t nl, bool timed)
{
    cx_node_t *seq = cx_seq(cg);
    if (timed) {
        cx_push(cg, seq, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, seq, cx_text(cg, " = ("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                             recvcall->rtype, CT_ERRUNION, NULL));
        cx_push(cg, seq, cx_text(cg, "){ .velo__is_err = 0 };\n"));
        cx_push(cg, seq, cx_indent(cg));
    }
    cx_push(cg, seq, park_dest(cg, dest, site, nm, nl));
    if (timed) {
        cx_push(cg, seq, cx_text(cg, ".velo__ok"));
    }
    return seq;
}

/* The future a channel wait parks on: @p pfx, the lowered @p e (NULL for
 * none), @p sfx -- `velo_chan_recv_future(ch)`, `velo__t->velo__rq.asking`. */
static void
push_wait_future(cg_t *cg, cx_node_t *fn, uint16_t mod, const char *pfx,
                 const velo_ast_node_t *e, const char *sfx)
{
    cx_push(cg, fn, cx_text(cg, pfx));
    if (e != NULL) {
        cx_push(cg, fn, lower_native_expr(cg, mod, e));
    }
    cx_push(cg, fn, cx_text(cg, sfx));
}

/* A channel wait's park statement on the future push_wait_future names. With
 * @p pre_ddl (an enclosing Domain's deadline local) the park is bounded by
 * the Domain and, when @p timed, by the nearer velo__rleft (none under None:
 * velo__rleft 0); without it a timed wait parks for velo__rleft, or with no
 * timer under None, and an untimed one with no timer. */
static void
emit_chan_wait_return(cg_t *cg, cx_node_t *fn, uint16_t mod, const char *pfx,
                      const velo_ast_node_t *e, const char *sfx, bool timed,
                      const char *pre_ddl)
{
    cx_push(cg, fn, cx_indent(cg));
    if (pre_ddl != NULL) {
        cx_push(cg, fn,
                cx_text(cg, "return velo_future_await_timeout(velo__self, "));
        push_wait_future(cg, fn, mod, pfx, e, sfx);
        if (timed) {
            cx_push(cg, fn,
                    cx_textf(cg,
                             ", velo__rleft == 0U || "
                             "velo_cgdomain_remaining_ms(%s, velo__dnow) < "
                             "velo__rleft ? velo_cgdomain_remaining_ms(%s, "
                             "velo__dnow) : velo__rleft);\n",
                             pre_ddl, pre_ddl));
        } else {
            cx_push(cg, fn,
                    cx_textf(cg,
                             ", velo_cgdomain_remaining_ms(%s, "
                             "velo__dnow));\n",
                             pre_ddl));
        }
        return;
    }
    if (timed) {
        cx_push(cg, fn, cx_text(cg, "if (velo__rleft == 0U) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    return velo_future_await(velo__self, "));
        push_wait_future(cg, fn, mod, pfx, e, sfx);
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return velo_future_await_timeout(velo__self, "));
        push_wait_future(cg, fn, mod, pfx, e, sfx);
        cx_push(cg, fn, cx_text(cg, ", velo__rleft);\n"));
        return;
    }
    cx_push(cg, fn, cx_text(cg, "return velo_future_await(velo__self, "));
    push_wait_future(cg, fn, mod, pfx, e, sfx);
    cx_push(cg, fn, cx_text(cg, ");\n"));
}

/* A timed recv's or ask's first pass (velo__rcv_deadline 0): evaluate the
 * timeout once, fault on one out of range (the VM's CHAN_RECV_TIMED /
 * CHAN_ASK_TIMED order), and arm the absolute deadline the later passes read:
 * UINT64_MAX for None, which no clock reaches (the emitted C carries no
 * io_timeout.h, so its rule is inline). An ask's request is built by then
 * and held (velo__rq.pending): a fault here drops it. */
static void
emit_timed_recv_arm(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task,
                    const velo_ast_node_t *recvcall)
{
    const bool ask = node_is_chan_ask(recvcall);
    const char *drop =
        ask ? "velo_lang_reqstate_drop_pending(&velo__t->velo__rq);\n" : "";
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__rcv_deadline == 0) {\n"));
    cg->indent++;
    emit_timeout_operand(cg, fn, mod, timed_recv_timeout_kw(recvcall)->a, NULL,
                         "");
    if (ask) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "    %s", drop));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    /* a faulting timeout operand must not arm, take or park */
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (!velo__cnone && (velo__ctimeout < 0 || "
                        "velo__ctimeout > (int64_t)UINT32_MAX)) {\n"));
    if (ask) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "    %s", drop));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "    (void)velo_cgfault_code_msg(velo__err, "
                     "VELO_ERROR_LANG_RUNTIME, \"%s\");\n",
                     ask ? VELO_LANG_FAULT_ASK_TIMEOUT_TEXT
                         : VELO_LANG_FAULT_RECV_TIMEOUT_TEXT));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo__t->velo__rcv_waited = velo__ctimeout;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo__t->velo__rcv_deadline = velo__cnone ? "
                        "UINT64_MAX : velo_clock_now_ns() + "
                        "(uint64_t)velo__ctimeout * 1000000ULL;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* A timed recv that found the channel empty: past the deadline it writes
 * TimeoutError(waited) to the union and joins the `_rtdone` label; else
 * velo__rleft is the wait left, in ms rounded up, for the park below (0 under
 * None, which parks with no timer). */
static void
emit_timed_recv_expiry(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const velo_ast_node_t *site,
                       const velo_ast_node_t *recvcall, const char *dest,
                       const char *nm, uint32_t nl, int loop_state,
                       const char *on_expiry)
{
    const velo_ast_node_t *ed = recvcall->rtype->sdecl;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint64_t velo__rnow = velo_clock_now_ns();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__rnow >= velo__t->velo__rcv_deadline) {\n"));
    cg->indent++;
    if (on_expiry != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, on_expiry));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__rcv_deadline = 0;\n"));
    if (dest != NULL || nm != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = ("));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                             recvcall->rtype, CT_ERRUNION, NULL));
        cx_push(cg, fn,
                cx_textf(cg,
                         "){ .velo__is_err = 1, .velo__err = "
                         "(velo_cgproto){%d, ",
                         struct_index(cg, ed)));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed,
                             "velo_new_", NULL, 0, NULL));
        cx_push(cg, fn,
                cx_text(cg, "(velo__arena, velo__t->velo__rcv_waited)} };\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_rtdone;\n", loop_state));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint32_t velo__rleft = velo__t->velo__rcv_deadline == "
                        "UINT64_MAX ? 0U : (uint32_t)((velo__t->"
                        "velo__rcv_deadline - velo__rnow + 999999ULL) / "
                        "1000000ULL);\n"));
}

/* The TAKE half of a channel receive, once a try-recv put the slot in
 * `velo__rv`: an envelope element's region adopted (and kept or released),
 * a channel element's counted reference adopted, then the value decoded into
 * the destination (park_dest's @p dest / @p site / @p nm / @p nl, assigned
 * with @p opstr; nothing when @p discard). @p recvcall is what a failure
 * names, its type spelled in @p mod; @p ask and @p timed are
 * emit_async_recv_park_into's. Shared by that
 * emitter and a select's `case v = recv(ch):` arm (lower_native_select).
 * False after a cg_fail. */
static bool
emit_chan_take_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task,
                    const velo_ast_node_t *recvcall,
                    const struct velo_lang_type *elemt, cg_ctype_t rt,
                    const velo_ast_node_t *site, const char *dest,
                    const char *nm, uint32_t nl, const char *opstr,
                    bool discard, bool ask, bool timed)
{
    bool rproto = false;
    (void)boundary_value_is_byref(rt, &rproto);
    /* a by-value envelope payload (a tuple, an optional record) is read
     * through the region slot at its own type */
    bool rbyval = rt == CT_TUPLE || rt == CT_OPTIONAL;
    char rtun[CG_CNAME_BUF_MAX];
    if (!discard && rbyval &&
        !chan_byval_payload_cname_buf(cg, elemt, rtun, sizeof rtun)) {
        cg_fail(cg, recvcall, VELO_CG_UNSUPPORTED,
                "a received tuple or optional element could not be named "
                "natively");
        return false;
    }
    if (chan_payload_rides_envelope(rt)) {
        /* A by-reference element: the slot is an envelope the sender built.
         * Take ownership — ADOPT its region into this task's region pool (freed
         * at terminate, since the bound name borrows into it for the rest of
         * the task) — then free the envelope shell, which has done its job.
         * This is the DELIVERED half of the ownership split;
         * velo_chan_pool_free frees only what is still queued.
         *
         * The track result is deliberately discarded: it fails only when the
         * pool's realloc does, and the value is already ADOPTED and bound at
         * that point. Untracked means the region outlives the task (a leak,
         * bounded by one message), which beats destroying storage the bound
         * name still reads. Reporting it is not an option either — a recv sits
         * on no failure path, and giving it one would flip native_has_fallible
         * program-wide. The await-result adopt discards it for the same
         * reason. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_cgchan_env *velo__env = "
                            "(velo_cgchan_env *)(intptr_t)velo__rv;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_region_adopt(velo__env->velo__rgn);\n"));
        if (ask && program_has_refusal_capable(cg)) {
            /* A reply refused behind a protocol carries its note, not a
             * value: the asker faults here, as the VM's adopt does. The
             * region has no owner yet and is freed once the fault text is
             * built (the note lives in it); the binding keeps its value. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "if (velo__env->velo__note != NULL) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_cgcross_fault_note(\"channel "
                                "reply\", velo__env->velo__note, "
                                "velo__err);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_region_destroy("
                                "velo__env->velo__rgn);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "    "));
            emit_fault_bail_goto(cg, fn, task);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        /* The channels inside the value: their counted references go to
         * this task's pool for a bound value (a failed take LEAKS, as
         * velo_cgchan_adopt does), and are released with a discarded one.
         * An ask's reply holds none (the checker refuses a channel there). */
        if (!ask) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, discard ? "velo_cgchan_env_drop_held("
                                          "velo__env);\n"
                                        : "velo_cgchan_env_take_held("
                                          "velo__chans, velo__env);\n"));
        }
        /* Nothing binds a discarded element, and an optional record is
         * copied out whole, so nothing needs the region kept alive one
         * instant longer than this statement — adopt then release AT ONCE
         * (after the read, below), tighter than either of the two postures
         * below (a per-binding slot reclaims on the NEXT iteration; the pool
         * reclaims at terminate, or at the end of the pass of an enclosing
         * loop that rewinds the region pool, CG_SCOPE_REWIND_REGIONS). No slot
         * bookkeeping. */
        const bool drop_now = discard || !chan_payload_keeps_region(rt);
        if (!drop_now && dest == NULL && cg->region_slots != NULL &&
            local_seen(cg->region_slots, nm, nl)) {
            /* Per-binding slot (escape-gated) — reclaim the previous
             * element's region at this re-adopt; see emit_await_region_read.
             * This is what bounds a recv server loop's memory.
             *
             * A HOISTED destination (@p dest) is never a
             * per-binding slot: the slot set is keyed on velo LOCAL NAMES
             * (collect_region_slot_walk), and the match's synthetic temp is
             * not one — so it takes the POOL path below (the `else`
             * branch), where the region is TRACKED and freed at terminate,
             * or at the end of the pass of an enclosing loop that rewinds the
             * region pool (CG_SCOPE_REWIND_REGIONS), the same posture the await
             * hoist's identical guard documents just above
             * emit_await_region_read. Correct, not merely unreachable: nothing
             * else COULD reclaim a temp with no name to look up. The cost this
             * posture accepts: a `match <park>(...):` hoisted inside an
             * enclosing `for`/ `while` (unlike the STANDALONE shape this
             * function's own doc names — the loop is the ENCLOSING one, not
             * this recv's own) tracks one region per iteration until the task
             * terminates unless that loop rewinds the region pool, where the
             * bound-first spelling (`s = recv(ch)` / `match s:` reused
             * across iterations) can reclaim per iteration through this very
             * slot. */
            char rn[CG_FOR_TEMP_NAME_MAX];
            int m = binding_region_name(nm, nl, rn, sizeof rn);
            const char *rdup = cx_intern(cg, rn, (uint32_t)m);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_region_destroy(velo__t->"));
            cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
            cx_push(cg, fn, cx_text(cg, ");\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo__t->"));
            cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
            cx_push(cg, fn, cx_text(cg, " = velo__env->velo__rgn;\n"));
        } else if (!drop_now) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_lang_region_track(velo__regions, "
                                "velo__env->velo__rgn);\n"));
        }
        if (!discard) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    recv_ok_dest(cg, mod, recvcall, dest, site, nm, nl, timed));
            /* A void* converts implicitly to the bound name's pointer type; a
             * BY-VALUE element (sum/protocol, tuple, optional) was stored
             * through a region slot, so deref it at its own type. */
            if (rbyval) {
                cx_push(
                    cg, fn,
                    cx_textf(cg, " = *(%s *)velo__env->velo__v;\n",
                             cx_intern(cg, rtun, (uint32_t)strlen(rtun) + 1)));
            } else {
                cx_push(
                    cg, fn,
                    cx_text(cg,
                            rproto ? " = *(velo_cgproto *)velo__env->velo__v;\n"
                                   : " = velo__env->velo__v;\n"));
            }
        }
        if (drop_now) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(
                cg, fn,
                cx_text(cg, "velo_region_destroy(velo__env->velo__rgn);\n"));
        }
        if (!ask) {
            /* An ask's reply envelope lives IN its region (lower_chan_reply)
             * — adopted above, so it dies with the region; only a channel
             * slot's heap shell is freed here. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "free(velo__env);\n"));
        }
    } else if (chan_payload_is_counted(rt)) {
        /* A CHANNEL element: the slot is the sender's counted reference.
         * Kept, it is adopted into this task's pool for the bound name; a
         * discarded one is released at once (nothing reads it). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, discard ? "velo_chan_slot_release(velo__rv);\n"
                                    : "velo_cgchan_adopt(velo__chans, "
                                      "velo__rv);\n"));
        if (!discard && dest == NULL && cg->chan_holds != NULL &&
            local_seen(cg->chan_holds, nm, nl)) {
            /* The name's hold takes it and releases the channel the name
             * held before (collect_chan_hold_bindings). */
            char hn[CG_FOR_TEMP_NAME_MAX];
            int m = binding_chan_hold_name(nm, nl, hn, sizeof hn);
            const char *hdup = cx_intern(cg, hn, (uint32_t)m);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_cgchan_rebind(velo__chans, &velo__t->"));
            cx_push(cg, fn, cx_ident(cg, hdup, (uint32_t)m));
            cx_push(cg, fn, cx_text(cg, ", velo__rv);\n"));
        }
        if (!discard) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
            cx_push(cg, fn, cx_text(cg, opstr));
            cx_push(cg, fn, lower_chan_decode(cg, rt, "velo__rv"));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
    } else if (!discard) {
        /* A scalar element: velo__rv already holds the decoded value's bit
         * pattern. When discarded, nothing else needs emitting at all — the
         * variable is read once already (its address, above), so it is
         * never an "unused variable" and there is no cleanup a scalar could
         * possibly need. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                recv_ok_dest(cg, mod, recvcall, dest, site, nm, nl, timed));
        if (site != NULL && site->kind == VELO_AST_ASSIGN &&
            cg_assign_int_wraps(site, ctype_of(site->a))) {
            /* `x += recv(ch)` on an int wraps through the
             * helper (`x = velo_lang_iadd(x, v)`; the local reads twice). */
            cx_push(cg, fn, cx_textf(cg, " = %s(", cg_int_wrap_fn(site->op)));
            cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
            cx_push(cg, fn, cx_text(cg, ", "));
            cx_push(cg, fn, lower_chan_decode(cg, rt, "velo__rv"));
            cx_push(cg, fn, cx_text(cg, ");\n"));
        } else {
            cx_push(cg, fn, cx_text(cg, opstr));
            cx_push(cg, fn, lower_chan_decode(cg, rt, "velo__rv"));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
    }
    return true;
}

/* Lower a channel RECV PARK — one self-looping park state. The resume label
 * sits AT the recv, so a wake retries it; nothing precedes the recv, so
 * re-entry never double-runs work.
 *
 * Two shapes share this, told apart by @p cond:
 * - a recv LOOP (`while <cond>: <t> [op]= recv(ch); <rest>`) passes the
 *   condition and the body: a guard skips it when the condition starts false,
 *   the straight-line rest runs after each recv, and a back edge re-checks.
 * - a STANDALONE recv (`<t> = recv(ch)`) passes cond == NULL and body == NULL:
 *   the park and the bind, nothing around them. Same label, same try-recv,
 *   same closed-and-drained fault, same by-ref region adopt — which is the
 *   point of sharing rather than writing a second park emitter, since those
 *   are exactly the parts that were hard to get right.
 *
 * @p site is the node a failure is reported against (the LET/ASSIGN binding,
 * or a `match` subject hoisting a STANDALONE recv); @p recvcall
 * is the `recv(ch)` call itself, vetted by recv_bind_ok for the two binding
 * shapes (a `match` subject hoist is vetted by recv_call_ok instead, at the
 * gate's own match_subject_park_hoist_ok call site, by
 * recv_bind_ok's OWN shape rule, not merely "is this a recv call",
 * the same way emit_goto_match_subject's other two hoists are vetted by
 * tls_park_bind_ok / socket_park_bind_ok). @p dest / @p nm / @p nl / @p opstr
 * carry the destination the same way emit_async_socket_park_into's do: @p
 * dest names a hoisted temp (@p nm/@p nl unused, @p opstr always " = "), or
 * @p nm/@p nl name the bound local with @p opstr its assignment operator.
 * Shared by the flat top-level loop and the walker (so either binding shape
 * may nest in control flow), and by emit_goto_match_subject for the hoisted
 * STANDALONE shape (@p cond and @p body are always NULL there — the `match`
 * itself may still sit inside an enclosing loop; see @p dest's own doc on
 * the region-slot guard below for what that does and does not cost).
 *
 * @p discard is the fourth destination shape: a bare, thrown-
 * away `recv(ch)` statement, vetted by recv_discard_ok instead of
 * recv_bind_ok — @p dest/@p nm/@p nl/@p opstr are all unused when it is
 * true (there is nothing to assign into), and @p cond/@p body are always
 * NULL (a discard is never the recv-LOOP's own first statement; it has no
 * name for the loop to re-read). A scalar element needs nothing further —
 * `velo__rv` is simply never read again. A by-reference element still
 * ADOPTS its region (ownership crossed the boundary at the send regardless
 * of what the receiver does with it) but then releases it AT ONCE, rather
 * than persisting it into a per-binding slot or the task's region pool the
 * way a bound name's copy below does — nothing will ever read it, so
 * there is nothing to keep it alive for.
 *
 * @p closed_end is the fifth shape: `for x in ch`. @p recvcall
 * is then the FOR node itself (chan_for_ok vetted it; the channel is its
 * iterable, the loop var @p nm/@p nl the destination, @p site the FOR) and
 * @p closed_end the loop's done-label suffix (`_loop%d_done`): the
 * closed-and-drained edge `goto`s it, ending the loop with no fault. NULL for
 * every recv shape, whose closed-and-drained edge faults like a bare
 * recv(). */
void
emit_async_recv_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *cond, const velo_ast_node_t *site,
    const velo_ast_node_t *recvcall, const velo_ast_node_t *body,
    const char *dest, const char *nm, uint32_t nl, const char *opstr,
    bool discard, const local_set_t *all, int *state, const char *closed_end)
{
    /* recv_bind_ok / the `match`-subject call site (the gate this doc
     * comment names) already proved recvcall is a recv call with one arg;
     * restated for the analyzer, which does not carry that fact across the
     * gate/emitter boundary.
     *
     * @p recvcall may instead be a `for x in ch` FOR node (the
     * loop-head recv, chan_for_ok proved the shape): the channel is its
     * iterable and the delivered element's type is the channel's element.
     * Then @p closed_end names the loop's done label (a `_loop%d_done`
     * suffix): closed-and-drained jumps THERE -- the loop ends, no fault --
     * where every other caller (NULL) faults, matching a bare recv(). */
    assert(recvcall != NULL);
    const bool chfor = recvcall->kind == VELO_AST_FOR;
    assert(chfor == (closed_end != NULL));
    const velo_ast_node_t *chexpr =
        chfor ? recvcall->b : recvcall->items.items[0];
    const struct velo_lang_type *elemt =
        chfor ? chan_for_elem_type(recvcall) : recv_payload_type(recvcall);
    cg_ctype_t rt = chfor ? ctype_of_type(elemt) : recv_payload_ctype(recvcall);
    /* a timed recv: the destination is `T ! TimeoutError`, the value goes
     * to its ok half (recv_ok_dest) and an expiry writes the error half */
    const bool timed = !chfor && node_is_timed_recv(recvcall);
    /* The capture of loop_state is LOAD-BEARING:
     * the tail may PARK (a bounded send advances *state past loop_state),
     * while the back edge and the done label must keep targeting the RECV's
     * state. Simplifying this to *state would silently retarget the loop. */
    /* Bail if a preceding fallible op ALREADY faulted. The point is the
     * PATTERN and not the site: every emitter that can park must first ask
     * whether the task has already faulted, because under the latch model a
     * fault does not jump, it only sets *velo__err and lets the following
     * statements skip themselves. A park is not a statement that can skip
     * itself — it WAITS, and a faulted owner waiting for children the VM
     * cancels is a silent divergence.
     *
     * The bail is emitted AFTER the label below, NOT before it as the other
     * park emitters do, and this emitter is the reason that placement rule
     * exists. Its `_s<N>_label` is not only the resume target — it is also the
     * LOOP BACK-EDGE target, so a guard placed before it is jumped straight
     * past on every iteration. With the guard in the wrong place, a
     * recv LOOP whose body faults would still park, and where nobody sends
     * again native would return SUCCESS (rc=0) against the VM's failure. */
    cg_resume_state(cg, state, recvcall, -1); /* the plan's */
    int loop_state = *state;
    /* Guard: skip the loop entirely if the condition is false up front (runs
     * once, before the resume label). A STANDALONE recv (no loop) enters with
     * cond == NULL: no guard, no back edge — just the park and the bind. */
    if (cond != NULL) {
        /* A faulted task must not EVALUATE this condition — the same rule
         * emit_latch_skip_to states, kept as a term here because this emitter
         * has no setup block above the condition for a standalone skip to
         * cover, and its label doubles as the loop back-edge target.
         *
         * The back edge below carries the term too, matching
         * emit_async_loop's. A comment here once called that asymmetry
         * harmless, reasoning that reaching a back edge proves the operands
         * were live — see the back edge itself for the counterexample that
         * killed it. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "if (!(%s", cg_latch_conjunct(cg)));
        cx_push(cg, fn, lower_native_head_cond(cg, mod, cond));
        cx_push(cg, fn, cx_text(cg, ")) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    goto velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_s%d_done;\n", loop_state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", loop_state));
    /* the fused recv loop never walks its first
     * statement as a statement of its own, so the cursor still names the
     * `while`. Point it at the recv-binding statement for the park's faults
     * (closed-drained, owed, channel operand); restored on exit. The loop
     * condition above is emitted before this and keeps the `while`. */
    int velo_recv_saved_site = cg->cur_fault_site;
    const velo_ast_node_t *velo_recv_saved_site_node = cg->cur_fault_node;
    if (cg->native_has_fallible && site != NULL) {
        cg->cur_fault_site = cg_fault_site_index(cg, mod, site);
        cg->cur_fault_node = site;
    }
    cg_cancel_note(cg, loop_state, recvcall, -1);
    /* AFTER the label: covers the first arrival, the resume, AND the loop
     * back-edge with one guard. See the note above. */
    emit_fault_bail_if_latched(cg, fn, task);
    emit_chan_operand_fault_bail(cg, fn, mod, task, chexpr);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__rv;\n"));
    const bool ask = node_is_chan_ask(recvcall);
    if (timed && !ask) {
        emit_timed_recv_arm(cg, fn, mod, task, recvcall);
    }
    /* an ask posts its call and waits on the reply instead of
     * the try-recv below (the rest — the decode, the region adopt — is the
     * recv's); a recv on a REQUEST channel takes a call, so a reply owed on
     * that channel already is a fault before anything is taken. */
    const bool reqrecv = !ask && node_chan_is_request(chexpr);
    if (ask) {
        timed_wait_dest_t td = {site, dest, nm, nl, discard};
        emit_async_ask_post_and_wait(cg, fn, mod, task, recvcall, all,
                                     loop_state, timed ? &td : NULL);
    }
    if (reqrecv) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo_lang_reqstate_owes(velo__owed, "));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn, cx_text(cg, ")) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    (void)velo_cgfault_kind_code(velo__err, "
                            "VELO_ERROR_LANG_RUNTIME, "
                            "VELO_LANG_FAULT_RECV_OWED);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    "));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    if (!ask) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!velo_chan_try_recv_raw("));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn, cx_text(cg, ", &velo__rv)) {\n"));
        cg->indent++;
        if (cg->native_has_chan_close) {
            /* Closed AND drained: nothing can ever arrive — fault (latched,
             * VM-exact code) instead of parking forever. The try-recv above ran
             * first, so a post-close drain of queued values stays legal (the VM
             * order). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo_chan_is_closed("));
            cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
            cx_push(cg, fn, cx_text(cg, ")) {\n"));
            if (closed_end != NULL) {
                /* a `for` over a channel ends cleanly here. */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "    goto velo__"));
                cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
                cx_push(cg, fn, cx_textf(cg, "%s;\n", closed_end));
            } else {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_text(cg,
                                "    (void)velo_cgfault_kind_code(velo__err, "
                                "VELO_ERROR_CHAN_CLOSED, "
                                "VELO_LANG_FAULT_CHAN_RECV_CLOSED);\n"));
                cx_push(cg, fn, cx_indent(cg));
                emit_fault_bail_goto(cg, fn, task);
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        /* A bounded block bounds this wait too — but EXPIRY FAILS THE RECV
         * rather than cancelling and retrying, which is what makes this site
         * different from the other three (mirroring the VM's
         * vm_domain_deadline_expired). An await retries safely because
         * cancelling BREAKS the child's future and the retry then raises by
         * itself; cancelling does not make a channel produce a value, so a recv
         * whose sender is gone would simply park again and the bounded block
         * would hang anyway. The deadline expiring IS the answer here, not a
         * step towards one. The children are still cancelled first, so the
         * block does not outlive them.
         */
        if (timed) {
            emit_timed_recv_expiry(cg, fn, mod, task, site, recvcall, dest, nm,
                                   nl, loop_state, NULL);
        }
        const char *pre_ddl = NULL;
        if (emit_domain_deadline_fail_preamble(
                cg, fn, task, mod,
                velo_lang_fault_text(VELO_LANG_FAULT_DEADLINE_RECV),
                &pre_ddl)) {
            cx_push(cg, fn, lower_async_persist_locals(cg, all));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg, "velo__self->user_state = %d;\n", loop_state));
            /* THE CHANNEL'S FUTURE, bounded — not velo_task_receive_timeout.
             * A mailbox park is registered with neither the channel nor the
             * future registry, so a `send` would not WAKE this receiver:
             * it would resume only on the timer or an unrelated message, which
             * reorders output against the VM (measured: GOT/MARK swapped). The
             * VM does not have that hole — lang_vm_chan_recv_park uses
             * velo_future_await_timeout and keeps the registration — and this
             * mirrors it. */
            emit_chan_wait_return(cg, fn, mod, "velo_chan_recv_future(", chexpr,
                                  ")", timed, pre_ddl);
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "velo__self->user_state = %d;\n", loop_state));
        emit_chan_wait_return(cg, fn, mod, "velo_chan_recv_future(", chexpr,
                              ")", timed, NULL);
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        if (timed) {
            emit_timed_recv_taken(cg, fn);
        }
    } /* !ask */
    if (reqrecv) {
        /* The popped slot is a call cell: record its reply as owed, free
         * the cell, and decode its payload below exactly as a recv's. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_text(cg, "velo__rv = velo_lang_reqstate_accept(velo__owed, "));
        cx_push(cg, fn, lower_native_expr(cg, mod, chexpr));
        cx_push(cg, fn, cx_text(cg, ", velo__rv);\n"));
    }
    if (!emit_chan_take_bind(cg, fn, mod, task, recvcall, elemt, rt, site, dest,
                             nm, nl, opstr, discard, ask, timed)) {
        cg->cur_fault_site = velo_recv_saved_site;
        cg->cur_fault_node = velo_recv_saved_site_node;
        return;
    }
    if (timed) {
        /* the expiry edge joins here, past the take and the decode */
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_s%d_rtdone:;\n", loop_state));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->cur_fault_site = velo_recv_saved_site;
    cg->cur_fault_node = velo_recv_saved_site_node;
    if (cond == NULL) {
        return; /* standalone recv: no body tail, no back edge, no done label */
    }
    /* The rest of the loop body (straight-line, after the recv). */
    {
        /* The loop-body tail (j=1 skips the recv binding) is one defer
         * scope per iteration — an explicit mark wrap, since the
         * whole-block helper would re-lower the recv. */
        int velo_dmark = cg->n_eu_defers;
        for (size_t j = 1; j < body->items.count && !cg->failed; j++) {
            const velo_ast_node_t *ts = body->items.items[j];
            if (stmt_is_bounded_send_park(cg, ts)) {
                /* A bounded send that PARKS on a full channel
                 * is a second resume state in this loop body — routed
                 * through the one bounded-send emitter, never
                 * lower_native_stmt, whose parkless emission was measured
                 * to lose backpressure silently (interleaving, not
                 * values — see while_is_recv_loop's tail arm). */
                emit_async_send_park(cg, fn, mod, task, ts, all, state);
                continue;
            }
            if (stmt_is_io_park(cg, mod, ts)) {
                emit_async_io_park(cg, fn, mod, task, ts, all, state);
                continue;
            }
            if (stmt_served_call(ts) != NULL) {
                emit_async_served_park(cg, fn, mod, task, ts, all, state);
                continue;
            }
            cx_push(cg, fn, lower_native_stmt(cg, mod, ts));
        }
        if (!cg->failed && cg->n_eu_defers > velo_dmark) {
            cx_push(cg, fn,
                    lower_eu_defer_bodies_down_to(cg, mod, velo_dmark, false));
            cg->n_eu_defers = velo_dmark;
        }
    }
    /* a rewinding recv loop's pass ends here — after the
     * tail's defers, before the back edge (its only exit: the gate admits no
     * break/continue of this loop and no return in the tail). */
    if (cg->recv_loop_amark != NULL) {
        unsigned what = CG_SCOPE_REWIND_ARENA;
        if (cg->recv_loop_rmark != NULL) {
            what |= CG_SCOPE_REWIND_REGIONS;
        }
        cx_push(cg, fn,
                lower_scope_rewind(cg, what, cg->recv_loop_amark, NULL,
                                   cg->recv_loop_rmark, cg->recv_loop_node));
        cg->recv_loop_amark = NULL; /* one loop's tail only */
        cg->recv_loop_rmark = NULL;
    }
    /* THE BACK EDGE CARRIES THE LATCH TERM, matching emit_async_loop's.
     *
     * An earlier note here called this asymmetry harmless, reasoning that
     * reaching a back edge proves the pre-guard passed, so the operands were
     * live and the latch cannot NULL a pointer that already existed. That is
     * WRONG, and the counterexample is the fault recipe every earlier census
     * lacked: when the fault happens in an ARGUMENT — `row = build(ys[99])` —
     * the callee is ENTERED latched, returns its zero value, and a live
     * non-NULL local becomes NULL. The statement's own guard does not help: the
     * latch was set INSIDE the statement. Measured rc=139 against the VM's
     * rc=1. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s", cg_latch_conjunct(cg)));
    cx_push(cg, fn, lower_native_head_cond(cg, mod, cond));
    cx_push(cg, fn, cx_text(cg, ") {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label;\n", loop_state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_done:;\n", loop_state));
}

/* The ordinary recv-LOOP / STANDALONE-BINDING forms: decode @p bind's target
 * (a LET or a plain/augmented ASSIGN to an IDENT, per stmt_is_recv_bind) and
 * hand it to emit_async_recv_park_into with dest == NULL -- the recv twin of
 * emit_async_socket_park's wrapper. @p bind is the recv-binding statement. */
void
emit_async_recv_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *task, const velo_ast_node_t *cond,
                     const velo_ast_node_t *bind, const velo_ast_node_t *body,
                     const local_set_t *all, int *state)
{
    const char *nm;
    uint32_t nl;
    const char *opstr;
    if (bind->kind == VELO_AST_LET) {
        nm = bind->text;
        nl = bind->text_len;
        opstr = " = ";
    } else {
        /* stmt_is_recv_bind (recv_bind_ok's own gate) already proved an
         * ASSIGN-kind bind's target is a non-NULL IDENT; restated for the
         * analyzer, which started reporting a null
         * dereference here once an unrelated added branch elsewhere in this
         * TU's dispatch chain gave it its first explicit `st->a` null-test
         * to carry (opaquely) across the cross-TU gate call. */
        assert(bind->a != NULL);
        nm = bind->a->text;
        nl = bind->a->text_len;
        opstr = bind->op == VELO_TOK_PLUSEQ    ? " += "
                : bind->op == VELO_TOK_MINUSEQ ? " -= "
                                               : " = ";
    }
    emit_async_recv_park_into(cg, fn, mod, task, cond, bind, bind->b, body,
                              /*dest=*/NULL, nm, nl, opstr, /*discard=*/false,
                              all, state, /*closed_end=*/NULL);
}

/* A bare, DISCARDED `recv(ch)` statement — recv_discard_ok's
 * emitter, sharing the same park machinery emit_async_recv_park's bound
 * form uses (one label, one try-recv, one closed-and-drained fault, one
 * by-ref adopt) via the `discard=true` arm below. Always cond == NULL /
 * body == NULL: a discard is never the recv-LOOP's own first statement (it
 * binds no name for the loop to re-read each iteration), so it only ever
 * reaches here as a STANDALONE park — a task's top level, a Domain body, an
 * if/loop branch, or a match arm. @p st is the EXPR_STMT node
 * (stmt_is_recv_discard's own shape); @p st->a is the `recv(ch)` call. */
void
emit_async_recv_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const local_set_t *all, int *state)
{
    emit_async_recv_park_into(cg, fn, mod, task, /*cond=*/NULL, st, st->a,
                              /*body=*/NULL, /*dest=*/NULL, /*nm=*/NULL,
                              /*nl=*/0, /*opstr=*/NULL, /*discard=*/true, all,
                              state, /*closed_end=*/NULL);
}

/* The recv-LOOP wrapper: unpack the `while` node and hand the shared park
 * emitter its condition, its recv-binding first statement, and its body. */
void
emit_async_recv_loop(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *task, const velo_ast_node_t *st,
                     const local_set_t *all, int *state)
{
    /* The recv loop's ITERATION scope.
     * A recv loop parks at its recv, so the loop-entry marks are PERSISTED
     * fields (the struct emitter declares them for the same answer —
     * emit_async_scope_mark_fields, asked with cg_recv_loop_pools: the tail
     * mints no future, but a slot-declined recv binding's region joins the
     * pool every pass), taken once before the pre-guard; the pass ends after
     * the tail's defers, right before the back edge (emit_async_recv_park_into
     * reads cg->recv_loop_amark / _rmark there). The gate admits no
     * break/continue of this loop and no return in its tail, so the back edge
     * is the pass's only exit. */
    unsigned rewind = cg_loop_rewinds(
        cg, task, st, cg_recv_loop_pools(cg->async_scope_pools));
    char amark[48];
    char rmark[48];
    const char *saved = cg->recv_loop_amark;
    const char *saved_rmark = cg->recv_loop_rmark;
    const velo_ast_node_t *saved_node = cg->recv_loop_node;
    cg->recv_loop_amark = NULL;
    cg->recv_loop_rmark = NULL;
    cg->recv_loop_node = st;
    if (rewind != 0) {
        int ord = cg_scope_loop_ordinal(task, st);
        snprintf(amark, sizeof amark, "velo__t->velo__scope%d_amark", ord);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s = velo_arena_mark(velo__arena);\n"
                         "%s" CG_CARRY_FLOOR_SFX " = %s;\n",
                         amark, amark, amark));
        cg->recv_loop_amark = amark;
        if ((rewind & CG_SCOPE_REWIND_REGIONS) != 0) {
            snprintf(rmark, sizeof rmark, "velo__t->velo__scope%d_rmark", ord);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_textf(cg,
                             "%s = velo_lang_region_pool_mark("
                             "velo__regions);\n",
                             rmark));
            cg->recv_loop_rmark = rmark;
        }
    }
    emit_async_recv_park(cg, fn, mod, task, st->a, st->b->items.items[0], st->b,
                         all, state);
    cg->recv_loop_amark = saved;
    cg->recv_loop_rmark = saved_rmark;
    cg->recv_loop_node = saved_node;
}
