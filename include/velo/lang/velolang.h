/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file velolang.h
 * @brief The `velo.core` stdlib module's natives at velo's own boundary types.
 *
 * The `velo.core` module's older rows (the DEFERRED gate, the numerical guard)
 * name their C function DIRECTLY — `velo/scheduler.h`, `velo/lang/trap.h` —
 * because a bool in and a bool out is the same type on both sides of the
 * boundary and needs no shim. This file exists for the rows where it is NOT: a
 * `str`, whose two backends hold two different representations.
 *
 * TWO REPRESENTATIONS, ONE OBJECT — the arrangement `pathlang.h` records for
 * its `str` ARGUMENTS, here for a `str` RETURN. The VM holds a
 * `struct velo_lang_string *` minted in its own pool; the emitted C holds a
 * `velo_cgstr *`. One symbol cannot return both, so the registry row's `cname`
 * names @ref velo_velolang_version (the C backend's form) while the VM's `fn`
 * copies the bytes @ref velo_velolang_version_bytes hands it into its pool.
 * BOTH READ THE SAME OBJECT, so the two backends cannot report different
 * versions — the shared-C-core posture the `bits` module records, which is
 * also why a parity case cannot catch a wrong answer here and the pin is an
 * absolute expectation instead.
 *
 * THE VERSION HAS EXACTLY ONE SOURCE: `VELO_VERSION` in `velo/config.h`,
 * spelled once, in velolang.c. That is the same macro the shell's C `version`
 * body printed before it was retired (shell-rewrite slice 2), which is what
 * makes the port a re-spelling rather than a second definition of the
 * runtime's version.
 *
 * `velo_cgstr` is only ever a POINTER in this header, so a forward declaration
 * suffices — including `cgobj.h` would drag the arena-backed codegen runtime
 * into every consumer, and native.c (which calls the bytes form) needs none of
 * it. `velo/arena.h` IS included even though the arena below is only a POINTER,
 * and the reason is the SPELLING rather than completeness: the signature names
 * the TYPEDEF `velo_arena_t`, as every other consumer in the tree does, and a
 * tag-only forward declaration would only let it say `struct velo_arena *`.
 * IWYU over a spelling divergence; do not "simplify" it away.
 */
#ifndef VELO_LANG_VELOLANG_H
#define VELO_LANG_VELOLANG_H

#include <stddef.h>

#include "velo/arena.h" /* velo_arena_t: the str-return convention's argument */

struct velo_cgstr;

/**
 * @brief The runtime version string, as the C backend's `str`.
 *
 * The emitted C calls this directly (the registry row's `cname`).
 *
 * THE ARENA IS THE CONVENTION, NOT THIS ROW'S NEED. Every `VELO_NAT_RET_STR`
 * row's `cname` takes `velo_arena_t *` first (D2 slice 3 — `codegen.c`'s call
 * emitter pushes `velo__arena` for exactly that return kind), because a row
 * that MINTS a string has nowhere else to put it: a static or a per-thread
 * buffer would alias differently from the VM's pooled copy, which is the
 * backend-divergence class this project pays most for. ONE rule rather than a
 * per-row opt-in column, so there is no second axis for the emitter and the
 * prototype to drift on — and if they ever did, the generated C would not
 * compile, which is the loud direction.
 *
 * This particular answer needs no allocation: it is a compile-time constant, so
 * the returned object is STATIC and immutable and @p velo__arena is ignored.
 * Returning a pointer to a static `velo_cgstr` is the same shape
 * `velo_cgstr_lit` already uses for `velo_cg_oom_str`.
 */
struct velo_cgstr *velo_velolang_version(velo_arena_t *velo__arena);

/**
 * @brief The same version string's bytes and length, for the VM.
 *
 * Not NUL-termination-dependent: @p len is the exact byte count, so the VM
 * copies into its string pool without a `strlen`. @p len must not be NULL.
 */
const char *velo_velolang_version_bytes(size_t *len);

#endif /* VELO_LANG_VELOLANG_H */
