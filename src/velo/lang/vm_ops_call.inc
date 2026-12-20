/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_call.inc -- Calls: CALL/CALL_METHOD/CALL_VALUE/RETURN, MAKE_CLOSURE,
 * the native registry (CALL_NATIVE) and the C FFI (EXTERN_CALL/EXTERN_VIEW).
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
 * THE BOUNDARIES: a native and an `@extern`
 * take and return VALUES (native.h's ABI, extern_ffi.c's marshaller are
 * value views); the arms build the argument values from the operand slots
 * by the kinds the call site baked (native_arg_kinds; the descriptor's
 * velo_lang_extern_arg_kinds) and push the result by its static kind. A
 * CALL copies the callee's parameter SLOTS verbatim (the rows are laid out
 * in parameter order at their widths, param_slots).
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

        VM_OP(CALL_NATIVE) {
            int nat = VELO_NATIVE_INDEX(in->arg);
            int argc = VELO_NATIVE_ARGC(in->arg);
            const velo_lang_native_t *nf = velo_lang_native_at(nat);
            if (vm->compile_time && !velo_lang_native_compile_time_ok(nf)) {
                char what[96] = "a native call";
                if (nf != NULL) {
                    snprintf(what, sizeof(what), "'%s%s%s'",
                             nf->module != NULL ? nf->module : "",
                             nf->module != NULL ? "." : "", nf->name);
                }
                VM_COMPILE_TIME_REFUSE(what);
            }
            /* Each argument's baked static kind (de-box A): the slot(s) it
             * occupies and how the value view is built from them; a chunk
             * with no baked kinds cannot be run on the slot VM (an argument
             * of unknown kind has no width). */
            const velo_lang_type_kind_t *akinds =
                chunk->native_arg_kinds != NULL
                    ? &chunk->native_arg_kinds[VELO_NATIVE_OFFSET(in->arg)]
                    : NULL;
            if (akinds == NULL && argc > 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a native call site records no argument "
                         "kinds (an unchecked chunk cannot run)");
                goto done;
            }
            /* A cell-kinded argument's view is a pointer to its cell
             * (DEC-72-S5-1), copied off the stack into ncells so the view
             * outlives any write to the argument's slots. */
            velo_lang_value_t nargs[VELO_LANG_MAX_ARGS];
            velo_lang_cell_t ncells[VELO_LANG_MAX_ARGS];
            int nslots = 0;
            for (int i = 0; i < argc; i++) {
                nslots += vm_kind_slots(akinds[i]);
            }
            sp -= nslots;
            {
                int at = sp;
                for (int i = 0; i < argc; i++) {
                    if (velo_lang_slot_is_cell(akinds[i])) {
                        ncells[i] = VM_CELL_AT(at);
                        nargs[i] = velo_lang_cell_view(&ncells[i]);
                    } else {
                        nargs[i] = VM_BARE_AT(at, akinds[i]);
                    }
                    at += vm_kind_slots(akinds[i]);
                }
            }
            /* add()/remove()/contains() on a struct set dedup via the
             * element's __hash__/__eq__ -- the native reaches them through
             * this EXPLICIT keyed-ops record, drained below. */
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            /* str() may render a struct through its `__str__`: the native
             * reaches the VM through this EXPLICIT render-ops record,
             * drained
             * below. */
            vm_render_ctx_t sctx;
            velo_lang_render_ops_t rops = vm_render_open(&sctx, program, VM_DEPTH);
            velo_lang_native_ctx_t nctx = {.strings = &root->string_pool,
                                           .files = &root->file_pool,
                                           .sockets = &root->socket_pool,
                                           .arrays = &root->array_pool,
                                           .sets = &root->set_pool,
                                           .dicts = &root->dict_pool,
                                           .arg_kinds = akinds,
                                           .keyed = &kops,
                                           .render = &rops,
                                           .error = VELO_SUCCESS};
            velo_lang_value_t out;
            bool okc;
            if (nf->offload != NULL &&
                (in->flags & VELO_INSTR_FILE_PARK) != 0 && !vm->no_park) {
                /* An offload row at a park site: prepare and queue on the
                 * first run, park while the job runs, finish on the re-run
                 * (the arguments stay on the stack until then). */
                const velo_lang_offload_ops_t *ops = nf->offload;
                if (vm->oslot.ctx == NULL) {
                    void *octx = ops->prepare(nargs, (size_t)argc);
                    if (octx == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                        goto done;
                    }
                    if (ops->step != NULL) {
                        velo_lang_offload_begin_steps(&vm->oslot, octx,
                                                      ops->free);
                    } else {
                        velo_lang_offload_begin(&vm->oslot, octx, ops->body,
                                                ops->free, ops->hold);
                    }
                } else if (velo_lang_offload_waits(&vm->oslot)) {
                    /* Woken on the descriptor: read on, in place. */
                    velo_lang_offload_resume(&vm->oslot, ops->body);
                }
                if (velo_lang_offload_waits(&vm->oslot)) {
                    sp += nslots;
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    vm->io_fd = velo_lang_offload_wait_fd(&vm->oslot);
                    vm->io_events = VELO_IO_READ;
                    return VM_OUTCOME_IO_WAIT;
                }
                if (ops->step != NULL &&
                    velo_lang_offload_step(&vm->oslot, ops->step)) {
                    /* A quantum ran and more remains: yield, and step again
                     * on the re-run. */
                    sp += nslots;
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    return VM_OUTCOME_YIELD;
                }
                if (velo_lang_offload_pending(&vm->oslot)) {
                    sp += nslots;
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    vm->file_wait = velo_lang_offload_future(&vm->oslot);
                    return VM_OUTCOME_FILE_JOB;
                }
                vm->file_wait = NULL;
                okc = ops->finish(&nctx, vm->oslot.ctx, &out);
                velo_lang_offload_end(&vm->oslot);
            } else {
                okc = nf->fn(&nctx, nargs, (size_t)argc, &out);
            }
            /* The keyed drain only latches rc/msg; the render fault is read
             * below, after the native's own outcome. */
            bool keyed_ok = vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                           sizeof(msg));
            /* A struct-set method fault takes priority over the native's own
             * report (nat_add reports OOM, nat_set_remove "not in set" — both
             * wrong when the real cause was __hash__/__eq__ raising). */
            if (!keyed_ok) {
                goto done;
            }
            /* What the call PUSHES: the row's fixed kind, or -- for the
             * overload-dependent rows (SAME_NUM, the int()/float() unions,
             * a parking row) -- the compiler's result-kind row for this
             * site (velo_chunk_rkind, S4a). */
            velo_lang_type_kind_t rk;
            switch (nf->ret_kind) {
            case VELO_NAT_RET_INT:
                rk = VELO_LT_INT;
                break;
            case VELO_NAT_RET_FLOAT:
                rk = VELO_LT_FLOAT;
                break;
            case VELO_NAT_RET_STR:
                rk = VELO_LT_STRING;
                break;
            case VELO_NAT_RET_BOOL:
                rk = VELO_LT_BOOL;
                break;
            case VELO_NAT_RET_NONE:
                rk = VELO_LT_NONE;
                break;
            case VELO_NAT_RET_FILE:
                rk = VELO_LT_FILE;
                break;
            case VELO_NAT_RET_SOCKET:
                rk = VELO_LT_SOCKET;
                break;
            case VELO_NAT_RET_CHAR:
                rk = VELO_LT_CHAR;
                break;
            case VELO_NAT_RET_ARRAY:
            case VELO_NAT_RET_DECLARED_ARRAY:
                rk = VELO_LT_ARRAY;
                break;
            case VELO_NAT_RET_RECV:
                rk = argc > 0 ? akinds[0] : VELO_LT_ANY;
                break;
            case VELO_NAT_RET_FILE_EU:
            case VELO_NAT_RET_SOCKET_EU:
            case VELO_NAT_RET_INT_EU_IO:
                rk = VELO_LT_ERRUNION;
                break;
            default: {
                velo_vm_kind_t row;
                if (!velo_chunk_rkind(chunk, pc - 1, &row)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "internal: native '%s' has no result-kind row",
                             nf->name);
                    goto done;
                }
                rk = (velo_lang_type_kind_t)row;
                break;
            }
            }
            if (!okc) {
                int32_t eu_decl =
                    nf->ret_kind == VELO_NAT_RET_FILE_EU ||
                            nf->ret_kind == VELO_NAT_RET_SOCKET_EU ||
                            nf->ret_kind == VELO_NAT_RET_INT_EU_IO
                        ? chunk->eu_ioerror
                    : nf->ret_kind == VELO_NAT_RET_INT_EU_STR ||
                            nf->ret_kind == VELO_NAT_RET_FLOAT_EU_STR
                        ? chunk->eu_valueerror
                        : -1;
                if (nctx.expected && eu_decl >= 0 &&
                    nf->ret_kind == VELO_NAT_RET_INT_EU_IO) {
                    /* sock_write: arg[0] is the Socket, not
                     * an "address attempted" like connect/listen's arg[0] --
                     * there is nothing meaningful to put in the path field
                     * of an already-open socket's failure, so it is always
                     * the empty string (vm_sock_ioerror's doc comment). */
                    velo_lang_cell_t iov;
                    if (!vm_sock_ioerror(root, chunk, nctx.error, &iov, &rc,
                                         msg, sizeof(msg))) {
                        goto done;
                    }
                    VM_PUSH_CELL(iov);
                    VM_NEXT;
                }
                if (nctx.expected && eu_decl >= 0) {
                    /* The EXPECTED half of `<ok> ! IoError`: construct the
                     * error VALUE {path, code} against the baked ambient
                     * decl — the address argument is a[0]. `listen(port)`
                     * passes an INT there; the path field is a str, so render
                     * the port ("the address you tried") — both backends must
                     * render it identically (the native wrapper mirrors
                     * this). Which of the two the argument IS comes from its
                     * baked STATIC kind, never its tag. The
                     * union is the pair: {STRUCT, the error}. */
                    const velo_ast_node_t *io = chunk->sdecls[eu_decl];
                    struct velo_lang_struct *e = velo_lang_struct_new(
                        &root->struct_pool, vm_layout_of_decl(root, io));
                    if (e == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                        goto done;
                    }
                    if (velo_lang_native_arg_kind(&nctx, 0) == VELO_LT_INT) {
                        char pb[24];
                        int pl = snprintf(pb, sizeof pb, "%lld",
                                          (long long)nargs[0].as.i);
                        struct velo_lang_string *ps = velo_lang_string_new(
                            &root->string_pool, pb, (size_t)pl);
                        if (ps == NULL) {
                            rc = VELO_ERROR_OUT_OF_MEMORY;
                            vm_fault_text(msg, sizeof(msg),
                                          VELO_LANG_FAULT_OOM);
                            goto done;
                        }
                        velo_lang_struct_set_cell(
                            e, 0,
                            velo_lang_cell_make(VELO_LANG_STRING,
                                                velo_lang_string_value(ps)));
                    } else {
                        /* the path/host argument */
                        velo_lang_struct_set_cell(
                            e, 0,
                            velo_lang_cell_make(VELO_LANG_STRING, nargs[0]));
                    }
                    velo_lang_struct_set_cell(
                        e, 1,
                        velo_lang_cell_make(
                            VELO_LANG_INT,
                            velo_lang_int((int64_t)nctx.error)));
                    VM_PUSH_CELL(velo_lang_cell_make(
                        VELO_LANG_STRUCT, velo_lang_struct_value(e)));
                    VM_NEXT;
                }
                rc = nctx.error;
                snprintf(msg, sizeof(msg), "%s", nctx.msg);
                goto done;
            }
            if (sctx.err != VELO_SUCCESS) { /* a struct's __str__ faulted */
                rc = sctx.err;
                vm_sub_fault_propagate(vm, &sctx.fault, msg, sizeof(msg),
                                       &gen_diag_latched);
                goto done;
            }
            if (velo_lang_slot_is_cell(rk)) {
                /* A fallible row's OK half: a native's result is always
                 * BARE (native.h), widened here by the row's ok kind. */
                velo_lang_type_kind_t okk = VELO_LT_INT;
                if (!vm_native_ok_kind(nf, &okk)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "internal: native '%s' has a cell result row "
                             "with no ok kind",
                             nf->name);
                    goto done;
                }
                VM_PUSH_CELL(velo_lang_cell_of(okk, out));
            } else {
                VM_PUSH_BARE(rk, out);
            }
            VM_NEXT;
        }
