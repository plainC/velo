/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_run.c
 * @brief C backend, async lowering: the run_fn of an async task.
 *
 * emit_native_async_run, the state machine itself: entry dispatch, state
 * restore and the state-split body. The task-top bind and hoist emitters it
 * calls are codegen_async_top.c.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (loop label suffixes) */
#include <string.h>

#include "velo/lang/cancel_plan.h" /* the cancel plan */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/escape.h"    /* VELO_LANG_LL_DEST_MAX */
#include "velo/lang/gen_plan.h"  /* the RESUME STATES row */
#include "velo/lang/gen_trace.h" /* --trace-gen */
#include "velo/lang/mangle.h"    /* VELO_MANGLE_JOINT_INTERNAL */

/* Does @p task take any by-ref parameter snapshotted into an argument
 * region (param_needs_arg_region)? */
static bool
task_has_arg_regions(const cg_t *cg, const velo_ast_node_t *task)
{
    for (size_t i = 0; i < task->items.count; i++) {
        if (param_needs_arg_region(cg, task->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* `<type> *velo__<name> = <own>` in a run_fn prologue, or for a
 * frame-borrowing child (@p frame) the caller's pool when a hidden spawn
 * handed one down (`velo__borrow_<name>`, task_borrows_caller_frame). */
static void
emit_pool_alias(cg_t *cg, cx_node_t *fn, bool frame, const char *type,
                const char *name)
{
    cx_push(cg, fn, cx_indent(cg));
    if (frame) {
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s *velo__%s = velo__t->velo__borrow_%s != NULL ? "
                         "velo__t->velo__borrow_%s : &velo__t->velo__%s;\n",
                         type, name, name, name, name));
    } else {
        cx_push(cg, fn,
                cx_textf(cg, "%s *velo__%s = &velo__t->velo__%s;\n", type, name,
                         name));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "(void)velo__%s;\n", name));
}

/* The arena a parking per-call task's region is borrowed from and given
 * back to (cg_task_ll_child): the one the child allocates in, its caller's
 * when a hidden spawn handed it down (@p frame,
 * task_borrows_caller_frame). */
static const char *
ll_child_lender(bool frame)
{
    return frame ? "(velo__t->velo__borrow_arena != NULL ? "
                   "velo__t->velo__borrow_arena : &velo__t->velo__arena)"
                 : "&velo__t->velo__arena";
}

/* THE SETTLE RELEASE (docs/async-terminate.md section 9.1): what the task
 * frees when the runtime tears it down after a proved settle without its
 * terminate having freed it (an owner parked in its cleanup join, a task
 * gated before its TERMINATE ran). Only the three owner-private chains a
 * child may borrow, each idempotent, so a task whose terminate already freed
 * them frees nothing twice; never what a registry or another task's
 * teardown still reads (channels, sockets, files). Named through the
 * reserved internal joint, which no source name can spell. Registered at the
 * task's first entry, behind a function-local atomic_bool: the emitted C
 * gets <stdatomic.h> through velo/task.h, which declares the register call.
 * A program with no arena emits none. */
static void
emit_settle_release(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task,
                    bool is_owner)
{
    cx_push(cg, fn, cx_text(cg, "static void\n"));
    cx_push(cg, fn, lower_async_run_name(cg, task));
    cx_push(cg, fn,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "settle(velo_task_header_t *velo__self)\n{\n    "));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn,
            cx_text(cg, " *velo__t =\n        VELO_CONTAINER_OF(velo__self, "));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn,
            cx_textf(cg, ", velo__header%s);\n", is_owner ? ".base" : ""));
    cx_push(
        cg, fn,
        cx_text(cg, cg_task_has_ll(cg, task) || cg_task_ll_child(cg, task)
                        ? "    if (velo__t->velo__started) {\n"
                          "        velo_arena_fini(&velo__t->velo__arena);\n"
                          "        velo_arena_fini(&velo__t->velo__ll);\n"
                          "    }\n"
                        : "    if (velo__t->velo__started) {\n"
                          "        velo_arena_fini(&velo__t->velo__arena);\n"
                          "    }\n"));
    if (velo_async_needs_regions(cg, task, is_owner)) {
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_region_pool_free(&velo__t->"
                            "velo__regions);\n"));
    }
    if (is_owner && cg->native_has_futures) {
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_future_pool_free(&velo__t->"
                            "velo__futures);\n"));
    }
    if (task_has_offload_site(cg, task)) {
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_offload_abandon(&velo__t->"
                            "velo__oslot);\n"));
    }
    if (task_has_served_site(task)) {
        cx_push(cg, fn,
                cx_text(cg, "    velo_future_release(velo__t->"
                            "velo__sv);\n"
                            "    velo__t->velo__sv = NULL;\n"));
    }
    if (task_is_child_shape(cg, task) && cg->native_has_futures) {
        /* The child's own reference on its result future, unsettled: a
         * release without a resolve wakes nobody. */
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__t->velo__future != NULL) {\n"
                            "        velo_future_release(velo__t->"
                            "velo__future);\n"
                            "        velo__t->velo__future = NULL;\n"
                            "    }\n"));
    }
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
}

/* Emit an async task's state-machine run_fn: the entry dispatch + restore of
 * state, then the state-split body. A `sleep` and a `with Domain()` are park
 * points; every other top-level statement emits as ordinary native C (a
 * `return` stores the result field and jumps to terminate, via
 * in_native_main_task). */
