/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_task.inc -- engine integration: the VM task and spawned children,
 * their parks, cleanup chains and run functions.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* ========================================================================== */
/* Engine integration: drive the VM on a real task so `sleep` parks on a timer
 */
/* ========================================================================== */

/* The VM as a resumable Velo coroutine. The whole vm_state_t persists in the
 * task across a `sleep` park or a Domain join, so each dispatch resumes exactly
 * where the last suspend left off. Messaging tier: a Domain join parks on the
 * mailbox for child completions, so the owner needs one. */
typedef struct {
    velo_messaging_task_header_t header;
    /* The outputs (result/status/diag) are scalar fields in vm and stay valid
     * after a fini (which frees the stack + frame buffers, the locals arena,
     * and the list pool — not these); velo_lang_vm_run reads them directly. */
    vm_state_t vm;
    /* The cleanup-wait budget, stamped by velo_task_unwind_park on this
     * cleanup's FIRST suspension so it bounds total WAITING rather than each
     * individual wait. 0 until then, and ignored unless a shutdown deadline is
     * configured. */
    uint64_t unwind_deadline;
    /* The give-up edge fired: the join was abandoned with children still live,
     * so nothing this task owns may be released — not here, and not by
     * velo_lang_vm_run's belt-and-braces fini either. */
    bool abandoned;
} lang_vm_task_t;

/* The cleanup JOIN, shared by every VM task that can own a Domain — the
 * top-level task and a spawned child that opened one.
 * Cancel the outstanding children and wait for them, parking if they have not
 * all reported yet; this cleanup is allowed to suspend (see task.h's
 * termination contract).
 *
 * Returns true when the caller must return @p *out_st immediately (a PARK).
 * false means the wait is over and the nursery has been released; @p
 * *out_joined then says whether every child actually reported — false is the
 * GIVE-UP edge, after which the caller may release NOTHING its children can
 * still reach.
 *
 * TWO EDGES PER OWNING TASK reach it, and they are the only points in the
 * process where a vm_state_t can still hold a live nursery: the TERMINATING arm
 * (an externally signalled owner) and the DONE path when the body left a `with
 * Domain()` without reaching DOMAIN_JOIN — a fault bail, now that the compiler
 * emits the block's join at every ordinary escape edge. That is why the join
 * lives in a run_fn rather than in vm_state_fini — see the note there.
 *
 * The children must be joined BEFORE anything is freed. A child holds this
 * task's result future as a bare pointer (it settles it, and hands it its
 * result holder — result_holder_t), and borrows a shared str/range/handle
 * spawn arg out of these pools on the stated ground that the parent outlives
 * it. */
static bool
lang_vm_cleanup_join(velo_task_header_t *self, vm_state_t *vm,
                     uint64_t *unwind_deadline, velo_task_status_t *out_st,
                     bool *out_joined)
{
    /* First pass, or a resume? Cancelling once matters: a resume must drain,
     * not re-signal. The discriminator is the task's OWN once-flag,
     * not `unwinding`: the cancel chain sets `unwinding` before
     * this runs — and signals every open scope itself, setting the same
     * flag — so reading `unwinding` here would skip the cancel on every
     * path that ran a chain first. */
    bool first = !vm->scopes_cancelled;
    vm->scopes_cancelled = true;
    /* Marks the cleanup phase (so a second TERMINATE cannot re-enter it from
     * the top) and takes the reference that keeps this task alive across the
     * park. A bare mailbox park registers with nobody. */
    VELO_TASK_UNWIND_BEGIN(self);
    if (vm->nscopes > 0) {
        /* EVERY open scope, INNERMOST FIRST — a task can hold several,
         * and an exiting task owes every one of them the same
         * cancel-and-join it owes the innermost. Innermost first because that
         * is the structured order: an inner block's children are cancelled
         * before the block enclosing them. */
        if (first) {
            for (int i = vm->nscopes - 1; i >= 0; i--) {
                velo_nursery_cancel(&vm->scopes[i]->nursery);
            }
        }
        /* Drain EVERY scope each pass, not just the innermost. They share one
         * mailbox, so a scope's drain also hands the enclosing scopes the
         * envelopes it popped for them; skipping a scope would leave those
         * handed-over completions uncredited and its `outstanding` stuck above
         * zero, which reads here as "still waiting" forever.
         *
         * The DRAIN is guarded on a USABLE nursery, not merely a live one: a
         * failed velo_nursery_init leaves owner_id <= 0, yet spawn still queues
         * and COUNTS children — which then carry report_to = 0 and never
         * report, so an unguarded drain would never reach 0 and this cleanup
         * would park forever. A hang is worse than the leak the give-up path
         * below takes.
         *
         * The CANCEL above is deliberately OUTSIDE that guard. Those children's
         * registry ids are valid either way, so they can at least be terminated
         * rather than left running against a parent that has stopped waiting —
         * bounding the case instead of merely surviving it. */
        if (vm_scopes_drain_all(vm, self)) {
            /* Park through the CORE seam, not VELO_TASK_BLOCK_RECEIVE directly:
             * it owns the shutdown-deadline policy, so this cleanup never
             * learns what a deadline is. With none configured it is the same
             * unbounded mailbox park and arms no timer; with one it returns
             * false once the budget is spent and we fall through having
             * ABANDONED the wait. Nothing needs persisting first — the whole
             * vm_state_t lives in the task, and the entry arm routes every wake
             * straight back into this function. */
            if (velo_task_unwind_park(self, unwind_deadline, out_st)) {
                return true;
            }
        }
    }
    /* Did we actually join? EVERY scope has to have settled, not just the
     * innermost — one live grandchild anywhere is enough to make releasing the
     * pools a use-after-free. Snapshotted BEFORE the pops, since
     * velo_nursery_fini zeroes `outstanding` and every release in the caller is
     * conditioned on this. */
    *out_joined = true;
    for (int i = 0; i < vm->nscopes; i++) {
        if (vm->scopes[i]->nursery.outstanding > 0) {
            *out_joined = false;
            break;
        }
    }
    if (vm->nscopes > 0) {
        while (vm->nscopes > 0) {
            if (!*out_joined) {
                /* Giving up means DISOWNING, not merely not-waiting: fini
                 * unregisters the owner and the registry recycles ids with no
                 * generation counter, so a child still carrying this id would
                 * deliver its completion into whatever unrelated task lands in
                 * that slot next — whose own drain would then join early and
                 * free memory its real children still hold. Every scope, since
                 * any of them may still have children. */
                velo_nursery_abandon(&vm_scope_top(vm)->nursery);
            }
            vm_scope_pop(vm);
        }
    }
    return false;
}

/* Cleanup for the TOP-LEVEL VM task: join its Domain's children (above), then
 * release the VM state. Returns the status the run_fn must return — which may
 * be a PARK. */
static bool lang_vm_cancel_chain(velo_task_header_t *self, vm_state_t *vm,
                                 bool cancel_edge, uint64_t *unwind_deadline,
                                 velo_task_status_t *out_st);

static velo_task_status_t
lang_vm_unwind(velo_task_header_t *self, lang_vm_task_t *t, bool cancel_edge)
{
    velo_task_status_t st;
    bool joined;
    /* The task's own active defers first (DEC-DC-9 (a): a
     * top-level TERMINATE runs them too), then the joins and frees. */
    if (lang_vm_cancel_chain(self, &t->vm, cancel_edge, &t->unwind_deadline,
                             &st)) {
        return st;
    }
    if (lang_vm_cleanup_join(self, &t->vm, &t->unwind_deadline, &st, &joined)) {
        return st;
    }
    if (joined) {
        vm_state_fini(&t->vm);
        return VELO_TASK_STATUS_SUCCESS;
    }
    /* THE DELIBERATE LEAK. The wait was abandoned with children STILL LIVE, and
     * they reach into everything this task owns: a bare future pointer out of
     * its pool, the value pools a result is copied into, shared
     * str/range/handle spawn args. Freeing any of it would trade a bounded hang
     * for heap corruption. So this edge releases NOTHING — not the pools, not
     * the arena, not even the strictly-private buffers, because "release
     * nothing" is a rule that cannot be got subtly wrong under a later edit.
     *
     * That has to include the TASK ITSELF, and this is where the VM differs
     * from the C backend's owner: a native child is handed only
     * separately-allocated cells, whereas a VM child BORROWS its shared
     * str/range/handle spawn args out of &t->vm's pools, which live INSIDE
     * this task struct. The host's
     * velo_task_destroy would free it under them. So hold a reference that is
     * never dropped; the abandoned children keep every borrowed pointer valid
     * for as long as they run. The deadline's promise is bounded SHUTDOWN, not
     * bounded cleanup, and velo_task_unwind_park has already logged the warning
     * that makes this visible.
     *
     * Note the scope: this leaks per velo_lang_vm_run CALL, not once per
     * process, so a host that runs many programs (a REPL `eval`) accumulates a
     * task plus its pools every time it fires — and it can fire with NO
     * deadline configured at all, through the unusable-nursery branch above. */
    t->abandoned = true;
    velo_ref_inc(&self->refc);
    return VELO_TASK_STATUS_SUCCESS;
}

/* Park a VM task on an empty channel (VM_OUTCOME_CHAN_RECV). Uses the FUTURE
 * registry, not the mailbox, so it works at either task tier. A bounded block
 * (`with Domain(50ms)`) passes its remaining budget through chan_wait_ms; 0 is
 * the ordinary unbounded park. On timeout the task re-queues and re-runs the
 * RECV, which re-consults the deadline and fails it.
 *
 * Shared by the top-level task and a spawned child: a child can now own a
 * bounded Domain too, so a per-caller copy of this would be one
 * more place for the bounded arm to go missing — which is exactly how it was
 * missing from the child in the first place. */
static velo_task_status_t
lang_vm_chan_recv_park(velo_task_header_t *self, vm_state_t *vm)
{
    return vm->chan_wait_ms != 0 ? velo_future_await_timeout(
                                       self, vm->recv_future, vm->chan_wait_ms)
                                 : velo_future_await(self, vm->recv_future);
}

