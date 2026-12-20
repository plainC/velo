/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tzlang.h
 * @brief The `datetime` stdlib module's named-zone natives at velo's boundary
 *        types.
 *
 * The lookup is velo/tz.h's, which takes NUL-terminated zone names. A velo
 * `str` is a span, not NUL-terminated, so each function here copies its span
 * to a C string first (a zone with an embedded NUL ends there). The `_bytes`
 * forms are what the VM's registry rows call; the `velo_cgstr` forms are what
 * the emitted C calls, so both backends run one C core.
 */
#ifndef VELO_LANG_TZLANG_H
#define VELO_LANG_TZLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: the result string's arena */

struct velo_cgstr;

/** @brief The UTC offset in seconds of zone @p zone (@p len bytes) at
 *  @p utc_seconds, or VELO_TZ_UNKNOWN (also when a copy runs out of memory).
 */
int64_t velo_tzlang_offset_bytes(const char *zone, size_t len,
                                 int64_t utc_seconds);

/** @brief The abbreviation of zone @p zone (@p len bytes) at @p utc_seconds,
 *  "" when unknown (also when a copy runs out of memory). The string is
 *  velo_tz_abbr's per-thread buffer, valid until the next lookup on this
 *  thread; the caller copies it. */
const char *velo_tzlang_abbr_bytes(const char *zone, size_t len,
                                   int64_t utc_seconds);

/** @brief `datetime._tz_offset`: see @ref velo_tzlang_offset_bytes. */
int64_t velo_tzlang_offset(struct velo_cgstr *zone, int64_t utc_seconds);

/** @brief `datetime._tz_abbr`: see @ref velo_tzlang_abbr_bytes, minted in
 *  @p velo__arena. */
struct velo_cgstr *velo_tzlang_abbr(velo_arena_t *velo__arena,
                                    struct velo_cgstr *zone,
                                    int64_t utc_seconds);

#endif /* VELO_LANG_TZLANG_H */
