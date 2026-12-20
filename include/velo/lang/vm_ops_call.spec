/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_call.spec
 * @brief VM opcode family "call": User-function and method calls.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=fn index; pop arity args, call.   (N -> 1) */
VELO_OP(CALL, VAR, 1, INDEX, "arg=fn index; pop arity args, call.")

/* arg=mcalls index; dispatch obj.<name>(args) on the
 * receiver's runtime struct type.            (N -> 1)
 */
VELO_OP(CALL_METHOD, VAR, 1, INDEX, "arg=mcalls index; dispatch obj.<name>(args) on the receiver's runtime struct type.")
