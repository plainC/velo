/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_keyed.inc -- EVERY set/dict arm of the dispatch switch, the
 * keyed-container library (set.c/dict.c, velo_lang_set_* and velo_lang_dict_*):
 * MAKE_DICT, MAKE_SET, SET_FROM_LIST, FOR_VAL, DICT_VIEW, DICT_GET, DICT_DEL and
 * MATCH_HASKEY whole, plus the set/dict ARM of each per-kind dispatcher
 * that lives in vm_ops_list.inc (FOR_ITER, INDEX, SET_INDEX, IN). Those
 * dispatchers keep ONE case each -- splitting a case body into per-kind
 * helper calls would not be a mechanical move -- and re-include this file
 * with VM_KEYED_ARM set to the arm they want, so the arm's text sits here
 * while it is compiled at its original place inside the dispatcher. With
 * VM_KEYED_ARM undefined (the include from the switch itself) the whole
 * cases are emitted. EQ_VALUE's set/dict arms are in value_equal, outside
 * the switch. (the keyed-container file.)
 *
 * THE SLOTS: a keyed body's slot (dict.h's velo_lang_keyed_
 * slot: a struct / str pointer, else the integer) IS the operand stack's
 * representation of that bare kind, so a key read off the stack is rebuilt
 * with velo_lang_keyed_value under the container's STATIC key kind, and an
 * element pushed from the body is the slot verbatim (vm_push_keyed). A dict
 * VALUE rides the shared value codec (slot.h) by the dict's value kind and
 * is pushed at the SITE's static kind (vm_push_elem).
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

