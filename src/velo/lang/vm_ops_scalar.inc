/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_ops_scalar.inc -- the operand stack (CONST/LOAD/STORE/POP/DUP/DUP2, the
 * wide twins, WIDEN/NARROW) and the typed scalar ops: int and float
 * arithmetic, comparisons, reference identity (EQ_REF/NE_REF) and the
 * I2F/B2I conversions. No runtime library -- every arm reads and writes raw
 * 8-byte slots: an int slot IS its int64, a
 * float slot its bits, a bool 0/1, a pointer kind its pointer, a cell its
 * inline {tag, obj} pair over two slots.
 *
 * A TEXTUAL FRAGMENT of vm_run_until_suspend's dispatch switch (vm.c), not a
 * header: it is #included INSIDE that function, so every case below reads and
 * writes the function's own locals (stack, stamps, sp, pc, locals, lstamps,
 * chunk, frames, rc, msg, ...) and jumps to its labels (done, frame_return,
 * dispatch). It is not self-contained and must not be included anywhere
 * else. `VM_OP(NAME)` is `case VELO_OP_NAME:` and `VM_NEXT` is the dispatch
 * switch's own `break` -- vm.c defines both, and any bare `break` left in a
 * fragment belongs to an INNER loop or switch (the case order
 * is free, opcode NUMBERS come from include/velo/lang/vm_ops.spec).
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

        VM_OP(CONST)
            /* The pool holds slots already (compiler.c's add_const encodes
             * by the const's kind); the stamp is that kind. */
            stack[sp] = chunk->consts[in->arg];
            VM_STAMP_AT(stamps, sp, chunk->const_kinds[in->arg]);
            sp++;
            VM_NEXT;
        VM_OP(LOAD)
            stack[sp] = locals[in->arg];
            VM_STAMP_AT(stamps, sp, lstamps != NULL ? lstamps[in->arg] : 0);
            sp++;
            VM_NEXT;
        VM_OP(STORE)
            locals[in->arg] = stack[--sp];
            VM_STAMP_AT(lstamps, in->arg, stamps != NULL ? stamps[sp] : 0);
            /* The debugger's written bit (DEC-72-R4 (a), frame_written_word). */
            *frame_written_word(locals, (size_t)in->arg) |=
                (uint64_t)1 << ((size_t)in->arg % 64);
            VM_NEXT;
        VM_OP(POP)
            sp--;
            VM_NEXT;
        VM_OP(DUP)
            stack[sp] = stack[sp - 1]; /* loop-top ensured a free slot */
            VM_STAMP_AT(stamps, sp, stamps != NULL ? stamps[sp - 1] : 0);
            sp++;
            VM_NEXT;
        VM_OP(DUP2) /* [a, b] -> [a, b, a, b] (loop-top ensured 2 slots)
                            */
            stack[sp] = stack[sp - 2];
            stack[sp + 1] = stack[sp - 1];
            VM_STAMP_AT(stamps, sp, stamps != NULL ? stamps[sp - 2] : 0);
            VM_STAMP_AT(stamps, sp + 1, stamps != NULL ? stamps[sp - 1] : 0);
            sp += 2;
            VM_NEXT;
        /* THE WIDE MOVERS (vm_ops_stack.spec): a cell-kinded
         * value is the inline {tag, obj} pair over two slots; the compiler
         * emits these twins by the static width, and the kind walker proves
         * the discipline (vm_kinds.c). */
        VM_OP(LOAD_W)
            stack[sp] = locals[in->arg];
            stack[sp + 1] = locals[in->arg + 1];
            VM_STAMP_AT(stamps, sp, VELO_VM_KIND_CELL);
            VM_STAMP_AT(stamps, sp + 1, VELO_VM_KIND_HI);
            sp += 2;
            VM_NEXT;
        VM_OP(STORE_W)
            sp -= 2;
            locals[in->arg] = stack[sp];
            locals[in->arg + 1] = stack[sp + 1];
            VM_STAMP_AT(lstamps, in->arg, VELO_VM_KIND_CELL);
            VM_STAMP_AT(lstamps, in->arg + 1, VELO_VM_KIND_HI);
            *frame_written_word(locals, (size_t)in->arg) |=
                (uint64_t)1 << ((size_t)in->arg % 64);
            VM_NEXT;
        VM_OP(POP_RANGE) {
            /* The iterator slot of a `for` header's range, left by a break
             * or return edge. */
            velo_lang_range_release_loop(
                &root->range_pool,
                VM_SLOT_PTR(const struct velo_lang_range, stack[--sp]));
            VM_NEXT;
        }
        VM_OP(POP_W)
            sp -= 2;
            VM_NEXT;
        VM_OP(WIDEN) {
            /* The top BARE value (read by the arg's bare kind) becomes the
             * inline pair in place -- the one place a value gains its tag
             * (native's cgproto wrap): velo_lang_cell_of, the tag of the
             * STATIC kind. Net +1 slot; the loop top ensured the room. */
            velo_lang_cell_t wc = velo_lang_cell_of_slot(
                stack[sp - 1], VELO_WIDEN_BARE(in->arg));
            velo_lang_cell_store_inline(&stack[sp - 1], wc);
            VM_STAMP_AT(stamps, sp - 1, VELO_VM_KIND_CELL);
            VM_STAMP_AT(stamps, sp, VELO_VM_KIND_HI);
            sp++;
            VM_NEXT;
        }
        VM_OP(NARROW) {
            /* The unwrap: the cell's PAYLOAD read back as the arg's bare
             * kind -- the `!` ok value, a pattern's matched variant, a
             * reference test's object. The payload is read by the TARGET
             * kind (the walker proved the narrowing;
             * velo_lang_cell_narrow_slot, the codec's one copy): a str
             * payload is the string's body, a float its bits; the one tag
             * read is the int-like pair (a bool keeps `as.b`, an int
             * `as.i`). */
            velo_lang_cell_t nc = VM_CELL_AT(sp - 2);
            velo_lang_type_kind_t nk = (velo_lang_type_kind_t)in->arg;
#ifndef NDEBUG
            {
                /* THE LANE'S ONE DATA CHECK (soundness review S2): a cell's
                 * payload read as a kind its tag is not -- a misplaced
                 * NARROW on a boundary cell (a native / extern result, an
                 * await / select / channel payload) -- would be a correctly
                 * STAMPED wrong value, invisible to the map and the stamps.
                 * The arm's own admissions: None under a pointer kind, and
                 * the int-like pair bool / int either way. (An `@extern`
                 * handle narrowed to STRUCT is not one: a handle is
                 * its own bare HANDLE kind, so a NARROW of its
                 * {EXTERN, ptr} cell -- an error union's ok half -- names
                 * HANDLE, whose tag it is.) */
                velo_lang_value_kind_t ntag = VELO_LANG_CELL_TAG_READ(nc);
                bool nok = velo_lang_slot_admits_zero(nk, ntag) ||
                           (nk == VELO_LT_INT && ntag == VELO_LANG_BOOL) ||
                           (nk == VELO_LT_BOOL && ntag == VELO_LANG_INT);
                if (!nok) {
                    velo_lang_vm_kinds_lane_fail(
                        chunk, pc - 1,
                        "NARROW's payload tag is not admitted by its target "
                        "kind");
                }
            }
#endif
            int64_t nslot = velo_lang_cell_narrow_slot(nc, nk);
            sp--;
            stack[sp - 1] = nslot;
            VM_STAMP_AT(stamps, sp - 1, nk);
            VM_NEXT;
        }
        /* Unary '-'/'~' have no generic tag-dispatched form either: the
         * compiler emits B2I for a bool operand and then the typed
         * NEG_INT/BITNOT_INT (or NEG_FLOAT), so the operand kind is never read
         * at runtime -- mirroring the binary ops below. */
        /* There are no generic tag-dispatched binary opcodes: the former
         * VELO_OP_ADD..GE (and vm_binop, their handler) were removed once the
         * checker guaranteed a typed lowering. A binary operator always lowers
         * to a typed op below (ADD_INT / ADD_FLOAT / CONCAT_STR / EQ_STR /
         * EQ_REF / …), the checker rejects any operator its operands do not
         * support, and an un-typechecked compile of a binary operator is now a
         * compile error (compile_binary), so no runtime tag is inspected to
         * apply an operator. See the de-box notes in the codegen memory.
         *
         * De-boxed typed int ops (emitted when both operands are statically
         * int): read raw int64 slots. The value checks below are on operand
         * *values* (divide-by-zero, shift range), not on types. */
        VM_OP(ADD_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(velo_lang_iadd(a, b));
            VM_NEXT;
        }
        VM_OP(SUB_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(velo_lang_isub(a, b));
            VM_NEXT;
        }
        VM_OP(MUL_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(velo_lang_imul(a, b));
            VM_NEXT;
        }
        VM_OP(FLOORDIV_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            if (b == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_DIV_ZERO);
                goto done;
            }
            VM_PUSH_INT(velo_lang_ifloordiv(a, b));
            VM_NEXT;
        }
        VM_OP(MOD_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            if (b == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_MOD_ZERO);
                goto done;
            }
            VM_PUSH_INT(velo_lang_imod(a, b));
            VM_NEXT;
        }
        VM_OP(POW_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            if (b < 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_POW_NEG_EXP);
                goto done;
            }
            VM_PUSH_INT(velo_lang_ipow(a, b));
            VM_NEXT;
        }
        VM_OP(BITAND_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(a & b);
            VM_NEXT;
        }
        VM_OP(BITOR_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(a | b);
            VM_NEXT;
        }
        VM_OP(BITXOR_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_INT(a ^ b);
            VM_NEXT;
        }
        VM_OP(SHL_INT) {
            /* velo_lang_ishl (int_ops.h): the one shift rule, velo_cgshl_i's
             * too; a count outside [0, 64) faults. */
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            int ok = 0;
            int64_t r = velo_lang_ishl(a, b, &ok);
            if (!ok) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SHIFT_RANGE);
                goto done;
            }
            VM_PUSH_INT(r);
            VM_NEXT;
        }
        VM_OP(SHR_INT) {
            /* velo_lang_ishr (int_ops.h): the one shift rule, velo_cgshr_i's
             * too; a count outside [0, 64) faults. */
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            int ok = 0;
            int64_t r = velo_lang_ishr(a, b, &ok);
            if (!ok) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_SHIFT_RANGE);
                goto done;
            }
            VM_PUSH_INT(r);
            VM_NEXT;
        }
        VM_OP(EQ_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a == b);
            VM_NEXT;
        }
        VM_OP(NE_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a != b);
            VM_NEXT;
        }
        VM_OP(EQ_REF) {
            /* Both operands are statically a reference (a struct pointer or
             * None, a cell NARROWed to its object): compare the pointer
             * words. A struct is its instance pointer, None is 0, so this is
             * identity for two structs and an is-None test against None. */
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a == b);
            VM_NEXT;
        }
        VM_OP(NE_REF) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a != b);
            VM_NEXT;
        }
        VM_OP(LT_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a < b);
            VM_NEXT;
        }
        VM_OP(LE_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a <= b);
            VM_NEXT;
        }
        VM_OP(GT_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a > b);
            VM_NEXT;
        }
        VM_OP(GE_INT) {
            int64_t b = VM_POP_INT();
            int64_t a = VM_POP_INT();
            VM_PUSH_BOOL(a >= b);
            VM_NEXT;
        }
        VM_OP(NEG_INT)
            stack[sp - 1] = velo_lang_ineg(stack[sp - 1]);
            VM_NEXT;
        VM_OP(BITNOT_INT)
            stack[sp - 1] = ~stack[sp - 1];
            VM_NEXT;
        /* Typed FLOAT ops: both operands are statically float (their bits),
         * so decode the slots as doubles. Semantics mirror the former generic
         * tag-dispatched float paths byte-for-byte. */
        VM_OP(ADD_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_F64(a + b);
            VM_NEXT;
        }
        VM_OP(SUB_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_F64(a - b);
            VM_NEXT;
        }
        VM_OP(MUL_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_F64(a * b);
            VM_NEXT;
        }
        /* The float `/`, `//`, `**` rules are float_ops.h's:
         * the zero-divisor test and the floor live in velo_lang_fdiv /
         * velo_lang_ffloordiv, which native's velo_cgdiv_f / velo_cgfloordiv_f
         * call too; the fault stays here, where the VM's fault text is. */
        VM_OP(DIV_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            int ok = 0;
            double q = velo_lang_fdiv(a, b, &ok);
            if (!ok) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_DIV_ZERO);
                goto done;
            }
            VM_PUSH_F64(q);
            VM_NEXT;
        }
        VM_OP(FLOORDIV_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            int ok = 0;
            double q = velo_lang_ffloordiv(a, b, &ok);
            if (!ok) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_DIV_ZERO);
                goto done;
            }
            VM_PUSH_F64(q);
            VM_NEXT;
        }
        VM_OP(MOD_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            int ok = 0;
            double r = velo_lang_fmod(a, b, &ok);
            if (!ok) {
                rc = VELO_ERROR_LANG_RUNTIME;
                vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_MOD_ZERO);
                goto done;
            }
            VM_PUSH_F64(r);
            VM_NEXT;
        }
        VM_OP(ROUND_ND) {
            int64_t nd = VM_POP_INT();
            double x = VM_POP_F64();
            VM_PUSH_F64(velo_lang_fround_nd(x, nd));
            VM_NEXT;
        }
        VM_OP(POW_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_F64(velo_lang_fpow(a, b));
            VM_NEXT;
        }
        VM_OP(EQ_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a == b);
            VM_NEXT;
        }
        VM_OP(NE_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a != b);
            VM_NEXT;
        }
        VM_OP(LT_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a < b);
            VM_NEXT;
        }
        VM_OP(LE_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a <= b);
            VM_NEXT;
        }
        VM_OP(GT_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a > b);
            VM_NEXT;
        }
        VM_OP(GE_FLOAT) {
            double b = VM_POP_F64();
            double a = VM_POP_F64();
            VM_PUSH_BOOL(a >= b);
            VM_NEXT;
        }
        VM_OP(NEG_FLOAT)
            stack[sp - 1] = VM_F64_SLOT(-VM_SLOT_F64(stack[sp - 1]));
            VM_NEXT;
        VM_OP(I2F)
            /* Eager int->float widening: the compiler emits this only after an
             * int-typed expression bound into a float slot, so the top slot is
             * statically int — convert unconditionally. */
            stack[sp - 1] = VM_F64_SLOT((double)stack[sp - 1]);
            VM_STAMP_AT(stamps, sp - 1, VELO_LT_FLOAT);
            VM_NEXT;
        VM_OP(B2I)
            /* bool -> its int value (0/1): a bool slot already IS its 0/1
             * int (slot.h), so only the lane's kind moves. */
            VM_STAMP_AT(stamps, sp - 1, VELO_LT_INT);
            VM_NEXT;
