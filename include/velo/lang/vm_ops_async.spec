/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_async.spec
 * @brief VM opcode family "async": Sleep, priority, cooperative tick, Domain/nursery scopes, spawn/await, select.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* pop ms (int); suspend the VM-task.    (1 -> 0) */
VELO_OP(SLEEP, 1, 0, NONE, "pop ms (int); suspend the VM-task.")

/* pop a band (a TaskPriority, i.e. an int); set the
 * RUNNING task's scheduling band. Takes effect at its
 * next requeue, since a band is read when a task is
 * queued. A task may only re-band ITSELF — see
 * velo_task_set_priority's contract.      (1 -> 0) */
VELO_OP(SET_PRIORITY, 1, 0, NONE, "pop a band (a TaskPriority, i.e. an int); set the RUNNING task's scheduling band.")

/* a cooperative loop's back-edge: charge one tick;
 * after the budget, yield to the scheduler and resume
 * at this iteration.                          (0 -> 0)
 */
VELO_OP(COOP_TICK, 0, 0, NONE, "a cooperative loop's back-edge: charge one tick; after the budget, yield to the scheduler and ...")

/* open a nursery scope.               (0 -> 0) */
/* CORRECTION (gitea #410 review): the "(0 -> 0)" above is stale. With
 * VELO_DOMAIN_HAS_DEADLINE(arg) set the instruction pops the deadline, and
 * with VELO_DOMAIN_HAS_MEMORY(arg) the memory budget above it, so the pop
 * count is variable. */
VELO_OP(DOMAIN_OPEN, VAR, 0, PACKED, "open a nursery scope.")

/* arg=VELO_SPAWN_ARG(fn, has_priority, is_pfor) — see
 * the macro block below; spawn child from arity args,
 * push its result future. A `priority <expr>` band, when
 * the flag says so, sits UNDER the args and pops after
 * them.                                 (N[+1] -> 1) */
VELO_OP(SPAWN, VAR, 1, PACKED, "arg=VELO_SPAWN_ARG(fn, has_priority, is_pfor) -- see the macro block below; spawn child from ...")

/* pop a future; park until resolved, push its value.
 * (1 -> 1) */
VELO_OP(AWAIT, 1, 1, KIND, "pop a future; park until resolved, push its value.")

/* arg = 1 when the select has a `timeout` arm: pop its ms (int) and arm
 * the deadline, now + ms, so 0 POLLS (every case is tried once, then the
 * timeout body runs); arg = 0 (no timeout arm): pop the placeholder 0, no
 * deadline.                                              (1 -> 0) */
VELO_OP(SELECT_ARM, 1, 0, FLAG, "arg=has a timeout arm; pop ms(int); arm the select deadline (no arm: none; 0 polls).")

/* arg=body; TOS future: if ready, replace with its
 * value + jump body; else pop.            (1 -> 0|1) */
VELO_OP(SELECT_TRY, 1, VAR, TARGET, "arg=body; TOS future: if ready, replace with its value + jump body; else pop.")

/* arg=timeout body; no case ready: if the deadline
 * passed jump there, else park.               (0 -> 0)
 */
VELO_OP(SELECT_WAIT, 0, 0, TARGET, "arg=timeout body; no case ready: if the deadline passed jump there, else park.")

/* drain/park until children done.     (0 -> 0) */
VELO_OP(DOMAIN_JOIN, 0, 0, NONE, "drain/park until children done.")

/* signal the block's children TERMINATE. (0 -> 0)
 * Does NOT join — the block's own DOMAIN_JOIN
 * (or an escape's) still waits for them. */
VELO_OP(DOMAIN_CANCEL, 0, 0, NONE, "signal the block's children TERMINATE.")

/* arg=d, the scope's 0-based depth in this frame (gitea #154 S3,
 * docs/defer-on-cancel-design.md §4.5): the CANCEL-JOIN landing of a
 * cancelled owner's chain, compiled after the chunk's HALT and reached only
 * by the cancel driver (lang_vm_cancel_chain) or the #383 cut's phase
 * (vm_run_step, gitea #154 S4). d counts the scopes THIS frame opened (a
 * sync callee's frame sits above its caller's scopes). Drain the innermost
 * open scope — which must be this frame's scope d: every inner scope's
 * landing already ran —
 * whose children the chain's entry already signalled; park (VM_OUTCOME_JOIN,
 * re-running this op on the wake) while any is outstanding; once all have
 * settled, close it (vm_scope_pop). An unusable nursery (a failed init)
 * ends the chain instead — the give-up edge. Never raises a child's failure: it is a
 * cleanup join, not the block's DOMAIN_JOIN.             (0 -> 0) */
VELO_OP(CANCEL_JOIN, 0, 0, INDEX, "cancel-join scope d of a cancelled owner's chain: drain/park, then close it.")

/* the END of one frame's cancel chain (gitea #154 S4,
 * docs/defer-on-cancel-design.md §4.5): every landing's last JUMP lands
 * here, compiled once after the chunk's HALT. Marks the frame's chain RUN
 * (its pc becomes VM_CCHAIN_RAN_PC) and suspends with
 * VM_OUTCOME_CANCEL_END — it pushes no value and never resumes the caller.
 * The cursor (lang_vm_cchain_advance, driven by the cancel driver
 * lang_vm_cancel_chain or the #383 cut's phase vm_run_step) then joins any
 * scope the frame still holds, pops it, and points the next frame down at
 * its own head: a caller frame's chain runs only after its callee frames'
 * (the sync callee is frames of the caller's task; natively it is a child
 * the caller cancel-joins first).                         (0 -> 0) */
VELO_OP(CANCEL_END, 0, 0, NONE, "end of one frame's cancel chain: mark it run and return to the cancel cursor.")

/* arg=body; TOS a Socket (gitea #461, a select's
 * `case readable(s):` arm): pop it; if a read would not
 * block (velo_lang_socket_select_ready -- readable, hung
 * up, in error, or closed) jump to the arm body, else
 * record its fd as the select's park fd for SELECT_WAIT
 * and fall through to the next arm.      (1 -> 0) */
VELO_OP(SELECT_READABLE, 1, 0, TARGET, "arg=body; pop a Socket: if a read would not block jump body, else record its fd for SELECT_WAIT.")

/* SELECT_READABLE over a TlsConn (the checker's arm
 * flag picks the opcode): the same, through
 * velo_tlslang_select_ready, which ALSO fires on bytes
 * already decrypted inside the session (SSL_pending) --
 * the fd alone cannot see those.          (1 -> 0) */
VELO_OP(SELECT_READABLE_TLS, 1, 0, TARGET, "arg=body; pop a TlsConn: as SELECT_READABLE, also firing on bytes buffered in the session.")

/* arg=body; TOS a channel (a select's `case v = recv(ch):` arm): pop it;
 * if it holds a value, push it (its kind from the site's result-kind row)
 * and jump to the arm body; if it is closed and drained, fault as `recv`
 * does; else record its wake future for SELECT_WAIT and fall through.
 *                                                        (1 -> 0|1) */
VELO_OP(SELECT_RECV, 1, VAR, TARGET, "arg=body; pop a channel: if it holds a value push it + jump body; closed and drained faults; else record its wake future for SELECT_WAIT.")
