/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_scope.spec
 * @brief VM opcode family "scope": Loop-iteration value-pool scopes (gitea #228).
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=d: a loop-iteration SCOPE's mark (gitea
 * #228 S2) — overwrite this frame's scope slot @c d
 * with the task's pools' current counts. Emitted
 * ONCE, before the loop's top, for a loop
 * velo_lang_scope_value_escapes_carrying rules eligible;
 * @c d is the loop's static nesting depth within its
 * frame.                                  (0 -> 0) */
VELO_OP(SCOPE_MARK, 0, 0, INDEX, "arg=d: a loop-iteration SCOPE's mark (gitea #228 S2) -- overwrite this frame's scope slot @c d ...")

/* arg=d: rewind the task's value pools (and the
 * future pool's SETTLED cells) to slot @c d's mark —
 * at an eligible iteration's every exit edge
 * (fall-through, `continue`, `break`), AFTER that
 * iteration's defers and Domain joins; never on a
 * return/fail/cancel. The slot is not cleared, so
 * every pass rewinds to the loop-entry mark.
 * (0 -> 0)
 */
VELO_OP(SCOPE_REWIND, 0, 0, INDEX, "arg=d: rewind the task's value pools (and the future pool's SETTLED cells) to slot @c d's mark ...")

/* discard the top value, a range; free it when a `for` header owns it and it
 * is still the range pool's newest (1 -> 0) */
VELO_OP(POP_RANGE, 1, 0, NONE, "discard the top value, a range: freed when a `for` header owns it and it is the pool's newest.")

/* arg=local slot of a CARRIED `str` / `bytes`
 * binding or CARRIED FUTURE (escape.h's
 * velo_lang_scope_carry_t), for the SCOPE_REWIND
 * that follows: when that rewind frees the slot's
 * value (a future's: its cached str / bytes result)
 * it copies the value out first and mints it again
 * after; a future's cell stays pooled. Emitted only
 * right before a SCOPE_REWIND, one per carried
 * binding of that loop.                   (0 -> 0) */
VELO_OP(SCOPE_CARRY, 0, 0, LOCAL, "arg=local slot of a carried str/bytes binding or future, for the SCOPE_REWIND that follows ...")

/* arg=VELO_LL_ARG(mode, dslot1), mode 0: copy the `str` on top into the
 * LONG-LIVED string pool of the store's region (a store the exit plan keeps
 * long-lived, exit_plan.h's ll_stores; dslot1 its destination's hidden
 * local, 0 the frame's own region); mode 1 / 2: only when it is absent from
 * the Dict / Set just below it (a key already present keeps its own copy).
 * An interned literal and a string already there are not copied. (1 -> 1) */
VELO_OP(LL_COPY, 1, 1, PACKED, "arg=VELO_LL_ARG(0|1|2, dest): copy the TOS str into the store's long-lived pool (1/2: only when absent from the dict/set below)")

/* arg=VELO_LL_ARG(N, dslot1), N >= 1: pop N strs, push their one
 * concatenation minted in the LONG-LIVED string pool of the store's region:
 * the value of a long-lived store built straight there (exit_plan.h's
 * ll_placed), so the store copies nothing.            (N -> 1) */
VELO_OP(LL_CONCAT, VAR, 1, PACKED, "arg=VELO_LL_ARG(N, dest): pop N strs -> push their concatenation, minted in the store's long-lived pool")

/* arg=VELO_LL_ARG(slayouts index, dest): MAKE_STRUCT, but the struct is
 * minted in the store's LONG-LIVED struct pool: the constructor of a
 * long-lived store built straight there (exit_plan.h's ll_placed, MM v4 T2):
 * the task's never-rewound pool, or a per-call region's frame twin.
 *                                                    (N -> 1) */
VELO_OP(LL_MAKE_STRUCT, VAR, 1, PACKED, "arg=VELO_LL_ARG(slayouts index, dest): MAKE_STRUCT, minted in the store's long-lived struct pool")

/* A CALL scope's rewind follows (exit_plan.h's call_rewinds) in a body
 * whose long-lived region is made per call (ll_per_call): the frame's
 * per-call long-lived strings and structs join the task's pools first, so
 * the rewind frees them with the rest of the call.       (0 -> 0) */
VELO_OP(LL_ADOPT, 0, 0, NONE, "a CALL scope's rewind follows: the frame's per-call long-lived strings and structs join their pools")

/* Push the region a destination call names for one of its callee's
 * destination parameters (VELO_INSTR_LL_DESTS, MM v4 slice C): arg -2 none
 * (0, the callee's own region), -1 the frame's own long-lived region (its
 * frame index + 1), else the hidden local of the frame's own destination
 * parameter it forwards (its value, or the frame's own when that is 0).
 *                                                    (0 -> 1) */
VELO_OP(LL_DEST, 0, 1, FLAG, "arg=-2|-1|local: push a destination call's region for one callee parameter (none, the frame's own, or a forwarded one)")
