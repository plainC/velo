/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_scope.inc -- the scope stack (Domain scopes, deadlines, sync-call
 * polls) and vm_state_init.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* ------------------------------------------------------- the scope stack ---
 */

/* The INNERMOST open `with Domain()` scope, or NULL if none is open. Every
 * DOMAIN_* OPCODE means this scope — `spawn`, `d.cancel()` and the block's join
 * all name the block they stand in. The DEADLINE reads do NOT: they walk every
 * open scope (vm_scope_deadline takes the tightest, and an expiry cancels down
 * to whichever scope ran out), and neither does the cleanup walk. */
static vm_scope_t *
vm_scope_top(vm_state_t *vm)
{
    return vm->nscopes > 0 ? vm->scopes[vm->nscopes - 1] : NULL;
}

/* The TIGHTEST deadline over every open scope, or 0 if none is bounded — 0
 * already means "unbounded" at every read site, so the no-scope case still
 * needs no separate arm at any of the (many) of them.
 *
 * TIGHTEST ENCLOSING, not innermost, and the difference is not cosmetic. The
 * two rules diverge only when an inner block is bounded more loosely than an
 * outer one — including the ordinary case of an UNBOUNDED block nested in a
 * bounded one — and under "innermost" that nested block is an unconditional
 * escape hatch from the enclosing bound:
 *
 *     with Domain(200ms) as outer:
 *         with Domain() as inner:
 *             await <something taking 3s>      # innermost: runs the full 3s
 *
 * Measured at 3.010s: a block advertised as 200ms-bounded that can hang
 * outright. `with Domain(50ms)` has to mean what it says whatever the block
 * contains, which is how timeouts compose everywhere else. The innermost
 * reading was written first here and shipped nothing — a review measured this
 * before it landed. */
static uint64_t
vm_scope_deadline(vm_state_t *vm)
{
    if (vm->gen_floor > 0) {
        /* A generator frame's run acts for no task (as the
         * sub-VM per instance it replaced): no block bounds it. */
        return 0;
    }
    uint64_t tightest = 0;
    for (int i = 0; i < vm->nscopes; i++) {
        uint64_t deadline = vm->scopes[i]->deadline_ns;
        if (deadline != 0 && (tightest == 0 || deadline < tightest)) {
            tightest = deadline;
        }
    }
    return tightest;
}

/* A deadline has EXPIRED: cancel the children of every scope from the innermost
 * down to the one that ran out, and clear those deadlines, so the blocks keep
 * draining UNBOUNDED from here — a cancelled child still has to settle, and a
 * block does not outlive its children whatever the clock says.
 *
 * One function because every deadline check does exactly this (the await,
 * select, recv, join and chan-wait checks, and the sync-call resume poll).
 * Two inline copies keyed on different
 * scopes is the shape of this epic's worst defect class, and with a stack there
 * are now TWO facts to keep consistent rather than one: which deadline was
 * consulted, and which scopes that obliges you to cancel. Clearing is what
 * makes expiry fire ONCE per scope. */
static void
vm_scope_deadline_expire(vm_state_t *vm, int nframes)
{
    /* WHICH scope expired is the question the tightest-enclosing rule forces:
     * the deadline that ran out may belong to an ENCLOSING block, not the one
     * execution is standing in. Find the outermost expired scope and cancel
     * everything from the top down to it — an outer block's deadline running
     * out has to stop the work nested inside it too, or the bound means nothing
     * again. Clearing each is what makes expiry fire ONCE per scope; the blocks
     * then keep draining UNBOUNDED, because a cancelled child still has to
     * settle and a block never outlives its children whatever the clock says.
     */
    uint64_t now = velo_clock_now_ns();
    int outermost = -1;
    for (int i = 0; i < vm->nscopes; i++) {
        uint64_t deadline = vm->scopes[i]->deadline_ns;
        if (deadline != 0 && now >= deadline) {
            outermost = i;
            break;
        }
    }
    if (outermost < 0) {
        return;
    }
    for (int i = vm->nscopes - 1; i >= outermost; i--) {
        velo_nursery_expire(&vm->scopes[i]->nursery);
        vm->scopes[i]->deadline_ns = 0;
        /* a sync call made from this block's body is in flight,
         * so its implicit child (natively a real spawn) is cancelled with the
         * rest — the caller must fault at the call site, not let the callee
         * frames run on or report their own error. */
        if (nframes > vm->scopes[i]->open_depth) {
            vm->scopes[i]->cut = true;
        }
    }
}

