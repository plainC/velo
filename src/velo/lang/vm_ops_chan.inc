/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_chan.inc -- the channel library (velo_chan_*): MAKE_CHAN and the
 * send/recv/close/ for-next arms, with their parks.
 *
 * THE SLOTS: a channel is a pointer slot; a sent / asked /
 * replied value sits above it at its element kind's width (the arg's kind,
 * VELO_CONTAINER_KIND: the element type's SLOT kind, the compiler's
 * chan_slot_kind -- HANDLE, one bare slot, for an `@extern` handle)
 * and
 * is read as a VALUE for the channel's own codec (velo_lang_chan_pack, or
 * the envelope when velo_lang_chan_elem_rides_envelope says the value does
 * not fit the raw slot: its value is a CELL); a received value
 * is pushed at that kind by the operand rule (VM_PUSH_RESULT_AS: a
 * `str | None` element's None is its pointer kind's zero). Operands stay on the stack
 * across a park; sp moves only once the operation completes.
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

        VM_OP(MAKE_CHAN) {
            int64_t cap = in->arg;
            if (in->arg == VELO_CHAN_CAP_ON_STACK) {
                cap = VM_POP_INT();
                if (!velo_lang_chan_cap_ok(cap)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_CHAN_CAPACITY);
                    goto done;
                }
            }
            struct velo_chan *chan = velo_chan_new(&root->chan_pool);
            if (chan == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            if (cap > 0) {
                /* Chan(cap=N): the bounded capacity. */
                velo_chan_set_limit(chan, (size_t)cap);
            }
            VM_PUSH_PTR(VELO_LT_CHAN, chan);
            VM_NEXT;
        }
        VM_OP(CHAN_RX_OWNER) {
            /* The channel on TOS stays; its minting task may receive on it
             * (the checker's rx_hold), so it is held for its life. */
            velo_chan_rx_hold_owner(
                VM_SLOT_PTR(struct velo_chan, stack[sp - 1]));
            VM_NEXT;
        }
        VM_OP(CHAN_REBIND) {
            /* The received or minted channel on TOS stays; its binding's
             * hold takes it (chan_bind_plan.h), releasing the binding's
             * previous one. */
            velo_chan_pool_rebind(&root->chan_pool, &locals[in->arg],
                                  VM_SLOT_PTR(struct velo_chan, stack[sp - 1]));
            VM_NEXT;
        }
        VM_OP(CHAN_SEND) {
            velo_lang_type_kind_t ek =
                (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            int vw = vm_kind_slots(ek);
            /* PEEK both operands: they stay on the stack across the park
             * below, and are consumed only once the send went through. An
             * envelope element is read as a CELL (the envelope's typed copy
             * carries it whole); a packed scalar as its bare value. */
            bool env_elem = velo_lang_chan_elem_rides_envelope(ek);
            struct velo_chan *sch =
                VM_SLOT_PTR(struct velo_chan, stack[sp - vw - 1]);
            /* RESERVE the slot first: on a bounded channel
             * senders on other cores race this send, and an unlocked
             * is_full check followed by a push overfilled by up to one value
             * per core (review-measured). The reservation is taken under the
             * ring lock and counts toward fullness until the push below
             * consumes it — or an arm that does not push gives it back. */
            if (!velo_chan_send_reserve(sch)) {
                /* A FULL bounded channel: park on this core's send-side
                 * wake future (a recv from full fulfils it; a close does
                 * too, so the re-run observes closedness and faults). The
                 * operands stay on the stack across the park; this re-runs
                 * the whole SEND (pc-1) exactly like the RECV park. */
                velo_future_t *sf = velo_chan_send_future(sch);
                if (sf == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->recv_future = sf; /* the generic park-on-future slot */
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                /* A bounded block bounds this wait too — see
                 * vm_domain_deadline_expired for why expiry FAILS the wait
                 * rather than re-parking. */
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_SEND);
                    goto done;
                }
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            if (velo_chan_is_closed(sch)) {
                velo_chan_send_unreserve(sch);
                rc = VELO_ERROR_CHAN_CLOSED;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_CHAN_SEND_CLOSED);
                goto done;
            }
            if (env_elem) {
                /* Copy the value out of this task's ownership into a standalone
                 * envelope the receiver (or the channel's teardown) will free.
                 * The low arg bits hold the element type's print_types offset.
                 */
                chan_env_t *env = NULL;
                cow_note_t send_note = {{0}};
                velo_error_code_t env_rc = chan_env_new(
                    velo_lang_cell_load_as(&stack[sp - vw], ek),
                    chunk->print_types[VELO_CONTAINER_COUNT(in->arg)],
                    &send_note, true, &env);
                if (env_rc == VELO_ERROR_OUT_OF_MEMORY) {
                    velo_chan_send_unreserve(sch);
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                if (env_rc != VELO_SUCCESS) {
                    /* A RUNTIME error, not OOM: the dominant cause is a copy
                     * the deep-copier REFUSED — a File/Socket/Func or a conduit
                     * nested inside the element, which the checker delegates to
                     * here (typecheck_types_proto.c's chan_elem_boundary_ok checks the
                     * element type, not its interior). The same failure on the
                     * result path (lang_vm_child_run) reports the same code. */
                    velo_chan_send_unreserve(sch);
                    rc = VELO_ERROR_LANG_RUNTIME;
                    /* Both of chan_byref_copy's failure modes land here (a
                     * refused member and plain OOM -- a keyed container's copy
                     * carries its cached hashes and runs no __eq__/__hash__
                     * so the message's hash/eq clause is
                     * kept only for text stability), so the message names the
                     * likely cause without claiming to know which it was. It is
                     * written to fit VELO_LANG_EVAL_ERROR_MAX (160) whole — a
                     * truncated diagnostic would cut off mid-cause, which is
                     * worse than the terse "OOM" it ends on. */
                    if (send_note.what[0] != '\0') {
                        vm_cross_refusal_msg(msg, sizeof(msg),
                                             "channel element", &send_note);
                        goto done;
                    }
                    snprintf(msg, sizeof(msg),
                             "cannot send this value on a channel: a member "
                             "cannot cross a task boundary (a file, socket, "
                             "function, channel, or future), a hash/eq method "
                             "faulted, or OOM");
                    goto done;
                }
                /* Arm the undelivered-slot destructor. Done at the send, not at
                 * the mint: this is where the element type is known, and it is
                 * idempotent (every send on one channel installs the same
                 * function). Nothing can be undelivered before a first send. */
                velo_chan_set_slot_dtor(sch, chan_byref_slot_dtor);
                if (!velo_chan_send_reserved_raw(sch,
                                                 (int64_t)(intptr_t)env)) {
                    chan_env_free(env);
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            } else {
                int64_t bits = velo_lang_chan_pack(VM_BARE_AT(sp - vw, ek), ek);
                if (ek == VELO_LT_CHAN) {
                    /* A channel element is SHARED: the slot carries a counted
                     * reference, which the receiver adopts and the channel's
                     * teardown releases while it is still queued. */
                    velo_chan_set_slot_dtor(sch, velo_chan_slot_release);
                    velo_chan_retain((struct velo_chan *)(intptr_t)bits);
                }
                if (!velo_chan_send_reserved_raw(sch, bits)) {
                    if (ek == VELO_LT_CHAN) {
                        velo_chan_slot_release(bits);
                    }
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            sp -= vw + 1; /* consume the value and the channel */
            VM_PUSH_NONE(); /* send() evaluates to None */
            VM_NEXT;
        }
        VM_OP(CHAN_RECV) {
            /* Peek the channel; consume it only once a value is available so a
             * park can re-run this same opcode (like AWAIT). */
            struct velo_chan *rch = VM_SLOT_PTR(struct velo_chan, stack[sp - 1]);
            /* The received value as a CELL whichever its width (an
             * envelope's copy is one; a packed scalar is widened by ek and
             * narrowed back at the push). */
            velo_lang_cell_t rv;
            velo_lang_type_kind_t ek =
                (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            int took = vm_chan_take(
                vm, root, rch, ek,
                velo_lang_chan_elem_rides_envelope(ek)
                    ? chunk->print_types[VELO_CONTAINER_COUNT(in->arg)]
                    : NULL,
                &rv, msg, sizeof(msg));
            if (took < 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                goto done;
            }
            bool got = took > 0;
            if (!got) {
                /* Closed AND drained: nothing can ever arrive — fault rather
                 * than park forever. Order matters: the try-recv above ran
                 * first, so a post-close drain of queued values stays legal.
                 */
                if (velo_chan_is_closed(rch)) {
                    rc = VELO_ERROR_CHAN_CLOSED;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_CHAN_RECV_CLOSED);
                    goto done;
                }
                /* Empty: park on the channel's wake future. A send fulfills it
                 * and re-queues us; we re-run this RECV (pc-1), now non-empty.
                 * The channel stays on the operand stack across the park. A
                 * send from ANOTHER core may land between the
                 * try-recv above and this call: velo_chan_recv_future then
                 * answers an already-resolved future, the await re-queues at
                 * once and the re-run takes the value (chan.h). */
                velo_future_t *f = velo_chan_recv_future(rch);
                if (f == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->recv_future = f;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                /* The bare-recv twin of the send-side park above; same rule. */
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_RECV);
                    goto done;
                }
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            sp--; /* consume the channel */
            VM_PUSH_RESULT_AS(ek, rv);
            VM_NEXT;
        }
        VM_OP(CHAN_RECV_TIMED) {
            /* [channel, timeout ms], both peeked until the op completes so a
             * park re-runs it. The absolute deadline is armed once, on the
             * first pass (vm->io_deadline_ns: a task parks on one deadline at
             * a time), and cleared on every way out; None arms UINT64_MAX,
             * which no clock reaches (io_timeout.h). */
            int64_t tmo = stack[sp - 1];
            struct velo_chan *tch = VM_SLOT_PTR(struct velo_chan, stack[sp - 2]);
            bool tnone = velo_lang_timeout_is_none(
                VELO_CHAN_RECV_TIMED_MAY_BE_NONE(in->arg), tmo);
            if (!tnone && !velo_lang_timeout_ok(tmo)) {
                vm->io_deadline_ns = 0;
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "%s",
                         VELO_LANG_FAULT_RECV_TIMEOUT_TEXT);
                goto done;
            }
            if (vm->io_deadline_ns == 0) {
                vm->io_deadline_ns = velo_lang_timeout_deadline_ns(
                    tnone, tmo, velo_clock_now_ns());
            }
            velo_lang_cell_t rv;
            velo_lang_type_kind_t ek = VELO_CHAN_RECV_TIMED_KIND(in->arg);
            int took = vm_chan_take(
                vm, root, tch, ek,
                velo_lang_chan_elem_rides_envelope(ek)
                    ? chunk->print_types[VELO_CONTAINER_COUNT(in->arg)]
                    : NULL,
                &rv, msg, sizeof(msg));
            if (took < 0) {
                vm->io_deadline_ns = 0;
                rc = VELO_ERROR_LANG_RUNTIME;
                goto done;
            }
            bool got = took > 0;
            if (!got) {
                if (velo_chan_is_closed(tch)) {
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_CHAN_CLOSED;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_CHAN_RECV_CLOSED);
                    goto done;
                }
                uint64_t now = velo_clock_now_ns();
                if (now >= vm->io_deadline_ns) {
                    /* The deadline passed: the TimeoutError value. */
                    vm->io_deadline_ns = 0;
                    velo_lang_cell_t tec;
                    rc = vm_timeout_error_cell(root, chunk, tmo, &tec, msg,
                                               sizeof(msg));
                    if (rc != VELO_SUCCESS) {
                        goto done;
                    }
                    sp -= 2; /* consume the timeout and the channel */
                    VM_PUSH_CELL(tec);
                    VM_NEXT;
                }
                velo_future_t *f = velo_chan_recv_future(tch);
                if (f == NULL) {
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->recv_future = f;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_RECV);
                    goto done;
                }
                vm_chan_wait_bound(vm, now);
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            vm->io_deadline_ns = 0;
            sp -= 2; /* consume the timeout and the channel */
            VM_PUSH_CELL(rv);
            VM_NEXT;
        }
        VM_OP(CHAN_CLOSE) {
            if (!velo_chan_close(VM_POP_PTR(struct velo_chan))) {
                rc = VELO_ERROR_CHAN_CLOSED;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_CHAN_CLOSE_TWICE);
                goto done;
            }
            VM_PUSH_NONE(); /* close() evaluates to None */
            VM_NEXT;
        }
        VM_OP(CHAN_FOR_NEXT) {
            /* `for msg in ch` (ITER-CHAN): peek the
             * channel (stack[sp-1]) so a park can re-run this same opcode,
             * exactly like CHAN_RECV — the two share every mechanic except
             * how CLOSED-AND-DRAINED ends: CHAN_RECV faults, this pushes
             * `false` and lets the loop's own JUMP_IF_FALSE_BOOL exit
             * normally. arg packs (element-kind, print_types offset) exactly
             * as CHAN_SEND/CHAN_RECV — see the opcode's own doc for why this
             * cannot be a FOR_ITER arm (the untagged channel slot needs that
             * pair, which already fills the whole 32-bit arg). */
            struct velo_chan *fch = VM_SLOT_PTR(struct velo_chan, stack[sp - 1]);
            /* The received value as a CELL whichever its width (an
             * envelope's copy is one; a packed scalar is widened by ek and
             * narrowed back at the push). */
            velo_lang_cell_t rv = velo_lang_cell_none();
            velo_lang_type_kind_t ek =
                (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            bool got;
            if (velo_lang_chan_elem_rides_envelope(ek)) {
                int64_t bits = 0;
                got = velo_chan_try_recv_raw(fch, &bits);
                if (got) {
                    chan_env_t *env = (chan_env_t *)(intptr_t)bits;
                    velo_chan_pool_t *rpool = &root->chan_pool;
                    bool ok = chan_byref_copy(
                        vm_pools(vm), env->v,
                        chunk->print_types[VELO_CONTAINER_COUNT(in->arg)], &rv,
                        NULL, &rpool);
                    chan_env_free(env);
                    if (!ok) {
                        rc = VELO_ERROR_LANG_RUNTIME; /* see CHAN_RECV */
                        snprintf(msg, sizeof(msg),
                                 "cannot receive this value from a channel: "
                                 "the copy out of the sender's storage "
                                 "failed");
                        goto done;
                    }
                }
            } else {
                velo_lang_value_t pv = velo_lang_none();
                got = velo_lang_chan_try_recv(fch, &pv, ek);
                if (got && ek == VELO_LT_CHAN) {
                    vm_chan_adopt(root, pv.as.chan);
                }
                rv = velo_lang_cell_of(ek, pv);
            }
            if (!got) {
                if (velo_chan_is_closed(fch)) {
                    /* Closed AND drained: the loop's NORMAL end, not a fault
                     * (the one place this opcode diverges from CHAN_RECV). */
                    sp--; /* pop the channel — nothing more to pull */
                    VM_PUSH_BOOL(false);
                    VM_NEXT;
                }
                /* Empty, still open: park on the channel's wake future —
                 * same registration a bare recv() uses, so the existing
                 * cancel-set coverage (a terminated task's future-await is
                 * cancelled by velo_task_apply_signal) applies unchanged. */
                velo_future_t *f = velo_chan_recv_future(fch);
                if (f == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->recv_future = f;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                /* The bare-recv twin of the send/recv park's bound-Domain
                 * rule: a live deadline FAILS the wait rather than treating
                 * expiry as "closed" — cancelling cannot make a channel
                 * produce a value or close itself. */
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_RECV);
                    goto done;
                }
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            /* Delivered: leave the channel on the stack for the next pull. */
            VM_PUSH_RESULT_AS(ek, rv);
            VM_PUSH_BOOL(true);
            VM_NEXT;
        }
        VM_OP(CHAN_ASK_TIMED)
        VM_OP(CHAN_ASK) {
            /* `ask(ch, v)` on a request channel. Peek both
             * operands: the opcode re-runs after each park, and only its
             * last pass (the reply taken) consumes them. vm->rq.asking is
             * the phase: NULL = not posted yet, else = waiting on that
             * call's reply.
             *
             * TIMED (`ask(ch, v, timeout=d)`, a timeout ms above the value):
             * both waits are bounded by one absolute deadline armed on the
             * first pass (vm->io_deadline_ns, None arming UINT64_MAX:
             * io_timeout.h) and cleared on every way out; past it the wait
             * ends with the TimeoutError value, a posted call abandoned as
             * the Domain deadline abandons it. */
            const bool atimed = in->op == VELO_OP_CHAN_ASK_TIMED;
            const int toff = atimed ? 1 : 0;
            velo_lang_type_kind_t ek =
                atimed ? VELO_CHAN_ASK_TIMED_KIND(in->arg)
                       : (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            int vw = vm_kind_slots(ek);
            struct velo_chan *ach =
                VM_SLOT_PTR(struct velo_chan, stack[sp - vw - 1 - toff]);
            int64_t atmo = atimed ? stack[sp - 1] : 0;
            if (atimed && vm->rq.asking == NULL &&
                vm->io_deadline_ns == 0) {
                bool anone = velo_lang_timeout_is_none(
                    VELO_CHAN_ASK_TIMED_MAY_BE_NONE(in->arg), atmo);
                if (!anone && !velo_lang_timeout_ok(atmo)) {
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg), "%s",
                             VELO_LANG_FAULT_ASK_TIMEOUT_TEXT);
                    goto done;
                }
                vm->io_deadline_ns = velo_lang_timeout_deadline_ns(
                    anone, atmo, velo_clock_now_ns());
            }
            /* What the ask PUSHES: the reply type's kind, the compiler's row
             * for this site (velo_chunk_rkind). */
            velo_vm_kind_t arow;
            if (!velo_chunk_rkind(chunk, pc - 1, &arow)) {
                vm->io_deadline_ns = 0;
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: an ask site has no result-kind row");
                goto done;
            }
            if (vm->rq.asking == NULL) {
                if (velo_chan_is_closed(ach)) {
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_CHAN_CLOSED;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_ASK_CLOSED);
                    goto done;
                }
                /* RESERVE the slot: an ask is a send, and
                 * placed askers on several cores race it — the locked
                 * reservation keeps a bounded request channel's cap; the
                 * post below consumes it, the build failures give it back.
                 * Refused = full and open: CHAN_SEND's park, verbatim. */
                if (!velo_chan_send_reserve(ach)) {
                    if (atimed && velo_clock_now_ns() >= vm->io_deadline_ns) {
                        goto ask_timed_out; /* nothing posted */
                    }
                    velo_future_t *sf = velo_chan_send_future(ach);
                    if (sf == NULL) {
                        vm->io_deadline_ns = 0;
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    vm->recv_future = sf;
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    if (vm_domain_deadline_expired(vm, nframes,
                                                   &vm->chan_wait_ms)) {
                        vm->io_deadline_ns = 0;
                        rc = VELO_ERROR_LANG_RUNTIME;
                        vm_fault_text(msg, sizeof(msg),
                                      VELO_LANG_FAULT_DEADLINE_SEND);
                        goto done;
                    }
                    if (atimed) {
                        vm_chan_wait_bound(vm, velo_clock_now_ns());
                    }
                    *out_sleep_ms = vm->chan_wait_ms;
                    return VM_OUTCOME_CHAN_RECV;
                }
                int64_t bits = 0;
                void (*dtor)(int64_t) = NULL;
                chan_env_t *env = NULL;
                if (velo_lang_chan_elem_rides_envelope(ek)) {
                    /* CHAN_SEND's by-reference envelope, verbatim: the
                     * call cell carries it exactly as a slot would. */
                    cow_note_t ask_note = {{0}};
                    velo_error_code_t env_rc = chan_env_new(
                        velo_lang_cell_load_as(&stack[sp - vw - toff], ek),
                        chunk->print_types[VELO_CHAN_ASK_TIMED_COUNT(in->arg)],
                        &ask_note, false, &env);
                    if (env_rc == VELO_ERROR_OUT_OF_MEMORY) {
                        velo_chan_send_unreserve(ach);
                        vm->io_deadline_ns = 0;
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    if (env_rc != VELO_SUCCESS) {
                        velo_chan_send_unreserve(ach);
                        vm->io_deadline_ns = 0;
                        rc = VELO_ERROR_LANG_RUNTIME;
                        if (ask_note.what[0] != '\0') {
                            vm_cross_refusal_msg(msg, sizeof(msg),
                                                 "channel element", &ask_note);
                            goto done;
                        }
                        snprintf(msg, sizeof(msg),
                                 "cannot send this value on a channel: a "
                                 "member cannot cross a task boundary (a "
                                 "file, socket, function, channel, or "
                                 "future), a hash/eq method faulted, or OOM");
                        goto done;
                    }
                    bits = (int64_t)(intptr_t)env;
                    dtor = chan_byref_slot_dtor;
                } else {
                    bits = velo_lang_chan_pack(VM_BARE_AT(sp - vw - toff, ek),
                                               ek);
                }
                if (!velo_lang_reqchan_ask_post(&vm->rq, ach, bits,
                                                dtor)) {
                    if (env != NULL) {
                        chan_env_free(env);
                    }
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            if (!velo_future_is_ready(vm->rq.asking)) {
                if (atimed && velo_clock_now_ns() >= vm->io_deadline_ns) {
                    /* Abandon the call, as the Domain deadline below does. */
                    velo_lang_reqstate_ask_abandon(&vm->rq);
                    goto ask_timed_out;
                }
                /* Park on the reply future through the generic
                 * park-on-future slot (the CHAN_RECV park); the receiver's
                 * reply — or its teardown's failure — wakes us. */
                vm->recv_future = vm->rq.asking;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    /* Abandon the call: the slot (or the receiver's
                     * obligation) keeps the future alive, and a late reply
                     * is reclaimed at its last release. */
                    velo_future_release(vm->rq.asking);
                    vm->rq.asking = NULL;
                    vm->io_deadline_ns = 0;
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_REPLY);
                    goto done;
                }
                if (atimed) {
                    vm_chan_wait_bound(vm, velo_clock_now_ns());
                }
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            velo_future_t *af = vm->rq.asking;
            vm->rq.asking = NULL;
            vm->io_deadline_ns = 0;
            sp -= vw + 1 + toff; /* consume the channel, value and timeout */
            if (velo_future_failed(af)) {
                /* a call the channel's close dropped before any
                 * receiver took it says so; the rest ended unanswered. */
                bool not_taken =
                    velo_future_error(af) == VELO_ERROR_CHAN_CLOSED;
                velo_future_release(af);
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              not_taken ? VELO_LANG_FAULT_ASK_NOT_TAKEN
                                        : VELO_LANG_FAULT_ASK_UNANSWERED);
                goto done;
            }
            velo_lang_cell_t rv = velo_lang_cell_none();
            velo_future_get(af, &rv, sizeof(rv));
            /* A by-reference reply rides a holder the future owns (the
             * child-result crossing, result_holder_t); copy it into OUR
             * pools before the asker's reference goes. */
            bool adopted = result_holder_adopt(vm, af, &rv, "channel reply", msg,
                                                sizeof(msg));
            velo_future_release(af);
            if (!adopted) {
                rc = VELO_ERROR_LANG_RUNTIME;
                if (msg[0] == '\0') {
                    snprintf(msg, sizeof(msg),
                             "cannot receive this value from a channel: the "
                             "copy out of the sender's storage failed");
                }
                goto done;
            }
            if (atimed) {
                VM_PUSH_CELL(rv); /* the ok half of `Resp ! TimeoutError` */
            } else {
                VM_PUSH_RESULT_AS((velo_lang_type_kind_t)arow, rv);
            }
            VM_NEXT;
        ask_timed_out: {
            /* Past an ask's deadline, nothing (more) to wait for: the
             * TimeoutError value in place of the operands. */
            vm->io_deadline_ns = 0;
            velo_lang_cell_t tec;
            rc = vm_timeout_error_cell(root, chunk, atmo, &tec, msg,
                                       sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            sp -= vw + 2; /* the channel, the value and the timeout */
            VM_PUSH_CELL(tec);
            VM_NEXT;
        }
        }
        VM_OP(CHAN_REPLY) {
            /* `reply(ch, v)`: answer the call this task's
             * last recv took on ch. arg packs the REPLY type's (kind,
             * print_types offset). Never parks. */
            velo_lang_type_kind_t rk =
                (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            /* The reply rides the call's future as a CELL (DEC-72-S5-3). */
            velo_lang_cell_t v;
            VM_POP_AS_CELL_INTO(rk, v);
            struct velo_chan *rch = VM_POP_PTR(struct velo_chan);
            /* Above a generator frame floor no call is owed:
             * the frame acts for no task (vm_task_owner), so a reply
             * reached through a helper a generator calls faults as on the
             * sub-VM per instance it replaced -- never answers the
             * consumer task's call. */
            velo_future_t *rf =
                vm->gen_floor > 0
                    ? NULL
                    : velo_lang_reqstate_reply_take(&vm->rq, rch);
            if (rf == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_REPLY_NONE);
                goto done;
            }
            /* The reply rides the call's FUTURE, whose payload is a whole
             * cell (a value view), so a two-slot cell needs no
             * envelope here: only a COPY element takes the holder (an
             * `@extern` handle is one, its STRUCT row, whose type-directed
             * copy shares the pointer). */
            if (velo_lang_chan_elem_is_byref(rk)) {
                /* The child-result crossing, verbatim (lang_vm_child_finish):
                 * copy into a holder the FUTURE owns, never into the asker's
                 * pools — the asker copies it out at its take, and a dead
                 * asker's holder is freed at the future's last release. */
                result_holder_t *rh = calloc(1, sizeof(*rh));
                velo_lang_cell_t copy;
                bool ok = rh != NULL;
                if (ok) {
                    rh->type =
                        chunk->print_types[VELO_CONTAINER_COUNT(in->arg)];
                    bool refused = false;
                    ok = result_copy(chan_holder_pools(&rh->holder), v,
                                     rh->type, &copy, &refused, &rh->note);
                    if (!ok && rh->note.what[0] != '\0') {
                        /* behind a PROTOCOL: settle with the
                         * note; the asker's take raises it (adopt) */
                        copy = velo_lang_cell_none();
                        ok = true;
                    }
                    /* A reply crosses as a channel element does: the checker
                     * refuses a REFUSE member in the reply type at the
                     * request channel's annotation, so a
                     * refusal here is a belt. */
                    assert(!refused &&
                           "checker rule drifted: a reply's member crossed a "
                           "REFUSE cell (chan_elem_boundary_ok)");
                }
                if (ok && velo_promise_fulfill_owned(rf, &copy, sizeof(copy),
                                                     rh, result_holder_free)) {
                    rh = NULL; /* the future owns it now */
                } else {
                    /* A failed copy — or a refused resolve, unreachable
                     * while the receiver is the call's one resolver: either
                     * way the asker must not park forever. */
                    (void)velo_promise_fail(rf, VELO_ERROR_LANG_RUNTIME);
                }
                if (rh != NULL) {
                    result_holder_free(rh);
                }
            } else {
                (void)velo_promise_fulfill(rf, &v, sizeof(v));
            }
            velo_future_release(rf);
            VM_PUSH_NONE(); /* reply() evaluates to None */
            VM_NEXT;
        }
        VM_OP(CHAN_RECV_CALL) {
            /* `recv(ch)` on a request channel: CHAN_RECV,
             * plus the obligation. Owing already is a fault BEFORE anything
             * is taken — one pending reply per (task, channel). */
            struct velo_chan *cch = VM_SLOT_PTR(struct velo_chan, stack[sp - 1]);
            velo_lang_type_kind_t ek =
                (velo_lang_type_kind_t)VELO_CONTAINER_KIND(in->arg);
            if (velo_lang_reqstate_owes(&vm->rq, cch)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_RECV_OWED);
                goto done;
            }
            int64_t cell = 0;
            if (!velo_chan_try_recv_raw(cch, &cell)) {
                if (velo_chan_is_closed(cch)) {
                    rc = VELO_ERROR_CHAN_CLOSED;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_CHAN_RECV_CLOSED);
                    goto done;
                }
                /* CHAN_RECV's empty-channel park, verbatim. */
                velo_future_t *f = velo_chan_recv_future(cch);
                if (f == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->recv_future = f;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->chan_wait_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DEADLINE_RECV);
                    goto done;
                }
                *out_sleep_ms = vm->chan_wait_ms;
                return VM_OUTCOME_CHAN_RECV;
            }
            int64_t bits =
                velo_lang_reqstate_accept(&vm->rq, cch, cell);
            velo_lang_cell_t rv = velo_lang_cell_none();
            if (velo_lang_chan_elem_rides_envelope(ek)) {
                chan_env_t *env = (chan_env_t *)(intptr_t)bits;
                bool ok = chan_byref_copy(
                    vm_pools(vm), env->v,
                    chunk->print_types[VELO_CONTAINER_COUNT(in->arg)], &rv,
                    NULL, NULL);
                chan_env_free(env);
                if (!ok) {
                    rc = VELO_ERROR_LANG_RUNTIME; /* see CHAN_RECV */
                    snprintf(msg, sizeof(msg),
                             "cannot receive this value from a channel: "
                             "the copy out of the sender's storage failed");
                    goto done;
                }
            } else {
                rv = velo_lang_cell_of(ek, velo_lang_chan_unpack(bits, ek));
            }
            sp--; /* consume the channel */
            VM_PUSH_RESULT_AS(ek, rv);
            VM_NEXT;
        }
