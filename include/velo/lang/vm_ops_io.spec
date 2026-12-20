/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_io.spec
 * @brief VM opcode family "io": File IO, print, sockets and TLS (the parking IO opcodes).
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=mode (0 readline / 1 read-all / 2 lines / 3 read(f, n)); the
 * File (and, for mode 3, the int n above it) stays on the stack, driving
 * the cooperative read (parking on the fd if it would block). On completion,
 * replace them with the result (a str, or a list[str] for `lines`).
 * (1 -> 1; mode 3: 2 -> 1) */
VELO_OP(IO_READ, VAR, 1, FLAG, "arg=mode (0 readline / 1 read-all / 2 lines / 3 read(f, n)); the File (and n) stays on the stack, driving the ...")

/* the File + a str are on the stack; stage the str and
 * drain it to the fd cooperatively (parking on POLLOUT if
 * it would block). Replace both with the byte count.
 * (2 -> 1) */
VELO_OP(IO_WRITE, 2, 1, NONE, "the File + a str are on the stack; stage the str and drain it to the fd cooperatively (parking ...")

/* arg=N; the target (a File for `file=`, or None for
 * the thread's print stream — @ref
 * velo_lang_print_stream) is on top, then N values below
 * it. Pop the
 * target + N values, render them space-separated + a
 * newline to the target, push None.     (N+1 -> 1) */
VELO_OP(PRINT, VAR, 1, PACKED, "arg=N; the target (a File for `file=`, or None for the thread's print stream -- @ref ...")

/* arg=print_types offset of the ONE value's type (a container: its slot is
 * the object pointer); pop it -> push its `str()` text, the very text
 * `print` writes for it (the same render walker, no separator, no newline).
 * A `__str__` fault faults the op like a print does.   (1 -> 1) */
VELO_OP(STR_RENDER, 1, 1, PACKED, "arg=print_types offset; pop one container value -> push the text print() would write for it.")

/* arg = @ref VELO_SOCK_ACCEPT_ARG (bit 0: the timeout
 * operand may be None). Stack: [listen Socket,
 * timeout_ms]; `accept(s)` pushes a None timeout (no
 * deadline). Parks on the fd until a connection is
 * pending, then replaces both operands with the
 * `Socket ! IoError` union cell. A deadline that
 * passes before a peer connects is the EXPECTED half
 * (an `IoError` carrying
 * @ref VELO_ERROR_SOCKET_ACCEPT_TIMEOUT), never a
 * fault. A take that finds the process or the system
 * out of descriptors or buffers is the IoError
 * @ref VELO_ERROR_SOCKET_ACCEPT; a peer gone before
 * it was taken parks again; any other accept(2)
 * failure faults. The absolute deadline reuses
 * vm_state_t's io_deadline_ns (VELO_OP_SOCK_READ's own
 * field -- ONE per-task "my current timed IO_WAIT"
 * slot, since the two opcodes never park on the same
 * task at the same instant).
 * (2 -> 1) */
VELO_OP(SOCK_ACCEPT, 2, 1, PACKED, "arg = @ref VELO_SOCK_ACCEPT_ARG (bit 0: the timeout operand may be None).")

/* arg = @ref VELO_SOCK_CONNECT_ARG. Stack: [address],
 * [host, port], either with timeout_ms on top (an
 * untimed connect's is
 * VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS). The
 * operands stay on the stack across the park, which
 * vm_state_t's io_connect holds; a resume steps that
 * same connect. Replaces every operand with a
 * `Socket ! IoError` union: a refused or unreachable
 * peer and an expired deadline are the EXPECTED half,
 * a bad port, address length or timeout a fault.
 * (1..3 -> 1) */
VELO_OP(SOCK_CONNECT, VAR, 1, PACKED, "arg = @ref VELO_SOCK_CONNECT_ARG; [address], [host, port], either with timeout_ms on top")

