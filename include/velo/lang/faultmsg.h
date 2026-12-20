/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file faultmsg.h
 * @brief THE table of fixed runtime-fault wordings, read by BOTH backends
 *        (native and VM).
 *
 * A native fault carries a position, an error CODE and a message, because
 * `tools/parity.sh` compares stdout only, so nothing would notice
 * that a faulting native program's stderr line (`<pos>: runtime error`) was
 * missing the message half the VM's identical line carries
 * (`<pos>: runtime error: <msg>`). Most fault wordings are a FIXED string per
 * fault kind, and this header is the ONE copy of that vocabulary: native
 * reads it through cgrt.h's `velo_cgfault_kind`/`velo_cgmsg` (a row an
 * emitter bakes into an emitted C literal at compile time -- today only
 * AWAITED_TASK_FAILED, codegen_async_park.c/_await.c/_domain.c -- must stay
 * free of
 * `"` and `\`, which that `%s` does not escape), the VM through
 * vm.c's `vm_fault_text` and native.c's `nat_fault_text`. A row edited here
 * changes both backends' stderr at once; no VM site spells a row's text as
 * its own literal any more.
 *
 * This header is leaf and boxing-free (gen_depth.h's own posture), so either
 * side reads it with no new dependency.
 *
 * THE POSITION RULE (normative text and its eight
 * corollaries: docs/lang/README.md, "Runtime faults"): a fault names the
 * START of the innermost STATEMENT being executed in the innermost velo frame
 * that is running, in the file that statement is written in. A statement's
 * head is the statement's (a `select` `timeout` duration its arm's); a
 * lambda body names its calling statement, and so does a prelude body (the
 * nearest non-prelude frame's); a fault crossing a nested run keeps
 * the inner position when it has one; position-less only for the deadlock, a
 * latch-less OOM and a failure before or outside any statement (a run that
 * cannot boot). The rule is COMPUTED ONCE, per statement / head / lambda, by
 * the shared fault plan (fault_plan.h): the VM's per-chunk
 * statement table and native's emitted fault-site table are both filled from
 * its rows, which `assert_fault_position` compares. `tools/faultmsg_census.sh`
 * (ctest `faultmsg_census`) checks this table: every row read by both backends,
 * no row's wording spelled twice.
 *
 * Wordings that bake in a RUNTIME value (an element count, a builtin's or
 * a symbol's name) are here too, as `_FMT` printf rows both backends format
 * through (see "VALUE-BAKING ROWS" below).
 */
#ifndef VELO_LANG_FAULTMSG_H
#define VELO_LANG_FAULTMSG_H

#include <stdbool.h>
#include <stddef.h> /* size_t (velo_lang_fault_text_cut) */
#include <stdint.h> /* uint32_t (the spawn line of a child note) */
#include <stdio.h>  /* snprintf (the child note / join text) */
#include <string.h> /* memcpy, strlen (velo_lang_fault_text_cut) */

#include "velo/lang/gen_depth.h" /* VELO_GEN_MAX_PULL_DEPTH, for the one kind
                                    whose wording bakes in that constant */
#include "velo/types.h" /* VELO_ERROR_FUTURE_BROKEN, VELO_ERROR_LANG_EXIT,
                           VELO_ERROR_DEADLINE */

/** A token-paste stringizer: VELO_LANG_FAULTMSG_STR(VELO_GEN_MAX_PULL_DEPTH)
 *  expands the MACRO's value, not its name, because the outer layer forces
 *  one more expansion before `#x` fires. */
#define VELO_LANG_FAULTMSG_STRX(x) #x
#define VELO_LANG_FAULTMSG_STR(x) VELO_LANG_FAULTMSG_STRX(x)

/** Every FIXED fault wording either backend can latch, named by the
 *  condition rather than by call site — several native sites and several VM
 *  opcodes share one kind. 0 is NOT "no message": a caller with nothing
 *  classified yet simply never calls into this table (cgrt.h's plain
 *  `velo_cgfault`/`velo_cgrt_fault` stay message-less by omission, the
 *  plain native posture), so there is no "generic" row to keep in
 *  sync with "no row". */