/* In a World an @extern not declared contained faults its caller right
 * before the call or dispatch, past every other refusal, as the emitted
 * wrappers do (DEC-TEST-36 (a)). */
#define VM_EXTERN_WORLD_CHECK()                                                \
    do {                                                                       \
        if (!desc->contained &&                                                \
            velo_lang_extern_world_refused(desc->symbol)) {                    \
            rc = VELO_ERROR_LANG_RUNTIME;                                      \
            snprintf(msg, sizeof(msg), VELO_LANG_FAULT_EXTERN_WORLD_FMT,       \
                     desc->symbol);                                            \
            goto done;                                                         \
        }                                                                      \
    } while (0)
        VM_OP(EXTERN_CALL) {
            /* Unconditional on runtime class and pre-dispatch: calling into
             * host C from a macro's compile-time evaluation is never safe,
             * whether or not the call can park (`no_park` below gates only
             * the park). */
            VM_COMPILE_TIME_REFUSE("an '@extern' call");
            int ext = VELO_EXTERN_INDEX(in->arg);
            int argc = VELO_EXTERN_ARGC(in->arg);
            if (program == NULL || (size_t)ext >= program->nexterns) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "@extern: no binding %d", ext);
                goto done;
            }
            /* Cast away const only for the descriptor's lazily-built libffi
             * cache (a memoization of the const program's binding — the dlopen
             * handle + prepared cif built on the first call). */
            velo_lang_extern_desc_t *desc =
                (velo_lang_extern_desc_t *)&program->externs[ext];
            /* The argument VALUES, rebuilt from the operand slots by the
             * descriptor's velo-facing kinds (the ONE walk extern_marshal
             * makes) on EVERY pass: the operands stay on the stack across a
             * complex-runtime park (vm->sp saved WITH them), so the resume
             * rebuilds the same values -- the job holds its own marshalled
             * copies, and the result's write-back reaches the velo objects
             * through the pointers these values carry. */
            velo_lang_value_t xargs[VELO_EXTERN_MAX_PARAMS];
            velo_lang_type_kind_t xkinds[VELO_EXTERN_MAX_PARAMS];
            size_t nx = velo_lang_extern_arg_kinds(desc, xkinds);
            int xslots = 0;
            for (size_t i = 0; i < nx; i++) {
                xslots += vm_kind_slots(xkinds[i]);
            }
            if ((size_t)argc != nx) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "@extern: '%s' takes %zu argument(s), got %d",
                         desc->symbol, nx, argc);
                goto done;
            }
            sp -= xslots;
            {
                int at = sp;
                for (size_t i = 0; i < nx; i++) {
                    /* Every extern argument kind is bare
                     * (a handle is its HANDLE slot, the foreign pointer;
                     * None is the NULL one); the cell arm stays the
                     * codec's width rule for any cell kind. */
                    xargs[i] = velo_lang_slot_is_cell(xkinds[i])
                                   ? velo_lang_cell_payload(VM_CELL_AT(at))
                                   : VM_BARE_AT(at, xkinds[i]);
                    at += vm_kind_slots(xkinds[i]);
                }
            }
            /* What the call PUSHES: the compiler's result-kind row for this
             * site (a C return mapped to its velo type, or the tuple an
             * Out[T] call returns). */
            velo_vm_kind_t xrow;
            if (!velo_chunk_rkind(chunk, pc - 1, &xrow)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: extern '%s' has no result-kind row",
                         desc->symbol);
                goto done;
            }
            velo_lang_type_kind_t xrk = (velo_lang_type_kind_t)xrow;
            velo_lang_value_t out;
            if (desc->runtime == VELO_LANG_EXTERN_RT_NORETURN) {
                /* Fire-and-forget onto a dedicated scheduler it keeps
                 * forever; the call's velo value is None, immediately. */
                velo_future_t *nf = NULL;
                VM_EXTERN_WORLD_CHECK();
                velo_error_code_t ec = velo_lang_extern_dispatch(
                    desc, xargs, argc, &root->string_pool, &nf, NULL, msg,
                    sizeof(msg));
                if (ec != VELO_SUCCESS) {
                    rc = ec;
                    goto done;
                }
                VM_PUSH_CELL_AS(xrk, velo_lang_cell_none());
                VM_NEXT;
            }
            if (desc->runtime == VELO_LANG_EXTERN_RT_COMPLEX) {
                if (vm->no_park) {
                    /* PRE-dispatch, deliberately: this context's driver
                     * rejects every park outcome — but by then a job
                     * would already hold a borrowed str pointer into
                     * pools the rejection frees, and the tier thread
                     * would ffi_call on freed memory (review-reproduced).
                     * Refuse before anything leaves this thread. */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "a runtime=\"complex\" '@extern' cannot be "
                             "called here: a __str__/dunder or generator "
                             "context may not suspend");
                    goto done;
                }
                if (vm->extern_future != NULL) {
                    /* Resuming the park below: this re-run of the SAME
                     * opcode consumes the result (the args are still on
                     * the operand stack — vm->sp was saved WITH them, and
                     * the struct-ptr write-back targets the kept values). */
                    if (!velo_future_is_ready(vm->extern_future)) {
                        /* R1: a bounded block bounds this wait too. On
                         * expiry the deadline is the ANSWER (the recv
                         * rule): the job CANNOT be cancelled — its tier
                         * thread is inside the blocking C call — so the
                         * wait is ABANDONED, not the job. Safe by the
                         * ref discipline (the job holds its OWN future
                         * and task references; ours are released, and
                         * the callbuf is leaked DELIBERATELY — the tier
                         * thread may still be reading it, and freeing
                         * here would trade a bounded leak for a UAF). */
                        if (vm_domain_deadline_expired(vm, nframes,
                                                       &vm->extern_wait_ms)) {
                            velo_lang_extern_dispatch_abandon(
                                vm->extern_job, vm->extern_future);
                            vm->extern_future = NULL;
                            vm->extern_job = NULL;
                            rc = VELO_ERROR_LANG_RUNTIME;
                            snprintf(msg, sizeof(msg),
                                     VELO_LANG_FAULT_DEADLINE_EXTERN_AWAIT_FMT,
                                     (int)strlen(desc->symbol), desc->symbol);
                            goto done;
                        }
                        /* Spurious wake or timer resume with budget left:
                         * park again (re-bounded). */
                        frames[nframes - 1].pc = pc - 1;
                        vm->sp = sp + xslots;
                        vm->nframes = nframes;
                        return VM_OUTCOME_EXTERN_WAIT;
                    }
                    velo_error_code_t ec = velo_lang_extern_dispatch_result(
                        desc, vm->extern_job, vm->extern_future,
                        xargs, &out, &root->string_pool,
                        &root->struct_pool, pool, msg, sizeof(msg));
                    vm->extern_future = NULL;
                    vm->extern_job = NULL;
                    if (ec != VELO_SUCCESS) {
                        rc = ec;
                        goto done;
                    }
                    vm_push_extern_result(stack, stamps, &sp, xrk, out);
                    VM_NEXT;
                }
                /* R1: an ALREADY-expired bounded block refuses the
                 * dispatch outright — cheaper than abandoning a job one
                 * park later, and the cancel-down side effect matches
                 * every other park's expiry. */
                if (vm_domain_deadline_expired(vm, nframes,
                                               &vm->extern_wait_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             VELO_LANG_FAULT_DEADLINE_EXTERN_DISPATCH_FMT,
                             (int)strlen(desc->symbol), desc->symbol);
                    goto done;
                }
                /* First pass: marshal + post, then PARK on the job's
                 * future before anything else runs (the S6a contract).
                 * Re-runs this opcode on wake (pc - 1), with the args
                 * kept on the stack (sp + xslots) so the re-run's own
                 * `sp -= xslots` lands where this pass started. */
                VM_EXTERN_WORLD_CHECK();
                velo_error_code_t ec = velo_lang_extern_dispatch(
                    desc, xargs, argc, &root->string_pool, &vm->extern_future,
                    &vm->extern_job, msg, sizeof(msg));
                if (ec != VELO_SUCCESS) {
                    rc = ec;
                    goto done;
                }
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp + xslots;
                vm->nframes = nframes;
                return VM_OUTCOME_EXTERN_WAIT;
            }
            VM_EXTERN_WORLD_CHECK();
            velo_error_code_t ec = velo_lang_extern_call(
                desc, xargs, argc, &out, &root->string_pool,
                &root->struct_pool, pool, &root->emit_ctx, msg, sizeof(msg));
            if (ec != VELO_SUCCESS) {
                rc = ec;
                goto done;
            }
            vm_push_extern_result(stack, stamps, &sp, xrk, out);
            VM_NEXT;
        }
