/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_async.inc -- the task runtime: SLEEP, SET_PRIORITY, COOP_TICK, spawn
 * (SPAWN, SPAWN_MODULE), AWAIT, select and the Domain/nursery scope arms.
 *
 * THE SLOTS: a future is a pointer slot; a band / duration
 * / timeout its int slot. SPAWN copies the callee's parameter SLOTS verbatim
 * into the child's first locals (a CALL's move, then the per-parameter
 * snapshot over each slot by its static type); an awaited / selected result
 * is a VALUE out of the future, pushed at the site's kind (AWAIT's arg, the
 * compiler's row for SELECT_TRY: the child-result crossing is a value view,
 * DEC-72-S4-10).
 *
 * A TEXTUAL FRAGMENT of vm_run_until_suspend's dispatch switch (vm.c), not a
 * header: it is #included INSIDE that function, so every case below reads and
 * writes the function's own locals (stack, sp, pc, locals, chunk, frames, rc,
 * msg, ...) and jumps to its labels (done, frame_return, dispatch). It is
 * not self-contained and must not be included anywhere else. `VM_OP(NAME)` is
 * `case VELO_OP_NAME:` and `VM_NEXT` is the dispatch switch's own `break` --
 * vm.c defines both, and any bare `break` left in a fragment belongs to an
 * INNER loop or switch (the case order is free, opcode NUMBERS
 * come from include/velo/lang/vm_ops.spec).
 *
 * Fragments are grouped by the RUNTIME LIBRARY their arms call, not by spec
 * family; vm.c's dispatch-switch comment carries the full map.
 * A fragment sharing a stem with a spec family (vm_ops_<x>.spec) does NOT
 * hold that family's opcodes.
 * Not clang-formatted (.clang-format-ignore); it is
 * compiled -- and clang-tidy'd -- through vm.c's translation unit.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

        VM_OP(SPAWN_MODULE) {
            VM_COMPILE_TIME_REFUSE("a coroutine '@extern' spawn");
            /* Spawn a coroutine `@extern` as a native module task under the
             * current Domain's nursery: pack the top argc operand-stack values
             * into a velo_module_arg_t vector by the binding's param kinds,
             * then velo_module_spawn_v. A coroutine is fire-and-serve -> push
             * None. */
            int ci = VELO_EXTERN_INDEX(in->arg);
            int argc = VELO_EXTERN_ARGC(in->arg);
            if (program == NULL || (size_t)ci >= program->ncoros ||
                vm->nscopes == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "spawn: no coroutine binding %d",
                         ci);
                goto done;
            }
            const velo_lang_coro_desc_t *coro = &program->coros[ci];
            sp -= argc;
            velo_module_arg_t argv[16]; /* VELO_EXTERN_MAX_PARAMS */
            for (int i = 0; i < argc; i++) {
                /* one bare slot each: a chan its pointer, a float its bits,
                 * a bool 0/1, an int itself -- the module ABI's own slot
                 * codec, which is the stack's; a str is handed over as its
                 * bytes (an empty C string for None) */
                int64_t slot = stack[sp + i];
                uint8_t k = coro->param_kinds[i];
                argv[i].kind = (velo_module_arg_kind_t)k;
                if (k == VELO_MODULE_ARG_STR) {
                    const struct velo_lang_string *ss = VM_SLOT_STR(slot);
                    const char *cs =
                        ss != NULL
                            ? velo_lang_string_cstr(&root->string_pool, ss)
                            : "";
                    argv[i].slot = (int64_t)(intptr_t)(cs != NULL ? cs : "");
                } else {
                    argv[i].slot = slot;
                }
            }
            if (velo_module_spawn_v(&vm_scope_top(vm)->nursery, coro->module,
                                    coro->task, argv, (size_t)argc) != 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "spawn: module '%s' task '%s' failed", coro->module,
                         coro->task);
                goto done;
            }
            VM_PUSH_NONE();
            VM_NEXT;
        }
        VM_OP(SET_PRIORITY) {
            /* The RUNNING task re-bands ITSELF — the one moment besides
             * set-before-queue that velo_task_set_priority's contract allows,
             * because `priority` shares a non-atomic 32-bit word with state
             * the runtime writes while the task is live. The new band is read
             * when this task is next QUEUED, so it takes effect at its next
             * yield or wake, not mid-slice.
             *
             * `owner` is this task's own header (set for the entry task and
             * for every spawned child). It is NULL in a nested sub-VM — a
             * generator body, a dunder, or the engine-free leaf-chunk path of
             * velo_lang_vm_exec.
             *
             * THIS ARM IS REACHABLE, and the checker's refusal does not close
             * it: that refusal is SYNTACTIC (this body is a generator / a
             * dunder), while a helper called FROM one is neither, so
             * `task h(): set_priority(...)` invoked inside a generator arrives
             * here with no owner. A runtime error is the right answer — there
             * genuinely is no task to re-band at that point — and both shapes
             * decline natively, so no backend silently disagrees. */
            int64_t band = VM_POP_INT();
            if (vm_task_owner(vm) == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "set_priority() has no task here");
                goto done;
            }
            velo_task_set_priority(&vm->owner->base,
                                   (velo_task_priority_t)band);
            VM_NEXT;
        }
        VM_OP(SLEEP) {
            VM_COMPILE_TIME_REFUSE("'sleep'");
            int64_t d = VM_POP_INT();
            if (d < 0 || d > (int64_t)UINT32_MAX) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SLEEP_RANGE);
                goto done;
            }
            *out_sleep_ms = (uint32_t)d;
            /* a sleep inside a SYNC CALL made from a bounded
             * block's body is natively a CHILD's park, so the block's deadline
             * cuts it short. Wake no later than the deadline (rounded UP, so
             * the wake lands at or past it); the resume's cut check at the top
             * of this function then faults the caller at the call site. A
             * sleep that ends first resumes normally. */
            uint64_t cut_ns = vm_sync_call_deadline(vm, nframes);
            if (cut_ns != 0) {
                uint32_t cut_ms = io_deadline_remaining_ms(cut_ns);
                if (cut_ms < *out_sleep_ms) {
                    *out_sleep_ms = cut_ms;
                }
            }
            /* Save the resume point; everything else already lives in vm. */
            frames[nframes - 1].pc = pc;
            vm->sp = sp;
            vm->nframes = nframes;
            return VM_OUTCOME_SLEEP;
        }
        VM_OP(COOP_TICK)
            /* A cooperative loop's back-edge. Charge one tick; when the slice
             * is spent (velo/lang/coop_tick.h, the rule the C backend's
             * back-edge calls too), save the resume point (pc already points
             * at the loop's JUMP) and yield — the operand stack (incl. any
             * [iterable, idx] pair) is heap-resident, so resume re-enters the
             * loop at the same iteration. Otherwise fall through to the JUMP. */
            if (velo_coop_tick(&vm->coop)) {
                frames[nframes - 1].pc = pc;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_YIELD;
            }
            VM_NEXT;
        VM_OP(DOMAIN_OPEN) {
            if (vm_task_owner(vm) == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "Domain is only supported when run on the engine");
                goto done;
            }
            /* NO NESTED-DOMAIN GATE. A `with Domain()` inside another opens a
             * second scope on this task's stack; the core drain tells their
             * children apart by sender, and every DOMAIN_* op
             * below addresses the INNERMOST via vm_scope_top(). */
            /* A Domain owner parks its join on a mailbox, so it must be
             * MESSAGING tier — and a SPAWNED child is born LIGHT, because most
             * children never open a Domain and the ring is kilobytes
             * (VELO_CONFIG_MBOX_CAPACITY pointers). Promote HERE, where the
             * capability is first needed: idempotent, so the top-level task
             * (messaging from birth) passes straight through, and no analysis
             * of "which chunks might open a Domain" has to be right. That
             * matters — a chunk-local answer would be WRONG, since a
             * synchronous CALL shares the caller's vm_state, so a called
             * helper's Domain opens on the CALLER's task; and getting it wrong
             * is a HANG (a light owner's drain returns `outstanding` without
             * draining), not a decline. */
            if (!velo_task_promote_messaging(vm->owner)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                snprintf(msg, sizeof(msg),
                         "cannot open a Domain: out of memory allocating the "
                         "owner's mailbox");
                goto done;
            }
            /* `with Domain(50ms)`: the compiler pushed the duration when the
             * block declares one (the has-deadline bit, VELO_DOMAIN_ARG), so
             * take it into an ABSOLUTE deadline here — at OPEN, not at JOIN,
             * so the clock starts when the block does and the children's own
             * runtime counts against it. Bit clear is an unbounded Domain
             * (deadline 0). `arg` may ALSO carry the isolate bit
             * — an INDEPENDENT bit, checked below by its own macro, not
             * by "arg != 0": a `Domain(isolate=True)` with no deadline sets
             * only that bit, and testing `arg != 0` here would misread it as
             * "has a deadline" and pop a value the compiler never pushed.
             *
             * FIRST, before anything is built: its only failure is a bad
             * duration, and taking it here means that error cannot leave a
             * half-opened scope behind to unwind. (Sequential Domains are
             * independent for free now — each open gets its OWN zeroed scope,
             * where otherwise an explicit else-branch would clear a shared
             * field.) */
            int64_t memory = 0;
            if (VELO_DOMAIN_HAS_MEMORY(in->arg)) {
                memory = VM_POP_INT();
            }
            int64_t session_id = 0;
            if (VELO_DOMAIN_HAS_SESSION(in->arg)) {
                session_id = VM_POP_INT();
            }
            uint64_t deadline_ns = 0;
            if (VELO_DOMAIN_HAS_DEADLINE(in->arg)) {
                int64_t dms = VM_POP_INT();
                if (dms <= 0 || dms > (int64_t)UINT32_MAX) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE);
                    goto done;
                }
                deadline_ns = velo_clock_now_ns() + (uint64_t)dms * 1000000ULL;
            }
            vm_scope_t *opened = vm_scope_push(vm);
            if (opened == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "cannot open a Domain: more than %d are already open "
                         "in this task (or out of memory)",
                         VELO_VM_MAX_DOMAIN_DEPTH);
                goto done;
            }
            velo_nursery_init(&opened->nursery, &vm->owner->base);
            /* An UNUSABLE nursery (owner registration failed) must not become a
             * live Domain. velo_nursery_init leaves owner_id <= 0 and takes NO
             * JOIN PIN in that case, yet spawn would still queue and COUNT
             * children — which carry report_to = 0 and can never report. The
             * body's DOMAIN_JOIN would then park forever: a hang for the
             * top-level task, and for an owner-child a park with no pin, which
             * drops its last reference and frees it while its grandchildren
             * still hold its pools. Fail HERE, before any child exists, so
             * there is nothing to strand; lang_vm_cleanup_join's matching guard
             * is then the belt rather than the only line of defence. */
            if (velo_nursery_owner_id(&opened->nursery) <= 0) {
                vm_scope_pop(vm); /* finis the nursery and frees the scope */
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "cannot open a Domain: the task registry is full, so "
                         "children could not report home");
                goto done;
            }
            opened->deadline_ns = deadline_ns;
            opened->open_depth = nframes;
            /* Set the containment mode right after velo_nursery_init, the
             * ONE writer of the field: never before the
             * owner-id success check above, since a rejected scope's nursery
             * is already gone (vm_scope_pop finis it) by the time this would
             * run. Unconditional — velo_nursery_init already zeroes it to
             * false, so this is a no-op for the (overwhelmingly common)
             * non-isolated case, and it keeps this call site the one place
             * that ever pokes it, matching the native emitter's post-init
             * setter call. */
            velo_nursery_set_isolate(&opened->nursery,
                                     VELO_DOMAIN_IS_ISOLATE(in->arg));
            /* From here the owner's counted storage, and every child spawned
             * into the scope, charge the budget; its close (vm_scope_pop's
             * fini) gives the owner back the one it had. */
            if (!velo_nursery_set_memory_budget(&opened->nursery, memory)) {
                vm_scope_pop(vm); /* nothing was installed */
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            /* `session=`: bound to the owner until the scope's close
             * (vm_scope_pop's fini puts the old binding back). */
            if (VELO_DOMAIN_HAS_SESSION(in->arg)) {
                velo_oslang_bind_t b =
                    velo_oslang_domain_bind(&opened->nursery, session_id);
                if (b != VELO_OSLANG_BIND_OK) {
                    vm_scope_pop(vm);
                    rc = b == VELO_OSLANG_BIND_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                   : VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  b == VELO_OSLANG_BIND_OOM
                                      ? VELO_LANG_FAULT_OOM
                                      : VELO_LANG_FAULT_DOMAIN_SESSION_CLOSED);
                    goto done;
                }
            }
            VM_NEXT;
        }
        VM_OP(SPAWN) {
            VM_COMPILE_TIME_REFUSE("'spawn'");
            /* Same desync assert as DOMAIN_CANCEL/JOIN below: the compiler
             * refuses `spawn` outside a Domain, so a NULL top means the scope
             * stack does not match the emitted opcodes. (SPAWN_MODULE takes
             * the same condition as a live error arm, because its guard is
             * shared with two other malformed-binding checks.) */
            assert(vm_scope_top(vm) != NULL &&
                   "SPAWN with no open scope: the scope stack has desynced "
                   "from the emitted joins");
            /* The operand packs the callee index with the "a band was pushed"
             * flag (VELO_SPAWN_ARG) — mask before indexing. */
            const velo_lang_function_t *callee =
                &program->functions[VELO_SPAWN_FN(in->arg)];
            int argc = callee->arity;
            /* PRE-FLIGHT the child-registry slot, before anything is built.
             * velo__nursery_spawn reserves too (and reports failure now), but
             * it takes ownership on rejection and frees the child with a plain
             * free() — which cannot fini a lang child's vm_state, so a
             * rejection discovered down there leaks ~67 KB of child VM. That is
             * UNBOUNDED: the error below is catchable, so a catch-and-retry
             * loop leaks it per attempt.
             *
             * Reserving here is idempotent and makes the whole question moot —
             * no child, no argument copies, no region. The later check stays as
             * the authority for what a reserve cannot see (a full task
             * registry, an unbound thread). */
            if (!velo_nursery_reserve(&vm_scope_top(vm)->nursery)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SPAWN_RESERVE_OOM);
                goto done;
            }
            lang_vm_child_t *ch = calloc(1, sizeof(*ch));
            if (ch == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            /* WHICH child, if it faults: its name and the line of
             * this spawn, read by lang_vm_child_finish for the join's note
             * and carried in its failed future. The compiler records a row
             * for every SPAWN it emits; a chunk without one is refused, since
             * the row also says which arguments are only borrowed. */
            ch->site = velo_chunk_spawn_site(chunk, (size_t)(pc - 1));
            assert(ch->site != NULL);
            if (ch->site == NULL) {
                free(ch);
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "spawn: no spawn-site row");
                goto done;
            }
            /* A borrowing site is pinned (placement's `arg-borrow`): the
             * spawner's pool is owner-thread only. */
            assert(!(VELO_SPAWN_IS_REMOTE(in->arg) &&
                     ch->site->borrow_mask != 0));
            if (vm_state_init(&ch->vm, program, &callee->chunk) !=
                VELO_SUCCESS) {
                free(ch);
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            if (callee->chunk.is_generator) {
                ch->gen_acc = velo_lang_list_new(
                    &ch->vm.pool, 0, callee->chunk.gen_elem_kind);
                if (ch->gen_acc == NULL) {
                    vm_state_fini(&ch->vm);
                    free(ch);
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                ch->gen_trace_decl = callee->chunk.gen_trace_name;
            }
            /* Bind the args (on top of our operand stack) into the child's
             * first locals, exactly like a CALL: the parameter SLOTS verbatim
             * (and their lane stamps). */
            int nslots = (int)callee->chunk.param_slots;
            sp -= nslots;
            memcpy(ch->vm.frames[0].locals, &stack[sp],
                   (size_t)nslots * sizeof(int64_t));
#ifndef NDEBUG
            if (stamps != NULL) {
                memcpy(frame_lstamps(&callee->chunk, ch->vm.frames[0].locals),
                       &stamps[sp], (size_t)nslots);
            }
#endif
            /* A `priority <expr>` band sits directly UNDER the arguments (the
             * compiler pushes it first), so it pops once they are bound.
             * VELO_LANG_META_PRIORITY_NONE means the spawn site named no
             * band and the callee's `@priority`, recorded in its info,
             * stands — a dedicated sentinel, never -1: bands are SIGNED
             * (types.h) and -1 is UTILITY, so the old `>= 0` guard silently
             * DROPPED every above-NORMAL override (measured: a
             * TaskPriority.HIGH spawn override ignored on the VM while the
             * native side honored it — a backend ORDER divergence). */
            int spawn_band = VELO_LANG_META_PRIORITY_NONE;
            if (VELO_SPAWN_HAS_PRIORITY(in->arg)) {
                spawn_band = (int)VM_POP_INT();
            }
            /* SNAPSHOT AT SPAWN: deep-copy each MUTABLE-COMPOUND by-reference
             * arg (list/tuple, struct/sum/protocol, dict, set, and
             * an Array/Tensor that is not a pfor buffer) into the
             * CHILD's
             * pools by its static param type, so the child owns a private copy
             * taken NOW — a later parent mutation of the arg stays private
             * (call-by-value) and cannot race the child (the copy
             * happens-before velo__nursery_spawn publishes the child). SHARE
             * the rest, exactly as before: a scalar (by value), an immutable
             * str/range, and an un-copyable func handle (lang_value_
             * deepcopy REJECTS those — the parent is blocked on the Domain
             * and outlives the child, so the borrow is safe, the same
             * rationale native uses to share a str/channel arg). A SOCKET IS
             * NOT merely shared: its
             * pool-array slot MOVES from the parent's socket_pool into the
             * child's own, in the arm below — sharing it left nothing to
             * close a moved fd when a CONTAINED fault skips the child's own
             * `close(c)` statement, since the child's vm_state_fini only
             * ever frees the CHILD's own pool. See that arm's own comment.
             * A FILE IS MOVED THE SAME WAY: the arm below the
             * Socket one moves its pool-array slot into the child's own
             * file_pool through velo_lang_file_pool_move — the helper
             * native already emitted for CT_FILE beside the socket one —
             * so a child that returns (or faults) without closing its moved
             * File closes it at ITS exit on both backends; before, the VM
             * kept the fd in the PARENT's pool until the parent finished
             * (MEASURED: /proc/self/fd count 6 -> 7 across the child's
             * exit on the VM, 6 -> 6 natively). This SNAPSHOT SET plus the
             * two moves is exactly native's param_arg_copy_kind (str is
             * ARG_COPY_NONE there too), which keeps the two backends
             * observationally identical for every case that IS pinned.
             * Every param type is recorded. lang_cow_value
             * owns the seen-map + set-ops hook + OOM, exactly as the result
             * copy. */
            for (int i = 0; i < argc; i++) {
                const velo_lang_type_t *pt =
                    (size_t)i < callee->chunk.nparam_types
                        ? callee->chunk.param_types[i]
                        : NULL;
                velo_lang_value_kind_t sk =
                    pt != NULL ? cow_value_kind(pt->kind) : VELO_LANG_NONE;
                /* WHETHER this argument is shared, moved or
                 * copied is the crossing table's cell (crossing.c: E1, or
                 * E8 for a parallel-for child's Array buffer), the one the
                 * checker's mark_moved_spawn_args and the native gate read
                 * too; the value kind @c sk only picks the MECHANISM arm
                 * below. The param type is recorded. */
                assert(pt != NULL && "an unrecorded spawn parameter type");
                velo_lang_crossing_t xc = velo_lang_crossing(
                    VELO_SPAWN_IS_PFOR(in->arg) &&
                            velo_lang_cross_pfor_shares(pt)
                        ? VELO_LANG_CROSS_PFOR_BUFFER
                        : VELO_LANG_CROSS_SPAWN_ARG,
                    velo_lang_cross_row_of(pt->kind));
                if (xc.mode == VELO_LANG_CROSS_MODE_SHARE ||
                    xc.mode == VELO_LANG_CROSS_MODE_BORROW ||
                    xc.mode == VELO_LANG_CROSS_MODE_REFUSE) {
                    continue; /* scalar / str / range / handle / pfor buffer */
                }
                if (xc.mode == VELO_LANG_CROSS_MODE_COPY &&
                    sk == VELO_LANG_ARRAY) {
                    /* An `Array`/`Tensor` argument (
                     * crossing fence lifted): snapshotted like every other
                     * by-reference argument — EXCEPT a parallel-for child's
                     * shared result buffer, which crosses by pointer on
                     * purpose (the cell the
                     * crossing lookup above already turned into a share).
                     * The exception is keyed on
                     * the SPAWN's own pfor marker, carried in the opcode
                     * (VELO_SPAWN_IS_PFOR), which is the same thing the
                     * checker's array_fence exception keys on — never on "the
                     * argument is an Array", which would share every one.
                     *
                     * Copied DIRECTLY rather than through lang_cow_value: that
                     * helper's ARRAY arm answers "share" for the pfor COW
                     * sites, and it is the right answer there. Two questions,
                     * two answers; this is the hand-off, that is the
                     * mutation. */
                    int64_t *slot =
                        &ch->vm.frames[0].locals[velo_chunk_param_local(
                            &callee->chunk, (size_t)i)];
                    struct velo_lang_array *priv = velo_lang_array_copy(
                        &ch->vm.array_pool,
                        VM_SLOT_PTR(struct velo_lang_array, *slot));
                    if (priv == NULL) {
                        vm_state_fini(&ch->vm);
                        free(ch);
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    *slot = VM_PTR_SLOT(priv);
                    continue;
                }
                if (xc.mode == VELO_LANG_CROSS_MODE_MOVE &&
                    sk == VELO_LANG_SOCKET) {
                    /* (MOVED, not shared):
                     * the checker's mark_moved_spawn_args has
                     * already proved the PARENT never reads this binding
                     * again, so the parent's own socket_pool must stop
                     * owning the fd too — otherwise, under a contained
                     * fault, nothing ever closes it: the child's own
                     * `close(c)` statement is skipped (the task faults
                     * straight to its terminate), the child's own
                     * vm_state_fini only frees the CHILD's pool (never the
                     * parent's), and the fd stays open in the PARENT's pool
                     * until the parent itself terminates — for `serve`'s
                     * accept loop under the default `max_conns=0`, that is
                     * never: a leaked fd and a peer parked in `sock_read`
                     * forever. velo_lang_socket_spawn_move (socket.h) is the
                     * SAME helper native emits beside its own spawn-arg
                     * packing for CT_SOCKET (codegen_async_spawn.c's
                     * emit_native_spawn_arg) — one helper, both backends.
                     * On OOM growing the CHILD pool's array, pool_move
                     * leaves BOTH pools untouched (same posture as
                     * lang_cow_value's own OOM below), so the handle simply
                     * stays in the parent's pool rather than being left
                     * owned by neither. A None slot (Socket params are
                     * never optional today, but nothing enforces that here)
                     * has no object to move. */
                    struct velo_lang_socket *msock = VM_SLOT_PTR(
                        struct velo_lang_socket,
                        ch->vm.frames[0].locals[velo_chunk_param_local(
                            &callee->chunk, (size_t)i)]);
                    /* A BORROWED field argument (DEC-1573-1 (b)) stays in
                     * this pool: the child shares it until the Domain's
                     * join, pinned to this scheduler. */
                    if (msock != NULL &&
                        (ch->site->borrow_mask & (UINT32_C(1) << i)) == 0) {
                        if (!velo_lang_socket_spawn_move(&vm->socket_pool,
                                                         &ch->vm.socket_pool,
                                                         msock)) {
                            vm_state_fini(&ch->vm);
                            free(ch);
                            rc = VELO_ERROR_OUT_OF_MEMORY;
                            goto done;
                        }
                        assert(!vm_debug_socket_pool_contains(&vm->socket_pool,
                                                              msock) &&
                               "moved socket still reachable through the "
                               "parent's own pool");
                    }
                    continue;
                }
                if (xc.mode == VELO_LANG_CROSS_MODE_MOVE &&
                    sk == VELO_LANG_FILE) {
                    /* the File twin of the Socket arm above —
                     * the SAME reasoning (the checker's mark_moved_spawn_args
                     * marks a File argument moved exactly as a Socket one,
                     * so the parent never reads it again), the SAME helper
                     * native emits for CT_FILE (velo_lang_file_pool_move),
                     * the SAME OOM posture (both pools untouched on a failed
                     * grow) and the SAME debug check. Pinned by
                     * native_file_spawn_move_closes_at_child_exit and its
                     * contained-fault twin. */
                    struct velo_lang_file *mfile = VM_SLOT_PTR(
                        struct velo_lang_file,
                        ch->vm.frames[0].locals[velo_chunk_param_local(
                            &callee->chunk, (size_t)i)]);
                    if (mfile != NULL) {
                        if (!velo_lang_file_pool_move(&vm->file_pool,
                                                      &ch->vm.file_pool,
                                                      mfile)) {
                            vm_state_fini(&ch->vm);
                            free(ch);
                            rc = VELO_ERROR_OUT_OF_MEMORY;
                            goto done;
                        }
                        assert(!vm_debug_file_pool_contains(&vm->file_pool,
                                                            mfile) &&
                               "moved file still reachable through the "
                               "parent's own pool");
                    }
                    continue;
                }
                if (xc.mode != VELO_LANG_CROSS_MODE_COPY ||
                    (sk != VELO_LANG_LIST && sk != VELO_LANG_STRUCT &&
                     sk != VELO_LANG_DICT && sk != VELO_LANG_SET &&
                     sk != VELO_LANG_FUNC)) {
                    continue; /* no copy mechanism for this kind: share */
                }
                /* A FUNCTION VALUE takes the same slot
                 * privatisation a struct does: lang_value_deepcopy's FUNC
                 * arm re-mints the record by its capture layout (a
                 * capture-less static record is shared there, owner NULL),
                 * so a heap capture is the child's own from here on. */
                cow_note_t spawn_note = {{0}};
                if (!vm_cow_slot(&ch->vm,
                                 &ch->vm.frames[0].locals[velo_chunk_param_local(
                                     &callee->chunk, (size_t)i)],
                                 pt, &spawn_note)) {
                    vm_state_fini(&ch->vm);
                    free(ch);
                    if (spawn_note.what[0] != '\0') {
                        /* A File / Socket / conduit behind a PROTOCOL value:
                         * the checker refuses every other
                         * depth at the spawn site. */
                        rc = VELO_ERROR_LANG_RUNTIME;
                        vm_cross_refusal_msg(msg, sizeof(msg),
                                             "spawn argument", &spawn_note);
                    } else {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                    }
                    goto done;
                }
            }
            /* Mint the result future (pool-owned) the child fulfills and AWAIT
             * reads; push it where the args were so a STORE can bind it. */
            velo_future_t *future = velo_lang_future_new(&vm->futures);
            if (future == NULL) {
                vm_state_fini(&ch->vm);
                free(ch);
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            ch->result_future = future;
            /* THE CHILD'S OWN REFERENCE (the hold-and-drop of
             * docs/multicore-runtime-design.md §4.3), taken here on the
             * spawner's thread before the publish and dropped by
             * lang_vm_child_finish after the child's settle. The pool's
             * reference is the owner's: a SCOPE_REWIND releases every
             * settled cell at a loop's pass end, and a PLACED child that
             * has just stored the state is still inside future_resolve
             * (its trailing home_sched load) — this reference keeps the
             * cell alive through that window. Taken for every child,
             * placed or not: one shape. A rejected spawn gives it back
             * below (the core frees the child without its finish). */
            velo_future_acquire(future);
            /* LIGHT until it needs a mailbox: initialise only the base header
             * (the embedded mailbox stays the calloc'd zero, and
             * velo_task_mailbox_of reports none for tier LIGHT). DOMAIN_OPEN
             * promotes the child if its code actually opens a Domain. */
            velo_task_header_init(&ch->header.base, 'v', lang_vm_child_run);
            /* `@priority[BAND]` on the callee, recorded by the compiler in the
             * resources hint. Set BEFORE the child is queued — the one moment
             * the runtime sanctions for setting a task's band from another task
             * (velo_task_set_priority's contract: `priority` shares a
             * non-atomic word with live task state — see its @warning). The
             * native backend emits the same call at the same point. */
            if (spawn_band != VELO_LANG_META_PRIORITY_NONE) {
                /* The spawn site OVERRIDES the callee's `@priority`: it is the
                 * more specific statement about this one child, and the same
                 * task is legitimately bulk in one place and urgent in
                 * another. */
                velo_task_set_priority(&ch->header.base,
                                       (velo_task_priority_t)spawn_band);
            } else if (callee->info.resources.default_priority != 0) {
                velo_task_set_priority(
                    &ch->header.base,
                    VELO_TASK_PRIO_HINT_BAND(
                        callee->info.resources.default_priority));
            }
            /* The child is its own nursery's OWNER — the one thing a spawned
             * child needs, else its DOMAIN_OPEN fails. It
             * owns a whole vm_state, nursery included, so nothing else is
             * needed: a grandchild is an ordinary child of an ordinary Domain.
             */
            /* THE RECEIVER HOLDS (the checker's rx_params): the child counts
             * as a live receiver of each such argument until its
             * vm_state_fini settles its reqstate — native's
             * emit_spawn_rx_holds is the twin. */
            for (size_t k = 0; k < VELO_AST_RX_MAX_PARAMS &&
                               k < callee->chunk.nparam_types;
                 k++) {
                if ((callee->chunk.rx_params & (1u << k)) != 0) {
                    velo_lang_reqstate_rx_hold(
                        &ch->vm.rq,
                        VM_SLOT_PTR(struct velo_chan,
                                    ch->vm.frames[0].locals
                                        [velo_chunk_param_local(&callee->chunk,
                                                                k)]));
                }
            }
            ch->vm.owner = &ch->header;
            ch->header.base.sched_state = VELO_TASK_STATUS_READY;
            /* Takes ownership: queues the child, drops the creation ref, and on
             * a rejected spawn frees it — so there is nothing for US to free.
             *
             * "Nothing to free" is not "nothing to fix", and this comment used
             * to confuse the two: a rejected spawn leaves `future` with nobody
             * to fulfil it, so pushing it unconditionally — as this did — hands
             * the program a result that can never arrive. That is what made
             * exceeding the cap corrupt the heap instead of raising.
             *
             * The common rejection (the cap) is PRE-FLIGHTED above, so reaching
             * this arm means a full task registry or an unbound thread. Those
             * still leak the child: the core frees it with a plain free(),
             * which cannot fini the vm_state built above, and ownership is no
             * longer ours to reclaim. Rare and bounded, unlike the cap — see
             * the residual-leak note in docs/release-0.1.0.md. */
            /* PLACEMENT: a REMOTE-SAFE child (the checker's
             * verdict, baked into the operand — bytecode.h) is queued on
             * the core velo_lang_cluster_place names; a PINNED one, and
             * every child of a single-core run (place() answers NULL
             * there), stays on this scheduler exactly as before. Every
             * copy above happened on THIS thread before the publish, and
             * the target's queue lock is the release edge. */
            velo_lang_string_tail_close(&root->string_pool);
            velo_lang_string_tail_close(&root->ll_string_pool);
            velo_lang_string_tail_close(&root->ll_frame_pool);
            velo_scheduler_t *place_on = VELO_SPAWN_IS_REMOTE(in->arg)
                                             ? velo_lang_cluster_place()
                                             : NULL;
            if (!velo__nursery_spawn_on(&vm_scope_top(vm)->nursery,
                                        &ch->header.base, place_on)) {
                /* Settle the orphan BEFORE reporting. The error below is
                 * catchable, so execution can resume in a handler and still
                 * reach an `await` on this future; a failed future makes that
                 * await raise (the AWAIT arm already handles
                 * velo_future_failed) instead of parking forever on a child
                 * that never existed. */
                velo_promise_fail(future, VELO_ERROR_LANG_RUNTIME);
                /* ...and give back the child's own reference: the core freed
                 * the rejected child with a plain free, so its finish-time
                 * release never runs. */
                velo_future_release(future);
                rc = VELO_ERROR_LANG_RUNTIME;
                /* NOT the child cap — that is pre-flighted above, so it cannot
                 * be the cause here. Naming it would send a reader to a limit
                 * they never hit. */
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SPAWN_REFUSED);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_FUTURE, future);
            VM_NEXT;
        }
        VM_OP(AWAIT) {
            /* Peek the future; only consume it once resolved so a park can
             * re-run this same opcode. */
            velo_future_t *f = VM_SLOT_PTR(velo_future_t, stack[sp - 1]);
            if (!velo_future_is_ready(f)) {
                /* Park on the mailbox; the resolving child's completion wakes
                 * us and we re-run this AWAIT (pc-1), now ready. The future
                 * stays on the heap-resident operand stack across the park.
                 * Single core + cooperative, so the fulfill can't race the
                 * park. */
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_scope_deadline(vm) != 0) {
                    /* A bounded block (`with Domain(50ms)`) bounds THIS park
                     * too, not only the join. Awaiting a child that outlives
                     * the deadline is the ordinary way to sit inside a bounded
                     * block, and an unbounded park here would let the block run
                     * arbitrarily long while its own deadline sat unread —
                     * "bounded scope" that bounds nothing.
                     *
                     * On expiry: cancel, clear, and re-run this AWAIT. The
                     * cancelled child BREAKS its future on the way out, so the
                     * next pass takes the velo_future_failed arm below and
                     * raises rather than parking again. */
                    uint64_t now = velo_clock_now_ns();
                    if (now >= vm_scope_deadline(vm)) {
                        vm_scope_deadline_expire(vm, nframes);
                        return VM_OUTCOME_AWAIT;
                    }
                    uint64_t rem = vm_scope_deadline(vm) - now;
                    uint32_t rem_ms =
                        (uint32_t)((rem + 999999ULL) / 1000000ULL);
                    *out_sleep_ms = rem_ms > 0 ? rem_ms : 1;
                    return VM_OUTCOME_RECV_TIMEOUT;
                }
                return VM_OUTCOME_AWAIT;
            }
            sp--; /* consume the future */
            int32_t view = VELO_AWAIT_VIEW(in->arg);
            if (velo_future_failed(f) && view > 0 &&
                vm_fault_is_observable(f)) {
                /* `await h ! TaskFault`: the fault is the union's error half
                 * (its child line was the scope's one WARNING already). */
                velo_lang_cell_t fv;
                if (!vm_task_fault_value(root, chunk->sdecls[view - 1], f,
                                         &fv)) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                VM_PUSH_RESULT_AS(VELO_AWAIT_KIND(in->arg), fv);
                VM_NEXT;
            }
            if (velo_future_failed(f)) {
                vm_child_fault_print(f); /* its own line first */
                rc = (velo_error_code_t)velo_future_error(f);
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_AWAITED_TASK_FAILED);
                goto done;
            }
            /* A task result rides its future as a CELL (DEC-72-S5-3). */
            velo_lang_cell_t rv = velo_lang_cell_none();
            velo_future_get(f, &rv, sizeof(rv));
            if (!result_holder_adopt(vm, f, &rv, "await result", msg,
                                     sizeof(msg))) {
                rc = VELO_ERROR_LANG_RUNTIME;
                if (msg[0] == '\0') {
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_AWAITED_TASK_FAILED);
                }
                goto done;
            }
            /* at the site's kind -- the arg (the walker checks it against
             * the compiler's row) */
            VM_PUSH_RESULT_AS((velo_lang_type_kind_t)VELO_AWAIT_KIND(in->arg),
                              rv);
            VM_NEXT;
        }
        VM_OP(SELECT_ARM) {
            /* pop the timeout ms and set the absolute deadline for the select
             * about to poll: none without a timeout arm (arg 0), else now +
             * ms, so a 0 polls. Never 0 when armed, which reads as none. */
            int64_t ms = VM_POP_INT();
            if (in->arg != 0 && !velo_lang_timeout_ok(ms)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SELECT_TIMEOUT_RANGE);
                goto done;
            }
            vm->select_deadline_ns =
                in->arg == 0 ? 0
                             : velo_lang_timeout_deadline_ns(
                                   false, ms, velo_clock_now_ns());
            vm->select_io_pending = false; /* a new select: no fd yet */
            vm->select_recv_future = NULL;
            VM_NEXT;
        }
        VM_OP(SELECT_TRY) {
            /* TOS is a case's future. If ready, this case wins: leave its value
             * for the body's STORE and jump to the body. Else pop and fall
             * through to the next case. */
            velo_future_t *f = VM_SLOT_PTR(velo_future_t, stack[sp - 1]);
            if (!velo_future_is_ready(f)) {
                sp--; /* pop the pending future, try the next case */
                VM_NEXT;
            }
            /* What the case BINDS: the compiler's row for this site (the one
             * runtime side-table read among the movers, DEC-72-S4-7). */
            const velo_rkind_entry_t *srow = velo_chunk_rkind_row(chunk, pc - 1);
            if (srow == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a select case has no result-kind row");
                goto done;
            }
            vm->select_deadline_ns = 0;    /* select resolved */
            vm->select_io_pending = false;
            vm->select_recv_future = NULL;
            sp--;                          /* consume the future */
            if (velo_future_failed(f) && srow->view > 0 &&
                vm_fault_is_observable(f)) {
                /* `case r = await h ! TaskFault:`, as the AWAIT arm. */
                velo_lang_cell_t fv;
                if (!vm_task_fault_value(root, chunk->sdecls[srow->view - 1],
                                         f, &fv)) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                VM_PUSH_RESULT_AS((velo_lang_type_kind_t)srow->kind, fv);
                pc = in->arg; /* jump to the case body */
                continue;
            }
            if (velo_future_failed(f)) {
                vm_child_fault_print(f); /* its own line first */
                rc = (velo_error_code_t)velo_future_error(f);
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_AWAITED_TASK_FAILED);
                goto done;
            }
            velo_lang_cell_t cv = velo_lang_cell_none();
            velo_future_get(f, &cv, sizeof(cv));
            if (!result_holder_adopt(vm, f, &cv, "select capture", msg,
                                     sizeof(msg))) {
                rc = VELO_ERROR_LANG_RUNTIME;
                if (msg[0] == '\0') {
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_AWAITED_TASK_FAILED);
                }
                goto done;
            }
            VM_PUSH_RESULT_AS((velo_lang_type_kind_t)srow->kind, cv);
            pc = in->arg; /* jump to the case body */
            continue;
        }
        VM_OP(SELECT_READABLE) {
            VM_COMPILE_TIME_REFUSE("socket IO");
            /* `case readable(s):` over a Socket. TOS is the
             * handle; it is consumed either way (the arm binds nothing). */
            velo_lang_value_t hv =
                velo_lang_socket_value(VM_POP_PTR(struct velo_lang_socket));
            if (!vm_select_readable(vm, hv, false)) {
                VM_NEXT; /* not yet: its fd is recorded, try the next arm */
            }
            pc = in->arg; /* jump to the arm body */
            continue;
        }
        VM_OP(SELECT_READABLE_TLS) {
            VM_COMPILE_TIME_REFUSE("TLS IO");
            /* The TlsConn twin (the checker's arm flag chose it): also fires
             * on bytes already buffered inside the session. */
            /* an `@extern` handle: one bare HANDLE slot */
            velo_lang_value_t hv;
            VM_POP_BARE_INTO(VELO_LT_HANDLE, hv);
            if (!vm_select_readable(vm, hv, true)) {
                VM_NEXT;
            }
            pc = in->arg;
            continue;
        }
        VM_OP(SELECT_RECV) {
            /* `case v = recv(ch):`. TOS is the channel; it is consumed
             * either way. The take and the closed fault are recv's own. */
            struct velo_chan *sch = VM_POP_PTR(struct velo_chan);
            const velo_rkind_entry_t *srow = velo_chunk_rkind_row(chunk, pc - 1);
            if (srow == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a select recv arm has no result-kind row");
                goto done;
            }
            velo_lang_type_kind_t ek = (velo_lang_type_kind_t)srow->kind;
            velo_lang_cell_t rv;
            int took = vm_chan_take(vm, root, sch, ek,
                                    velo_lang_chan_elem_rides_envelope(ek)
                                        ? chunk->print_types[srow->view]
                                        : NULL,
                                    &rv, msg, sizeof(msg));
            if (took < 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                goto done;
            }
            if (took == 0) {
                if (velo_chan_is_closed(sch)) {
                    rc = VELO_ERROR_CHAN_CLOSED;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_CHAN_RECV_CLOSED);
                    goto done;
                }
                /* Empty: SELECT_WAIT parks on its wake future too. A send
                 * from another core racing this answers a resolved future,
                 * so the park re-queues at once and the re-poll takes it. */
                velo_future_t *f = velo_chan_recv_future(sch);
                if (f == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->select_recv_future = f;
                VM_NEXT;
            }
            vm->select_deadline_ns = 0; /* select resolved */
            vm->select_io_pending = false;
            vm->select_recv_future = NULL;
            VM_PUSH_RESULT_AS(ek, rv);
            pc = in->arg; /* jump to the arm body */
            continue;
        }
        VM_OP(SELECT_WAIT) {
            /* No case was ready. If a deadline is set and has passed, run the
             * timeout body; otherwise park until a child completes (bounding
             * the wait by the deadline when one is set). Resume at the *next*
             * instruction (a JUMP back to the poll top), so we re-poll — unlike
             * AWAIT we do not re-run this opcode. */
            if (vm->select_io_pending || vm->select_recv_future != NULL) {
                /* a `readable` arm polled not-ready this pass, so
                 * the park must ALSO wake on its fd: VM_OUTCOME_SELECT_IO
                 * (velo__io_wait_receive) — the fd, a child's completion
                 * message, or the sooner of the select's own deadline and the
                 * block's. The same two deadline rules as the mailbox park
                 * below: the select's own expiry runs the timeout body; the
                 * block's expiry cancels the block's children and keeps
                 * waiting (a block's deadline bounds its WORK, never the
                 * owner's own wait on a socket — sock_read's rule). Every
                 * expiry path must PARK before the next dispatch (the
                 * cut mark is read at the dispatch entry), so the block's
                 * expiry re-parks for 1 ms and the resume re-polls. */
                /* A recv arm polled empty parks the same way on its
                 * channel's wake future (VM_OUTCOME_SELECT_FUTURE,
                 * velo_future_await_receive); the parser keeps the two arm
                 * kinds out of one select. */
                const vm_outcome_t parked = vm->select_io_pending
                                                ? VM_OUTCOME_SELECT_IO
                                                : VM_OUTCOME_SELECT_FUTURE;
                if (parked == VM_OUTCOME_SELECT_FUTURE) {
                    vm->recv_future = vm->select_recv_future;
                }
                vm->select_io_pending = false;
                vm->select_recv_future = NULL;
                vm->io_fd = vm->select_io_fd;
                vm->io_events = VELO_IO_READ;
                uint64_t now = velo_clock_now_ns();
                if (vm->select_deadline_ns != 0 &&
                    now >= vm->select_deadline_ns) {
                    vm->select_deadline_ns = 0;
                    pc = in->arg; /* jump to the timeout body */
                    continue;
                }
                frames[nframes - 1].pc = pc;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_scope_deadline(vm) != 0 &&
                    now >= vm_scope_deadline(vm)) {
                    vm_scope_deadline_expire(vm, nframes);
                    *out_sleep_ms = 1;
                    return parked;
                }
                uint64_t until = vm->select_deadline_ns;
                if (vm_scope_deadline(vm) != 0 &&
                    (until == 0 || vm_scope_deadline(vm) < until)) {
                    until = vm_scope_deadline(vm);
                }
                if (until == 0) {
                    *out_sleep_ms = 0; /* unbounded: fd or a message */
                } else {
                    uint64_t rem = until - now;
                    uint32_t rem_ms =
                        (uint32_t)((rem + 999999ULL) / 1000000ULL);
                    *out_sleep_ms = rem_ms > 0 ? rem_ms : 1;
                }
                return parked;
            }
            if (vm->select_deadline_ns != 0) {
                uint64_t now = velo_clock_now_ns();
                if (now >= vm->select_deadline_ns) {
                    vm->select_deadline_ns = 0;
                    pc = in->arg; /* jump to the timeout body */
                    continue;
                }
                /* Both deadlines can be live at once (a `select … timeout` in a
                 * bounded block). Park on whichever comes FIRST: if the block's
                 * expires first, cancel + clear and re-poll; the select's own
                 * arm is unaffected and still fires later if it survives. */
                if (vm_scope_deadline(vm) != 0 &&
                    now >= vm_scope_deadline(vm)) {
                    vm_scope_deadline_expire(vm, nframes);
                    frames[nframes - 1].pc = pc;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    return VM_OUTCOME_AWAIT;
                }
                uint64_t until = vm->select_deadline_ns;
                if (vm_scope_deadline(vm) != 0 &&
                    vm_scope_deadline(vm) < until) {
                    until = vm_scope_deadline(vm);
                }
                uint64_t rem = until - now;
                uint32_t rem_ms = (uint32_t)((rem + 999999ULL) / 1000000ULL);
                *out_sleep_ms = rem_ms > 0 ? rem_ms : 1;
                frames[nframes - 1].pc = pc;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_RECV_TIMEOUT;
            }
            frames[nframes - 1].pc = pc;
            vm->sp = sp;
            vm->nframes = nframes;
            if (vm_scope_deadline(vm) != 0) {
                /* A timeout-less select inside a BOUNDED block still waits on
                 * this block's children, so the block's deadline bounds it —
                 * the same rule the JOIN and AWAIT follow. Without this a
                 * `select` with no `timeout` arm parked forever inside a
                 * 50ms Domain (measured: 0.40s against a 50ms bound).
                 *
                 * On expiry: cancel, clear, and re-poll. SELECT_WAIT resumes at
                 * the NEXT instruction (a JUMP back to the poll top) rather
                 * than re-running, so the re-poll sees the cancelled children's
                 * broken futures through the ordinary arms. */
                uint64_t now = velo_clock_now_ns();
                if (now >= vm_scope_deadline(vm)) {
                    vm_scope_deadline_expire(vm, nframes);
                    return VM_OUTCOME_AWAIT;
                }
                uint64_t rem = vm_scope_deadline(vm) - now;
                uint32_t rem_ms = (uint32_t)((rem + 999999ULL) / 1000000ULL);
                *out_sleep_ms = rem_ms > 0 ? rem_ms : 1;
                return VM_OUTCOME_RECV_TIMEOUT;
            }
            return VM_OUTCOME_AWAIT;
        }
        VM_OP(DOMAIN_CANCEL)
            /* `d.cancel()`. Signals every outstanding child TERMINATE; they run
             * their own terminate and report. Deliberately does NOT drain or
             * park — the block's DOMAIN_JOIN (or an escape's) is what waits, so
             * cancel bounds the WORK and the block still owns the scope. A
             * nursery that was never opened cannot be cancelled, and the
             * compiler refuses `cancel` outside a Domain, so this is
             * unconditional. Cancels the INNERMOST scope: `d.cancel()` names the
             * block it stands in, and an enclosing Domain's children are not
             * its to terminate. */
            /* Asserted, not assumed: the compiler refuses `cancel` outside a
             * Domain, so a NULL here means the scope stack has DESYNCED from
             * the emitted opcodes. That is exactly the class of defect this
             * slice shipped once (an escape emitting too few DOMAIN_JOINs), and
             * a scope pointer, unlike an embedded struct, is not always
             * valid; this dereferences NULL — so say so loudly in a debug build rather than
             * segfault. A DEBUG AID, not protection: under NDEBUG these vanish
             * and DOMAIN_JOIN's `closing->nursery.outstanding` is an unguarded
             * NULL read. The real guarantee is that the compiler and the VM
             * agree on the opcode stream, which is what the escape-join cases
             * pin. */
            assert(vm_scope_top(vm) != NULL &&
                   "DOMAIN_CANCEL with no open scope: the scope stack has "
                   "desynced from the emitted joins");
            velo_nursery_cancel(&vm_scope_top(vm)->nursery);
            VM_NEXT;
        VM_OP(CANCEL_JOIN) {
            /* The CANCEL-JOIN landing of a cancelled owner's chain (reached
             * only through lang_vm_cancel_chain, which signalled every open
             * scope before the chain began). Scope `arg`
             * is the innermost one still open — the chain joins innermost
             * first and every inner landing closed its scope. Unlike
             * DOMAIN_JOIN this never consults a deadline (the cancel already
             * stopped the work; the wait is bounded by the shutdown budget
             * the driver parks through) and never raises a child's failure
             * (a cleanup join, as lang_vm_cleanup_join is). */
            /* `arg` is the depth in THIS frame's body (the plan's): the
             * frame's scopes sit above those its caller frames opened (a sync
             * callee's chain runs in its own frame, above the caller's). open_depth == nframes marks a scope this frame
             * opened. */
            int cj_base = 0;
            while (cj_base < vm->nscopes &&
                   vm->scopes[cj_base]->open_depth < nframes) {
                cj_base++;
            }
            int cj = cj_base + in->arg;
            assert(in->arg >= 0 && cj < vm->nscopes &&
                   "CANCEL_JOIN: the scope stack has desynced from the "
                   "cancel chain");
            vm_scope_t *closing = vm->scopes[cj];
            bool unusable = velo_nursery_owner_id(&closing->nursery) <= 0;
            if (unusable || velo_nursery_drain(&closing->nursery,
                                               &vm->owner->base, NULL,
                                               NULL) > 0) {
                /* Outstanding: park, re-running this op on the wake. An
                 * UNUSABLE nursery (a failed init: its children run but
                 * never report) cannot be waited for, and skipping it would
                 * run outer defers under live children — so it ENDS the
                 * chain, the give-up edge (DEC-DC-5 (a)): the driver reads
                 * `cchain_unusable` before parking. The native landing
                 * (emit_cchain_join_landing) jumps to its chain end the same
                 * way. */
                vm->cchain_unusable = unusable;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_JOIN;
            }
            /* Settled: close it — the innermost open scope, every inner
             * landing having closed its own (an unusable one ends the chain
             * above, so none is ever left open beneath this one). */
            assert(cj == vm->nscopes - 1);
            vm_scope_pop(vm);
            VM_NEXT;
        }
        VM_OP(CANCEL_END) {
            /* The END of this frame's cancel chain: mark the
             * frame done and hand back to the driver (lang_vm_cancel_chain /
             * the CUT phase), which joins any scope it still holds, pops it
             * and moves on to the frame below — never resuming the caller
             * past its call, which is what the HALT the S2/S3 chains ended
             * on would do for a frame above the bottom. */
            frames[nframes - 1].pc = VM_CCHAIN_RAN_PC;
            vm->sp = sp;
            vm->nframes = nframes;
            return VM_OUTCOME_CANCEL_END;
        }
        VM_OP(DOMAIN_JOIN) {
            /* The block being closed is the innermost open one — DOMAIN_JOIN is
             * emitted at the end of the block whose DOMAIN_OPEN pushed it, and
             * an escape's join is emitted the same way. */
            vm_scope_t *closing = vm_scope_top(vm);
            assert(closing != NULL &&
                   "DOMAIN_JOIN with no open scope: the scope stack has "
                   "desynced from the emitted joins");
            velo_nursery_drain(&closing->nursery, &vm->owner->base, NULL, NULL);
            if (closing->nursery.outstanding > 0) {
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_scope_deadline(vm) != 0) {
                    /* A BOUNDED block (`with Domain(50ms)`). Park with the
                     * remaining budget instead of unbounded; on expiry cancel
                     * the stragglers and clear the deadline, so the next pass
                     * parks plainly and waits for them to settle. That is
                     * exactly the hand-written `select`-then-`d.cancel()` this
                     * replaces — the deadline bounds the WORK, not the scope.
                     *
                     * Re-runs the same JOIN either way (pc - 1), so a wake from
                     * a child completion and a wake from the timer take the
                     * same path and re-measure the remaining time. */
                    uint64_t now = velo_clock_now_ns();
                    if (now >= vm_scope_deadline(vm)) {
                        vm_scope_deadline_expire(vm, nframes);
                        return VM_OUTCOME_JOIN;
                    }
                    uint64_t rem = vm_scope_deadline(vm) - now;
                    uint32_t rem_ms =
                        (uint32_t)((rem + 999999ULL) / 1000000ULL);
                    *out_sleep_ms = rem_ms > 0 ? rem_ms : 1;
                    return VM_OUTCOME_RECV_TIMEOUT;
                }
                /* Park on the mailbox; resume re-runs this same JOIN to drain
                 * again (pc-1 is the JOIN we just fetched past). */
                return VM_OUTCOME_JOIN;
            }
            /* DEC-FP-1/FP-8: did a child of this scope FAULT? The runtime
             * already latched it on the first FAIL credit (velo_nursery_credit)
             * and cancelled the remaining siblings; the drain above then joined
             * every one. Snapshot the latch NOW, because vm_scope_pop finis the
             * nursery, which ZEROES it. */
            bool scope_failed = velo_nursery_failed(&closing->nursery);
            /* WHICH child: the first failing child's note, copied
             * out before the pop below finis the nursery and frees it. */
            char join_note[VELO_LANG_FAULT_NOTE_MAX] = {0};
            if (scope_failed) {
                const char *note = velo_nursery_fail_note(&closing->nursery);
                if (note != NULL) {
                    snprintf(join_note, sizeof join_note, "%s", note);
                }
            }
            /* Joined: close the scope. The pop finis the nursery and frees the
             * scope, so the deadline goes with it — where a single shared field
             * had to be cleared by hand, and an enclosing block's deadline now
             * survives untouched because it was never the one being read. */
            vm_scope_pop(vm);
            /* Raise AFTER the scope closes: the parent faults exactly as if the
             * first statement past the block had faulted, and its own unwind
             * (goto done -> lang_vm_unwind) then cancels + joins any OUTER open
             * scopes — the existing machinery. One check in this single
             * DOMAIN_JOIN arm covers every exit edge (fall-through, `return`,
             * `break`/`continue`, nested scopes), so a `return` racing a child
             * fault raises the fault. This is the NORMAL drain only:
             * the give-up / cleanup drains (vm_scopes_drain_all from
             * lang_vm_cleanup_join) are a SEPARATE path that never reaches
             * here, so they keep their deliberate-leak posture and do not
             * re-raise. */
            int exit_code_unused;
            if (scope_failed &&
                velo_stop_signal_exit_status(&exit_code_unused)) {
                rc = VELO_ERROR_LANG_EXIT; /* exit() in a child: silent */
                msg[0] = '\0';
                goto done;
            }
            if (scope_failed) {
                rc = VELO_ERROR_LANG_RUNTIME;
                velo_lang_fault_join_text(
                    msg, sizeof(msg),
                    velo_lang_fault_text(VELO_LANG_FAULT_SPAWNED_TASK_FAILED),
                    join_note);
                goto done;
            }
            VM_NEXT;
        }
