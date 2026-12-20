/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_stack.spec
 * @brief VM opcode family "stack": Operand-stack shuffling and local-slot access.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=const index; push consts[arg].   (0 -> 1) */
VELO_OP(CONST, 0, 1, CONST, "arg=const index; push consts[arg].")

/* arg=local slot;  push locals[arg].    (0 -> 1) */
VELO_OP(LOAD, 0, 1, LOCAL, "arg=local slot; push locals[arg].")

/* arg=local slot;  locals[arg]=pop.     (1 -> 0) */
VELO_OP(STORE, 1, 0, LOCAL, "arg=local slot; locals[arg]=pop.")

/* discard the top value.                (1 -> 0) */
VELO_OP(POP, 1, 0, NONE, "discard the top value.")

/* push a copy of the top value.       (1 -> 2) */
VELO_OP(DUP, 1, 2, NONE, "push a copy of the top value.")

/* push copies of the top two values.  (2 -> 4) */
VELO_OP(DUP2, 2, 4, NONE, "push copies of the top two values.")
/* THE WIDE MOVERS (gitea #72 S4d/S4e, DEC-72-R2 (b), DEC-72-S4-7): a value
 * of a CELL kind (sum / protocol / error union / ANY) rides the operand
 * stack and a local row as TWO 8-byte slots, the {tag, obj} pair in place
 * (slot.h's inline cell), while every bare kind is one slot. The movers
 * below are the two-slot twins of LOAD / STORE / POP / DUP; the compiler
 * picks the twin from the STATIC kind, so the hot one-slot forms pay
 * nothing. A cell-kinded local row is two rows: the row and its HI twin
 * (VELO_VM_KIND_HI), so `arg` is the row's FIRST slot. */
/* arg=local slot; push the two-slot cell locals[arg..arg+1].   (0 -> 1 cell) */
VELO_OP(LOAD_W, 0, 1, LOCAL, "arg=local slot; push the two-slot cell at locals[arg].")
/* arg=local slot; locals[arg..arg+1] = pop a two-slot cell.    (1 cell -> 0) */
VELO_OP(STORE_W, 1, 0, LOCAL, "arg=local slot; locals[arg]=pop a two-slot cell.")
/* discard the top two-slot cell.                               (1 cell -> 0) */
VELO_OP(POP_W, 1, 0, NONE, "discard the top two-slot cell.")
/* arg = VELO_WIDEN_ARG(bare kind, cell kind): the top BARE value (one slot,
 * read as the bare kind) becomes the two-slot {tag, obj} pair of the cell
 * kind -- the one place a value gains its tag (native's cgproto wrap). The
 * compiler emits it wherever a bare value flows into a cell-kinded
 * position (compile_expr_to).                                  (1 -> 1 cell) */
VELO_OP(WIDEN, 1, 1, PACKED, "arg=(bare kind, cell kind); the top bare value becomes a two-slot cell.")
/* arg = the bare kind: the top two-slot cell's payload, read back as that
 * bare kind (the unwrap: the `!` ok value, a pattern's matched variant --
 * the tests before it proved the variant). The tag is dropped. (1 cell -> 1) */
VELO_OP(NARROW, 1, 1, KIND, "arg=bare kind; the top two-slot cell's payload becomes that bare value.")

