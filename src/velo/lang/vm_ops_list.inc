/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_list.inc -- the list and range libraries, plus the per-kind container
 * DISPATCHERS whose fallback arm is the list (INDEX, SET_INDEX, SLICE,
 * FOR_ITER, IN): each switches on the container's kind and the set/dict arm of
 * each lives in vm_ops_keyed.inc, re-included at its place by VM_KEYED_ARM.
 *
 * THE SLOTS: a container is a pointer slot; an int-like index
 * (int / bool / char / enum) is its one slot; an element read out of a list
 * or dict body is pushed through vm_push_elem (vm.c) at the SITE's static
 * kind the opcode's arg names (VELO_INDEX_ELEM; FOR_ITER's width bit, its
 * result row on a width change); an element
 * stored is popped at the width its static kind has (VELO_STORE_VALUE_KIND).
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

        VM_OP(MAKE_LIST) {
            /* arg packs the count with the element stamp;
             * the elements were pushed left-to-right at that kind's width. */
            size_t n = (size_t)VELO_CONTAINER_COUNT(in->arg);
            velo_lang_type_kind_t ek = VELO_CONTAINER_KIND(in->arg);
            struct velo_lang_list *list = velo_lang_list_new(pool, n, ek);
            if (list == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            int ew = vm_kind_slots(ek);
            sp -= (int)n * ew;
            for (size_t i = 0; i < n; i++) {
                int at = sp + (int)i * ew;
                if (velo_lang_slot_is_cell(ek)) {
                    velo_lang_list_set_cell(list, i, VM_CELL_AT(at));
                } else {
                    velo_lang_list_set(list, i, VM_BARE_AT(at, ek));
                }
            }
            VM_PUSH_PTR(VELO_LT_LIST, list);
            VM_NEXT;
        }
        VM_OP(MAKE_TUPLE) {
            /* A HETEROGENEOUS tuple: arg packs the arity
             * with the offset of its per-position kind descriptor in the
             * chunk's tuple_kinds table, which the tuple BORROWS (program
             * lifetime; velo_lang_list::kinds). Each position sits at its
             * own kind's width. */
            size_t n = VELO_TUPLE_ARITY(in->arg);
            const velo_lang_type_kind_t *tk =
                &chunk->tuple_kinds[VELO_TUPLE_OFFSET(in->arg)];
            struct velo_lang_list *tup = velo_lang_tuple_new(pool, n, tk);
            if (tup == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            int tslots = 0;
            for (size_t i = 0; i < n; i++) {
                tslots += vm_kind_slots(tk[i]);
            }
            sp -= tslots;
            int at = sp;
            for (size_t i = 0; i < n; i++) {
                if (velo_lang_slot_is_cell(tk[i])) {
                    velo_lang_list_set_cell(tup, i, VM_CELL_AT(at));
                } else {
                    velo_lang_list_set(tup, i, VM_BARE_AT(at, tk[i]));
                }
                at += vm_kind_slots(tk[i]);
            }
            VM_PUSH_PTR(VELO_LT_TUPLE, tup);
            VM_NEXT;
        }
        VM_OP(LIST_POP) {
            /* xs.pop(): replace the list on TOS with its last element,
             * shrinking the list in place (the same direct mutation append
             * uses), pushed at the SITE's kind (the arg). An empty list
             * faults. */
            struct velo_lang_list *lv = VM_POP_PTR(struct velo_lang_list);
            /* The element by the list's stamp, pushed at the site's kind
             * (either width: a cell element at a bare site narrows by its
             * tag, a bare one at a cell site widens by the stamp). */
            velo_lang_type_kind_t pk = (velo_lang_type_kind_t)in->arg;
            bool bare = !velo_lang_slot_is_cell(pk) &&
                        velo_lang_list_len(lv) > 0 &&
                        !velo_lang_slot_is_cell(velo_lang_list_slot_kind(
                            lv, velo_lang_list_len(lv) - 1));
            if (bare) { /* both bare: the value, no cell round trip */
                velo_lang_value_t pv;
                (void)velo_lang_list_pop(lv, &pv);
                VM_PUSH_BARE(pk, pv);
                VM_NEXT;
            }
            velo_lang_cell_t popped;
            if (!velo_lang_list_pop_cell(lv, &popped)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_LIST_POP_EMPTY);
                goto done;
            }
            VM_PUSH_CELL_AS(pk, popped);
            VM_NEXT;
        }
        VM_OP(LIST_POP_AT) {
            /* xs.pop(i): the index on TOS, the list under it; the element
             * pushed at the SITE's kind (the arg), as LIST_POP does. A
             * position that misses faults, an empty list as pop() does. */
            int64_t pi = VM_POP_INT();
            struct velo_lang_list *lv = VM_POP_PTR(struct velo_lang_list);
            velo_lang_type_kind_t pk = (velo_lang_type_kind_t)in->arg;
            velo_lang_cell_t popped;
            if (!velo_lang_list_pop_at_cell(lv, pi, &popped)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              velo_lang_list_len(lv) == 0
                                  ? VELO_LANG_FAULT_LIST_POP_EMPTY
                                  : VELO_LANG_FAULT_LIST_POP_RANGE);
                goto done;
            }
            VM_PUSH_CELL_AS(pk, popped);
            VM_NEXT;
        }
        VM_OP(LIST_CONCAT) {
            /* xs + ys: a new list stamped like xs (one static type), the
             * elements of xs then ys as shallow copies, each into its own
             * cell where the stamp is a cell kind. */
            struct velo_lang_list *lb = VM_POP_PTR(struct velo_lang_list);
            struct velo_lang_list *la = VM_POP_PTR(struct velo_lang_list);
            struct velo_lang_list *nl =
                velo_lang_list_new_like(&root->pool, 0, la);
            if (nl == NULL || !velo_lang_list_extend(nl, la) ||
                !velo_lang_list_extend(nl, lb)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, nl);
            VM_NEXT;
        }
        VM_OP(LIST_REPEAT) {
            /* xs * n / n * xs (arg 1): a new list of xs repeated n times,
             * empty for n <= 0; a product past VELO_LANG_REPEAT_MAX_LEN or memory
             * is an OOM. */
            int64_t rn = 0;
            struct velo_lang_list *la = NULL;
            if (in->arg == 1) {
                la = VM_POP_PTR(struct velo_lang_list);
                rn = VM_POP_INT();
            } else {
                rn = VM_POP_INT();
                la = VM_POP_PTR(struct velo_lang_list);
            }
            struct velo_lang_list *nl =
                velo_lang_list_new_like(&root->pool, 0, la);
            bool ok = nl != NULL &&
                      velo_lang_repeat_fits(
                          (int64_t)velo_lang_list_len(la), rn);
            for (int64_t k = 0;
                 ok && k < rn && velo_lang_list_len(la) > 0; k++) {
                ok = velo_lang_list_extend(nl, la);
            }
            if (!ok) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, nl);
            VM_NEXT;
        }
        VM_OP(MAKE_RANGE) {
            int argc = VELO_MAKE_RANGE_ARGC(in->arg);
            int64_t start = 0;
            int64_t stop = 0;
            int64_t step = 1;
            /* args pushed left-to-right: 1 -> (stop); 2 -> (start, stop);
             * 3 -> (start, stop, step). The checker types range() args as int.
             */
            if (argc == 1) {
                stop = stack[sp - 1];
            } else {
                start = stack[sp - argc];
                stop = stack[sp - argc + 1];
                if (argc == 3) {
                    step = stack[sp - 1];
                }
            }
            if (step == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_RANGE_STEP_ZERO);
                goto done;
            }
            struct velo_lang_range *r =
                velo_lang_range_new(&root->range_pool, start, stop, step);
            if (r == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            r->loop_owned = (in->arg & VELO_MAKE_RANGE_LOOP) != 0;
            sp -= argc;
            VM_PUSH_PTR(VELO_LT_RANGE, r);
            VM_NEXT;
        }
        VM_OP(FOR_ITER) {
            /* Iterator slots on TOS: stack[sp-2]=iterable (sp-3 for a Dict
             * or Set, whose version sits between, VELO_FOR_ITER_SLOTS),
             * stack[sp-1]=idx. The idx slot counts iterations, so a RANGE is
             * driven lazily (start+idx*step) with no list ever materialised.
             * arg packs (kind, width, jump target): dispatch on the iterable's
             * baked STATIC kind (de-box D), push the element at the loop
             * variable's width (S4d), and the loop exits to the target in the
             * low 24 bits. */
            int64_t itslot =
                stack[sp - VELO_FOR_ITER_SLOTS(VELO_FOR_ITER_KIND(in->arg))];
            int64_t idx = stack[sp - 1];
            velo_lang_value_kind_t bk =
                container_tag(VELO_FOR_ITER_KIND(in->arg));
            size_t exit_target = (size_t)VELO_CONTAINER_COUNT(in->arg);
            bool wide = VELO_FOR_ITER_WIDE(in->arg);
            if (bk == VELO_LANG_RANGE) {
                int64_t val;
                struct velo_lang_range *ir =
                    VM_SLOT_PTR(struct velo_lang_range, itslot);
                if (!velo_lang_range_at(ir, idx, &val)) {
                    /* A header's own range, run out, is freed at once when
                     * it is still the pool's newest: a loop run per
                     * iteration of another does not grow the pool. */
                    velo_lang_range_release_loop(&root->range_pool, ir);
                    sp -= 2;
                    pc = exit_target;
                } else {
                    stack[sp - 1] = idx + 1;
                    VM_PUSH_INT(val);
                }
                VM_NEXT;
            }
            if (bk == VELO_LANG_STRING) { /* iterate a string's characters */
                const struct velo_lang_string *its = VM_SLOT_STR(itslot);
                if ((size_t)idx >= velo_lang_str_len(its)) {
                    sp -= 2;
                    pc = exit_target;
                } else if (VELO_FOR_ITER_KIND(in->arg) == VELO_LT_BYTES) {
                    /* `for x in b` yields each byte as an INT (design §4.7) —
                     * the INDEX arm's element, keyed on
                     * the same packed static kind, since the runtime object
                     * is a str's. */
                    stack[sp - 1] = idx + 1;
                    VM_PUSH_INT((unsigned char)velo_lang_str_bytes(its)[idx]);
                } else {
                    struct velo_lang_string *ch = velo_lang_string_new(
                        &root->string_pool, &velo_lang_str_bytes(its)[idx], 1);
                    if (ch == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    stack[sp - 1] = idx + 1;
                    VM_PUSH_STR(ch);
                }
                VM_NEXT;
            }
#define VM_KEYED_ARM VM_KEYED_ARM_FOR_ITER
#include "velo/lang/vm_ops_keyed.inc"
#undef VM_KEYED_ARM
            if (bk == VELO_LANG_ARRAY) {
                /* Iterate a rank-1 Array/Tensor's elements, WIDENED through
                 * velo_lang_array_get — the SAME accessor `a[i]` uses (the
                 * INDEX opcode above), so a for-loop element and an explicit
                 * index read cannot disagree (ITER-ARRAY,
                 * DEC-ITER-3). The checker admits only rank 1 (iter_elem_type
                 * refuses a higher rank before this opcode ever runs), and
                 * `idx` walks axis 0 in logical order — velo_lang_array_get
                 * resolves it through velo_tensor_offset, so a transposed or
                 * strided rank-1 VIEW's k-th element is `off + k*stride`,
                 * never a flat scan of the backing block. The element is an
                 * int or a float by the dtype: pushed by that kind. */
                const struct velo_lang_array *ita =
                    VM_SLOT_PTR(const struct velo_lang_array, itslot);
                if ((size_t)idx >= (size_t)ita->shape[0]) {
                    sp -= 2;
                    pc = exit_target;
                } else {
                    velo_lang_value_t elem = velo_lang_int(0);
                    int64_t i1 = idx;
                    if (!velo_lang_array_get(ita, &i1, 1, &elem)) {
                        /* Unreachable: idx is bounded by shape[0] just above,
                         * and velo_tensor_offset never refuses a
                         * non-negative in-range single-axis index. A fault
                         * rather than an assert — velo_lang_array_get's own
                         * contract is total-with-a-bool, so a defensive
                         * fault costs nothing on a path this cold. */
                        rc = VELO_ERROR_LANG_RUNTIME;
                        snprintf(msg, sizeof(msg), "array index out of range");
                        goto done;
                    }
                    stack[sp - 1] = idx + 1;
                    VM_PUSH_BARE(velo_lang_array_elem_kind(ita), elem);
                }
                VM_NEXT;
            }
            if (bk == VELO_LANG_FILE) {
                /* `for line in f` (ITER-FILE): the ONE
                 * iterable here whose next() is a cooperative READ, so unlike
                 * every other arm above this can genuinely park — the same
                 * WOULDBLOCK/resume shape VELO_OP_IO_READ already uses (`idx`
                 * is unused: the File's OWN cursor is the loop state, not the
                 * iterator-pair slot). need_line's DONE means "safe to test
                 * for exhaustion", not "a line is ready" — a legitimate blank
                 * final line and true EOF both take_line to "", so
                 * velo_lang_file_line_exhausted (checked BEFORE take_line, on
                 * the state need_line just settled) is what tells them apart;
                 * `line == ""` cannot (file.h's doc). A read error faults,
                 * exactly as a direct readline() call already does. */
                struct velo_lang_file *f =
                    VM_SLOT_PTR(struct velo_lang_file, itslot);
                velo_file_step_t step =
                    VM_FILE_PARKS
                        ? velo_lang_file_need_line(f, VM_FILE_OFFLOAD)
                        : velo_lang_file_drive_blocking(f, 1);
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
                if (velo_lang_file_line_exhausted(f)) {
                    sp -= 2;
                    pc = exit_target;
                } else {
                    const char *base = NULL;
                    size_t blen = 0;
                    velo_lang_file_take_line(f, &base, &blen);
                    struct velo_lang_string *s =
                        velo_lang_string_new(&root->string_pool, base, blen);
                    if (s == NULL) {
                        rc = VELO_ERROR_OUT_OF_MEMORY;
                        goto done;
                    }
                    stack[sp - 1] = idx + 1;
                    VM_PUSH_STR(s);
                }
                VM_NEXT;
            }
            if (bk != VELO_LANG_LIST) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "'for' requires a list, tuple, range, "
                         "string, set, dict, a rank-1 array, or a File");
                goto done;
            }
            const struct velo_lang_list *itl =
                VM_SLOT_PTR(const struct velo_lang_list, itslot);
            if ((size_t)idx >= velo_lang_list_len(itl)) {
                sp -= 2;          /* exhausted: pop the iterator pair */
                pc = exit_target; /* and jump past the loop */
            } else {
                stack[sp - 1] = idx + 1; /* advance in place */
                /* push the element, by the list's runtime stamp at the
                 * loop variable's kind. The arg carries only its WIDTH;
                 * when the stamp's width is the same, the stamp is the
                 * site's kind as far as the push goes (copied verbatim, or
                 * the pair as is). Only a width change needs the variable's
                 * kind itself: the site's result row. */
                velo_lang_type_kind_t ek =
                    velo_lang_list_slot_kind(itl, (size_t)idx);
                if (velo_lang_slot_is_cell(ek) != wide) {
                    velo_vm_kind_t row;
                    if (!velo_chunk_rkind(chunk, pc - 1, &row)) {
                        rc = VELO_ERROR_LANG_RUNTIME;
                        snprintf(msg, sizeof(msg),
                                 "internal: a 'for' over a list has no "
                                 "element-kind row");
                        goto done;
                    }
                    ek = (velo_lang_type_kind_t)row;
                }
                vm_push_elem(stack, stamps, &sp, itl->body.velo__items[idx],
                             velo_lang_list_slot_kind(itl, (size_t)idx), ek);
            }
            VM_NEXT;
        }
        VM_OP(INDEX) {
            /* a Dict's `T | None` key is a two-slot cell (vm_key_slot) */
            sp -= VELO_KEY_SLOTS(in->arg);
            int64_t islot = vm_key_slot(stack, sp, VELO_KEY_SLOTS(in->arg));
            int64_t bslot = stack[--sp];
            /* Dispatch on the base's baked STATIC kind (de-box D); the checker
             * guarantees a concrete container kind. The element is pushed at
             * the site's width (S4d). */
            velo_lang_value_kind_t bk = container_tag(VELO_INDEX_BASE(in->arg));
            /* the site's static element kind (its width decides the push) */
            velo_lang_type_kind_t ek = VELO_INDEX_ELEM(in->arg);
#define VM_KEYED_ARM VM_KEYED_ARM_INDEX
#include "velo/lang/vm_ops_keyed.inc"
#undef VM_KEYED_ARM
            if (bk == VELO_LANG_RANGE) { /* range[i] -> the i-th value */
                const struct velo_lang_range *br =
                    VM_SLOT_PTR(const struct velo_lang_range, bslot);
                int64_t i = islot;
                if (i < 0) {
                    i += velo_lang_range_len(br); /* from the end */
                }
                int64_t val;
                if (!velo_lang_range_at(br, i, &val)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_INDEX_RANGE);
                    goto done;
                }
                VM_PUSH_INT(val);
                VM_NEXT;
            }
            if (bk == VELO_LANG_ARRAY) { /* a[i] -> the WIDENED element */
                /* Rank 1 only; the checker refuses a single index on a higher
                 * rank, and a rank-n one compiles to TENSOR_INDEX. The bound
                 * and the negative-index rule are velo_lang_array_get's — the
                 * SAME velo_tensor_offset both ranks and both backends use, so
                 * a rank-1 VIEW's offset and stride are honoured here too. */
                velo_lang_value_t got = velo_lang_int(0);
                int64_t i1 = islot;
                if (!velo_lang_array_get(
                        VM_SLOT_PTR(const struct velo_lang_array, bslot), &i1,
                        1, &got)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_INDEX_RANGE);
                    goto done;
                }
                VM_PUSH_BARE(velo_lang_array_elem_kind(
                                 VM_SLOT_PTR(const struct velo_lang_array,
                                             bslot)),
                             got);
                VM_NEXT;
            }
            if (bk != VELO_LANG_LIST && bk != VELO_LANG_STRING) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "indexing requires an Array, list, tuple, range, "
                         "string, or dict");
                goto done;
            }
            const struct velo_lang_list *bl =
                bk == VELO_LANG_LIST
                    ? VM_SLOT_PTR(const struct velo_lang_list, bslot)
                    : NULL;
            const struct velo_lang_string *bs =
                bk == VELO_LANG_STRING ? VM_SLOT_STR(bslot) : NULL;
            size_t count = bk == VELO_LANG_LIST ? velo_lang_list_len(bl)
                                                : velo_lang_str_len(bs);
            /* THE index rule (cgkeyed.h's velo_cglist_index), the one
             * velo_cgstr_get and native lists run: negative counts from
             * the end. */
            int64_t i = 0;
            if (!velo_cglist_index((int64_t)count, islot, &i)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_INDEX_RANGE);
                goto done;
            }
            if (VELO_INDEX_BASE(in->arg) == VELO_LT_BYTES) {
                /* `b[i]` is the byte as an INT 0..255 (design
                 * §4.2): the same object and the same bounds rule as a str,
                 * told apart ONLY by the static kind the opcode carries —
                 * container_tag folds BYTES onto STRING, so this test comes
                 * before the str arm. Unsigned, so \xff reads 255. */
                VM_PUSH_INT((unsigned char)velo_lang_str_bytes(bs)[i]);
                VM_NEXT;
            }
            if (bk == VELO_LANG_STRING) {
                struct velo_lang_string *ch = velo_lang_string_new(
                    &root->string_pool, &velo_lang_str_bytes(bs)[i], 1);
                if (ch == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                VM_PUSH_STR(ch);
            } else {
                vm_push_elem(stack, stamps, &sp, bl->body.velo__items[i],
                             velo_lang_list_slot_kind(bl, (size_t)i), ek);
            }
            VM_NEXT;
        }
        VM_OP(SLICE) {
            /* base[start:stop:step] -> a NEW string/list over a strided walk
             * of the normalised [lo, hi) range (Python semantics
             * slice 1 adds the step). Pop step, then stop, then start (each
             * only if present per the arg flags), then the base. A DYNAMIC
             * zero step faults, mirroring range() — a literal zero is a
             * compile error caught earlier. */
            int has_step = VELO_SLICE_HAS_STEP(in->arg);
            int has_stop = VELO_SLICE_HAS_STOP(in->arg);
            int has_start = VELO_SLICE_HAS_START(in->arg);
            int64_t step_v = 1;
            int64_t stop_v = 0;
            int64_t start_v = 0;
            if (has_step) {
                step_v = stack[--sp];
            }
            if (has_stop) {
                stop_v = stack[--sp];
            }
            if (has_start) {
                start_v = stack[--sp];
            }
            int64_t bslot = stack[--sp];
            if (step_v == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_SLICE_STEP_ZERO);
                goto done;
            }
            velo_lang_value_kind_t bk = container_tag(VELO_SLICE_KIND(in->arg));
            const struct velo_lang_list *bl =
                bk == VELO_LANG_LIST
                    ? VM_SLOT_PTR(const struct velo_lang_list, bslot)
                    : NULL;
            const struct velo_lang_string *bs =
                bk == VELO_LANG_LIST ? NULL : VM_SLOT_STR(bslot);
            int64_t count = bk == VELO_LANG_LIST
                                ? (int64_t)velo_lang_list_len(bl)
                                : (int64_t)velo_lang_str_len(bs);
            int64_t lo;
            int64_t hi;
            velo_lang_slice_bounds(count, has_start, start_v, has_stop, stop_v,
                                   step_v, &lo, &hi);
            int64_t n = velo_lang_slice_count(lo, hi, step_v);
            if (bk == VELO_LANG_STRING) {
                struct velo_lang_string *sub;
                if (step_v == 1) {
                    /* The common (no-step, or step==1) case stays a single
                     * memcpy via the existing constructor — unchanged from
                     * before this slice. */
                    sub = velo_lang_string_new(&root->string_pool,
                                               &velo_lang_str_bytes(bs)[lo],
                                               (size_t)n);
                } else {
                    char *subb = NULL;
                    sub = velo_lang_string_alloc(&root->string_pool, (size_t)n,
                                                 &subb);
                    if (sub != NULL) {
                        const char *src = velo_lang_str_bytes(bs);
                        /* velo_lang_islice_at: no trailing
                         * `k += step` past the last element. */
                        for (int64_t j = 0; j < n; j++) {
                            subb[j] = src[velo_lang_islice_at(lo, step_v, j)];
                        }
                    }
                }
                if (sub == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                /* a bytes slice is a bytes: the base's own kind */
                VM_PUSH_PTR(VELO_SLICE_KIND(in->arg), velo_lang_string_body(sub));
            } else if (bl == NULL) {
                /* unreachable: the checker admits a slice of a list or a
                 * str/bytes only (the belt a compiler bug lands on) */
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), "slicing requires a list or str");
                goto done;
            } else {
                /* The slice carries the source's element stamp. Never a
                 * heterogeneous tuple's per-position kinds: the checker
                 * refuses slicing one, and were one sliced its ANY stamp
                 * (a cell kind) would still be correct. */
                struct velo_lang_list *sub =
                    velo_lang_list_new(&root->pool, (size_t)n, bl->elem_kind);
                if (sub == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                /* Shallow element copy, strided by step — matching Python's
                 * slice and the C backend's slot copy (velo_cglist_walk);
                 * a cell element goes into the slice's own cell; COW
                 * handles a later mutation. */
                velo_lang_list_copy_into(sub, bl, lo, n, step_v);
                VM_PUSH_PTR(VELO_LT_LIST, sub);
            }
            VM_NEXT;
        }
        VM_OP(SET_INDEX) {
            /* The stored value at its static kind's width (the arg packs it
             * for every base since S4e), then the index, then the base. */
            velo_lang_type_kind_t svk = VELO_STORE_VALUE_KIND(in->arg);
            velo_lang_value_t v = velo_lang_none();
            velo_lang_cell_t vc = velo_lang_cell_none();
            if (velo_lang_slot_is_cell(svk)) {
                VM_POP_CELL_INTO(vc);
            } else {
                VM_POP_BARE_INTO(svk, v);
            }
            sp -= VELO_KEY_SLOTS(in->arg);
            int64_t islot = vm_key_slot(stack, sp, VELO_KEY_SLOTS(in->arg));
            int64_t bslot = stack[--sp];
            /* Dispatch on the base's baked STATIC kind (de-box D); the checker
             * guarantees a concrete container kind. */
            velo_lang_value_kind_t bk =
                container_tag((velo_lang_type_kind_t)VELO_STORE_LOW(in->arg));
#define VM_KEYED_ARM VM_KEYED_ARM_SET_INDEX
#include "velo/lang/vm_ops_keyed.inc"
#undef VM_KEYED_ARM
            if (bk == VELO_LANG_ARRAY) { /* a[i] = v: NARROW into storage */
                /* Rank 1 only — the read arm's note applies verbatim. */
                int64_t ai = islot;
                velo_error_code_t src = array_store_report(
                    velo_lang_array_set(
                        VM_SLOT_PTR(struct velo_lang_array, bslot), &ai, 1, v,
                        VELO_STORE_VALUE_KIND(in->arg)),
                    msg, sizeof(msg));
                if (src != VELO_SUCCESS) {
                    rc = src;
                    goto done;
                }
                VM_NEXT;
            }
            if (bk != VELO_LANG_LIST) {
                /* A BELT, and it stays one for the shape DN3 added: a
                 * struct DEFINING __setitem__ never reaches here, because
                 * `obj[i] = v` is rewritten by the checker into the method
                 * call obj.__setitem__(i, v), so no SETINDEX is emitted for
                 * it. This still fires for everything else that reaches
                 * SETINDEX with a non-list base — a statically-TY_ANY slot
                 * among them — which is exactly why the belt is worth
                 * keeping. */
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "index assignment requires a list or dict");
                goto done;
            }
            struct velo_lang_list *bl = VM_SLOT_PTR(struct velo_lang_list, bslot);
            int64_t i = islot;
            if (i < 0) {
                i += (int64_t)velo_lang_list_len(bl);
            }
            if (i < 0 || (size_t)i >= velo_lang_list_len(bl)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_LIST_SETINDEX_RANGE);
                goto done;
            }
            vm_list_store(bl, (size_t)i, svk, v, vc);
            VM_NEXT;
        }
        VM_OP(MATCH_SEQ) {
            /* Pop a value, push whether it has exactly arg elements (a sequence
             * pattern's shape test). The checker rejects a sequence pattern on
             * a non-list/tuple subject and both are the non-nullable list repr,
             * so the subject is always a list here -- no kind read. */
            const struct velo_lang_list *ml =
                VM_POP_PTR(const struct velo_lang_list);
            VM_PUSH_BOOL(velo_lang_list_len(ml) == (size_t)in->arg);
            VM_NEXT;
        }
        VM_OP(IN) {
            /* Membership `x in c`: the checker verified c is a container and x
             * fits, so dispatch on c's baked STATIC kind (the arg packs it with the byte flag and the key's
             * static kind -- the width the key is popped at).
             * str -> substring; set/dict -> their hash lookup; list -> a
             * linear scan by value (scalar elements only, per the checker).
             * bool keys normalise to int, the same as the dict/set ops, so a
             * bool matches an int element. */
            velo_lang_type_kind_t ikk = VELO_IN_KEY_KIND(in->arg);
            sp -= vm_kind_slots(ikk);
            velo_lang_value_t key = vm_keyed_operand(stack, sp, ikk);
            if (ikk == VELO_LT_BOOL) {
                key = velo_lang_int(key.as.b ? 1 : 0); /* bool is int here */
            }
            int64_t cslot = stack[--sp];
            bool found = false;
            switch (in_container_tag(VELO_CONTAINER_KIND(in->arg))) {
            case VELO_LANG_STRING: {
                /* arg 1 = `int in bytes` BYTE MEMBERSHIP (DEC-B-10): the key is an int, not a string, and the runtime
                 * object cannot tell a bytes container from a str, so the
                 * compiler baked the static decision. An int outside 0..255 is simply
                 * absent — no fault. arg 0 is the substring / subsequence
                 * test for a str or bytes key. */
                const struct velo_lang_string *cs = VM_SLOT_STR(cslot);
                if (VELO_IN_FLAG(in->arg) == VELO_OP_IN_BYTE) {
                    found = key.as.i >= 0 && key.as.i <= 255 &&
                            velo_lang_str_len(cs) > 0 &&
                            memchr(velo_lang_str_bytes(cs), (int)key.as.i,
                                   velo_lang_str_len(cs)) != NULL;
                    break;
                }
                found = velo_cgstr_span_find(
                            velo_lang_str_bytes(cs),
                            (int64_t)velo_lang_str_len(cs),
                            velo_lang_str_bytes(key.as.str),
                            (int64_t)velo_lang_str_len(key.as.str)) >= 0;
                break;
            }
            case VELO_LANG_INT:
                /* `f in x` on a `@flags` enum (an int at runtime — the only
                 * way the checker lets an int-kind value reach OP_IN's right
                 * side): every set bit of f present in x. */
                found = (cslot & key.as.i) == key.as.i;
                break;
#define VM_KEYED_ARM VM_KEYED_ARM_IN
#include "velo/lang/vm_ops_keyed.inc"
#undef VM_KEYED_ARM
            case VELO_LANG_LIST:
                found = list_contains(
                    VM_SLOT_PTR(const struct velo_lang_list, cslot), key,
                    VELO_IN_KEY_KIND(in->arg));
                break;
            default:
                break; /* unreachable: the checker guarantees a container */
            }
            VM_PUSH_BOOL(found);
            VM_NEXT;
        }