/* Park @p self on the debugger's future for the breakpoint it just stopped at,
 * after latching the stop event the session hands out (D0 slice 2). Shared by
 * the top-level and child run_fns, because a spawned child is as debuggable as
 * an entry task and a per-caller copy of this is where the two would drift.
 *
 * THE POSITION COMES FROM THE FRAME, not from a debug-only side table: the
 * BREAK arm saved `pc` AT the patched instruction, and velo_chunk_position's
 * T2b table — recorded unconditionally on every compile — turns that into
 * path:line:col. A chunk with no row for it reports line 0 rather than
 * inventing one, exactly as the fault path does.
 *
 * UNBOUNDED ON PURPOSE, unlike every other park here: a Domain deadline must
 * NOT bound a debugger stop. Bounding it would resume the task by TIMEOUT
 * behind the debugger's back — and the deadline consequence of a pause is
 * already ruled (DEC-D0-TIME (a)): wall time passes, and the deadline blows at
 * the next park AFTER the continue, which is the honest place for it to be
 * observed. */
static velo_task_status_t
lang_vm_debug_park(velo_task_header_t *self, vm_state_t *vm)
{
    const vm_frame_t *frame = &vm->frames[vm->nframes - 1];
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    (void)velo_chunk_position(frame->chunk, frame->pc, &line, &col, &path);
    velo_future_t *fut = velo_lang_debug_stop_record(
        VELO_TASK_INDEX(self->task_id), path, line, col, vm->nframes);
    if (fut == NULL) {
        /* The park helpers' own failure convention: FAILURE here is turned
         * into a recorded diagnostic plus the DONE tails by the *_parked
         * wrappers, never returned raw. */
        return VELO_TASK_STATUS_FAILURE;
    }
    return velo_future_await(self, fut);
}

/* Remaining ms for a timed sock_read's absolute deadline -- the
 * resume-time counterpart of the arm-time math VELO_OP_SOCK_READ itself does,
 * and the same "round up, floor at 1" shape vm_domain_deadline_expired and
 * VELO_OP_SELECT_WAIT use for their own deadlines. @p deadline_ns is
 * t->vm.io_deadline_ns / ch->vm.io_deadline_ns, which is 0 for an ordinary
 * (untimed) IO_WAIT -- the two call sites below branch on that themselves, so
 * this helper is only ever called with a genuinely armed deadline. Shared by
 * the top-level and child park sites so the two cannot compute it
 * differently. */
static uint32_t
io_deadline_remaining_ms(uint64_t deadline_ns)
{
    uint64_t now = velo_clock_now_ns();
    if (now >= deadline_ns) {
        return 1; /* already due: park just long enough to re-poll + fire */
    }
    uint64_t rem = deadline_ns - now;
    uint32_t rem_ms = (uint32_t)((rem + 999999ULL) / 1000000ULL);
    return rem_ms > 0 ? rem_ms : 1;
}

/* Which of a vm_state_t's THREE per-opcode IO deadlines (if any) is active
 * for the CURRENT VM_OUTCOME_IO_WAIT -- a timed sock_read's io_deadline_ns, a
 * sock_write's io_write_deadline_ns, or a timed TLS op's
 * io_tls_deadline_ns. At most one is ever nonzero at a
 * time: a single task/child executes one opcode at a time, so it cannot be
 * parked mid-sock_read AND mid-sock_write AND mid-TLS-step simultaneously.
 * The two top-level/child park sites below call this instead of reading any
 * one field alone, so a timed TLS op's deadline is honoured on resume
 * exactly like a timed sock_read's/sock_write's already is. */
static uint64_t
io_active_deadline_ns(uint64_t read_deadline_ns, uint64_t write_deadline_ns,
                      uint64_t tls_deadline_ns)
{
    if (read_deadline_ns != 0) {
        return read_deadline_ns;
    }
    if (write_deadline_ns != 0) {
        return write_deadline_ns;
    }
    return tls_deadline_ns;
}

/* The deadline a VM_OUTCOME_IO_WAIT parks against: the opcode's own IO
 * deadline (io_active_deadline_ns) or, when sooner, the enclosing block's
 * deadline over a SYNC CALL in flight (vm_sync_call_deadline) —
 * whichever fires first; 0 = park unbounded. On a wake at the sync-call
 * deadline the dispatch loop's entry cut check faults the caller before the
 * IO opcode re-runs; on a wake at the opcode's own deadline the opcode
 * handles it exactly as before. Shared by the top-level and child park sites
 * so the two cannot compute it differently. */
static uint64_t
vm_io_park_deadline(const vm_state_t *vm)
{
    uint64_t own = io_active_deadline_ns(
        vm->io_deadline_ns, vm->io_write_deadline_ns, vm->io_tls_deadline_ns);
    if (own == UINT64_MAX) {
        own = 0; /* armed with no deadline (`timeout=None`): park unbounded */
    }
    uint64_t cut = vm_sync_call_deadline(vm, vm->nframes);
    if (own == 0 || (cut != 0 && cut < own)) {
        own = cut;
    }
    /* A connect's own tick (connect.h's WINDOWS note): the same re-step. */
    uint32_t tick = vm->io_connect != NULL
                        ? velo_connect_tick_ms(vm->io_connect->connecting)
                        : 0;
    if (tick != 0) {
        uint64_t at = velo_clock_now_ns() + (uint64_t)tick * 1000000ULL;
        if (own == 0 || at < own) {
            return at;
        }
    }
    return own;
}

/* What one step of the multi-frame cursor found (lang_vm_cchain_advance). */
typedef enum {
    VM_CCHAIN_ADV_RUN,    /* the top frame now sits at its chain head */
    VM_CCHAIN_ADV_FLOOR,  /* every frame above the floor is done */
    VM_CCHAIN_ADV_PARK,   /* a chainless frame's scope still has children */
    VM_CCHAIN_ADV_GIVEUP, /* ...whose nursery is unusable: the give-up edge */
} vm_cchain_adv_t;

/**
 * THE MULTI-FRAME CURSOR (§4.5): move from one frame's chain
 * to the next one down, until the floor.
 *
 * The frame on top either still owes its chain — then point it at its head
 * (VM_CCHAIN_ADV_RUN) — or has run it (CANCEL_END marked it) or owes none:
 * then join every scope it still holds open, innermost first, and pop it.
 * A frame that owes no chain may still hold a scope — a sync callee with a
 * Domain and no `defer` has no plan at all — and natively that callee is a
 * separate task whose terminate joins its scopes before its caller's
 * call-join returns, so its children must settle before ANY frame below
 * runs a defer (§5 rule 2). The scopes were signalled when the chain began
 * (the cut's by the deadline expiry), so this only waits: a scope with
 * children outstanding is VM_CCHAIN_ADV_PARK (re-asked on the wake, which
 * finds the same frame marked), an unusable nursery the give-up edge. Every
 * frame a chain ran for has already closed its scopes (a park inside a
 * scope always has that scope's CANCEL_JOIN on its chain).
 *
 * Popping a frame rewinds the operand stack to its floor and its locals to
 * its mark — the frame_return path minus the result and the resume.
 */
/* Point the operand stack at frame @p f's landing floor before one of its
 * chain heads runs: the first time, record where the chain found it; every
 * later time (a dropped landing's span, a popped callee's leftovers above
 * it), rewind to that record. */
static void
vm_landing_floor(vm_state_t *vm, vm_frame_t *f)
{
    if (f->landing_set) {
        vm->sp = f->landing_sp;
        return;
    }
    f->landing_sp = vm->sp;
    f->landing_set = true;
}

static vm_cchain_adv_t
lang_vm_cchain_advance(vm_state_t *vm)
{
    while (vm->nframes > vm->cchain_floor) {
        vm_frame_t *f = &vm->frames[vm->nframes - 1];
        uint32_t head = vm->cchain_fault
                            ? vm_fchain_head_of(f)
                            : vm_cchain_head_of(f, vm->cchain != VM_CCHAIN_CUT);
        if (head != VELO_CANCEL_HEAD_END) {
            f->pc = head;
            vm->cchain_between = false;
            vm_landing_floor(vm, f);
            return VM_CCHAIN_ADV_RUN;
        }
        f->pc = VM_CCHAIN_RAN_PC;
        while (vm->nscopes > 0 && vm_scope_top(vm)->open_depth >= vm->nframes) {
            vm_scope_t *top = vm_scope_top(vm);
            if (velo_nursery_owner_id(&top->nursery) <= 0) {
                return VM_CCHAIN_ADV_GIVEUP;
            }
            if (velo_nursery_drain(&top->nursery, &vm->owner->base, NULL,
                                   NULL) > 0) {
                return VM_CCHAIN_ADV_PARK;
            }
            vm_scope_pop(vm);
        }
        vm_frame_ll_adopt(vm, f);
        vm->sp = f->stack_base;
        velo_arena_rewind(&vm->locals_arena, f->locals_mark);
        vm->nframes--;
    }
    return VM_CCHAIN_ADV_FLOOR;
}

/* Clear the per-op IO state of the park a chain abandons: the parked op
 * never resumes, and vm_io_park_deadline reads these for a landing's own
 * file-I/O park. */
static void
vm_cchain_clear_io(vm_state_t *vm)
{
    vm->io_deadline_ns = 0;
    vm->io_write_deadline_ns = 0;
    vm->io_tls_deadline_ns = 0;
    vm->io_write_off = 0;
    vm->file_wait = NULL;
    velo_lang_offload_abandon(&vm->oslot);
    if (vm->served != NULL) {
        velo_future_release(vm->served); /* the op never resumes */
        vm->served = NULL;
    }
    if (vm->io_connect != NULL) {
        /* The task lives on past the abandoned park; its dial must not. */
        velo_lang_socket_pool_drop(
            (velo_lang_socket_pool_t *)vm->io_connect->owner, vm->io_connect);
        vm->io_connect = NULL;
    }
}

/**
 * Run the cursor until the chain must SUSPEND or is over:
 * advance between frames (lang_vm_cchain_advance), run a frame's landings
 * until its CANCEL_END, repeat. Shared by the CANCEL driver and the CUT
 * phase, which differ only in how they park and where they stop (the
 * floor). Returns a park outcome (VM_OUTCOME_JOIN — a CANCEL_JOIN or a
 * chainless frame's scope with children outstanding; VM_OUTCOME_IO_WAIT — a
 * landing's own file I/O), VM_OUTCOME_CANCEL_END when every frame above the
 * floor is done, or VM_OUTCOME_DONE when a landing FAULTED (the status and
 * diag say where). @p *giveup reports an unusable nursery — the chain ends
 * there (DEC-DC-5 (a)), as on a spent budget.
 */