typedef enum velo_lang_fault_kind {
    VELO_LANG_FAULT_DIV_ZERO = 1,
    VELO_LANG_FAULT_MOD_ZERO,
    VELO_LANG_FAULT_SHIFT_RANGE,
    VELO_LANG_FAULT_POW_NEG_EXP,
    VELO_LANG_FAULT_CHAR_SCALAR,
    VELO_LANG_FAULT_NONE_FIELD_GET,
    VELO_LANG_FAULT_NONE_FIELD_SET,
    VELO_LANG_FAULT_INDEX_RANGE,
    VELO_LANG_FAULT_LIST_SETINDEX_RANGE,
    VELO_LANG_FAULT_KEY_NOT_FOUND,
    VELO_LANG_FAULT_LIST_POP_EMPTY,
    VELO_LANG_FAULT_LIST_POP_RANGE,
    VELO_LANG_FAULT_LIST_INDEX_MISSING,
    VELO_LANG_FAULT_LIST_REMOVE_MISSING,
    VELO_LANG_FAULT_SET_REMOVE_MISSING,
    VELO_LANG_FAULT_SET_POP_EMPTY,
    VELO_LANG_FAULT_DICT_POPITEM_EMPTY,
    VELO_LANG_FAULT_ORD_SINGLE_CHAR,
    VELO_LANG_FAULT_CHR_BYTE_RANGE,
    VELO_LANG_FAULT_CHARS_INVALID_UTF8,
    VELO_LANG_FAULT_BYTES_FROM_LIST_RANGE,
    VELO_LANG_FAULT_SPLIT_EMPTY_SEP,
    VELO_LANG_FAULT_FILE_READ_ERROR,
    VELO_LANG_FAULT_FILE_WRITE_ERROR,
    VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR,
    VELO_LANG_FAULT_PIPE_FULL_NO_PARK,
    VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK,
    VELO_LANG_FAULT_PIPE_UNAVAILABLE,
    VELO_LANG_FAULT_STDIO_UNAVAILABLE,
    VELO_LANG_FAULT_STDIO_NOT_WRITABLE,
    VELO_LANG_FAULT_STDIO_NOT_READABLE,
    VELO_LANG_FAULT_NOT_A_PIPE,
    VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE,
    VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE,
    VELO_LANG_FAULT_FILE_OPEN_BAD_MODE,
    VELO_LANG_FAULT_SLICE_STEP_ZERO,
    VELO_LANG_FAULT_SLICE_RANGE,
    VELO_LANG_FAULT_TENSOR_SHAPE,
    VELO_LANG_FAULT_TENSOR_EMPTY,
    VELO_LANG_FAULT_TENSOR_TOP_K_RANGE,
    VELO_LANG_FAULT_TENSOR_TRAP_NAN,
    VELO_LANG_FAULT_TENSOR_TRAP_INF,
    VELO_LANG_FAULT_RESHAPE_NOT_CONTIGUOUS,
    VELO_LANG_FAULT_CHAN_CLOSE_TWICE,
    VELO_LANG_FAULT_CHAN_SEND_CLOSED,
    VELO_LANG_FAULT_CHAN_RECV_CLOSED,
    VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE,
    VELO_LANG_FAULT_SLEEP_RANGE,
    VELO_LANG_FAULT_GEN_DEPTH,
    VELO_LANG_FAULT_OOM,
    VELO_LANG_FAULT_PORT_RANGE_LISTEN,
    VELO_LANG_FAULT_PORT_RANGE_CONNECT,
    VELO_LANG_FAULT_SPAWN_RESERVE_OOM,
    VELO_LANG_FAULT_SPAWN_REFUSED,
    VELO_LANG_FAULT_AWAITED_TASK_FAILED,
    VELO_LANG_FAULT_EXTERN_VIEW_NONE_HANDLE,
    /* Request channels — the VM's CHAN_ASK / CHAN_REPLY /
     * CHAN_RECV_CALL wordings (vm_ops_chan.inc). */
    VELO_LANG_FAULT_ASK_CLOSED,
    VELO_LANG_FAULT_ASK_UNANSWERED,
    /* a queued call failed by the channel's close. */
    VELO_LANG_FAULT_ASK_NOT_TAKEN,
    VELO_LANG_FAULT_REPLY_NONE,
    VELO_LANG_FAULT_RECV_OWED,
    /* the run ended with tasks still parked and nothing able to
     * wake them — reported by the RUN's host (vm.c's velo_lang_vm_run,
     * cg_engine.c's velo_cg_run_task), never latched by a call site. */
    VELO_LANG_FAULT_DEADLOCK,
    /* the zero step of a runtime `range(a, b, step)`. */
    VELO_LANG_FAULT_RANGE_STEP_ZERO,
    /* a computed `Chan(n)` outside 1..2147483647 */
    VELO_LANG_FAULT_CHAN_CAPACITY,
    /* a runtime empty `old` in `s.replace(old,
     * new)` -- split()'s empty-separator rule. */
    VELO_LANG_FAULT_REPLACE_EMPTY_OLD,
    /* `s.index(sub)` / `s.rindex(sub)` with no match: Python's ValueError. */
    VELO_LANG_FAULT_SUBSTRING_NOT_FOUND,
    /* `s.ljust/rjust/center(width, fill)` with a fill that is not exactly one
     * character: Python's TypeError. */
    VELO_LANG_FAULT_FILL_NOT_ONE_CHAR,
    /* wordings both backends spelled as their own literals. A
     * bounded channel wait (recv, a request-channel recv) and a bounded ask()
     * that the enclosing Domain's deadline cut short. */
    VELO_LANG_FAULT_DEADLINE_RECV,
    VELO_LANG_FAULT_DEADLINE_REPLY,
    VELO_LANG_FAULT_SOCKET_POLL_FAILED,
    /* A `with Domain()` block whose spawned child failed, reported at the
     * block's join. */
    VELO_LANG_FAULT_SPAWNED_TASK_FAILED,
    /* socket faults native latched with no text, given the VM's
     * own wordings (native_io.c's nat_sock_* / nat_listen / nat_connect,
     * vm_ops_io.inc's SOCK_ACCEPT / SOCK_RECV). */
    VELO_LANG_FAULT_SOCK_ACCEPT_FAILED,
    VELO_LANG_FAULT_SOCK_RECV_FAILED,
    VELO_LANG_FAULT_SOCK_SEND_FAILED,
    VELO_LANG_FAULT_SOCK_PORT_FAILED,
    VELO_LANG_FAULT_SOCK_PEER_FAILED,
    VELO_LANG_FAULT_SOCK_HOST_TOO_LONG,
    /* a SEND blocked on a full channel (a plain send, or the
     * post half of an ask()) that the enclosing Domain's deadline cut short
     */
    VELO_LANG_FAULT_DEADLINE_SEND,
    /* `int(x)` / `round(x)` of a float that
     * no int64 holds -- NaN, +-inf, |x| >= 2^63 (velo_lang_f2i, float_ops.h).
     * Read by the VM's nat_int / nat_round and native's velo_cgf2i /
     * velo_cgfround; `math.floor` / `math.ceil` reach it through `int()`. */
    VELO_LANG_FAULT_FLOAT_TO_INT,
    /* the dead fall-through edge of a TOTAL `match`
     * (velo_ast_match_is_total) -- the VM's UNREACHABLE opcode and native's
     * velo_cgmatch_unreachable. A well-typed program never reaches it. */
    VELO_LANG_FAULT_MATCH_UNREACHABLE,
    /* a `for` over a Dict / Set whose collection gained or lost an entry
     * since the loop began (the key column's structural version, cgkeyed.h):
     * the VM's FOR_ITER keyed arms, native's velo_cgiter_same. */
    VELO_LANG_FAULT_DICT_CHANGED_SIZE,
    VELO_LANG_FAULT_SET_CHANGED_SIZE,
    /** A negative index on a shared List inside its transaction block: it
     *  would read the length, which a block does not (DEC-68-31); the
     *  checker refuses a constant one. */
    VELO_LANG_FAULT_TXN_NEGATIVE_INDEX,
    /** A call past the call-depth bound: the VM's frame budget, a native
     *  frame below its thread's stack floor (velo/stack_floor.h). */
    VELO_LANG_FAULT_CALL_DEPTH,
    /** `open(p, m, perm=n)` with a computed n outside 0..0o777. */
    VELO_LANG_FAULT_FILE_OPEN_BAD_PERM,
    /** `with Domain(session=s)` where `s` was closed (os.close_session). */
    VELO_LANG_FAULT_DOMAIN_SESSION_CLOSED,
    /** An op on a `served Dict` whose owner task has stopped (its minting
     *  task ended, or the run is tearing down): velo/lang/served.h. */
    VELO_LANG_FAULT_SERVED_STOPPED,
    /** A child its Domain's deadline cancelled, as its failed future reads
     *  (VELO_ERROR_DEADLINE; `await h ! TaskFault`'s text). */
    VELO_LANG_FAULT_DEADLINE_CANCELLED,
    /** A `sock_send` whose frame was not all sent by its deadline: the
     *  framed VELO_OP_SOCK_WRITE and native's write park. */
    VELO_LANG_FAULT_SOCK_SEND_TIMEOUT,
    /** A `select`'s `timeout` arm whose duration is negative or past
     *  2^32-1 ms: SELECT_ARM and native's select park. */
    VELO_LANG_FAULT_SELECT_TIMEOUT_RANGE
} velo_lang_fault_kind_t;