#undef VM_EXTERN_WORLD_CHECK
        VM_OP(EXTERN_VIEW) {
            /* Read one member of an `@extern` view's POINTEE: arg packs
             * (byte offset << 8 | velo_extern_ctype_t). The base is an
             * `@extern` handle: one bare HANDLE slot, the foreign pointer,
             * or None (a NULL pointer) -- no pointee is a
             * fault, not a value. Reads go through memcpy: the offset model
             * guarantees alignment for the REAL C struct, but memcpy keeps
             * the access strict-aliasing clean at every width. */
            sp -= 1;
            velo_lang_value_t base = VM_BARE_AT(sp, VELO_LT_HANDLE);
            if (base.as.handle == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_EXTERN_VIEW_NONE_HANDLE);
                goto done;
            }
            const char *vp = (const char *)base.as.handle + (in->arg >> 8);
            switch ((velo_extern_ctype_t)(in->arg & 0xFF)) {
            case VELO_EXTERN_I8: {
                int8_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT((int64_t)v); /* sign-extended, deliberately */
                break;
            }
            case VELO_EXTERN_I16: {
                int16_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_I32: {
                int32_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_U8: {
                uint8_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_U16: {
                uint16_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_U32: {
                uint32_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_LONG: { /* C long: the target ABI's width */
                long v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            case VELO_EXTERN_ULONG: {
                unsigned long v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT((int64_t)v);
                break;
            }
            case VELO_EXTERN_F32: {
                float v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_F64(v);
                break;
            }
            case VELO_EXTERN_F64: {
                double v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_F64(v);
                break;
            }
            case VELO_EXTERN_STR: {
                const char *cs;
                memcpy((void *)&cs, vp, sizeof cs);
                if (cs == NULL) {
                    cs = ""; /* a NULL C string reads as "" (the boundary's
                                str-return convention) */
                }
                struct velo_lang_string *s =
                    velo_lang_string_new(&root->string_pool, cs, strlen(cs));
                if (s == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                VM_PUSH_STR(s);
                break;
            }
            default: { /* I64 / U64 / INT — one 8-byte integer read */
                int64_t v;
                memcpy(&v, vp, sizeof v);
                VM_PUSH_INT(v);
                break;
            }
            }
            VM_NEXT;
        }
        VM_OP(MAKE_CLOSURE) {
            /* arg = fn_index<<8 | ncaptures; the N captured values sit on the
             * stack (capture order) at their kinds' widths. Mint a function
             * value binding them. */
            if (program == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "call requires a compiled program");
                goto done;
            }
            int fn_index = in->arg >> 8;
            int nc = in->arg & 0xFF;
            const velo_lang_function_t *mkfn = &program->functions[fn_index];
            if (nc == 0) {
                /* Capture-less: the program's STATIC record (closure.h) -- no mint. The compiler allocated it. */
                assert(mkfn->value_record != NULL);
                VM_PUSH_PTR(VELO_LT_FUNC, mkfn->value_record);
                VM_NEXT;
            }
            /* The record, bump-minted in the struct arena by the lambda's
             * capture layout; each capture's slot(s) copied verbatim into the
             * block (the capture codec IS the stack's: a bare kind its 8
             * bytes, a cell its inline pair, closure.h). */
            const velo_lang_struct_layout_t *cly = mkfn->capture_layout;
            assert(cly != NULL && cly->nfields == (uint32_t)nc);
            struct velo_lang_closure *cl =
                velo_lang_closure_new(&root->struct_pool, cly, fn_index);
            if (cl == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            int cslots = 0;
            for (int i = 0; i < nc; i++) {
                cslots += vm_kind_slots(cly->kinds[i]);
            }
            sp -= cslots;
            {
                int at = sp;
                for (int i = 0; i < nc; i++) {
                    int w = vm_kind_slots(cly->kinds[i]);
                    memcpy((char *)cl->slots + cly->offsets[i], &stack[at],
                           (size_t)w * sizeof(int64_t));
                    at += w;
                }
            }
            VM_PUSH_PTR(VELO_LT_FUNC, cl);
            VM_NEXT;
        }
        VM_OP(CALL_VALUE) {
            /* Call a function value: the closure sits below the args' slots.
             * Its captures fill the callee's leading locals, then the args
             * (the leading rows are [captures..., params...] at their
             * widths; the arg records their slot count). */
            if (program == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "call requires a compiled program");
                goto done;
            }
            int cargc = VELO_CALL_VALUE_ARGC(in->arg);
            int cslots = VELO_CALL_VALUE_SLOTS(in->arg);
            const struct velo_lang_closure *cl =
                VM_SLOT_PTR(struct velo_lang_closure, stack[sp - cslots - 1]);
            const velo_lang_function_t *callee =
                &program->functions[cl->fn.index];
            const velo_lang_struct_layout_t *cly = cl->layout;
            int nc = cly != NULL ? (int)cly->nfields : 0;
            if (callee->arity != nc + cargc) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "function expects %d argument(s), got %d",
                         callee->arity - nc, cargc);
                goto done;
            }
            size_t capslots = velo_chunk_param_local(&callee->chunk, (size_t)nc);
            if (capslots + (size_t)cslots != callee->chunk.param_slots) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a function value's arguments occupy %d "
                         "slots, its parameters %zu",
                         cslots, callee->chunk.param_slots - capslots);
                goto done;
            }
            if (VM_DEPTH_REFUSED(in)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_CALL_DEPTH);
                goto done;
            }
            if (nframes >= vm->frames_cap) {
                void *g = vm_grow(vm->frames, &vm->frames_cap, nframes + 1,
                                  sizeof(*vm->frames));
                if (g == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->frames = g;
                frames = g;
            }
            VM_RESERVE_FRAME(&callee->chunk, sp - cslots - 1);
            velo_arena_mark_t cvmark;
            int64_t *cvlocals = frame_locals_alloc(vm, &callee->chunk, &cvmark);
            if (cvlocals == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            uint8_t *cvstamps = frame_lstamps(&callee->chunk, cvlocals);
            (void)cvstamps;
            /* The captures: each slot(s) copied verbatim from the record
             * (the capture codec is the stack's) into its leading row. */
            for (int i = 0; i < nc; i++) {
                size_t row = velo_chunk_param_local(&callee->chunk, (size_t)i);
                int w = vm_kind_slots(cly->kinds[i]);
                memcpy(&cvlocals[row], (const char *)cl->slots + cly->offsets[i],
                       (size_t)w * sizeof(int64_t));
                VM_STAMP_AT(cvstamps, row,
                            w == 2 ? VELO_VM_KIND_CELL : cly->kinds[i]);
                if (w == 2) { /* a bare last capture has no twin row */
                    VM_STAMP_AT(cvstamps, row + 1, VELO_VM_KIND_HI);
                }
            }
            sp -= cslots;
            memcpy(&cvlocals[capslots], &stack[sp],
                   (size_t)cslots * sizeof(int64_t)); /* the call arguments */
#ifndef NDEBUG
            if (stamps != NULL) {
                memcpy(cvstamps + capslots, &stamps[sp], (size_t)cslots);
            }
#endif
            sp -= 1; /* pop the function value (below the args) */
            frames[nframes - 1].pc = pc;
            frames[nframes++] = (vm_frame_t){.chunk = &callee->chunk,
                                             .pc = 0,
                                             .locals = cvlocals,
                                             .locals_mark = cvmark,
                                             .stack_base = sp};
            vm_frame_ll_entered(root, nframes, &callee->chunk, true);
            chunk = &callee->chunk;
            VM_SET_LOCALS(chunk, cvlocals);
            pc = 0;
            VM_NEXT;
        }
        VM_OP(CALL) {
            if (program == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "call requires a compiled program");
                goto done;
            }
            const velo_lang_function_t *callee = &program->functions[in->arg];
            int nslots = (int)callee->chunk.param_slots;
            if ((in->flags & VELO_INSTR_PAR_FILL) != 0 &&
                velo_par_may_fan_out()) {
                velo_lang_eval_diag_t pf = {0};
                const uint8_t *pst = NULL;
#ifndef NDEBUG
                pst = stamps != NULL ? &stamps[sp - nslots] : NULL;
#endif
                if (!vm_par_call(program, callee, &stack[sp - nslots], pst,
                                 VM_DEPTH, &pf)) {
                    rc = pf.error;
                    vm_sub_fault_propagate(vm, &pf, msg, sizeof(msg),
                                           &gen_diag_latched);
                    goto done;
                }
                sp -= nslots;
                VM_PUSH_NONE();
                VM_NEXT;
            }
            /* A destination call's regions sit above the arguments, one per
             * destination parameter (VELO_INSTR_LL_DESTS). */
            int64_t lld[8 * sizeof callee->chunk.ll_dests];
            int nlld = 0;
            if ((in->flags & VELO_INSTR_LL_DESTS) != 0) {
                for (unsigned b = callee->chunk.ll_dests; b != 0; b &= b - 1) {
                    nlld++;
                }
                sp -= nlld;
                memcpy(lld, &stack[sp], (size_t)nlld * sizeof(int64_t));
            }
            if ((in->flags & VELO_INSTR_METHOD_RECV) != 0 &&
                VM_SLOT_PTR(struct velo_lang_struct, stack[sp - nslots]) ==
                    NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), VELO_LANG_FAULT_METHOD_ON_NONE_FMT,
                         (int)callee->name_len, callee->name);
                goto done;
            }
            if (VM_DEPTH_REFUSED(in)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_CALL_DEPTH);
                goto done;
            }
            if (nframes >= vm->frames_cap) {
                void *g = vm_grow(vm->frames, &vm->frames_cap, nframes + 1,
                                  sizeof(*vm->frames));
                if (g == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->frames = g;
                frames = g;
            }
            VM_RESERVE_FRAME(&callee->chunk, sp - nslots);
            velo_arena_mark_t cmark;
            int64_t *clocals = frame_locals_alloc(vm, &callee->chunk, &cmark);
            if (clocals == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            /* The args sit on top of the operand stack: the callee's
             * parameter SLOTS, verbatim (the rows are laid out in parameter
             * order at their widths), moved down into its first locals (this
             * also pops them, leaving the callee a clean stack floor at the
             * current sp). */
            sp -= nslots;
            memcpy(clocals, &stack[sp], (size_t)nslots * sizeof(int64_t));
            /* into the callee's hidden destination locals */
            for (int j = 0; j < nlld; j++) {
                clocals[callee->chunk.ll_dest_base + (uint32_t)j] = lld[j];
            }
#ifndef NDEBUG
            if (stamps != NULL) {
                memcpy(frame_lstamps(&callee->chunk, clocals), &stamps[sp],
                       (size_t)nslots);
            }
#endif
            frames[nframes - 1].pc =
                pc; /* resume here after the callee returns */
            frames[nframes++] = (vm_frame_t){.chunk = &callee->chunk,
                                             .pc = 0,
                                             .locals = clocals,
                                             .locals_mark = cmark,
                                             .stack_base = sp};
            vm_frame_ll_entered(root, nframes, &callee->chunk, true);
            chunk = &callee->chunk;
            VM_SET_LOCALS(chunk, clocals);
            pc = 0;
            VM_NEXT;
        }
        VM_OP(CALL_METHOD) {
            /* Dynamic dispatch: resolve obj.<name>(...) on the receiver's
             * runtime struct type, then set up its frame like a plain CALL.
             * The receiver is the bottom slot of the span (a struct pointer:
             * a cell receiver was NARROWed to its object, compiler.c), the
             * arguments the slots above it (the descriptor's argslots). */
            if (program == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "call requires a compiled program");
                goto done;
            }
            const struct velo_method_call *mc = &chunk->mcalls[in->arg];
            int argc = mc->argc;
            int argslots = mc->argslots;
            struct velo_lang_struct *recv =
                VM_SLOT_PTR(struct velo_lang_struct, stack[sp - argslots]);
            /* The receiver is checker-typed struct/protocol; a None (NULL
             * object pointer) receiver still faults (no method on None) — check
             * the pointer FIRST so a None never reaches the ->decl deref. */
            if (recv == NULL || velo_lang_struct_decl(recv) == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         VELO_LANG_FAULT_METHOD_ON_NONE_FMT,
                         (int)mc->name_len, mc->name);
                goto done;
            }
            const velo_lang_function_t *callee = NULL;
            int callee_idx = -1;
            for (size_t f = 0; f < program->count; f++) {
                const velo_lang_function_t *cand = &program->functions[f];
                if (cand->method_of == velo_lang_struct_decl(recv) &&
                    cand->name_len == mc->name_len &&
                    memcmp(cand->name, mc->name, mc->name_len) == 0) {
                    callee = cand;
                    callee_idx = (int)f;
                    break;
                }
            }
            if (callee == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "%.*s has no method '%.*s'",
                         (int)velo_lang_struct_decl(recv)->text_len,
                         velo_lang_struct_decl(recv)->text, (int)mc->name_len,
                         mc->name);
                goto done;
            }
            /* Defensive: the checker guarantees this, but a hand-built chunk
             * (and a future protocol receiver) could reach here — a
             * mismatch would overflow the callee's locals below. The SLOTS
             * must agree too: a protocol's implementors share
             * one signature, so one width. */
            if (callee->arity != argc ||
                callee->chunk.param_slots != (size_t)argslots) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "method '%.*s' expects %d argument(s), got %d",
                         (int)mc->name_len, mc->name, callee->arity - 1,
                         argc - 1);
                goto done;
            }
            if (callee->chunk.is_generator) {
                /* A generator METHOD at a dynamic call site: its chunk
                 * YIELDS, so a frame call would leak GEN_YIELD into this
                 * dispatch — collect inline instead (the eager driver; a
                 * protocol receiver may mix generator and plain
                 * implementors behind one List[T] signature, which is why
                 * the decision lives at RUNTIME resolution). Lazy pulling
                 * of a method is the compile-time path (a concrete
                 * receiver resolves the method statically into GEN_MAKE). */
                velo_lang_eval_diag_t gdiag = {0};
                VM_SYNC_FOR_GEN();
                velo_error_code_t grc =
                    gen_collect_into(vm, callee_idx, pool, &gdiag);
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
            if (fn_is_derived_dunder(callee) && vm_struct_carried(recv) &&
                (argc == 1 || stack[sp - 1] != 0)) {
                /* A @derive'd `__eq__`/`__hash__`/`__str__`: the shared
                 * routine over the receiver's layout (velo/lang/cgstruct.h),
                 * no frame. A derived `__eq__` against a None
                 * argument, or a layout the routine does not carry, runs its
                 * chunk below (the former faults on the first field read, as
                 * it always did). The argument is checker-typed struct and a
                 * None is the NULL object pointer, read exactly as the
                 * receiver check above reads it -- no tag read. */
                vm_render_ctx_t dctx = {.program = program,
                                        .err = VELO_SUCCESS,
                                        .depth = VM_DEPTH};
                velo_lang_value_t dres;
                if (!vm_derived_method_call(
                        &dctx, callee, recv,
                        argc == 2
                            ? VM_SLOT_PTR(struct velo_lang_struct, stack[sp - 1])
                            : NULL,
                        &root->string_pool, &dres)) {
                    rc = dctx.err;
                    vm_sub_fault_propagate(vm, &dctx.fault, msg, sizeof(msg),
                                           &gen_diag_latched);
                    goto done;
                }
                sp -= argslots;
                /* `__hash__` -> int, `__eq__` -> bool, `__str__` -> str */
                VM_PUSH_BARE(callee->name_len == 8   ? VELO_LT_INT
                             : callee->name_len == 6 ? VELO_LT_BOOL
                                                     : VELO_LT_STRING,
                             dres);
                VM_NEXT;
            }
            if (VM_DEPTH_REFUSED(in)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_CALL_DEPTH);
                goto done;
            }
            if (nframes >= vm->frames_cap) {
                void *g = vm_grow(vm->frames, &vm->frames_cap, nframes + 1,
                                  sizeof(*vm->frames));
                if (g == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                vm->frames = g;
                frames = g;
            }
            VM_RESERVE_FRAME(&callee->chunk, sp - argslots);
            velo_arena_mark_t cmark;
            int64_t *clocals = frame_locals_alloc(vm, &callee->chunk, &cmark);
            if (clocals == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            sp -= argslots;
            memcpy(clocals, &stack[sp], (size_t)argslots * sizeof(int64_t));
#ifndef NDEBUG
            if (stamps != NULL) {
                memcpy(frame_lstamps(&callee->chunk, clocals), &stamps[sp],
                       (size_t)argslots);
            }
#endif
            frames[nframes - 1].pc = pc;
            frames[nframes++] = (vm_frame_t){.chunk = &callee->chunk,
                                             .pc = 0,
                                             .locals = clocals,
                                             .locals_mark = cmark,
                                             .stack_base = sp};
            vm_frame_ll_entered(root, nframes, &callee->chunk, true);
            chunk = &callee->chunk;
            VM_SET_LOCALS(chunk, clocals);
            pc = 0;
            VM_NEXT;
        }
        VM_OP(RETURN)
            ret_w = 1;
            ret_val[0] = stack[--sp];
            ret_stamp = stamps != NULL ? stamps[sp] : 0;
            goto frame_return;
        VM_OP(RETURN_W)
            ret_w = 2;
            sp -= 2;
            ret_val[0] = stack[sp];
            ret_val[1] = stack[sp + 1];
            goto frame_return;
