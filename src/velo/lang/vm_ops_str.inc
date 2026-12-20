/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_str.inc -- the str/bytes library (velo_lang_string_*): typed string
 * compare and concatenation, CHARS, the bytes conversions, DECODE_UTF8, SPLIT,
 * SPLITLINES and the interned literal push (MAKE_STRING). A str slot holds
 * the string's BODY (its embedded velo_cgstr, slot.h); the arms recover the
 * object with velo_lang_string_of_body and push bodies back.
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

        VM_OP(EQ_STR) {
            /* Both operands are statically str (never None): compare bytes
             * through the span core's equality (cgstr.h) -- velo_cgstr_eq's.
             */
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(velo_cgstr_span_eq(
                velo_lang_str_bytes(a), (int64_t)velo_lang_str_len(a),
                velo_lang_str_bytes(b), (int64_t)velo_lang_str_len(b)));
            VM_NEXT;
        }
        VM_OP(NE_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(!velo_cgstr_span_eq(
                velo_lang_str_bytes(a), (int64_t)velo_lang_str_len(a),
                velo_lang_str_bytes(b), (int64_t)velo_lang_str_len(b)));
            VM_NEXT;
        }
        VM_OP(LT_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(velo_lang_str_cmp(a, b) < 0);
            VM_NEXT;
        }
        VM_OP(LE_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(velo_lang_str_cmp(a, b) <= 0);
            VM_NEXT;
        }
        VM_OP(GT_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(velo_lang_str_cmp(a, b) > 0);
            VM_NEXT;
        }
        VM_OP(GE_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            VM_PUSH_BOOL(velo_lang_str_cmp(a, b) >= 0);
            VM_NEXT;
        }
        VM_OP(CONCAT_STR) {
            /* Both operands are statically str (never None): concatenate into
             * the run pool. */
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            struct velo_lang_string *s =
                velo_lang_string_concat(&root->string_pool, a, b);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_PUSH_STR(s);
            VM_NEXT;
        }
        VM_OP(APPEND_STR) {
            struct velo_lang_string *b = VM_POP_STR();
            struct velo_lang_string *a = VM_POP_STR();
            /* arg 1: an append onto a stored place (the exit plan's ll_placed),
             * onto its buffer in the long-lived pool */
            bool outer = false;
            struct velo_lang_string *s = velo_lang_string_append(
                VELO_LL_LOW(in->arg) == 1
                    ? vm_frame_ll_dest_pool(root, frames, nframes,
                                            VELO_LL_DSLOT1(in->arg), &outer)
                    : &root->string_pool,
                a, b);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_PUSH_STR(s);
            VM_NEXT;
        }
        VM_OP(REPEAT_STR) {
            int64_t n = 0;
            struct velo_lang_string *a = NULL;
            if (in->arg == 1) { /* `n * s` */
                a = VM_POP_STR();
                n = VM_POP_INT();
            } else {
                n = VM_POP_INT();
                a = VM_POP_STR();
            }
            struct velo_lang_string *s =
                velo_lang_string_repeat(&root->string_pool, a, n);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_PUSH_STR(s);
            VM_NEXT;
        }
        VM_OP(CONCAT_STR_N) {
            /* N statically-str operands, pushed left to right: one result
             * allocation however long the chain. */
            size_t n = (size_t)in->arg;
            struct velo_lang_string *s =
                vm_concat_slots(&root->string_pool, &stack[sp - (int)n], n);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            sp -= (int)n;
            VM_PUSH_STR(s);
            VM_NEXT;
        }
        VM_OP(CHARS) {
            /* s.chars(): decode the str (in place on TOS) into a List[char]
             * of int-represented code points. arg=1 is UNION MODE (a runtime
             * receiver — `List[char] ! ValueError`): malformed UTF-8 builds
             * the ValueError VALUE {text: the input, code: 0} against the
             * baked ambient decl, the expected-error half; the result is the
             * union pair either way. arg=0 (a compile-validated literal
             * receiver) faults only on OOM and pushes the bare list. */
            struct velo_lang_string *sv = VM_POP_STR();
            bool bad = false;
            struct velo_lang_list *list = velo_lang_build_chars(
                &root->pool, velo_lang_str_bytes(sv), velo_lang_str_len(sv),
                &bad);
            if (list == NULL) {
                if (bad && in->arg == 1 && chunk->eu_valueerror >= 0) {
                    const velo_ast_node_t *ve =
                        chunk->sdecls[chunk->eu_valueerror];
                    struct velo_lang_struct *e = velo_lang_struct_new(
                        &root->struct_pool, vm_layout_of_decl(root, ve));
                    if (e == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                        goto done;
                    }
                    /* text: the offending input */
                    velo_lang_struct_set_cell(
                        e, 0,
                        velo_lang_cell_make(VELO_LANG_STRING,
                                            velo_lang_string_value(sv)));
                    /* code is PRODUCER-DEFINED across ValueError sources
                     * (int("x") bakes the conversion's error code; chars()
                     * bakes 0) — match on the TYPE and text, not code. */
                    velo_lang_struct_set_cell(
                        e, 1,
                        velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(0)));
                    VM_PUSH_CELL(velo_lang_cell_make(
                        VELO_LANG_STRUCT, velo_lang_struct_value(e)));
                    VM_NEXT;
                }
                rc = bad ? VELO_ERROR_LANG_RUNTIME : VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              bad ? VELO_LANG_FAULT_CHARS_INVALID_UTF8
                                  : VELO_LANG_FAULT_OOM);
                goto done;
            }
            if (in->arg == 1) {
                VM_PUSH_CELL(velo_lang_cell_make(
                    VELO_LANG_LIST, velo_lang_list_value(list)));
            } else {
                VM_PUSH_PTR(VELO_LT_LIST, list);
            }
            VM_NEXT;
        }
        VM_OP(BYTES_FROM_LIST) {
            /* bytes(xs): replace the List[int] on TOS with a bytes of one
             * byte per element. An element outside 0..255
             * FAULTS (chr()'s posture) — never a union: the value
             * is the programmer's, not external data. */
            const struct velo_lang_list *xs =
                VM_SLOT_PTR(struct velo_lang_list, stack[sp - 1]);
            size_t n = xs != NULL ? velo_lang_list_len(xs) : 0;
            for (size_t k = 0; k < n; k++) {
                int64_t v = velo_lang_list_get_payload(xs, k).as.i;
                if (v < 0 || v > 255) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_BYTES_FROM_LIST_RANGE);
                    goto done;
                }
            }
            char *bsb = NULL;
            struct velo_lang_string *bs =
                velo_lang_string_alloc(&root->string_pool, n, &bsb);
            if (bs == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            for (size_t k = 0; k < n; k++) {
                bsb[k] =
                    (char)(unsigned char)velo_lang_list_get_payload(xs, k).as.i;
            }
            sp--;
            VM_PUSH_STR(bs);
            VM_NEXT;
        }
        VM_OP(BYTES_HEX) {
            /* b.hex(): replace the bytes on TOS with its lowercase hex str.
             * Mirrors velo_cg_bytes_hex (cgobj.h)
             * digit for digit. */
            const struct velo_lang_string *bv = VM_SLOT_STR(stack[sp - 1]);
            char *hsb = NULL;
            struct velo_lang_string *hs = velo_lang_string_alloc(
                &root->string_pool, velo_lang_str_len(bv) * 2, &hsb);
            if (hs == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            static const char hexd[] = "0123456789abcdef";
            for (size_t k = 0; k < velo_lang_str_len(bv); k++) {
                unsigned char c = (unsigned char)velo_lang_str_bytes(bv)[k];
                hsb[2 * k] = hexd[c >> 4];
                hsb[2 * k + 1] = hexd[c & 0xf];
            }
            sp--;
            VM_PUSH_STR(hs);
            VM_NEXT;
        }
        VM_OP(DECODE_UTF8) {
            /* b.decode(): validate TOS as UTF-8 and leave it in place as the
             * str — the identity, one representation. arg=1
             * is UNION MODE (a runtime receiver, `str ! ValueError`):
             * ill-formed input builds the ValueError VALUE {text: "invalid
             * UTF-8", code: the byte offset of the first ill-formed sequence}
             * against the baked ambient decl, and the result is
             * the union pair either way. arg=0 is a compile-validated literal
             * receiver and cannot fail; the fault arm below is a
             * backstop only. */
            struct velo_lang_string *bv = VM_SLOT_STR(stack[sp - 1]);
            size_t bad = 0;
            if (velo_utf8_validate(velo_lang_str_bytes(bv),
                                   velo_lang_str_len(bv), &bad)) {
                if (in->arg == 1) {
                    sp--;
                    VM_PUSH_CELL(velo_lang_cell_make(
                        VELO_LANG_STRING, velo_lang_string_value(bv)));
                }
                VM_NEXT;
            }
            if (in->arg == 1 && chunk->eu_valueerror >= 0) {
                const velo_ast_node_t *ve = chunk->sdecls[chunk->eu_valueerror];
                struct velo_lang_string *ts = velo_lang_string_new(
                    &root->string_pool, "invalid UTF-8", 13);
                struct velo_lang_struct *e =
                    ts != NULL ? velo_lang_struct_new(
                                     &root->struct_pool,
                                     vm_layout_of_decl(root, ve))
                               : NULL;
                if (e == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                velo_lang_struct_set_cell(
                    e, 0,
                    velo_lang_cell_make(VELO_LANG_STRING,
                                        velo_lang_string_value(ts)));
                velo_lang_struct_set_cell(
                    e, 1,
                    velo_lang_cell_make(VELO_LANG_INT,
                                        velo_lang_int((int64_t)bad)));
                sp--;
                VM_PUSH_CELL(velo_lang_cell_make(
                    VELO_LANG_STRUCT, velo_lang_struct_value(e)));
                VM_NEXT;
            }
            rc = VELO_ERROR_LANG_RUNTIME;
            snprintf(msg, sizeof(msg), "invalid UTF-8 in decode() at byte %zu",
                     bad);
            goto done;
        }
        VM_OP(SPLIT) {
            /* s.split(sep[, maxsplit]) / s.rsplit(...): pop the optional
             * maxsplit (arg bit 1), sep and s, push a list[str]; arg bit 0 is
             * the rsplit direction. An empty sep FAULTS (first-wins runtime
             * error) rather than returning a checked union — see
             * VELO_AST_CALL_BUILTIN_SPLIT's doc comment for why. */
            int64_t limit = (in->arg & 2) != 0 ? VM_POP_INT() : -1;
            struct velo_lang_string *sepv = VM_POP_STR();
            struct velo_lang_string *sv = VM_POP_STR();
            bool bad_sep = false;
            struct velo_lang_list *list = velo_lang_build_split_n(
                &root->pool, &root->string_pool, velo_lang_str_bytes(sv),
                velo_lang_str_len(sv), velo_lang_str_bytes(sepv),
                velo_lang_str_len(sepv), limit, (in->arg & 1) != 0, &bad_sep);
            if (list == NULL) {
                rc = bad_sep ? VELO_ERROR_LANG_RUNTIME
                             : VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              bad_sep ? VELO_LANG_FAULT_SPLIT_EMPTY_SEP
                                      : VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, list);
            VM_NEXT;
        }
        VM_OP(SPLITLINES) {
            /* s.splitlines(): pop s, push a list[str] (1 -> 1). Never faults
             * except OOM (no argument to validate). */
            struct velo_lang_string *sv = VM_POP_STR();
            struct velo_lang_list *list = velo_lang_build_splitlines(
                &root->pool, &root->string_pool, velo_lang_str_bytes(sv),
                velo_lang_str_len(sv));
            if (list == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, list);
            VM_NEXT;
        }
        VM_OP(MAKE_STRING) {
            /* The chunk's interned literal itself (DEC-533-4
             * (a)): minted once at compile time, never written, owned by no
             * pool -- no allocation per evaluation. */
            VM_PUSH_STR(chunk->str_lits[in->arg]);
            VM_NEXT;
        }