static vm_outcome_t
lang_vm_cchain_run(vm_state_t *vm, uint32_t *sleep_ms, bool *giveup)
{
    *giveup = false;
    for (;;) {
        if (vm->cchain_between) {
            vm_cchain_adv_t adv = lang_vm_cchain_advance(vm);
            if (adv == VM_CCHAIN_ADV_FLOOR) {
                return VM_OUTCOME_CANCEL_END;
            }
            if (adv == VM_CCHAIN_ADV_GIVEUP) {
                *giveup = true;
                return VM_OUTCOME_JOIN;
            }
            if (adv == VM_CCHAIN_ADV_PARK) {
                return VM_OUTCOME_JOIN;
            }
        }
        bool saved_no_park = vm->no_park;
        vm->no_park = true;
        vm_outcome_t oc = vm_run_until_suspend(vm, sleep_ms);
        vm->no_park = saved_no_park;
        if (oc == VM_OUTCOME_CANCEL_END) {
            vm->cchain_between = true;
            continue;
        }
        if (oc == VM_OUTCOME_JOIN) {
            /* A CANCEL_JOIN with children outstanding (S0 bans every other
             * join in a defer body), or an unusable nursery. */
            *giveup = vm->cchain_unusable;
            return oc;
        }
        if (oc == VM_OUTCOME_DONE && vm->cchain_fault &&
            vm->status != VELO_SUCCESS && vm->nframes > 0) {
            /* A fault inside a defer while a FAULT runs the chain: the
             * original stays the outcome; this one is dropped and the next
             * obligation runs (DEC-99-2). */
            velo_lang_fault_dropped(vm->status, vm->diag.msg);
            vm->status = VELO_SUCCESS;
            vm_frame_t *f = &vm->frames[vm->nframes - 1];
            uint32_t next = vm_fchain_head_of(f);
            if (next == VELO_CANCEL_HEAD_END) {
                f->pc = VM_CCHAIN_RAN_PC;
                vm->cchain_between = true;
            } else {
                f->pc = next;
                vm_landing_floor(vm, f);
            }
            continue;
        }
        if (oc == VM_OUTCOME_DONE) {
            /* A landing faulted while a CANCEL (or a cut) runs the chain:
             * the rest of the chain is skipped (DEC-DC-4 (a)), so a block
             * that landing opened is aborted here, its only abort. */
            velo_lang_shared_txn_abort();
            return oc;
        }
        if (oc == VM_OUTCOME_IO_WAIT) {
            return oc;
        }
        /* S0 bans every other wait in a defer body, and no_park keeps the
         * debugger out, so nothing else can suspend a landing. */
        assert(oc == VM_OUTCOME_DONE);
        vm->status = VELO_ERROR_LANG_RUNTIME;
        snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                 "internal: a cancel-time defer suspended");
        return VM_OUTCOME_DONE;
    }
}

/* End a FAULT's chain (§10): the original fault is the outcome again.
 * True when the chain was a fault's. */
static bool
vm_fchain_settle(vm_state_t *vm)
{
    if (!vm->cchain_fault) {
        return false;
    }
    vm->cchain_fault = false;
    vm->status = vm->fault_status;
    vm->diag = vm->fault_diag;
    return true;
}

/**
 * THE NESTED RUN's fault chain: a generator pull (gen_run) or a dunder's
 * sub-VM whose frames above @p floor FAULTED runs each of those frames'
 * fault chain, top first, before the outer opcode raises the fault -- the
 * landings a task's fault runs (§10), through the same cursor, with
 * no_park held (a nested run cannot suspend). The original fault is the
 * outcome again afterwards and a landing's own fault is dropped
 * (DEC-99-2). The frames stay on the stack when the chain cannot finish
 * (a landing that would suspend): the caller drops them. A
 * consumer's chain state (its own landing may be what pulled) is saved
 * around the run.
 */
static void
vm_nested_fault_chain(vm_state_t *vm, int floor)
{
    if (vm->status == VELO_SUCCESS) {
        return;
    }
    bool owed = false;
    for (int i = vm->nframes - 1; i >= floor && !owed; i--) {
        owed = vm_fchain_head_of(&vm->frames[i]) != VELO_CANCEL_HEAD_END;
    }
    if (!owed) {
        return;
    }
    uint8_t saved_cchain = vm->cchain;
    int saved_floor = vm->cchain_floor;
    bool saved_between = vm->cchain_between;
    bool saved_fault = vm->cchain_fault;
    bool saved_unusable = vm->cchain_unusable;
    velo_error_code_t saved_fstatus = vm->fault_status;
    velo_lang_eval_diag_t saved_fdiag = vm->fault_diag;
    vm->cchain = VM_CCHAIN_RUNNING;
    vm->cchain_floor = floor;
    vm->cchain_between = true;
    vm->cchain_unusable = false;
    vm->cchain_fault = true;
    vm->fault_status = vm->status;
    vm->fault_diag = vm->diag;
    vm->status = VELO_SUCCESS;
    uint32_t sleep_ms = 0;
    bool giveup = false;
    (void)lang_vm_cchain_run(vm, &sleep_ms, &giveup);
    vm->status = vm->fault_status;
    vm->diag = vm->fault_diag;
    vm->cchain = saved_cchain;
    vm->cchain_floor = saved_floor;
    vm->cchain_between = saved_between;
    vm->cchain_fault = saved_fault;
    vm->cchain_unusable = saved_unusable;
    vm->fault_status = saved_fstatus;
    vm->fault_diag = saved_fdiag;
}

/**
 * THE CANCEL-MODE DRIVER (docs/defer-on-cancel-design.md
 * §4.5) — a cancelled task runs its active defers and cancel-joins its open
 * scopes, in the plan's order, before the unwind frees anything.
 *
 * Entered from both unwinds (lang_vm_unwind, lang_vm_child_unwind) BEFORE
 * lang_vm_cleanup_join, on the TERMINATE edge (@p cancel_edge) and on a
 * FAULT (§10, vm_fchain_owed): there each frame's head is its fault-head
 * row (vm_fchain_head_of), the original fault is saved and restored around
 * the chain, and a landing's own fault is dropped where a
 * cancel's ends the chain. The chain is bytecode the
 * compiler put after each chunk's HALT (compile_cancel_landings), so running
 * it is ordinary execution: point a suspended frame at the head its saved pc
 * keys (the chunk's cancel_heads) and run until the chain's last JUMP lands
 * on that chunk's CANCEL_END. Defers therefore run in their own frame,
 * reading the locals of the iteration they were armed in, before any pool or
 * the arena is touched.
 *
 * EVERY FRAME, TOP FIRST (S4): a frame above the bottom is a SYNC CALL's
 * callee — natively a separate, implicitly spawned task the caller's chain
 * cancel-joins FIRST (its CALL_JOIN, §4.1) — so the cursor runs the top
 * frame's chain, pops it, then the caller frame's from the head its CALL
 * keys, down to the bottom (lang_vm_cchain_advance). A frame that owes
 * nothing (a chunk without `defer`, a lambda) is popped once its open
 * scopes have settled.
 *
 * AN OWNER (S3): when scopes are open, the chain first SIGNALS every one of
 * them, innermost first, at once (§5 rule 1) and clears their deadlines (the
 * work is already stopped; a landing's own file I/O must not be bounded by
 * a block's clock). Then the landings run, per scope innermost first, that
 * scope's defers and its CANCEL_JOIN (rule 2): a CANCEL_JOIN with children
 * still outstanding suspends this run (VM_OUTCOME_JOIN), and the driver
 * parks through velo_task_unwind_park — the shutdown budget bounds every
 * cancel-join as it bounds the cleanup join. The wake re-enters through the
 * unwinding arm and continues at the re-run CANCEL_JOIN, never at the head.
 * On the GIVE-UP edge (the budget spent) the chain stops: no further defer
 * runs (DEC-DC-5 (a)), and the cleanup join then abandons whatever scope is
 * still open, leaking as it always has.
 *
 * A CANCEL DURING A CUT PHASE: a TERMINATE that lands while the
 * cut is still running the callee frames' chains (vm_run_step) takes the
 * cut's cursor over where it stands — the floor drops to the bottom, so the
 * owner frames' chains run after the callee frames', exactly as natively
 * the cancelled owner's chain starts with the cut callee's cancel-join.
 *
 * A task the debugger had STOPPED is not suspended at a park and runs none
 * (the caller marks it DONE).
 *
 * At most once (`cchain`), and resumable: a CANCEL_JOIN, a chainless
 * frame's scope, and the one wait S0 leaves a defer body — file I/O — park
 * here (returns true with @p *out_st) and the woken task re-enters through
 * the unwinding arm, continuing where it stood. The chain holds the unwind
 * reference (VELO_TASK_UNWIND_BEGIN) across those parks, and a second
 * TERMINATE meanwhile is ignored under `unwinding`. The debugger cannot stop
 * inside a landing (no_park): a cancel-time defer is cleanup, not a
 * resumable program point.
 *
 * A FAULT in a landing ends the chain there — the remaining defers, of this
 * frame and every frame below, are skipped: the frames are ONE task, and
 * natively the callee's fault is adopted by the caller's call-join — and is
 * the task's outcome (DEC-DC-4 (a)): `cchain_faulted` tells the child's
 * finish to fail its future rather than break it. The JOINS still all run:
 * the cleanup join that follows drains every scope still open.
 */
