/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file profile.h
 * @brief THE RUN PROFILE: one named set of denial-of-service defaults,
 *        `hardened`, `default` or `trusted`, chosen once per process before
 *        anything runs (`velo --profile=`, VELO_PROFILE, an emitted program's
 *        baked `--profile`; docs/profile-design.md).
 *
 * A profile moves only what a call gets when it does not say; an explicit
 * argument always wins. It also names a hash level (velo/hashkey.h), which
 * `--hash` and VELO_HASH override. VELO_PROFILE is read by velo_hash_init,
 * with VELO_HASH, before anything hashes.
 *
 * The state is a plain global written only before any scheduler thread
 * starts and read without a lock; this header is compiled into emitted C, so
 * it uses no `_Atomic` (velo/hashkey.h has the same rule).
 */
#ifndef VELO_PROFILE_H
#define VELO_PROFILE_H

#include <stdbool.h>

#include "velo/hashkey.h" /* velo_hash_level_t */

/** A run profile. `default` is the behaviour of a run that names none. */
typedef enum velo_profile {
    VELO_PROFILE_DEFAULT = 0,  /**< the defaults of docs/hardening.md */
    VELO_PROFILE_HARDENED = 1, /**< tighter time and count bounds */
    VELO_PROFILE_TRUSTED = 2,  /**< no bound whose only job is defence */
} velo_profile_t;

/**
 * @brief Parse a profile word: `hardened`, `default` or `trusted`.
 * @return false (and @p out untouched) for anything else.
 */
bool velo_profile_parse(const char *text, velo_profile_t *out);

/** The word that names @p profile (velo_profile_parse's inverse). */
const char *velo_profile_name(velo_profile_t profile);

/** The hash level @p profile names: `container`, `process` or `fast`. */
velo_hash_level_t velo_profile_hash_level(velo_profile_t profile);

/** The profile in force (`sys.profile()`). */
velo_profile_t velo_profile_current(void);

/**
 * @brief Set the profile (`velo --profile=`, an embedder), and its hash
 *        level unless VELO_HASH names one. Call before anything hashes; a
 *        later `--hash` still overrides the level.
 */
void velo_profile_set(velo_profile_t profile);

/**
 * @brief An emitted program's baked profile (`velo --emit-exe --profile=`):
 *        set (velo_profile_set) unless VELO_PROFILE names a profile, which
 *        then stays in force. Call before anything hashes, and before the
 *        baked hash level, which wins over the profile's.
 */
void velo_profile_set_build(velo_profile_t profile);

/**
 * @brief velo_hash_init's read of VELO_PROFILE: set the profile it names
 *        (`default` when unset; a malformed value is reported on stderr and
 *        ignored). The hash level is velo_hash_init's to set.
 */
void velo_profile_read_env(void);

#endif /* VELO_PROFILE_H */
