/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file io_timeout.h
 * @brief What a socket or TLS call's `timeout=` means: the ONE reading of it,
 *        shared by `sock_read` / `sock_read_bytes`, `sock_write` /
 *        `sock_write_bytes`, `sock_send`, `accept`, `connect`, `read_tls` /
 *        `read_tls_bytes`, `write_tls` / `write_tls_bytes`,
 *        `handshake_tls` and a timed `recv(ch, timeout=)` on both backends
 *        (the VM's SOCK_*, TLS_STEP and CHAN_RECV_TIMED opcodes, the
 *        emitted parks).
 *
 * The keyword is a duration in ms (0 to 2^32-1), an `int | None`, or `None`.
 * `None` arms no deadline (UINT64_MAX, which no clock reaches); 0 POLLS: the
 * deadline is the call's own start, so the call does what it can now and
 * never parks; an absent keyword is the family's default (none for a read or
 * accept; VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS for a connect and
 * VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS for a write, both native.h). Anything
 * else faults before the descriptor is used, with
 * VELO_LANG_FAULT_IO_TIMEOUT_FMT (faultmsg.h; VELO_LANG_FAULT_SOCK_SEND_TIMEOUT
 * spells the same rule).
 *
 * The operand is one int64: a None travels as VELO_LANG_TIMEOUT_NONE, and is
 * read as None ONLY where the call's static type said the value may be None
 * (velo_lang_timeout_is_none's @p may_be_none), so a plain int never is.
 */
#ifndef VELO_LANG_IO_TIMEOUT_H
#define VELO_LANG_IO_TIMEOUT_H

#include <stdbool.h>
#include <stdint.h>

/** The timeout operand that stands for `None`. */
#define VELO_LANG_TIMEOUT_NONE INT64_MIN

/** The operand of an `int | None` timeout: VELO_LANG_TIMEOUT_NONE when it
 *  is None (@p present false), else @p value, a negative one as -1 so it
 *  still faults and never reads as None. */
static inline int64_t
velo_lang_timeout_of_optional(bool present, int64_t value)
{
    if (!present) {
        return VELO_LANG_TIMEOUT_NONE;
    }
    return value < 0 ? -1 : value;
}

/** Whether operand @p timeout_ms is `None`: only when the call's timeout
 *  @p may_be_none (an `int | None` or the literal None). */
static inline bool
velo_lang_timeout_is_none(bool may_be_none, int64_t timeout_ms)
{
    return may_be_none && timeout_ms == VELO_LANG_TIMEOUT_NONE;
}

/** Whether @p timeout_ms, not None, is a timeout the call accepts (else it
 *  faults before the descriptor is used). */
static inline bool
velo_lang_timeout_ok(int64_t timeout_ms)
{
    return timeout_ms >= 0 && timeout_ms <= (int64_t)UINT32_MAX;
}

/** The absolute deadline (ns) a call armed at @p now_ns runs under:
 *  UINT64_MAX for None (@p none), else @p now_ns plus @p timeout_ms, which
 *  passed velo_lang_timeout_ok (0 = the start itself: a poll). Never 0,
 *  which every park reads as "not armed". */
static inline uint64_t
velo_lang_timeout_deadline_ns(bool none, int64_t timeout_ms, uint64_t now_ns)
{
    if (none) {
        return UINT64_MAX;
    }
    uint64_t d = now_ns + (uint64_t)timeout_ms * 1000000ULL;
    return d != 0 ? d : 1;
}

#endif /* VELO_LANG_IO_TIMEOUT_H */
