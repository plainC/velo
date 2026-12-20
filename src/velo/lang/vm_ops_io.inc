/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_io.inc -- the file, socket and TLS libraries: IO_READ/IO_WRITE, PRINT,
 * the SOCK_* arms and TLS_STEP -- every arm that can park on an fd.
 *
 * THE SLOTS: a File / Socket is a pointer slot (NULL = None),
 * a str its body, an int / timeout its slot; a TLS ctx or session is an
 * `@extern` handle, its bare HANDLE slot (velo_lang_vm_tls_step_shape names every TLS operand's kind). A `T ! IoError` / `T ! TlsError` result is the
 * two-slot union cell (VM_PUSH_CELL of a cell the arm tags). The operands of a
 * parking arm stay on the stack across the park; sp moves only at the end.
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

        VM_OP(IO_READ) {
            VM_COMPILE_TIME_REFUSE("a file read");
            /* Cooperative read: the File stays on the stack; drive it and park
             * on the fd if it would block (re-running this opcode on resume,
             * like CHAN_RECV). arg = 0 readline / 1 read-all / 2 lines /
             * 3 read(f, n) (stack [File, n]). */
            const bool bounded = in->arg == 3;
            struct velo_lang_file *f = VM_SLOT_PTR(struct velo_lang_file,
                                                   stack[bounded ? sp - 2 : sp - 1]);
            if (bounded && stack[sp - 1] <= 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "%s", VELO_LANG_FAULT_READ_MAX_TEXT);
                goto done;
            }
            /* With no pipe latch a read is no park either: it waits in place,
             * as natively (velo_lang_file_drive_blocking). */
            velo_file_step_t step =
                VM_FILE_PARKS
                    ? (bounded ? velo_lang_file_need_chunk(
                                     f, (size_t)stack[sp - 1], VM_FILE_OFFLOAD)
                       : in->arg == 0
                           ? velo_lang_file_need_line(f, VM_FILE_OFFLOAD)
                           : velo_lang_file_need_all(f, VM_FILE_OFFLOAD))
                : bounded ? velo_lang_file_drive_chunk_blocking(
                                f, (size_t)stack[sp - 1])
                          : velo_lang_file_drive_blocking(f, in->arg == 0);
            if (step == VELO_FILE_WOULDBLOCK) {
                VM_PIPE_NO_PARK_FAULT(f);
                VM_FILE_PARK_WAIT(f, f->reader.fd, VELO_IO_READ);
            }
            vm->file_wait = NULL; /* the park, if any, is over */
            if (step == VELO_FILE_ERROR) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_READ_ERROR);
                goto done;
            }
            const size_t want = bounded ? (size_t)stack[sp - 1] : 0;
            sp -= bounded ? 2 : 1; /* consume the File (and n) */
            const char *base = NULL;
            size_t blen = 0;
            if (bounded) {
                velo_lang_file_take_chunk(f, want, &base, &blen);
            } else if (in->arg == 0) {
                velo_lang_file_take_line_nl(f, &base, &blen);
            } else {
                velo_lang_file_take_rest(f, &base, &blen);
                /* Copied below: nothing here points into the buffer. */
                f->rest_out = false;
            }
            if (in->arg == 2) { /* lines(): a list[str] */
                struct velo_lang_list *list = velo_lang_build_lines(
                    &root->pool, &root->string_pool, base, blen);
                if (list == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                VM_PUSH_PTR(VELO_LT_LIST, list);
            } else { /* read() / readline(): a str */
                struct velo_lang_string *s =
                    velo_lang_string_new(&root->string_pool, base, blen);
                if (s == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                VM_PUSH_STR(s);
            }
            VM_NEXT;
        }
        VM_OP(IO_WRITE) {
            VM_COMPILE_TIME_REFUSE("a file write");
            /* Stack: [File, str]. Stage the str (on fresh entry), then drain it
             * to the fd cooperatively — park on POLLOUT if it would block,
             * re-running this opcode on resume (like IO_READ). */
            const struct velo_lang_string *sv = VM_SLOT_STR(stack[sp - 1]);
            struct velo_lang_file *f =
                VM_SLOT_PTR(struct velo_lang_file, stack[sp - 2]);
            if (!velo_lang_file_writable(f)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE);
                goto done;
            }
            VM_FILE_SETTLE(f, VELO_LANG_FAULT_FILE_WRITE_ERROR);
            if (!VM_FILE_RESUMING(f) &&
                f->writer.sent >= f->writer.len) { /* fresh: stage the bytes */
                if (velo_lang_file_write(f, velo_lang_str_bytes(sv),
                                         velo_lang_str_len(sv)) !=
                    VELO_SUCCESS) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            velo_file_step_t step = VM_FILE_OFFLOAD
                                        ? velo_lang_file_write_step_park(f)
                                        : velo_lang_file_write_step(f);
            VM_FILE_WRITE_NO_LATCH_WAIT(f, step);
            VM_FILE_WRITE_ENDING(f, step);
            if (step == VELO_FILE_WOULDBLOCK) {
                VM_PIPE_NO_PARK_FAULT(f);
                VM_FILE_PARK_WAIT(f, f->writer.fd, VELO_IO_WRITE);
            }
            vm->file_wait = NULL; /* the park, if any, is over */
            if (step == VELO_FILE_ERROR) {
                VM_PIPE_BROKEN_ENDS_WRITER(f->pipe && errno == EPIPE);
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_WRITE_ERROR);
                goto done;
            }
            size_t wrote = f->writer.len;
            sp -= 2; /* consume File + str */
            VM_PUSH_INT((int64_t)wrote);
            VM_NEXT;
        }
        VM_OP(STR_RENDER) {
            /* str() of a container: the text a print of the same value
             * writes, through the same walker (vm_render_open) and the
             * type/descriptor baked beside the print sites. */
            size_t off = (size_t)in->arg;
            if (chunk->print_types == NULL || chunk->print_descs == NULL ||
                off >= chunk->nprint_types) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a str() render records no value type "
                         "(an unchecked chunk cannot run)");
                goto done;
            }
            velo_lang_type_kind_t sk =
                velo_lang_slot_kind_of_type(chunk->print_types[off]);
            velo_lang_value_t sv = VM_VIEW_AT(sp - 1, sk);
            static const velo_cgstr no_end = {"", 0};
            char *sline = NULL;
            size_t slen = 0;
            vm_render_ctx_t sctx;
            velo_lang_render_ops_t sops = vm_render_open(&sctx, program, VM_DEPTH);
            bool sok = velo_lang_render_line(&sline, &slen, &sops, &sv,
                                             &chunk->print_descs[off], 1, NULL,
                                             &no_end);
            if (sctx.err != VELO_SUCCESS) { /* a struct's __str__ faulted */
                if (sok) {
                    velo_memory_budget_free(sline);
                }
                rc = sctx.err;
                vm_sub_fault_propagate(vm, &sctx.fault, msg, sizeof(msg),
                                       &gen_diag_latched);
                goto done;
            }
            if (!sok) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            sp -= 1;
            struct velo_lang_string *so =
                velo_lang_string_new(&root->string_pool, sline, slen);
            velo_memory_budget_free(sline);
            if (so == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_STR(so);
            VM_NEXT;
        }
        VM_OP(PRINT) {
            VM_COMPILE_TIME_REFUSE("'print'");
            /* Stack: [arg0, …, argN-1, sep, end, target, flush?]; sep and end =
             * a str or None (the default); target = a File (file=) or None
             * (the print stream); `flush=` (VELO_PRINT_FLUSH) flushes the
             * line's stream once the line is out. The print stream renders
             * blocking; a File renders into the write buffer then drains
             * cooperatively (parking on POLLOUT). */
            int argc = VELO_PRINT_ARGC(in->arg);
            int pflush_slot = VELO_PRINT_HAS_FLUSH(in->arg) ? 1 : 0;
            bool pflush = pflush_slot != 0 && stack[sp - 1] != 0;
            /* The render descriptors of the print args, baked into the chunk
             * beside their static types (de-box D); the
             * types also say each argument's WIDTH (S4d), so a chunk with no
             * baked types cannot be printed from on the slot VM. */
            const velo_lang_render_desc_t *const *pdescs =
                chunk->print_descs != NULL
                    ? &chunk->print_descs[VELO_PRINT_OFFSET(in->arg)]
                    : NULL;
            const velo_lang_type_t *const *ptypes =
                chunk->print_types != NULL
                    ? &chunk->print_types[VELO_PRINT_OFFSET(in->arg)]
                    : NULL;
            if (ptypes == NULL && argc > 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a print site records no argument types "
                         "(an unchecked chunk cannot run)");
                goto done;
            }
            /* The argument VALUES, rebuilt from their slots by their static
             * kinds (the render boundary is a value view, DEC-72-S4-10). */
            velo_lang_value_t pbuf[32];
            velo_lang_value_t *pargs =
                argc <= 32 ? pbuf : malloc((size_t)argc * sizeof(*pargs));
            if (pargs == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            int pslots = 0;
            for (int i = 0; i < argc; i++) {
                pslots += vm_kind_slots(velo_lang_slot_kind_of_type(ptypes[i]));
            }
            int top = sp - pflush_slot; /* past the target */
            int base = top - 3 - pslots;
            {
                int at = base;
                for (int i = 0; i < argc; i++) {
                    velo_lang_type_kind_t pk =
                        velo_lang_slot_kind_of_type(ptypes[i]);
                    /* a cell kind's view is its pair's address (the
                     * render walker reads through it, DEC-72-S5-1): the
                     * arguments stay on this stack across the render */
                    pargs[i] = VM_VIEW_AT(at, pk);
                    at += vm_kind_slots(pk);
                }
            }
            struct velo_lang_file *target =
                VM_SLOT_PTR(struct velo_lang_file, stack[top - 1]);
            /* `end=` and `sep=` (None = the default): the str objects. */
            const velo_cgstr *pend =
                VM_SLOT_PTR(const velo_cgstr, stack[top - 2]);
            const velo_cgstr *psep =
                VM_SLOT_PTR(const velo_cgstr, stack[top - 3]);
            /* The `file=` target is None (the stdout slot) or a File; None is
             * the NULL object pointer. Both backends write through
             * print_stream.h's writers, so a slot means one thing to both. */
            if (target == NULL && velo_stdio_pending_fd() >= 0) {
                /* A resume: the line went out or pends, never re-render. */
                if (pargs != pbuf) {
                    free(pargs);
                }
                velo_stdio_step_t pstep = velo_stdio_drain();
                VM_SLOT_WRITE_SETTLE(pstep);
                if (pflush) {
                    pstep = velo_lang_print_flush(NULL);
                    VM_SLOT_WRITE_SETTLE(pstep);
                }
                sp = base;
                VM_PUSH_NONE();
                VM_NEXT;
            }
            if (target == NULL) {
                vm_render_ctx_t rctx;
                velo_lang_render_ops_t rops = vm_render_open(&rctx, program, VM_DEPTH);
                /* Stage the line and write it only if no __str__ faulted: a
                 * faulting render writes NOTHING, as the
                 * file= arm below and the C backend do. */
                char *line = NULL;
                size_t plen = 0;
                bool pok = velo_lang_render_line(&line, &plen, &rops, pargs,
                                                     pdescs, (size_t)argc,
                                                     psep, pend);
                if (pargs != pbuf) {
                    free(pargs);
                }
                if (rctx.err != VELO_SUCCESS) { /* a struct's __str__ faulted */
                    if (pok) {
                        velo_memory_budget_free(line);
                    }
                    rc = rctx.err;
                    vm_sub_fault_propagate(vm, &rctx.fault, msg, sizeof(msg),
                                           &gen_diag_latched);
                    goto done;
                }
                if (!pok) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                velo_stdio_step_t pstep = VELO_STDIO_DONE;
                if (plen > 0) {
                    pstep = VM_HAS_PIPE
                                ? velo_lang_print_put_park(line, plen)
                                : velo_lang_print_put(line, plen);
                }
                velo_memory_budget_free(line);
                VM_SLOT_WRITE_SETTLE(pstep);
                if (pflush) {
                    pstep = velo_lang_print_flush(NULL);
                    VM_SLOT_WRITE_SETTLE(pstep);
                }
                sp = base;
                VM_PUSH_NONE();
                VM_NEXT;
            }
            struct velo_lang_file *f = target;
            if (!velo_lang_file_writable(f)) {
                if (pargs != pbuf) {
                    free(pargs);
                }
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE);
                goto done;
            }
            if (!VM_FILE_RESUMING(f) && !velo_lang_file_settle(f)) {
                if (pargs != pbuf) {
                    free(pargs);
                }
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
                goto done;
            }
            if (!VM_FILE_RESUMING(f) &&
                f->writer.sent >= f->writer.len) { /* fresh: render + stage */
                char *buf = NULL;
                size_t len = 0;
                vm_render_ctx_t rctx;
                velo_lang_render_ops_t rops = vm_render_open(&rctx, program, VM_DEPTH);
                bool ok = velo_lang_render_line(&buf, &len, &rops, pargs,
                                                    pdescs, (size_t)argc, psep,
                                                    pend);
                if (pargs != pbuf) {
                    free(pargs);
                }
                if (!ok) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                if (rctx.err != VELO_SUCCESS) { /* a struct's __str__ faulted */
                    velo_memory_budget_free(buf);
                    rc = rctx.err;
                    vm_sub_fault_propagate(vm, &rctx.fault, msg, sizeof(msg),
                                           &gen_diag_latched);
                    goto done;
                }
                char scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
                char *owned;
                size_t tlen;
                const char *text = velo_lang_print_text(
                    buf, len, scratch, sizeof(scratch), &owned, &tlen);
                velo_error_code_t wr =
                    text != NULL ? velo_lang_file_write(f, text, tlen)
                                 : VELO_ERROR_OUT_OF_MEMORY;
                free(owned);
                velo_memory_budget_free(buf);
                if (wr != VELO_SUCCESS) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            } else if (pargs != pbuf) {
                free(pargs); /* a resume: the line is already staged */
            }
            velo_file_step_t step = VM_FILE_OFFLOAD
                                        ? velo_lang_file_write_step_park(f)
                                        : velo_lang_file_write_step(f);
            VM_FILE_WRITE_NO_LATCH_WAIT(f, step);
            VM_FILE_WRITE_ENDING(f, step);
            if (step == VELO_FILE_WOULDBLOCK) {
                VM_PIPE_NO_PARK_FAULT(f);
                /* the stack stays: nothing pops until DONE */
                VM_FILE_PARK_WAIT(f, f->writer.fd, VELO_IO_WRITE);
            }
            vm->file_wait = NULL; /* the park, if any, is over */
            if (step == VELO_FILE_ERROR) {
                VM_PIPE_BROKEN_ENDS_WRITER(f->pipe && errno == EPIPE);
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
                goto done;
            }
            if (pflush) {
                velo_stdio_step_t fstep = velo_lang_print_flush(f);
                VM_PIPE_BROKEN_ENDS_WRITER(fstep == VELO_STDIO_BROKEN);
                if (fstep == VELO_STDIO_ERROR) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);
                    goto done;
                }
            }
            sp = base;
            VM_PUSH_NONE();
            VM_NEXT;
        }
        VM_OP(SOCK_ACCEPT)
        VM_OP(SOCK_RECV) {
            VM_COMPILE_TIME_REFUSE("socket IO");
            /* The Socket stays on the stack; poll its fd and park (re-running
             * this opcode on resume, like IO_READ) until it is readable.
             *
             * ACCEPT ONLY: a `timeout_ms` operand always sits above the
             * Socket -- [Socket, timeout_ms] (@ref VELO_SOCK_ACCEPT_ARG
             * says whether it may be None). SOCK_RECV takes [Socket] alone.
             * A bad timeout faults immediately, before the fd is ever
             * polled, mirroring VELO_OP_SOCK_READ's own ordering. */
            bool is_accept = in->op == VELO_OP_SOCK_ACCEPT;
            int64_t timeout_ms = 0;
            bool no_deadline = false;
            if (is_accept) {
                timeout_ms = stack[sp - 1];
                no_deadline = velo_lang_timeout_is_none(
                    VELO_SOCK_ACCEPT_MAY_BE_NONE(in->arg), timeout_ms);
                if (!no_deadline && !velo_lang_timeout_ok(timeout_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_TIMEOUT_FMT,
                                   "accept");
                    goto done;
                }
            }
            struct velo_lang_socket *s = VM_SLOT_PTR(
                struct velo_lang_socket, stack[is_accept ? sp - 2 : sp - 1]);
            if (is_accept && vm->io_deadline_ns == 0) {
                /* First time this park is reached (not a resume): arm the
                 * absolute deadline once, exactly as VELO_OP_SOCK_READ's own
                 * timed arm does (the SAME vm_state_t field -- a task never
                 * parks on both at once). */
                vm->io_deadline_ns = velo_lang_timeout_deadline_ns(
                    no_deadline, timeout_ms, velo_clock_now_ns());
            }
            int ready = s->fd >= 0 ? velo_ipc_poll_in(s->fd, 0) : -1;
            /* Accept takes the peer before deciding: one that went
             * away first counts as not ready (wait again, same deadline), as
             * velo_cg_sock_accept_try reads it natively. */
            int conn = -1;
            int conn_why = 0;
            if (ready > 0 && is_accept) {
                conn = velo_ipc_accept(s->fd);
                conn_why = conn < 0 ? velo_ipc_accept_failure() : 0;
                if (conn_why == VELO_IPC_ACCEPT_PEER_GONE) {
                    ready = 0;
                }
            }
            if (ready == 0) {
                if (is_accept) {
                    uint64_t now = velo_clock_now_ns();
                    if (now >= vm->io_deadline_ns) {
                        vm->io_deadline_ns = 0;
                        velo_lang_cell_t result;
                        if (chunk->eu_ioerror < 0) {
                            /* The ambient decl is not in the (absent) program, so it was
                             * never synthesized -- stays a fault, the same
                             * posture every other "no decl" arm here takes.
                             */
                            rc = VELO_ERROR_LANG_RUNTIME;
                            snprintf(msg, sizeof(msg), "accept timed out");
                            goto done;
                        }
                        if (!vm_sock_ioerror(root, chunk,
                                             VELO_ERROR_SOCKET_ACCEPT_TIMEOUT,
                                             &result, &rc, msg, sizeof(msg))) {
                            goto done;
                        }
                        sp -= 2; /* consume Socket + timeout */
                        VM_PUSH_CELL(result);
                        VM_NEXT;
                    }
                }
                vm->io_fd = s->fd;
                vm->io_events = VELO_IO_READ;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_IO_WAIT;
            }
            if (ready < 0) {
                if (is_accept) {
                    vm->io_deadline_ns = 0;
                }
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SOCKET_POLL_FAILED);
                goto done;
            }
            if (is_accept) {
                vm->io_deadline_ns = 0;
            }
            velo_lang_cell_t result;
            if (is_accept) {
                if (conn < 0 && chunk->eu_ioerror >= 0 &&
                    conn_why == VELO_IPC_ACCEPT_EXHAUSTED) {
                    /* Out of descriptors or buffers: the EXPECTED half, so a
                     * server backs off. */
                    if (!vm_sock_ioerror(root, chunk, VELO_ERROR_SOCKET_ACCEPT,
                                         &result, &rc, msg, sizeof(msg))) {
                        goto done;
                    }
                    sp -= 2; /* consume Socket + timeout */
                    VM_PUSH_CELL(result);
                    VM_NEXT;
                }
                if (conn < 0) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_SOCK_ACCEPT_FAILED);
                    goto done;
                }
                struct velo_lang_socket *peer =
                    velo_lang_socket_new(&root->socket_pool, conn, false);
                if (peer == NULL) {
                    velo_ipc_close(conn);
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                result =
                    velo_lang_cell_make(VELO_LANG_SOCKET,
                                        velo_lang_socket_value(peer));
            } else { /* SOCK_RECV: read one frame ("" on a clean peer close) */
                char rbuf[VELO_IPC_FRAME_MAX];
                uint32_t rlen = 0;
                int frc = velo_ipc_recv_frame(s->fd, rbuf, sizeof rbuf, &rlen);
                if (frc < 0) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_SOCK_RECV_FAILED);
                    goto done;
                }
                struct velo_lang_string *str = velo_lang_string_new(
                    &root->string_pool, rbuf, frc == 1 ? rlen : 0);
                if (str == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                result = velo_lang_cell_make(VELO_LANG_STRING,
                                             velo_lang_string_value(str));
            }
            sp -= is_accept ? 2 : 1; /* consume Socket [+ timeout] */
            if (is_accept) {
                /* `Socket ! IoError`: the ok half of the union cell */
                VM_PUSH_CELL(result);
            } else {
                VM_PUSH_STR(result.as.str);
            }
            VM_NEXT;
        }
        VM_OP(SOCK_CONNECT) {
            VM_COMPILE_TIME_REFUSE("'connect'");
            /* Faults in the C backend's order (velo_cg_connect_begin): the
             * port, the address, the timeout. On a resume io_connect is set
             * and the operands were judged on first entry. */
            bool has_port = VELO_SOCK_CONNECT_HAS_PORT(in->arg);
            bool has_timeout = VELO_SOCK_CONNECT_HAS_TIMEOUT(in->arg);
            int nops = 1 + (has_port ? 1 : 0) + (has_timeout ? 1 : 0);
            if (vm->io_connect == NULL) {
                int64_t port = has_port ? stack[sp - nops + 1] : 0;
                int64_t timeout_ms = has_timeout ? stack[sp - 1] : 0;
                struct velo_lang_string *addr = VM_SLOT_STR(stack[sp - nops]);
                size_t alen = addr != NULL ? velo_lang_str_len(addr) : 0;
                if (has_port && (port < 1 || port > 65535)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_PORT_RANGE_CONNECT);
                    goto done;
                }
                if (alen >= 256) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    if (has_port) {
                        vm_fault_text(msg, sizeof(msg),
                                      VELO_LANG_FAULT_SOCK_HOST_TOO_LONG);
                    } else {
                        VM_FAULT_NAMED(msg,
                                       VELO_LANG_FAULT_SOCK_PATH_TOO_LONG_FMT,
                                       "connect");
                    }
                    goto done;
                }
                bool no_deadline =
                    has_timeout &&
                    velo_lang_timeout_is_none(
                        VELO_SOCK_CONNECT_MAY_BE_NONE(in->arg), timeout_ms);
                if (has_timeout && !no_deadline &&
                    !velo_lang_timeout_ok(timeout_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_TIMEOUT_FMT,
                                   "connect");
                    goto done;
                }
                char abuf[256];
                if (alen > 0) {
                    memcpy(abuf, velo_lang_str_bytes(addr), alen);
                }
                abuf[alen] = '\0';
                vm->io_connect = velo_lang_socket_connect_begin(
                    &root->socket_pool, abuf, (int)port);
                if (vm->io_connect == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                vm->io_deadline_ns =
                    has_timeout
                        ? velo_lang_timeout_deadline_ns(
                              no_deadline, timeout_ms, velo_clock_now_ns())
                        : 0;
            }
            struct velo_lang_socket *s = vm->io_connect;
            velo_connect_step_t step = velo_lang_socket_connect_step(s);
            velo_error_code_t code = velo_lang_socket_connect_error(step);
            if (step == VELO_CONNECT_WAIT) {
                if (vm->io_deadline_ns == 0 ||
                    velo_clock_now_ns() < vm->io_deadline_ns) {
                    vm->io_fd = velo_connect_wait_fd(s->connecting);
                    vm->io_events = velo_connect_wait_events(s->connecting);
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp;
                    vm->nframes = nframes;
                    return VM_OUTCOME_IO_WAIT;
                }
                code = VELO_ERROR_SOCKET_CONNECT_TIMEOUT;
            }
            vm->io_connect = NULL;
            vm->io_deadline_ns = 0;
            velo_lang_cell_t result;
            if (code == VELO_SUCCESS) {
                result = velo_lang_cell_make(VELO_LANG_SOCKET,
                                             velo_lang_socket_value(s));
            } else {
                bool built = chunk->eu_ioerror >= 0 &&
                             vm_sock_ioerror_at(root, chunk, code,
                                                s->connect_addr, &result, &rc,
                                                msg, sizeof(msg));
                bool no_decl = chunk->eu_ioerror < 0;
                velo_lang_socket_pool_drop(&root->socket_pool, s);
                if (no_decl) {
                    /* The ambient decl is not in the (absent) program: stays
                     * a fault, like SOCK_READ's identical arm. */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg), "connect failed");
                }
                if (!built) {
                    goto done;
                }
            }
            sp -= nops;
            VM_PUSH_CELL(result);
            VM_NEXT;
        }
        VM_OP(SOCK_READ) {
            VM_COMPILE_TIME_REFUSE("socket IO");
            /* Stack: [Socket, max] or, with the has-timeout bit set,
             * [Socket, max, timeout_ms]. A raw
             * unframed read that parks like SOCK_RECV above (poll +
             * VM_OUTCOME_IO_WAIT) but returns `str ! IoError` -- a real read
             * failure is the EXPECTED half (an IoError VALUE), not a fault,
             * unlike SOCK_RECV/SOCK_ACCEPT (error-model.md). A bad max faults
             * immediately, before the fd is ever polled -- mirrors the C
             * backend's ordering (codegen_async_net.c's emit_async_socket_
             * read_park doc comment): a bad max must never block waiting on
             * a peer for a request that can never succeed. A bad timeout
             * faults the same way, before the deadline is even armed. */
            bool has_timeout = VELO_SOCK_READ_HAS_TIMEOUT(in->arg);
            int timeout_idx = sp - 1;
            int max_idx = has_timeout ? sp - 2 : sp - 1;
            int sock_idx = has_timeout ? sp - 3 : sp - 2;
            int64_t timeout_ms = 0;
            bool no_deadline = false;
            if (has_timeout) {
                timeout_ms = stack[timeout_idx];
                no_deadline = velo_lang_timeout_is_none(
                    VELO_SOCK_READ_MAY_BE_NONE(in->arg), timeout_ms);
                if (!no_deadline && !velo_lang_timeout_ok(timeout_ms)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_TIMEOUT_FMT,
                                   VELO_SOCK_READ_IS_BYTES(in->arg)
                                       ? "sock_read_bytes"
                                       : "sock_read");
                    goto done;
                }
            }
            int64_t max = stack[max_idx];
            if (max <= 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_MAX_FMT,
                               VELO_SOCK_READ_IS_BYTES(in->arg)
                                   ? "sock_read_bytes"
                                   : "sock_read");
                goto done;
            }
            struct velo_lang_socket *s =
                VM_SLOT_PTR(struct velo_lang_socket, stack[sock_idx]);
            if (has_timeout && vm->io_deadline_ns == 0) {
                /* First time this park is reached (not a resume): arm the
                 * absolute deadline once, exactly as VELO_OP_SELECT_ARM
                 * arms select_deadline_ns. */
                vm->io_deadline_ns = velo_lang_timeout_deadline_ns(
                    no_deadline, timeout_ms, velo_clock_now_ns());
            }
            int ready = s->fd >= 0 ? velo_ipc_poll_in(s->fd, 0) : -1;
            if (ready == 0) {
                if (has_timeout) {
                    uint64_t now = velo_clock_now_ns();
                    if (now >= vm->io_deadline_ns) {
                        vm->io_deadline_ns = 0;
                        velo_lang_cell_t result;
                        if (chunk->eu_ioerror < 0) {
                            /* The ambient decl is not in the (absent) program, so it was
                             * never synthesized -- stays a fault rather than
                             * a value with nowhere to attach a decl, the
                             * same posture the read-failure arm below
                             * takes. */
                            rc = VELO_ERROR_LANG_RUNTIME;
                            snprintf(msg, sizeof(msg), "%s timed out",
                                     VELO_SOCK_READ_IS_BYTES(in->arg)
                                         ? "sock_read_bytes"
                                         : "sock_read");
                            goto done;
                        }
                        if (!vm_sock_ioerror(root, chunk,
                                             VELO_ERROR_SOCKET_READ_TIMEOUT,
                                             &result, &rc, msg, sizeof(msg))) {
                            goto done;
                        }
                        sp -= 3; /* consume Socket + max + timeout */
                        VM_PUSH_CELL(result);
                        VM_NEXT;
                    }
                }
                vm->io_fd = s->fd;
                vm->io_events = VELO_IO_READ;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_IO_WAIT;
            }
            if (ready < 0) {
                /* A fault is task-fatal, so nothing reads the deadline
                 * again -- cleared anyway so the field's contract ("cleared
                 * on success, fault, or the timeout value") holds by
                 * inspection, not by an argument about reachability. */
                vm->io_deadline_ns = 0;
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SOCKET_POLL_FAILED);
                goto done;
            }
            if (has_timeout) {
                vm->io_deadline_ns = 0;
            }
            char *rbuf = malloc((size_t)max);
            if (rbuf == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            uint32_t rlen = 0;
            int rrc = velo_ipc_read(s->fd, rbuf, (uint32_t)max, &rlen);
            velo_lang_cell_t result;
            if (rrc < 0) {
                free(rbuf);
                if (chunk->eu_ioerror < 0) {
                    /* The ambient decl is not in the (absent) program, so it was never
                     * synthesized (compiler.c's own caveat on the bake) --
                     * the failure stays a fault rather than a value with
                     * nowhere to attach a decl. */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg), "%s failed",
                             VELO_SOCK_READ_IS_BYTES(in->arg)
                                 ? "sock_read_bytes"
                                 : "sock_read");
                    goto done;
                }
                if (!vm_sock_ioerror(root, chunk, VELO_ERROR_SOCKET_READ,
                                     &result, &rc, msg, sizeof(msg))) {
                    goto done;
                }
            } else {
                struct velo_lang_string *str =
                    velo_lang_string_new(&root->string_pool, rbuf, rlen);
                free(rbuf);
                if (str == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                result = velo_lang_cell_make(VELO_LANG_STRING,
                                             velo_lang_string_value(str));
            }
            sp -= has_timeout ? 3 : 2; /* consume Socket + max [+ timeout] */
            VM_PUSH_CELL(result); /* `str ! IoError` */
            VM_NEXT;
        }
        VM_OP(TIMEOUT_OPT) {
            velo_lang_cell_t toc = VM_CELL_AT(sp - 2);
            bool present = VELO_LANG_CELL_TAG_READ(toc) != VELO_LANG_NONE;
            int64_t tov =
                present ? velo_lang_cell_narrow_slot(toc, VELO_LT_INT) : 0;
            sp -= 2;
            VM_PUSH_INT(velo_lang_timeout_of_optional(present, tov));
            VM_NEXT;
        }
        VM_OP(SOCK_WRITE) {
            VM_COMPILE_TIME_REFUSE("socket IO");
            /* Stack: [Socket, data, timeout_ms] -- always 3
             * operands; the compiler pushes
             * VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS for an untimed call,
             * `timeout=None` is none, 0 polls (io_timeout.h). A bad timeout
             * faults immediately, before the fd is ever polled, mirroring
             * SOCK_READ's own bad-argument ordering.
             *
             * The framed bit (`sock_send`, VELO_SOCK_WRITE_IS_FRAMED): the
             * first entry swaps `data` for one length-prefixed frame of it, so
             * the resumable send below is unchanged; every failure, the
             * deadline included, FAULTS, and a finished send pushes None
             * where sock_write pushes the ok half of `int ! IoError`. */
            bool framed = VELO_SOCK_WRITE_IS_FRAMED(in->arg);
            const char *who = framed ? "sock_send"
                              : VELO_SOCK_WRITE_IS_BYTES(in->arg)
                                  ? "sock_write_bytes"
                                  : "sock_write";
            int timeout_idx = sp - 1;
            int data_idx = sp - 2;
            int sock_idx = sp - 3;
            int64_t timeout_ms = stack[timeout_idx];
            bool no_deadline = velo_lang_timeout_is_none(
                VELO_SOCK_WRITE_MAY_BE_NONE(in->arg), timeout_ms);
            if (!no_deadline && !velo_lang_timeout_ok(timeout_ms)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_TIMEOUT_FMT, who);
                goto done;
            }
            struct velo_lang_socket *s =
                VM_SLOT_PTR(struct velo_lang_socket, stack[sock_idx]);
            struct velo_lang_string *d = VM_SLOT_STR(stack[data_idx]);
            int64_t dlen = d != NULL ? (int64_t)velo_lang_str_len(d) : 0;
            if (vm->io_write_deadline_ns == 0 && framed &&
                dlen > (int64_t)VELO_IPC_FRAME_MAX) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         VELO_LANG_FAULT_SOCK_SEND_TOO_LONG_FMT,
                         VELO_IPC_FRAME_MAX);
                goto done;
            }
            if (vm->io_write_deadline_ns == 0 && (s == NULL || s->fd < 0)) {
                /* A closed Socket is the program's bug, never an IoError. */
                rc = VELO_ERROR_LANG_RUNTIME;
                if (framed) {
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_SOCK_SEND_FAILED);
                } else {
                    snprintf(msg, sizeof(msg), VELO_LANG_FAULT_SOCK_CLOSED_FMT,
                             (int)strlen(who), who);
                }
                goto done;
            }
            if (vm->io_write_deadline_ns == 0) {
                /* First time this park is reached (not a resume): arm the
                 * absolute deadline once, exactly as SOCK_READ arms
                 * io_deadline_ns. The descriptor's mode is left alone: each chunk
                 * goes out through velo_ipc_write_nowait, which never
                 * blocks the thread and never leaves the mode changed, so a
                 * write cancelled while parked leaves nothing to restore. */
                if (framed) {
                    /* Heap scratch, not a frame-sized local: this is the
                     * dispatch loop's own stack frame. */
                    size_t flen = (size_t)dlen + VELO_IPC_FRAME_HEADER_LEN;
                    uint8_t *frame = malloc(flen);
                    if (frame == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    velo_ipc_encode_len(frame, (uint32_t)dlen);
                    if (dlen > 0) {
                        memcpy(frame + VELO_IPC_FRAME_HEADER_LEN,
                               velo_lang_str_bytes(d), (size_t)dlen);
                    }
                    d = velo_lang_string_new(&root->string_pool,
                                             (const char *)frame, flen);
                    free(frame);
                    if (d == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    stack[data_idx] = VM_STR_SLOT(d);
                    dlen = (int64_t)velo_lang_str_len(d);
                }
                vm->io_write_deadline_ns = velo_lang_timeout_deadline_ns(
                    no_deadline, timeout_ms, velo_clock_now_ns());
            }
            if (vm->io_write_off >= dlen) {
                /* Nothing left to send (an empty `data`, or -- unreachable
                 * in practice, since a completed write clears io_write_off
                 * before ever returning -- a stray re-entry after the whole
                 * payload already went out). Report success without ever
                 * touching the fd, matching sock_write()'s existing
                 * zero-length posture. */
                vm->io_write_deadline_ns = 0;
                vm->io_write_off = 0;
                sp -= 3; /* consume Socket + data + timeout */
                if (framed) {
                    VM_PUSH_NONE();
                } else {
                    VM_PUSH_CELL(velo_lang_cell_make(VELO_LANG_INT,
                                                     velo_lang_int(dlen)));
                }
                VM_NEXT;
            }
            /* A listener never polls writable: its write is tried at once
             * and fails. */
            int ready = s->fd < 0          ? -1
                        : s->is_listener ? 1
                                         : velo_ipc_poll_out(s->fd, 0);
            if (ready == 0) {
                uint64_t now = velo_clock_now_ns();
                if (now >= vm->io_write_deadline_ns) {
                    vm->io_write_deadline_ns = 0;
                    vm->io_write_off = 0;
                    if (framed) {
                        rc = VELO_ERROR_LANG_RUNTIME;
                        vm_fault_text(msg, sizeof(msg),
                                      VELO_LANG_FAULT_SOCK_SEND_TIMEOUT);
                        goto done;
                    }
                    velo_lang_cell_t result;
                    if (chunk->eu_ioerror < 0) {
                        /* The ambient decl is not in the (absent) program, so it was never
                         * synthesized -- stays a fault, the same posture
                         * SOCK_READ's identical arm takes. */
                        rc = VELO_ERROR_LANG_RUNTIME;
                        snprintf(msg, sizeof(msg), "sock_write timed out");
                        goto done;
                    }
                    if (!vm_sock_ioerror(root, chunk,
                                         VELO_ERROR_SOCKET_WRITE_TIMEOUT,
                                         &result, &rc, msg, sizeof(msg))) {
                        goto done;
                    }
                    sp -= 3;
                    VM_PUSH_CELL(result);
                    VM_NEXT;
                }
                vm->io_fd = s->fd;
                vm->io_events = VELO_IO_WRITE;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                return VM_OUTCOME_IO_WAIT;
            }
            if (ready < 0) {
                /* A fault is task-fatal, so nothing reads the deadline or
                 * offset again -- cleared anyway so each field's contract
                 * holds by inspection, the SOCK_READ arm's identical
                 * argument. */
                vm->io_write_deadline_ns = 0;
                vm->io_write_off = 0;
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SOCKET_POLL_FAILED);
                goto done;
            }
            /* Writable: send one chunk starting at the offset already sent
             * on a prior re-entry (0 the first time). */
            uint32_t wlen = 0;
            int wrc = velo_ipc_write_nowait(
                s->fd,
                d != NULL ? velo_lang_str_bytes(d) + vm->io_write_off : NULL,
                (uint32_t)(dlen - vm->io_write_off), &wlen);
            if (wrc < 0) {
                velo_error_code_t wfail = velo_ipc_write_failure();
                vm->io_write_deadline_ns = 0;
                vm->io_write_off = 0;
                if (framed) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_SOCK_SEND_FAILED);
                    goto done;
                }
                velo_lang_cell_t result;
                if (chunk->eu_ioerror < 0) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg), "sock_write failed");
                    goto done;
                }
                if (!vm_sock_ioerror(root, chunk, wfail, &result, &rc, msg,
                                     sizeof(msg))) {
                    goto done;
                }
                sp -= 3;
                VM_PUSH_CELL(result);
                VM_NEXT;
            }
            vm->io_write_off += (int64_t)wlen;
            if (vm->io_write_off >= dlen) {
                vm->io_write_deadline_ns = 0;
                vm->io_write_off = 0;
                sp -= 3;
                if (framed) {
                    VM_PUSH_NONE();
                } else {
                    VM_PUSH_CELL(velo_lang_cell_make(VELO_LANG_INT,
                                                     velo_lang_int(dlen)));
                }
                VM_NEXT;
            }
            /* Partial write: run this SAME instruction again at once while a
             * chunk made progress. Its poll sends more while the descriptor
             * stays writable and parks (or, past the deadline, times out)
             * only once it is not, so the deadline bounds the WHOLE call and
             * a poll (`timeout=0`) never waits. A chunk that sent nothing
             * (the poll said writable, the write found it full) parks, so a
             * disagreeing poll cannot spin the thread. */
            if (wlen > 0) {
                pc--;
                VM_NEXT;
            }
            vm->io_fd = s->fd;
            vm->io_events = VELO_IO_WRITE;
            frames[nframes - 1].pc = pc - 1;
            vm->sp = sp;
            vm->nframes = nframes;
            return VM_OUTCOME_IO_WAIT;
        }
        VM_OP(TLS_STEP) {
            VM_COMPILE_TIME_REFUSE("TLS IO");
            /* ONE opcode for all five `tls` bespoke operations;
             * `in->arg` is the velo_nat_park_t kind, and bytecode.h's doc
             * comment carries the per-kind stack shape.
             *
             * THE DIRECTION RULE LIVES IN ONE PLACE, velo_tlslang_step_events:
             * a step says which way to wait, and a caller that waits on the
             * direction the CALL'S NAME suggests instead deadlocks against a
             * peer that is itself waiting to read (velo/tls.h's file comment).
             * The C backend's emitted park reads the same function.
             *
             * The operands STAY ON THE STACK across a park -- sp is untouched
             * until the operation finishes -- so a resume re-reads exactly the
             * same session and arguments, which is what the shim's "call the
             * SAME function again with the SAME arguments" contract requires.
             * Nothing about a TLS operation is held in hidden per-task state,
             * which is also why a task CANCELLED mid-park orphans nothing: the
             * session is an ordinary velo value its program still holds.
             *
             * WITH the has-timeout bit set (read_tls/
             * write_tls/handshake_tls), one extra `timeout_ms` operand rides
             * on TOP of the ordinary ones -- pushed last by the compiler, so it is
             * read at `av[arity]`, the slot right after the kind's normal
             * operands. */
            velo_nat_park_t pk = (velo_nat_park_t)VELO_TLS_STEP_KIND(in->arg);
            bool has_timeout = VELO_TLS_STEP_HAS_TIMEOUT(in->arg);
            /* The operand VALUES, rebuilt from their slots by the ONE shape
             * table the kind walker reads too (velo_lang_vm_tls_step_shape:
             * the per-kind arity AND each operand's kind -- a handle is the
             * ANY cell, two slots; bytecode.h's opcode doc mirrors it); the
             * timeout rides on top as one int slot. The registry rows'
             * min_argc/max_argc say the same arity to the CHECKER. */
            velo_lang_type_kind_t tshape[4];
            int shape_n = (int)velo_lang_vm_tls_step_shape((int)pk, tshape);
            int base_slots = 0;
            for (int i = 0; i < shape_n; i++) {
                base_slots += vm_kind_slots(tshape[i]);
            }
            int nargs = base_slots + (has_timeout ? 1 : 0);
            if (shape_n == 0 || sp < nargs) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "bad TLS step");
                goto done;
            }
            velo_lang_value_t av[4] = {velo_lang_none(), velo_lang_none(),
                                       velo_lang_none(), velo_lang_none()};
            {
                int at = sp - nargs;
                for (int i = 0; i < shape_n; i++) {
                    /* every shape kind is bare (a handle
                     * is its HANDLE slot); the cell arm is the codec's
                     * width rule */
                    av[i] = velo_lang_slot_is_cell(tshape[i])
                                ? velo_lang_cell_payload(VM_CELL_AT(at))
                                : VM_BARE_AT(at, tshape[i]);
                    at += vm_kind_slots(tshape[i]);
                }
            }
            int64_t timeout_ms = has_timeout ? stack[sp - 1] : 0;
            velo_lang_cell_t result = velo_lang_cell_none();
            const char *what = NULL; /* non-NULL => build a TlsError value */
            bool is_timeout = false; /* which detail text `what` builds with */
            switch (pk) {
            case VELO_NAT_PARK_TLS_ACCEPT:
            case VELO_NAT_PARK_TLS_CONNECT: {
                velo_tls_conn_t *c;
                if (pk == VELO_NAT_PARK_TLS_ACCEPT) {
                    c = velo_tlslang_accept_begin(
                        (velo_tls_ctx_t *)av[0].as.handle, av[1].as.sock);
                } else {
                    struct velo_lang_string *h = av[2].as.str;
                    c = velo_tlslang_connect_begin(
                        (velo_tls_ctx_t *)av[0].as.handle, av[1].as.sock,
                        h != NULL ? velo_lang_str_bytes(h) : NULL,
                        h != NULL ? velo_lang_str_len(h) : 0);
                }
                if (c == NULL) {
                    what = velo_tlslang_op_name((int)pk);
                    break;
                }
                result = velo_lang_cell_make(VELO_LANG_EXTERN,
                                             velo_lang_extern_value(c));
                break;
            }
            case VELO_NAT_PARK_TLS_HANDSHAKE:
            case VELO_NAT_PARK_TLS_READ:
            case VELO_NAT_PARK_TLS_WRITE: {
                velo_tls_conn_t *c = (velo_tls_conn_t *)av[0].as.handle;
                int64_t max = pk == VELO_NAT_PARK_TLS_READ ? av[1].as.i : 0;
                if (pk == VELO_NAT_PARK_TLS_READ && max <= 0) {
                    /* A bad max is a FAULT, checked before the session is ever
                     * stepped -- sock_read's ordering and its reason: a request
                     * that can never succeed must not wait on a peer. */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_MAX_FMT,
                                   VELO_TLS_STEP_IS_BYTES(in->arg)
                                       ? "read_tls_bytes"
                                       : "read_tls");
                    goto done;
                }
                if (has_timeout && vm->io_tls_deadline_ns == 0) {
                    /* Armed ONCE, on first entry -- the same "store an
                     * absolute deadline, re-derive the remaining budget on
                     * resume" idiom io_deadline_ns/io_write_deadline_ns use,
                     * and the same ordering: a bad timeout is a FAULT,
                     * checked before the session is ever stepped. */
                    bool no_deadline = velo_lang_timeout_is_none(
                        VELO_TLS_STEP_MAY_BE_NONE(in->arg), timeout_ms);
                    if (!no_deadline && !velo_lang_timeout_ok(timeout_ms)) {
                        const char *tnm =
                            pk == VELO_NAT_PARK_TLS_HANDSHAKE ? "handshake_tls"
                            : pk == VELO_NAT_PARK_TLS_READ
                                ? (VELO_TLS_STEP_IS_BYTES(in->arg)
                                       ? "read_tls_bytes"
                                       : "read_tls")
                                : (VELO_TLS_STEP_IS_BYTES(in->arg)
                                       ? "write_tls_bytes"
                                       : "write_tls");
                        rc = VELO_ERROR_LANG_RUNTIME;
                        VM_FAULT_NAMED(msg, VELO_LANG_FAULT_IO_TIMEOUT_FMT,
                                       tnm);
                        goto done;
                    }
                    vm->io_tls_deadline_ns = velo_lang_timeout_deadline_ns(
                        no_deadline, timeout_ms, velo_clock_now_ns());
                }
                /* A NULL/closed session is NOT special-cased: every step
                 * function guards it and answers ERROR with its own message,
                 * so both backends report the same `TlsError` for it through
                 * the same path. A special case here would be a second
                 * spelling only the VM has. */
                char *rbuf = NULL;
                velo_tls_step_t st;
                if (pk == VELO_NAT_PARK_TLS_HANDSHAKE) {
                    st = velo_tls_handshake_step(c);
                } else if (pk == VELO_NAT_PARK_TLS_READ) {
                    rbuf = malloc((size_t)max);
                    if (rbuf == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    st = velo_tls_read_step(c, (uint8_t *)rbuf, max);
                } else {
                    struct velo_lang_string *d = av[1].as.str;
                    st = velo_tls_write_step(
                        c,
                        (const uint8_t *)(d != NULL ? velo_lang_str_bytes(d)
                                                    : NULL),
                        d != NULL ? (int64_t)velo_lang_str_len(d) : 0);
                }
                int events = velo_tlslang_step_events((int)st);
                int wfd = velo_tls_conn_fd(c);
                if (events != 0 && wfd >= 0) {
                    /* A WANT_* on a session with NO descriptor falls through
                     * instead of parking (a park on -1 could only wait for
                     * ever): the step is then not DONE, so it becomes the
                     * ordinary TlsError below -- which is what the C backend's
                     * emitted park does too, by the same test. */
                    if (has_timeout) {
                        uint64_t now = velo_clock_now_ns();
                        if (now >= vm->io_tls_deadline_ns) {
                            /* Expiry is the EXPECTED half, the TLS twin of
                             * SOCK_READ's/SOCK_WRITE's own timeout IoError --
                             * never a fault, since a slow/stalled peer is an
                             * ordinary event a server handles. */
                            vm->io_tls_deadline_ns = 0;
                            free(rbuf);
                            what = velo_tlslang_op_name((int)pk);
                            is_timeout = true;
                            velo_tls_mark_timeout();
                            break;
                        }
                    }
                    free(rbuf);
                    vm->io_fd = wfd;
                    vm->io_events = events;
                    frames[nframes - 1].pc = pc - 1;
                    vm->sp = sp; /* operands stay: the resume re-steps */
                    vm->nframes = nframes;
                    /* The two VM_OUTCOME_IO_WAIT consumer sites derive the
                     * remaining ms from io_tls_deadline_ns themselves
                     * (io_active_deadline_ns) -- the same arrangement
                     * io_deadline_ns/io_write_deadline_ns already use, so
                     * this opcode returns the ordinary outcome either way. */
                    return VM_OUTCOME_IO_WAIT;
                }
                if (st != VELO_TLS_DONE) {
                    vm->io_tls_deadline_ns = 0;
                    free(rbuf);
                    what = velo_tlslang_op_name((int)pk);
                    break;
                }
                vm->io_tls_deadline_ns = 0;
                if (pk == VELO_NAT_PARK_TLS_HANDSHAKE) {
                    result = velo_lang_cell_make(VELO_LANG_BOOL,
                                                 velo_lang_bool(true));
                } else if (pk == VELO_NAT_PARK_TLS_READ) {
                    int64_t n = velo_tls_bytes_transferred(c);
                    struct velo_lang_string *rs = velo_lang_string_new(
                        &root->string_pool, rbuf, (size_t)n);
                    free(rbuf);
                    if (rs == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    result = velo_lang_cell_make(VELO_LANG_STRING,
                                                 velo_lang_string_value(rs));
                } else {
                    result = velo_lang_cell_make(
                        VELO_LANG_INT,
                        velo_lang_int(velo_tls_bytes_transferred(c)));
                }
                break;
            }
            case VELO_NAT_PARK_NONE:
            default:
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "bad TLS step");
                goto done;
            }
            if (what != NULL) {
                const char *detail = is_timeout ? velo_tlslang_timeout_detail()
                                                : velo_tls_error_string();
                if (chunk->eu_tlserror < 0) {
                    /* The union's error decl was never baked (no recorded
                     * union, unreachable), so there is nowhere to attach the
                     * value and the
                     * failure stays a fault -- VELO_OP_SOCK_READ's own caveat.
                     */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg), "tls %s failed: %s", what,
                             detail);
                    goto done;
                }
                if (!vm_tls_error(root, chunk, what, detail, &result, &rc, msg,
                                  sizeof(msg))) {
                    goto done;
                }
            }
            sp -= nargs;
            VM_PUSH_CELL(result); /* `T ! TlsError` */
            VM_NEXT;
        }
