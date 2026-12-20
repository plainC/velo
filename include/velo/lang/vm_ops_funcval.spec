/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_funcval.spec
 * @brief VM opcode family "funcval": Function values (closures), extern calls, module spawn and RETURN.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg = fn_index<<8 | ncaptures; pop the N captured
 * values (in capture order) -> push a function value
 * binding fn_index + those captures.   (N -> 1) */
VELO_OP(MAKE_CLOSURE, VAR, 1, PACKED, "arg = fn_index<<8 | ncaptures; pop the N captured values (in capture order) -> push a function ...")

/* arg = argc; the function value sits below argc args
 * (stack[sp-argc-1]); call it — its captures become the
 * callee's leading locals, then the args. (argc+1 -> 1)
 */
VELO_OP(CALL_VALUE, VAR, 1, PACKED, "arg = VELO_CALL_VALUE_ARG(argc, argslots); the function value sits below argc args (stack[sp-argc-1]); call it -- its captures ...")

/* arg = index<<8 | argc; call the C function bound
 * by program->externs[index] through libffi over the
 * top argc args (marshalled by boundary type) -> push
 * the result (an int, an opaque handle, or None). Like
 * a native call, it pushes no frame.        (argc ->
 * 1) */
VELO_OP(EXTERN_CALL, VAR, 1, PACKED, "arg = index<<8 | argc; call the C function bound by program->externs[index] through libffi over ...")

/* arg = index<<8 | argc; spawn the coroutine
 * `@extern` bound by program->coros[index] as a
 * native module task (velo_module_spawn_v) under the
 * current Domain's nursery, packing the top argc args
 * into a velo_module_arg_t vector by kind -> push
 * None (a coroutine is fire-and-serve). (argc -> 1)
 */
VELO_OP(SPAWN_MODULE, VAR, 1, PACKED, "arg = index<<8 | argc; spawn the coroutine `@extern` bound by program->coros[index] as a native ...")

/* pop -> the task result; halt.       (1 -> 0) */
VELO_OP(RETURN, 1, 0, NONE, "pop -> the task result; halt.")
/* pop a two-slot cell -> the task result; halt (a CELL-kinded return type,
 * gitea #72 S4e: `-> T ! E`, `-> A | B`, `-> Shape`).      (1 cell -> 0) */
VELO_OP(RETURN_W, 1, 0, NONE, "pop a two-slot cell -> the task result; halt.")