#if !defined(VM_KEYED_ARM)
        VM_OP(MAKE_DICT) {
            size_t npairs = (size_t)VELO_DICT_COUNT(in->arg);
            /* the key kind (de-box C) and what a value slot means (dict.h)
             * are the dict's stamp from birth */
            struct velo_lang_dict *dict = velo_lang_dict_new(
                &root->dict_pool, VELO_DICT_KEY_KIND(in->arg),
                VELO_DICT_VALUE_KIND(in->arg));
            if (dict == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            /* Pairs pushed left-to-right: [k0,v0,k1,v1,…], each at its kind's
             * width. Insert in order. A struct-KEYED dict dedups via the
             * key's __hash__/__eq__ -- through the span's explicit keyed-ops
             * record, a fault drained after the build (the MAKE_SET pattern,
             * DELIBERATELY including its shape of finishing the loop after a
             * latched fault -- the remaining sets are dead work, not
             * misbehaviour: a faulted span runs no further dunder, and the
             * drain fires once). */
            bool struct_key = dict->key_kind == VELO_LT_STRUCT;
            /* The key rule is the dict's STAMP's: one
             * answer for every pair, never a key value's tag. */
            bool scalar_ok = velo_lang_dict_key_kind_ok(dict->key_kind);
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            int kw = vm_kind_slots(dict->key_kind);
            int vw = vm_kind_slots(dict->value_kind);
            int at = sp - (int)npairs * (kw + vw);
            for (size_t i = 0; i < npairs; i++) {
                if (!struct_key && !scalar_ok) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "a dict key must be hashable (a scalar, or a "
                             "struct with __eq__/__hash__)");
                    goto done;
                }
                velo_lang_value_t kv = vm_keyed_operand(stack, at,
                                                        dict->key_kind);
                bool set_ok =
                    velo_lang_slot_is_cell(dict->value_kind)
                        ? velo_lang_dict_set_cell(dict, kv, VM_CELL_AT(at + kw),
                                                  &kops)
                        : velo_lang_dict_set(
                              dict, kv, VM_BARE_AT(at + kw, dict->value_kind),
                              &kops);
                at += kw + vw;
                if (!set_ok && kc.err == VELO_SUCCESS) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            /* drain a key's __hash__/__eq__ fault */
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            sp -= (int)npairs * (kw + vw);
            VM_PUSH_PTR(VELO_LT_DICT, dict);
            VM_NEXT;
        }
        VM_OP(MAKE_SET) {
            size_t nelems = (size_t)VELO_CONTAINER_COUNT(in->arg);
            struct velo_lang_set *set = velo_lang_set_new(&root->set_pool);
            if (set == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            set->elem_kind = VELO_CONTAINER_KIND(in->arg); /* de-box C */
            /* A struct set dedups via the element's __hash__/__eq__ through
             * the span's keyed-ops record; drain a fault after the build. */
            bool struct_set = set->elem_kind == VELO_LT_STRUCT;
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            bool scalar_ok = velo_lang_dict_key_kind_ok(set->elem_kind);
            int ew = vm_kind_slots(set->elem_kind);
            int at = sp - (int)nelems * ew;
            for (size_t i = 0; i < nelems; i++) {
                if (!struct_set && !scalar_ok) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "a set element must be hashable (a scalar, or a "
                             "struct with __eq__/__hash__)");
                    goto done;
                }
                velo_lang_value_t ev = vm_keyed_operand(stack, at,
                                                        set->elem_kind);
                at += ew;
                if (!velo_lang_set_add(set, ev, &kops) &&
                    kc.err == VELO_SUCCESS) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            /* drain an element's __hash__/__eq__ fault */
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            sp -= (int)nelems * ew;
            VM_PUSH_PTR(VELO_LT_SET, set);
            VM_NEXT;
        }
        VM_OP(SET_FROM_LIST) {
            const struct velo_lang_list *lst =
                VM_POP_PTR(const struct velo_lang_list);
            struct velo_lang_set *set = velo_lang_set_new(&root->set_pool);
            if (set == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            set->elem_kind = VELO_CONTAINER_KIND(in->arg); /* de-box C */
            bool struct_set = set->elem_kind == VELO_LT_STRUCT;
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            bool scalar_ok = velo_lang_dict_key_kind_ok(set->elem_kind);
            for (size_t i = 0; i < velo_lang_list_len(lst); i++) {
                if (!struct_set && !scalar_ok) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "a set element must be hashable (a scalar, or a "
                             "struct with __eq__/__hash__)");
                    goto done;
                }
                /* a `T | None` element is keyed by its cell (a view) */
                velo_lang_cell_t lc = velo_lang_list_get_cell(lst, i);
                velo_lang_value_t le =
                    set->elem_kind == VELO_LT_OPTIONAL
                        ? velo_lang_cell_view(&lc)
                        : velo_lang_list_get_payload(lst, i);
                if (!velo_lang_set_add(set, le, &kops) &&
                    kc.err == VELO_SUCCESS) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
            }
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            VM_PUSH_PTR(VELO_LT_SET, set);
            VM_NEXT;
        }
        VM_OP(FOR_VAL) {
            /* The iterator slots are intact under the just-pushed-and-stored
             * key: stack[sp-3]=dict, stack[sp-2]=its version,
             * stack[sp-1]=idx (already advanced).
             * The arg packs the iterable's STATIC kind (the
             * FOR_ITER family's last container-tag read gone) with the
             * VALUE's site kind, the width it is pushed at (S4d). */
            const struct velo_lang_dict *dit =
                VM_SLOT_PTR(const struct velo_lang_dict, stack[sp - 3]);
            int64_t didx = stack[sp - 1];
            if (VELO_INDEX_BASE(in->arg) != VELO_LT_DICT || didx <= 0 ||
                (size_t)didx > velo_lang_dict_count(dit)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "'for k, v' requires a dict iterator");
                goto done;
            }
            vm_push_elem(stack, stamps, &sp, dit->values[didx - 1],
                         dit->value_kind, VELO_INDEX_ELEM(in->arg));
            VM_NEXT;
        }
        VM_OP(DICT_VIEW) {
            /* d.keys() (arg 0) / d.values() (arg 1) -> a list in insertion
             * order (on TOS, the dict). */
            const struct velo_lang_dict *dv =
                VM_SLOT_PTR(const struct velo_lang_dict, stack[sp - 1]);
            struct velo_lang_list *list =
                in->arg == 0 ? velo_lang_build_dict_keys(&root->pool, dv)
                             : velo_lang_build_dict_values(&root->pool, dv);
            if (list == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            sp--;
            VM_PUSH_PTR(VELO_LT_LIST, list);
            VM_NEXT;
        }
        VM_OP(DICT_GET) {
            /* d.get(k, default): the value at k, or `default` when absent — no
             * fault (unlike d[k]). The arg is the value's site kind: the
             * width the default occupies (on top) and the hit is pushed at.
             * Below it the key (one bare slot) and the dict. */
            velo_lang_type_kind_t vk =
                (velo_lang_type_kind_t)VELO_KEY_ARG_LOW(in->arg);
            int vw = vm_kind_slots(vk);
            int kw = VELO_KEY_SLOTS(in->arg);
            const struct velo_lang_dict *dv = VM_SLOT_PTR(
                const struct velo_lang_dict, stack[sp - vw - kw - 1]);
            velo_lang_value_t key = velo_lang_keyed_value(
                vm_key_slot(stack, sp - vw - kw, kw), dv->key_kind);
            /* A struct key's __hash__/__eq__ runs through the keyed-ops
             * record; a fault is a fault, not a miss-with-default. */
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            ptrdiff_t at = velo_lang_dict_find(dv, key, &kops);
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            if (at >= 0) {
                sp -= vw + kw + 1;
                vm_push_elem(stack, stamps, &sp, dv->values[at],
                             dv->value_kind, vk);
                VM_NEXT;
            }
            /* missing: the default IS the result -- slide it down over the
             * key and the dict (its stamps with it) */
            memmove(&stack[sp - vw - kw - 1], &stack[sp - vw],
                    (size_t)vw * sizeof(int64_t));
#ifndef NDEBUG
            if (stamps != NULL) {
                memmove(&stamps[sp - vw - kw - 1], &stamps[sp - vw],
                        (size_t)vw);
            }
#endif
            sp -= kw + 1;
            VM_NEXT;
        }
        VM_OP(DICT_SETDEFAULT) {
            /* d.setdefault(k, v): the value at k, after storing v there when
             * k is absent (an append, so the entry is the body's last). The
             * stack as DICT_GET's: the value on top at the arg's kind. */
            velo_lang_type_kind_t vk =
                (velo_lang_type_kind_t)VELO_KEY_ARG_LOW(in->arg);
            velo_lang_value_t v = velo_lang_none();
            velo_lang_cell_t vc = velo_lang_cell_none();
            if (velo_lang_slot_is_cell(vk)) {
                VM_POP_CELL_INTO(vc);
            } else {
                VM_POP_BARE_INTO(vk, v);
            }
            sp -= VELO_KEY_SLOTS(in->arg);
            int64_t kslot = vm_key_slot(stack, sp, VELO_KEY_SLOTS(in->arg));
            struct velo_lang_dict *dd = VM_POP_PTR(struct velo_lang_dict);
            velo_lang_value_t key = velo_lang_keyed_value(kslot, dd->key_kind);
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            ptrdiff_t at = velo_lang_dict_find(dd, key, &kops);
            bool wrote = true;
            if (at < 0 && kc.err == VELO_SUCCESS) {
                wrote = vm_dict_store(dd, key, vk, v, vc, &kops);
                at = (ptrdiff_t)dd->keys.velo__len - 1;
            }
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                sizeof(msg))) {
                goto done;
            }
            if (!wrote) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            vm_push_elem(stack, stamps, &sp, dd->values[at], dd->value_kind,
                         vk);
            VM_NEXT;
        }
        VM_OP(DICT_DEL) {
            /* del d[k]: the key (VELO_KEY_SLOTS wide) on top, the dict
             * below. */
            int kw = VELO_KEY_SLOTS(in->arg);
            struct velo_lang_dict *dd =
                VM_SLOT_PTR(struct velo_lang_dict, stack[sp - kw - 1]);
            velo_lang_value_t key =
                velo_lang_keyed_value(vm_key_slot(stack, sp - kw, kw),
                                      dd->key_kind);
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            velo_cgkeyed_rc krc = velo_lang_dict_remove(dd, key, &kops);
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            if (krc == VELO_CGKEYED_MISSING) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_KEY_NOT_FOUND);
                goto done;
            }
            sp -= kw + 1;
            VM_NEXT;
        }
        VM_OP(DICT_POP) {
            /* d.pop(k): the key (one bare slot) on top, the dict below; the
             * value of the entry removed is pushed at the arg's site kind. A
             * missing key faults as d[k] does. */
            velo_lang_type_kind_t vk =
                (velo_lang_type_kind_t)VELO_KEY_ARG_LOW(in->arg);
            int kw = VELO_KEY_SLOTS(in->arg);
            struct velo_lang_dict *dd =
                VM_SLOT_PTR(struct velo_lang_dict, stack[sp - kw - 1]);
            velo_lang_value_t key =
                velo_lang_keyed_value(vm_key_slot(stack, sp - kw, kw),
                                      dd->key_kind);
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            int64_t vslot = 0;
            velo_cgkeyed_rc krc = velo_lang_dict_pop(dd, key, &kops, &vslot);
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                sizeof(msg))) {
                goto done;
            }
            if (krc == VELO_CGKEYED_MISSING) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_KEY_NOT_FOUND);
                goto done;
            }
            sp -= kw + 1;
            vm_push_elem(stack, stamps, &sp, vslot, dd->value_kind, vk);
            VM_NEXT;
        }
        VM_OP(DICT_POP_OR) {
            /* d.pop(k, default): DICT_GET's operand layout (the default on
             * top at the arg's kind, the key and the dict below); a miss
             * hands the default back as pushed. */
            velo_lang_type_kind_t vk =
                (velo_lang_type_kind_t)VELO_KEY_ARG_LOW(in->arg);
            int vw = vm_kind_slots(vk);
            int kw = VELO_KEY_SLOTS(in->arg);
            struct velo_lang_dict *dd =
                VM_SLOT_PTR(struct velo_lang_dict, stack[sp - vw - kw - 1]);
            velo_lang_value_t key = velo_lang_keyed_value(
                vm_key_slot(stack, sp - vw - kw, kw), dd->key_kind);
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            int64_t vslot = 0;
            velo_cgkeyed_rc krc = velo_lang_dict_pop(dd, key, &kops, &vslot);
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                sizeof(msg))) {
                goto done;
            }
            if (krc == VELO_CGKEYED_OK) {
                sp -= vw + kw + 1;
                vm_push_elem(stack, stamps, &sp, vslot, dd->value_kind, vk);
                VM_NEXT;
            }
            memmove(&stack[sp - vw - kw - 1], &stack[sp - vw],
                    (size_t)vw * sizeof(int64_t));
