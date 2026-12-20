/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_child_fault.inc -- a spawned child's fault, carried in its failed future.
 *
 * A one-TU fragment of vm.c, included once at file scope; it uses vm.c's types
 * and earlier statics (vm_layout_of_decl).
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* A spawned child's fault, carried in its FAILED future beside the code:
 * its own position and message, so the explicit
 * `await` (or select arm) that observes the failure prints the child's own
 * fault line before raising `awaited task failed`. The VM's twin of cgrt.h's
 * velo_cg_fault_detail_t; the message is cut by the ONE shared rule
 * (velo_lang_fault_text_cut) at the ONE shared capacity, so a long message
 * reads the same in either backend's child line. @c path is borrowed from the
 * PROGRAM's module-path table, which outlives every task of the run. */
typedef struct vm_child_fault {
    const char *path; /**< The faulting statement's file (diag.path). */
    uint32_t line;    /**< 0 = the child recorded no position. */
    uint32_t col;
    /** The child's spawn site (its chunk's row): task name + spawn line. */
    const velo_lang_spawn_site_t *site;
    char text[VELO_LANG_FAULT_CARRY_TEXT_MAX]; /**< The message, cut. */
} vm_child_fault_t;

_Static_assert(sizeof(vm_child_fault_t) <= VELO_CONFIG_PAYLOAD_MAX,
               "the child fault detail must fit a future's inline payload");

/* Fail a child's result future with code @p rc, carrying @p diag's position
 * and message and the child's spawn @p site. */
static void
vm_child_fault_settle(velo_future_t *f, velo_error_code_t rc,
                      const velo_lang_eval_diag_t *diag,
                      const velo_lang_spawn_site_t *site)
{
    if (rc == VELO_ERROR_LANG_EXIT) {
        (void)velo_promise_fail(f, (int)rc); /* exit() reports nothing */
        return;
    }
    vm_child_fault_t d = {0};
    d.site = site;
    d.path = diag->path;
    d.line = diag->line;
    d.col = diag->col;
    velo_lang_fault_text_cut(d.text, sizeof d.text, diag->msg);
    (void)velo_promise_fail_detail(f, (int)rc, &d, sizeof d);
}

/* Settle a CANCELLED child's result future: FAILED with VELO_ERROR_DEADLINE
 * when a Domain deadline was its owner's reason (velo_task_cancel_code),
 * carrying the child's spawn @p site and no position --
 * the child was stopped where it waited, nothing it ran faulted -- else
 * BROKEN. cgrt.h's velo_cgfuture_cancel is the native twin. */
static void
vm_child_cancel_settle(velo_future_t *f, const velo_task_header_t *self,
                       const velo_lang_spawn_site_t *site)
{
    if (velo_task_cancel_code(self) != VELO_ERROR_DEADLINE) {
        velo_promise_break(f);
        return;
    }
    velo_lang_eval_diag_t diag = {0};
    vm_fault_text(diag.msg, sizeof diag.msg,
                  VELO_LANG_FAULT_DEADLINE_CANCELLED);
    vm_child_fault_settle(f, VELO_ERROR_DEADLINE, &diag, site);
}

/* Print the child fault @p f carries, if any: one
 * `velo: <pos>: runtime error: <msg>` line through the one renderer. A future
 * with no detail (a cancelled child's BROKEN future, a refused spawn, a
 * non-velo producer) prints nothing -- cgrt.h's velo_cgfault_child_print is
 * keyed identically. Called by the explicit-await arms only (AWAIT,
 * SELECT_TRY): a plain call of a task runs in the caller's own frames here,
 * so its fault already IS the caller's. */
static void
vm_child_fault_print(const velo_future_t *f)
{
    vm_child_fault_t d;
    if (velo_future_fail_detail(f, &d, sizeof d) != sizeof d) {
        return;
    }
    velo_lang_fault_print(stderr, d.line > 0 ? d.path : NULL, d.line, d.col,
                          d.text[0] != '\0' ? d.text : NULL);
}

/* Read the FAILED child future @p f as its fault value's fields (faultmsg.h;
 * cgrt.h's velo_cgfault_task_read is the native twin). */
static void
vm_child_fault_read(const velo_future_t *f, velo_lang_task_fault_t *out)
{
    vm_child_fault_t d;
    int code = velo_future_error(f);
    if (velo_future_fail_detail(f, &d, sizeof d) != sizeof d ||
        d.site == NULL) {
        velo_lang_task_fault_fill(out, code, NULL, 0, 0, 0, NULL);
        return;
    }
    velo_lang_task_fault_fill(out, code, d.site->task, d.site->task_len, d.line,
                              d.site->line, d.text);
}

/* Does an `await h ! TaskFault` observe the failed future @p f as a value?
 * (faultmsg.h velo_lang_task_fault_observable, the rule native reads too.) */
static bool
vm_fault_is_observable(const velo_future_t *f)
{
    return velo_lang_task_fault_observable(velo_future_error(f));
}

/* Build the fault VALUE of the failed child future @p f into @p out: a struct
 * of @p decl (the prelude's TaskFault: name, text, code, line, spawn_line) in
 * @p root's pools. false on OOM. */
static bool
vm_task_fault_value(vm_state_t *root, const velo_ast_node_t *decl,
                    const velo_future_t *f, velo_lang_cell_t *out)
{
    velo_lang_task_fault_t tf;
    vm_child_fault_read(f, &tf);
    struct velo_lang_string *ns =
        velo_lang_string_new(&root->string_pool, tf.task, tf.task_len);
    struct velo_lang_string *ts =
        ns != NULL
            ? velo_lang_string_new(&root->string_pool, tf.text, strlen(tf.text))
            : NULL;
    struct velo_lang_struct *e =
        ts != NULL ? velo_lang_struct_new(&root->struct_pool,
                                          vm_layout_of_decl(root, decl))
                   : NULL;
    if (e == NULL) {
        return false;
    }
    velo_lang_struct_set_cell(
        e, 0,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(ns)));
    velo_lang_struct_set_cell(
        e, 1,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(ts)));
    velo_lang_struct_set_cell(
        e, 2, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(tf.code)));
    velo_lang_struct_set_cell(
        e, 3,
        velo_lang_cell_make(VELO_LANG_INT, velo_lang_int((int64_t)tf.line)));
    velo_lang_struct_set_cell(
        e, 4,
        velo_lang_cell_make(VELO_LANG_INT,
                            velo_lang_int((int64_t)tf.spawn_line)));
    *out = velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(e));
    return true;
}