/** The wordings of a dynamic Array/Tensor shape the mint refuses. They bake in
 * the offending extent / the bound, so they are value-baking printf forms
 * (`%lld` takes `(long long)`): PER_AXIS takes
 *  `(max, got)`, TOTAL takes `(max)`. The VM (vm_ops_tensor.inc) and the
 *  native `velo_cgarray_new` both read them. */
#define VELO_LANG_FAULT_ARRAY_LEN_FMT                                          \
    "an Array's length must be between 0 and %lld, got %lld"
#define VELO_LANG_FAULT_TENSOR_TOTAL_FMT                                       \
    "a Tensor's total element count must not exceed %lld"

/** The wording of a method call on a None receiver: it bakes in the METHOD
 *  NAME (known statically at every native site, a runtime value in the VM), so
 *  it is a value-baking row (`%.*s` takes `(int)len, name`). The
 *  emitter concatenates it into its own format to bake the name into a C
 *  literal at compile time. */
#define VELO_LANG_FAULT_METHOD_ON_NONE_FMT                                     \
    "cannot call method '%.*s' on a None value"

/** VALUE-BAKING ROWS. A wording that bakes in a
 *  runtime value or a name is a `printf` format with a FIXED arity, and BOTH
 *  backends format through it: the VM with `snprintf`, native with
 *  `velo_cgmsgf`, or -- for a value the emitter knows (a builtin's or an
 *  `@extern` symbol's name) -- by formatting it at emit time into the
 *  literal it emits (concatenating the macro into the emitter's own format
 *  when the row holds no `"`/`\`).
 *
 *  They are STRING-LITERAL macros, not a `velo_lang_fault_fmt(kind)` lookup,
 *  on purpose: a literal format keeps the compiler's -Wformat check of the
 *  arity AND the argument types at every call site, which a format returned
 *  from a function would lose (the arity check §5 of
 *  docs/fault-convergence-design.md asked for, done by the compiler).
 *  `tools/faultmsg_census.sh` fails on a `_FMT` row only one backend reads.
 *
 *  Arity per row: RESHAPE_COUNT (long long source, long long requested);
 *  IO_TIMEOUT, WRITE_TIMEOUT and IO_MAX (int len, const char *builtin);
 *  DEADLINE_EXTERN_DISPATCH and DEADLINE_EXTERN_AWAIT (int len,
 *  const char *symbol). ARRAY_LEN, TENSOR_TOTAL and METHOD_ON_NONE (above)
 *  document theirs at their definitions. */
