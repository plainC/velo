/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file syslang.h
 * @brief The `sys` stdlib module's string natives at velo's boundary types.
 *
 * The program's arguments and environment are velo/os_env.h's, which take
 * NUL-terminated strings. A velo `str` is a span, not NUL-terminated, so each
 * function here copies its span to a C string first (a string with an
 * embedded NUL ends there, as it does for any C string). The `_bytes` forms
 * are what the VM's registry rows call; the `velo_cgstr` forms are what the
 * emitted C calls, so both backends run one C core.
 */
#ifndef VELO_LANG_SYSLANG_H
#define VELO_LANG_SYSLANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: the result string's arena */

struct velo_cgstr;

/** @brief Does library @p spec (@p len bytes) open in this process? False
 *  too when a copy runs out of memory. */
bool velo_syslang_has_library_bytes(const char *spec, size_t len);

/** @brief `sys._argv`: argument @p i, "" when out of range, minted in
 *  @p velo__arena. */
struct velo_cgstr *velo_syslang_argv(velo_arena_t *velo__arena, int64_t i);

/** @brief `sys._has_library`: see @ref velo_syslang_has_library_bytes. */
bool velo_syslang_has_library(struct velo_cgstr *spec);

/** @brief `sys._profile`: the run profile's word (velo/profile.h), minted in
 *  @p velo__arena. */
struct velo_cgstr *velo_syslang_profile(velo_arena_t *velo__arena);

#endif /* VELO_LANG_SYSLANG_H */