/* The deadline that bounds a park made at frame depth @p nframes AS A SYNC
 * CALL'S CHILD: the tightest over the open blocks opened at a
 * SHALLOWER depth, 0 if none is bounded.
 *
 * The VM runs a sync call to a parking callee as frames of the CALLER's own
 * task, so a `sleep` (or an fd wait) in the callee would otherwise be an
 * "owner's own park", which a block's deadline deliberately never bounds.
 * Natively that call is an implicit spawn plus await under the block's
 * nursery, and the deadline CANCELS that child — the ruled semantics. Blocks
 * opened at the SAME depth stay excluded: a park in the frame that opened a
 * block is still that block's owner choosing to wait.
 *
 * Read at the two own-park sites, the only parks no deadline bounded before:
 * VELO_OP_SLEEP and the IO_WAIT park (vm_io_park_deadline). Every other park
 * (await/join/select/recv/send/extern) already honours vm_scope_deadline,
 * which is a superset of this one. */
static uint64_t
vm_sync_call_deadline(const vm_state_t *vm, int nframes)
{
    uint64_t tightest = 0;
    for (int i = 0; i < vm->nscopes; i++) {
        const vm_scope_t *scope = vm->scopes[i];
        if (scope->open_depth < nframes && scope->deadline_ns != 0 &&
            (tightest == 0 || scope->deadline_ns < tightest)) {
            tightest = scope->deadline_ns;
        }
    }
    return tightest;
}

/* Fire a DUE deadline over a sync call in flight at depth @p nframes:
 * if one of the blocks vm_sync_call_deadline reads has run
 * out, expire it now — the cancel-down every other park's expiry performs,
 * which also marks the cut (vm_scope_deadline_expire). Called ONLY on a
 * resume (the dispatch loop's entry), where the task has just come back
 * from a park the deadline may have cut short; a fault raised mid-run is
 * never re-labelled by the clock alone. */
static void
vm_sync_call_poll(vm_state_t *vm, int nframes)
{
    uint64_t deadline = vm_sync_call_deadline(vm, nframes);
    if (deadline != 0 && velo_clock_now_ns() >= deadline) {
        vm_scope_deadline_expire(vm, nframes);
    }
}

/* The index of the OUTERMOST block whose in-flight sync call has been CUT
 * by its expired deadline, or -1. Its call site is what the
 * caller reports.
 *
 * Outermost, because natively cancelling the outermost cut call's child
 * takes the whole subtree under it — every deeper call is that child's own
 * descendant — so the only fault anyone observes is that caller's await of
 * the broken future. A deeper block marked by the same expiry is part of
 * the cancelled subtree.
 *
 * Read at the dispatch loop's ENTRY (after vm_sync_call_poll — a resume from
 * any park or yield) and at `done:` (an expiry path that FAILS outright, the
 * recv/send/extern rule, is overridden: the cancelled callee raises nothing
 * the caller can see). Every expiry path either parks or fails, so a mark
 * never outlives the next of those two reads. */
static int
vm_sync_call_cut_scope(const vm_state_t *vm, int nframes)
{
    for (int i = 0; i < vm->nscopes; i++) {
        if (vm->scopes[i]->cut && vm->scopes[i]->open_depth < nframes) {
            return i;
        }
    }
    return -1;
}

/* A select `readable` arm's poll — SELECT_READABLE[_TLS]'s one
 * body. The readiness decision itself is the shared runtime's
 * (velo_lang_socket_select_ready / velo_tlslang_select_ready), the SAME call
 * the C backend's emitted select makes, so the two cannot disagree about what
 * "readable" means. True = the arm fires; false = not yet, and the fd is
 * recorded for SELECT_WAIT's park. */