#define VELO_LANG_FAULT_RESHAPE_COUNT_FMT                                      \
    "reshape must preserve the element count: source %lld, requested %lld"
/* A socket or TLS call's bad `timeout=` (velo/lang/io_timeout.h). */
#define VELO_LANG_FAULT_IO_TIMEOUT_FMT                                         \
    "%.*s() timeout must be a duration of at most 2^32-1 ms, or None for no "  \
    "deadline"
#define VELO_LANG_FAULT_IO_MAX_FMT "%.*s() max must be positive"
/* recv(ch, timeout=d) with d < 0 or d > 2^32-1 (both backends). */
#define VELO_LANG_FAULT_RECV_TIMEOUT_TEXT                                      \
    "recv() timeout must be a duration of 0 to 2^32-1 ms"
/* ask(ch, v, timeout=d) with d < 0 or d > 2^32-1 (both backends). */
#define VELO_LANG_FAULT_ASK_TIMEOUT_TEXT                                       \
    "ask() timeout must be a duration of 0 to 2^32-1 ms"
/* read(f, n) with n <= 0 (both backends). */
#define VELO_LANG_FAULT_READ_MAX_TEXT "read() max must be positive"
/* An allocation a Domain's memory budget refused (`%s` = the budget's limit,
 * velo_lang_size_text). */
#define VELO_LANG_FAULT_MEMORY_BUDGET_FMT                                      \
    "the Domain's memory budget (%s) is spent"

/** Renders @p bytes into @p buf (at most @p cap bytes) in the largest unit
 *  that divides it exactly: `1 MB`, `1536 KB`, `100 B`. */
static inline void
velo_lang_size_text(int64_t bytes, char *buf, size_t cap)
{
    static const char *const units[] = {"TB", "GB", "MB", "KB"};
    for (int u = 0; u < 4; u++) {
        int shift = 40 - 10 * u;
        if (bytes > 0 && (bytes & (((int64_t)1 << shift) - 1)) == 0) {
            (void)snprintf(buf, cap, "%lld %s", (long long)(bytes >> shift),
                           units[u]);
            return;
        }
    }
    (void)snprintf(buf, cap, "%lld B", (long long)bytes);
}
#define VELO_LANG_FAULT_DEADLINE_EXTERN_DISPATCH_FMT                           \
    "the Domain's deadline expired before dispatching runtime=\"complex\" "    \
    "'@extern' '%.*s'"
#define VELO_LANG_FAULT_DEADLINE_EXTERN_AWAIT_FMT                              \
    "the Domain's deadline expired while awaiting runtime=\"complex\" "        \
    "'@extern' '%.*s' (the job cannot be cancelled and is abandoned)"
/* wordings native latched with NO text (the census's textless
 * class), given the VM's own. SOCK_CLOSED names the builtin called
 * (`%.*s`: sock_port, sock_peer, sock_shutdown_write, sock_write,
 * sock_write_bytes);
 * SOCK_PATH_TOO_LONG names listen/connect, SOCK_HOST_TOO_LONG the host form of
 * listen/listen_shared; SOCK_SEND_TOO_LONG bakes the
 * frame cap (`%d`, VELO_IPC_FRAME_MAX); EXTERN_NO_SCHEDULER bakes the
 * runtime kind and the `@extern` symbol (`%s`, `%s`) -- a runtime="noreturn"
 * or "complex" call with no free dedicated scheduler. The remedy (the flag
 * and the env var) leaves room for a long symbol inside the 159 bytes a
 * fault message holds. */
#define VELO_LANG_FAULT_SOCK_CLOSED_FMT "%.*s() requires an open Socket"
#define VELO_LANG_FAULT_SOCK_PATH_TOO_LONG_FMT "%.*s() path too long"
#define VELO_LANG_FAULT_SOCK_HOST_TOO_LONG_FMT "%.*s() host too long"
#define VELO_LANG_FAULT_SOCK_SEND_TOO_LONG_FMT                                 \
    "sock_send() message exceeds %d bytes"
#define VELO_LANG_FAULT_EXTERN_NO_SCHEDULER_FMT                                \
    "@extern: no dedicated scheduler is free for runtime=\"%s\" '%s' "         \
    "(--extern-schedulers / VELO_EXTERN_SCHEDULERS)"
/* an `@extern` call in a World, the C function not declared contained
 * (`%s` = the C symbol; DEC-TEST-36 (a)). Native bakes it into an emitted C
 * literal, so it stays free of `"` and `\`. */
#define VELO_LANG_FAULT_EXTERN_WORLD_FMT                                       \
    "@extern: '%s' is refused in a World (declare it contained=True to run "   \
    "it there)"
/* a STRIDED `Array[U8]` view handed to an `@extern` counted
 * buffer (`%s` = the C symbol). Was a literal on each backend; native bakes
 * it into an emitted C literal, so it must stay free of `"` and `\`. */