/* the Socket stays on the stack; park on its fd until
 * a message frame arrives, then replace it with the
 * received message (a str; "" on peer close). (1 -> 1)
 */
VELO_OP(SOCK_RECV, 1, 1, NONE, "the Socket stays on the stack; park on its fd until a message frame arrives, then replace it ...")

/* arg = @ref VELO_SOCK_READ_ARG (gitea #193's has-
 * timeout bit). Stack: [Socket, max] or, with the bit
 * set, [Socket, max, timeout_ms] -- the compiler pushes
 * the third operand only when `sock_read(s, n,
 * timeout=...)` supplied one. Parks on the fd like
 * SOCK_RECV, then replaces every operand with
 * `str ! IoError` -- a RAW unframed read (gitea #55
 * slice S1), up to `max` bytes, no length prefix, "" on
 * a clean peer close (success, not an error). Unlike
 * SOCK_RECV/SOCK_ACCEPT a genuine read failure is the
 * EXPECTED half of the union (an IoError VALUE), not a
 * fault; a non-positive max faults immediately, before
 * the fd is ever polled. WITH the bit set, a
 * bad timeout (velo/lang/io_timeout.h: 0 polls, None
 * none) faults the same way, and a
 * deadline that passes before the fd becomes readable
 * is ALSO the expected half -- an `IoError` carrying
 * @ref VELO_ERROR_SOCKET_READ_TIMEOUT, never a fault
 * (a slow client is an ordinary event a server
 * handles). The absolute deadline is computed once (at
 * first park) into vm_state_t's io_deadline_ns and
 * re-checked by wall clock on every resume -- the same
 * "store an absolute deadline, re-derive on resume"
 * idiom VELO_OP_SELECT_ARM/_WAIT use for
 * select_deadline_ns, not a read of velo_task_timed_out
 * (the VM has no task-header access at this point in
 * the dispatch loop).                    (2..3 -> 1) */
VELO_OP(SOCK_READ, VAR, 1, PACKED, "arg = @ref VELO_SOCK_READ_ARG (gitea #193's has- timeout bit).")

/* arg = @ref VELO_SOCK_WRITE_ARG (a message-only
 * bytes bit, gitea #356 S4). Stack: [Socket, data,
 * timeout_ms] -- every `sock_write`, and every
 * `sock_send` (VELO_SOCK_WRITE_FRAMED_BIT: one frame,
 * None, every failure a fault); the compiler
 * pushes VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS for
 * an untimed call; `timeout=None` is none, 0 polls
 * (velo/lang/io_timeout.h).
 * Unlike SOCK_READ, a write must send EVERY byte of
 * `data` before it may report success, so this
 * opcode polls for WRITABILITY (VELO_IO_WRITE) and
 * writes ONE chunk at a time, re-entering itself
 * (like SOCK_READ's own not-yet-ready re-entry) until
 * either the whole payload is out, the deadline
 * passes, or a real socket error occurs -- vm_state_t's
 * io_write_off tracks bytes already sent across those
 * re-entries (SOCK_READ needs no such field: it
 * performs at most one read per call). Replaces every
 * operand with `int ! IoError` -- the byte count on
 * success (always == data's length, matching
 * sock_write()'s pre-existing all-or-nothing
 * contract), or an IoError carrying either
 * velo_ipc_write_failure() (a genuine peer/fd failure)
 * or VELO_ERROR_SOCKET_WRITE_TIMEOUT (the deadline
 * passed with bytes still unsent) -- both the
 * EXPECTED half of the union, never a fault, the same
 * posture SOCK_READ takes. A negative timeout, or
 * a closed Socket, faults immediately, before the fd is ever polled,
 * mirroring SOCK_READ's own bad-argument ordering.
 * The absolute deadline uses its own vm_state_t field
 * (io_write_deadline_ns), separate from SOCK_READ's
 * io_deadline_ns, so a task holding both a timed
 * sock_read and a sock_write arms/clears each
 * independently.                          (3 -> 1) */
