/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file simlang.h
 * @brief The `sim` module's C side (docs/testing-dream.md 5): Worlds as ids
 *        a velo `sim.World` holds, their journals read as scalars, and the
 *        `@extern` refusal both backends ask before a call.
 *
 * A World (velo/world.h) is named by an id into one process registry, as an
 * `os.Session` is (velo/lang/oslang.h): the slot holds the value's
 * reference, which @ref velo_simlang_world_discard drops. The journal
 * crosses into velo one field at a time (`_effect_kind(id, i)`, ...), so no
 * row answers a boxed list. Both backends call these: the VM through the
 * `sim` rows (native_sim.c), emitted C directly. Any thread.
 */
#ifndef VELO_LANG_SIMLANG_H
#define VELO_LANG_SIMLANG_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a result string's arena */

struct velo_cgstr;

/** `sim._world_new`: a new World over a session on the current session's
 *  cwd. Its id (> 0), or a negated velo_error_code_t. */
int64_t velo_simlang_world_new(void);

/** `sim._world_session`: a new `os` registry id for World @p id's session
 *  (close it with os.close_session); a negated code when @p id names no
 *  World. */
int64_t velo_simlang_world_session(int64_t id);

/** `sim._world_discard`: forgets World @p id's journal and overlay and drops
 *  the registry's hold. A task still bound to its session stays in the
 *  World, its writes refused, and journals nothing more. A second discard
 *  does nothing. */
void velo_simlang_world_discard(int64_t id);

/** `sim._effect_count`: the length of World @p id's journal (0 for an id
 *  that names none). */
int64_t velo_simlang_effect_count(int64_t id);

/** `sim._effect_kind`: entry @p i's kind (velo_world_kind_t), -1 past the
 *  end. */
int64_t velo_simlang_effect_kind(int64_t id, int64_t i);

/** Entry @p i's capability name ("" but for a refusal), malloc'd; NULL past
 *  the end or on OOM. For the VM's row. */
char *velo_simlang_effect_what_text(int64_t id, int64_t i);

/** Entry @p i's path or refused effect, malloc'd; NULL past the end or on
 *  OOM. For the VM's row. */
char *velo_simlang_effect_path_text(int64_t id, int64_t i);

/** Entry @p i's destination (a rename's), malloc'd; NULL past the end or
 *  on OOM. For the VM's row. */
char *velo_simlang_effect_to_text(int64_t id, int64_t i);

/** `sim._effect_size`: entry @p i's size (a file write's, as the World sees
 *  the file now), 0 otherwise or past the end. */
int64_t velo_simlang_effect_size(int64_t id, int64_t i);

/** `sim._effect_to`: as @ref velo_simlang_effect_to_text, in
 *  @p velo__arena ("" past the end). */
struct velo_cgstr *velo_simlang_effect_to(velo_arena_t *velo__arena, int64_t id,
                                          int64_t i);

/** `sim._effect_what`: as @ref velo_simlang_effect_what_text, in
 *  @p velo__arena ("" past the end). */
struct velo_cgstr *velo_simlang_effect_what(velo_arena_t *velo__arena,
                                            int64_t id, int64_t i);

/** `sim._effect_path`: as @ref velo_simlang_effect_path_text, in
 *  @p velo__arena ("" past the end). */
struct velo_cgstr *velo_simlang_effect_path(velo_arena_t *velo__arena,
                                            int64_t id, int64_t i);

/**
 * @brief Whether a call to the `@extern` C function @p symbol must be
 *        refused: true in a World (journaled as REFUSED "extern" @p symbol),
 *        false outside one, at the cost of one relaxed load.
 *
 * Asked before every call to an `@extern` not declared `contained=True`,
 * by the VM's EXTERN_CALL and by the emitted C, which then fault the
 * caller with VELO_LANG_FAULT_EXTERN_WORLD_FMT (DEC-TEST-36 (a)).
 */
bool velo_lang_extern_world_refused(const char *symbol);

#endif /* VELO_LANG_SIMLANG_H */