#define VELO_LANG_FAULT_EXTERN_STRIDED_BUF_FMT                                 \
    "@extern: '%s' takes a contiguous 'Array[%s]' buffer, and this view is "   \
    "strided"

/** The fixed wording for @p kind. Never NULL for a kind this enum names —
 *  an unlisted value is a programming error on the caller's part, not a
 *  reachable runtime state, so it falls back to a string that says so
 *  rather than NULL (which both backends' printers would otherwise have to
 *  special-case). */
static inline const char *
velo_lang_fault_text(velo_lang_fault_kind_t velo__k)
{
    switch (velo__k) {
    case VELO_LANG_FAULT_DIV_ZERO:
        return "division by zero";
    case VELO_LANG_FAULT_MOD_ZERO:
        return "modulo by zero";
    case VELO_LANG_FAULT_SHIFT_RANGE:
        return "shift amount out of range [0, 63]";
    case VELO_LANG_FAULT_POW_NEG_EXP:
        return "negative exponent needs a float base (e.g. 2.0 ** -1)";
    case VELO_LANG_FAULT_CHAR_SCALAR:
        return "char() needs a Unicode scalar value (0..0x10FFFF, not a "
               "surrogate)";
    case VELO_LANG_FAULT_NONE_FIELD_GET:
        return "field access on None";
    case VELO_LANG_FAULT_NONE_FIELD_SET:
        return "field assignment on None";
    case VELO_LANG_FAULT_INDEX_RANGE:
        return "index out of range";
    case VELO_LANG_FAULT_LIST_SETINDEX_RANGE:
        return "list index out of range";
    case VELO_LANG_FAULT_KEY_NOT_FOUND:
        return "key not found";
    case VELO_LANG_FAULT_LIST_POP_EMPTY:
        return "pop(): the list is empty";
    case VELO_LANG_FAULT_LIST_POP_RANGE:
        return "pop(): the index is out of range";
    case VELO_LANG_FAULT_LIST_INDEX_MISSING:
        return "index(): the element is not in the list";
    case VELO_LANG_FAULT_LIST_REMOVE_MISSING:
        return "remove(): the element is not in the list";
    case VELO_LANG_FAULT_SET_REMOVE_MISSING:
        return "remove(): the element is not in the set";
    case VELO_LANG_FAULT_SET_POP_EMPTY:
        return "pop(): the set is empty";
    case VELO_LANG_FAULT_DICT_POPITEM_EMPTY:
        return "popitem(): the dict is empty";
    case VELO_LANG_FAULT_ORD_SINGLE_CHAR:
        return "ord() expects a single-character string";
    case VELO_LANG_FAULT_CHR_BYTE_RANGE:
        return "chr() needs a byte value 0..255";
    case VELO_LANG_FAULT_CHARS_INVALID_UTF8:
        return "invalid UTF-8 in chars()";
    case VELO_LANG_FAULT_BYTES_FROM_LIST_RANGE:
        return "bytes() needs byte values 0..255";
    case VELO_LANG_FAULT_SPLIT_EMPTY_SEP:
        return "the separator must not be empty";
    case VELO_LANG_FAULT_FILE_READ_ERROR:
        return "read error";
    case VELO_LANG_FAULT_FILE_WRITE_ERROR:
        return "write error";
    case VELO_LANG_FAULT_PIPE_FULL_NO_PARK:
        return "a full pipe cannot be waited for here: this code cannot park";
    case VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK:
        return "write to a pipe whose reader has gone";
    case VELO_LANG_FAULT_PIPE_UNAVAILABLE:
        return "pipe(): no pipe could be created";
    case VELO_LANG_FAULT_STDIO_UNAVAILABLE:
        return "a standard stream could not be duplicated";
    case VELO_LANG_FAULT_STDIO_NOT_WRITABLE:
        return "set_stdout()/set_stderr(): the File is not open for writing";
    case VELO_LANG_FAULT_STDIO_NOT_READABLE:
        return "set_stdin(): the File is not open for reading";
    case VELO_LANG_FAULT_NOT_A_PIPE:
        return "pipe_writer(): not the reading end of a pipe";
    case VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR:
        return "print(file=) write error";
    case VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE:
        /* `print(..., file=f)` on a File opened for reading (stdin(), an
         * "r" open): checked BEFORE the write on both backends */
        return "print(file=): the File is not open for writing";
    case VELO_LANG_FAULT_FILE_WRITE_NOT_WRITABLE:
        /* `write(f, s)` on a File opened for reading: checked BEFORE the
         * write on both backends */
        return "write(): the File is not open for writing";
    case VELO_LANG_FAULT_FILE_OPEN_BAD_MODE:
        return "open() mode must be \"r\", \"w\", \"a\", \"x\", "
               "\"r+\", \"w+\", \"a+\" or \"x+\"";
    case VELO_LANG_FAULT_FILE_OPEN_BAD_PERM:
        return "open() perm must be within 0o0..0o777";
    case VELO_LANG_FAULT_DOMAIN_SESSION_CLOSED:
        return "Domain(session=) names a closed session";
    case VELO_LANG_FAULT_SERVED_STOPPED:
        return "served Dict: its owner task has stopped";
    case VELO_LANG_FAULT_DEADLINE_CANCELLED:
        return "the Domain's deadline expired";
    case VELO_LANG_FAULT_SOCK_SEND_TIMEOUT:
        return "sock_send() timed out: the peer stopped reading (timeout= "
               "sets the deadline, 30 s by default; timeout=None for none)";
    case VELO_LANG_FAULT_SELECT_TIMEOUT_RANGE:
        return "timeout requires a duration of 0..2^32-1 ms";
    case VELO_LANG_FAULT_SLICE_STEP_ZERO:
        return "slice step must not be zero";
    case VELO_LANG_FAULT_SLICE_RANGE:
        return "slice range out of bounds";
    case VELO_LANG_FAULT_TENSOR_SHAPE:
        return "tensor shapes disagree";
    case VELO_LANG_FAULT_TENSOR_EMPTY:
        return "max() or argmax() of an empty tensor";
    case VELO_LANG_FAULT_TENSOR_TOP_K_RANGE:
        return "top_k(): k must be between 0 and the tensor's length";
    case VELO_LANG_FAULT_TENSOR_TRAP_NAN:
        return "NaN stored into an Array element";
    case VELO_LANG_FAULT_TENSOR_TRAP_INF:
        return "Inf stored into an Array element";
    case VELO_LANG_FAULT_RESHAPE_NOT_CONTIGUOUS:
        return "reshape needs a contiguous source (a transposed view is not "
               "one)";
    case VELO_LANG_FAULT_CHAN_CLOSE_TWICE:
        return "close() on an already-closed channel";
    case VELO_LANG_FAULT_CHAN_SEND_CLOSED:
        return "send() on a closed channel";
    case VELO_LANG_FAULT_CHAN_RECV_CLOSED:
        return "recv() on a closed, drained channel";
    case VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE:
        return "Domain requires a deadline of 1..2^32-1 ms (Domain() or "
               "Domain(None) for none)";
    case VELO_LANG_FAULT_SLEEP_RANGE:
        return "sleep requires a duration of 0..2^32-1 ms";
    case VELO_LANG_FAULT_GEN_DEPTH:
        return "generator delegation nested too deep "
               "(max " VELO_LANG_FAULTMSG_STR(VELO_GEN_MAX_PULL_DEPTH) ")";
    case VELO_LANG_FAULT_OOM:
        return "out of memory";
    case VELO_LANG_FAULT_PORT_RANGE_LISTEN:
        return "listen() port must be 0..65535";
    case VELO_LANG_FAULT_PORT_RANGE_CONNECT:
        return "connect() port must be 1..65535";
    case VELO_LANG_FAULT_SPAWN_RESERVE_OOM:
        return "cannot spawn: out of memory tracking the Domain's children";
    case VELO_LANG_FAULT_SPAWN_REFUSED:
        return "cannot spawn: the scheduler refused the child (task "
               "registry full, or not on a scheduler thread)";
    case VELO_LANG_FAULT_AWAITED_TASK_FAILED:
        return "awaited task failed";
    case VELO_LANG_FAULT_EXTERN_VIEW_NONE_HANDLE:
        return "field read through a None '@extern' handle";
    case VELO_LANG_FAULT_ASK_CLOSED:
        return "ask() on a closed channel";
    case VELO_LANG_FAULT_ASK_UNANSWERED:
        return "ask(): the receiver ended without replying";
    case VELO_LANG_FAULT_ASK_NOT_TAKEN:
        return "ask(): the call was never taken (the channel was closed or "
               "its receiver ended)";
    case VELO_LANG_FAULT_REPLY_NONE:
        return "reply() with no call owed on this channel";
    case VELO_LANG_FAULT_RECV_OWED:
        return "recv() while a reply is owed on this channel";
    case VELO_LANG_FAULT_DEADLOCK:
        return "deadlock: every task is waiting and nothing can wake one";
    case VELO_LANG_FAULT_RANGE_STEP_ZERO:
        return "range() step must not be zero";
    case VELO_LANG_FAULT_CHAN_CAPACITY:
        return "a channel's capacity must be from 1 to 2147483647";
    case VELO_LANG_FAULT_REPLACE_EMPTY_OLD:
        return "replace(): the old string must not be empty";
    case VELO_LANG_FAULT_SUBSTRING_NOT_FOUND:
        return "substring not found";
    case VELO_LANG_FAULT_FILL_NOT_ONE_CHAR:
        return "the fill character must be exactly one character";
    case VELO_LANG_FAULT_DEADLINE_RECV:
        return "the Domain's deadline expired while waiting to receive";
    case VELO_LANG_FAULT_DEADLINE_REPLY:
        return "the Domain's deadline expired while waiting for a reply";
    case VELO_LANG_FAULT_SOCKET_POLL_FAILED:
        return "socket poll failed";
    case VELO_LANG_FAULT_SPAWNED_TASK_FAILED:
        return "a spawned task failed";
    case VELO_LANG_FAULT_SOCK_ACCEPT_FAILED:
        return "accept failed";
    case VELO_LANG_FAULT_SOCK_RECV_FAILED:
        return "sock_recv failed";
    case VELO_LANG_FAULT_SOCK_SEND_FAILED:
        return "sock_send() failed";
    case VELO_LANG_FAULT_SOCK_PORT_FAILED:
        return "sock_port() failed";
    case VELO_LANG_FAULT_SOCK_PEER_FAILED:
        return "sock_peer() failed";
    case VELO_LANG_FAULT_SOCK_HOST_TOO_LONG:
        return "connect() host too long";
    case VELO_LANG_FAULT_DEADLINE_SEND:
        return "the Domain's deadline expired while waiting to send";
    case VELO_LANG_FAULT_FLOAT_TO_INT:
        return "float does not fit an int (nan, inf or out of range)";
    case VELO_LANG_FAULT_MATCH_UNREACHABLE:
        return "internal: a total match reached its fall-through";
    case VELO_LANG_FAULT_DICT_CHANGED_SIZE:
        return "dictionary changed size during iteration";
    case VELO_LANG_FAULT_SET_CHANGED_SIZE:
        return "Set changed size during iteration";
    case VELO_LANG_FAULT_TXN_NEGATIVE_INDEX:
        return "a negative index on a shared List inside its transaction "
               "block (it reads the length); index from the start";
    case VELO_LANG_FAULT_CALL_DEPTH:
        return "call depth exceeded";
    default:
        return "runtime error";
    }
}

