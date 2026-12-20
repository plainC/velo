/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_debug.spec
 * @brief VM opcode family "debug": HALT and the debugger-patched BREAK. BREAK must stay last.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* end with a None result.             (0 -> 0) */
VELO_OP(HALT, 0, 0, NONE, "end with a None result.")

/* THE COMPILER NEVER EMITS THIS ONE. A debugger PATCHES it over an
 * existing instruction (D0 slice 2, DEC-D0-STOP option (b) — the classic
 * INT3), keeping the displaced `{op,arg}` in a side table that `arg` here
 * indexes. The dispatch switch IS the check, so an un-patched program pays
 * NOTHING: the alternative measured +2.3 % to +4.6 % on all VM dispatch
 * (docs/debugger-core.md §1.2). The handler executes the displaced
 * instruction after deciding not to stop, so a breakpoint never changes
 * what a program computes — only when it runs. */
/* arg=breakpoint index; stop, then run the displaced
 * instruction.                                    (0 -> 0) */
/* NOTE: the stack effect is that of the displaced instruction. */
VELO_OP(BREAK, VAR, VAR, INDEX, "arg=breakpoint index; stop, then run the displaced instruction.")
