/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_tensor.inc -- the Array/Tensor library (velo_lang_array_*, the shared
 * tensor core): construction, indexing, views, the compute kernels and the
 * fused chain.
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
 *
 * NO ARM READS AN OPERAND'S RUNTIME TAG (docs/vm-debox-design.md §R1 row 3). Every operand here is STATICALLY an
 * `int` (a shape extent, an index, a slice bound or step, an axis) or an
 * Array, and the checker refuses anything else, so an int is its one slot
 * and an Array its pointer slot. Whether an OPTIONAL operand
 * is present (a slice step) rides the opcode's own arg, never a None tag;
 * the one scalar whose class is data (a broadcast scalar) has it baked in
 * the arg (VELO_TENSOR_SCALAR_FLOAT) or follows the leaves' dtype. An
 * element / reduction read out of an Array is an int or a float by the
 * dtype and is pushed by that kind (velo_lang_array_elem_kind, a bare value:
 * the lane compares it to the compiler's row). The "internal: ... non-Array"
 * arms that remain test the Array POINTER for NULL -- the defensive floor a compiler bug lands
 * on, with no tag read.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

        VM_OP(ARRAY_NEW) {
            /* `Array[F32](n)` / `Array[F32, 8]()` / `Tensor[F32, [2, 3]]()` —
             * the SHAPE is on the stack for every spelling (see the opcode's
             * own note); the dtype is the arg's low byte and the rank the
             * next. An extent the checker could not see (the dynamic rank-1
             * length) is validated by velo_lang_array_new through the ONE
             * velo_tensor_elems / velo_array_bytes rule both backends read, so
             * a shape legal natively cannot fault here. */
            int64_t shape[VELO_TENSOR_MAX_RANK];
            uint8_t nd = (uint8_t)((in->arg >> 8) & 0xff);
            if (nd == 0 || nd > VELO_TENSOR_MAX_RANK) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof msg, "internal: bad tensor rank");
                goto done;
            }
            for (uint8_t k = nd; k > 0; k--) {
                shape[k - 1] = VM_POP_INT();
            }
            struct velo_lang_array *arr = velo_lang_array_new(
                &root->array_pool, (velo_dtype_t)(in->arg & 0xff), shape, nd);
            if (arr == NULL) {
                /* NAME THE OFFENDING EXTENT, not axis 0: only a dynamic
                 * rank-1 length can fail here today (every static extent is a
                 * compile error), but a message that hardcodes axis 0 would
                 * name the wrong one the day another can. */
                int64_t bad = shape[0];
                bool per_axis = false;
                for (uint8_t k = 0; k < nd; k++) {
                    if (shape[k] < 0 || shape[k] > VELO_ARRAY_MAX_LEN) {
                        bad = shape[k];
                        per_axis = true;
                        break;
                    }
                }
                rc = VELO_ERROR_LANG_RUNTIME;
                if (per_axis) {
                    snprintf(msg, sizeof msg,
                             VELO_LANG_FAULT_ARRAY_LEN_FMT,
                             (long long)VELO_ARRAY_MAX_LEN, (long long)bad);
                } else {
                    /* Every axis is in range on its own; the PRODUCT is not
                     * (velo_tensor_elems refused it). Reachable since a
                     * dynamic rank-2 tensor: naming an in-range
                     * axis here was the review's "wrong property" class. */
                    snprintf(msg, sizeof msg,
                             VELO_LANG_FAULT_TENSOR_TOTAL_FMT,
                             (long long)VELO_ARRAY_MAX_LEN);
                }
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, arr);
            VM_NEXT;
        }
        VM_OP(TENSOR_INDEX)
        VM_OP(TENSOR_INDEX_SET)
        VM_OP(TENSOR_INDEX_PEEK) {
            /* `t[i, j]`, `t[i, j] = v` and the read half of `t[i, j] += v`.
             * ONE arm for all three directions: the operand
             * shapes differ only in what is popped and what is left, and every
             * rule they share — the rank test, the negative normalisation, the
             * per-axis bound — lives once in velo_tensor_offset, which the
             * emitted C calls too. */
            int64_t idxbuf[VELO_TENSOR_MAX_RANK];
            bool store = in->op == VELO_OP_TENSOR_INDEX_SET;
            bool peek = in->op == VELO_OP_TENSOR_INDEX_PEEK;
            velo_lang_value_t sv = velo_lang_none();
            uint8_t nd = (uint8_t)in->arg;
            size_t argp = 0;
            if (nd == 0 || nd > VELO_TENSOR_MAX_RANK) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof msg, "internal: bad tensor rank");
                goto done;
            }
            if (store) {
                /* the stored element at its static kind (the arg's) */
                VM_POP_BARE_INTO(VELO_STORE_VALUE_KIND(in->arg), sv);
            }
            /* PEEK leaves the array and the indices where they are — the store
             * that follows consumes them — so it reads DOWN the stack instead
             * of popping. */
            argp = sp;
            for (uint8_t k = nd; k > 0; k--) {
                idxbuf[k - 1] = stack[peek ? argp - (nd - k + 1) : --sp];
            }
            struct velo_lang_array *tbase = VM_SLOT_PTR(
                struct velo_lang_array, peek ? stack[argp - nd - 1] : stack[--sp]);
            if (tbase == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "indexing requires an Array, list, tuple, range, "
                         "string, or dict");
                goto done;
            }
            velo_lang_value_t got = velo_lang_int(0);
            if (store) {
                velo_error_code_t src = array_store_report(
                    velo_lang_array_set(tbase, idxbuf, nd, sv,
                                        VELO_STORE_VALUE_KIND(in->arg)),
                    msg,
                    sizeof(msg));
                if (src != VELO_SUCCESS) {
                    rc = src;
                    goto done;
                }
            } else if (!velo_lang_array_get(tbase, idxbuf, nd, &got)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_INDEX_RANGE);
                goto done;
            }
            if (!store) {
                VM_PUSH_BARE(velo_lang_array_elem_kind(tbase), got);
            }
            VM_NEXT;
        }
        VM_OP(TENSOR_RESHAPE) {
            int64_t shape[VELO_TENSOR_MAX_RANK];
            uint8_t nd = (uint8_t)in->arg;
            if (nd == 0 || nd > VELO_TENSOR_MAX_RANK) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof msg, "internal: bad tensor rank");
                goto done;
            }
            for (uint8_t k = nd; k > 0; k--) {
                shape[k - 1] = VM_POP_INT();
            }
            const struct velo_lang_array *src =
                VM_POP_PTR(const struct velo_lang_array);
            /* THE COUNT AGREEMENT IS A REACHABLE FAULT, and
             * it is asked HERE rather than left to the helper's NULL because
             * the helper folds two refusals into one answer. Until a run-time
             * target extent could be written, T4's static rule guaranteed the
             * counts agreed and "not contiguous" was the only thing a NULL
             * could mean; a `a.reshape[r, c]()` whose product misses now
             * reaches the same NULL and must not be told it has a transposed
             * source. */
            int64_t rs_want = velo_tensor_elems(shape, nd);
            if (src != NULL &&
                (rs_want < 0 || (size_t)rs_want != src->count)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg), VELO_LANG_FAULT_RESHAPE_COUNT_FMT,
                         (long long)src->count, (long long)rs_want);
                goto done;
            }
            struct velo_lang_array *v =
                src != NULL
                    ? velo_lang_array_reshape(&root->array_pool, src, shape, nd)
                    : NULL;
            if (v == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_RESHAPE_NOT_CONTIGUOUS);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_ROW) {
            /* `t[i]` at a RUN-TIME index — the RANK-REDUCING
             * view. The stack discipline is TENSOR_INDEX's (axis 0 deepest),
             * and so is the index rule: `velo_lang_array_row` bounds-checks
             * through `velo_tensor_offset`, so an out-of-range row reports
             * exactly what an out-of-range element does, at this line. */
            int64_t idxbuf[VELO_TENSOR_MAX_RANK];
            uint8_t nix = (uint8_t)in->arg;
            if (nix == 0 || nix > VELO_TENSOR_MAX_RANK) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof msg, "internal: bad tensor rank");
                goto done;
            }
            for (uint8_t k = nix; k > 0; k--) {
                idxbuf[k - 1] = VM_POP_INT();
            }
            const struct velo_lang_array *rbase =
                VM_POP_PTR(const struct velo_lang_array);
            struct velo_lang_array *v =
                rbase != NULL
                    ? velo_lang_array_row(&root->array_pool, rbase, idxbuf, nix)
                    : NULL;
            if (v == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_INDEX_RANGE);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_TRANSPOSE) {
            const struct velo_lang_array *tb =
                VM_POP_PTR(const struct velo_lang_array);
            struct velo_lang_array *v =
                tb != NULL ? velo_lang_array_transpose(&root->array_pool, tb)
                           : NULL;
            if (v == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_SLICE) {
            /* The OPTIONAL step is popped FIRST when present —
             * compiler.c pushed it last, after `hi` — and defaults to 1 (the
             * pre-S2 behaviour) when `arg` says the program wrote no third
             * bracket arg. */
            int64_t step = 1;
            if (in->arg != 0) {
                step = VM_POP_INT();
            }
            int64_t hv = VM_POP_INT();
            int64_t lv = VM_POP_INT();
            const struct velo_lang_array *sb =
                VM_POP_PTR(const struct velo_lang_array);
            struct velo_lang_array *v =
                sb != NULL ? velo_lang_array_slice(&root->array_pool, sb, lv,
                                                   hv, step)
                           : NULL;
            if (v == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SLICE_RANGE);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        /* THE FOUR COMPUTE KERNELS. Each pops its operands,
         * mints a result in the run's pool and calls the SHARED CORE through
         * `velo_lang_array_*` — no arithmetic on this side, so the emitted C
         * and the VM cannot answer differently. The two failure reports are
         * kept apart on purpose: a NULL is an allocation failure, and a
         * non-OK verdict on a real object is the kernel's own refusal. */
        VM_OP(TENSOR_BINOP)
        VM_OP(TENSOR_MATMUL) {
            const struct velo_lang_array *bva =
                VM_POP_PTR(const struct velo_lang_array);
            const struct velo_lang_array *ava =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (ava == NULL || bva == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a tensor kernel got a non-Array operand");
                goto done;
            }
            v = in->op == VELO_OP_TENSOR_MATMUL
                    ? velo_lang_array_matmul(&root->array_pool, ava, bva,
                                             in->arg != 0, &st)
                    : velo_lang_array_binop(&root->array_pool, in->arg, ava,
                                            bva, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_BINOP_SCALAR) {
            /* TENSOR-SCALAR BROADCAST. `arg` packs the operator
             * and which SIDE the program wrote the scalar on — `-` and `/` do
             * not commute — and the operands were pushed in SOURCE order, so
             * which stack slot holds the tensor follows from that one bit
             * rather than from a tag test on both. */
            bool s_right = VELO_TENSOR_SCALAR_RIGHT(in->arg);
            /* the scalar's class is the arg's (float, else an int-like) */
            velo_lang_type_kind_t sk = VELO_TENSOR_SCALAR_FLOAT(in->arg)
                                           ? VELO_LT_FLOAT
                                           : VELO_LT_INT;
            int64_t bslot = stack[--sp];
            int64_t aslot = stack[--sp];
            const struct velo_lang_array *tv = VM_SLOT_PTR(
                const struct velo_lang_array, s_right ? aslot : bslot);
            velo_lang_value_t sv =
                velo_lang_slot_value(s_right ? bslot : aslot, sk);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (tv == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a tensor kernel got a non-Array operand");
                goto done;
            }
            v = velo_lang_array_binop_scalar(&root->array_pool,
                                             VELO_TENSOR_SCALAR_OP(in->arg), tv,
                                             sv, s_right, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_RELU) {
            const struct velo_lang_array *ra =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            /* THE EXPLICIT KIND TEST THE OTHER THREE ARMS CARRY. Folding it
             * into a NULL would land on the `NULL && st == OK` arm below and
             * report a compiler bug as an allocation failure — the one answer
             * a task can act on that would be a lie, and it would make this
             * block's own comment false for exactly one of its four arms. */
            if (ra == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: relu() got a non-Array receiver");
                goto done;
            }
            v = velo_lang_array_relu(&root->array_pool, ra, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_ABS) {
            const struct velo_lang_array *ra =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (ra == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: abs() got a non-Array receiver");
                goto done;
            }
            v = velo_lang_array_abs(&root->array_pool, ra, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_SUM) {
            const struct velo_lang_array *sa =
                VM_POP_PTR(const struct velo_lang_array);
            if (sa == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: sum() got a non-Array receiver");
                goto done;
            }
            VM_PUSH_BARE(velo_lang_array_elem_kind(sa),
                         velo_lang_array_sum(sa));
            VM_NEXT;
        }
        VM_OP(TENSOR_MEAN) {
            /* The SAME arm as TENSOR_SUM just
             * above, differing only in which wrapper computes the answer —
             * sum()/count against sum()'s own accumulator, FLOAT-CLASS ONLY
             * (the checker's own refusal). */
            const struct velo_lang_array *ma =
                VM_POP_PTR(const struct velo_lang_array);
            if (ma == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: mean() got a non-Array receiver");
                goto done;
            }
            VM_PUSH_BARE(VELO_LT_FLOAT, velo_lang_array_mean(ma));
            VM_NEXT;
        }
        VM_OP(TENSOR_REDUCE_AXIS) {
            /* `t.sum(axis=k)` / `t.mean(axis=k)` (classifier C5)
             * — pop the axis, then the array, told apart from every other
             * tensor-kernel opcode by taking TWO operands, mirroring
             * TENSOR_MATMUL's own two-pop shape. `arg` is 1 for `mean`. */
            int64_t axv = VM_POP_INT();
            const struct velo_lang_array *xa =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (xa == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: an axis reduction got a non-Array "
                         "receiver");
                goto done;
            }
            v = velo_lang_array_reduce_axis(&root->array_pool, xa, axv,
                                            in->arg != 0, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_UNARYFN) {
            /* THE TRANSCENDENTAL KERNELS (classifier C4):
             * `exp`/`log`/`sigmoid`/`tanh`, told apart by `in->arg` — the
             * same ONE-opcode-plus-flag shape VELO_OP_TENSOR_MATMUL's own
             * comment names. Otherwise byte-for-byte the RELU arm above. */
            const struct velo_lang_array *ua =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (ua == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a transcendental kernel got a non-Array "
                         "receiver");
                goto done;
            }
            v = velo_lang_array_unaryfn(&root->array_pool, in->arg, ua, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_LAYER_NORM)
        VM_OP(TENSOR_RMS_NORM) {
            bool layer = in->op == VELO_OP_TENSOR_LAYER_NORM;
            double eps = VM_POP_F64();
            const struct velo_lang_array *nb =
                layer ? VM_POP_PTR(const struct velo_lang_array) : NULL;
            const struct velo_lang_array *ng =
                VM_POP_PTR(const struct velo_lang_array);
            const struct velo_lang_array *na =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (na == NULL || ng == NULL || (layer && nb == NULL)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: a norm kernel got a non-Array operand");
                goto done;
            }
            v = velo_lang_array_norm(&root->array_pool, na, ng, nb, eps, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_TAKE) {
            const struct velo_lang_list *ids =
                VM_POP_PTR(const struct velo_lang_list);
            const struct velo_lang_array *ta =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (ta == NULL || ids == NULL ||
                (ids->body.velo__len > 0 && ids->elem_kind != VELO_LT_INT)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: take() got a non-Array receiver or ids "
                         "that are not a List[int]");
                goto done;
            }
            v = velo_lang_array_take(&root->array_pool, ta,
                                     ids->body.velo__items,
                                     ids->body.velo__len, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_MAX) {
            const struct velo_lang_array *xa =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            velo_lang_value_t r;
            if (xa == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: max() got a non-Array receiver");
                goto done;
            }
            r = velo_lang_array_max(xa, in->arg != 0, &st);
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_BARE(in->arg != 0 ? VELO_LT_INT
                                      : velo_lang_array_elem_kind(xa),
                         r);
            VM_NEXT;
        }
        VM_OP(TENSOR_TOP_K) {
            int64_t k = VM_POP_INT();
            const struct velo_lang_array *ka =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_list *lv;
            if (ka == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: top_k() got a non-Array receiver");
                goto done;
            }
            lv = velo_lang_array_top_k(&root->pool, ka, k, &st);
            if (lv == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, lv);
            VM_NEXT;
        }
        VM_OP(TENSOR_NORMALIZE) {
            double eps = VM_POP_F64();
            const struct velo_lang_array *na =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (na == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: normalize() got a non-Array receiver");
                goto done;
            }
            v = velo_lang_array_normalize(&root->array_pool, na, eps, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        VM_OP(TENSOR_SOFTMAX) {
            /* `arg` 1: the axis is on top (causal= came first, or no axis=) */
            bool causal = false;
            int64_t axv = 0;
            if (in->arg != 0) {
                axv = VM_POP_INT();
                causal = VM_POP_BOOL();
            } else {
                causal = VM_POP_BOOL();
                axv = VM_POP_INT();
            }
            const struct velo_lang_array *sa =
                VM_POP_PTR(const struct velo_lang_array);
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            if (sa == NULL) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "internal: softmax got a non-Array receiver");
                goto done;
            }
            v = velo_lang_array_softmax(&root->array_pool, sa, axv, causal,
                                        &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
        /* THE FUSED-CHAIN PAIR (bytecode.h has the
         * full contract). Together they are the VM's twin of the C backend's
         * automatic elementwise fusion — see fuse.h for why leaving the VM on
         * the always-materialise TENSOR_BINOP path is a silent divergence
         * from native's single-rounding answer. */
        VM_OP(TENSOR_FUSE_TEST) {
            int32_t nleaves = in->arg;
            bool ok = !velo_lang_trap_numeric_enabled();
            if (ok) {
                const struct velo_lang_array *first = VM_SLOT_PTR(
                    const struct velo_lang_array, stack[sp - nleaves]);
                ok = velo_lang_array_flat(first);
                for (int32_t i = 1; ok && i < nleaves; i++) {
                    const struct velo_lang_array *cur = VM_SLOT_PTR(
                        const struct velo_lang_array, stack[sp - nleaves + i]);
                    ok = velo_lang_array_fuse_ok(first, cur);
                }
            }
            /* PEEKS, never pops: both arms after the branch need these same
             * `nleaves` leaves — the fused opcode consumes them, the FALSE
             * jump target drops them and recompiles the chain (compiler.c's
             * compile_fused_bind). */
            VM_PUSH_BOOL(ok);
            VM_NEXT;
        }
        VM_OP(TENSOR_FUSED_BINOP) {
            const velo_fuse_recipe_t *recipe = &chunk->fuse_recipes[in->arg];
            struct velo_lang_array *leaves[VELO_FUSE_MAX_LEAVES];
            velo_lang_value_t scalars[VELO_FUSE_MAX_LEAVES];
            velo_tensor_kern_t st = VELO_TENSOR_KERN_OK;
            struct velo_lang_array *v;
            uint32_t nleaves = recipe->nleaves;
            uint32_t nscalars = recipe->nscalars;
            sp -= (int)nleaves;
            for (uint32_t i = 0; i < nleaves; i++) {
                leaves[i] = VM_SLOT_PTR(struct velo_lang_array, stack[sp + i]);
            }
            /* The BROADCAST operands sit BELOW the leaves, in the
             * compiler's own push order, which is why FUSE_TEST's peek at the
             * top `nleaves` slots saw only blocks. Each is one slot whose
             * class is the chain's -- the RECIPE's cached dtype class (a
             * float on a float-class chain, which the compiler widened the
             * scalar to; else an int), the same field the kind walker pops
             * them by (soundness review S1: a runtime dtype read here let a
             * dropped I2F slip past both). */
            bool fflt = recipe->is_float != 0;
            sp -= (int)nscalars;
            for (uint32_t i = 0; i < nscalars; i++) {
                scalars[i] = velo_lang_slot_value(
                    stack[sp + i], fflt ? VELO_LT_FLOAT : VELO_LT_INT);
            }
            v = velo_lang_array_fused_eval(&root->array_pool, recipe, leaves,
                                           nleaves, scalars, nscalars, &st);
            if (v == NULL && st == VELO_TENSOR_KERN_OK) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            rc = tensor_kern_report(st, msg, sizeof(msg));
            if (rc != VELO_SUCCESS) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_ARRAY, v);
            VM_NEXT;
        }