/* ---------------------------------------------------------------------------
 * A CHILD'S FAULT, CARRIED IN ITS FAILED FUTURE
 *
 * A spawned child that faults fails its future with a DETAIL beside the code:
 * its own position and message. An explicit `await` (or a `select` arm) that
 * observes the failure prints that child's own fault line FIRST, through the
 * one renderer, then raises its own `awaited task failed` (corollary 5 of the
 * position rule). Each backend carries its own position form (native a
 * fault-site index, the VM a path/line/col), but the MESSAGE is cut by this
 * ONE rule at this ONE capacity on both, so a long formatted message reads
 * the same in either child line. A PLAIN call of a task native
 * classifies as async (codegen_classify.c's task_is_async_eff) is a child
 * future natively too, so its fault line is cut by the same rule; the VM
 * stands in for that classification with the shared waits analysis in its
 * NATIVE mode (waits.h; velo_chunk_t.native_waits) and cuts at the same bound
 * (vm.c's done:).
 * ------------------------------------------------------------------------- */

/** Room for a carried FORMATTED message's bytes, NUL included. Both carried
 *  details (cgrt.h's `velo_cg_fault_detail_t`, vm.c's child detail) size
 *  their text by it and assert they still fit a future's inline payload
 *  beside the position and the spawn site (task name + spawn line). */
