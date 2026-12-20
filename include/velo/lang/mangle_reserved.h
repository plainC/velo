/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file mangle_reserved.h
 * @brief The two spellings no source identifier may hold: the minting joint
 *        and the runtime's prefix (the families built from them: mangle.h).
 *
 * Runtime side, so the line lexer (lexer_line.h) refuses exactly what the
 * compiler's lexer refuses.
 */
#ifndef VELO_LANG_MANGLE_RESERVED_H
#define VELO_LANG_MANGLE_RESERVED_H

#include <stdbool.h>
#include <stdint.h>

/** The RESERVED run: what the lexer refuses inside a source identifier, and
 * what every family's joint in mangle.h is BUILT from. */
#define VELO_MANGLE_SEP "___"
/** Bytes in VELO_MANGLE_SEP. Derived, so the two cannot disagree. */
#define VELO_MANGLE_SEP_LEN (sizeof(VELO_MANGLE_SEP) - 1)

/* The RUNTIME's C namespace, reserved as a prefix (`velo__t`, `velo__result`).
 *
 * READ THE SCOPE — this is NOT VELO_MANGLE_SEP's equal, and sitting next to it
 * should not suggest otherwise. It owns the RESERVATION ONLY (what the lexer
 * refuses), not the emitted names: codegen spells `velo__` itself at ~580 sites
 * and the emitted-C runtime headers at ~1200 more, couplings that run through
 * macros in public headers. Change this constant and the lexer's rule moves
 * ALONE: `velo__t: int = 5` would then type-check, print 5 on the VM, and emit
 * C that redeclares the task pointer — exactly the divergence class the
 * reservation exists to prevent.
 *
 * That asymmetry is deliberate: reserving the prefix was the cheap half of the
 * trade and the honest one (the names are already the runtime's by convention,
 * and renaming them is not worth it). The joint is genuinely owned here. The
 * prefix is a reservation that happens to live beside it. */
#define VELO_MANGLE_RUNTIME_PREFIX "velo__"
/** Bytes in VELO_MANGLE_RUNTIME_PREFIX. */
#define VELO_MANGLE_RUNTIME_PREFIX_LEN (sizeof(VELO_MANGLE_RUNTIME_PREFIX) - 1)

/** True if @p s (@p len bytes) holds the minting joint anywhere. The lexer's
 * reservation: what the compiler mints OUT OF your names, no source may spell.
 */
bool velo_mangle_contains_sep(const char *s, uint32_t len);

/** True if @p s (@p len bytes) opens with the runtime's prefix. The companion
 * reservation: what the compiler BRINGS alongside your names, no source may
 * spell either. */
bool velo_mangle_has_runtime_prefix(const char *s, uint32_t len);

#endif /* VELO_LANG_MANGLE_RESERVED_H */