#ifndef NDEBUG
            if (stamps != NULL) {
                memmove(&stamps[sp - vw - kw - 1], &stamps[sp - vw],
                        (size_t)vw);
            }
#endif
            sp -= kw + 1;
            VM_NEXT;
        }
        VM_OP(DICT_POPITEM) {
            /* d.popitem(): the dict on TOS; its last entry (insertion order)
             * is removed and pushed as a (key, value) tuple whose positions
             * are stored by the chunk's tuple_kinds row the arg names. */
            struct velo_lang_dict *dd = VM_POP_PTR(struct velo_lang_dict);
            int64_t pslots[2] = {0, 0};
            if (velo_lang_dict_popitem(dd, &pslots[0], &pslots[1]) !=
                VELO_CGKEYED_OK) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg),
                              VELO_LANG_FAULT_DICT_POPITEM_EMPTY);
                goto done;
            }
            /* A heterogeneous (key, value) pair is stored by the chunk's
             * tuple_kinds row; a uniform one (K == V) is a plain list
             * stamped with the offset field's kind (arity 0). */
            bool uniform = VELO_TUPLE_ARITY(in->arg) == 0;
            velo_lang_type_kind_t pk[2];
            struct velo_lang_list *tup;
            if (uniform) {
                pk[0] = pk[1] = (velo_lang_type_kind_t)VELO_TUPLE_OFFSET(in->arg);
                tup = velo_lang_list_new(pool, 2, pk[0]);
            } else {
                const velo_lang_type_kind_t *tk =
                    &chunk->tuple_kinds[VELO_TUPLE_OFFSET(in->arg)];
                pk[0] = tk[0];
                pk[1] = tk[1];
                tup = velo_lang_tuple_new(pool, 2, tk);
            }
            if (tup == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            const velo_lang_type_kind_t skinds[2] = {dd->key_kind,
                                                     dd->value_kind};
            for (size_t i = 0; i < 2; i++) {
                velo_lang_cell_t pc = velo_lang_cell_of_slot(pslots[i], skinds[i]);
                if (velo_lang_slot_is_cell(pk[i])) {
                    velo_lang_list_set_cell(tup, i, pc);
                } else {
                    velo_lang_list_set(tup, i, velo_lang_cell_payload(pc));
                }
            }
            VM_PUSH_PTR(uniform ? VELO_LT_LIST : VELO_LT_TUPLE, tup);
            VM_NEXT;
        }
        VM_OP(SET_POP) {
            /* s.pop(): the set on TOS; its last element (insertion order) is
             * removed and pushed as the keyed slot it is. An empty set
             * faults. */
            struct velo_lang_set *ss = VM_POP_PTR(struct velo_lang_set);
            int64_t eslot = 0;
            if (!velo_lang_set_pop(ss, &eslot)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SET_POP_EMPTY);
                goto done;
            }
            vm_push_keyed(stack, stamps, &sp, eslot, ss->elem_kind);
            VM_NEXT;
        }
        VM_OP(COPY) {
            /* x.copy(): the SHALLOW copy of the receiver on
             * TOS, in this task's pools (lang_value_shallowcopy). The arg is
             * the receiver's static kind: a sum / protocol is a two-slot
             * cell (the copy keeps its tag), every other kind one pointer
             * slot. The copy is pushed at the same kind. */
            value_pools_t cpools = vm_pools(vm);
            velo_lang_type_kind_t ck = (velo_lang_type_kind_t)in->arg;
            if (velo_lang_slot_is_cell(ck)) {
                velo_lang_cell_t csrc;
                velo_lang_cell_t cdst;
                VM_POP_CELL_INTO(csrc);
                if (!lang_cell_shallowcopy(cpools, csrc, &cdst)) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                    goto done;
                }
                VM_PUSH_CELL_AS(ck, cdst);
                VM_NEXT;
            }
            velo_lang_value_t vsrc = VM_BARE_AT(sp - 1, ck);
            velo_lang_value_t vdst;
            if (!lang_value_shallowcopy(cpools, vsrc, ck, &vdst)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            sp--;
            VM_PUSH_BARE(ck, vdst);
            VM_NEXT;
        }
        VM_OP(DEEPCOPY) {
            /* x.deepcopy(): the DEEP copy of the receiver on
             * TOS, in place, at its type's width (vm_deepcopy_slot: the
             * crossing copier into this task's pools, a fresh seen map). */
            const velo_lang_type_t *dct =
                chunk->print_types[VELO_DEEPCOPY_ROW(in->arg)];
            int dcw = vm_kind_slots(velo_lang_slot_kind_of_type(dct));
            cow_note_t dc_note = {{0}};
            if (!vm_deepcopy_slot(vm, &stack[sp - dcw], dct, &dc_note)) {
                if (dc_note.what[0] != '\0' &&
                    VELO_DEEPCOPY_IS_SPAWN_ARG(in->arg)) {
                    /* a spawn argument's copy: VELO_OP_SPAWN's refusal */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_cross_refusal_msg(msg, sizeof(msg), "spawn argument",
                                         &dc_note);
                } else if (dc_note.what[0] != '\0') {
                    /* A File / Socket behind a PROTOCOL value (the DEC-741
                     * (a) residue: the implementor set is open). */
                    rc = VELO_ERROR_LANG_RUNTIME;
                    velo_lang_deepcopy_refusal_msg(msg, sizeof(msg),
                                                   dc_note.what);
                } else {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                }
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(MATCH_HASKEY) {
            /* Pop key + value, push whether the dict contains key (a mapping
             * pattern's per-key test). The checker rejects a mapping pattern on
             * a non-dict subject and a dict is non-nullable, so the subject is
             * always a dict here -- no kind read. */
            sp -= VELO_KEY_SLOTS(in->arg);
            int64_t kslot = vm_key_slot(stack, sp, VELO_KEY_SLOTS(in->arg));
            const struct velo_lang_dict *v =
                VM_POP_PTR(const struct velo_lang_dict);
            velo_lang_value_t key = velo_lang_keyed_value(kslot, v->key_kind);
            /* A struct-keyed subject's find runs its __hash__/__eq__
             * through the keyed-ops record; a fault must not read as "no
             * match". */
            vm_keyed_ctx_t kc;
            velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
            ptrdiff_t at = velo_lang_dict_find(v, key, &kops);
            if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                goto done;
            }
            VM_PUSH_BOOL(at >= 0);
            VM_NEXT;
        }
#elif VM_KEYED_ARM == VM_KEYED_ARM_FOR_ITER
            if (bk == VELO_LANG_SET) { /* iterate a set's elements */
                const struct velo_lang_set *its =
                    VM_SLOT_PTR(const struct velo_lang_set, itslot);
                /* stack[sp-2]: the set's version as the first step read it */
                if (idx == 0) {
                    stack[sp - 2] = (int64_t)velo_cgkeyed_ver(its->body.velo__index);
                } else if ((uint64_t)stack[sp - 2] != velo_cgkeyed_ver(its->body.velo__index)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_SET_CHANGED_SIZE);
                    goto done;
                }
                if ((size_t)idx >= velo_lang_set_count(its)) {
                    sp -= 3;
                    pc = exit_target;
                } else {
                    stack[sp - 1] = idx + 1;
                    vm_push_keyed(stack, stamps, &sp,
                                  its->body.velo__items[idx], its->elem_kind);
                }
                VM_NEXT;
            }
            if (bk == VELO_LANG_DICT) { /* iterate a dict's keys */
                const struct velo_lang_dict *itd =
                    VM_SLOT_PTR(const struct velo_lang_dict, itslot);
                /* stack[sp-2]: the dict's version as the first step read it */
                if (idx == 0) {
                    stack[sp - 2] = (int64_t)velo_cgkeyed_ver(itd->keys.velo__index);
                } else if ((uint64_t)stack[sp - 2] != velo_cgkeyed_ver(itd->keys.velo__index)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_DICT_CHANGED_SIZE);
                    goto done;
                }
                if ((size_t)idx >= velo_lang_dict_count(itd)) {
                    sp -= 3;
                    pc = exit_target;
                } else {
                    stack[sp - 1] = idx + 1;
                    vm_push_keyed(stack, stamps, &sp,
                                  itd->keys.velo__items[idx], itd->key_kind);
                }
                VM_NEXT;
            }
