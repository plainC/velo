/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_chan.spec
 * @brief VM opcode family "chan": Channel send/recv/close and the for-in-channel iterator.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* pop value + channel; enqueue, wake a parked receiver
 * (`send(ch, v)`); never blocks, push None. (2 -> 1) */
VELO_OP(CHAN_SEND, 2, 1, PACKED, "pop value + channel; enqueue, wake a parked receiver (`send(ch, v)`); never blocks, push None.")

/* pop channel; push its oldest value, or park the
 * VM-task until a send arrives (`recv(ch)`). (1 -> 1) */
VELO_OP(CHAN_RECV, 1, 1, PACKED, "pop channel; push its oldest value, or park the VM-task until a send arrives (`recv(ch)`).")

/* pop channel; drop its open endpoint (`close(ch)`),
 * waking a parked receiver so it observes the state.
 * Faults on a double close; push None. (1 -> 1) */
VELO_OP(CHAN_CLOSE, 1, 1, NONE, "pop channel; drop its open endpoint (`close(ch)`), waking a parked receiver so it observes the ...")

/* `for msg in ch` (ITER-CHAN, gitea #79,
 * DEC-ITER-5) — peek the channel on TOS, arg packs
 * (element-kind, print_types offset) exactly like
 * CHAN_SEND/CHAN_RECV (the channel's slot is
 * UNTAGGED, unlike every other FOR_ITER iterable's
 * self-describing runtime value, which is why this
 * is its own opcode rather than a FOR_ITER arm:
 * that {kind, offset} pair already fills the whole
 * 32-bit arg, leaving no room for FOR_ITER's own
 * {kind, jump} packing). On a delivered message:
 * leave the channel, push the value, then push
 * true. On CLOSED AND DRAINED (nothing can ever
 * arrive): pop the channel, push false — the
 * NORMAL loop end, not a fault (unlike a bare
 * recv() on the same state). On empty-but-open:
 * park exactly like CHAN_RECV (same wake future,
 * same cancel-set coverage), re-running this same
 * opcode on resume. The following
 * JUMP_IF_FALSE_BOOL reads the flag and exits the
 * loop. (0 -> 1 or 2, or a park) */
/* NOTE (gitea #410 review): the closed-and-drained edge pops the channel
 * and pushes false (1 -> 1); a delivered message is (0 -> 2). */
VELO_OP(CHAN_FOR_NEXT, VAR, VAR, PACKED, "`for msg in ch` (ITER-CHAN, gitea #79, DEC-ITER-5) -- peek the channel on TOS, arg packs ...")

/* REQUEST CHANNELS (gitea #207 S1, docs/http-resources-design.md §3.2).
 * `ask(ch, v)` on a `Chan[Req, Resp]`: peek value + channel. FIRST pass
 * (no ask in flight): fault on a closed channel, park on the send side of a
 * FULL bounded one (re-running this opcode, as CHAN_SEND does), else post
 * a call cell carrying v (packed exactly as CHAN_SEND packs it) and the
 * reply future (velo/lang/reqchan.h). Then, and on every resume, park on
 * the reply future until it settles; consume the operands and push the
 * reply, or fault when the receiver ended without replying. arg packs
 * (request element kind, print_types offset) exactly like CHAN_SEND.
 * (2 -> 1, or a park) */
VELO_OP(CHAN_ASK, 2, 1, PACKED, "`ask(ch, v)` on a request channel: post v with a reply future, park until the receiver's reply.")

/* `reply(ch, v)`: pop value + channel; fulfil the call this task's last
 * recv on ch took (its owed reply), or fault when none is owed. arg packs
 * (REPLY kind, print_types offset of the reply type); a by-reference reply
 * is copied into a holder the future owns, as a child's result is. Never
 * parks; push None. (2 -> 1) */
VELO_OP(CHAN_REPLY, 2, 1, PACKED, "`reply(ch, v)`: answer the call this task's last recv took on ch; faults when none is owed.")

/* `recv(ch, timeout=d)`: pop timeout ms + channel; CHAN_RECV's take and
 * park, bounded by an absolute deadline armed on the first pass
 * (vm->io_deadline_ns). Pushes the `T ! TimeoutError` cell: the value, or
 * a TimeoutError once the deadline passes (d == 0 polls). Same packing as
 * CHAN_RECV. (2 -> 1, or a park) */
VELO_OP(CHAN_RECV_TIMED, 2, 1, PACKED, "`recv(ch, timeout=d)`: CHAN_RECV bounded by a deadline; push `T ! TimeoutError`.")

/* `ask(ch, v, timeout=d)`: pop timeout ms + value + channel; CHAN_ASK, its
 * full-channel park and its reply park bounded by one absolute deadline
 * armed on the first pass (vm->io_deadline_ns). Pushes the
 * `Resp ! TimeoutError` cell: the reply, or a TimeoutError once the deadline
 * passes, the call abandoned as a Domain deadline abandons it. arg =
 * @ref VELO_CHAN_ASK_TIMED_ARG. (3 -> 1, or a park) */
VELO_OP(CHAN_ASK_TIMED, 3, 1, PACKED, "`ask(ch, v, timeout=d)`: CHAN_ASK bounded by a deadline; push `Resp ! TimeoutError`.")

/* `recv(ch)` on a REQUEST channel: CHAN_RECV, plus the obligation — fault
 * first if a reply is already owed on ch, then record the popped call's
 * reply future as owed and push its request payload. Same packing, same
 * park as CHAN_RECV. (1 -> 1, or a park) */
VELO_OP(CHAN_RECV_CALL, 1, 1, PACKED, "`recv(ch)` on a request channel: take one call (a reply is now owed); park while empty.")

/* the channel on TOS stays (peeked); its minting task may itself
 * receive on it (the checker's rx_hold), so the quiescence rule's exact
 * pass holds it for its life (velo_chan_rx_hold_owner). (1 -> 1) */
VELO_OP(CHAN_RX_OWNER, 1, 1, NONE, "peek the channel on TOS; its minting task may receive on it: held at quiescence for its life.")

/* the channel on TOS stays (peeked); it was just adopted into (received)
 * or minted in the run's channel pool, and its binding's hold (arg = the
 * binding's hidden local: 0, or 1 + its hold's index) takes it, releasing
 * the channel the binding held before (velo_chan_pool_rebind;
 * chan_bind_plan.h). (1 -> 1) */
VELO_OP(CHAN_REBIND, 1, 1, LOCAL, "peek the received or minted channel on TOS; its binding's pool hold takes it, releasing the one it held before.")
