/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_shared.inc
 * @brief The VM's shared-collection opcodes (SHARED_*) and served Dict ones
 *        (SERVED_*): thin calls into the ONE runtime library native calls
 *        too (velo/lang/shared_coll.h, velo/lang/served.h).
 *
 * A key and a value are one bare slot word each (an int-like key, a str's
 * body pointer -- the VM's string slot -- or a scalar value), so an arm
 * moves the word as it is, but for a str value read, which is the
 * collection's copy and is copied into the run's string pool before the
 * push (vm_shared_copy_out). A Dict's key column holds the same words.
 * Compiled -- and clang-tidy'd -- through vm.c's translation unit; not
 * clang-formatted (.clang-format-ignore).
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

        VM_OP(SHARED_NEW) {
            bool is_set = VELO_SHARED_NEW_IS_SET(in->arg);
            velo_lang_shared_t *sh = velo_lang_shared_new(
                &root->chan_pool, is_set,
                (velo_lang_shared_keys_t)VELO_SHARED_NEW_KEYS(in->arg),
                (velo_lang_shared_values_t)VELO_SHARED_NEW_VALUES(in->arg));
            if (sh == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(is_set ? VELO_LT_SHARED_SET : VELO_LT_SHARED_DICT, sh);
            VM_NEXT;
        }
        VM_OP(SHARED_OF) {
            const struct velo_lang_dict *src =
                VM_POP_PTR(const struct velo_lang_dict);
            velo_lang_shared_t *sh = velo_lang_shared_new(
                &root->chan_pool, false,
                (velo_lang_shared_keys_t)VELO_SHARED_NEW_KEYS(in->arg),
                (velo_lang_shared_values_t)VELO_SHARED_NEW_VALUES(in->arg));
            bool of_ok = sh != NULL;
            for (int64_t i = 0; of_ok && i < src->keys.velo__len; i++) {
                of_ok = velo_lang_shared_store(sh, src->keys.velo__items[i],
                                               (uint64_t)src->values[i]);
            }
            if (!of_ok) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_SHARED_DICT, sh);
            VM_NEXT;
        }
        VM_OP(SHARED_GET) {
            int64_t key = VM_POP_INT();
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            uint64_t word = 0;
            if (!velo_lang_shared_find(sh, key, &word)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_KEY_NOT_FOUND);
                goto done;
            }
            if (!vm_shared_copy_out(&root->string_pool,
                                    (velo_lang_type_kind_t)in->arg, &word)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            stack[sp] = (int64_t)word;
            VM_STAMP_AT(stamps, sp, (velo_lang_type_kind_t)in->arg);
            sp++;
            VM_NEXT;
        }
        VM_OP(SHARED_SETDEFAULT) {
            int64_t dflt = VM_POP_INT();
            int64_t key = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            uint64_t got = 0;
            if (!velo_lang_shared_setdefault(sh, key, (uint64_t)dflt, &got) ||
                !vm_shared_copy_out(&root->string_pool,
                                    (velo_lang_type_kind_t)in->arg, &got)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            stack[sp] = (int64_t)got;
            VM_STAMP_AT(stamps, sp, (velo_lang_type_kind_t)in->arg);
            sp++;
            VM_NEXT;
        }
        VM_OP(SHARED_GET_OR) {
            int64_t dflt = VM_POP_INT();
            int64_t key = VM_POP_INT();
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            uint64_t got = velo_lang_shared_get_or(sh, key, (uint64_t)dflt);
            if (!vm_shared_copy_out(&root->string_pool,
                                    (velo_lang_type_kind_t)in->arg, &got)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            stack[sp] = (int64_t)got;
            VM_STAMP_AT(stamps, sp, (velo_lang_type_kind_t)in->arg);
            sp++;
            VM_NEXT;
        }
        VM_OP(SHARED_HAS) {
            int64_t key = VM_POP_INT();
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            VM_PUSH_BOOL(velo_lang_shared_contains(sh, key));
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_HAS) {
            int64_t needle = VM_POP_INT();
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            VM_PUSH_BOOL(velo_lang_shared_list_has(
                             sh, (velo_lang_shared_needle_t)in->arg,
                             (uint64_t)needle, NULL) != 0);
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_SLICE) {
            int64_t hi = VELO_SHARED_SLICE_HAS_HI(in->arg) ? VM_POP_INT() : 0;
            int64_t lo = VELO_SHARED_SLICE_HAS_LO(in->arg) ? VM_POP_INT() : 0;
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            vm_keyed_ctx_t slice_kc;
            velo_cgkeyed_ops slice_kops = vm_keyed_open(&slice_kc, program, VM_DEPTH);
            vm_shared_copy_t slice = {
                &root->string_pool, NULL, NULL, NULL,
                VELO_LT_INT,
                (velo_lang_type_kind_t)VELO_SHARED_SLICE_ELEM_KIND(in->arg),
                &slice_kops};
            slice.list = velo_lang_list_new(&root->pool, 0, slice.value_kind);
            /* A walk stopped by OOM leaves a partial copy to its pool. */
            if (slice.list == NULL ||
                velo_lang_shared_list_range(
                    sh, VELO_SHARED_SLICE_HAS_LO(in->arg), lo,
                    VELO_SHARED_SLICE_HAS_HI(in->arg), hi,
                    vm_shared_copy_visit, &slice) != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_LIST, slice.list);
            VM_NEXT;
        }
        VM_OP(SHARED_LEN) {
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            VM_PUSH_INT(velo_lang_shared_len(sh));
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_NEW) {
            velo_lang_shared_t *sh = velo_lang_shared_list_new(
                &root->chan_pool, (velo_lang_shared_values_t)in->arg);
            if (sh == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_SHARED_LIST, sh);
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_GET) {
            int64_t index = VM_POP_INT();
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            uint64_t word = 0;
            int fault = velo_lang_shared_list_get(sh, index, &word);
            if (fault == 0 &&
                !vm_shared_copy_out(&root->string_pool,
                                    (velo_lang_type_kind_t)in->arg, &word)) {
                fault = VELO_LANG_FAULT_OOM;
            }
            if (fault != 0) {
                rc = fault == VELO_LANG_FAULT_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                  : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            stack[sp] = (int64_t)word;
            VM_STAMP_AT(stamps, sp, (velo_lang_type_kind_t)in->arg);
            sp++;
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_SET) {
            int64_t word = VM_POP_INT();
            int64_t index = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            int fault = velo_lang_shared_list_set(sh, index, (uint64_t)word);
            if (fault != 0) {
                rc = fault == VELO_LANG_FAULT_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                  : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_APPEND) {
            int64_t word = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            if (velo_lang_shared_list_append(sh, (uint64_t)word) != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_LIST_POP) {
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            uint64_t word = 0;
            int fault = velo_lang_shared_list_pop(sh, &word);
            if (fault == 0) {
                uint64_t popped = word;
                if (!vm_shared_copy_out(&root->string_pool,
                                        (velo_lang_type_kind_t)in->arg,
                                        &word)) {
                    fault = VELO_LANG_FAULT_OOM;
                }
                velo_lang_shared_list_release(sh, popped);
            }
            if (fault != 0) {
                rc = fault == VELO_LANG_FAULT_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                  : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            stack[sp] = (int64_t)word;
            VM_STAMP_AT(stamps, sp, (velo_lang_type_kind_t)in->arg);
            sp++;
            VM_NEXT;
        }
        VM_OP(SHARED_STORE) {
            int64_t word = VM_POP_INT();
            int64_t key = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            if (!velo_lang_shared_store(sh, key, (uint64_t)word)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_ADD) {
            int64_t key = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            if (!velo_lang_shared_store(sh, key, 0)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_REMOVE) {
            int64_t key = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            int removed = velo_lang_shared_remove(sh, key);
            if (removed <= 0) {
                rc = removed < 0 ? VELO_ERROR_OUT_OF_MEMORY
                                 : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              removed < 0 ? VELO_LANG_FAULT_OOM
                              : in->arg != 0
                                  ? VELO_LANG_FAULT_SET_REMOVE_MISSING
                                  : VELO_LANG_FAULT_KEY_NOT_FOUND);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_UPDATE) {
            int64_t operand = VM_POP_INT();
            int64_t key = VM_POP_INT();
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            velo_lang_shared_op_t update_op =
                (velo_lang_shared_op_t)VELO_SHARED_UPDATE_OP(in->arg);
            bool update_float = VELO_SHARED_UPDATE_IS_FLOAT(in->arg);
            int fault = VELO_SHARED_UPDATE_IS_LIST(in->arg)
                            ? velo_lang_shared_list_update(sh, key, update_op,
                                                           update_float,
                                                           (uint64_t)operand)
                            : velo_lang_shared_update(sh, key, update_op,
                                                      update_float,
                                                      (uint64_t)operand);
            if (fault != 0) {
                rc = fault == VELO_LANG_FAULT_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                  : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_BULK) {
            /* The plain source's entries as word arrays (a key as the
             * collection's key word, a value as its slot word, narrowed to
             * the collection's value kind), then ONE runtime call. */
            int bulk_src = VELO_SHARED_BULK_SRC(in->arg);
            velo_lang_type_kind_t bulk_kk =
                (velo_lang_type_kind_t)VELO_SHARED_BULK_KEY_KIND(in->arg);
            velo_lang_type_kind_t bulk_vk =
                (velo_lang_type_kind_t)VELO_SHARED_BULK_VALUE_KIND(in->arg);
            const void *bulk_from = VM_POP_PTR(const void);
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            const struct velo_lang_set *bulk_set = bulk_from;
            const struct velo_lang_list *bulk_list = bulk_from;
            const struct velo_lang_dict *bulk_dict = bulk_from;
            size_t bulk_n = bulk_src == VELO_SHARED_BULK_SRC_SET
                                ? velo_lang_set_count(bulk_set)
                            : bulk_src == VELO_SHARED_BULK_SRC_DICT
                                ? (size_t)bulk_dict->keys.velo__len
                                : velo_lang_list_len(bulk_list);
            bool bulk_extend =
                VELO_SHARED_BULK_OP(in->arg) == VELO_SHARED_BULK_EXTEND;
            bool bulk_values = bulk_src == VELO_SHARED_BULK_SRC_DICT ||
                               bulk_src == VELO_SHARED_BULK_SRC_PAIRS ||
                               bulk_extend;
            size_t bulk_bytes = (bulk_n > 0 ? bulk_n : 1) * sizeof(int64_t);
            int64_t *bulk_k = bulk_extend ? NULL : malloc(bulk_bytes);
            uint64_t *bulk_v = bulk_values ? malloc(bulk_bytes) : NULL;
            int fault = VELO_LANG_FAULT_OOM;
            if ((bulk_extend || bulk_k != NULL) &&
                (!bulk_values || bulk_v != NULL)) {
                for (size_t i = 0; i < bulk_n; i++) {
                    switch (bulk_src) {
                    case VELO_SHARED_BULK_SRC_SET:
                        bulk_k[i] = bulk_set->body.velo__items[i];
                        break;
                    case VELO_SHARED_BULK_SRC_DICT:
                        bulk_k[i] = bulk_dict->keys.velo__items[i];
                        bulk_v[i] = (uint64_t)velo_lang_cell_narrow_slot(
                            velo_lang_dict_value_cell_at(bulk_dict, i),
                            bulk_vk);
                        break;
                    case VELO_SHARED_BULK_SRC_PAIRS: {
                        const struct velo_lang_list *pair =
                            velo_lang_list_get_payload(bulk_list, i).as.list;
                        bulk_k[i] = velo_lang_keyed_slot(
                            velo_lang_list_get_payload(pair, 0), bulk_kk);
                        bulk_v[i] = (uint64_t)velo_lang_cell_narrow_slot(
                            velo_lang_list_get_cell(pair, 1), bulk_vk);
                        break;
                    }
                    default:
                        if (bulk_extend) {
                            bulk_v[i] = (uint64_t)velo_lang_cell_narrow_slot(
                                velo_lang_list_get_cell(bulk_list, i), bulk_vk);
                            break;
                        }
                        bulk_k[i] = velo_lang_keyed_slot(
                            velo_lang_list_get_payload(bulk_list, i), bulk_kk);
                        break;
                    }
                }
                switch (VELO_SHARED_BULK_OP(in->arg)) {
                case VELO_SHARED_BULK_EXTEND:
                    fault = velo_lang_shared_list_extend(sh, bulk_v, bulk_n);
                    break;
                case VELO_SHARED_BULK_REMOVE:
                    fault = velo_lang_shared_remove_many(sh, bulk_k, bulk_n);
                    break;
                case VELO_SHARED_BULK_INTERSECT:
                    fault = velo_lang_shared_intersect_many(sh, bulk_k, bulk_n);
                    break;
                default:
                    fault = velo_lang_shared_store_many(sh, bulk_k, bulk_v,
                                                        bulk_n);
                    break;
                }
            }
            free(bulk_k);
            free(bulk_v);
            if (fault != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(SHARED_COPY) {
            /* One snapshot of the handle on TOS into a new plain Set, Dict
             * or List (vm_shared_copy_visit). */
            const velo_lang_shared_t *sh =
                VM_POP_PTR(const velo_lang_shared_t);
            bool copy_set = VELO_SHARED_COPY_IS_SET(in->arg);
            vm_keyed_ctx_t copy_kc;
            velo_cgkeyed_ops copy_kops = vm_keyed_open(&copy_kc, program, VM_DEPTH);
            bool copy_list = VELO_SHARED_COPY_IS_LIST(in->arg);
            vm_shared_copy_t copy = {
                &root->string_pool, NULL, NULL, NULL,
                (velo_lang_type_kind_t)VELO_SHARED_COPY_KEY_KIND(in->arg),
                (velo_lang_type_kind_t)VELO_SHARED_COPY_VALUE_KIND(in->arg),
                &copy_kops};
            if (copy_list) {
                copy.list = velo_lang_list_new(&root->pool, 0, copy.value_kind);
            } else if (copy_set) {
                copy.set = velo_lang_set_new(&root->set_pool);
                if (copy.set != NULL) {
                    copy.set->elem_kind = copy.key_kind;
                }
            } else {
                copy.dict = velo_lang_dict_new(&root->dict_pool,
                                               copy.key_kind, copy.value_kind);
            }
            /* A walk stopped by OOM leaves a partial copy to its pool. */
            if ((copy.set == NULL && copy.dict == NULL &&
                 copy.list == NULL) ||
                velo_lang_shared_walk(sh, vm_shared_copy_visit, &copy) != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            if (copy_list) {
                VM_PUSH_PTR(VELO_LT_LIST, copy.list);
            } else if (copy_set) {
                VM_PUSH_PTR(VELO_LT_SET, copy.set);
            } else {
                VM_PUSH_PTR(VELO_LT_DICT, copy.dict);
            }
            VM_NEXT;
        }
        VM_OP(TXN_BEGIN) {
            velo_lang_shared_t *sh = VM_POP_PTR(velo_lang_shared_t);
            int fault = velo_lang_shared_txn_begin(sh);
            if (fault != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(TXN_COMMIT) {
            bool committed = true;
            int fault = velo_lang_shared_txn_commit(&committed);
            if (fault != 0) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            VM_PUSH_BOOL(committed);
            VM_NEXT;
        }
        VM_OP(TXN_ABORT) {
            velo_lang_shared_txn_abort();
            VM_NEXT;
        }
        VM_OP(SERVED_NEW) {
            velo_lang_served_t *sv = velo_lang_served_new(
                &root->chan_pool,
                (velo_lang_shared_keys_t)VELO_SHARED_NEW_KEYS(in->arg),
                (velo_lang_shared_values_t)VELO_SHARED_NEW_VALUES(in->arg));
            if (sv == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_SERVED_DICT, sv);
            VM_NEXT;
        }
        VM_OP(SERVED_OF) {
            const struct velo_lang_dict *src =
                VM_POP_PTR(const struct velo_lang_dict);
            velo_lang_served_t *sv = velo_lang_served_create(
                (velo_lang_shared_keys_t)VELO_SHARED_NEW_KEYS(in->arg),
                (velo_lang_shared_values_t)VELO_SHARED_NEW_VALUES(in->arg));
            bool of_ok = sv != NULL;
            for (int64_t i = 0; of_ok && i < src->keys.velo__len; i++) {
                of_ok = velo_lang_served_seed(sv, src->keys.velo__items[i],
                                              (uint64_t)src->values[i]);
            }
            if (!of_ok) {
                velo_lang_served_destroy(sv);
                sv = NULL;
            } else if (!velo_lang_served_start(sv, &root->chan_pool)) {
                sv = NULL; /* start destroyed it */
            }
            if (sv == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_SERVED_DICT, sv);
            VM_NEXT;
        }
        VM_OP(SERVED) {
            /* Peek the operands: the opcode re-runs after its park, and only
             * the pass that takes the answer pops them. vm->served is the
             * phase (NULL = not posted yet). */
            velo_lang_served_op_t sop =
                (velo_lang_served_op_t)VELO_SERVED_OP(in->arg);
            int nops = velo_lang_served_operands(sop);
            if (vm->served == NULL) {
                velo_lang_served_t *sv =
                    VM_SLOT_PTR(velo_lang_served_t, stack[sp - nops]);
                uint64_t key = nops >= 2 ? (uint64_t)stack[sp - nops + 1] : 0;
                uint64_t word = nops == 3 ? (uint64_t)stack[sp - 1] : 0;
                vm->served = velo_lang_served_post(
                    sv, sop, (velo_lang_shared_op_t)VELO_SERVED_AUG(in->arg),
                    VELO_SERVED_IS_FLOAT(in->arg), key, word);
                if (vm->served == NULL) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
            }
            if (!velo_future_is_ready(vm->served)) {
                /* The owner answers every request, a stopped one by failing
                 * it: no deadline bounds this park. */
                vm->recv_future = vm->served;
                frames[nframes - 1].pc = pc - 1;
                vm->sp = sp;
                vm->nframes = nframes;
                vm->chan_wait_ms = 0; /* the recv park's budget: none */
                *out_sleep_ms = 0;
                return VM_OUTCOME_CHAN_RECV;
            }
            velo_future_t *sf = vm->served;
            vm->served = NULL;
            sp -= nops;
            uint64_t answer = 0;
            int fault = velo_lang_served_take(sf, &answer);
            velo_lang_type_kind_t rk =
                (velo_lang_type_kind_t)VELO_SERVED_KIND(in->arg);
            if (fault == 0 && (sop == VELO_LANG_SERVED_GET ||
                               sop == VELO_LANG_SERVED_GET_OR) &&
                !vm_shared_copy_out(&root->string_pool, rk, &answer)) {
                fault = VELO_LANG_FAULT_OOM;
            }
            velo_future_release(sf);
            if (fault != 0) {
                rc = fault == VELO_LANG_FAULT_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                                  : VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              (velo_lang_fault_kind_t)fault);
                goto done;
            }
            switch (sop) {
            case VELO_LANG_SERVED_GET:
            case VELO_LANG_SERVED_GET_OR:
                stack[sp] = (int64_t)answer;
                VM_STAMP_AT(stamps, sp, rk);
                sp++;
                break;
            case VELO_LANG_SERVED_HAS:
                VM_PUSH_BOOL(answer != 0);
                break;
            case VELO_LANG_SERVED_LEN:
                VM_PUSH_INT((int64_t)answer);
                break;
            default:
                VM_PUSH_NONE();
                break;
            }
            VM_NEXT;
        }
