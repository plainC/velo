/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file trap.h
 * @brief The NUMERICAL GUARD: an opt-in runtime mode that faults when a
 *        non-finite value is stored into an `Array`/`Tensor` element
 *
 *
 * A NaN or an Inf that reaches a tensor is almost never where the bug is — it
 * is where the bug BECAME VISIBLE, several kernels downstream. The guard turns
 * "the output is all NaN" into a positioned fault at the store that first
 * produced one, and it does so by riding seams that already exist rather than
 * by adding a subsystem: T2b's fault positions supply the line, the two
 * backends' existing fault edges end the task, and the D-track's first slice
 * therefore costs one predicate and one branch.
 *
 * THE GUARD LIVES ON THE FLOAT ACCESSOR PATH ONLY, and that is a
 * representability argument rather than a checked one. `velo_dtype_class`
 * selects the accessor family at ONE site per backend — `velo_lang_array_set`
 * in the VM, the emitter's `array_accessor` natively — so an integer-class
 * dtype cannot reach `velo_cgarray_set_f64` / the VM's float arm at all. There
 * is no site at which an int store could be given the branch, so the int path
 * is not "excluded" by a condition somebody could get wrong; it is out of
 * reach. (array.h's property (2) is the same argument for the same pair.)
 *
 * WHAT IT KEYS ON is the value BEING STORED, before narrowing. A finite double
 * that OVERFLOWS its storage format to Inf (`1e30` into an `F16`) is a
 * different class — the same class as a nonzero that UNDERFLOWS to zero — and
 * both are recorded as follow-up in `docs/ai-language-design.md`'s D1 section
 * rather than smuggled in here: an overflow/underflow report is about the
 * FORMAT's range and wants a warning channel, which does not exist yet, while
 * this one is about a value that is already broken.
 *
 * THE TOGGLE'S SEMANTICS, stated because a debug switch that is vague about
 * them is worse than none:
 *
 * - **Process-global, and takes effect for SUBSEQUENT stores.** Nothing is
 *   rescanned; an array that already holds a NaN keeps it, and reads are never
 *   guarded (only a STORE can be positioned at the operation that produced the
 *   value).
 * - **RELAXED, deliberately.** The gate publishes no other state — unlike
 *   `velo_priority_deferred_enabled`, whose release/acquire pair also publishes
 *   the queued work a reopened band may now run. Here a reader needs only
 *   *some* value of the flag, so relaxed is the whole ordering requirement, and
 *   it is what keeps the OFF cost to a load and a predictable branch on the
 *   store path. A task that flips the gate and then stores in the same task
 *   sees its own store in program order; a store on ANOTHER scheduler may still
 *   observe the old value for a bounded window, which for a debug switch is the
 *   correct trade rather than a defect.
 * - **It is not atomic with respect to a store.** Nothing is: the flag is read
 *   once per store, and a flip concurrent with a store may land on either side
 *   of it.
 */
#ifndef VELO_LANG_TRAP_H
#define VELO_LANG_TRAP_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/dtype.h" /* velo_dtype_f64_bits — the ONE float<->bits pun */

/** What a guarded store found, and the ONE vocabulary both backends report
 * from. `NONE` is 0 so a check reads as a plain boolean at the call site. */
typedef enum velo_lang_trap_t {
    VELO_LANG_TRAP_NONE = 0, /**< finite, or the guard is off. */
    VELO_LANG_TRAP_NAN,      /**< any quiet or signalling NaN. */
    VELO_LANG_TRAP_INF       /**< +Inf or -Inf (the sign is not part of it). */
} velo_lang_trap_t;

/** THE GATE'S STATE. Read directly by the inline accessors below rather than
 * hidden behind an out-of-line function, because one of the two readers is the
 * emitted C's element-store path: a call per store is not the "one predictable
 * branch" this feature promises when it is OFF. Defined once, in trap.c. */
extern atomic_bool velo_lang_trap_numeric_on;

/**
 * @brief Whether the numerical guard is currently armed.
 *
 * The `velo.core` module's `trap_numeric_enabled()` binds to this symbol on
 * BOTH backends (the g_natives row names it), so there is one answer and a
 * parity case cannot catch a disagreement here — the pins are behavioral.
 */
static inline bool
velo_lang_trap_numeric_enabled(void)
{
    return atomic_load_explicit(&velo_lang_trap_numeric_on,
                                memory_order_relaxed);
}

/**
 * @brief Arm (@p enabled true) or disarm the numerical guard, process-wide.
 *
 * The `velo.core` module's `set_trap_numeric_enabled(on)` on both backends.
 */
static inline void
velo_lang_set_trap_numeric_enabled(bool enabled)
{
    atomic_store_explicit(&velo_lang_trap_numeric_on, enabled,
                          memory_order_relaxed);
}

/**
 * @brief Classify @p v as NaN / Inf / finite — the ONE rule, gate-independent.
 *
 * FROM THE BITS, not from `<math.h>`: `isnan`/`isinf` are macros whose
 * expansion may call into libm, and the emitted C is compiled by the user's
 * compiler with the parity flag set (no `-lm` beyond what a program's own
 * `@extern` asks for). The IEEE-754 binary64 test is exact and total —
 * exponent all ones, then mantissa zero or not — and the sign bit is never
 * read, which is what makes `-Inf` the same answer as `+Inf`.
 */
static inline velo_lang_trap_t
velo_lang_trap_classify(double v)
{
    uint64_t b = velo_dtype_f64_bits(v);
    if ((b & UINT64_C(0x7ff0000000000000)) != UINT64_C(0x7ff0000000000000)) {
        return VELO_LANG_TRAP_NONE;
    }
    return (b & UINT64_C(0x000fffffffffffff)) != 0 ? VELO_LANG_TRAP_NAN
                                                   : VELO_LANG_TRAP_INF;
}

/**
 * @brief The guarded-store predicate: what the float element store must fault
 *        on, or `VELO_LANG_TRAP_NONE` to proceed.
 *
 * READ AT EXACTLY TWO SITES, one per backend, and both are the single
 * float-class element store: `velo_lang_array_set`'s float arm (array.c) and
 * `velo_cgarray_set_f64` (cgarray.h). Named rather than inlined at each of
 * them because a condition spelled twice is the drift this project has paid
 * for before — and because the gate test must come FIRST, so that a disarmed
 * guard costs the classification nothing.
 */
static inline velo_lang_trap_t
velo_lang_trap_check(double v)
{
    if (!velo_lang_trap_numeric_enabled()) {
        return VELO_LANG_TRAP_NONE;
    }
    return velo_lang_trap_classify(v);
}

#endif /* VELO_LANG_TRAP_H */