static bool
lang_vm_cancel_chain(velo_task_header_t *self, vm_state_t *vm, bool cancel_edge,
                     uint64_t *unwind_deadline, velo_task_status_t *out_st)
{
    if (vm->cchain == VM_CCHAIN_NONE || vm->cchain == VM_CCHAIN_CUT) {
        bool from_cut = vm->cchain == VM_CCHAIN_CUT;
        /* A FAULT (§10): the task's own fault, not a cancel, with some
         * frame owing a chain from where it stopped. */
        bool fault_edge = !cancel_edge && !from_cut && vm_fchain_owed(vm);
        vm->cchain = VM_CCHAIN_DONE;
        if ((!cancel_edge && !fault_edge) || vm->nframes == 0) {
            return false;
        }
        if (fault_edge) {
            vm->cchain_fault = true;
            vm->fault_status = vm->status;
            vm->fault_diag = vm->diag;
            vm->status = VELO_SUCCESS;
            vm->cchain_between = true;
        } else if (!from_cut) {
            /* Nothing owed anywhere: unwind as always. A
             * task that never ran sits at pc 0, before any park; a cancel
             * that lands on an UNKEYED park is a park kind that bypassed
             * emit_park — loud (vm_cchain_head_of). */
            if (!vm_cchain_owes(vm->frames, vm->nframes, 0)) {
                return false;
            }
            vm->cchain_between = true;
        }
        vm_cchain_clear_io(vm);
        vm->cchain_floor = 0;
        vm->cchain_unusable = false;
        vm->cchain = VM_CCHAIN_RUNNING;
        VELO_TASK_UNWIND_BEGIN(self);
        /* Signal every open scope, innermost first, at once (§5 rule 1) —
         * lang_vm_cleanup_join's first pass, taken here, so the defers that
         * run before a scope's CANCEL_JOIN already run with its children
         * stopping. The cleanup join reads the shared flag and does not
         * signal again. */
        if (vm->nscopes > 0 && !vm->scopes_cancelled) {
            vm->scopes_cancelled = true;
            for (int i = vm->nscopes - 1; i >= 0; i--) {
                velo_nursery_cancel(&vm->scopes[i]->nursery);
                vm->scopes[i]->deadline_ns = 0;
            }
        }
    }
    if (vm->cchain != VM_CCHAIN_RUNNING) {
        return false;
    }
    uint32_t sleep_ms = 0;
    bool giveup = false;
    vm_outcome_t oc = lang_vm_cchain_run(vm, &sleep_ms, &giveup);
    if (oc == VM_OUTCOME_JOIN) {
        /* Children outstanding: park until one reports, through the core
         * seam that owns the shutdown budget — unless the nursery is
         * UNUSABLE, which ends the chain like the give-up edge. */
        if (!giveup && velo_task_unwind_park(self, unwind_deadline, out_st)) {
            return true;
        }
        /* THE GIVE-UP EDGE (DEC-DC-5 (a)): no further defers. The cleanup
         * join's own park gives up at once (the budget is stamped and
         * spent), and it abandons every scope still open. */
        vm->cchain = VM_CCHAIN_DONE;
        vm_fchain_settle(vm);
        return false;
    }
    if (oc == VM_OUTCOME_IO_WAIT) {
        uint64_t deadline_ns = vm_io_park_deadline(vm);
        /* The raw wait: this runs inside a run_fn whose manifest already
         * declares the file READ|WRITE capability every VM park uses. */
        velo_task_status_t st =
            deadline_ns != 0
                ? velo__io_wait_timeout(self, vm->io_fd, vm->io_events,
                                        io_deadline_remaining_ms(deadline_ns))
                : velo__io_wait(self, vm->io_fd, vm->io_events);
        if (st != VELO_TASK_STATUS_FAILURE) {
            *out_st = st;
            return true;
        }
        vm->status = VELO_ERROR_LANG_RUNTIME;
        snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                 "a cancelled task could not park on a file descriptor");
    }
    vm->cchain = VM_CCHAIN_DONE;
    if (vm_fchain_settle(vm)) {
        return false;
    }
    vm->cchain_faulted = vm->status != VELO_SUCCESS;
    if (vm->cchain_faulted) {
        vm->diag.error = vm->status;
    }
    return false;
}

/**
 * Run one slice of a task's BODY: vm_run_until_suspend,
 * plus the CUT phase in front of it.
 *
 * A Domain deadline that cuts a sync call in flight cancels the callee —
 * natively a child the caller implicitly spawned, which runs its own cancel
 * chain before it breaks the future the caller awaits. On the VM the callee
 * is frames of this task, so when any of them owes a chain the dispatch
 * loop hands off (VM_OUTCOME_CUT_UNWIND) instead of discarding them, and
 * this runs their chains — top first, through the shared cursor, down to
 * the cut floor (the owner's frames) — and then lets the dispatch loop
 * fault the owner at its call site exactly as the cut always has
 * (cut_relabel): "awaited task failed" — a FAULT of the owner, whose own
 * defers then run as on any fault (§10), as natively.
 *
 * The phase is not a cancel of THIS task: it parks like the body (a JOIN is
 * the ordinary mailbox park, unbounded by the shutdown budget, as the native
 * caller's await of the cut child is), signals nothing (the expiry already
 * cancelled every scope above the floor — vm_scope_deadline_expire works
 * from the innermost down to the expired one), and resumes here through the
 * body path. A landing that FAULTS ends the phase with that fault as the
 * owner's own (DEC-DC-4 (a): natively the callee's future fails with the
 * record and the owner's await adopts it); an unusable nursery
 * ends it at once, as the give-up edge. A TERMINATE meanwhile takes the
 * cursor over (lang_vm_cancel_chain).
 */
static vm_outcome_t
vm_run_step(vm_state_t *vm, uint32_t *sleep_ms)
{
    if (vm->cchain != VM_CCHAIN_CUT) {
        vm_outcome_t oc = vm_run_until_suspend(vm, sleep_ms);
        if (oc != VM_OUTCOME_CUT_UNWIND) {
            return oc;
        }
        /* Enter the phase: the top frame is positioned by the cursor. */
        vm_cchain_clear_io(vm);
        vm->cchain = VM_CCHAIN_CUT;
        vm->cchain_between = true;
        vm->cchain_unusable = false;
    }
    bool giveup = false;
    vm_outcome_t oc = lang_vm_cchain_run(vm, sleep_ms, &giveup);
    if ((oc == VM_OUTCOME_JOIN && !giveup) || oc == VM_OUTCOME_IO_WAIT) {
        return oc;
    }
    if (oc == VM_OUTCOME_DONE) {
        /* A landing faulted: that fault is the owner's (no relabel), and
         * the task goes on down its ordinary fault path — from its call,
         * as natively the callee is a failed child: its frames are
         * discarded, and the owner's fault chain (§10) runs from there. */
        while (vm->nframes > vm->cchain_floor && vm->cchain_floor > 0) {
            vm_frame_t *f = &vm->frames[vm->nframes - 1];
            vm_frame_ll_adopt(vm, f);
            vm->sp = f->stack_base;
            velo_arena_rewind(&vm->locals_arena, f->locals_mark);
            vm->nframes--;
        }
        vm->cchain = VM_CCHAIN_NONE;
        return oc;
    }
    /* Every callee frame done (or the give-up edge): the rest of the cut. */
    vm->cchain = VM_CCHAIN_NONE;
    vm->cut_relabel = true;
    return vm_run_until_suspend(vm, sleep_ms);
}

/* The TOP-LEVEL twin of lang_vm_child_parked (Q-LEAK, found by the
 * S7b-2 review): every park helper can FAIL (a future-registry or
 * timer-heap OOM), and returning that FAILURE raw out of the run_fn
 * skips vm_state_fini — the task is released, its heap-allocated VM
 * state (pools, frames, stacks) is not, and unlike the child side
 * nothing settles a diagnostic. On FAILURE: record why, then take the
 * DONE path's own two tails (unwind when a Domain is open — the
 * children borrow these pools and must be joined first — else fini).
 * OOM-only in practice, which is exactly why it needs the guard: the
 * class no test provokes is the one that must be structurally right
 * (and un-pinnable BY CONSTRUCTION — all three registries grow by
 * realloc, so no capacity pin exists; review-verified). */
