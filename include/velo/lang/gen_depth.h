/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file gen_depth.h
 * @brief The generator DELEGATION nesting cap, shared by both backends.
 *
 * `yield from e` (and its equivalent `for v in e(): yield v`) desugars at
 * parse time to ordinary for-over-generator control flow (parser.c), so a
 * chain of delegations costs one real call frame PER LEVEL on either
 * backend: the VM's `gen_pull -> vm_run_until_suspend -> ... -> gen_pull`
 * (vm.c), and the C backend's `velo_gen_<g>___I___step -> ... ->
 * velo_gen_<inner>___I___step` (codegen_async_gen.c's delegation-site
 * emission). Left unbounded, either recursion eventually overflows its OWN call
 * stack — a SEGFAULT, not a language-level error. Capping it turns that
 * into a clean runtime fault well below where either stack would actually
 * give out.
 *
 * ONE constant and ONE counter shape for both: vm.c and the C backend's
 * generated-C runtime (cgrt.h, which every fallible generated unit already
 * includes) both pull in this leaf header rather than each spelling their
 * own literal, so the two backends refuse a `yield from` chain at the SAME
 * depth. They do NOT crash at the same PLACE absent a cap — a native
 * step's C frame is far smaller than the VM's vm_run_until_suspend, so an
 * equally deep chain would (absent this cap) go orders of magnitude
 * deeper natively before the real stack gave out. The cap is an
 * IMPLEMENTATION LIMIT, chosen well below either backend's real ceiling,
 * not a measurement of one — see vm.c's own comment beside
 * VELO_GEN_MAX_PULL_DEPTH's use for the class it belongs to
 * (VELO_VM_MAX_FRAMES' class, but far tighter).
 *
 * Leaf and boxing-free by design, matching int_ops.h beside it: only
 * <stdbool.h> and velo/macros.h (VELO_THREAD_LOCAL), so cgrt.h can include
 * it without pulling in the VM's boxed velo_lang_value_t.
 */
#ifndef VELO_LANG_GEN_DEPTH_H
#define VELO_LANG_GEN_DEPTH_H

#include <stdbool.h>

#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/** How many `yield from` delegation levels may be in flight at once, on
 * EITHER backend — the one shared cap. Neither backend may spell a second
 * literal; vm.c and the C backend's delegation-site emitter both read this
 * macro. */
#define VELO_GEN_MAX_PULL_DEPTH 200

/** Thread-local delegation-pull depth. ONE slot per OS thread is enough on
 * both backends: one engine thread drives one task's pulls at a time (the
 * VM's own tl_gen_pull_depth rests on this same reason).
 * `static`, like cgrt.h's tl_velo_cg_fault_site: each translation unit that
 * includes this header gets its own internal-linkage copy — vm.c's, and one
 * per generated-C translation unit that pulls cgrt.h in (each such unit is
 * its own .c file, compiled and linked separately).
 *
 * The separate copies are independent
 * BY DESIGN, regardless of linkage — not merely because "the VM and a
 * generated program are never the same running process" (a statically
 * linked builtin module, VELO_MODULES, links ITS generated .c — and so
 * this header — into the SAME `velo` binary as vm.c, so that premise is
 * false for modules/echo, modules/ls and the rest). Each TU's counter
 * bounds only its OWN synchronous pull chain: a pull chain never calls
 * from one TU's generator machinery into another's (there is no
 * cross-TU delegation — a `yield from` callee is always compiled into the
 * SAME unit as its caller), so the two counters never nest into each
 * other and a per-TU copy is harmless even when both are live in one
 * process. No shipped module uses `yield` today, so this is latent
 * rather than exercised — worth knowing before the first one does. */
static VELO_THREAD_LOCAL int tl_velo_gen_pull_depth;

/**
 * Enter one delegation level.
 * @return true (with the depth already incremented) when the pull may
 *         proceed; false (depth left unchanged) when it would exceed
 *         VELO_GEN_MAX_PULL_DEPTH — the caller must fault instead of
 *         making the recursive pull/call.
 */
static inline bool
velo_gen_depth_enter(void)
{
    if (tl_velo_gen_pull_depth >= VELO_GEN_MAX_PULL_DEPTH) {
        return false;
    }
    tl_velo_gen_pull_depth++;
    return true;
}

/** Leave one delegation level. Call on EVERY exit edge of a pull that
 * entered — a yielded value, a clean exhaustion, or a fault alike — the
 * same first-wins-latch discipline the rest of the runtime uses: a
 * depth-cap fault itself is refused BEFORE entering, so it never pairs
 * with a leave. */
static inline void
velo_gen_depth_leave(void)
{
    tl_velo_gen_pull_depth--;
}

#endif /* VELO_LANG_GEN_DEPTH_H */