static bool
vm_select_readable(vm_state_t *vm, velo_lang_value_t h, bool tls)
{
    int fd = -1;
    bool ready = tls ? velo_tlslang_select_ready(
                           (const velo_tls_conn_t *)h.as.handle, &fd)
                     : velo_lang_socket_select_ready(h.as.sock, &fd);
    if (ready) {
        vm->select_io_pending = false;
        vm->select_recv_future = NULL;
        vm->select_deadline_ns = 0; /* select resolved */
        return true;
    }
    vm->select_io_pending = true;
    vm->select_io_fd = fd;
    return false;
}

/* Drain @p owner's mailbox on behalf of EVERY open scope, innermost first, and
 * report whether any of them is still waiting on a child.
 *
 * Every scope, not just the innermost, because they SHARE one mailbox: a
 * scope's drain credits its own completions and hands each sibling's envelope
 * to that sibling's pending queue, so a scope that is never drained never
 * collects what was handed to it and its `outstanding` stays stuck above zero.
 * All three callers (the two wake-time drains and the cleanup join) need
 * exactly this, which is why it is one function — two of them only want the
 * side effect, and the third wants the answer too.
 *
 * THE ORDER IS LOAD-BEARING, not stylistic. The FIRST drain empties the whole
 * ring, handing every foreign envelope to its owning scope's pending queue, so
 * each hand-off necessarily lands in a scope this loop has not reached yet and
 * is collected in the SAME pass. Reverse it — or drain only some scopes — and a
 * completion can sit uncredited in a pending queue with no wake left to collect
 * it, since the wake fired when the message was delivered.
 *
 * The per-scope guard is on a USABLE nursery, not merely a live one: a failed
 * velo_nursery_init leaves owner_id <= 0 while spawn still queues and COUNTS
 * children, which then carry report_to = 0 and never report — so draining it
 * could never reach 0 and a caller that waits on the answer would park forever.
 */
static bool
vm_scopes_drain_all(vm_state_t *vm, velo_task_header_t *owner)
{
    bool waiting = false;
    for (int i = vm->nscopes - 1; i >= 0; i--) {
        velo_nursery_t *nursery = &vm->scopes[i]->nursery;
        if (velo_nursery_owner_id(nursery) > 0 &&
            velo_nursery_drain(nursery, owner, NULL, NULL) > 0) {
            waiting = true;
        }
    }
    return waiting;
}

/* Open a new innermost scope, growing the pointer array if needed. The scope is
 * returned ZEROED but NOT nursery-initialised — the caller does that, because
 * only it can decide what an unusable nursery means (and unwind this push).
 * NULL on OOM or past the depth ceiling. */
static vm_scope_t *
vm_scope_push(vm_state_t *vm)
{
    /* The ceiling is load-bearing, not decorative. Lexical nesting is static
     * and shallow, but a CALLED helper that opens a Domain shares this
     * vm_state, so recursion through one grows this stack without bound — the
     * same reason VELO_VM_MAX_FRAMES exists, and far tighter because each scope
     * owns a nursery (and a mailbox's worth of children) rather than a frame.
     * `nscopes < 0` cannot happen (it only ever counts pushes and pops); that
     * term is for the static analyzer, which otherwise reads every
     * `i < vm->nscopes` loop that runs zero times (the resume
     * check walks the stack on EVERY entry) as "nscopes may be negative" and
     * reports the store below as an out-of-bounds write. */
    if (vm->nscopes < 0 || vm->nscopes >= VELO_VM_MAX_DOMAIN_DEPTH) {
        return NULL;
    }
    if (vm->nscopes == vm->scopes_cap) {
        int newcap = vm->scopes_cap == 0 ? 4 : vm->scopes_cap * 2;
        vm_scope_t **grown = (vm_scope_t **)realloc(
            (void *)vm->scopes, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            return NULL;
        }
        vm->scopes = grown;
        vm->scopes_cap = newcap;
    }
    vm_scope_t *scope = (vm_scope_t *)calloc(1, sizeof(*scope));
    if (scope == NULL) {
        return NULL;
    }
    vm->scopes[vm->nscopes++] = scope;
    return scope;
}