static velo_task_status_t
lang_vm_top_parked(velo_task_header_t *self, lang_vm_task_t *t,
                   velo_task_status_t st, const char *what)
{
    if (st != VELO_TASK_STATUS_FAILURE) {
        return st;
    }
    t->vm.status = VELO_ERROR_LANG_RUNTIME;
    t->vm.result = velo_lang_cell_none();
    t->vm.diag.error = VELO_ERROR_LANG_RUNTIME;
    t->vm.diag.line = 0;
    t->vm.diag.col = 0;
    t->vm.diag.path = NULL;
    snprintf(t->vm.diag.msg, sizeof(t->vm.diag.msg),
             "the task could not park on %s", what);
    /* Loud HERE, once, before the tails (review): the helper's real
     * error code lives on the task exception, and reporting it would
     * depend on WHICH tail ran (only the engine's FAILURE arm logs) —
     * an OOM's visibility must not hinge on whether a Domain happened
     * to be open. */
    VELO_CRITICAL("vm: could not park on %s (a registry/timer OOM); the "
                  "task fails with its state released",
                  what);
    if (t->vm.nscopes > 0) {
        return lang_vm_unwind(self, t, false);
    }
    vm_state_fini(&t->vm);
    /* SUCCESS, matching BOTH the DONE path's non-scope tail and the
     * child twin (review: FAILURE here made the two tails of ONE error
     * class report differently): the error is DATA — status/diag —
     * exactly as a language-level fault is, and velo_lang_vm_run reads
     * it from there. */
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
lang_vm_run_fn(velo_task_header_t *self)
{
    static const velo_task_io_t vm_io[] = {
        {"file", VELO_IO_READ | VELO_IO_WRITE}};
    VELO_TASK_INFO(0, 1, 0, "velo-lang-vm", "domain.velo bytecode VM task",
                   .flags = VELO_TASK_FLAG_MESSAGING | VELO_TASK_FLAG_IO_WAITER,
                   .io = vm_io, .io_count = 1);
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    }
    lang_vm_task_t *t = VELO_CONTAINER_OF(self, lang_vm_task_t, header.base);
    /* The cleanup arm — and the only way back INTO a suspended cleanup. Parking
     * overwrites sched_state, so a woken cleanup arrives here as READY, which
     * nothing but the unwinding flag tells apart from a body resume. The test
     * must precede the body path below: after it, the wake would drain the
     * nursery and re-enter vm_run_until_suspend, resuming the user's program
     * after termination. */
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING ||
        velo_task_is_unwinding(self)) {
        velo_stdio_pending_clear(); /* the print it stood at is abandoned */
        /* A `kill` on a PAUSED task lands here — the future park is already in
         * velo_task_apply_signal's cancel set, so the wake costs this slice no
         * new code at all. What the session cannot see from there is that its
         * debuggee has gone: drop the stop (and the debugger's reference to
         * the cell) rather than go on reporting a task that is unwinding. A
         * no-op for every other unwind, which is why it can sit on this path
         * unconditionally. */
        velo_lang_debug_stop_clear(VELO_TASK_INDEX(self->task_id));
        /* A STOPPED task is suspended at a breakpoint, not at a park, so it
         * has no keyed cancel chain (lang_vm_cancel_chain). */
        if (t->vm.dbg_resume_at1 != 0 && t->vm.cchain == VM_CCHAIN_NONE) {
            t->vm.cchain = VM_CCHAIN_DONE;
        }
        /* Hygiene, not a guard: this task will never resume THROUGH its
         * breakpoint, so the record is stale. Nothing reads it after an unwind
         * — the abandoned-run check is the SESSION's latch — but leaving a
         * stale pc here would mean a resurrected state (there is none today)
         * silently skipping its first stop at that site. */
        t->vm.dbg_resume_at1 = 0;
        return lang_vm_unwind(
            self, t, self->sched_state == VELO_TASK_STATUS_TERMINATING);
    }
    /* Drain child completions the wake delivered before resuming. An `await`
     * wakes on a mailbox delivery but does not itself consume the completion
     * envelope, so without this the owner's mailbox would accumulate one
     * envelope per awaited child across the Domain block and eventually
     * overflow VELO_CONFIG_MBOX_CAPACITY, dropping a completion. Also keeps
     * `outstanding` current for DOMAIN_JOIN. Only reads the mailbox — it does
     * not touch the operand stack or pc, so it is safe mid-execution. */
    (void)vm_scopes_drain_all(&t->vm, &t->vm.owner->base);
    uint32_t sleep_ms = 0;
    vm_outcome_t outcome = vm_run_step(&t->vm, &sleep_ms);
    if (outcome == VM_OUTCOME_SLEEP) {
        return lang_vm_top_parked(self, t, velo_task_sleep_ms(self, sleep_ms),
                                  "a timer");
    }
    if (outcome == VM_OUTCOME_YIELD) {
        if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
            return VELO_TASK_STATUS_YIELD; /* a broken pipe ended the writer */
        }
        /* A coop loop spent its tick budget: give up the core cooperatively.
         * The scheduler re-queues us at the ready-band tail; the next dispatch
         * re-enters vm_run_until_suspend at the saved pc (the loop back-edge).
         */
        VELO_TASK_YIELD(self);
    }
    if (outcome == VM_OUTCOME_RECV_TIMEOUT) {
        /* A bounded await/join/select parked with a deadline (four
         * producers, not just the select this comment once named):
         * wake on a child completion or the timeout, then re-poll. */
        return lang_vm_top_parked(self, t,
                                  velo_task_receive_timeout(self, sleep_ms),
                                  "a bounded wait");
    }
    if (outcome == VM_OUTCOME_SELECT_IO) {
        /* A select with a `readable` arm: wake on the arm's fd,
         * a child completion (the mailbox), or the select's/block's deadline
         * (sleep_ms, 0 = none) — whichever first — then re-poll. */
        return lang_vm_top_parked(self, t,
                                  VELO_TASK_IO_WAIT_RECEIVE(self, t->vm.io_fd,
                                                            t->vm.io_events,
                                                            sleep_ms),
                                  "a select over a socket");
    }
    if (outcome == VM_OUTCOME_SELECT_FUTURE) {
        /* A select with a recv arm: wake on the arm's channel (a send
         * resolves its wake future), a child completion (the mailbox), or
         * the select's/block's deadline (sleep_ms, 0 = none), then re-poll. */
        return lang_vm_top_parked(
            self, t,
            velo_future_await_receive(self, t->vm.recv_future, sleep_ms),
            "a select over a channel");
    }
    if (outcome == VM_OUTCOME_CHAN_RECV) {
        /* Parked on an empty channel: a send fulfills the channel's wake future
         * and re-queues us, re-running the RECV opcode (now non-empty). */
        return lang_vm_top_parked(self, t, lang_vm_chan_recv_park(self, &t->vm),
                                  "a channel");
    }
    if (outcome == VM_OUTCOME_FILE_JOB) {
        /* Parked on a File's offloaded job (velo/offload.h): its helper's
         * fulfil re-queues us and the File opcode re-runs, collecting it. */
        return lang_vm_top_parked(
            self, t, velo_future_await(self, t->vm.file_wait), "a file");
    }
    if (outcome == VM_OUTCOME_EXTERN_WAIT) {
        /* Parked on a dispatched runtime= extern job's completion future
         * (S6b) — the FUTURE registry, whose S6a keep-alive poll is the
         * wake on this pairless host. The fulfil re-queues us and the
         * EXTERN_CALL opcode re-runs, now consuming the result. Bounded
         * (R1) when a Domain deadline is live: the timer resume re-runs
         * the opcode too, whose not-ready arm then faults on expiry. */
        return lang_vm_top_parked(
            self, t,
            t->vm.extern_wait_ms != 0
                ? velo_future_await_timeout(self, t->vm.extern_future,
                                            t->vm.extern_wait_ms)
                : velo_future_await(self, t->vm.extern_future),
            "a dispatched extern");
    }
    if (outcome == VM_OUTCOME_IO_WAIT) {
        /* Parked on a file/stdin read: the engine re-queues us on fd readiness,
         * re-running the IO_READ opcode (which resumes from reader->len). A
         * timed sock_read, a sock_write, or a
         * timed TLS op instead re-queues on fd-readiness OR
         * its own deadline, whichever comes first -- all three deadline
         * fields are 0 for every OTHER IO_WAIT producer, so this is a no-op
         * change for them. */
        uint64_t deadline_ns = vm_io_park_deadline(&t->vm);
        return lang_vm_top_parked(
            self, t,
            deadline_ns != 0
                ? VELO_TASK_IO_WAIT_TIMEOUT(
                      self, t->vm.io_fd, t->vm.io_events,
                      io_deadline_remaining_ms(deadline_ns))
                : VELO_TASK_IO_WAIT(self, t->vm.io_fd, t->vm.io_events),
            "a file descriptor");
    }
    if (outcome == VM_OUTCOME_PAUSE) {
        /* Stopped at a debugger breakpoint: park on the session's future.
         * `continue` fulfils it, we are re-queued, and vm_run_until_suspend
         * re-enters at the patched instruction — whose arm recognises the
         * resume and runs the displaced original. */
        return lang_vm_top_parked(self, t, lang_vm_debug_park(self, &t->vm),
                                  "the debugger");
    }
    if (outcome == VM_OUTCOME_JOIN || outcome == VM_OUTCOME_AWAIT) {
        /* Park on the mailbox until a child reports: JOIN re-dispatches at the
         * same DOMAIN_JOIN to drain again; AWAIT re-runs its opcode, now that
         * the resolving child's completion (which wakes us) has fulfilled the
         * future. */
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    if (outcome == VM_OUTCOME_GEN_YIELD) {
        /* Unreachable (only GEN_NEXT/GEN_COLLECT and the spawned-generator
         * harness drive generator chunks, and `main` cannot be one) — but an
         * unknown outcome must fail loudly, never fall through to the DONE
         * path with a half-run chunk. */
        t->vm.status = VELO_ERROR_LANG_UNSUPPORTED;
        snprintf(t->vm.diag.msg, sizeof(t->vm.diag.msg),
                 "internal: a generator yield escaped its driver");
    }
    /* DONE: vm->status/result/diag are finalised; a language-level error is
     * data there, never a task FAILURE.
     * main's own ERROR HALF (`-> T ! E`) is reported HERE, before
     * the generic compound-reject below and before the pool that backs the
     * error struct is freed (by vm_state_fini just below).
     *
     * lang_eu_classify's "is the payload struct-shaped" test is EXACT here,
     * not merely convenient (see that function's own caveat about needing a
     * per-caller argument): a fallible main's OK half is held to
     * main_return_cannot_escape's same non-struct scalar rule as an
     * unfallible one (typecheck.c), so the checker guarantees the OK half can
     * never itself be struct-shaped — is_err can only mean the true error
     * here. */
    if (t->vm.status == VELO_SUCCESS &&
        t->vm.entry_ret_kind == VELO_LT_ERRUNION &&
        lang_eu_classify(t->vm.result).is_err) {
        lang_vm_render_main_error(t->vm.program,
                                  lang_eu_classify(t->vm.result).err,
                                  t->vm.diag.msg, sizeof(t->vm.diag.msg));
        t->vm.diag.error = VELO_ERROR_LANG_MAIN_ERROR;
        t->vm.diag.line = 0;
        t->vm.diag.col = 0;
        t->vm.diag.path = NULL;
        t->vm.status = VELO_ERROR_LANG_MAIN_ERROR;
        t->vm.result = velo_lang_cell_none();
    } else if (t->vm.status == VELO_SUCCESS &&
               result_borrows_pool(t->vm.entry_ret_kind, t->vm.entry_ret_type,
                                   t->vm.result)) {
        t->vm.status = VELO_ERROR_LANG_RUNTIME;
        t->vm.result = velo_lang_cell_none();
        t->vm.diag.error = VELO_ERROR_LANG_RUNTIME;
        t->vm.diag.line = 0;
        t->vm.diag.col = 0;
        t->vm.diag.path = NULL;
        snprintf(
            t->vm.diag.msg, sizeof(t->vm.diag.msg),
            "returning a compound from the top-level task is not supported");
    }
    if (t->vm.nscopes > 0 || vm_fchain_owed(&t->vm)) {
        /* Left a `with Domain()` without reaching DOMAIN_JOIN (which drains and
         * finis on the normal edge) — a fault bail out of the body. The other
         * way in, a `break`/`continue` escaping the block, was closed when the
         * compiler started emitting the join at every escape edge, so the
         * status latched above is now always an error. Kept as a live arm
         * rather than an assert: the children are live and borrow this task's
         * pools, so they must be joined through the same cleanup the terminate
         * arm runs before anything is released. The status/result/diag settled
         * above are scalars and survive it. */
        return lang_vm_unwind(self, t, false);
    }
    vm_state_fini(&t->vm);
    return VELO_TASK_STATUS_SUCCESS;
}

