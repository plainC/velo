/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file mathkit_host.h
 * @brief The C symbols mathkit.velo reaches through `@extern` — hooks the
 *        HOST (test_lang_emit_lib.c) implements so that a velo body can call
 *        back into C, which is the only way an exported function can be
 *        RE-ENTERED, and the only way to observe what a body holds MID-CALL.
 *        The test's implementations call mathkit_add / mathkit_fini from
 *        inside and record that the library refused them (cgexport.h, rule
 *        5), and overwrite an input buffer to prove the body held a copy
 *        (rule 1).
 *
 * Included by the GENERATED unit (the `@extern[header=...]` attribute makes
 * it `#include` this file), which is why it lives beside the fixture and why
 * tests/integration/CMakeLists.txt adds this directory to the library
 * target's include path.
 */
#ifndef MATHKIT_HOST_H
#define MATHKIT_HOST_H

#include <stdint.h>

/** Called by mathkit's `reenter(n)`; answers whatever the host decides. */
int64_t mathkit_host_poke(int64_t n);

/** Called by `reenter_fini(n)`; the test's implementation calls mathkit_fini
 *  from inside, which the library must refuse (rule 5). */
int64_t mathkit_host_fini_poke(int64_t n);

/** Called by `snap(s)` BEFORE it returns s; the test's implementation
 *  overwrites the buffer it passed as `s`, so only a deep-copied `s` survives
 *  (rule 1's teeth). */
int64_t mathkit_host_scribble(int64_t n);

#endif /* MATHKIT_HOST_H */