#define VELO_LANG_FAULT_CARRY_TEXT_MAX 104

/** What a longer message ends with once cut to fit -- visible, so a
 *  truncated report never passes for the whole text: U+2026 HORIZONTAL
 *  ELLIPSIS, spelled as its UTF-8 bytes. */
#define VELO_LANG_FAULT_CARRY_MARK "\xe2\x80\xa6"

/** Copy @p msg into @p dst (@p cap bytes, at least the mark's size), cutting
 *  it to fit with `VELO_LANG_FAULT_CARRY_MARK` when it does not -- the cut
 *  backs off to a UTF-8 boundary so the carried text stays valid UTF-8. */
static inline void
velo_lang_fault_text_cut(char *dst, size_t cap, const char *msg)
{
    size_t n = strlen(msg);
    if (n < cap) {
        memcpy(dst, msg, n + 1);
        return;
    }
    size_t keep = cap - sizeof VELO_LANG_FAULT_CARRY_MARK;
    while (keep > 0 && ((unsigned char)msg[keep] & 0xC0u) == 0x80u) {
        keep--;
    }
    memcpy(dst, msg, keep);
    memcpy(dst + keep, VELO_LANG_FAULT_CARRY_MARK,
           sizeof VELO_LANG_FAULT_CARRY_MARK);
}

/** The length of the task name @p name (@p len bytes) as the programmer wrote
 *  it: a generic task's clone is named `boxed___G___float`, so the name is
 *  cut at its first mangle joint (`___`). */
static inline size_t
velo_lang_fault_task_name_len(const char *name, size_t len)
{
    for (size_t i = 0; i + 3 <= len; i++) {
        if (name[i] == '_' && name[i + 1] == '_' && name[i + 2] == '_') {
            return i;
        }
    }
    return len;
}

/** A child's fault as a value, the five fields of the language's fault
 *  struct, read out of a failed future by each backend's own
 *  reader (cgrt.h velo_cgfault_task_read and the VM's twin) through
 *  velo_lang_task_fault_fill, so neither backend spells the mapping. */
typedef struct velo_lang_task_fault {
    const char *task; /**< Borrowed, static or program lifetime; "" = none. */
    size_t task_len;  /**< Cut at the first mangle joint. */
    int code;         /**< The error code the future failed with. */
    uint32_t line;    /**< Where the child's fault is blamed; 0 = none. */
    uint32_t spawn_line;                       /**< 0 = none recorded. */
    char text[VELO_LANG_FAULT_CARRY_TEXT_MAX]; /**< The carried text, cut. */
} velo_lang_task_fault_t;

/** The text of a failed future that carries no detail (a refused spawn, a
 *  producer that is not a velo task): the explicit await's own wording. */
#define VELO_LANG_TASK_FAULT_NO_DETAIL "awaited task failed"

/** Fill @p out from one carried detail: @p task (@p task_len bytes, NULL =
 *  the future carried no detail), the fault @p line, the @p spawn_line and
 *  the carried @p text (NULL = none; cut to the carried bound). */