/* Is a child's SUCCESS result @p res a Socket, by its STATIC return type @p rt
 * (never the runtime tag): a `-> Socket`, or the OK half of a
 * `-> Socket ! E` (lang_eu_classify tells the error struct apart -- exact
 * here, since a Socket ok half is never struct-shaped). A None Socket answers
 * true too: velo_lang_socket_fulfill_moved crosses it as the raw pointer. */
static bool
lang_result_is_socket(const velo_lang_type_t *rt, velo_lang_cell_t res)
{
    if (rt != NULL && rt->kind == VELO_LT_ERRUNION) {
        return rt->elem != NULL && rt->elem->kind == VELO_LT_SOCKET &&
               !lang_eu_classify(res).is_err;
    }
    return rt != NULL && rt->kind == VELO_LT_SOCKET;
}

/* lang_result_is_socket's twin for a File result (`-> File`, the OK half of a
 * `-> File ! E`). */
static bool
lang_result_is_file(const velo_lang_type_t *rt, velo_lang_cell_t res)
{
    if (rt != NULL && rt->kind == VELO_LT_ERRUNION) {
        return rt->elem != NULL && rt->elem->kind == VELO_LT_FILE &&
               !lang_eu_classify(res).is_err;
    }
    return rt != NULL && rt->kind == VELO_LT_FILE;
}

/* Settle a spawned child's result future and release its VM state: the ONE exit
 * path for every way a child can end — a normal DONE, a fault bail out of a
 * `with Domain()` body, and a CANCELLATION. Always returns SUCCESS: a child's
 * language-level failure travels through the future, never as a task FAILURE.
 */
static velo_task_status_t
lang_vm_child_finish(lang_vm_child_t *ch)
{
    if (ch->gen_acc != NULL && ch->vm.status == VELO_SUCCESS &&
        !ch->cancelled && !lang_eu_classify(ch->vm.result).is_err) {
        /* The generator child's result IS its collected yields -- UNLESS the
         * body failed.
         *
         * This is gen_pull's own completion test (lang_eu_classify)
         * — ONE predicate, not a copy of it: this arm's absence would be
         * a silent wrong answer, because `fail E` inside a generator is
         * an ordinary RETURN of the error value, which leaves exactly this
         * state (status SUCCESS, result = the error), so overwriting
         * unconditionally would discard the failure and hand the awaiting
         * consumer a TRUNCATED, SUCCESSFUL list. Measured: a generator
         * failing at its third element gave the spawn site `len 2` and exit
         * 0, with the error arm never taken -- while docs/lang/README.md
         * already promises a spawned fallible task's future carries the
         * union.
         *
         * Same premise as gen_pull's: a generator cannot RETURN a value (a
         * valued return is a parse error), so a non-None result can only be a
         * `fail`, or a `!` that propagated one — which is what makes
         * lang_eu_classify's "is the payload struct-shaped" test an exact
         * is-err test HERE specifically (see lang_eu_classify's own doc for
         * why that is not true of every error-union value in general). */
        ch->vm.result = velo_lang_cell_make(VELO_LANG_LIST,
                                            velo_lang_list_value(ch->gen_acc));
    }
    if (ch->gen_acc != NULL && ch->gen_trace.inst != 0) {
        /* --trace-gen: the spawned instance's outcome and end (the native
         * spawned form writes the same pair at its exits). A cancelled
         * child is torn down, not finished: a task-end free. */
        if (ch->cancelled) {
            velo_gen_trace_free(&ch->gen_trace, VELO_GEN_TRACE_WHY_TASK_END);
        } else if (ch->vm.status != VELO_SUCCESS) {
            velo_gen_trace_outcome(&ch->gen_trace, VELO_GEN_TRACE_FAULT);
            velo_gen_trace_free(&ch->gen_trace, VELO_GEN_TRACE_WHY_FAULT);
        } else if (lang_eu_classify(ch->vm.result).is_err) {
            velo_gen_trace_outcome(&ch->gen_trace, VELO_GEN_TRACE_FAIL);
            velo_gen_trace_free(&ch->gen_trace, VELO_GEN_TRACE_WHY_FAIL);
        } else {
            velo_gen_trace_outcome(&ch->gen_trace, VELO_GEN_TRACE_DONE);
            velo_gen_trace_free(&ch->gen_trace, VELO_GEN_TRACE_WHY_EXHAUST);
        }
    }
    if (ch->result_future != NULL) {
        velo_lang_cell_t res = ch->vm.result;
        if (ch->cancelled) {
            /* BREAK the future. A cancelled child never reaches its DONE path,
             * so nothing else ever settles this future — and an `await` on it
             * is reachable: `d.cancel()` then `await a` is ordinary code.
             * Unsettled, that await read the future's zeroed slot and yielded 0
             * SILENTLY (measured, with the child's real result being 1) — a
             * wrong answer, not even a stall. Broken, it takes the AWAIT arm's
             * existing velo_future_failed path and raises.
             *
             * It must be tested BEFORE the status: a cancelled child's
             * vm.status is still SUCCESS (it simply stopped), so keying on the
             * status alone would fulfil the future with the zeroed result —
             * exactly the silent 0 this arm exists to prevent.
             *
             * Same reasoning, same fix, as the spawn-refusal edge: settle the
             * future so a later await raises rather than reading a child that
             * never delivered. A Domain deadline's cancel fails it with that
             * reason instead, so `await h ! TaskFault` reads it as a value. */
            vm_child_cancel_settle(ch->result_future, &ch->header.base,
                                   ch->site);
        } else if (ch->vm.status != VELO_SUCCESS) {
            vm_child_fault_settle(ch->result_future, ch->vm.status,
                                  &ch->vm.diag, ch->site);
        } else if (lang_result_is_socket(ch->vm.entry_ret_type, res)) {
            /* A Socket result — a `-> Socket` or the ok half of a
             * `-> Socket ! E`, told apart by the STATIC return
             * type. A handle is never deep-copied
             * (lang_value_deepcopy refuses it, which would fail every such
             * await with "awaited task failed"): it MOVES out of this
             * child's pool into a holder the future owns, and the awaiting
             * parent adopts it (result_holder_adopt). The C backend crosses
             * it through the same two helpers, so the backends agree on who
             * closes it: the parent's pool, or — when nobody reads the
             * result — the future's last release. */
            velo_lang_socket_fulfill_moved(ch->result_future,
                                           &ch->vm.socket_pool, res.as.sock,
                                           &res, sizeof(res));
        } else if (lang_result_is_file(ch->vm.entry_ret_type, res)) {
            /* A File result MOVES out exactly as a Socket does. */
            velo_lang_file_fulfill_moved(ch->result_future, &ch->vm.file_pool,
                                         res.as.file, &res, sizeof(res));
        } else if (result_borrows_pool(ch->vm.entry_ret_kind,
                                       ch->vm.entry_ret_type, res)) {
            /* A compound result borrows this child's pool, freed below by
             * vm_state_fini — deep-copy it into a holder the FUTURE owns
             * first, then fulfill with the holder's copy (the holder is
             * result_holder_t). The copy
             * rejects a result that nests a child-owned channel/future (it
             * would dangle) — the await then re-raises. */
            /* An error-union result passes the UNION type: the cell entry
             * of the copy (lang_cell_deepcopy, reached through result_copy)
             * classifies it by the cell's own tag (lang_eu_classify),
             * so no NULL type reaches the copy from here. */
            const struct velo_lang_type *crt = ch->vm.entry_ret_type;
            /* Copy into a HOLDER the future owns (result_holder_t),
             * never into the parent's pools: the parent may be parked
             * inside a scope whose rewind would free a value minted there
             * behind its back. The parent copies it out at the await. */
            result_holder_t *rh = calloc(1, sizeof(*rh));
            velo_lang_cell_t copy = velo_lang_cell_none();
            bool ok = rh != NULL;
            bool refused = false;
            if (ok) {
                rh->type = crt;
                ok = result_copy(chan_holder_pools(&rh->holder), res, crt,
                                 &copy, &refused, &rh->note);
                if (!ok && rh->note.what[0] != '\0') {
                    refused = true; /* behind a protocol: settle, say so at
                                     * the read */
                }
            }
            if (!ok && refused) {
                /* A REFUSED member: settle with an empty
                 * holder that says so -- harmless unread, a checker belt
                 * where an await reads it (result_holder_adopt). A refusal
                 * behind a protocol carries its note instead. */
                rh->refused = rh->note.what[0] == '\0';
                copy = velo_lang_cell_none();
                ok = true;
            }
            if (ok && velo_promise_fulfill_owned(ch->result_future, &copy,
                                                 sizeof(copy), rh,
                                                 result_holder_free)) {
                rh = NULL; /* the future owns it now */
            } else if (!ok) {
                velo_promise_fail(ch->result_future, VELO_ERROR_LANG_RUNTIME);
            }
            if (rh != NULL) {
                result_holder_free(rh);
            }
        } else {
            velo_promise_fulfill(ch->result_future, &res, sizeof(res));
        }
        /* DROP THE CHILD'S OWN REFERENCE, taken at the
         * SPAWN arm's mint: the settle above was this child's last touch of
         * the cell, so from here the owner's rewind or pool free may release
         * it whenever the pool's reference is the last — on this core or
         * another. The two give-up edges (lang_vm_child_unwind,
         * lang_vm_child_no_mailbox) break the future and release NOTHING,
         * this reference included, by their documented posture. */
        velo_future_release(ch->result_future);
        ch->result_future = NULL;
    }
    /* DEC-FP-2(i): a spawned child that FAULTED (a runtime task-kill —
     * div-by-zero, an index OOB, a `!`-propagated failure reaching the entry)
     * and was NOT cancelled reports its failure to the nursery by returning
     * FAILURE. The scheduler's terminal switch then sends the FAIL completion
     * (velo_task_notify_owner(task, false)), the owner's drain latches it
     * (velo_nursery_credit), and — with the drain-join raise (VELO_OP_DOMAIN_
     * JOIN) — the owner faults. Before this, a faulted child's failure lived
     * ONLY in the result future above, so an un-awaited fault was silently
     * dropped on both backends.
     *
     * The guard is `status != VELO_SUCCESS && !cancelled`, identical to the
     * native epilogue:
     *   - a typed `fail e` from a `-> T ! E` child has status VELO_SUCCESS (it
     *     is a VALUE fulfilled on the future above), so it keeps reporting DONE
     *     — errors-as-values must not cancel the scope;
     *   - a CANCELLED child keeps reporting DONE (DEC-FP-9(a), cancelled-wins
     *     at the child): `d.cancel()` and deadline expiry never manufacture a
     *     scope fault. A cancelled child's status is SUCCESS anyway (it simply
     *     stopped), so the `!cancelled` term is belt-and-suspenders against a
     *     child that faulted AND was cancelled — cancellation wins there too.
     *     ONE EXCEPTION, DEC-DC-4 (a) (amending DEC-FP-9(a)):
     *     a fault in the child's own CANCEL-TIME defers is the outcome —
     *     lang_vm_child_unwind clears `cancelled` when the chain faulted, so
     *     the future fails and the scope sees the FAIL, as on the return edge
     *     with a faulting defer.
     * The future settle above (fail/break/fulfill) is UNCHANGED, so every
     * awaited path behaves exactly as before. */
    velo_error_code_t child_status = ch->vm.status;
    bool child_faulted = child_status != VELO_SUCCESS && !ch->cancelled;
    if (child_faulted) {
        /* Make the scheduler's VELO_CRITICAL terminal log truthful — it reads
         * the exception frame for the faulted child's code + message. The
         * frame is the running child's, and this must precede vm_state_fini,
         * which reclaims the diag buffer the message is copied from. Parity
         * diffs stdout only, so this stderr line is invisible to the suite. */
        VELO_RAISE_EXCEPTION(&ch->header.base, child_status, ch->vm.diag.msg);
        /* ...and say WHICH child failed, for its Domain's join:
         * the task's name, its spawn line and its own fault text ride the
         * completion record, which the owner's settle walk reads. */
        char note[VELO_LANG_FAULT_NOTE_MAX];
        velo_lang_fault_child_note(note, sizeof note, ch->site->task,
                                   ch->site->task_len, ch->site->line,
                                   ch->vm.diag.msg);
        velo_task_set_fail_note(
            &ch->header.base, note,
            velo_lang_fault_is_broken_pipe(ch->vm.diag.msg));
    }
    vm_state_fini(&ch->vm);
    return child_faulted ? VELO_TASK_STATUS_FAILURE : VELO_TASK_STATUS_SUCCESS;
}