#elif VM_KEYED_ARM == VM_KEYED_ARM_INDEX
            if (bk == VELO_LANG_DICT) { /* d[k] -> value (or error) */
                const struct velo_lang_dict *bd =
                    VM_SLOT_PTR(const struct velo_lang_dict, bslot);
                /* A struct key's find runs its __hash__/__eq__ through the
                 * keyed-ops record; drain a fault (told apart from a plain
                 * miss). */
                vm_keyed_ctx_t kc;
                velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
                ptrdiff_t at = velo_lang_dict_find(
                    bd, velo_lang_keyed_value(islot, bd->key_kind), &kops);
                if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                    goto done;
                }
                if (at < 0) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    vm_fault_text(msg, sizeof(msg),
                                  VELO_LANG_FAULT_KEY_NOT_FOUND);
                    goto done;
                }
                vm_push_elem(stack, stamps, &sp, bd->values[at],
                             bd->value_kind, ek);
                VM_NEXT;
            }
#elif VM_KEYED_ARM == VM_KEYED_ARM_SET_INDEX
            if (bk == VELO_LANG_DICT) { /* d[k] = v: insert or update */
                struct velo_lang_dict *bd =
                    VM_SLOT_PTR(struct velo_lang_dict, bslot);
                bool struct_key = bd->key_kind == VELO_LT_STRUCT;
                if (!struct_key && !velo_lang_dict_key_kind_ok(bd->key_kind)) {
                    rc = VELO_ERROR_LANG_RUNTIME;
                    snprintf(msg, sizeof(msg),
                             "a dict key must be hashable (a scalar, or a "
                             "struct with __eq__/__hash__)");
                    goto done;
                }
                /* A struct key hashes/compares via its dunders through the
                 * keyed-ops record; drain a fault after the write. */
                vm_keyed_ctx_t kc;
                velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
                bool wrote = vm_dict_store(
                    bd, velo_lang_keyed_value(islot, bd->key_kind), svk, v, vc,
                    &kops);
                if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                    goto done;
                }
                if (!wrote) {
                    rc = VELO_ERROR_OUT_OF_MEMORY;
                    goto done;
                }
                VM_NEXT;
            }
#elif VM_KEYED_ARM == VM_KEYED_ARM_IN
            case VELO_LANG_SET: {
                /* A struct set's membership runs the element's __hash__/__eq__
                 * through the keyed-ops record; drain a fault. */
                vm_keyed_ctx_t kc;
                velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
                found = velo_lang_set_contains(
                    VM_SLOT_PTR(const struct velo_lang_set, cslot), key, &kops);
                if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                    goto done;
                }
                break;
            }
            case VELO_LANG_DICT: {
                /* A struct key's membership runs its __hash__/__eq__ (the set
                 * arm's pattern). */
                vm_keyed_ctx_t kc;
                velo_cgkeyed_ops kops = vm_keyed_open(&kc, program, VM_DEPTH);
                found = velo_lang_dict_find(
                            VM_SLOT_PTR(const struct velo_lang_dict, cslot),
                            key, &kops) >= 0;
                if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                  sizeof(msg))) {
                    goto done;
                }
                break;
            }
#else
#error "vm_ops_keyed.inc: unknown VM_KEYED_ARM"
#endif
