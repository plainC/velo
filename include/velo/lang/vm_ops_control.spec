/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_control.spec
 * @brief VM opcode family "control": Branches and the fused for-in iterator.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=target; pc=arg, unconditional.  (0 -> 0) */
VELO_OP(JUMP, 0, 0, TARGET, "arg=target; pc=arg, unconditional.")

/* arg=target; pop a statically-bool condition and branch on .as.b directly,
 * without the tag dispatch. The only conditional-branch form the compiler
 * emits. (1 -> 0) */
VELO_OP(JUMP_IF_FALSE_BOOL, 1, 0, TARGET, "arg=target; pop a statically-bool condition and branch on .as.b directly, without the tag ...")

/* (VELO_OP_TRUTHY lived here — deleted with the truthiness removal:
 * every condition is a bool, so the branch above is the whole story.) */
/* TOS=(iterable,idx) iterator; if idx<len push elem +
 * advance idx in place, else pop both + jump. arg packs
 * the iterable's static kind (high 8 bits) + the exit
 * jump target (low 24) via VELO_CONTAINER_ARG, so the VM
 * dispatches by type not the tag (de-box D). */
VELO_OP(FOR_ITER, VAR, VAR, PACKED, "TOS=(iterable,idx) iterator; if idx<len push elem + advance idx in place, else pop both + jump. ...")

/* The fall-through of a match the checker proved TOTAL (velo_ast_match_is_
 * total: every enum member has an arm, or an irrefutable tuple arm): no arm
 * failing to match is impossible, so this FAULTS if reached -- the loud belt
 * under the checker's totality claim (the park-count check's posture), and
 * the terminal the kind walker (vm_kinds.c, gitea #72 S4b) needs to keep a
 * diverging arm's rebinding out of the join after the match. Emitted by
 * compile_match only on a checked body.               (0 -> 0, never falls) */
VELO_OP(UNREACHABLE, 0, 0, NONE, "the fall-through of a total match: faults if reached.")