/* Cleanup for a spawned child that OWNS a Domain: join its own grandchildren
 * (the same shared cleanup the top-level task runs), then settle and release.
 * A child that never opened a Domain flows through this too — cleanup_join is a
 * no-op on an inactive nursery — so there is one cancellation path, not two. */
static velo_task_status_t
lang_vm_child_unwind(velo_task_header_t *self, lang_vm_child_t *ch)
{
    velo_task_status_t st;
    bool joined;
    /* The child's own active defers first — on the
     * TERMINATE edge only, which `cancelled` latches. */
    if (lang_vm_cancel_chain(self, &ch->vm, ch->cancelled, &ch->unwind_deadline,
                             &st)) {
        return st;
    }
    if (ch->vm.cchain_faulted) {
        /* DEC-DC-4 (a), amending DEC-FP-9(a): cancelled-wins at the child
         * UNLESS its cancel-time cleanup itself faulted — then the fault is
         * the outcome: the future FAILS and the scope sees a FAIL, exactly
         * as on the return edge with a faulting defer. */
        ch->cancelled = false;
    }
    if (lang_vm_cleanup_join(self, &ch->vm, &ch->unwind_deadline, &st,
                             &joined)) {
        return st;
    }
    if (joined) {
        return lang_vm_child_finish(ch);
    }
    /* THE DELIBERATE LEAK, exactly as the top-level task's give-up edge (see
     * the long note in lang_vm_unwind): the wait was abandoned with
     * GRANDCHILDREN still live, and they hold a bare future out of this child's
     * pool (settling it, and handing it their result holder),
     * and borrow shared spawn args from its pools. So release nothing —
     * including the task itself, which is what those pools live inside — and
     * keep a reference that is never dropped.
     *
     * The result future is still BROKEN first, which is not a release: it lives
     * in the PARENT's pool, and the parent is joining us. Left unsettled, its
     * `await` would read a zeroed slot as a silent 0. */
    if (ch->result_future != NULL) {
        if (ch->cancelled) {
            vm_child_cancel_settle(ch->result_future, self, ch->site);
        } else if (ch->vm.status != VELO_SUCCESS) {
            vm_child_fault_settle(ch->result_future, ch->vm.status,
                                  &ch->vm.diag, ch->site);
        } else {
            velo_promise_break(ch->result_future);
        }
    }
    velo_ref_inc(&self->refc);
    return VELO_TASK_STATUS_SUCCESS;
}

/* A child's PARK FAILED. Park helpers are fallible (a timer-heap or fd-waiter
 * allocation, a mailbox wait on a task that has none), and returning their
 * FAILURE straight out of the run_fn skips lang_vm_child_finish — which leaves
 * the result future UNSETTLED, and the parent's `await` reads an unsettled
 * future as a silent 0. That is the same wrong answer the `cancelled` latch
 * exists to prevent, so the rule "always settle the future" has to hold for a
 * failed PARK and not only for a failed body. Passes any other status (the park
 * succeeded) straight through.
 *
 * @p what names the thing that could not be parked on, for the diagnostic. */
static velo_task_status_t
lang_vm_child_parked(velo_task_header_t *self, lang_vm_child_t *ch,
                     velo_task_status_t st, const char *what)
{
    if (st != VELO_TASK_STATUS_FAILURE) {
        return st;
    }
    ch->vm.status = VELO_ERROR_LANG_RUNTIME;
    ch->vm.diag.error = VELO_ERROR_LANG_RUNTIME;
    ch->vm.diag.line = 0;
    ch->vm.diag.col = 0;
    ch->vm.diag.path = NULL;
    snprintf(ch->vm.diag.msg, sizeof(ch->vm.diag.msg),
             "a spawned task could not park on %s", what);
    /* Same two tails as the DONE path: a Domain still open must be cancelled
     * and joined before anything is released. */
    return ch->vm.nscopes > 0 ? lang_vm_child_unwind(self, ch)
                              : lang_vm_child_finish(ch);
}

/* A child reached a MAILBOX park with no mailbox — the tier invariant broken.
 * Reported as an internal error rather than parked, because the park would drop
 * the child's last reference and free it mid-run. */
static velo_task_status_t
lang_vm_child_no_mailbox(velo_task_header_t *self, lang_vm_child_t *ch)
{
    /* The SAME code the core guard raises (VELO_TASK_BLOCK_RECEIVE_CHECKED), so
     * a tier violation reads identically wherever it is caught. This richer
     * path exists rather than that macro because a child must also SETTLE ITS
     * RESULT FUTURE — which a core macro cannot know about — and because an
     * active nursery here must not be released under live grandchildren
     * (below). */
    ch->vm.status = VELO_ERROR_TASK_NOT_MESSAGING;
    ch->vm.diag.error = VELO_ERROR_TASK_NOT_MESSAGING;
    ch->vm.diag.line = 0;
    ch->vm.diag.col = 0;
    ch->vm.diag.path = NULL;
    snprintf(
        ch->vm.diag.msg, sizeof(ch->vm.diag.msg),
        "internal: a spawned task reached a mailbox park without a mailbox");
    if (ch->vm.nscopes > 0) {
        /* UNREACHABLE, and handled anyway: DOMAIN_OPEN promotes its owner, so
         * an active nursery implies a mailbox. Were it ever reached,
         * grandchildren would still hold this child's pools and we cannot park
         * to join them — so take the give-up posture (release NOTHING, hold a
         * reference that is never dropped, break the future the parent awaits)
         * rather than free memory out from under live tasks. */
        if (ch->result_future != NULL) {
            velo_promise_break(ch->result_future);
        }
        velo_ref_inc(&self->refc);
        return VELO_TASK_STATUS_SUCCESS;
    }
    return lang_vm_child_finish(ch);
}

/* A spawned child: run its chunk on the same engine, resuming across a `sleep`
 * park like the parent. It may open its OWN `with Domain()`
 * and spawn GRANDCHILDREN, so it carries every owner-side arm the top-level
 * task has — the completion drain before resuming, the JOIN/AWAIT/RECV_TIMEOUT
 * parks, and a cleanup that cancels and joins what it owns. Its own result
 * reaches the parent through result_future; the nursery needs only the
 * completion, which the runtime reports on return. */
