/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_control.inc -- Control flow and the debugger: JUMP,
 * JUMP_IF_FALSE_BOOL, the scope-mark pair, HALT and BREAK (the
 * patched-instruction re-dispatch).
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

        VM_OP(JUMP)
            pc = (size_t)in->arg;
            VM_NEXT;
        VM_OP(JUMP_IF_FALSE_BOOL) {
            /* De-boxed: the condition is statically bool (a comparison, and/or,
             * or bool var), so read the 0/1 slot directly. */
            if (!VM_POP_BOOL()) {
                pc = (size_t)in->arg;
            }
            VM_NEXT;
        }
        VM_OP(SCOPE_MARK) {
            velo_lang_scope_slots_t t = frame_scope_slots(chunk, locals);
            velo_lang_scope_pools_t sp_pools = vm_scope_pools(vm);
            if (!velo_lang_scope_slots_mark(&t, (size_t)in->arg, &sp_pools)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "scope mark: bad slot %d",
                         (int)in->arg);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(LL_COPY) {
            /* The exit plan keeps this store long-lived (ll_stores): what it
             * keeps must outlive the pass's SCOPE_REWIND. */
            struct velo_lang_string *ps = VM_SLOT_STR(stack[sp - 1]);
            bool outer = false;
            velo_lang_string_pool_t *llp = vm_frame_ll_dest_pool(
                root, frames, nframes, VELO_LL_DSLOT1(in->arg), &outer);
            int32_t mode = VELO_LL_LOW(in->arg);
            /* a value already long-lived: the task's, or, for the frame's
             * own region, a live frame's (this one's, or an outer one's,
             * which outlives it), or any string of the task's string pool
             * when that region is the pool itself (a per-call frame that
             * borrows none, vm_frame_ll_pool): the copy would lie above it */
            bool copy = ps != NULL && ps->owner != NULL &&
                        ps->owner != &root->ll_string_pool &&
                        (outer || ps->owner != &root->ll_frame_pool) &&
                        (outer || llp != &root->string_pool ||
                         ps->owner != &root->string_pool);
            if (copy && mode == 1) {
                const struct velo_lang_dict *pd =
                    VM_SLOT_PTR(struct velo_lang_dict, stack[sp - 2]);
                copy = velo_lang_dict_find(pd, velo_lang_string_value(ps),
                                           NULL) < 0;
            } else if (copy && mode == 2) {
                const struct velo_lang_set *pst =
                    VM_SLOT_PTR(struct velo_lang_set, stack[sp - 2]);
                copy = !velo_lang_set_contains(pst, velo_lang_string_value(ps),
                                               NULL);
            }
            if (copy) {
                struct velo_lang_string *cs = velo_lang_string_new(
                    llp, velo_lang_str_bytes(ps), velo_lang_str_len(ps));
                if (cs == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                stack[sp - 1] = VM_STR_SLOT(cs);
            }
            VM_NEXT;
        }
        VM_OP(LL_CONCAT) {
            /* The value of a long-lived store, built straight in the
             * long-lived pool (ll_placed): N statically-str operands, pushed
             * left to right, copied into one fresh string. */
            size_t n = (size_t)VELO_LL_LOW(in->arg);
            bool outer = false;
            struct velo_lang_string *s = vm_concat_slots(
                vm_frame_ll_dest_pool(root, frames, nframes,
                                      VELO_LL_DSLOT1(in->arg), &outer),
                &stack[sp - (int)n], n);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            sp -= (int)n;
            VM_PUSH_STR(s);
            VM_NEXT;
        }
        VM_OP(LL_ADOPT) {
            /* A CALL scope's rewind follows: the frame's per-call
             * long-lived strings are part of what the call made. */
            vm_frame_ll_adopt(root, &frames[nframes - 1]);
            VM_NEXT;
        }
        VM_OP(LL_DEST) {
            /* One region a destination call names (VELO_INSTR_LL_DESTS): a
             * frame index + 1, read by vm_frame_ll_dest_pool. */
            int64_t v = 0;
            if (in->arg == -1) {
                v = nframes;
            } else if (in->arg >= 0) {
                v = locals[in->arg];
                v = v != 0 ? v : nframes;
            }
            VM_PUSH_INT(v);
            VM_NEXT;
        }
        VM_OP(SCOPE_REWIND) {
            /* Everything the iteration minted is unreachable now — the
             * compiler emits this only for a loop the scope predicate
             * (velo_lang_scope_value_escapes_carrying) proved, and only after the
             * iteration's defers and Domain joins.
             *
             * NOT UNDER A DEBUGGER (the DAP hand-off): the
             * program provably never reads a pass value after its pass, but a
             * debugger can — a stop after the loop (or at the next pass's top,
             * before the binding is rewritten) renders every local slot, and a
             * slot still names the last pass's value. A debugged run keeps
             * every value instead; the memory behaviour of a run under a
             * debugger is not what anyone is measuring. Sessions attach at
             * launch (the shell, REPL and DAP front ends), before any rewind
             * has run. */
            if (velo_lang_debug_attached()) {
                vm->ncarry = 0; /* nothing is freed: every value stays */
                VM_NEXT;
            }
            velo_lang_scope_slots_t t = frame_scope_slots(chunk, locals);
            velo_lang_scope_pools_t sp_pools = vm_scope_pools(vm);
            if (t.slots == NULL || (size_t)in->arg >= t.count) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "scope rewind: bad slot %d",
                         (int)in->arg);
                goto done;
            }
            /* A CARRIED binding (SCOPE_CARRY) whose value this rewind frees
             * keeps it: a string that owns its bytes moves to the next
             * position past the mark and the string pool rewinds past it,
             * uncopied, with its identity; any other (an append's, sharing
             * a buffer the rewind frees) is copied out and minted again
             * after it. One that holds a value from before the mark keeps
             * it. A copy that cannot be made skips this pass's rewind:
             * every value stays live. */
            velo_lang_scope_mark_t m = t.slots[in->arg];
            bool carry_ok = true;
            for (size_t ci = 0; ci < vm->ncarry; ci++) {
                vm->carry[ci].bytes = NULL;
                vm->carry[ci].kept = false;
                const struct velo_lang_string *cs = NULL;
                velo_future_t *cf = vm_carried_future(chunk, locals,
                                                      vm->carry[ci].slot);
                if (cf != NULL) {
                    /* A CARRIED FUTURE: its cell stays pooled past the
                     * rewind, and so does its result (the await's copy of
                     * a str / bytes, kept like a binding's) */
                    vm->carry[ci].kept = velo_lang_future_pool_untrack_since(
                        &vm->futures, t.slots[in->arg].futures, cf);
                    cs = vm_carried_future_str(chunk, vm->carry[ci].slot, cf);
                } else {
                    cs = VM_SLOT_STR(locals[vm->carry[ci].slot]);
                }
                if (!carry_ok || m.string == SIZE_MAX ||
                    !vm_string_minted_since(&vm->string_pool, m.string, cs)) {
                    continue;
                }
                if (velo_lang_string_pool_place(&vm->string_pool, m.string,
                                                cs)) {
                    m.string++;
                    continue;
                }
                size_t clen = velo_lang_str_len(cs);
                char *cb = malloc(clen > 0 ? clen : 1);
                if (cb == NULL) {
                    carry_ok = false;
                    continue;
                }
                if (clen > 0) {
                    memcpy(cb, velo_lang_str_bytes(cs), clen);
                }
                vm->carry[ci].bytes = cb;
                vm->carry[ci].len = clen;
            }
            if (carry_ok) {
                velo_lang_scope_rewind(&sp_pools, &m);
            }
            bool carry_oom = false;
            for (size_t ci = 0; ci < vm->ncarry; ci++) {
                char *cb = vm->carry[ci].bytes;
                vm->carry[ci].bytes = NULL;
                velo_future_t *cf = vm_carried_future(chunk, locals,
                                                      vm->carry[ci].slot);
                if (vm->carry[ci].kept) {
                    /* right after its untrack: the slot is still there */
                    (void)velo_lang_future_pool_track(&vm->futures, cf);
                }
                if (cb == NULL) {
                    continue; /* kept its value */
                }
                struct velo_lang_string *cs =
                    carry_ok && !carry_oom
                        ? velo_lang_string_new(&vm->string_pool, cb,
                                               vm->carry[ci].len)
                        : NULL;
                free(cb);
                if (!carry_ok) {
                    continue; /* no rewind ran: the slot is still live */
                }
                if (cs == NULL) {
                    /* the slot must not keep naming rewound memory: an
                     * empty string until the fault ends the task */
                    carry_oom = true;
                    cs = velo_lang_string_new(&vm->string_pool, NULL, 0);
                }
                if (cf != NULL) {
                    vm_carried_future_set_str(cf, cs);
                } else {
                    locals[vm->carry[ci].slot] =
                        cs != NULL ? VM_STR_SLOT(cs) : 0;
                }
            }
            vm->ncarry = 0;
            if (carry_oom) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SCOPE_CARRY) {
            /* A CARRIED binding's slot, for the SCOPE_REWIND that follows
             * (the compiler emits it nowhere else). */
            if (vm->ncarry >= VELO_LANG_SCOPE_MAX_CARRY) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: more scope carries than a loop has");
                goto done;
            }
            vm->carry[vm->ncarry].slot = in->arg;
            vm->carry[vm->ncarry].bytes = NULL;
            vm->carry[vm->ncarry].len = 0;
            vm->carry[vm->ncarry].kept = false;
            vm->ncarry++;
            VM_NEXT;
        }
        VM_OP(HALT)
            /* the implicit None, at the chunk's return width (ret_wide) */
            ret_val[0] = 0;
            ret_val[1] = 0;
            ret_w = chunk->ret_wide ? 2 : 1;
            ret_stamp = VELO_LT_NONE;
            goto frame_return;
        VM_OP(UNREACHABLE)
            /* A total match's fall-through (vm_ops_control.spec): the
             * checker proved an arm always matches, so arriving here means
             * the totality claim broke -- fault loudly, never continue past
             * the match with the arms' bindings unmade. */
            rc = VELO_ERROR_LANG_RUNTIME;
            vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_MATCH_UNREACHABLE);
            goto done;
        VM_OP(BREAK) {
            /* A DEBUGGER PATCHED THIS SITE (D0 slice 2, DEC-D0-STOP (b)). The
             * compiler never emits this opcode; `arg` indexes the session's
             * table, which holds the only copy of what was
             * here. Whatever this arm decides, the displaced instruction runs
             * before the loop turns over — a breakpoint changes WHEN a program
             * runs, never WHAT it computes. */
            size_t site = pc - 1;
            const velo_instr_t *orig = velo_lang_debug_displaced(in->arg);
            if (orig == NULL) {
                /* The table lost this row while the patch stood — impossible
                 * through the API (clearing restores the instruction, and it
                 * refuses while a task is stopped), so it can only mean the
                 * bytecode was written by something other than the debugger.
                 * Fault rather than execute a byte nobody can name. */
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "a debugger breakpoint outlived its table");
                goto done;
            }
            if (vm->dbg_resume_at1 == site + 1) {
                /* Resuming THROUGH the stop this task already served. */
                vm->dbg_resume_at1 = 0;
            } else {
                /* THE RUN-TIME HALF OF THE NO-PARK FENCE, and it is not
                 * redundant with the set-time one: `no_park` belongs to the
                 * CONTEXT, so an ordinary helper called from `__str__` reaches
                 * here inside a sub-VM that rejects every park, and a NULL
                 * owner means there is no task to park at all (the dunder
                 * sub-VMs, and velo_lang_vm_exec's engine-free path; a
                 * generator frame's run sets no_park).
                 * Refusing to stop is the only safe answer — the flag
                 * exists because rejecting a park AFTER the fact was a
                 * use-after-free — and the session counts the miss so it is
                 * not silent. */
                bool pausable = !vm->no_park && vm->owner != NULL;
                uint64_t tid =
                    pausable ? VELO_TASK_INDEX(vm->owner->base.task_id) : 0;
                /* `in->arg` is still the PATCH index here — the displaced
                 * instruction is not installed until the tail below — and
                 * `nframes` is this VM's live depth, which is what a step
                 * over/out compares against the depth it was issued at (D0
                 * slice 3). */
                if (velo_lang_debug_should_stop(in->arg, tid, pausable,
                                                nframes)) {
                    /* Save the resume point AT the patch, not past it: the
                     * continue re-enters here and this arm's first test is
                     * what tells the two visits apart. */
                    frames[nframes - 1].pc = site;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    vm->dbg_resume_at1 = site + 1;
                    return VM_OUTCOME_PAUSE;
                }
            }
            in = orig;
            goto dispatch;
        }
