/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_gen.spec
 * @brief VM opcode family "gen": Lazy generators (GEN_*) and the dict for-in value fetch FOR_VAL.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=fn index of a GENERATOR: pop its argc args
 * into a fresh instance's frame-0 locals and push
 * the instance (VELO_LANG_GEN). The instance is a
 * heap sub-VM owned by this vm_state's gens pool;
 * it runs only when pulled.          (argc -> 1) */
VELO_OP(GEN_MAKE, VAR, 1, INDEX, "arg=fn index of a GENERATOR: pop its argc args into a fresh instance's frame-0 locals and push ...")

/* arg=exit pc. TOS = a GEN instance (kept).
 * Resume it to its next yield: on a value, deep-copy
 * it into THIS vm's pools (by the instance chunk's
 * static element type) and push it (1 -> 2); on
 * exhaustion, free the instance's buffers, pop it,
 * and jump to exit (1 -> 0). A park inside the
 * instance faults (generator bodies are checked
 * park-free; defense in depth). */
VELO_OP(GEN_NEXT, VAR, VAR, TARGET, "arg=exit pc. TOS = a GEN instance (kept). Resume it to its next yield: on a value, deep-copy it ...")

/* inside a generator chunk: pop the yielded value
 * into the latch and suspend with
 * VM_OUTCOME_GEN_YIELD; resumes after. (1 -> 0) */
VELO_OP(GEN_YIELD, 1, 0, NONE, "inside a generator chunk: pop the yielded value into the latch and suspend with ...")

/* arg=the exit edge's velo_gen_trace_why_t (gitea
 * #568 S0: --trace-gen's `free why=`). Pop a GEN
 * instance and free its buffers — the exit plan's
 * GEN_FREE on a break / continue / return / fail /
 * `!` edge out of a consuming loop (eager reclaim;
 * a straggler is the pool reaper's at fini).
 *                                       (1 -> 0) */
VELO_OP(GEN_FREE, 1, 0, FLAG, "arg=the exit edge's trace why. Pop a GEN instance and free its buffers -- an exit edge's GEN_FREE ...")

/* arg=jump target. Jumps there iff the loop
 * just exited because its generator FAILED (`fail E`
 * inside a `-> yields T ! E` body), clearing the
 * flag; otherwise falls through. Emitted right at a
 * fallible for-in's exit target, where it guards a
 * compiler-emitted propagate block (error-exit
 * defers, then RETURN of the error value the
 * GEN_NEXT left on the stack).
 *
 * A SECOND DESTINATION is why this exists at all:
 * an instruction carries ONE operand, GEN_NEXT
 * spends it on the exhaust target, and the
 * propagate path must be COMPILED code because only
 * the compiler can emit defers.   (0 -> 0)
 *
 * THE `(0 -> 0)` IS PER-INSTRUCTION AND HIDES THE
 * INTERESTING PART: its two INCOMING edges differ by
 * one slot. Exhaustion and `break` arrive with the
 * instance already popped; the FAILED edge arrives
 * with the error value in the element's place. The
 * propagate block's STORE is what reconverges them,
 * so nothing may sit at the exit target ahead of
 * this instruction. */
VELO_OP(GEN_JUMP_IF_FAILED, 0, 0, TARGET, "arg=jump target. Jumps there iff the loop just exited because its generator FAILED (`fail E` ...")

/* arg=fn index of a GENERATOR: pop its argc args,
 * drive a fresh instance to exhaustion inline, and
 * push the collected List — the eager driver every
 * NON-for-in use compiles to.       (argc -> 1) */
VELO_OP(GEN_COLLECT, VAR, 1, INDEX, "arg=fn index of a GENERATOR: pop its argc args, drive a fresh instance to exhaustion inline, ...")

/* `for k, v in d`: with the (dict, idx) iterator pair
 * on TOS (idx ALREADY advanced past the current entry by
 * FOR_ITER), push entries[idx-1].value — the value
 * belonging to the key just stored. Appended last, the
 * SUM/CHAR convention. arg = the iterable's static kind
 * (FOR_ITER's, gitea #412 S2): the arm checks it, never
 * the iterable's runtime tag.                  (0 -> 1) */
VELO_OP(FOR_VAL, 0, 1, KIND, "`for k, v in d`: with the (dict, idx) iterator pair on TOS (idx ALREADY advanced past the ...")