VELO_OP(SOCK_WRITE, 3, 1, PACKED, "arg = @ref VELO_SOCK_WRITE_ARG (a message-only bytes bit, gitea #356 S4).")

/* Pop an `int | None` cell, a socket or TLS call's `timeout=`, and push its
 * one-slot operand: VELO_LANG_TIMEOUT_NONE for None, a negative int as -1
 * (velo_lang_timeout_of_optional, velo/lang/io_timeout.h). The call's
 * may-be-None arg bit is what reads the sentinel.          (1 cell -> 1) */
VELO_OP(TIMEOUT_OPT, 1, 1, NONE, "pop an `int | None` timeout cell -> push its one-slot operand (None as VELO_LANG_TIMEOUT_NONE).")

/* arg = @ref VELO_TLS_STEP_ARG (a @c velo_nat_park_t TLS kind packed
 *  with gitea #253/#330's has-timeout bit, the same idiom @ref
 *  VELO_SOCK_READ_ARG uses). The ONE parking-TLS opcode (gitea #127 /
 *  C16), covering all five operations because they share every decision
 *  that has an answer -- step, read the direction the step NAMES (never
 *  the one the call's name suggests), park on it, re-enter at this same
 *  instruction:
 *
 *    TLS_ACCEPT    [TlsContext, Socket]        -> `TlsConn ! TlsError`
 *    TLS_CONNECT   [TlsContext, Socket, str]   -> `TlsConn ! TlsError`
 *    TLS_HANDSHAKE [TlsConn]                   -> `bool ! TlsError`
 *    TLS_READ      [TlsConn, int max[, int timeout_ms]] -> `str !
 *                  TlsError`
 *    TLS_WRITE     [TlsConn, str data[, int timeout_ms]] -> `int !
 *                  TlsError`
 *
 *  Each consumes its operands and pushes one error-union value; a genuine
 *  TLS failure is the EXPECTED half (a `TlsError` VALUE built from
 *  `velo_tls_error_string()`), never a fault -- the same posture
 *  @ref VELO_OP_SOCK_READ takes, and for the same reason: these exist to
 *  talk to an untrusted peer. A NULL/closed handle is likewise a value
 *  rather than a fault, because the caller's one `TlsError` arm should
 *  cover every way a session can fail to start (velo/lang/tlslang.h's own
 *  argument). @c eu_tlserror must be baked, and when it is not (a call with no
 *  recorded union: unreachable since gitea #753) the failure stays a fault,
 *  exactly as SOCK_READ's does.
 *
 *  WITH the has-timeout bit set (TLS_READ/TLS_WRITE only -- accept_tls/
 *  connect_tls/handshake_tls never carry one), the compiler pushes a
 *  third `timeout_ms` operand (from `read_tls(c, max, timeout=...)` /
 *  `write_tls(c, data, timeout=...)`, gitea #253/#330) and a deadline
 *  that passes before the step reaches `VELO_TLS_DONE` is the SAME
 *  expected `TlsError` half a genuine failure is, never a fault -- the
 *  TLS twin of SOCK_READ's/SOCK_WRITE's own timeout posture. UNLIKE
 *  those two, ONE absolute deadline bounds BOTH directions: a TLS step
 *  may ask to wait on EITHER VELO_IO_READ or VELO_IO_WRITE from one
 *  re-entry to the next (a renegotiation mid-read, say), so the single
 *  `io_tls_deadline_ns` field (vm_state_t) is re-checked by wall clock
 *  on every re-entry regardless of which direction THIS step names --
 *  the same "store an absolute deadline, re-derive the remaining budget
 *  on resume" idiom io_deadline_ns/io_write_deadline_ns already use.
 *                                                    (1..4 -> 1) */
VELO_OP(TLS_STEP, VAR, 1, PACKED, "arg = @ref VELO_TLS_STEP_ARG (a @c velo_nat_park_t TLS kind packed with gitea #253/#330's ...")