/* Close the innermost scope: fini its nursery and free it. The caller must have
 * JOINED (or abandoned) its children first — fini neither joins nor cancels. */
static void
vm_scope_pop(vm_state_t *vm)
{
    vm_scope_t *scope = vm_scope_top(vm);
    if (scope == NULL) {
        return;
    }
    velo_nursery_fini(&scope->nursery);
    free(scope);
    vm->nscopes--;
}

/* Macro system S3's FUEL (docs/macros-design.md DEC-MACRO-7 point 1): a
 * per-INVOCATION VM-instruction budget, decremented once per dispatched
 * instruction REGARDLESS OF WHICH vm_state_t owns the current dispatch loop
 * (vm_run_until_suspend reads/writes this, not a per-instance field) —
 * deliberately THREAD-LOCAL rather than per-vm_state_t, because a macro
 * body's own execution routinely spins up a NESTED vm_state_t on the SAME
 * thread (a struct's __str__/__hash__/__eq__ dunder sub-VM --
 * vm_call_dunder/vm_render_struct; a generator pull runs NESTED on the same
 * vm_state, gen_run -- none of which has any linkage back to the invoking
 * vm_state_t). A per-instance field
 * would reset to -1 in every one of those, so a macro body could escape its
 * own fuel budget entirely by looping inside a nested dunder or generator —
 * review-caught before this shipped: a generator with a non-terminating body
 * and a struct's non-terminating `__str__`, both pulled from a macro's own
 * code, hung the compiler indefinitely with per-instance fuel. Sharing ONE
 * counter across every nested dispatch loop closes this by construction: no
 * site that spins up a sub-VM needs to know about fuel at all. Negative =
 * disabled (every context but a macro run) — the default, so ordinary
 * VM/engine execution on this thread pays one always-true branch and
 * nothing else. velo_lang_macro_run sets it for the DURATION of one
 * invocation and restores the SAVED value on every exit path (success,
 * failure, or a nested invocation returning) — not just resets to -1 — so a
 * procedural macro's own body invoking another macro nests two independent
 * per-invocation budgets correctly instead of one clobbering the other. */
static _Thread_local int64_t g_velo_macro_fuel = -1;
/* The budget velo_lang_macro_run started the CURRENT invocation with (for
 * the exhaustion diagnostic only — g_velo_macro_fuel itself counts down to
 * 0, so by the time it fires there is nothing left to report the original
 * number from). Saved/restored in lockstep with g_velo_macro_fuel. */
static _Thread_local int64_t g_velo_macro_fuel_initial = -1;

/* THE FREE SLOTS EVERY DISPATCH STEP HAS above the frame's operand span,
 * the ONE number both dispatchers' breach checks read: the largest
 * net push of one arm with no compensating pop (CHAN_FOR_NEXT's delivered
 * edge over a cell-kinded channel -- the two-slot value, then the bool flag
 * (3); DUP2 and every two-slot push are 2; the rest 1), kept as a margin
 * above the walked depth for an arm's transient slots. */
#define VM_STACK_HEADROOM 3

/* THE FRAME RESERVATION: the operand slots a frame of @p ch may occupy above
 * its stack_base -- the body's walked depth, then a landing's above the
 * span a park or a fault left (at most the body's plus an arm's headroom),
 * each with the headroom margin. Reserved once, when the frame is entered
 * (vm_state_init's entry frame, a CALL / CALL_VALUE / CALL_METHOD, a
 * generator resume): no instruction in the body grows the operand stack, so
 * an out-of-memory is raised at the call, already a fault position, and
 * never at a statement the checker counts as unable to fault
 * (fault_plan.h). The callee's result push is the caller's own depth, and
 * the capacity only grows. */
