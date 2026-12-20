/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_gen.inc -- Lazy generators (GEN_*).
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

        VM_OP(GEN_MAKE) {
            /* a generator METHOD on a None receiver
             * faults HERE, before the instance mints -- the eager form's
             * CALL_METHOD check and wording (VELO_LANG_FAULT_METHOD_ON_NONE_
             * FMT), so the lazy pull does not run a body that never reads
             * `self`. Self is argument 0, under the bound arguments. An
             * enum method's self is a value, never None. */
            const velo_lang_function_t *gmk = &program->functions[in->arg];
            if (gmk->method_of != NULL &&
                gmk->method_of->kind == VELO_AST_STRUCT_DECL) {
                /* self: the first parameter slot (a struct pointer) */
                struct velo_lang_struct *grecv = VM_SLOT_PTR(
                    struct velo_lang_struct,
                    stack[sp - (int)gmk->chunk.param_slots]);
                if (grecv == NULL || velo_lang_struct_decl(grecv) == NULL) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             VELO_LANG_FAULT_METHOD_ON_NONE_FMT,
                             (int)gmk->name_len, gmk->name);
                    goto done;
                }
            }
            velo_lang_gen_t *g = gen_mint(vm, in->arg, stack, &sp,
                                          VELO_GEN_TRACE_LAZY);
            if (g == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_PUSH_PTR(VELO_VM_KIND_GEN, g);
            VM_NEXT;
        }
        VM_OP(GEN_NEXT) {
            /* TOS is the instance; KEEP it (the loop's cursor). A yield
             * pushes the element above it (minted in this vm_state's own
             * pools); exhaustion pops it and jumps to the exit target. The
             * pull RUNS the instance's frame on this vm_state (gen_run):
             * hand it the cursors, re-read the buffers. */
            velo_lang_gen_t *g = VM_SLOT_PTR(velo_lang_gen_t, stack[sp - 1]);
            velo_lang_cell_t elem; /* the FAILED edge's error (a cell) */
            velo_error_code_t gst = VELO_SUCCESS;
            VM_SYNC_FOR_GEN();
            gen_pull_t gpr = gen_pull(vm, g, &elem, &gst);
            VM_RELOAD_BUFFERS();
            switch (gpr) {
            case GEN_PULL_VALUE:
                /* the element at the generator's yield kind (its width):
                 * the latch's slot(s), copied verbatim */
                vm_push_slots(stack, stamps, &sp, vm->gen_yield,
                              gen_chunk(g)->gen_elem_kind);
                break;
            case GEN_PULL_DONE:
                gen_release(vm, g, VELO_GEN_TRACE_WHY_EXHAUST);
                sp -= 1;
                pc = (size_t)in->arg;
                break;
            case GEN_PULL_FAULT:
                /* --trace-gen: the instance ends at its pull's outcome arm
                 * (its record stays for the reaper, which then writes
                 * nothing) -- the native pull site's twin. */
                gen_trace_close(g, VELO_GEN_TRACE_WHY_FAULT);
                rc = gst;
                /* the pull left the fault in this vm_state's diag */
                vm_sub_fault_propagate(vm, &vm->diag, msg, sizeof(msg),
                                         &gen_diag_latched);
                goto done;
            case GEN_PULL_FAILED:
                /* The declared failure of this iteration. Leave the error
                 * VALUE where the element would have gone, raise the flag, and
                 * take the loop's ordinary exit edge -- the GEN_TRY_FAIL the
                 * compiler put at that target routes to the propagate block.
                 *
                 * THE TWO EDGES DO NOT ARRIVE AT THE SAME DEPTH, and an
                 * earlier version of this comment wrongly said they did. With
                 * depth k at this instruction (the instance on top),
                 * exhaustion and `break` leave k-1; this edge leaves k, the
                 * error sitting where the element would have. They RECONVERGE
                 * only at the propagate block's STORE. That is the real
                 * invariant, and it is why NOTHING may be emitted at the exit
                 * target ahead of GEN_TRY_FAIL. */
                /* THE EXIT TARGET MUST BE THE PROPAGATE GUARD. Nothing else
                 * consumes the extra value this edge leaves, so a compiler
                 * that lazily bound a fallible generator WITHOUT emitting the
                 * block does not produce a diagnostic -- it segfaults
                 * (measured, by planting exactly that disagreement). Cheap to
                 * check here, and it turns that class into a message. */
                assert(chunk->code[(size_t)in->arg].op ==
                           VELO_OP_GEN_JUMP_IF_FAILED &&
                       "a fallible pull's exit target must be the propagate "
                       "guard: the compiler lazily bound a fallible generator "
                       "without emitting one");
                gen_release(vm, g, VELO_GEN_TRACE_WHY_FAIL);
                sp -= 1;
                /* the bare error STRUCT (the propagate block WIDENs it) */
                VM_PUSH_CELL_AS(VELO_LT_STRUCT, elem);
                vm->gen_failed = true;
                pc = (size_t)in->arg;
                break;
            case GEN_PULL_PARK:
            default:
                rc = VELO_ERROR_LANG_UNSUPPORTED;
                snprintf(msg, sizeof(msg),
                         "a generator may not suspend (sleep/await/spawn)");
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(GEN_YIELD) {
            /* Latch the value and suspend the generator frame; the
             * consumer's GEN_NEXT hands the latch out before resuming it.
             *
             * A yield is only ever compiled into the generator's OWN chunk
             * body -- never into a function it calls -- so the generator
             * frame is the TOP frame here (the bound the
             * record's spill relies on, docs/generators-design.md §4.2): one
             * above the floor its run raised (gen_run), or a spawned
             * generator's entry frame (floor 0). */
            assert(nframes == vm->gen_floor + 1 &&
                   "GEN_YIELD with a callee frame live: a yield was compiled "
                   "outside its generator's own chunk");
            if (nframes != vm->gen_floor + 1) {
                /* RELEASE-SAFE too: a
                 * generator chunk CALLed as a plain frame (a generator chunk
                 * called as a plain frame; the checker refuses a generator
                 * read as a value) must not
                 * spill a callee's span into the running record. */
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a yield ran outside its generator's own "
                         "frame");
                goto done;
            }
            /* The yielded value's slot(s), at the chunk's yield kind. */
            sp -= vm_kind_slots(chunk->gen_elem_kind);
            vm->gen_yield[0] = stack[sp];
            vm->gen_yield[1] = stack[sp + 1];
            velo_lang_gen_t *gy = vm->gen_running;
            if (gy == NULL) {
                /* A SPAWNED generator's entry frame: it suspends in place
                 * on the child's own vm_state, its harness collecting
                 * (lang_vm_child_run). */
                frames[nframes - 1].pc = pc;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_GEN_YIELD;
            }
            /* THE SPILL: the frame's operand span -- the
             * enclosing loops' cursors, a delegation's inner handle -- goes
             * into the record with its stamps, the resume point with it, and
             * the frame leaves this vm_state's stack. */
            int ybase = frames[nframes - 1].stack_base;
            if (!gen_spill(gy, &stack[ybase],
                           stamps != NULL ? &stamps[ybase] : NULL,
                           sp - ybase)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            gy->pc = pc;
            nframes--;
            vm->sp = ybase;
            vm->nframes = nframes;
            return VM_OUTCOME_GEN_YIELD;
        }
        VM_OP(GEN_JUMP_IF_FAILED)
            /* Guards a fallible for-in's propagate block. Clearing here rather
             * than at the jump keeps the flag's lifetime exactly one loop
             * exit, so a second fallible loop in the same task cannot inherit
             * it. */
            if (vm->gen_failed) {
                vm->gen_failed = false;
                pc = (size_t)in->arg;
            }
            VM_NEXT;
        VM_OP(GEN_FREE) {
            /* A consuming lazy loop left early — a `break`, an outer
             * break/continue, a `return` / `fail`
             * statement, and a `!` propagate edge through the
             * handle copy its loop keeps: unlink and release the record now
             * rather than leave it in the gens pool for the task-end fini
             * reaper. */
            velo_lang_gen_t *g = VM_POP_PTR(velo_lang_gen_t);
            /* The operand is the exit edge's kind (--trace-gen's `why`)
             * and, whether the exit plan CLOSES the
             * abandoned instance first (its armed defers run here, its
             * frame run on this vm_state: sync, then re-read). A fault in a
             * close-time defer is this instruction's. */
            velo_lang_eval_diag_t gfd = {0};
            VM_SYNC_FOR_GEN();
            velo_error_code_t grc = gen_abandon(
                vm, g, (velo_gen_trace_why_t)VELO_GEN_FREE_WHY(in->arg),
                ((uint32_t)in->arg & VELO_GEN_FREE_CLOSE) != 0, &gfd);
            VM_RELOAD_BUFFERS();
            if (grc != VELO_SUCCESS) {
                rc = grc;
                vm_sub_fault_propagate(vm, &gfd, msg, sizeof(msg),
                                         &gen_diag_latched);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(GEN_COLLECT) {
            /* The eager driver every non-for-in FLAT/MODULE use compiles to
             * (the method form routes through OP_CALL_METHOD's runtime
             * branch — same helper). */
            velo_lang_eval_diag_t gdiag = {0};
            VM_SYNC_FOR_GEN();
            velo_error_code_t grc = gen_collect_into(vm, in->arg, pool, &gdiag);
            VM_RELOAD_BUFFERS();
            sp = vm->sp;
            if (grc != VELO_SUCCESS) {
                rc = grc;
                vm_sub_fault_propagate(vm, &gdiag, msg, sizeof(msg),
                                         &gen_diag_latched);
                goto done;
            }
            VM_NEXT;
        }
