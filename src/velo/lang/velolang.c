/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/velolang.h"

#include <stddef.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/lang/cgobj.h"

/* THE ONE SPELLING OF VELO_VERSION on the language's side of the boundary.
 * Both backends read THIS object — the C backend through the pointer, the VM
 * through the bytes — so `velo.version()` cannot answer differently depending
 * on which one ran it. Writing the macro twice (once per backend arm) is the
 * shape that would let them drift, and there is nothing here to make them
 * agree again.
 *
 * NOT const, because the C backend's `str` is a `velo_cgstr *` and nothing in
 * the emitted runtime takes a `const velo_cgstr *` in that position. Immutable
 * in practice, and that was CHECKED rather than assumed (review, slice 2):
 * every write to a `velo_cgstr`'s fields across cgobj.h and cgrt.h — 14 sites,
 * in _lit/_dup/_concat/_get/_slice/_char/_wrap/_extern_str — writes into an
 * object the same function just `velo_cgalloc`'d. No function mutates a
 * `velo_cgstr` it RECEIVED, and `velo__bytes` is a `const char *`, so doing so
 * would need a cast that does not exist. Arena reset cannot reach this object;
 * dup deep-copies from it; a set or dict stores the pointer and compares by
 * VALUE (velo_cgstr_eq).
 *
 * THE ALTERNATIVE, WEIGHED AND DECLINED: `static const` plus one
 * cast-away-const in the accessor would put this in .rodata and let the MMU
 * enforce what the paragraph above establishes by reading. It was declined for
 * consistency with `velo_cgstr_lit`'s `velo_cg_oom_str` — the runtime header's
 * own static-returned-as-mutable sentinel, the exact shape this copies — and
 * because a cast that discards a qualifier is worse to READ than the invariant
 * it would guard. Revisit if a `const velo_cgstr *` ever becomes a type the
 * emitted runtime uses, at which point no cast is needed at all.
 *
 * The length is `sizeof VELO_VERSION - 1`: VELO_VERSION is a string LITERAL
 * (velo/config.h builds it by concatenating the stringified components), so
 * its size is known at compile time and the NUL is the only thing to drop. */
static velo_cgstr g_version = {VELO_VERSION,
                               (int64_t)(sizeof VELO_VERSION - 1)};

velo_cgstr *
velo_velolang_version(velo_arena_t *velo__arena)
{
    /* The str-return convention's argument, unused here: this answer is a
     * compile-time constant with nothing to allocate (velo/lang/velolang.h
     * carries why the convention is uniform anyway). */
    (void)velo__arena;
    return &g_version;
}

const char *
velo_velolang_version_bytes(size_t *len)
{
    *len = (size_t)g_version.velo__len;
    return g_version.velo__bytes;
}