static velo_task_status_t
lang_vm_child_run(velo_task_header_t *self)
{
    static const velo_task_io_t child_io[] = {
        {"file", VELO_IO_READ | VELO_IO_WRITE}};
    /* MESSAGING is declared even though the child is BORN LIGHT: the flags
     * describe what this run_fn's code can do, and it promotes itself the
     * moment it opens a Domain (velo_task_promote_messaging). */
    VELO_TASK_INFO(0, 1, 0, "velo-lang-vm-child", "domain.velo spawned VM task",
                   .flags = VELO_TASK_FLAG_MESSAGING |
                            VELO_TASK_FLAG_SPAWNS_TASKS |
                            VELO_TASK_FLAG_IO_WAITER,
                   .io = child_io, .io_count = 1);
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    }
    lang_vm_child_t *ch = VELO_CONTAINER_OF(self, lang_vm_child_t, header.base);
    /* The cleanup arm — and the only way back INTO a suspended cleanup, exactly
     * as in lang_vm_run_fn: parking overwrites sched_state, so a woken cleanup
     * arrives here as READY and only the unwinding flag tells it from a body
     * resume. It must precede the body path below.
     *
     * `cancelled` is latched by the TERMINATE edge ALONE, not by "we are
     * unwinding": a child's cleanup is also entered from the fault-bail edge at
     * the bottom of this function, and that cleanup may park and resume —
     * landing here with the unwinding flag set. Latching on the flag would
     * relabel that faulted child as cancelled and BREAK its result future
     * instead of failing it with the real status, losing the error the parent's
     * await should report. */
    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        velo_stdio_pending_clear(); /* the print it stood at is abandoned */
        ch->cancelled = true;
        velo_lang_debug_stop_clear(VELO_TASK_INDEX(self->task_id));
        /* A STOPPED child has no keyed cancel chain (see the top-level
         * twin). */
        if (ch->vm.dbg_resume_at1 != 0 && ch->vm.cchain == VM_CCHAIN_NONE) {
            ch->vm.cchain = VM_CCHAIN_DONE;
        }
        ch->vm.dbg_resume_at1 = 0;
        return lang_vm_child_unwind(self, ch);
    }
    if (velo_task_is_unwinding(self)) {
        /* The top-level twin's reason applies unchanged: a killed or faulting
         * task that a debugger had STOPPED must not leave the session naming
         * it. A no-op for every other unwind. */
        velo_lang_debug_stop_clear(VELO_TASK_INDEX(self->task_id));
        ch->vm.dbg_resume_at1 = 0;
        return lang_vm_child_unwind(self, ch);
    }
    /* Drain the grandchild completions the wake delivered before resuming — the
     * same reason lang_vm_run_fn does: an `await` wakes on a mailbox delivery
     * but does not consume the completion envelope, so without this an
     * owner-child's mailbox accumulates one envelope per awaited grandchild and
     * eventually overflows VELO_CONFIG_MBOX_CAPACITY, dropping a completion.
     * Also keeps `outstanding` current for DOMAIN_JOIN. */
    (void)vm_scopes_drain_all(&ch->vm, &ch->vm.owner->base);
    if (ch->gen_acc != NULL && ch->gen_trace.inst == 0 &&
        velo_gen_trace_enabled()) {
        /* --trace-gen: a spawned generator mints when its
         * body first runs -- a generator body cannot park, so this run_fn
         * entry is its only one before the finish. */
        velo_gen_trace_mint(&ch->gen_trace, ch->gen_trace_decl,
                            VELO_GEN_TRACE_SPAWN, 0);
        ch->vm.gen_trace_inst = ch->gen_trace.inst;
    }
    uint32_t sleep_ms = 0;
    vm_outcome_t outcome;
    for (;;) {
        outcome = vm_run_step(&ch->vm, &sleep_ms);
        if (outcome != VM_OUTCOME_GEN_YIELD) {
            break;
        }
        velo_gen_trace_yield(&ch->gen_trace);
        /* A spawned generator: collect the yield and drive on (the spawn
         * boundary is eager — see gen_acc). A yield form only spawns with
         * gen_acc minted; a stray latch without one is a compiler bug —
         * fault rather than read a NULL list. */
        if (ch->gen_acc == NULL ||
            !(velo_lang_slot_is_cell(ch->gen_acc->elem_kind)
                  ? velo_lang_list_append_cell(
                        ch->gen_acc,
                        velo_lang_cell_load_inline(ch->vm.gen_yield))
                  : velo_lang_list_append(
                        ch->gen_acc,
                        velo_lang_slot_value(ch->vm.gen_yield[0],
                                             ch->gen_acc->elem_kind)))) {
            ch->vm.status = VELO_ERROR_OUT_OF_MEMORY;
            outcome = VM_OUTCOME_DONE;
            break;
        }
    }
    if (outcome == VM_OUTCOME_SLEEP) {
        return lang_vm_child_parked(
            self, ch, velo_task_sleep_ms(self, sleep_ms), "a timer");
    }
    if (outcome == VM_OUTCOME_YIELD) {
        if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
            return VELO_TASK_STATUS_YIELD; /* a broken pipe ended the writer */
        }
        /* A coop loop in the child spent its tick budget: reschedule the child
         * cooperatively. Without this the fall-through would resolve the future
         * with the child's partial (none) result and free its VM state, so a
         * spawned child's coop loop would be silently truncated. */
        VELO_TASK_YIELD(self);
    }
    if (outcome == VM_OUTCOME_SELECT_IO) {
        /* A CHILD's select with a `readable` arm — the top-level
         * arm's park. A LIGHT child (no Domain of its own, so no futures to
         * wait on) has no mailbox; velo__io_wait_receive then degrades to the
         * plain fd (+ deadline) wait, which is all such a select can need. */
        return lang_vm_child_parked(
            self, ch,
            VELO_TASK_IO_WAIT_RECEIVE(self, ch->vm.io_fd, ch->vm.io_events,
                                      sleep_ms),
            "a select over a socket");
    }
    if (outcome == VM_OUTCOME_SELECT_FUTURE) {
        /* A CHILD's select with a recv arm, the top-level arm's park. A LIGHT
         * child has no mailbox; velo_future_await_receive then degrades to
         * the plain future (+ deadline) wait. */
        return lang_vm_child_parked(
            self, ch,
            velo_future_await_receive(self, ch->vm.recv_future, sleep_ms),
            "a select over a channel");
    }
    if (outcome == VM_OUTCOME_CHAN_RECV) {
        /* A child consumer parked on an empty channel; wake via the channel's
         * future — the future registry, not the mailbox, so it works whether or
         * not this child was promoted to messaging tier by a Domain of its own.
         */
        return lang_vm_child_parked(
            self, ch, lang_vm_chan_recv_park(self, &ch->vm), "a channel");
    }
    if (outcome == VM_OUTCOME_FILE_JOB) {
        /* A child parked on a File's offloaded job, as the top-level arm. */
        return lang_vm_child_parked(
            self, ch, velo_future_await(self, ch->vm.file_wait), "a file");
    }
    if (outcome == VM_OUTCOME_EXTERN_WAIT) {
        /* A CHILD parked on its dispatched runtime= extern job (S6b) —
         * same future-registry park as the top-level arm above, same R1
         * bound. */
        return lang_vm_child_parked(
            self, ch,
            ch->vm.extern_wait_ms != 0
                ? velo_future_await_timeout(self, ch->vm.extern_future,
                                            ch->vm.extern_wait_ms)
                : velo_future_await(self, ch->vm.extern_future),
            "a dispatched extern");
    }
    if (outcome == VM_OUTCOME_IO_WAIT) {
        /* A child parked on a file/stdin read; the engine re-queues on fd
         * readiness (re-running IO_READ). A timed sock_read, sock_write, OR
         * TLS op child re-queues on
         * readiness OR its own deadline -- see the top-level arm's identical
         * comment. */
        uint64_t deadline_ns = vm_io_park_deadline(&ch->vm);
        return lang_vm_child_parked(
            self, ch,
            deadline_ns != 0
                ? VELO_TASK_IO_WAIT_TIMEOUT(
                      self, ch->vm.io_fd, ch->vm.io_events,
                      io_deadline_remaining_ms(deadline_ns))
                : VELO_TASK_IO_WAIT(self, ch->vm.io_fd, ch->vm.io_events),
            "a file descriptor");
    }
    if (outcome == VM_OUTCOME_PAUSE) {
        /* A spawned CHILD stopped at a breakpoint — the same park as the
         * top-level arm, and present for the reason the JOIN/AWAIT arm's
         * comment gives at length: an outcome without an arm here does not
         * suspend, it FALLS THROUGH to the DONE path and resolves the child's
         * future with a zero result. Debugging a child is a `targets_set`
         * away, so this arm is reachable, not defensive. */
        return lang_vm_child_parked(self, ch, lang_vm_debug_park(self, &ch->vm),
                                    "the debugger");
    }
    if (outcome == VM_OUTCOME_JOIN || outcome == VM_OUTCOME_AWAIT ||
        outcome == VM_OUTCOME_RECV_TIMEOUT) {
        /* An OWNER-child parking on its own Domain — the arms whose absence
         * made a park fall through to the DONE path below, turning a suspension
         * into a completion that returned the child's zero-initialised result.
         * JOIN re-dispatches at the same DOMAIN_JOIN to drain again;
         * AWAIT re-runs its opcode, now that the resolving grandchild's
         * completion (which wakes us) has fulfilled the future; RECV_TIMEOUT is
         * the same wait BOUNDED (`with Domain(50ms)`, or a select carrying a
         * timeout).
         *
         * The park is what slice 1's JOIN PIN exists for: a nursery child's
         * only reference is the ready queue's, and BLOCK_RECEIVE drops it — so
         * before velo_nursery_init took one, this very park freed the task.
         *
         * THE TIER IS CHECKED HERE, not argued from a distance. Every mailbox
         * park needs one, and a LIGHT child has none: the park drops its last
         * reference and frees it mid-run. The reasoning that "only a task which
         * opened a Domain can reach these outcomes" was WRONG once already — a
         * case-less `select` reached VM_OUTCOME_AWAIT with no future involved
         * (fixed in the parser, and the measured symptom was exactly this
         * free-at-park) — so the invariant is tested at the park it protects,
         * where a future widening of `select`, a channel, or a new outcome
         * cannot quietly get past it. */
        if (velo_task_mailbox_of(self) == NULL) {
            return lang_vm_child_no_mailbox(self, ch);
        }
        if (outcome == VM_OUTCOME_RECV_TIMEOUT) {
            return lang_vm_child_parked(
                self, ch, velo_task_receive_timeout(self, sleep_ms),
                "the mailbox with a deadline");
        }
        VELO_TASK_BLOCK_RECEIVE(self);
    }
    if (ch->vm.nscopes > 0 || vm_fchain_owed(&ch->vm)) {
        /* Left a `with Domain()` without reaching DOMAIN_JOIN — a fault bail
         * out of the body, the same edge lang_vm_run_fn handles for the
         * top-level task. The grandchildren are live and borrow this child's
         * pools, so they must be cancelled and joined before anything is
         * released; the status latched in vm is a scalar and survives it. */
        return lang_vm_child_unwind(self, ch);
    }
    /* DONE: settle the future an `await` reads with the child's result, before
     * the pool the value may borrow from is freed. */
    return lang_vm_child_finish(ch);
}
