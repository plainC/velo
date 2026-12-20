/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumcore.h
 * @brief The vendored libsodium, made ready once (docs/sodium-design.md
 *        sections 2 and 7).
 *
 * The library is src/velo/lib/sodium/ (libsodium 1.0.22, every symbol
 * `velo_sodium_*`). A velo file calling it includes
 * velo/lib/sodium/velo_sodium_config.h and velo_sodium_prefix.h before
 * libsodium's own headers, and calls velo_sodium_core_init before its first
 * libsodium call.
 */
#ifndef VELO_SODIUMCORE_H
#define VELO_SODIUMCORE_H

/**
 * @brief Make libsodium ready: point its randombytes at the OS source
 *        (velo_os_random_bytes, DEC-SODIUM-11), then sodium_init (CPU
 *        dispatch). Idempotent and thread-safe; the work runs once, and a
 *        caller racing the first one waits for it.
 *
 * @return 0 when libsodium is ready, -1 when sodium_init failed (every later
 *         call answers -1 again).
 */
int velo_sodium_core_init(void);

#endif /* VELO_SODIUMCORE_H */
