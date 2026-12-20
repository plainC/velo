/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_struct.inc -- Struct values (MAKE_STRUCT, GET_FIELD/SET_FIELD,
 * MATCH_TYPE) and the whole-value operations over any compound: copy-on-write
 * (COW_LOCAL/COW_VALUE) and structural equality (EQ_VALUE). Runtime library:
 * struct.h (the inline-cell codec) and vm.c's deep-copy / value_equal helpers.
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

        VM_OP(COW_LOCAL)
            /* Copy-on-write before a mutation: privatise a foreign (shared)
             * compound bound to this local (so mutating THROUGH it is private).
             * arg packs the local slot (low 16) + an offset (high 16) into
             * print_types, so the owner test AND the element-typed deep copy
             * run off the local's full static type, tag-free (de-box D). The
             * slot is read and written back by that type's kind (slot.h).
             * A parallel comprehension's result List is filled in place by
             * every chunk's sub-VM, at disjoint slots (vm_par.inc). */
            if (vm->par_out != NULL &&
                VM_SLOT_PTR(const void, locals[VELO_COW_LOCAL_SLOT(
                                            in->arg)]) == vm->par_out) {
                VM_NEXT;
            }
            if (!vm_cow_slot(
                    vm, &locals[VELO_COW_LOCAL_SLOT(in->arg)],
                    chunk->print_types[VELO_COW_LOCAL_OFFSET(in->arg)],
                    NULL)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_NEXT;
        VM_OP(COW_VALUE) {
            /* Privatise a foreign value before it is stored INTO an owned
             * aggregate (SET_INDEX/SET_FIELD value, append/add element), so no
             * foreign node becomes reachable from an owned root. arg is an
             * offset into print_types for the stored value's static type
             * (de-box D); the value sits on top at that type's width. */
            const velo_lang_type_t *cvt = chunk->print_types[in->arg];
            int cvw = vm_kind_slots(velo_lang_slot_kind_of_type(cvt));
            if (!vm_cow_slot(vm, &stack[sp - cvw], cvt, NULL)) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            VM_NEXT;
        }
        VM_OP(LL_MAKE_STRUCT)
        VM_OP(MAKE_STRUCT) {
            /* The layout the compiler chose for this ctor site:
             * it names the decl (the type tag for typed exception
             * matching) and the field count. Fields were pushed left-to-right
             * at their kinds' widths; walk them from the bottom and store each
             * through the inline-cell codec (a bare field is its one slot, a
             * cell field its pair -- the same bytes, copied). LL_MAKE_STRUCT
             * mints it in its long-lived region (MM v4 T2; the arg is a
             * VELO_LL_ARG, vm_frame_ll_struct_pool). */
            bool ll = in->op == VELO_OP_LL_MAKE_STRUCT;
            const velo_lang_struct_layout_t *layout =
                chunk->slayouts[ll ? VELO_LL_LOW(in->arg) : in->arg];
            size_t nf = layout->nfields;
            struct velo_lang_struct *s =
                ll ? velo_lang_struct_new_lent(
                         vm_frame_ll_struct_pool(root, frames, nframes,
                                                 VELO_LL_DSLOT1(in->arg)),
                         layout)
                   : velo_lang_struct_new(&root->struct_pool, layout);
            if (s == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                goto done;
            }
            int fslots = 0;
            for (size_t i = 0; i < nf; i++) {
                fslots += vm_kind_slots(layout->kinds[i]);
            }
            sp -= fslots;
            int at = sp;
            for (size_t i = 0; i < nf; i++) {
                velo_lang_type_kind_t fk = layout->kinds[i];
                if (velo_lang_slot_is_cell(fk)) {
                    velo_lang_struct_set_cell(s, i, VM_CELL_AT(at));
                } else {
                    velo_lang_struct_set(s, i, VM_BARE_AT(at, fk));
                }
                at += vm_kind_slots(fk);
            }
            VM_PUSH_PTR(VELO_LT_STRUCT, s);
            VM_NEXT;
        }
        VM_OP(MATCH_TYPE) {
            /* Pop a value, push whether it is a struct tagged with the
             * pattern's type. The subject's WIDTH rides the arg:
             * a two-slot cell (a sum / protocol / error union: the
             * pair carries the tag, which is the discriminant here -- a
             * `T ! E` holds a scalar ok value or an error struct), or a bare
             * struct pointer / None. lang_value_struct_is is the ONE place
             * the DECL-MATCHING test is spelled. */
            velo_lang_cell_t v;
            if (VELO_MATCH_TYPE_WIDE(in->arg)) {
                VM_POP_CELL_INTO(v);
            } else {
                v = velo_lang_cell_of_slot(stack[--sp], VELO_LT_STRUCT);
            }
            bool m = lang_value_struct_is(
                v, chunk->sdecls[VELO_MATCH_TYPE_SDECL(in->arg)]);
            VM_PUSH_BOOL(m);
            VM_NEXT;
        }
        VM_OP(EQ_VALUE) {
            /* Container `==`/`!=`: structural equality by value. The arg packs
             * the negate bit (`!=`) with the eq_descs offset of the
             * operands' one EQUALITY descriptor (compiler.c's eq_desc_of),
             * which drives the walk and names the operands'
             * container kind (both are that kind: the checker admits a
             * container `==` only between two of the SAME type). */
            const velo_lang_render_desc_t *eqd =
                chunk->eq_descs[VELO_EQ_VALUE_OFFSET(in->arg)];
            velo_lang_value_t b =
                velo_lang_slot_value(stack[--sp], eqd->velo__kind);
            velo_lang_value_t a =
                velo_lang_slot_value(stack[--sp], eqd->velo__kind);
            /* A struct set never reaches here: the checker rejects `==` on a
             * struct-holding container (container_eq_ok), so value_equal never
             * compares two struct sets and needs no eq/hash hook. */
            bool eq = value_equal(a, b, eqd);
            VM_PUSH_BOOL(VELO_EQ_VALUE_NEGATE(in->arg) ? !eq : eq);
            VM_NEXT;
        }
        VM_OP(EQ_OPT) {
            /* Two `T | None` cells: equal when both are absent, or both
             * present with equal payloads (read by the payload kind). */
            velo_lang_type_kind_t pk = VELO_EQ_OPT_KIND(in->arg);
            velo_lang_cell_t ob = VM_CELL_AT(sp - 2);
            velo_lang_cell_t oa = VM_CELL_AT(sp - 4);
            sp -= 4;
            bool eq = eq_opt_cells(oa, ob, pk);
            VM_PUSH_BOOL(VELO_EQ_OPT_NEGATE(in->arg) ? !eq : eq);
            VM_NEXT;
        }
        VM_OP(STR_OPT) {
            /* str() of a by-value `T | None` cell: `None`, or the payload's
             * text by the baked payload kind (a char is its UTF-8). */
            velo_lang_type_kind_t pk = (velo_lang_type_kind_t)in->arg;
            velo_lang_cell_t oc = VM_CELL_AT(sp - 2);
            sp -= 2;
            struct velo_lang_string *os;
            if (VELO_LANG_CELL_TAG_READ(oc) == VELO_LANG_NONE) {
                os = velo_lang_string_new(&root->string_pool, "None", 4);
            } else {
                velo_lang_value_t ov = velo_lang_slot_value(
                    velo_lang_cell_narrow_slot(oc, pk), pk);
                if (pk == VELO_LT_CHAR) {
                    char enc[4];
                    int nb = velo_utf8_encode(ov.as.i, enc);
                    os = velo_lang_string_new(&root->string_pool, enc,
                                              (size_t)nb);
                } else {
                    os = velo_lang_string_from_value(&root->string_pool, ov,
                                                     pk);
                }
            }
            if (os == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_OOM);
                goto done;
            }
            VM_PUSH_STR(os);
            VM_NEXT;
        }
        VM_OP(EQ_OPT_PTR) {
            /* Two pointer slots (0 = None): a str / bytes payload compares
             * its bytes; a container payload meets only None, so the
             * pointers answer. A str slot holds the embedded velo_cgstr. */
            velo_lang_type_kind_t pk = VELO_EQ_OPT_KIND(in->arg);
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            bool eq = pk == VELO_LT_STRING || pk == VELO_LT_BYTES
                          ? velo_cgstr_opt_eq(
                                (const velo_cgstr *)(uintptr_t)a,
                                (const velo_cgstr *)(uintptr_t)b)
                          : a == b;
            VM_PUSH_BOOL(VELO_EQ_OPT_NEGATE(in->arg) ? !eq : eq);
            VM_NEXT;
        }
        VM_OP(EQ_SUM) {
            /* Two sum cells: None equals only None; two variants are
             * unequal; one variant runs its `__eq__` through the keyed
             * callback (a sub-VM, or the derived routine), whose fault is
             * this instruction's. */
            const struct velo_lang_struct *sb =
                velo_lang_cell_payload(VM_CELL_AT(sp - 2)).as.strct;
            const struct velo_lang_struct *sa =
                velo_lang_cell_payload(VM_CELL_AT(sp - 4)).as.strct;
            sp -= 4;
            bool eq = sa == NULL || sb == NULL
                          ? sa == sb
                          : velo_lang_struct_decl(sa) == velo_lang_struct_decl(sb);
            if (eq && sa != NULL) {
                vm_keyed_ctx_t kc;
                (void)vm_keyed_open(&kc, program, VM_DEPTH);
                bool r = false;
                (void)vm_keyed_eq(&kc, (int64_t)(uintptr_t)sa,
                                  (int64_t)(uintptr_t)sb, &r);
                if (!vm_keyed_drain(&kc, vm, &gen_diag_latched, &rc, msg,
                                    sizeof(msg))) {
                    goto done;
                }
                eq = r;
            }
            VM_PUSH_BOOL(in->arg != 0 ? !eq : eq);
            VM_NEXT;
        }
        VM_OP(GET_FIELD) {
            /* A struct-typed slot holds only a struct pointer or None; a
             * de-boxed struct-None IS the NULL pointer. The field's slot(s)
             * are copied verbatim when the SITE's static kind and the
             * object's layout agree on the width (the common case: 8 bytes
             * for a bare field, the pair for a cell field); when they do not
             * (a cell layout kind -- the ANY of an unrecorded rtype, an
             * unresolved generic parameter's VAR -- under a typed site; the
             * macro bridge's layouts are typed) the value
             * goes through the codec by the layout's kind and is pushed by
             * the site's. */
            struct velo_lang_struct *base = VM_POP_PTR(struct velo_lang_struct);
            size_t fi = (size_t)VELO_CONTAINER_COUNT(in->arg);
            velo_lang_type_kind_t sk = VELO_CONTAINER_KIND(in->arg);
            if (base == NULL || fi >= velo_lang_struct_nfields(base)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_NONE_FIELD_GET);
                goto done;
            }
