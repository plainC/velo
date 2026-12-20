/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file csprng.h
 * @brief OS cryptographically-secure entropy source for the `secrets` stdlib
 *        module and the vendored libsodium.
 *
 * Bytes straight from the operating system's CSPRNG (`getrandom`, falling
 * back to `/dev/urandom`, on Linux; `arc4random_buf` on macOS; `rand_s` on
 * Windows), and 64 bits of them as one int.
 * The `secrets` domain.velo module binds it through a builtin-registry
 * `@native` row and builds `randbits`/`randbelow`/`randint`/`random` on top.
 * Unlike the `random` module's SplitMix64
 * (reproducible, parity-testable), this is non-deterministic and
 * security-bearing, so it can only be PROPERTY-tested (draws stay in range) —
 * never parity-tested.
 */
#ifndef VELO_CSPRNG_H
#define VELO_CSPRNG_H

#include <stddef.h>
#include <stdint.h>

/**
 * @brief 64 cryptographically-secure random bits from the OS, as an int64 bit
 *        pattern (the whole 64-bit range, so a high-bit-set draw reads
 * negative).
 *
 * ABORTS the process if the OS cannot supply entropy: a CSPRNG must fail loudly
 * rather than return predictable bits. In practice unreachable — `getrandom`
 * and
 * `/dev/urandom` do not both fail on a functioning system.
 *
 * This is a BLOCKING OS call. Post-boot the kernel pool is initialized and the
 * call returns immediately, but on a freshly-booted system before the pool is
 * seeded it can block — and, invoked from a cooperative task, would stall that
 * scheduler's OS thread. Acceptable for the security-bearing `secrets` module
 * (correctness over never-block); the reproducible `random` module needs no OS
 * call at all.
 */
int64_t velo_os_random_u64(void);

/**
 * @brief Fill @p buf with @p n cryptographically-secure random bytes from the
 *        OS: the one source velo_os_random_u64 also draws through.
 *
 * Every key and nonce libsodium makes in velo comes from here: the vendored
 * library's randombytes is pointed at it (docs/sodium-design.md section 6,
 * DEC-SODIUM-11). ABORTS if the OS cannot supply entropy and BLOCKS where
 * velo_os_random_u64 does. @p n may be 0.
 */
void velo_os_random_bytes(void *buf, size_t n);

#endif /* VELO_CSPRNG_H */