static inline void
velo_lang_task_fault_fill(velo_lang_task_fault_t *out, int code,
                          const char *task, size_t task_len, uint32_t line,
                          uint32_t spawn_line, const char *text)
{
    out->code = code;
    if (task == NULL) {
        out->task = "";
        out->task_len = 0;
        out->line = 0;
        out->spawn_line = 0;
        velo_lang_fault_text_cut(out->text, sizeof out->text,
                                 VELO_LANG_TASK_FAULT_NO_DETAIL);
        return;
    }
    out->task = task;
    out->task_len = velo_lang_fault_task_name_len(task, task_len);
    out->line = line;
    out->spawn_line = spawn_line;
    velo_lang_fault_text_cut(out->text, sizeof out->text,
                             text != NULL ? text : "");
}

/** Does `await h ! TaskFault` observe a future failed with @p code as a
 *  value? Every failure but a BROKEN future (a child cancelled for no stated
 *  reason is not a fault) and `exit()` (a process-wide stop): those raise as
 *  a plain await does. A child its Domain's deadline cancelled fails its
 *  future with VELO_ERROR_DEADLINE instead, so it reads as a value. The one
 *  rule both backends' view arms read. */
static inline bool
velo_lang_task_fault_observable(int code)
{
    return code != VELO_ERROR_FUTURE_BROKEN && code != VELO_ERROR_LANG_EXIT;
}

/** The code a sync call CUT by its block's deadline faults its caller with:
 *  the deadline's own, as an explicit await of a child that deadline
 *  cancelled raises, so the caller's fault reads as a value to an
 *  `await h ! TaskFault` above it. The VM's relabel raises it, native maps
 *  the cut's future to it (cgrt.h velo_cgfuture_sync_call_code). */
#define VELO_LANG_SYNC_CALL_CUT_CODE VELO_ERROR_DEADLINE

/* ---------------------------------------------------------------------------
 * WHICH CHILD FAILED, AT THE JOIN
 *
 * A Domain's join names its cause, not only `a spawned task failed`. The FIRST
 * child to fail (arrival order of the terminal credits, DEC-447-6 (a)) attaches
 * a one-line NOTE to its completion record (velo_task_set_fail_note) -- its
 * task name, the line it was spawned at, and its own fault text cut by the
 * carried rule above -- and the join appends it to the base wording. Both
 * backends build the two strings through these two helpers, so the text, the
 * cuts and the bound are one copy.
 * ------------------------------------------------------------------------- */

/** Room for a child note, NUL included: the base wording `a spawned task
 *  failed: ` (23 bytes) plus a note must still fit the 160-byte fault message
 *  both backends keep (VELO_LANG_EVAL_ERROR_MAX), so the note is cut at 136. */
#define VELO_LANG_FAULT_NOTE_MAX 137

_Static_assert(VELO_LANG_FAULT_NOTE_MAX - 1 + sizeof "a spawned task failed: " -
                       1 ==
                   159,
               "the join text must fit the 160-byte fault message");

/** Build the NOTE of a failing child into @p dst (@p cap bytes, at least
 *  VELO_LANG_FAULT_NOTE_MAX): `<name> (spawned at line <n>): <its fault
 *  text>`. The fault text is first cut to the carried-text bound (the same
 *  bytes its failed future carries, so an `await` line and the join read
 *  the child's own words alike), then the whole note to @p cap. */
static inline void
velo_lang_fault_child_note(char *dst, size_t cap, const char *name,
                           size_t name_len, uint32_t line, const char *msg)
{
    char carried[VELO_LANG_FAULT_CARRY_TEXT_MAX];
    velo_lang_fault_text_cut(carried, sizeof carried, msg);
    name_len = velo_lang_fault_task_name_len(name, name_len);
    char full[VELO_LANG_FAULT_NOTE_MAX + VELO_LANG_FAULT_CARRY_TEXT_MAX + 64];
    (void)snprintf(full, sizeof full, "%.*s (spawned at line %u): %s",
                   (int)name_len, name, (unsigned)line, carried);
    velo_lang_fault_text_cut(dst, cap, full);
}

/** Build the join's fault text into @p dst (@p cap bytes): @p base (the
 *  `a spawned task failed` wording), then `: <note>` when the first failing
 *  child left a note, the whole cut to @p cap. */
static inline void
velo_lang_fault_join_text(char *dst, size_t cap, const char *base,
                          const char *note)
{
    if (note == NULL || note[0] == '\0') {
        velo_lang_fault_text_cut(dst, cap, base);
        return;
    }
    char full[VELO_LANG_FAULT_NOTE_MAX + 64];
    (void)snprintf(full, sizeof full, "%s: %s", base, note);
    velo_lang_fault_text_cut(dst, cap, full);
}

/* A fault that is, or that a joined child's report carries, a write to a pipe
 * whose reader has gone. The run ends as SIGPIPE would have ended it, quietly:
 * both drivers read the status from here. NULL-safe. */
static inline bool
velo_lang_fault_is_broken_pipe(const char *velo__msg)
{
    return velo__msg != NULL &&
           strstr(velo__msg, velo_lang_fault_text(
                                 VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK)) != NULL;
}

#endif /* VELO_LANG_FAULTMSG_H */