static int
vm_frame_need(const velo_chunk_t *ch)
{
    return (int)ch->max_depth + (int)ch->landing_depth + 2 * VM_STACK_HEADROOM;
}

/* A frame's operand span reached past what its entry reserved: the walked
 * depth undercounts an arm (a compiler / walker defect). Every build
 * ABORTS here: growing the stack could fail at a statement the checker
 * counts as unable to fault, and pushing on would overflow it. */
static void
vm_depth_breach(const velo_chunk_t *ch, size_t pc, int span)
{
    velo_text_printf(
        stderr,
        "velo: internal: an operand span of %d slots at pc %zu outgrew "
        "its frame's reserved depth (%u + %u landing, +%d headroom)\n",
        span, pc, ch->max_depth, ch->landing_depth, 2 * VM_STACK_HEADROOM);
    abort();
}

/* Set up @p vm to run @p entry, with @p program (may be NULL) as the CALL
 * table. Allocates the entry frame's locals and reserves its operand depth
 * (vm_frame_need). */
static velo_error_code_t
vm_state_init(vm_state_t *vm, const velo_lang_program_t *program,
              const velo_chunk_t *entry)
{
    memset(vm, 0, sizeof(*vm));
    vm->program = program;
    vm->compile_time = program != NULL && program->compile_time;
    /* The task's static return-type kind (+ full type), baked into the chunk at
     * compile time, so the result boundary reads the type out-of-line, not the
     * runtime tag (de-box Phase 4). Always recorded. */
    vm->entry_ret_kind = entry->ret_kind;
    vm->entry_ret_type = entry->ret_type;
    vm->coop = (velo_coop_tick_t)VELO_COOP_TICK_INIT;
    vm->result = velo_lang_cell_none();
    vm->status = VELO_SUCCESS;
    velo_arena_init(&vm->locals_arena, 0);
    if (vm->compile_time) {
        /* frames' locals count against the compile-time budget */
        velo_arena_set_counted(&vm->locals_arena);
    }
    /* a str handed to C closes the tail ending it in any of the task's pools
     * (velo_lang_string_cstr), the long-lived ones included */
    vm->string_pool.tail_peer = &vm->ll_string_pool;
    vm->ll_string_pool.tail_peer = &vm->ll_frame_pool;
    int cap0 = vm_frame_need(entry);
    if (cap0 < VELO_VM_STACK_INIT) {
        cap0 = VELO_VM_STACK_INIT;
    }
    vm->stack = velo_memory_budget_malloc((size_t)cap0 * sizeof(*vm->stack));
    vm->stack_cap = cap0;
#ifndef NDEBUG
    vm->stamps = velo_memory_budget_calloc((size_t)cap0, 1);
    bool stamps_ok = vm->stamps != NULL;
#else
    bool stamps_ok = true;
#endif
    vm->frames =
        velo_memory_budget_malloc(VELO_VM_FRAMES_INIT * sizeof(*vm->frames));
    vm->frames_cap = VELO_VM_FRAMES_INIT;
    velo_arena_mark_t mark;
    int64_t *locals = (vm->stack != NULL && vm->frames != NULL && stamps_ok)
                          ? frame_locals_alloc(vm, entry, &mark)
                          : NULL;
    if (locals == NULL) {
        /* Self-clean so callers that just free() the container don't leak. */
        velo_memory_budget_free(vm->stack);
        vm->stack = NULL;
        velo_memory_budget_free(vm->stamps);
        vm->stamps = NULL;
        velo_memory_budget_free(vm->frames);
        vm->frames = NULL;
        velo_arena_fini(&vm->locals_arena);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    vm->frames[vm->nframes++] = (vm_frame_t){.chunk = entry,
                                             .pc = 0,
                                             .locals = locals,
                                             .locals_mark = mark,
                                             .stack_base = 0};
    vm_frame_ll_entered(vm, vm->nframes, entry, true);
    return VELO_SUCCESS;
}