#ifndef NDEBUG
            /* The site's static kind against the object's layout
             * (DEC-560-2 (c)). */
            velo_lang_struct_check_site(base, fi, sk);
#endif
            velo_lang_type_kind_t lk = base->layout->kinds[fi];
            const int64_t *fat = velo_lang_struct_slot_at(base, fi);
            if (velo_lang_slot_is_cell(lk) == velo_lang_slot_is_cell(sk)) {
                stack[sp] = fat[0];
                if (velo_lang_slot_is_cell(sk)) {
                    stack[sp + 1] = fat[1];
                    VM_STAMP_AT(stamps, sp, VELO_VM_KIND_CELL);
                    VM_STAMP_AT(stamps, sp + 1, VELO_VM_KIND_HI);
                    sp += 2;
                } else {
                    VM_STAMP_AT(stamps, sp, sk);
                    sp++;
                }
            } else {
                VM_PUSH_CELL_AS(sk, velo_lang_struct_get_cell(base, fi));
            }
            VM_NEXT;
        }
        VM_OP(SET_FIELD) {
            /* The value sits at the SITE's width on top, the struct below
             * it. GET_FIELD's rule in reverse: same width, the slot(s) are
             * copied verbatim (the field codec IS the stack's); a width
             * mismatch (a cell layout kind under a typed site) goes
             * through the cell and is stored by the LAYOUT's kind. */
            velo_lang_type_kind_t sk = VELO_CONTAINER_KIND(in->arg);
            int vw = vm_kind_slots(sk);
            int64_t *vat = &stack[sp - vw];
            struct velo_lang_struct *base =
                VM_SLOT_PTR(struct velo_lang_struct, stack[sp - vw - 1]);
            sp -= vw + 1;
            size_t fi = (size_t)VELO_CONTAINER_COUNT(in->arg);
            if (base == NULL || fi >= velo_lang_struct_nfields(base)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_NONE_FIELD_SET);
                goto done;
            }
#ifndef NDEBUG
            velo_lang_struct_check_site(base, fi, sk);
#endif
            /* mutate in place */
            int64_t *fat = velo_lang_struct_slot_at(base, fi);
            if (velo_lang_slot_is_cell(base->layout->kinds[fi]) ==
                velo_lang_slot_is_cell(sk)) {
                fat[0] = vat[0];
                if (vw == 2) {
                    fat[1] = vat[1];
                }
            } else {
                velo_lang_struct_set_cell(base, fi,
                                          velo_lang_cell_load_as(vat, sk));
            }
            VM_NEXT;
        }