void
emit_native_async_run(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                      bool is_owner)
{
    /* the FRAME, set for the WHOLE run_fn build (cleared on
     * every exit path below), like locals/region_slots — every write and
     * read site resolves a name that has several persisted struct members
     * (one per identity it is bound at) through it (cg_frame_spelling), and
     * lower_async_persist_locals reads it to persist every one of them
     * before a park. */
    cg->frame_decl = task;
    cg->frame_mod = mod;
    cg->async_scope_pools = cg_async_scope_pools(cg, task, is_owner);
    bool frame = task_borrows_caller_frame(cg, task);
    bool borrows = task_borrows_caller_memory(cg, task);
    /* See emit_native_async_struct: OWNER and CHILD are independent axes, and
     * an owner-child runs both halves of terminate. */
    bool is_child = task_is_child_shape(cg, task);
    /* A SPAWNED-BUT-SYNC task's body already exists as the plain
     * `velo_user_<t>` (emitted unconditionally by the dispatch loop's
     * task_emits_plain_fn arm), so this run_fn CALLS it instead of lowering
     * the body a second time — one lowering, so the spawned and called
     * forms of one task cannot silently drift, and the plain copy stops
     * being dead code for a spawned-only task. Scope: a
     * TOP-LEVEL task that is not a generator — a method's plain name needs
     * the enclosing struct this emitter does not have, and a generator's
     * "body" is the yield-collect scaffold. Both keep the inline walk. */
    bool spawned_sync = !is_owner && !task->is_generator &&
                        !cg_spawn_graph_decl_is_method(cg, task) &&
                        task_emits_plain_fn(cg, task);
    if (!spawned_sync && cg_task_ll_dests(cg, task) != 0 &&
        !cg_task_ll_child(cg, task)) {
        /* the body below names velo__dst<j>, which only a per-call child
         * declares (cg_task_ll_child) */
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "internal: a run_fn lowering a body with destination "
                "parameters is not a per-call child");
    }
    cx_node_t *fn = cx_seq(cg);
    if (native_uses_arena(cg)) {
        emit_settle_release(cg, fn, task, is_owner);
    }
    cx_push(cg, fn, cx_text(cg, "static velo_task_status_t\n"));
    cx_push(cg, fn, lower_async_run_name(cg, task));
    cx_push(cg, fn, cx_text(cg, "(velo_task_header_t *velo__self)\n{\n"));
    cg->indent = 1;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn, cx_text(cg, " *velo__t =\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    VELO_CONTAINER_OF(velo__self, "));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    /* Owner is messaging-tier: the base header sits at header.base. */
    cx_push(cg, fn,
            cx_textf(cg, ", velo__header%s);\n", is_owner ? ".base" : ""));
    /* `(void)velo__t;` — the async twin of the cast in codegen.c's main
     * prologue, and it is NOT redundant here even though an async task parks.
     * This struct's members are a disjunction too — `is_owner` (the nursery,
     * the unwind deadline), `is_child` (velo__future, velo__cancelled),
     * native_uses_arena (velo__started), native_has_fallible (velo__status),
     * plus the saved locals — and a VOID, non-fallible async entry with no
     * locals satisfies none of them. `task main(): sleep(1)` is exactly that
     * program: five lines, entirely ordinary, and the recovery it emits is
     * dead. MEASURED before this line existed: `velo --emit-c --check` exited
     * 1 with `error: unused variable 'velo__t'` and tools/parity.sh reported
     * GENERATED C DID NOT COMPILE.
     *
     * The cast rather than a computed "is it used" for the same reason as the
     * sync site: that condition already exists in five places on five axes,
     * and a sixth copy on a sixth axis is the drift this backend has paid for
     * repeatedly. Pinned by the `native_async_void_entry` codegen case. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "(void)velo__t;\n"));
    cx_push(cg, fn, cx_indent(cg));
    /* An accept / sock_recv parks on an fd (VELO_TASK_IO_WAIT), so a socket
     * child declares itself an IO waiter with the fd events it will wait on.
     * Recurses through control flow — a socket-park inside an if must declare
     * it too, or the runtime's io_check_manifest aborts.
     *
     * The declared access is READ|WRITE, not READ alone, even though every
     * PLAIN socket park (accept/sock_recv/sock_read) only ever waits for
     * readability -- a review's repro is the FIFTH instance of this comment
     * block's owner/io composition trap, on a NEW axis: park DIRECTION,
     * where the first four were about whether a park was declared at ALL.
     * `handshake_tls`/`write_tls` can hit SSL_ERROR_WANT_WRITE under ordinary
     * TCP backpressure (a write-direction park, like every sock_write),
     * and node_has_
     * socket_park cannot see which direction a given TLS park will need at
     * RUN time -- the shim decides that per call, from the underlying
     * SSL_get_error(), not from anything the AST can read ahead of time. The
     * simpler of the two fixes the review offered: declare the union
     * unconditionally whenever any fd park exists, rather than computing the
     * real reachable-directions set (which would still be READ|WRITE for any
     * task with a handshake_tls/write_tls park, since a single call site can
     * take either branch across different invocations). */
    bool has_io_park = node_has_socket_park(cg, mod, task->b);
    if (has_io_park) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "static const velo_task_io_t velo__io[] = "
                            "{{\"socket\", "
                            "VELO_IO_READ | VELO_IO_WRITE}};\n"));
        cx_push(cg, fn, cx_indent(cg));
    }
    /* COMPOSED, not branched. Owning a nursery and parking on an fd are
     * INDEPENDENT properties, exactly like the owner/child axes above — and
     * this was the fourth site in this slice to get that wrong (a review's
     * sweep found it after three had been fixed). As an owner-ELSE-io_park
     * chain, an owner-child that parks on a socket took the owner arm and
     * declared NO `.io` at all: the runtime's io_check_manifest then ABORTS the
     * process, while the VM runs the program fine. That is a hard backend
     * divergence on an owner-and-child task, not a decline. Compose
     * the terms so no combination can be dropped. */
    cx_push(cg, fn, cx_text(cg, "VELO_TASK_INFO(0, 1, 0, \""));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn,
            cx_text(cg, is_owner ? "\", \"generated Domain owner\""
                                 : "\", \"generated child task\""));
    /* A module entry says it suspends, whatever it parks on: the sync bridge's
     * refusal reads this, and a timer or channel park has no trait of its own.
     */
    bool suspends = cg->module_mode && is_entry_task(cg, task);
    if (is_owner || has_io_park || suspends) {
        cx_push(cg, fn, cx_text(cg, ",\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "               .flags = "));
        const char *sep = "";
        if (is_owner) {
            cx_push(cg, fn,
                    cx_text(cg, "VELO_TASK_FLAG_SPAWNS_TASKS | "
                                "VELO_TASK_FLAG_MESSAGING"));
            sep = " | ";
        }
        if (has_io_park) {
            cx_push(cg, fn, cx_text(cg, sep));
            cx_push(cg, fn, cx_text(cg, "VELO_TASK_FLAG_IO_WAITER"));
            sep = " | ";
        }
        if (suspends) {
            cx_push(cg, fn, cx_text(cg, sep));
            cx_push(cg, fn, cx_text(cg, "VELO_TASK_FLAG_SUSPENDS"));
        }
        if (has_io_park) {
            cx_push(cg, fn, cx_text(cg, ", .io = velo__io, .io_count = 1"));
        }
        cx_push(cg, fn, cx_text(cg, ");\n"));
    } else {
        cx_push(cg, fn, cx_text(cg, ");\n"));
    }
    if (suspends) {
        emit_module_cancel_note(cg, fn);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "switch (velo__self->sched_state) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_INFO:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    tl_velo_task_info = &velo__task_info;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    return VELO_TASK_STATUS_SUCCESS;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_INIT:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_READY:\n"));
    if (task_has_coop_loop(task->b) || task_has_step_site(cg, task)) {
        /* A coop loop (or a stepping row's site, which yields between its
         * quanta) resumes via a plain VELO_TASK_YIELD, which does NOT reset
         * sched_state (scheduler.c) — so the task re-enters here with
         * sched_state still YIELD. Break (re-dispatch at the saved state), or
         * the default arm would FAIL it on the first resume. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_YIELD:\n"));
    }
    /* TERMINATING breaks alongside INIT/READY rather than jumping straight to
     * the terminate label. The jump is re-issued below, AFTER the locals
     * restore, so a suspending cleanup sees initialised locals like any other
     * resume point — see the note at that site for why it cannot simply move
     * up here instead. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_TERMINATING:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    break;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "default:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    VELO_TASK_FAIL(velo__self);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));

    if (cg->native_has_fallible) {
        /* No fault site latched at the start of this slice (T2b) — the slot is
         * per-THREAD and the previous task to run on it may have faulted.
         * Safe on a TERMINATING resume too: the site was already taken into
         * this task's own field, first-wins, before it suspended. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgsite_reset();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgmsg_reset();\n"));
    }

    /* Bring up the per-run arena exactly once (the code below re-runs on every
     * resume), and alias the persisted arena / socket-pool / error-latch so the
     * reused native op emission is uniform with a plain task. (void)-guarded:
     * the owner carries these fields but may not use them. */
    if (native_uses_arena(cg)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__started) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo__t->velo__started = true;\n"));
        /* Once per task kind (a function-local flag, so a task start pays
         * one load): the settle release above, keyed by this run_fn. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    static atomic_bool velo__settle_on;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (!atomic_load_explicit(&velo__settle_on, "
                            "memory_order_acquire)) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        (void)velo_task_settle_register("
                            "velo__self->run_fn, "));
        cx_push(cg, fn, lower_async_run_name(cg, task));
        cx_push(cg, fn, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "settle);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        atomic_store_explicit(&velo__settle_on, "
                            "true, memory_order_release);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        if (cg->native_has_fallible) {
            /* Ahead of the argument fill below, as on the sync entry: its
             * allocation must latch here, not in whatever the slot last named.
             */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_cgerr_bind(&velo__t->velo__status);"
                                "\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo_arena_init(&velo__t->velo__arena, 0);"
                            "\n"
                            "    velo_arena_set_counted(&velo__t->velo__arena);"
                            "\n"));
        if (cg_task_has_ll(cg, task)) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg,
                            "    velo_arena_init(&velo__t->velo__ll, 0);\n"
                            "    velo_arena_set_counted(&velo__t->velo__ll);\n"
                            "    velo_arena_tail_link(&velo__t->velo__arena, "
                            "&velo__t->velo__ll);\n"));
        } else if (cg_task_ll_child(cg, task)) {
            /* a per-call region of the arena this child allocates in, given
             * back at its terminate (cg_task_ll_child) */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_arena_borrow_spare("
                                "&velo__t->velo__ll, "));
            cx_push(cg, fn, cx_text(cg, ll_child_lender(frame)));
            cx_push(cg, fn, cx_text(cg, ");\n"));
        }
        /* SNAPSHOT-AT-SPAWN privatisation: each by-ref param's arg was deep-
         * copied into a region the OWNER built AT the spawn call (see
         * emit_native_spawn_arg); the param field already points into it. Adopt
         * that region here — the child now owns it (freed at terminate). NO
         * copy at entry: the snapshot was taken at spawn, so a mutation never
         * escapes to the parent AND a later parent mutation of the arg cannot
         * reach or race the child (call-by-value). A str/scalar param needs no
         * region (a str is immutable, shared safely; a scalar is by value).
         * Keyed on the CHILD axis, the SAME one the struct member uses. It read
         * `!is_owner` while the member had moved to is_child, so an owner-child
         * with a by-ref param declared the field and had the owner fill it,
         * then never adopted or destroyed it: a leak of the region plus its
         * copied body, measured under ASan. Member, adopt and destroy are one
         * set — see param_needs_arg_region. */
        if (is_child) {
            for (size_t i = 0; i < task->items.count; i++) {
                const velo_ast_node_t *prm = task->items.items[i];
                if (!param_needs_arg_region(cg, prm)) {
                    continue;
                }
                char rn[CG_FOR_TEMP_NAME_MAX];
                int m = spawn_arg_region_name(prm->text, prm->text_len, rn,
                                              sizeof rn);
                const char *rdup = cx_intern(cg, rn, (uint32_t)m);
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "    velo_region_adopt(velo__t->"));
                cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
                cx_push(cg, fn, cx_text(cg, ");\n"));
            }
        }
        /* THE ENTRY'S ARGUMENT LINE (EMB5), for an ASYNC `main(args: str)` OR
         * `main(argv: List[str])`.
         *
         * The async twin of emit_native_main_task's prologue, and it has to be
         * a twin rather than a shared line because the two lowerings put the
         * parameter in different places: a sync entry declares it as a LOCAL,
         * while here it is a task-struct MEMBER that the resume path restores
         * on every slice. So this fills the member, and it must do so INSIDE
         * the start-once block — filling it on every resume would re-mint the
         * string/list into the arena once per slice, and filling it after the
         * restore below would be writing the member the restore has already
         * read.
         *
         * Missing this is what SEGFAULTED for the `str` form: the member was
         * declared, hoisted and restored, and held calloc'd NULL for the whole
         * run (parity rc=139). The compiler could not see it — every line
         * involved was present and well-typed — which is why the shared
         * predicate, not vigilance, is the fix. The `List[str]` form's own gap
         * was the same class one axis over: this arm was
         * MISSING entirely, so a List[str] `argv` fell into the `str` arm below
         * and got a `velo_cgstr *` written into a `velo_list_i64 *` member —
         * GENERATED C DID NOT COMPILE, not a segfault, but the same "one fill,
         * one shape, no second copy" fix either way.
         *
         * NO `(void)` HERE, unlike the sync prologue's twin: this fills a
         * task-struct MEMBER, and the park path's save-back
         * (`velo__t-><name> = <name>;`) is itself a use, so an async entry that
         * never mentions the parameter still compiles. The sync arm has no such
         * save-back and needs the guard — see it before deleting either.
         *
         * `&velo__t->velo__arena` spelled out, because the `velo__arena` alias
         * is emitted just below this block. In MODULE mode the source is the
         * factory's copy (`velo__t->velo__args`), not the recorded argv. */
        const velo_ast_node_t *entry_args = entry_args_param(cg, task);
        if (entry_args != NULL && entry_args_is_list(entry_args)) {
            /* `cg->indent` is bumped for the call only, to match the
             * hand-indented `"    "` prefix this whole start-once block
             * already uses (the `velo__started`/`velo_arena_init` lines
             * above) rather than a real cg-tracked nested block — the helper
             * builds its own nested loop on top of whatever `cg->indent` is
             * at entry, so this is what makes its output land one level in,
             * same as the `str` arm's hand-written prefix does. */
            if (cg->module_mode) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "    velo__t->"));
                cx_push(cg, fn,
                        cx_ident(cg, entry_args->text, entry_args->text_len));
                cx_push(cg, fn,
                        cx_text(cg, " = velo_cg_tokenize_list("
                                    "&velo__t->velo__arena, "
                                    "velo__t->velo__args);\n"));
            } else {
                cg->indent++;
                emit_entry_argv_list_fill(cg, fn, "velo__t->", false,
                                          entry_args, "&velo__t->velo__arena");
                cg->indent--;
            }
        } else if (entry_args != NULL) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "    velo__t->"));
            cx_push(cg, fn,
                    cx_ident(cg, entry_args->text, entry_args->text_len));
            cx_push(cg, fn,
                    cx_text(cg, cg->module_mode ? " = velo_cg_extern_str("
                                                  "&velo__t->velo__arena, "
                                                  "velo__t->velo__args);\n"
                                                : " = velo_cg_extern_str("
                                                  "&velo__t->velo__arena, "
                                                  "velo_os_args_line());\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        if (frame) {
            /* a hidden spawn that borrowed a struct this body
             * may write hands its own arena down; allocate there
             * (task_borrows_caller_frame's doc). */
            cx_push(cg, fn,
                    cx_text(cg, "velo_arena_t *velo__arena = "
                                "velo__t->velo__borrow_arena != NULL ? "
                                "velo__t->velo__borrow_arena : "
                                "&velo__t->velo__arena;\n"));
        } else {
            cx_push(cg, fn,
                    cx_text(cg, "velo_arena_t *velo__arena = "
                                "&velo__t->velo__arena;\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__arena;\n"));
        if (cg_task_has_ll(cg, task) || cg_task_ll_child(cg, task)) {
            /* a region root's is linked to the task's own arena's tail
             * chain, and a body that borrows its caller's frame has none
             * (the hidden spawn refuses it, lower_native_async_spawn_call);
             * a parking per-call task's is borrowed from velo__arena */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_arena_t *velo__ll = "
                                "&velo__t->velo__ll;\n"));
        }
        uint16_t dests =
            cg_task_ll_child(cg, task) ? cg_task_ll_dests(cg, task) : 0;
        for (int j = 0; j < VELO_LANG_LL_DEST_MAX; j++) {
            if (((dests >> j) & 1u) != 0) {
                /* the region the hidden spawn named, else the child's own
                 * (design 7.11), re-derived on every resume */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 "velo_arena_t *velo__dst%d = "
                                 "velo__t->velo__dst%d != NULL ? "
                                 "velo__t->velo__dst%d : velo__ll;\n",
                                 j, j, j));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "(void)velo__dst%d;\n", j));
            }
        }
    }
    /* Each pool pointer: this task's own, or (a frame-borrowing child under a
     * hidden spawn) the caller's (task_borrows_caller_frame). The terminate
     * frees name the OWN pools, which a borrowing child leaves empty. */
    if (cg->native_has_sockets) {
        emit_pool_alias(cg, fn, frame, "velo_lang_socket_pool_t", "sockets");
    }
    if (cg->native_has_files) {
        emit_pool_alias(cg, fn, frame, "velo_lang_file_pool_t", "files");
    }
    if (cg->native_has_channels) {
        emit_pool_alias(cg, fn, task_borrows_caller_chans(cg, task),
                        "velo_chan_pool_t", "chans");
    }
    if (velo_async_needs_regions(cg, task, is_owner)) {
        emit_pool_alias(cg, fn, frame, "velo_lang_region_pool_t", "regions");
    }
    if (cg->native_has_reqchan) {
        /* The owed-reply table every owes / accept / reply site reads: this
         * task's own, or (a hidden spawn of an owed-table borrower) the
         * caller's (task_borrows_caller_owed). The ask state and the
         * terminate's settle stay on the OWN table. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, task_borrows_caller_owed(cg, task)
                                ? "velo_lang_reqstate_t *velo__owed = "
                                  "velo__t->velo__borrow_rq != NULL ? "
                                  "velo__t->velo__borrow_rq : "
                                  "&velo__t->velo__rq;\n"
                                : "velo_lang_reqstate_t *velo__owed = "
                                  "&velo__t->velo__rq;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__owed;\n"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_error_code_t *velo__err = "
                            "&velo__t->velo__status;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__err;\n"));
    }
    emit_err_bind(cg, fn);

    /* Drain child completions delivered while parked before resuming (keeps the
     * nursery's outstanding count current and the mailbox from overflowing, so
     * an `await` — which parks on the mailbox but consumes no completion — is
     * safe), once the Domain is open. Mirrors lang_vm_run_fn's top-of-dispatch
     * drain. */
    if (is_owner) {
        /* EVERY OPEN SCOPE, not just one. Which scopes are open at a resume is
         * control-flow dependent, so this sweeps the array and skips the closed
         * ones — `owner_id > 0` is the structural "open" test (fini leaves it
         * -1). Sweeping is cheap and it is also nearly redundant: the drain has
         * been stack-aware since slice 4a, so the FIRST open scope consumes the
         * whole mailbox and hands each envelope to whichever scope owns that
         * sender; the rest then find it empty. Cheap insurance against the one
         * ordering where slot 0 is closed and an inner scope is not.
         *
         * Innermost first like every other sweep in this file. The direction is
         * genuinely IRRELEVANT here — the drain demuxes by sender, so any open
         * scope drains the lot — but this was the one ascending loop among five
         * descending ones, which invites the reader to conclude the direction
         * never matters. At the cleanup sweeps it does. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         task_nursery_slots(cg, mod, task) - 1));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".owner_id > 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        velo_nursery_drain(&velo__t->"
                            "velo__nursery[velo__nsi], velo__self, "
                            "NULL, NULL);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }

    /* Persisted locals become plain C locals, restored from the struct on each
     * re-entry (none on the first) and saved back before each park. A
     * spawn-bound local is a velo_future_t*. */
    local_set_t all = {0};
    local_set_t futures = {0};
    if (spawned_sync) {
        /* Params only: the body is not lowered here, and a restored-
         * but-unused body local is a fatal -Wunused-variable in the parity
         * suite's C compile. The task STRUCT still fields the body locals —
         * an unused field warns nowhere — because the struct emitter runs the
         * full collector; only this restore narrows. */
        for (size_t i = 0; i < task->items.count; i++) {
            local_add(&all, task->items.items[i]->text,
                      task->items.items[i]->text_len);
        }
    } else {
        collect_async_locals(cg, mod, task, &all, &futures);
    }
    cg->locals = &all;
    /* The escape-gated per-binding region-slot names: the adopt sites below
     * route each member through its `<name>___I___brgn` slot instead of the
     * velo__regions pool. The SAME collector ran at struct emission to declare
     * the fields; recomputed from the same inputs here, exactly as `all` is.
     */
    local_set_t region_slots = {0};
    collect_region_slot_bindings(cg, mod, task, &region_slots);
    cg->region_slots = &region_slots;
    local_set_t chan_holds = {0};
    collect_chan_hold_bindings(cg, task, &chan_holds);
    cg->chan_holds = &chan_holds;
    for (size_t i = 0; i < all.count; i++) {
        uint32_t nlen = (uint32_t)strlen(all.names[i]);
        cx_push(cg, fn, cx_indent(cg));
        if (local_seen(&futures, all.names[i], nlen)) {
            cx_push(cg, fn, cx_text(cg, "velo_future_t *"));
        } else {
            const velo_ast_node_t *sdecl = NULL;
            const struct velo_lang_type *ltype = NULL;
            cg_ctype_t lt = native_local_type(cg, mod, task, all.names[i], nlen,
                                              &sdecl, &ltype);
            cx_push(cg, fn,
                    cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL,
                                 ltype, (int)lt, NULL));
        }
        cx_push(cg, fn, cx_copy_n(cg, CX_IDENT, all.names[i], nlen));
        cx_push(cg, fn, cx_text(cg, " = velo__t->"));
        cx_push(cg, fn, cx_copy_n(cg, CX_IDENT, all.names[i], nlen));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        /* restore this name's EXTRA identity members
         * (cg_frame_collect_idents) too, mirroring the struct decl.
         * Skipped for `spawned_sync`: `all` there is PARAMS ONLY (the body,
         * where every rebinding lives, is not lowered in THIS function at
         * all — it calls the plain fn instead), so a param-name identity
         * extra here would declare a C local this function never reads or
         * writes, an unused-variable fault. */
        if (!spawned_sync && !local_seen(&futures, all.names[i], nlen)) {
            struct cg_frame_idents idents;
            cg_frame_collect_idents(cg, mod, task, all.names[i], nlen, &idents);
            for (int k = 1; k < idents.count; k++) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_delegate2(cg, cx_emit_native_type, mod,
                                     idents.idents[k].sdecl, NULL,
                                     idents.idents[k].ltype,
                                     (int)idents.idents[k].ct, NULL));
                cx_push(
                    cg, fn,
                    cg_frame_member_spelling(cg, all.names[i], nlen, k + 1));
                cx_push(cg, fn, cx_text(cg, " = velo__t->"));
                cx_push(
                    cg, fn,
                    cg_frame_member_spelling(cg, all.names[i], nlen, k + 1));
                cx_push(cg, fn, cx_text(cg, ";\n"));
            }
        }
    }
    if (!spawned_sync) {
        /* `(void)<param>;` for every one of THIS task's own PARAMS (never a
         * computed body local). A param may legitimately go
         * unread by its own body: `self` on a protocol method that ignores
         * the receiver, or any other argument the author never consults.
         * The plain-fn form already tolerates exactly that
         * (-Wno-error=unused-parameter, tools/codegen_parity.cflags), but
         * restored here it is a plain C LOCAL, not a parameter — an unread
         * one is -Wunused-variable, which the same file leaves FATAL on
         * purpose (the dropped-manifest class).
         *
         * This bites specifically a METHOD dispatched async through a
         * protocol whose implementations disagree on parking: the whole
         * dispatch lowers async the moment ANY reachable implementation
         * parks (proto_async_dispatch_ok), so a NON-parking sibling's
         * `_run` wrapper is built here too — and unlike a top-level task
         * (the `spawned_sync` arm, which calls the plain fn and so
         * always passes every param as a real argument) a method is
         * excluded from that arm (its plain name needs the enclosing
         * struct this emitter does not carry), so it takes this inline
         * walk. When that non-parking body never itself parks, no
         * before-a-park save-back (`velo__t-><name> = <name>;`) ever runs
         * either — the ordinary "a param is used because something writes
         * it back before yielding" cover this file relies on everywhere
         * else — so a param the body never reads is genuinely, silently
         * unreferenced.
         *
         * `(void)` unconditionally, never a computed "is this param read"
         * check, for the same reason `(void)velo__t;` above is unconditional
         * rather than derived: that condition would be a new copy of a
         * disjunction already paid for elsewhere, drifting the moment the
         * body's shape changes. Scoped to PARAMS ONLY (task->items, never
         * `all`) so a genuinely dead COMPUTED local — the class this
         * cflags file's -Wunused-variable exists to catch — stays fatal;
         * every computed local's own declare/assign split (a separate
         * `= 0;` then `<name> = <expr>;`) already makes an assignment its
         * own use, so this loop would be redundant there and is not
         * extended to it. Pinned by native_protocol_dispatch_mixed_unread_self
         * / _unread_param / native_protocol_dispatch_three_mixed
         * (tests/lang_cases/codegen/) — teeth-checked by reverting this
         * block alone (tools/teeth_run.sh against this file: exactly those
         * three cases fail to compile, nothing else). */
        for (size_t i = 0; i < task->items.count; i++) {
            const velo_ast_node_t *prm = task->items.items[i];
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)"));
            cx_push(cg, fn, cx_ident(cg, prm->text, prm->text_len));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
    }
    if (task_has_coop_loop(task->b)) {
        /* The per-slice coop state shared by the task's coop loops
         * (velo/lang/coop_tick.h): declared (and re-initialised) BEFORE the
         * resume-dispatch goto, so each resume gets a fresh window — the
         * count is per-slice, not per-loop. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_coop_tick_t velo__coop = VELO_COOP_TICK_INIT;"
                            "\n"));
    }
    /* The resume dispatch: a `switch (velo__self->user_state)` that `goto`s a
     * `_sN_label` sitting deep INSIDE the body — past every local declaration
     * above, and into a loop / if / match body below. Pushed here as a
     * PLACEHOLDER node and filled in AFTER the body walk, so its case list
     * comes from the walk's own state counter — there is no separately
     * computed state count to drift from the labels the walk actually emitted
     * (the class the old READY_ENTER_%d + native_block_park_count pairing had
     * to pin with an assert).
     *
     * C11 permits a goto to jump into a block past a scalar or pointer
     * declaration (the local
     * is simply uninitialised at the label, which is why we restore persisted
     * locals up front and never read a skipped setup). The ONE thing C11
     * forbids (6.8.6.1) is jumping into — or over — the scope of a
     * variably-modified type (a VLA); such a goto is ill-formed, not merely
     * uninitialised.
     *
     * We are safe by construction: every task-body local is a FIXED-SIZE scalar
     * or pointer (int64_t, bool, velo_cgstr *, velo_list_i64 *, a struct
     * pointer), and everything variable-sized is heap/arena-allocated behind a
     * pointer — never an inline `T buf[n]`. This is not a concession we make to
     * enable resume; the stackless model FORBIDS a VLA from mattering anyway: a
     * park RETURNS from this run_fn and unwinds the C stack, so a stack VLA
     * could never carry its data across a resume. Heap/arena is the only home
     * for cross-park state, so a VLA buys nothing and costs nothing to forgo.
     *
     * LOAD-BEARING INVARIANT: keep task-body locals fixed-size and heap/arena
     * anything variable-length. The day a codegen path emits a runtime-sized
     * stack array inside a task body, this dispatch's goto into that scope
     * becomes ill-formed C11 — a subtle miscompile, not a clean decline. */
    if (task->is_generator) {
        /* The SPAWNED generator's frame (slice-1 scaffold): the hidden
         * collector every `yield` appends into. Declared at function scope,
         * BEFORE the resume dispatch (whose gotos land inside label scopes)
         * — and safe to re-init on every entry precisely because a generator
         * body is PARK-FREE (the checker rejects every suspending
         * construct), so this run_fn never resumes mid-collect. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_list_i64 *velo__gen_acc = "
                            "velo_cglist_i64_new(velo__arena, "
                            "(const int64_t *)0, 0);\n"));
        if (cg->trace_gen) {
            /* --trace-gen: the SPAWNED instance's record.
             * Zeroed on every entry like the collector beside it; it is
             * minted at state 0 and read at terminate, both in the body's
             * one entry (a terminate-only entry sees it zero: untraced, the
             * VM's never-ran child). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_gen_trace_t velo__gtr = {0};\n"));
        }
    }
    /* THE TERMINATING JUMP, re-issued here rather than from the entry switch.
     *
     * Cleanup can suspend, so it needs initialised locals like any other resume
     * point — and everything above this line is what initialises them. Jumping
     * from inside the entry switch skipped the locals restore entirely, which
     * left the terminate phase reading indeterminate C locals and unable to
     * persist them (persisting would have written garbage into the task
     * struct).
     *
     * The restore in turn cannot be hoisted ABOVE the entry switch, and that is
     * the only thing the INFO arm constrains: the info probe calls this run_fn
     * with a bare stack header (velo_task_request_info's
     * `velo_task_header_t query = {0}`), so velo__t is not a real task struct
     * on that path and a velo__t-> read above the switch is out of bounds. INFO
     * `return`s from inside the switch, so it constrains nothing below it —
     * this jump's position is settled by the locals restore alone. (If hoisting
     * the restore ever became useful, the move is to pull the INFO early-return
     * out ahead of it as a bare `if`, not to work around it here.)
     *
     * Consequence worth knowing: a task signalled before it ever ran now runs
     * the once-only started/arena block on its way to terminate. Harmless — the
     * arena init is balanced by the terminate fini, and the by-ref spawn-arg
     * regions are freed either way, since terminate's velo_region_destroy is
     * unconditional and a region may be destroyed by the producer that never
     * published it (region.h). */
    /* every expression the walk below lowers straight into this
     * run_fn sequences its operands like a sync statement does; the temps
     * are declared HERE, at function scope, before every jump forward. */
    cg_fn_seq_saved_t fn_seq;
    cg_fn_seq_open(cg, fn, mod, &fn_seq);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__self->sched_state == "
                        "VELO_TASK_STATUS_TERMINATING) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__terminate;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An async STRUCT method on a None receiver faults before its body, like
     * the sync prologue. */
    if (cg->native_has_fallible && cg_method_owner_struct(cg, task) != NULL) {
        cx_node_t *g = cx_method_none_guard(
            cg, task, cx_text(cg, "goto velo__terminate;\n"));
        if (g != NULL) {
            cx_push(cg, fn, g);
        }
    }

    cx_node_t *dispatch = cx_seq(cg);
    cx_push(cg, fn, dispatch);

    cg->in_native_main_task = true; /* a `return` stores result + goto term */
    cg->cur_native_task = task;
    /* Defer arming is PER-FUNCTION (both sync emitters reset it too): a
     * fallible child's armed defers must not leak into the NEXT async
     * task's emission — they once ran the child's defer bodies inside
     * main's return path, a silent backend divergence (review B2; it was
     * unreachable while fallible spawn was fenced). */
    cg->n_eu_defers = 0;
    cg->in_eu_defer_body = 0;
    cg->eu_defer_entry_loop_depth = 0;
    /* -1 = not inside a Domain body. Reset for the same reason the defers are:
     * a stale mark would make a `return` emit a drain-join for a nursery that
     * is not open. */
    cg->n_domain_marks = 0;
    cg->implicit_nursery_slot = task_implicit_nursery_slot(task);
    int state = 0;
    int if_seq =
        0; /* structural if/else/end label counter (not resume states) */
    /* THE CANCEL PLAN — only for a task with a chain
     * (task_has_cancel_chain: a defer, or a sync call to a parking callee),
     * so every other task emits exactly what it did before. The checker's
     * typeinfo is alive for the whole emission (codegen_emit), which the
     * plan reads. State 0 is the entry: nothing is armed there. */
    velo_lang_cancel_plan_destroy(cg->cplan);
    cg->cplan = NULL;
    if (task_has_cancel_chain(cg, task) &&
        velo_lang_cancel_plan_create(cg->prog, task, &cg->cplan) !=
            VELO_SUCCESS) {
        cg_fail(cg, task, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory building the cancel plan");
    }
    /* A fault enters the same chain (§10, lower_fault_defers). */
    cg->fchain_task =
        cg->cplan != NULL && cg_task_has_fault_fields(cg, task) ? task : NULL;
    for (size_t i = 0; i < cg->fault_live_cap; i++) {
        cg->fault_live[i] = false;
    }
    /* THE RESUME STATES: every park below numbers its state
     * from this plan's row (cg_resume_state), in the order the walk takes
     * them; the post-walk reservations number on from its last. */
    velo_lang_gen_plan_destroy(cg->rplan);
    cg->rplan = NULL;
    if (!cg->failed) {
        velo_error_code_t rrc =
            velo_lang_gen_plan_create(cg->prog, task, &cg->rplan);
        if (rrc != VELO_SUCCESS) {
            cg_fail(cg, task, rrc,
                    rrc == VELO_ERROR_OUT_OF_MEMORY
                        ? "out of memory building the task's resume plan"
                        : "internal: the task's resume plan could not be "
                          "built");
        }
    }
    for (int i = 0; i < cg->cancel_head_cap; i++) {
        cg->cancel_head[i] = -2;
    }
    for (size_t i = 0; i < cg->cancel_call_fut_cap; i++) {
        cg->cancel_call_fut[i] = NULL;
    }
    cg_cancel_note_none(cg, 0);
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_text(cg, "_s0_label:;\n"));
    if (task->is_generator) {
        /* --trace-gen: the spawned generator mints when its body first runs
         * (the VM's child harness, lang_vm_child_run). */
        cx_push(cg, fn,
                cg_gen_trace_mint(cg, task, "&velo__gtr", VELO_GEN_TRACE_SPAWN,
                                  "0"));
    }
    bool implicit_owner = task_has_async_call_root(cg, mod, task);
    if (implicit_owner) {
        char lbuf[CG_FOR_TEMP_NAME_MAX];
        int ln = snprintf(lbuf, sizeof lbuf, "velo__%.*s_implicit_end",
                          (int)task->text_len, task->text);
        if (ln <= 0 || (size_t)ln >= sizeof lbuf) {
            cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                    "an implicit owner's end label is too long to lower");
            cg_fn_seq_close(cg, &fn_seq);
            cg->frame_decl = NULL;
            cg->async_scope_pools = 0;
            cg->region_slots = NULL;
            cg->chan_holds = NULL;
            local_set_free(&region_slots);
            local_set_free(&chan_holds);
            return;
        }
        /* Every consumer of this label formats it with %s, so it must be a
         * valid C string — cx_intern guarantees that for every caller. */
        cg->implicit_end_label = cx_intern(cg, lbuf, (uint32_t)ln);
    }
    if (implicit_owner) {
        /* The sync-call-to-async shape: the whole body is the implicit
         * Domain block — nursery init here (state-0 flow only; every resume
         * enters via a label past this), the drain-join after the loop. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_nursery_init(&velo__t->velo__nursery[%d], "
                         "velo__self);\n",
                         cg->implicit_nursery_slot));
    }
    if (spawned_sync && !cg->failed) {
        /* THE SUBSTITUTION: the body is the plain function — call it.
         * The pool prefix mirrors lower_native_signature's latch order
         * exactly (arena, files, chans, sockets, err — each aliased above
         * under the SAME program-wide latch that put it in the signature),
         * then every param, restored as a C local just above; a by-ref
         * param's local already points into its adopted spawn-arg region,
         * which is precisely what a call site passes. The store keys on the
         * SAME predicate that emitted the velo__result member
         * (task_ret_ctype != CT_VOID) — the member-on-one-axis /
         * writer-on-another drift is the recorded defect shape. Falls
         * through into velo__terminate, which fulfills the future from
         * velo__result / velo__status as for any child. */
        cx_push(cg, fn, cx_indent(cg));
        if (task_ret_ctype(cg, task) != CT_VOID) {
            cx_push(cg, fn, cx_text(cg, "velo__t->velo__result = "));
        }
        /* THE ONE-PLACE NAME SPELLING, never by hand: an imported decl's
         * plain fn is `velo_user_<module>___M___<name>`, and a
         * hand-spelled `velo_user_<name>` here emitted uncompilable C for a
         * spawned-but-sync task in an imported module (review Blocker —
         * `--emit-c` exits 0 on it, so only the parity gates can see the
         * class). The trampoline reads the decl's own mod_id, exactly as
         * lower_native_signature does for the definition. */
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_user_name_pfx, mod, task,
                             cg->user_prefix, NULL, 0, NULL));
        cx_push(cg, fn, cx_text(cg, "("));
        bool cfirst = true;
        if (native_uses_arena(cg)) {
            cx_push(cg, fn, cx_text(cg, "velo__arena"));
            cfirst = false;
        }
        if (cg_task_has_ll(cg, task)) {
            cx_push(cg, fn, cx_text(cg, ", velo__ll"));
        }
        if (cg->native_has_files) {
            cx_push(cg, fn, cx_text(cg, cfirst ? "" : ", "));
            cx_push(cg, fn, cx_text(cg, "velo__files"));
            cfirst = false;
        }
        if (cg->native_has_channels) {
            cx_push(cg, fn, cx_text(cg, cfirst ? "" : ", "));
            cx_push(cg, fn, cx_text(cg, "velo__chans"));
            cfirst = false;
        }
        if (cg->native_has_sockets) {
            cx_push(cg, fn, cx_text(cg, cfirst ? "" : ", "));
            cx_push(cg, fn, cx_text(cg, "velo__sockets"));
            cfirst = false;
        }
        if (cg->native_has_fallible) {
            cx_push(cg, fn, cx_text(cg, cfirst ? "" : ", "));
            cx_push(cg, fn, cx_text(cg, "velo__err"));
            cfirst = false;
        }
        for (size_t i = 0; i < task->items.count; i++) {
            const velo_ast_node_t *p = task->items.items[i];
            cx_push(cg, fn, cx_text(cg, cfirst ? "" : ", "));
            cfirst = false;
            cx_push(cg, fn, cx_ident(cg, p->text, p->text_len));
        }
        cx_push(cg, fn, cx_text(cg, ");\n"));
    }
    if (!spawned_sync) {
        for (size_t i = 0; i < task->b->items.count && !cg->failed; i++) {
            const velo_ast_node_t *st = task->b->items.items[i];
            /* A statement boundary: declare what the last one reserved.
             */
            cg_fn_seq_drain(cg);
            /* The TOP-LEVEL half of the fault-site cursor (T2b); the nested
             * half is emit_async_branch. No save/restore is needed here — this
             * IS the outermost statement scope of the run_fn. */
            if (cg->native_has_fallible) {
                cg->cur_fault_site = cg_fault_site_index(cg, mod, st);
                cg->cur_fault_node = st;
            } else if (cg->native_depth_fatal) {
                cg->cur_fault_node = st; /* the fatal recursion guard's */
                cg->cur_fault_mod = mod;
            }
            /* The exit plan's S0 recorder key (exit_plan.h): per
             * statement; none once the body is walked. */
            cg->exit_rec_key = NULL;
            (void)cg_exit_rec_stmt(cg, st);
            /* classify FIRST, then switch over the
             * shape with NO `default:` (cg_stmt_shape_t's own doc,
             * codegen_gate_internal.h) -- the same classification the five
             * nested walkers and the gate's top-level half
             * (task_top_stmt_admits, codegen_native.c) read. A `case` that does
             * not take the statement `break`s to the ordinary real-C lowering
             * below the switch (lower_native_stmt); each case calls exactly the
             * arms a statement of that shape can reach. */
            switch (classify_async_stmt(cg, mod, st)) {
            case CG_STMT_SLEEP:
                emit_async_sleep_park(cg, fn, mod, task, st, &all, &state);
                continue;
            case CG_STMT_SELECT:
                /* a futureless (`readable`) select at the task's
                 * top level — the gate admits no other select here — through
                 * the one select emitter every context shares. */
                cx_push(cg, fn,
                        lower_native_select(cg, mod, task, st, &state, &all,
                                            &if_seq, /*lctx=*/NULL));
                continue;
            case CG_STMT_IF:
                /* A top-level if whose branch(es) contain a park: lower it as
                 * a manual goto machine so the park can be a resume state. A
                 * park-free if keeps its ordinary real-C lowering below. */
                if (node_has_async_or_call(cg, mod, st)) {
                    emit_async_if(cg, fn, mod, task, st, &all, &state, &if_seq,
                                  /*lctx=*/NULL);
                    continue;
                }
                break;
            case CG_STMT_AWAIT_EXPR:
                /* An await-bearing MATCH subject, ASSIGN right-hand side or
                 * statement-position print() (declined at this level by the
                 * gate, codegen_native.c): this walk has no arm of its own for
                 * the shape (a top-level await has no Domain), so it routes as
                 * its AST kind would -- a MATCH below, an ASSIGN through the
                 * binding arms. */
                if (st->kind == VELO_AST_MATCH) {
                    if (node_has_async_or_call(cg, mod, st)) {
                        emit_async_match(cg, fn, mod, task, st, &all, &state,
                                         &if_seq, /*lctx=*/NULL);
                        continue;
                    }
                    break;
                }
                if (emit_top_socket_park_bind(cg, fn, mod, task, st, &all,
                                              &state) ||
                    emit_top_async_call_bind(cg, fn, mod, task, st, &all,
                                             &state) ||
                    emit_top_tryprop_bind(cg, fn, mod, task, st, &all,
                                          &state) ||
                    emit_top_recv_bind(cg, fn, mod, task, st, &all, &state)) {
                    continue;
                }
                break;
            case CG_STMT_MATCH:
                /* A top-level match whose arm body parks: a goto machine so
                 * the park can be a resume state. A park-free match keeps its
                 * ordinary real-C lowering below. */
                if (node_has_async_or_call(cg, mod, st)) {
                    emit_async_match(cg, fn, mod, task, st, &all, &state,
                                     &if_seq, /*lctx=*/NULL);
                    continue;
                }
                break;
            case CG_STMT_LOOP_COOP:
                /* A `coop while`/`coop for` — one self-looping
                 * cooperative-yield state (the budget) plus any body parks.
                 * Shared frame helper. */
                emit_async_loop(cg, fn, mod, task, st, /*coop=*/true, &all,
                                &state, &if_seq, /*lctx=*/NULL);
                continue;
            case CG_STMT_LOOP_RECV:
                /* A channel recv-loop `while <cond>: <t> [op]= recv(ch);
                 * <rest>` — one self-looping recv park state. Shared helper. */
                emit_async_recv_loop(cg, fn, mod, task, st, &all, &state);
                continue;
            case CG_STMT_LOOP_PARK:
            case CG_STMT_PLAIN:
                /* A plain (non-coop) for/while whose body PARKS each iteration
                 * (a `sleep`, an fd/recv park) — a resumable goto-loop with no
                 * budget yield, the same plain path used inside an if /
                 * Domain. The gate (native_park_loop_ok, in_domain=false)
                 * admits exactly the range for / indexed list-or-string for /
                 * native-cond while shape emit_async_loop handles. Keyed on
                 * node_has_async_or_call, not the shape: a park-free
                 * resumable loop (CG_STMT_LOOP_PARK through
                 * loop_lowers_resumable) keeps its real-C lowering here, and
                 * a parking loop loop_lowers_resumable did not claim is
                 * CG_STMT_PLAIN. */
                if ((st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR) &&
                    node_has_async_or_call(cg, mod, st)) {
                    emit_async_loop(cg, fn, mod, task, st, /*coop=*/false, &all,
                                    &state, &if_seq, /*lctx=*/NULL);
                    continue;
                }
                /* An ASSIGN the binding shapes did not claim (a compound op,
                 * or a non-name target) still reaches the two root arms, as
                 * it did under the old if-chain. */
                if (emit_top_async_call_bind(cg, fn, mod, task, st, &all,
                                             &state) ||
                    emit_top_tryprop_bind(cg, fn, mod, task, st, &all,
                                          &state)) {
                    continue;
                }
                break;
            case CG_STMT_SOCKET_PARK_BIND:
                if (emit_top_socket_park_bind(cg, fn, mod, task, st, &all,
                                              &state)) {
                    continue;
                }
                break;
            case CG_STMT_COMPLEX_NONE_CALL:
                if (emit_top_complex_none_call(cg, fn, mod, task, st, &all,
                                               &state)) {
                    continue;
                }
                break;
            case CG_STMT_HOISTED_CALL_DISCARD:
                if (emit_top_hoisted_discard(cg, fn, mod, task, st, &all,
                                             &state)) {
                    continue;
                }
                break;
            case CG_STMT_ASYNC_CALL_BIND:
                if (emit_top_async_call_bind(cg, fn, mod, task, st, &all,
                                             &state)) {
                    continue;
                }
                break;
            case CG_STMT_TRYPROP_ROOT:
                if (emit_top_tryprop_bind(cg, fn, mod, task, st, &all,
                                          &state) ||
                    emit_top_tryprop_discard(cg, fn, mod, task, st, &all,
                                             &state) ||
                    emit_top_tryprop_hoist(cg, fn, mod, task, st, &all,
                                           &state)) {
                    continue;
                }
                break;
            case CG_STMT_RETURN:
                if (emit_top_tryprop_hoist(cg, fn, mod, task, st, &all,
                                           &state) ||
                    emit_top_return_subst(cg, fn, mod, task, st, &all,
                                          &state)) {
                    continue;
                }
                break;
            case CG_STMT_WITH_DOMAIN:
                emit_async_domain_block(cg, fn, mod, task, st, &all, &state,
                                        &if_seq,
                                        /*lctx=*/NULL);
                continue;
            case CG_STMT_BLOCK:
                if (node_has_async_or_call(cg, mod, st)) {
                    emit_async_branch(cg, fn, mod, task, st, &all, &state,
                                      &if_seq, /*lctx=*/NULL);
                    continue;
                }
                break;
            case CG_STMT_RECV_BIND:
                if (emit_top_recv_bind(cg, fn, mod, task, st, &all, &state)) {
                    continue;
                }
                break;
            case CG_STMT_RECV_DISCARD:
                /* A bare, DISCARDED recv at the task's top level -- the
                 * standalone-bind arm's own twin, same emitter. */
                emit_async_recv_discard(cg, fn, mod, task, st, &all, &state);
                continue;
            case CG_STMT_CHAN_SEND:
                /* A bounded program's send parks on full — one of TWO live
                 * emission chokepoints, this one for a task's top-level
                 * statements; the other is emit_async_branch's send arm, for
                 * a send nested in an if / match arm / loop body / Domain
                 * body. The count family counts the same predicate at both;
                 * missing it here trips the drift assert. */
                if (stmt_is_bounded_send_park(cg, st)) {
                    emit_async_send_park(cg, fn, mod, task, st, &all, &state);
                    continue;
                }
                break;
            case CG_STMT_IO_PARK:
                emit_async_io_park(cg, fn, mod, task, st, &all, &state);
                continue;
            case CG_STMT_SERVED_PARK:
                emit_async_served_park(cg, fn, mod, task, st, &all, &state);
                continue;
            case CG_STMT_PASS:
            case CG_STMT_BREAK_CONTINUE:
            case CG_STMT_CANCEL:
            case CG_STMT_FAIL:
            case CG_STMT_COMPOUND_AWAIT:
            case CG_STMT_SPAWN_BIND:
            case CG_STMT_AWAIT_BIND:
            case CG_STMT_CHAN_CLOSE:
            case CG_STMT_CHAN_REPLY:
                /* No task-top arm: the ordinary real-C lowering below. */
                break;
            }
            cx_push(cg, fn, lower_native_stmt(cg, mod, st));
        }
        cg->exit_rec_key = NULL;
        size_t nst = task->b->items.count;
        const velo_ast_node_t *last =
            nst > 0 ? task->b->items.items[nst - 1] : NULL;
        if (!cg->failed && cg->n_eu_defers > 0 &&
            (last == NULL ||
             (last->kind != VELO_AST_RETURN && last->kind != VELO_AST_FAIL))) {
            /* THE FALL-OFF-END EDGE of the top-level walk: a body that ends
             * without a `return` runs its task-level defers here, LIFO, as
             * the VM's compile_one does before its HALT and as
             * emit_async_branch does for a nested body. This flat walk had no
             * such edge, so a `-> None` async task whose body ended without a
             * `return` silently dropped every top-level defer natively while
             * the VM ran them — a backend divergence no case caught, because
             * the corpus's defer-bearing async tasks all end in a `return`
             * (only a parity sweep of the cancel-plan
             * cases). Not after a body whose LAST statement is a `return` /
             * `fail` — that edge already ran them, and the copy would be
             * dead code in every such program's C (the VM emits it, unread).
             * Before the implicit owner's end label, which a `return`
             * reaches with its defers already run. */
            cx_push(cg, fn,
                    lower_eu_defer_bodies_down_to(cg, mod, 0,
                                                  /*error_exit=*/false));
            cg->n_eu_defers = 0;
        }
    }
    if (implicit_owner && !cg->failed) {
        /* The implicit Domain block's end, mirroring the WITH end: the
         * structural label plain `return`s jump to, the drain-join (each
         * await already saw its future fulfilled; the drain consumes the
         * nursery completions), the future-pool free the WITH end also
         * emits, then the nursery slot release — falling through into
         * velo__terminate.
         *
         * "Fault paths bypass all of it" does not hold: under the latch model a
         * fault does NOT jump straight to terminate (the WITH owner's posture),
         * it falls THROUGH into this join. This is a park emitter like the
         * others, and the guard below is what makes that safe.
         *
         * No divergence could be built for it today — an implicit owner's
         * children are spawned by lower_native_async_spawn_call and awaited
         * immediately after, so every one has fulfilled before this join runs
         * — but that safety is incidental to a gate rule in another file
         * (it can change independently), so it is guarded rather than
         * argued. */
        /* FALL THROUGH INTO THE LABEL EXPLICITLY. The label is otherwise
         * targeted only by a `return`'s jump, so an implicit owner whose body
         * contains NO return at all — a `-> None` one — emitted a label nothing
         * used and the C did not compile (`-Werror=unused-label`). That shape
         * is reachable for a spawned child with a
         * top-level sync call, and it is the compile-failure class, invisible
         * to `--emit-c` (exit 0) and to examples_lower_natively (emission
         * only).
         *
         * A goto rather than teaching the emission "is there a RETURN?": that
         * question would have to be answered identically HERE and at the two
         * return emitters that jump to this label, and a predicate three sites
         * must agree on is the drift this codebase keeps paying for. A
         * fall-through jump cannot drift — the label always has a user. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "goto %s;\n", cg->implicit_end_label));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%s:;"
                         "\n",
                         cg->implicit_end_label));
        emit_fault_bail_if_latched(cg, fn, task);
        state++;
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn,
                cx_textf(cg,
                         "_s%d_label:;"
                         "\n",
                         state));
        /* The implicit owner's END drain: every armed defer already ran at
         * the fall-through / `return` before it (cancel_plan.h). */
        cg_cancel_note_none(cg, state);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "if (velo_nursery_drain(&velo__t->velo__nursery[%d], "
                         "velo__self, NULL, NULL) > 0) {\n",
                         cg->implicit_nursery_slot));
        cg->indent++;
        cx_push(cg, fn, lower_async_persist_locals(cg, &all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo__self->user_state = %d;"
                         "\n",
                         state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "VELO_TASK_BLOCK_RECEIVE(velo__self);"
                            "\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "}"
                            "\n"));
        if (cg->native_has_futures) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_lang_future_pool_free("
                                "&velo__t->velo__futures);"
                                "\n"));
        }
        if (cg->native_has_channels) {
            /* The terminate path frees a NON-owner's chan pool; an implicit
             * owner is is_owner now, so the WITH end's chan free is mirrored
             * here (re-review: a chan-minting implicit owner leaked 144B). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_chan_pool_free(&velo__t->velo__chans);"
                                "\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_nursery_fini(&velo__t->velo__nursery[%d]);\n",
                         cg->implicit_nursery_slot));
    }
    cg->implicit_end_label = NULL; /* unconditional — a mid-body failure must
                                      not leak the label into later tasks */
    if (task->is_generator && !cg->failed) {
        /* Falling off a spawned generator's end is exhaustion: its result is
         * the collected yields, published through the ordinary child-fulfill
         * path at terminate (the List deep-copies into a region there, as
         * any List result does). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__result = "));
        cx_push(cg, fn, cg_gen_acc_value(cg, mod, task));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    /* the walk took every state of the plan's RESUME STATES
     * row, in its order (cg_resume_state checks each); the reservations
     * below number on from the row's last. */
    if (!cg->failed && cg->rplan != NULL &&
        state != (int)cg->rplan->n_states + (implicit_owner ? 1 : 0)) {
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "internal: the coroutine walk took a different number of "
                "resume states than the task's resume plan lists");
    }
    /* The cancel-join landings' resume states, reserved
     * now that every park's head is noted and before the dispatch below is
     * filled. */
    cg_cancel_reserve_joins(cg, task, &state);
    /* Reserve the terminate-phase JOIN's resume state. The join itself is
     * emitted at the terminate label further down, but its state must be
     * allocated HERE — the dispatch fill immediately below builds cases
     * s0..s`state`, so a state claimed after it would have no case and a wake
     * would land on the dispatch's `default:` (VELO_TASK_FAIL). */
    int unwind_join_state = -1;
    if (is_owner && !cg->failed) {
        state++;
        unwind_join_state = state;
        /* The terminate-phase join: entered only from terminate itself. */
        cg_cancel_note_none(cg, unwind_join_state);
    }
    /* Fill the resume-dispatch placeholder: the emit walk bumped `state` once
     * per park, so it emitted labels s0..s`state` — build exactly that case
     * list, in the emitted sched-dispatch's idiom. The count comes FROM the
     * walk, so the dispatch and the labels cannot disagree by construction
     * (the old READY_ENTER_%d took a separately-computed
     * native_block_park_count and needed a drift assert here). The assert
     * that remains guards something else: the GATE still ceilings tasks by
     * native_async_state_count (VELO_CG_MAX_TASK_STATES), and this keeps that
     * ESTIMATE honest against the walk — an emitter growing a state the count
     * walk cannot see would otherwise silently under-count near the ceiling.
     * The !failed guard is redundant with cx_push/cx_write's own
     * short-circuit; it states the intent. */
    /* RELEASE-SAFE, and UNDER-count only. What a drift actually costs is stated
     * here because the first version of this overstated it: it said a mismatch
     * "silently desyncs every resume state", which the comment a few lines
     * above refutes — the count comes FROM this walk, so the dispatch and the
     * labels cannot disagree by construction. Measured too: with the count
     * neutered and the assert compiled out, the emitted C is CORRECT and has
     * parity with the VM.
     *
     * The real consumer is the VELO_CG_MAX_TASK_STATES ceiling
     * (codegen_copy_internal.h; read by codegen_native.c's
     * task_inst_is_native), which keeps a task inside C11's 1023-case-label
     * limit. An UNDER-count can let a task past it — the thing worth refusing —
     * while an OVER-count only makes that gate conservative. Testing both
     * directions would turn a program that lowers CORRECTLY today into a
     * decline for no safety, so this is one-sided.
     *
     * ASSERT FIRST, ON A SAVED PREDICATE. Written as `cg_fail(); assert(...)`
     * the assert was DEAD: cg_fail sets cg->failed, satisfying the assert's own
     * first disjunct, so Debug stopped aborting at the site — removing exactly
     * the benefit the comment claimed for it. Now Debug aborts AT the site and
     * Release gets a clean DECLINE instead of passing the ceiling silently. */
    bool state_drift =
        !cg->failed && native_async_state_count(cg, mod, task) < state + 1;
    assert(!state_drift);
    if (state_drift) {
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "internal: fewer async resume states counted than emitted");
    }
    if (!cg->failed) {
        cx_push(cg, dispatch, cx_indent(cg));
        cx_push(cg, dispatch,
                cx_text(cg, "switch (velo__self->user_state) {\n"));
        for (int st = 0; st <= state; st++) {
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch, cx_textf(cg, "case %d:\n", st));
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch, cx_text(cg, "    goto velo__"));
            cx_push(cg, dispatch, cx_text_n(cg, task->text, task->text_len));
            cx_push(cg, dispatch, cx_textf(cg, "_s%d_label;\n", st));
        }
        cx_push(cg, dispatch, cx_indent(cg));
        cx_push(cg, dispatch, cx_text(cg, "default:\n"));
        cx_push(cg, dispatch, cx_indent(cg));
        cx_push(cg, dispatch, cx_text(cg, "    VELO_TASK_FAIL(velo__self);\n"));
        cx_push(cg, dispatch, cx_indent(cg));
        cx_push(cg, dispatch, cx_text(cg, "}\n"));
    }
    /* The cancel chain is lowered HERE, while the task's emitter context
     * (in_native_main_task, cur_native_task, the persisted locals) is still
     * installed — its defer bodies lower exactly as at any exit edge — and
     * placed at the top of terminate below. */
    bool chain_took_cancelled = false;
    cx_node_t *cchain = emit_cancel_chain(cg, mod, task, state, &all,
                                          is_child && cg->native_has_futures,
                                          &chain_took_cancelled);
    cg->in_native_main_task = false;
    cg->cur_native_task = NULL;
    cg->fchain_task = NULL;

    cx_push(cg, fn, cx_text(cg, "velo__terminate:\n"));
    if (task_has_offload_site(cg, task)) {
        /* A cancelled offload park abandons its job (DEC-FILE-31). */
        cx_push(cg, fn,
                cx_text(cg,
                        "    velo_lang_offload_abandon(&velo__t->velo__oslot);"
                        "\n"));
    }
    if (task_has_served_site(task)) {
        /* A cancelled served park drops its request's future; the owner
         * answers into it and it is freed at its last release. */
        cx_push(cg, fn,
                cx_text(cg, "    velo_future_release(velo__t->"
                            "velo__sv);\n"
                            "    velo__t->velo__sv = NULL;\n"));
    }
    if (task->is_generator && cg->trace_gen) {
        /* --trace-gen: the spawned instance's outcome and end (the VM's
         * lang_vm_child_finish arms, in its order). Runs once: a resume
         * into terminate lands below the label. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "if (velo__self->sched_state == "
                         "VELO_TASK_STATUS_TERMINATING) { "
                         "velo_gen_trace_free(&velo__gtr, %d); }\n",
                         VELO_GEN_TRACE_WHY_TASK_END));
        cx_push(cg, fn,
                cg_gen_trace_collect_end(cg, task,
                                         "velo__t->velo__result.velo__is_err"));
    }
    if (is_entry_task(cg, task) && task_ret_ctype(cg, task) == CT_ERRUNION) {
        /* An ASYNC fallible main: render the error half FIRST,
         * exactly where the sync main does — before the cancel chain (which
         * can park) and before anything frees the arena/pools the error
         * struct lives in. Runs once: a resume into terminate lands on a
         * park label below this, never on the label itself. */
        emit_main_error_render(cg, fn, task);
    }
    cx_push(cg, fn, cchain);
    if (cg->native_has_fallible) {
        /* The fault site and message, taken first-wins out of the
         * thread-local slots. Terminate can be re-entered (cleanup may
         * suspend), by which point the slots are reset — which is why a
         * cancel-join landing that parks takes them FIRST too
         * (emit_fault_record_takes). */
        cx_push(cg, fn, emit_fault_record_takes(cg));
    }
    if (is_child && cg->native_has_futures) {
        /* BEFORE any of cleanup can park: this is the only point at which
         * sched_state still reliably says whether we got here by cancellation.
         * See the field's note.
         *
         * GUARDED ON THE SAME TWO TERMS THE FIELD IS. Keyed on is_child alone,
         * this wrote a member that only exists when the program has futures —
         * emitted C that does not compile, and the member-on-one-axis /
         * writer-on-another shape this codebase has now paid for repeatedly.
         * The settle that READS it sits under the same pair. */
        if (!chain_took_cancelled) {
            /* A task with a cancel chain took this snapshot ABOVE its chain
             * (whose cancel-joins can park) and clears it there when a
             * landing faulted — DEC-DC-4 (a); see emit_cancel_chain. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo__t->velo__cancelled = "
                                "(velo__self->sched_state == "
                                "VELO_TASK_STATUS_TERMINATING);\n"));
        }
    }
    if (unwind_join_state >= 0) {
        /* THE TERMINATE-PHASE JOIN — cancel the remaining children, park until
         * every one has reported (cancellation JOINS: velo_nursery_cancel
         * signals and each child unwinds through its own terminate), then free
         * the pool nothing references any more.
         *
         * It lives HERE, not on the FAULT edge, because terminate can wait. Two
         * things follow from that, and the second is the point:
         *
         * - It serves every path into cleanup, not one edge at a time. The
         *   per-edge obligation is what let the recv fault edge go unrouted and
         *   leak 552 B; there is nothing left to miss.
         * - An EXTERNAL CANCEL now joins. The entry dispatch's TERMINATING case
         *   was never routed to the fault-join — correctly, it is not a fault —
         *   so a signalled owner ran velo_nursery_fini (which does NOT cancel:
         *   it unregisters the owner and frees the child-id array) and
         * returned, ABANDONING live children that still reported to a
         * now-unregistered owner. Cancelling here is the structured-concurrency
         * guarantee the signal path was quietly missing.
         *
         * On a normal exit this is a no-op: the block's own drain-join already
         * joined, and velo_nursery_fini zeroed child_count and outstanding, so
         * the cancel loop runs zero times and the drain returns 0 without
         * parking. velo_lang_future_pool_free resets the pool, so the second
         * call frees an empty one.
         *
         * It persists locals like every other park. That is only sound because
         * the TERMINATING jump is issued AFTER the locals restore (see the note
         * at that site): while it lived in the entry switch it skipped the
         * restore, so the locals were indeterminate here and persisting them
         * would have written garbage into the task struct. Cleanup reads only
         * velo__t fields today and would survive without this, but a cleanup
         * that ever wants a local — a `defer` that awaits, a drain that reports
         * a count — needs the phase to behave like the rest of the machine. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "VELO_TASK_UNWIND_BEGIN(velo__self);\n"));
        /* Guarded on a LIVE nursery, mirroring the entry sweep's own
         * `owner_id > 0`. If velo_nursery_init could not register the owner
         * (registry full), its children get report_to = 0 and never report — so
         * an unguarded drain never returns 0 and the cleanup parks FOREVER.
         * Before this slice such an owner bailed out leaking; a hang is worse
         * than a leak, and the guard also makes the success path's no-op
         * structural rather than incidental (fini leaves owner_id = -1). */
        /* ANY open scope, and then ALL of them. How many scopes are open when
         * cleanup begins is control-flow dependent — an external cancel can
         * arrive with the task anywhere — so unlike the emission-time slots
         * this is a RUNTIME sweep, keyed on the same structural `owner_id > 0`
         * (fini leaves it -1). Innermost first, matching the escape edges and
         * lang_vm_cleanup_join.
         *
         * Sweeping costs NO extra resume state, which is why the state count
         * needs no term for depth: the drain sums across slots inside the one
         * unwind_join state, so a task parks once however many scopes it is
         * unwinding. */
        int nslots = task_nursery_slots(cg, mod, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if ("));
        for (int i = 0; i < nslots; i++) {
            cx_push(cg, fn,
                    cx_textf(cg, "%svelo__t->velo__nursery[%d].owner_id > 0",
                             i > 0 ? " || " : "", i));
        }
        cx_push(cg, fn, cx_text(cg, ") {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         nslots - 1));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".owner_id > 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        velo_nursery_cancel(&velo__t->"
                            "velo__nursery[velo__nsi]);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_text(cg, "velo__"));
        cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
        cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", unwind_join_state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "int velo__nout = 0;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         nslots - 1));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".owner_id > 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        velo__nout += velo_nursery_drain("
                            "&velo__t->velo__nursery[velo__nsi], "
                            "velo__self, NULL, NULL);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__nout > 0) {\n"));
        cg->indent++;
        /* Park through the CORE seam, not VELO_TASK_BLOCK_RECEIVE directly: it
         * owns the shutdown-deadline policy, so the emitted owner never learns
         * what a deadline is (the engine does not parse the CLI, and codegen
         * has no business knowing either). With no deadline configured this is
         * the same unbounded park as before and arms no timer; with one, it
         * bounds the wait and returns false when the budget is spent, and we
         * fall through to release what we can rather than waiting forever. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_task_status_t velo__ust;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "if (velo_task_unwind_park(velo__self, "
                        "&velo__t->velo__unwind_deadline, &velo__ust)) {\n"));
        cg->indent++;
        cx_push(cg, fn, lower_async_persist_locals(cg, &all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg, "velo__self->user_state = %d;\n", unwind_join_state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "return velo__ust;\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n")); /* the drain-park */
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n")); /* the live-nursery guard */
        /* DID WE ACTUALLY JOIN? Every release below is conditioned on this, and
         * it is captured HERE for two reasons.
         *
         * It must be read before velo_nursery_fini, which ZEROES `outstanding`
         * — so the region-pool and arena guards further down, which run after
         * fini, cannot re-read it and must use this snapshot.
         *
         * And it must be a local declared at this point rather than at the top
         * of terminate: the resume label sits INSIDE the block above, so a
         * declaration before it would be jumped over by the resume `goto` and
         * hold an indeterminate value. Nothing jumps past this line.
         *
         * THE DELIBERATE LEAK. When the cleanup budget expires the wait is
         * abandoned with children STILL LIVE, and those children borrow the
         * owner's memory: a pool future is handed over as a BARE pointer (the
         * pool holds the only reference, and the child fulfils it at its own
         * terminate), a `str` spawn arg points into the owner's arena precisely
         * because "the parent outlives the joined child", and region bodies are
         * the same story. Releasing any of them here would trade a hang for
         * heap corruption — a strictly worse deal than the one §4b took.
         *
         * So on this edge the owner releases NOTHING a live child can reach.
         * That is safe rather than merely tolerable: each is a separate
         * allocation, so leaking keeps every borrowed pointer valid for as long
         * as the abandoned children run. The deadline's promise is bounded
         * SHUTDOWN, not bounded cleanup — it stops waiting, it does not reclaim
         * early. velo_task_unwind_park's warning is what makes the leak
         * visible.
         *
         * It also, deliberately, leaks on a path the earlier unconditional free
         * got WRONG: a failed velo_nursery_init leaves owner_id <= 0, but
         * velo__nursery_spawn still queues children and counts them, and those
         * children get report_to = 0 and never report. The old comment claimed
         * such an owner "cannot have spawned children to borrow" its futures —
         * it can. outstanding is non-zero there, so the snapshot skips the free
         * and leaks rather than freeing under them. */
    }
    if (is_owner) {
        /* Declared under is_owner — the SAME predicate every guard below uses,
         * so declaration and guards cannot drift (a narrower condition such as
         * `unwind_join_state >= 0`, i.e. is_owner && !cg->failed, would differ
         * for no reason, waiting for whatever next changes what sets
         * cg->failed). */
        /* ALL slots, not one: a task can reach cleanup with several scopes
         * open, and "joined" must mean every one of them drained. An `&&`
         * across the array, written as a sweep so depth 1 and depth N are the
         * same shape. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "bool velo__joined = true;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "for (int velo__nsi = 0; velo__nsi < %d; "
                         "velo__nsi++) {\n",
                         task_nursery_slots(cg, mod, task)));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    if (velo__t->velo__nursery[velo__nsi]"
                            ".outstanding != 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "        velo__joined = false;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        if (cg->native_has_memory_borrow) {
            /* A borrowing descendant gave up on a live grandchild that can
             * still reach this task's memory: leak it like a live child's
             * (task_borrows_caller_memory). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__frame_leak) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "    velo__joined = false;\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        if (borrows) {
            /* This child reads its caller's memory, so a give-up here
             * leaves a live task reaching it: tell the memory's owner,
             * whose own velo__joined cannot see it. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg,
                            "if (!velo__joined && velo__t->velo__borrow_leak "
                            "!= NULL) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    *velo__t->velo__borrow_leak = true;\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        if (cg->native_has_futures) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_lang_future_pool_free("
                                "&velo__t->velo__futures);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        if (cg->native_has_emit && is_main_task(task)) {
            /* MAIN only — this block emits for every Domain-owning task,
             * and a helper's terminate must not release the run's ONE
             * host twice. Before the chan pool free below: an envelope
             * names a chan from that pool, and the fini runs only once
             * the program's loops quit (the documented order — nothing
             * fires the stub past this point). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_cgrt_emit_fini(velo__emit_host, "
                                "velo__emit_host_id, &velo__emit_envs);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo__emit_host = NULL;\n"));
        }
        if (cg->native_has_channels) {
            /* The OWNER's second chan free point (release-0.1.0's
             * mint-after-Domain leak): the drain-join freed + RESET the pool,
             * so on a NORMAL exit it holds only channels minted after the
             * block — nothing a child can borrow.
             *
             * The `outstanding == 0` guard is DEAD-TRUE, and that is an
             * improvement rather than an oversight: there is no need for a
             * leak-over-UAF posture (declining to free on an abort with live
             * children), because the terminate-phase join above runs FIRST and
             * falls through only
             * when velo_nursery_drain returns 0, so the children are joined by
             * the time control arrives here and the abort path genuinely frees
             * the pool. The guard stays as a cheap structural assertion of that
             * ordering — and it must still precede velo_nursery_fini, which
             * ZEROES the counter (a post-fini guard is inert, and reading as
             * true for the wrong reason is exactly the recorded sibling-UAF
             * class). */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_chan_pool_free(&velo__t->"
                                "velo__chans);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        /* Leave the task registry (idempotent + zero-nursery safe, so the bare
         * TERMINATING probe path is fine). The future pool was released after
         * the drain-join; an abnormal exit before that leaks it (never a
         * use-after-free — outstanding children still borrow its futures). */
        /* Giving up means DISOWNING, not just not-waiting. velo_nursery_fini
         * unregisters the owner, and the registry recycles ids with no
         * generation counter — so an abandoned child still carrying this
         * owner's id would deliver its completion into whatever unrelated task
         * later lands in that slot, whose drain would then join early and free
         * memory its own children still hold. Clear the back-links first. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (!velo__joined) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         task_nursery_slots(cg, mod, task) - 1));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "        velo_nursery_abandon(&velo__t->"
                            "velo__nursery[velo__nsi]);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    }\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        /* INNERMOST FIRST, like every other sweep here: a live nursery is
         * linked into the owner's scope chain (slice 4a), and unlinking in
         * LIFO order is what that chain is shaped for. */
        cx_push(cg, fn,
                cx_textf(cg,
                         "for (int velo__nsi = %d; velo__nsi >= 0; "
                         "velo__nsi--) {\n",
                         task_nursery_slots(cg, mod, task) - 1));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo_nursery_fini(&velo__t->"
                            "velo__nursery[velo__nsi]);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        /* The adoption pool is NOT freed here: for an
         * owner-CHILD that is a use-after-free, because the child-side settle
         * below READS this task's result, which may borrow a pooled region (an
         * await/recv binding whose value escapes falls back to the pool instead
         * of a per-binding slot). Freeing first and copying after is a
         * heap-use-after-free in velo_cgstr_dup / velo_cguser_*___I___copy,
         * measured under ASan and INVISIBLE to the parity harness, which
         * compiles without a sanitizer and prints the right answer. The free
         * sits after the settle, with every other release. */
    }
    /* THE CHILD-SIDE SETTLE, on the CHILD axis not the owner's
     * `else`. An owner-child does BOTH, and the ORDER above is the point: its
     * own grandchildren are cancelled and joined FIRST (the block just closed),
     * and only then is its result future settled and its regions/arena released
     * — because a grandchild holds a bare future out of this task's pool and
     * str/region borrows into its arena. Settling before the join would hand
     * the awaiting parent a result while this task's own children were still
     * reading the memory about to be freed. The VM reached the same ordering
     * through lang_vm_child_unwind -> lang_vm_child_finish.
     *
     * NO TEST DISCRIMINATES THE ORDER TODAY (measured: swapping the two halves
     * leaves every grandchild case green). The parent is blocked on its join
     * and only learns of the completion when this run_fn RETURNS, so it cannot
     * observe an early settle. The order is a REQUIREMENT rather than a pinned
     * behaviour, and the edge that would expose it is the deadline give-up,
     * where this task stops waiting with grandchildren still live. Do not
     * reorder these two blocks on the strength of a green suite. */
    if (is_child && cg->native_has_futures) {
        /* Settle the result future an owner awaits: fail it if this child
         * faulted (a socket error), else fulfill with its result. A by-ref
         * result is first deep-copied into a REGION this child owns and handed
         * to the owner through the future (it would otherwise dangle when this
         * child's arena is freed just below); the owner adopts the region on
         * await. NULL future for a bare spawn. report_to still accounts the
         * join either way. */
        cg_ctype_t rct = task_ret_ctype(cg, task);
        bool is_void = rct == CT_VOID;
        /* the SAME cells domain_await_ok's gate reads
         * (codegen_cross.c) decide which arm below fires, so the gate and
         * this child-side fulfill cannot admit different shapes. @p rcls is
         * single-valued per return type, so at most one of struct_result /
         * container_result / cgproto_result / array_result is ever set —
         * exactly as the four independent conditions this replaced were
         * (each keyed, one way or another, on rct). */
        const struct velo_lang_type *rtt = task_ret_type(task);
        cg_cross_ctx_t rctx = {.ct = rct, .t = rtt};
        cg_cross_class_t rcls = cg_cross_classify(rct, rtt);
        cg_crossing_t rcross =
            cg_crossing(cg, VELO_LANG_CROSS_AWAIT_RESULT, rcls, &rctx);
        /* A result holding a pool handle never crosses an await (the checker
         * refuses spawning its task), so only a sync call's hidden child
         * fulfills one, and E4's cell copies it: the handles are the
         * caller's (task_borrows_caller_chans). */
        if (rcross.mode == CG_CROSS_MODE_DECLINE &&
            task_borrows_caller_chans(cg, task)) {
            rcross =
                cg_crossing(cg, VELO_LANG_CROSS_SYNC_ASYNC_RESULT, rcls, &rctx);
        }
        bool r_admits = rcross.mode != CG_CROSS_MODE_DECLINE;
        /* A boundary-copyable struct or List/Set/Dict result is deep-copied
         * into the child's own region (ownership transfers to the owner); a
         * non-copyable one falls to the scalar fulfill (a bare/never-awaited
         * spawn — an awaited one boxes via domain_await_ok), which copies only
         * the pointer and is runtime-guarded by future != NULL, so it never
         * dereferences a freed arena. MODE == COPY (not SHARE) excludes an
         * `@extern` handle struct, which crosses by the scalar/pointer arm
         * instead — struct_decl_boundary_copyable
         * answers false for one the identical way. */
        const velo_ast_node_t *struct_result =
            (rcls == CG_CROSS_STRUCT && r_admits &&
             rcross.mode == CG_CROSS_MODE_COPY)
                ? task_ret_struct(cg, task)
                : NULL;
        /* A sync call's hidden child (E4). A spawn of such a task is never
         * awaited (the checker refuses it), so its moved handles close when
         * the future's last reference goes. */
        const velo_ast_node_t *moved_struct =
            rcls == CG_CROSS_STRUCT && struct_type_moves_handles(cg, rtt)
                ? task_ret_struct(cg, task)
                : NULL;
        cg_ctype_t container_result =
            (rcls == CG_CROSS_CONTAINER && r_admits) ? rct : CT_OTHER;
        /* THE CONTAINER TYPE, not its element ctype: the fulfill needs both
         * the dup's name (keyed on the element ctype) and — for an ARRAY
         * element — the dtype argument, which only the TYPE carries. One
         * value, two derivations, so the two cannot be derived from different
         * containers. */
        const struct velo_lang_type *container_type =
            container_result != CT_OTHER ? rtt : NULL;
        const velo_ast_node_t *container_elem_struct =
            container_result != CT_OTHER ? container_elem_struct_of(rtt) : NULL;
        /* The E5 cell's own mechanism: the minted copy generator for a
         * container no flat dup copies. */
        bool container_minted = container_result != CT_OTHER &&
                                rcross.copy == ARG_COPY_CONTAINER_CC;
        bool str_result = rct == CT_STRING;
        bool cgproto_result = rcls == CG_CROSS_SUM_PROTOCOL && r_admits;
        const struct velo_lang_type *eu_result =
            rct == CT_ERRUNION ? rtt : NULL;
        const struct velo_lang_type *tup_result = rct == CT_TUPLE ? rtt : NULL;
        /* An Array/Tensor result: admitted by the same cell the
         * crossing gates read, so the gate and this emitter arm cannot
         * disagree about which results have a region copy. */
        const struct velo_lang_type *array_result =
            (rcls == CG_CROSS_ARRAY && r_admits) ? rtt : NULL;
        /* A Socket or File result MOVES out (the same E5 cell). */
        cg_ctype_t moved_handle = !r_admits                 ? CT_OTHER
                                  : rcls == CG_CROSS_SOCKET ? CT_SOCKET
                                  : rcls == CG_CROSS_FILE   ? CT_FILE
                                                            : CT_OTHER;
        /* A function-value result (the same E5 cell): its
         * record re-minted into the child's region by the signature's
         * dispatcher. */
        const struct velo_lang_type *fn_result =
            (rcls == CG_CROSS_FUNC && r_admits) ? rtt : NULL;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__future != NULL) {\n"));
        cg->indent++;
        if (cg->native_has_set_stdio) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_stdio_call_end(velo__t->velo__future);"
                                "\n"));
        }
        /* A CANCELLED child settles its future as BROKEN, or FAILED with the
         * owner's reason (velo_cgfuture_cancel: a Domain deadline's code, which
         * `await h ! TaskFault` reads), never as a result.
         * This edge is reached with velo__result still at its calloc'd zero —
         * the child never ran to its return — so FULFILLING here handed the
         * awaiter a silent 0 where the child's real result was 1. The VM had
         * the same hole and closes it the same way (vm_child_cancel_settle in
         * lang_vm_child_finish and lang_vm_child_unwind); leaving it open here
         * would make the two backends DISAGREE on `d.cancel()` then `await a`,
         * which the cancellation verb makes ordinary code.
         *
         * Only the settle is skipped — everything after this block (regions,
         * arena, pooled handles) still runs, so cleanup is unaffected. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__cancelled) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    velo_cgfuture_cancel(velo__t->velo__future, "
                         "velo__self, \"%.*s\", %s);\n",
                         (int)task->text_len, task->text,
                         cg->native_has_fallible ? "velo__t->velo__spawn_line"
                                                 : "0u"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "} else {\n"));
        cg->indent++;
        if (cg->native_has_fallible) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(
                cg, fn,
                cx_text(cg, "if (velo__t->velo__status != VELO_SUCCESS) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            /* The fault's own site and message ride with the code: a SYNC-CALL
             * caller adopts them, so it reports the
             * callee's faulting statement as the VM does. Both fields were
             * taken at the top of terminate, on the same native_has_fallible
             * axis this arm is under. The task's name and spawn line ride
             * too, for an `await h ! TaskFault`. */
            cx_push(cg, fn,
                    cx_textf(cg,
                             "    velo_cgfuture_fail(velo__t->velo__future, "
                             "velo__t->velo__status, "
                             "velo__t->velo__fault_site, "
                             "velo__t->velo__fault_msg, "
                             "velo__t->velo__fault_msgbuf, \"%.*s\", "
                             "velo__t->velo__spawn_line);\n",
                             (int)task->text_len, task->text));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "} else {\n"));
            cg->indent++;
            cx_push(cg, fn,
                    lower_child_future_fulfill(
                        cg, struct_result, moved_struct, task_ret_type(task),
                        container_result, container_type, container_elem_struct,
                        container_minted, str_result, cgproto_result, eu_result,
                        tup_result, array_result, moved_handle, fn_result,
                        is_void));
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        } else {
            cx_push(cg, fn,
                    lower_child_future_fulfill(
                        cg, struct_result, moved_struct, task_ret_type(task),
                        container_result, container_type, container_elem_struct,
                        container_minted, str_result, cgproto_result, eu_result,
                        tup_result, array_result, moved_handle, fn_result,
                        is_void));
        }
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n")); /* the TERMINATING else */
        /* DROP THE CHILD'S OWN REFERENCE, taken at the spawn's
         * mint: the settle above was this child's last touch of the cell, so
         * from here the owner's recycle / rewind may free it whenever the
         * pool's reference is the last — on this core or another. The
         * release is the happens-before edge a multi-core producer owes the
         * reclaimer (future.h result_region's ORDERING note). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_future_release(velo__t->velo__future);\n"));
        /* Cleared, so the settle release cannot drop it twice. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__future = NULL;\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    /* Destroy each per-binding region SLOT (the last crossing's region; every
     * earlier one was reclaimed at its re-adopt). After the child's future
     * fulfill above by layering, though the gate already declines a returned
     * binding; NULL-safe for a binding whose adopt never ran. */
    for (size_t i = 0; i < region_slots.count; i++) {
        char rn[CG_FOR_TEMP_NAME_MAX];
        int m = binding_region_name(region_slots.names[i],
                                    (uint32_t)strlen(region_slots.names[i]), rn,
                                    sizeof rn);
        const char *rdup = cx_intern(cg, rn, (uint32_t)m);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_region_destroy(velo__t->"));
        cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
        cx_push(cg, fn, cx_text(cg, ");\n"));
    }
    /* Release the arena (and its strings) + close every pooled socket / file.
     * The result was already copied out (a scalar), so it survives. The owner
     * carries these fields but never started the arena / opened a socket or
     * file, so each is guarded / zero-safe (a zero pool is an empty, NULL-safe,
     * zero-iteration free). */
    if (native_uses_arena(cg) && cg_task_ll_child(cg, task)) {
        /* Give the per-call region back to its lender on every end of the
         * child (a return, a fault, a cancel), joined or not: a frame
         * borrower's caller may hold what it kept, and an adoption frees
         * nothing (cg_task_ll_child). After the future's fulfill, which
         * copied the result out. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__started) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo_arena_adopt("));
        cx_push(cg, fn, cx_text(cg, ll_child_lender(frame)));
        cx_push(cg, fn, cx_text(cg, ", &velo__t->velo__ll);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    if (native_uses_arena(cg)) {
        /* An OWNER also holds this until it has joined: a `str` spawn arg is
         * handed to a child as a pointer INTO this arena, shared rather than
         * copied precisely because "the parent outlives the joined child"
         * (byref_copy_kind). On the deadline's give-up edge it does not, so the
         * arena is leaked with the pools. A non-owner has no such borrower and
         * frees unconditionally, as before. */
        cx_push(cg, fn, cx_indent(cg));
        /* is_owner — the same predicate the declaration and every other guard
         * use, so they cannot diverge. */
        if (is_owner) {
            cx_push(cg, fn,
                    cx_text(cg, "if (velo__t->velo__started && velo__joined) "
                                "{\n"));
        } else {
            cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__started) {\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo_arena_fini(&velo__t->velo__arena);\n"));
        if (cg_task_has_ll(cg, task)) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_arena_fini(&velo__t->velo__ll);\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    /* Destroy each by-ref param's snapshot region (adopted at first entry, or
     * SEALED if this child never ran). UNCONDITIONAL — a bare spawn has no
     * futures, so this cannot ride on native_has_futures. velo_region_destroy
     * is NULL-safe (a param a spawn never filled leaves the field NULL) and
     * state- agnostic (SEALED or ADOPTED). Every SPAWNED task carries these
     * fields, owner-child included. Order vs velo_arena_fini is irrelevant: a
     * param the child grew put its growth in velo__arena and its header in the
     * region — both are being torn down, with no read between. */
    /* Free every region this task ADOPTED — a by-ref await/select result, or a
     * by-reference channel element. At TERMINATE rather than earlier: the bound
     * locals borrow into those regions for the rest of the run.
     *
     * THE ONE FREE SITE, keyed by the same predicate as the struct member. Its
     * position is load-bearing, and states the real rule, which is THREE phases
     * rather than two:
     *   (i)   cancel and JOIN this task's own children (they reach into these
     *         pools and this arena);
     *   (ii)  SETTLE the result future — it READS this task's result, which may
     *         borrow a pooled region or the arena;
     *   (iii) release the pools, regions and arena.
     * An owner-child does all three. Phase (iii) coming before (ii) is exactly
     * the use-after-free a review found here; velo_arena_fini already obeyed
     * the ordering, the region pool did not.
     *
     * ONE DELIBERATE EXEMPTION, stated because the emitted order does NOT match
     * the rule and the next reader would otherwise assume it does:
     * velo_lang_future_pool_free is emitted at the drain-join, BEFORE the
     * settle. That is safe because the future being settled belongs to the
     * PARENT's pool, not this task's — a result borrows regions and the arena,
     * never a future payload. The chan pool is likewise freed before the settle
     * and is likewise safe: a conduit result (a task returning a Chan) is
     * rejected by BOTH backends, so a result can never borrow from it. */
    if (velo_async_needs_regions(cg, task, is_owner)) {
        if (is_owner) {
            /* Guarded for the same reason the pools are: a region body is
             * borrowed by whatever the owner handed a live child, and on the
             * deadline's give-up edge those children are still running.
             * velo__joined is a SNAPSHOT taken before velo_nursery_fini zeroed
             * `outstanding`, which is why this cannot re-read the counter. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_lang_region_pool_free(&velo__t->"
                                "velo__regions);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        } else {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_lang_region_pool_free(&velo__t->"
                                "velo__regions);\n"));
        }
    }
    /* An owner (owner-child included) frees its chan pool at the drain-join
     * instead. Safe to skip here for an owner-CHILD specifically because a
     * chan-MINTING spawned task declines at the gate, so such a task's pool is
     * always empty and its free a no-op either way (measured, for both a plain
     * child and an owner-child). */
    if (!is_owner && cg->native_has_channels) {
        /* A NON-owner's pool free (now latch-wide: every task in a chan
         * program carries a pool, minter or not — an empty pool's free is a
         * no-op). An owner frees at the drain-join (children may borrow
         * until then); a non-owner has no drain-join and cannot spawn, so
         * nothing borrows its channels and terminate is the only — and a
         * safe — free point. Without this a minting non-owner leaked its
         * pool and every UNDELIVERED by-ref value in it. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_chan_pool_free(&velo__t->velo__chans);\n"));
    }
    /* CHILD axis, matching the member and the adopt (see the note at the
     * adopt): an owner-child is spawned too, and its by-ref args are
     * snapshotted the same way. */
    if (is_child) {
        /* An OWNER that gave up (velo__joined false) leaks its argument
         * regions like its arena: a borrower it abandoned may still read a
         * struct that lives in one (the give-up rule). */
        bool guard = is_owner && task_has_arg_regions(cg, task);
        if (guard) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cg->indent++;
        }
        for (size_t i = 0; i < task->items.count; i++) {
            const velo_ast_node_t *prm = task->items.items[i];
            if (!param_needs_arg_region(cg, prm)) {
                continue;
            }
            char rn[CG_FOR_TEMP_NAME_MAX];
            int m =
                spawn_arg_region_name(prm->text, prm->text_len, rn, sizeof rn);
            const char *rdup = cx_intern(cg, rn, (uint32_t)m);
            if (arg_region_joins_frame(cg, task, prm)) {
                /* Under a frame borrow a str/bytes/tuple read out of the copy
                 * may be stored through the borrowed struct, so its region
                 * joins the caller's pool instead of dying here. */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_text(cg, "if (velo__t->velo__borrow_regions != "
                                    "NULL && velo__t->"));
                cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
                cx_push(cg, fn, cx_text(cg, " != NULL) {\n"));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_text(cg, "    velo_lang_region_track(velo__regions, "
                                    "velo__t->"));
                cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
                cx_push(cg, fn, cx_text(cg, ");\n"));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "} else {\n"));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_text(cg, "    velo_region_destroy(velo__t->"));
                cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
                cx_push(cg, fn, cx_text(cg, ");\n"));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "}\n"));
                continue;
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_region_destroy(velo__t->"));
            cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
            cx_push(cg, fn, cx_text(cg, ");\n"));
        }
        if (guard) {
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_indent(cg));
        if (is_owner) {
            /* Guarded like the arena and the region pool: on the deadline's
             * give-up edge a live child may still use a TlsConn riding one of
             * these Sockets, or one the pool keeps for a Socket it moved into
             * a spawn (socket.h `tls_kept`). Freeing a session or closing its
             * fd under that child is a use-after-free, so the Sockets and
             * every session are leaked, as the VM leaks its task there. The
             * kept list's head lives in this task struct, which IS freed, so
             * its sessions are unlinked from it first. */
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_lang_socket_pool_free(&velo__t->"
                                "velo__sockets);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "} else {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_lang_socket_pool_abandon_kept("
                                "&velo__t->velo__sockets);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        } else {
            cx_push(cg, fn,
                    cx_text(cg, "velo_lang_socket_pool_free(&velo__t->"
                                "velo__sockets);\n"));
        }
    }
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_indent(cg));
        if (is_owner) {
            /* The socket pool's guard: a hidden sync-call child borrows a
             * File that stays in this pool, so the give-up edge leaks it. */
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_lang_file_pool_free(&velo__t->"
                                "velo__files);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        } else {
            cx_push(cg, fn,
                    cx_text(cg, "velo_lang_file_pool_free(&velo__t->"
                                "velo__files);\n"));
        }
    }
    if (cg->native_has_reqchan) {
        /* FAIL every reply this task still owes (its asker
         * faults instead of parking forever) and drop an in-flight ask's
         * reference — on every terminate edge (return, fault, cancel, the
         * scheduler-teardown unwind), the VM's vm_state_fini twin. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_reqstate_fini(&velo__t->velo__rq);\n"));
    }
    /* No chan-pool free here: the widened originals cover every path — the
     * drain-join + the guarded owner free at the top of terminate (owners)
     * and the non-owner terminate free. A twin here double-freed (safely —
     * pool_free resets — but noisily) on every child task. */
    /* DEC-FP-2(i): a SPAWNED child (is_child) that FAULTED and was NOT
     * cancelled returns FAILURE, so the scheduler sends the FAIL completion and
     * the owner's drain-join latches + raises (seam b). Identical predicate to
     * the VM (lang_vm_child_finish): `spawned && status != VELO_SUCCESS &&
     * !cancelled`. velo__status exists under native_has_fallible; velo__
     * cancelled only under is_child && native_has_futures, so the !cancelled
     * term is emitted only when that field exists — DEC-FP-9(a): a `d.cancel()`
     * / deadline-cancelled child must NOT flip to FAILURE (its status stays
     * VELO_SUCCESS because it never reached a faulting statement, so the status
     * term already declines it; the field, when present, is the explicit
     * guard) — UNLESS its cancel-time defers faulted (DEC-DC-4 (a)):
     * then the cancelled snapshot is false (emit_cancel_chain's
     * note at the snapshot) and the FAIL is reported, as on the VM. A typed
     * `fail` has status VELO_SUCCESS (a value on the future),
     * so it keeps reporting SUCCESS. The result-future settle above is
     * unchanged, so every awaited path is untouched. */
    if (borrows) {
        /* The last touch of the caller's memory is behind us: drop the
         * keepalive on the task that holds it (a no-op without one). An owner
         * that gave up on a live child keeps it to its last release instead:
         * that child may still reach memory this task's own holder owns (a
         * borrowed owed table or pool up the chain), so each borrower keeps
         * its holder alive transitively. */
        cx_push(cg, fn, cx_indent(cg));
        if (is_owner) {
            cx_push(cg, fn, cx_text(cg, "if (velo__joined) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "    velo_task_keepalive_drop(velo__self);\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        } else {
            cx_push(cg, fn,
                    cx_text(cg, "velo_task_keepalive_drop(velo__self);\n"));
        }
    }
    if (is_child && cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        if (cg->native_has_futures) {
            cx_push(cg, fn,
                    cx_text(cg, "if (velo__t->velo__status != VELO_SUCCESS && "
                                "!velo__t->velo__cancelled) {\n"));
        } else {
            cx_push(
                cg, fn,
                cx_text(cg, "if (velo__t->velo__status != VELO_SUCCESS) {\n"));
        }
        /* The scheduler's terminal log reads the exception frame: raise the
         * fault's code and text into it, as the VM's lang_vm_child_run does,
         * so a build that DOES configure a log stream (the
         * harness's stderr-count pins) prints the same line at the same level
         * on both backends instead of a stale frame. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    VELO_RAISE_EXCEPTION(velo__self, "
                            "velo__t->velo__status, velo__t->velo__fault_msg "
                            "!= NULL ? velo__t->velo__fault_msg : \"\");\n"));
        /* ...and say WHICH child failed, for its Domain's join:
         * the VM's lang_vm_child_finish twin. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    velo_cgchild_fail_note(velo__self, \"%.*s\", "
                         "velo__t->velo__spawn_line, "
                         "velo__t->velo__fault_msg);\n",
                         (int)task->text_len, task->text));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    return VELO_TASK_STATUS_FAILURE;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    if (cg->module_mode && is_entry_task(cg, task)) {
        emit_module_result_finish(cg, fn, task);
    }
    if (cg->module_mode && is_entry_task(cg, task) && cg->native_has_fallible) {
        /* The binding names this task's own latch and the host frees the task;
         * emit_native_main_task's twin says why only module mode unbinds. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgerr_bind(NULL);\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "return VELO_TASK_STATUS_SUCCESS;\n"));
    cg_fn_seq_close(cg, &fn_seq);
    cg->indent = 0;
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
    cx_write(cg, fn);
    cg->locals = NULL;
    cg->region_slots = NULL;
    cg->chan_holds = NULL;
    cg->frame_decl = NULL;
    cg->async_scope_pools = 0;
    local_set_free(&all);
    local_set_free(&futures);
    local_set_free(&region_slots);
    local_set_free(&chan_holds);
}
