/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file ipc_internal.h
 * @brief ipc.c's address-text formatter, behind @ref velo_ipc_peer_addr,
 *        exposed so a test can hold its every shape without a live socket.
 *        Private to src/velo/core/ and its tests.
 */
#ifndef VELO_CORE_IPC_INTERNAL_H
#define VELO_CORE_IPC_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

/**
 * @brief The text of the IP address @p addr (network order) into @p buf:
 * dotted quad for 4 bytes; for 16, RFC 5952 (lower-case hex, no leading
 * zeros, the longest run of two or more zero groups, the first on a tie,
 * written "::"), and an IPv4-mapped address as IPv4.
 * @param len 4 or 16.
 * @return The text's length; -1 for another @p len or when @p cap is too
 * small (@ref VELO_IPC_ADDR_TEXT_MAX always suffices).
 */
int velo_ipc_format_ip(const uint8_t *addr, size_t len, char *buf, size_t cap);

#endif /* VELO_CORE_IPC_INTERNAL_H */
