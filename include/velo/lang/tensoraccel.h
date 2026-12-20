/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tensoraccel.h
 * @brief The delegation seam's PRIVATE surface — who may install a delegate,
 *        and which arm this build has.
 *
 * The seam's public half is one function declared in `tensorkern.h`
 * (@ref velo_tensor_accel_binop) because that is the header both backends and
 * every emitted program already include. What is here is the half NOTHING
 * generated ever sees: the delegate's signature, the test hook that installs a
 * stub through it, and the name of the arm this build compiled. Included by
 * `tensoraccel.c` and by the tests, and by nothing else — which is why it is
 * safe for it to know a library exists.
 *
 * It includes `tensorkern.h` rather than the other way round, and that
 * direction is load-bearing: `tensorkern.h` must stay compilable in a
 * translation unit that has never heard of an accelerator, since it is the
 * leaf the emitted C carries.
 */
#ifndef VELO_LANG_TENSORACCEL_H
#define VELO_LANG_TENSORACCEL_H

#include "velo/lang/tensorkern.h" /* velo_tensor_accel_t, the ref and the op */

/**
 * @brief What a delegate is: the same question @ref velo_tensor_accel_binop
 *        asks, with the same two answers.
 *
 * A delegate is handed refs that have ALREADY passed the kernel's agreement
 * checks; it decides for itself whether the layout and format are ones it can
 * answer bit-exactly, and returns @ref VELO_TENSOR_ACCEL_MISS when they are
 * not. Returning `HIT` is a promise that `out` now holds exactly what the pure
 * core would have written.
 */
typedef velo_tensor_accel_t(velo_tensor_accel_binop_fn_t)(
    velo_tensor_op_t op, const velo_tensor_ref_t *out,
    const velo_tensor_ref_t *a, const velo_tensor_ref_t *b);

/**
 * @brief What a MATMUL delegate is — @ref velo_tensor_accel_matmul's own
 *        question, with the same two answers (T6-3).
 *
 * The one place its contract differs from the elementwise typedef above, and
 * it is the point of the slice: returning `HIT` is NOT a promise that `out`
 * holds what the pure core would have written. It is a promise that `out`
 * holds a correctly-computed matrix product of @p a and @p b, which may
 * differ from the pure core's in the low bits because the reduction was
 * reassociated (DEC-T6-3(b)). The seam reaches a delegate at all only when the
 * program named `matmul_accel`.
 */
typedef velo_tensor_accel_t(velo_tensor_accel_matmul_fn_t)(
    const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
    const velo_tensor_ref_t *b);

/**
 * @brief Which delegate this build compiled: `"cblas"` or `"none"`.
 *
 * For a GATE to report from, not for a decision. A skip-77 case needs to say
 * WHICH configuration it just exercised, and a string it read out of the built
 * library cannot disagree with what was actually compiled the way a repeated
 * `#if` in the test would.
 */
const char *velo_tensor_accel_arm_name(void);

/**
 * @brief Install (or, with NULL, remove) a delegate that REPLACES this build's
 *        own arm — the test seam, compiled only under
 *        @c VELO_TENSOR_ACCEL_TEST_HOOK.
 *
 * DEC-T6-10(b), and `VELO_DTYPE_FORCE_SOFTWARE` / `VELO_BITOPS_FORCE_SOFTWARE`
 * are the precedent: without it the dispatch is dead code on every box that
 * lacks the library, which may include the maintainer's, so the one path a
 * seam exists to have would be the one path nothing executes. The stub lets a
 * test prove the three properties that make it a seam at all — that the
 * dispatch is consulted, that a MISS falls through to the pure core, and that
 * a HIT's answer is the one the caller returns — with no library present.
 *
 * It REPLACES rather than precedes the library arm on purpose: a test that ran
 * before CBLAS would prove different things on a box that has it and a box
 * that does not, which is the one property a test of an optional dependency
 * must not have.
 *
 * NOT DECLARED IN AN ORDINARY BUILD, and the `#if` is the enforcement rather
 * than a convention: `tensoraccel.c` compiles the setter and its slot under
 * the same macro, so in the shipped library there is no symbol to call and no
 * branch to take. The macro is set on ONE translation unit, in
 * `tests/unit/CMakeLists.txt`.
 */
#if defined(VELO_TENSOR_ACCEL_TEST_HOOK)
void velo_tensor_accel_set_test_delegate(velo_tensor_accel_binop_fn_t *fn);

/**
 * @brief The same hook for the MATMUL entry (T6-3), under the same macro and
 *        for the same reason.
 *
 * A SEPARATE SETTER RATHER THAN ONE STRUCT OF TWO SLOTS: a test installs
 * exactly one of them, and a struct would make "I set the matmul slot" also an
 * assertion about the elementwise slot — which is how the two entries' cases
 * would start being able to break each other. Both are cleared in this file's
 * @c setUp and @c tearDown for the same reason.
 */
void
velo_tensor_accel_set_test_matmul_delegate(velo_tensor_accel_matmul_fn_t *fn);
#endif

#endif /* VELO_LANG_TENSORACCEL_H */
