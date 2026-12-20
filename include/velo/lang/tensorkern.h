/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tensorkern.h
 * @brief THE ONE COMPUTE CORE for `Array`/`Tensor` arithmetic — the C both
 *        backends run.
 *
 * `dtype.h` owns the block layout and the index rule; this leaf owns what
 * happens to the numbers. The split is the same one `velo_tensor_offset`
 * already established and it exists for the same reason: the VM
 * (`velo_lang_array_*`, array.c) and the emitted C (`velo_cgtensor_*`,
 * cgarray.h) must not be able to compute two different answers. Neither of
 * them spells a loop; both call in here.
 *
 * THE SHARED-KERNEL CAVEAT IS THE WHOLE REASON THIS FILE IS WORTH READING
 * BEFORE TRUSTING IT. Because both backends share one implementation, a
 * codegen-parity case cannot catch a wrong answer — it would be wrong
 * identically on both sides and diff clean. Every kernel below therefore has an
 * INDEPENDENT expectation somewhere in the suite: hand-computed values in
 * `tests/unit/test_tensorkern.c`, and for matmul a SECOND IMPLEMENTATION —
 * the velo triple loop in `examples/tensor_kernels.velo`, which shares not one
 * line with the code below and is run on the same inputs. Parity proves the two
 * backends agree; only an absolute value proves the answer.
 *
 * THE `velo_tensor_ref_t` INDIRECTION exists because the two runtime objects
 * are different structs — `velo_lang_array` carries a pool owner and the
 * allocation it must free, `velo_cgarray` carries neither — and neither may
 * become the other. A ref is a borrowed description of storage: three
 * assignments to build, nothing to own, and it keeps the kernels from having to
 * know which side called them.
 *
 * WHAT IS DELIBERATELY NOT HERE:
 *
 * - **Allocation.** A kernel writes into an @c out ref the CALLER allocated,
 *   because the two sides allocate from different places (a run-long object
 *   pool vs the task's arena) and their OOM postures differ (a hard
 *   `VELO_ERROR_OUT_OF_MEMORY` vs a latched sentinel).
 * - **Faulting.** A kernel REPORTS by return value; the caller raises the
 *   positioned fault, exactly as `velo_lang_array_set` does for a range
 *   violation. Only the caller knows the current position.
 * - **Intrinsics.** v1 is scalar loops the C compiler is free to vectorise. An
 *   explicit SIMD arm would want `bitops.h`'s dispatch discipline (a runtime
 *   check plus a build option that lets the compiler assume the instruction),
 *   and that is worth writing when a measured case demands it, not before.
 *
 * THE ACCUMULATION ORDER IS PART OF THE CONTRACT, not an implementation
 * detail, because floating-point addition is not associative: a different order
 * is a different answer, and the F16/BF16 storage formats make the difference
 * observable in the low bits. Both reducing kernels are specified below and
 * pinned by tests that would fail if the order changed.
 */
#ifndef VELO_LANG_TENSORKERN_H
#define VELO_LANG_TENSORKERN_H

#include <math.h> /* signbit, exp/log/tanh — the FOUR transcendental kernels' scalar
                     rule, velo_tensor_unary_f, calls the SAME libm entry
                     points velo's scalar math.exp/math.log/math.tanh are
                     `@extern`-bound to (classifier C4) */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/dtype.h" /* the block layout, the shape rules, the accessors */
#include "velo/lang/float_ops.h" /* velo_lang_ffloordiv/_fmod/_fpow: the scalar rules */
#include "velo/lang/fp_contract.h" /* sums round each product: no FMA */
#include "velo/lang/int_ops.h" /* velo_lang_iadd/_isub/_imul — the ONE wrap rule */
#include "velo/lang/trap.h"    /* velo_lang_trap_check — the numerical guard */

/**
 * @brief A BORROWED description of one tensor's storage — what a kernel is
 *        handed instead of either backend's object.
 *
 * @c shape and @c strides point at the caller's inline vectors and are read
 * only for the duration of the call. @c strides is in ELEMENTS (dtype.h's rule,
 * unchanged), and @c off is the element offset of logical position (0, 0, …),
 * so a VIEW needs no special case anywhere below.
 */
typedef struct velo_tensor_ref {
    unsigned char *data;    /**< the block's aligned base (never NULL in a
                                 kernel call — every caller checks first). */
    const int64_t *shape;   /**< @c ndim extents. */
    const int64_t *strides; /**< @c ndim strides, in ELEMENTS. */
    int64_t off;            /**< elements from @c data to logical (0, 0, …). */
    velo_dtype_t dtype;
    uint8_t ndim; /**< 1..VELO_TENSOR_MAX_RANK. */
} velo_tensor_ref_t;

/**
 * @brief What a kernel found — the ONE outcome vocabulary both backends report
 *        from.
 *
 * `OK` is 0 so a call reads as a plain boolean at the call site, the
 * `velo_lang_array_store_t` posture. The two trap values are kept apart from
 * each other for the same reason that enum keeps them apart: the VM has a
 * message channel and "your program produced a NaN" is the point of the guard.
 */
typedef enum velo_tensor_kern_t {
    VELO_TENSOR_KERN_OK = 0,
    VELO_TENSOR_KERN_NAN,     /**< the numerical guard is armed and an element
                                   came out a NaN; nothing further was written. */
    VELO_TENSOR_KERN_INF,     /**< ditto for +Inf / -Inf. */
    VELO_TENSOR_KERN_SHAPE,   /**< the refs do not agree, or one is not a legal
                                   shape. UNREACHABLE from a program that
                                   compiles — every agreement is a compile
                                   error — so it is the total-posture answer that
                                   keeps a compiler bug from being an
                                   out-of-bounds write. */
    VELO_TENSOR_KERN_INDEX,   /**< an index operand (`take`'s ids) named no
                                   position of the tensor; nothing further was
                                   written. A program error, reported as the
                                   element read's "index out of range". */
    VELO_TENSOR_KERN_EMPTY,   /**< `max()` / `argmax()` of a tensor with no
                                   element: there is no answer to give. */
    VELO_TENSOR_KERN_K_RANGE, /**< `top_k(k)` with k below 0 or above the
                                   length. */
    VELO_TENSOR_KERN_DIVZERO, /**< an element of `a / b` (or `a // b`) had a
                                 ZERO DIVISOR; nothing further was written. A
                                   PROGRAM error, not a compiler bug — it is
                                   velo's scalar `/` fault raised from an
                                   element (see @ref velo_tensor_div_f), and
                                   both backends report it with the code and
                                   the wording the scalar operator already
                                   uses. */
    VELO_TENSOR_KERN_MODZERO  /**< an element of `a % b` had a ZERO DIVISOR:
                                   the scalar `%` fault, "modulo by zero". */
} velo_tensor_kern_t;

/** The elementwise binary operators. `DIV`, `FLOORDIV` and `MOD` are the
 * members whose scalar rule can FAIL: velo's `/`, `//` and `%` fault on a zero
 * divisor (`velo_cgdiv_f`, `velo_cgfloordiv_*`, `velo_cgmod_*`, cgrt.h;
 * `VELO_OP_DIV_FLOAT` ..., vm.c), and an element divided by zero answers the
 * same way rather than inventing a second meaning for one operator — see
 * @ref velo_tensor_div_f and @ref velo_tensor_chk_f, which is why those three
 * are NOT computed by @ref velo_tensor_scalar_f.
 *
 * FLOAT-CLASS ONLY for DIV and POW: `/` on an integer-dtype tensor is a
 * COMPILE ERROR (`check_tensor_binary`, typecheck_expr_ops.c — true division
 * always produces a float and tensor arithmetic does not promote a storage
 * format), and so is `**` (an integer power is the checked scalar helper's
 * business, not a tensor kernel's). No integer kernel carries either.
 *
 * `MAX` / `MIN` (the `maximum` / `minimum` methods) and `POW` / `FLOORDIV` /
 * `MOD` are NEVER FUSED: the fused recipe and the emitted fused loop carry
 * only ADD..DIV (@ref velo_ast_fuse_node_ok refuses the rest), and run as the
 * unfused kernels on both backends. */
typedef enum velo_tensor_op_t {
    VELO_TENSOR_OP_ADD = 0,
    VELO_TENSOR_OP_SUB,
    VELO_TENSOR_OP_MUL,
    VELO_TENSOR_OP_DIV,
    VELO_TENSOR_OP_POW,
    VELO_TENSOR_OP_MAX,
    VELO_TENSOR_OP_MIN,
    VELO_TENSOR_OP_FLOORDIV,
    VELO_TENSOR_OP_MOD
} velo_tensor_op_t;

/* ------------------------------------------------------------------------ */
/* THE SCALAR RULES. Every loop below, and the emitter's FUSED loop, compute  */
/* one element with exactly these — the fused loop inlines the same           */
/* expression, which is why they are named rather than written out.           */
/* ------------------------------------------------------------------------ */

/**
 * @brief `maximum` of two float-class elements: **a NaN propagates** (either
 *        operand's), and of two equal values the one with the clear sign bit
 *        wins, so `maximum(-0.0, 0.0)` is `+0.0` whichever side is which.
 *
 * Written out rather than `x > y ? x : y`, which answers its second operand
 * for a NaN on either side and would DELETE the value the numerical guard
 * exists to catch — the reason @ref velo_tensor_relu_f is spelled as it is.
 */
static inline double
velo_tensor_maximum_f(double x, double y)
{
    if (x != x) {
        return x;
    }
    if (y != y) {
        return y;
    }
    if (x == y) {
        return signbit(x) ? y : x;
    }
    return x > y ? x : y;
}

/** @brief `minimum` of two float-class elements: @ref velo_tensor_maximum_f's
 *         twin (a NaN propagates; of two zeros the negative one wins). */
static inline double
velo_tensor_minimum_f(double x, double y)
{
    if (x != x) {
        return x;
    }
    if (y != y) {
        return y;
    }
    if (x == y) {
        return signbit(x) ? x : y;
    }
    return x < y ? x : y;
}

/**
 * @brief One float-class element of `a <op> b` for the TOTAL operators
 *        (`+ - * ** maximum minimum`).
 *
 * `/`, `//` and `%` are NOT computed here: they can fail on a zero divisor, a
 * rule that can fail needs somewhere to say so, and @ref velo_tensor_chk_f
 * (every unfused kernel) or @ref velo_tensor_div_f (the fused loop) routes
 * them around this function. Keeping the signature of the total ops
 * unchanged is also what leaves every already-emitted fused loop
 * byte-identical (codegen_stmt_fuse.c's `fuse_scalar_expr` spells this
 * function for `+ - *` and the other one for `/`).
 *
 * The DIV arm below is written rather than left to `default:` for the reason
 * the park-count guard states (CLAUDE.md): falling through to `+` would be a
 * silently wrong NUMBER. It is unreachable — every caller routes the failing
 * ops first — and returning the dividend unchanged is the inert answer.
 */
static inline double
velo_tensor_scalar_f(velo_tensor_op_t op, double x, double y)
{
    switch (op) {
    case VELO_TENSOR_OP_SUB:
        return x - y;
    case VELO_TENSOR_OP_MUL:
        return x * y;
    case VELO_TENSOR_OP_POW:
        return velo_lang_fpow(x, y);
    case VELO_TENSOR_OP_MAX:
        return velo_tensor_maximum_f(x, y);
    case VELO_TENSOR_OP_MIN:
        return velo_tensor_minimum_f(x, y);
    case VELO_TENSOR_OP_DIV:
    case VELO_TENSOR_OP_FLOORDIV:
    case VELO_TENSOR_OP_MOD:
        return x;
    case VELO_TENSOR_OP_ADD:
    default:
        return x + y;
    }
}

/**
 * @brief One float-class element of `a / b` — IEEE division, except that a
 *        ZERO DIVISOR IS A FAULT.
 *
 * **THE ZERO-DIVISOR ANSWER IS THE LANGUAGE'S, NOT THE FORMAT'S** (*
 * DEC-T-DIV-1). velo's scalar `/` faults on a zero divisor on both backends —
 * `velo_cgdiv_f` (cgrt.h) and `VELO_OP_DIV_FLOAT` (vm.c) both latch and yield
 * 0.0 — so `x / 0.0` faults whether `x` is a `float` or one element of an
 * `F32` tensor. The alternative (IEEE ±Inf/NaN per element, checked only by the
 * numerical guard) was measured to work and REFUSED: it would make one operator
 * mean two things depending on whether its operands happen to be tensors, and
 * relaxing a fault later is a compatible change while tightening a silent
 * ±Inf into a fault is not.
 *
 * @p velo_dz is SET (and 0.0 returned) on a zero divisor, exactly as
 * `velo_cgdiv_f` latches and returns 0.0. It is an out-parameter rather than a
 * return code because this function is called from inside a C EXPRESSION in the
 * emitter's fused loop, where there is nowhere to put a statement — the caller
 * reads the flag after the element and stops, which is the same "stop at the
 * first refused element" rule every kernel here already follows. `int` rather
 * than `bool` so the emitted C needs no `<stdbool.h>` ordering assumption.
 *
 * ORDER: the fused loop finds the first ELEMENT whose chain divides by zero,
 * while the unfused chain finds the first element of the first DIVISION that
 * does — different elements, but one code, one message and one statement
 * position, so unlike the NaN-vs-Inf case (which has two codes) the arms are
 * not observably different. That is why division may be checked inside the
 * fused loop where the numerical guard may not.
 */
static inline double
velo_tensor_div_f(double x, double y, int *velo_dz)
{
    if (y == 0.0) {
        *velo_dz = 1;
        return 0.0;
    }
    return x / y;
}

/** @brief `x // y` on a float-class element: velo_lang_ffloordiv, the scalar
 * rule. A zero divisor sets `*velo_dz` to 1 (the `//` fault is "division by
 * zero", @ref velo_tensor_div_f's own code). */
static inline double
velo_tensor_floordiv_f(double x, double y, int *velo_dz)
{
    int ok = 0;
    double q = velo_lang_ffloordiv(x, y, &ok);
    if (!ok) {
        *velo_dz = 1;
        return 0.0;
    }
    return q;
}

/** @brief `x % y` on a float-class element: velo_lang_fmod (the result takes
 * the divisor's sign). A zero divisor sets `*velo_dz` to 2 ("modulo by
 * zero"). */
static inline double
velo_tensor_mod_f(double x, double y, int *velo_dz)
{
    int ok = 0;
    double r = velo_lang_fmod(x, y, &ok);
    if (!ok) {
        *velo_dz = 2;
        return 0.0;
    }
    return r;
}

/**
 * @brief One float-class element of ANY @ref velo_tensor_op_t: the three that
 *        can fail through their own helper (@p velo_dz is set to 1 for a zero
 *        divisor of `/` or `//`, 2 for `%`), the rest through
 *        @ref velo_tensor_scalar_f. The UNFUSED kernels read this one; the
 *        fused loop, which carries only ADD..DIV, keeps its own dispatch.
 */
static inline double
velo_tensor_chk_f(velo_tensor_op_t op, double x, double y, int *velo_dz)
{
    switch (op) {
    case VELO_TENSOR_OP_DIV:
        return velo_tensor_div_f(x, y, velo_dz);
    case VELO_TENSOR_OP_FLOORDIV:
        return velo_tensor_floordiv_f(x, y, velo_dz);
    case VELO_TENSOR_OP_MOD:
        return velo_tensor_mod_f(x, y, velo_dz);
    case VELO_TENSOR_OP_ADD:
    case VELO_TENSOR_OP_SUB:
    case VELO_TENSOR_OP_MUL:
    case VELO_TENSOR_OP_POW:
    case VELO_TENSOR_OP_MAX:
    case VELO_TENSOR_OP_MIN:
    default:
        return velo_tensor_scalar_f(op, x, y);
    }
}

/** @brief The refusal a nonzero `dz` of @ref velo_tensor_chk_f stands for. */
static inline velo_tensor_kern_t
velo_tensor_kern_of_zero(int velo_dz)
{
    return velo_dz == 2 ? VELO_TENSOR_KERN_MODZERO : VELO_TENSOR_KERN_DIVZERO;
}

/** @brief One integer-class element of `a <op> b`. WRAPPING two's complement,
 * through `int_ops.h` — the same rule velo's scalar `int` arithmetic follows
 * and the same one `velo_dtype_store_i64` narrows by, so the language does not
 * answer "what does overflow do?" two ways. */
static inline int64_t
velo_tensor_scalar_i(velo_tensor_op_t op, int64_t x, int64_t y)
{
    switch (op) {
    case VELO_TENSOR_OP_SUB:
        return velo_lang_isub(x, y);
    case VELO_TENSOR_OP_MUL:
        return velo_lang_imul(x, y);
    case VELO_TENSOR_OP_MAX:
        return velo_lang_imax(x, y);
    case VELO_TENSOR_OP_MIN:
        return velo_lang_imin(x, y);
    case VELO_TENSOR_OP_DIV:
    case VELO_TENSOR_OP_POW:
    case VELO_TENSOR_OP_FLOORDIV:
    case VELO_TENSOR_OP_MOD:
        /* UNREACHABLE, and written rather than left to `default:` for the
         * same reason the float twin's DIV arm is: `/` and `**` on an
         * integer-dtype tensor are COMPILE ERRORS (`check_tensor_binary`, one
         * rule shared by both backends), and `//` / `%` go through
         * @ref velo_tensor_chk_i (a zero divisor faults), so no integer
         * kernel, recipe or emitted loop reaches this arm — and falling
         * through to `+` would be a silently wrong number rather than a loud
         * one. */
        return x;
    case VELO_TENSOR_OP_ADD:
    default:
        return velo_lang_iadd(x, y);
    }
}

/**
 * @brief One integer-class element of `a // b` and `a % b` — velo's scalar
 *        rules (floored, wrapping at INT64_MIN // -1), a zero divisor setting
 *        @p velo_dz (1 for `//`, 2 for `%`) and answering 0 — and of every
 *        other op through @ref velo_tensor_scalar_i.
 */
static inline int64_t
velo_tensor_chk_i(velo_tensor_op_t op, int64_t x, int64_t y, int *velo_dz)
{
    if ((op == VELO_TENSOR_OP_FLOORDIV || op == VELO_TENSOR_OP_MOD) && y == 0) {
        *velo_dz = op == VELO_TENSOR_OP_MOD ? 2 : 1;
        return 0;
    }
    if (op == VELO_TENSOR_OP_FLOORDIV) {
        return velo_lang_ifloordiv(x, y);
    }
    if (op == VELO_TENSOR_OP_MOD) {
        return velo_lang_imod(x, y);
    }
    return velo_tensor_scalar_i(op, x, y);
}

/**
 * @brief `relu(x)` on a float-class element: @p x where it is positive, +0.0
 *        elsewhere, and **a NaN passes through**.
 *
 * Written `!(x <= 0.0)` rather than `x > 0.0` for exactly that last clause: an
 * unordered comparison is false either way, so the plain form would turn a NaN
 * into 0.0 and DELETE the value the numerical guard exists to catch. `-Inf`
 * does become +0.0 — that is what clamping at zero means — and it costs the
 * guard nothing, because the unfused path stores every intermediate and traps
 * on the -Inf before this ever sees it.
 */
static inline double
velo_tensor_relu_f(double x)
{
    return !(x <= 0.0) ? x : 0.0;
}

/** @brief `relu(x)` on an integer-class element. No non-finite values exist
 * here, so this is the plain clamp. */
static inline int64_t
velo_tensor_relu_i(int64_t x)
{
    return x > 0 ? x : 0;
}

/** @brief `abs(x)` on a float-class element: `fabs`, so a NaN stays a NaN and
 * `-0.0` becomes `+0.0`. */
static inline double
velo_tensor_abs_f(double x)
{
    return fabs(x);
}

/** @brief `abs(x)` on an integer-class element: the scalar `abs`'s own rule
 * (velo_lang_iabs), so `abs(INT64_MIN)` wraps to INT64_MIN as it does for an
 * int. A narrower storage format wraps the same value at the store. */
static inline int64_t
velo_tensor_abs_i(int64_t x)
{
    return velo_lang_iabs(x);
}

/** The elementwise transcendental kernels: `exp`, `log`, `sigmoid`, `tanh`
 * (classifier slice C4), `erf` and `gelu`. FLOAT-CLASS ONLY — there is no
 * integer twin, because there is no integer arm at all: `check_tensor_kernel`
 * (typecheck_call.c) refuses an integer-dtype receiver at the type, the same
 * refusal `/` (tensor division) already has, so no integer kernel, recipe or
 * emitted loop ever names one of these. The declaration order IS the
 * contract: `velo_ast_tensor_unary_op` (ast.h) returns these integers by
 * POSITION, checked against this order by a `_Static_assert` in ast.c. */
typedef enum velo_tensor_unary_op_t {
    VELO_TENSOR_UNARY_EXP = 0,
    VELO_TENSOR_UNARY_LOG,
    VELO_TENSOR_UNARY_SIGMOID,
    VELO_TENSOR_UNARY_TANH,
    VELO_TENSOR_UNARY_ERF,
    VELO_TENSOR_UNARY_GELU,
    VELO_TENSOR_UNARY_GELU_TANH,
    VELO_TENSOR_UNARY_SQRT,
    VELO_TENSOR_UNARY_LOG2,
    VELO_TENSOR_UNARY_LOG10,
    VELO_TENSOR_UNARY_LOG1P,
    VELO_TENSOR_UNARY_EXPM1,
    VELO_TENSOR_UNARY_EXP2,
    VELO_TENSOR_UNARY_SIN,
    VELO_TENSOR_UNARY_COS,
    VELO_TENSOR_UNARY_TAN,
    VELO_TENSOR_UNARY_ASIN,
    VELO_TENSOR_UNARY_ACOS,
    VELO_TENSOR_UNARY_ATAN,
    VELO_TENSOR_UNARY_SINH,
    VELO_TENSOR_UNARY_COSH,
    VELO_TENSOR_UNARY_FLOOR,
    VELO_TENSOR_UNARY_CEIL,
    VELO_TENSOR_UNARY_TRUNC,
    VELO_TENSOR_UNARY_RSQRT,
    VELO_TENSOR_UNARY_SQUARE,
    VELO_TENSOR_UNARY_SIGN,
    VELO_TENSOR_UNARY_ROUND,
    VELO_TENSOR_UNARY_SILU,
    VELO_TENSOR_UNARY_SOFTPLUS
} velo_tensor_unary_op_t;

/**
 * @brief One float-class element of `<unaryfn>(x)` for the FOUR
 *        transcendentals — the ONE scalar rule both the unfused kernel below
 *        and the emitter's/VM's FUSED loop call, exactly as
 *        `velo_tensor_scalar_f` is for `+ - *`.
 *
 * `exp`/`log`/`tanh` call the SAME libm functions velo's own scalar
 * `math.exp`/`math.log`/`math.tanh` are `@native`-bound to
 * (`src/velo/lang/stdlib/math.velo`) — `exp`/`log`/`tanh` on a `double`, never
 * `expf`/`logf`/`tanhf` — so a tensor element and the scalar velo program
 * computing the same value from the same bits can never disagree: one
 * function, called from both the scalar boundary and here, not two libm
 * entry points that happen to agree today. Every element is computed in
 * binary64 regardless of the tensor's storage format (F16/BF16 load to F64,
 * compute, store back narrowing exactly once) — the same "widen, compute,
 * narrow at the store" contract `velo_tensor_relu_f`'s callers already
 * follow.
 *
 * `log(0.0)` is `-inf` and `log(negative)` is `nan`, PER IEEE, WITH NO FAULT
 * (unlike `/`'s zero-divisor fault, DEC-T-DIV-1): velo's scalar `math.log`
 * already returns whatever libm returns for both (its own doc comment says
 * so verbatim), so the tensor kernel following suit is the ONE case where a
 * non-finite RESULT is legal by construction rather than something the
 * numerical guard (trap.h) has an opinion on — the guard still runs on the
 * STORE, same as every other kernel, and reports it exactly when a caller has
 * armed it. Nothing here special-cases 0.0 or a negative input; libm's own
 * answer is the contract.
 *
 * `sigmoid` uses the NUMERICALLY STABLE, `exp(-|x|)`-symmetric form rather
 * than the naive `1.0 / (1.0 + exp(-x))`: split on the sign of @p x so the
 * ONE `exp` call this evaluates always takes a NON-POSITIVE argument, which
 * can never overflow in binary64 (`exp` overflows only past ~709.78).
 *
 * FOR `x >= 0` THE TWO FORMS ARE THE SAME EXPRESSION — the naive form's
 * `exp(-x)` is already the tiny, safe argument the stable form's positive
 * branch computes, so there is nothing to lose there and nothing a pin at a
 * positive extreme could show. The difference is entirely at `x < 0`: the
 * naive form computes `exp(-x)` — potentially a HUGE positive argument — and
 * divides `1.0` by `1.0 +` that huge value, which forms `1/(1+huge)` and
 * discards precision a direct `huge_reciprocal / (1 + huge_reciprocal)`
 * (the stable route, computing the tiny `exp(x)` straight away) preserves.
 * Past `x < -709.78` the naive route's `exp(-x)` genuinely overflows to
 * `+Inf`, and `1.0 / (1.0 + Inf)` is `0.0` either way — IEEE guarantees this,
 * so neither form ever answers NaN or a wrong FINAL value at any `x` — but
 * the PRECISION LOSS is measurable long before that: at `x = -100`, in full
 * binary64 (nothing narrowed), the two forms already disagree in the LAST
 * BIT (`3.7200759760208356e-44` naive vs `...361e-44` stable, both
 * hand-verified against a standalone probe). Pinned at `x = -100` in `F64`
 * (a narrower storage format rounds the one-ULP gap away, so the teeth need
 * the un-narrowed dtype); `x = +100` is included alongside it for coverage
 * of the positive branch, not because it differs from the naive form — it
 * cannot, being the identical expression.
 *
 * `tanh` is libm's `tanh` directly — it is already the numerically stable
 * form (no separate `exp` calls to overflow) and already saturates cleanly to
 * `+-1.0` well inside double range, so it needs no special casing here at
 * all, unlike `sigmoid`.
 *
 * `erf` is libm's `erf`, the function scalar `math.erf` is bound to. `gelu`
 * is the EXACT (erf) form, `x * 0.5 * (1 + erf(x / sqrt(2)))`, and
 * `gelu(approximate="tanh")` GPT-2's tanh form, each written in torch's
 * operation order so a binary64 element matches its reference.
 *
 * `sqrt`, `log2`, `log10`, `log1p`, `expm1`, `exp2`, `sin` and `cos` are the
 * libm functions of those names, the ones scalar `math.<name>` is bound to.
 * Domain errors are IEEE's, with no fault of their own: `sqrt(-1)` and
 * `log2(-1)` are nan, `log2(0)` is -inf, `sin(inf)` is nan; the numerical
 * guard judges the store as it does for `log`.
 *
 * `tan`, `asin`, `acos`, `atan`, `sinh`, `cosh`, `floor`, `ceil` and `trunc`
 * are the C functions of those names: `floor`/`ceil`/`trunc` return a double
 * (the scalar `math.floor` wraps them into an int; the tensor row keeps the
 * float format). `asin(2)` and `tan(inf)` are nan, `cosh(1000)` is inf.
 *
 * `rsqrt` is `1 / sqrt(x)` (a zero gives an infinity of its sign, a negative
 * argument nan), `square` is `x * x`, `sign` is -1, 0 or 1 (a nan stays nan, a
 * zero of either sign is 0), `round` is `rint`: HALF TO EVEN, as numpy, torch
 * and the scalar `round` agree. `silu` is `x / (1 + exp(-x))` and `softplus`
 * `log1p(exp(x))`, which returns `x` itself above 20 as torch's does (where
 * the two differ by about 2e-9).
 */
static inline double
velo_tensor_unary_f(velo_tensor_unary_op_t op, double x)
{
    switch (op) {
    case VELO_TENSOR_UNARY_LOG:
        return log(x);
    case VELO_TENSOR_UNARY_SIGMOID:
        if (x >= 0.0) {
            double z = exp(-x);
            return 1.0 / (1.0 + z);
        } else {
            double z = exp(x);
            return z / (1.0 + z);
        }
    case VELO_TENSOR_UNARY_TANH:
        return tanh(x);
    case VELO_TENSOR_UNARY_ERF:
        return erf(x);
    case VELO_TENSOR_UNARY_GELU:
        /* torch's exact form, in its operation order */
        return x * 0.5 * (1.0 + erf(x * 0.70710678118654752440));
    case VELO_TENSOR_UNARY_GELU_TANH:
        /* torch's approximate='tanh', in its operation order: the factor
         * is sqrt(2) * (2 / sqrt(pi)) * 0.5 = sqrt(2 / pi) */
        return 0.5 * x *
               (1.0 + tanh(1.41421356237309504880 * 1.12837916709551257390 *
                           0.5 * (x + 0.044715 * (x * x * x))));
    case VELO_TENSOR_UNARY_SQRT:
        return sqrt(x);
    case VELO_TENSOR_UNARY_LOG2:
        return log2(x);
    case VELO_TENSOR_UNARY_LOG10:
        return log10(x);
    case VELO_TENSOR_UNARY_LOG1P:
        return log1p(x);
    case VELO_TENSOR_UNARY_EXPM1:
        return expm1(x);
    case VELO_TENSOR_UNARY_EXP2:
        return exp2(x);
    case VELO_TENSOR_UNARY_SIN:
        return sin(x);
    case VELO_TENSOR_UNARY_COS:
        return cos(x);
    case VELO_TENSOR_UNARY_TAN:
        return tan(x);
    case VELO_TENSOR_UNARY_ASIN:
        return asin(x);
    case VELO_TENSOR_UNARY_ACOS:
        return acos(x);
    case VELO_TENSOR_UNARY_ATAN:
        return atan(x);
    case VELO_TENSOR_UNARY_SINH:
        return sinh(x);
    case VELO_TENSOR_UNARY_COSH:
        return cosh(x);
    case VELO_TENSOR_UNARY_FLOOR:
        return floor(x);
    case VELO_TENSOR_UNARY_CEIL:
        return ceil(x);
    case VELO_TENSOR_UNARY_TRUNC:
        return trunc(x);
    case VELO_TENSOR_UNARY_RSQRT:
        return 1.0 / sqrt(x);
    case VELO_TENSOR_UNARY_SQUARE:
        return x * x;
    case VELO_TENSOR_UNARY_SIGN:
        return x != x ? x : (double)((x > 0.0) - (x < 0.0));
    case VELO_TENSOR_UNARY_ROUND:
        return rint(x);
    case VELO_TENSOR_UNARY_SILU:
        return x / (1.0 + exp(-x));
    case VELO_TENSOR_UNARY_SOFTPLUS:
        return x > 20.0 ? x : log1p(exp(x));
    case VELO_TENSOR_UNARY_EXP:
    default:
        return exp(x);
    }
}

/* ------------------------------------------------------------------------ */
/* WALKING A REF.                                                            */
/* ------------------------------------------------------------------------ */

/** @brief Is @p t laid out contiguously, so that logical position @c k is at
 * element offset `off + k`? Hoisted out of every loop below — a view is the
 * only thing that is not, and asking per element would cost more than the
 * arithmetic. */
static inline bool
velo_tensor_ref_contiguous(const velo_tensor_ref_t *t)
{
    return velo_tensor_contiguous(t->shape, t->strides, t->ndim);
}

/**
 * @brief Is @p t a FLAT BLOCK of any dtype -- rank 1, unit stride, so its
 *        `count` elements sit consecutively at `data + off * elemsize`?
 *
 * The rule an uncounted `@extern` `Array[T]` argument (VELO_EXTERN_ARRAY_PTR)
 * is checked by on both backends: `extern_marshal`'s arm
 * (src/velo/lang/extern_ffi.c) and the C backend's wrapper
 * (src/velo/lang/codegen_extern.c). A false answer is a FAULT there, for
 * @ref velo_tensor_ref_is_byte_block's reason: a bare pointer is a promise
 * that the elements are consecutive, which a strided view cannot keep.
 * The byte-block rule below is this one plus `dtype == U8`.
 */
static inline bool
velo_tensor_ref_is_flat_block(const velo_tensor_ref_t *t)
{
    return t != NULL && t->data != NULL && t->ndim == 1 && t->strides[0] == 1;
}

/**
 * @brief Is @p t a FLAT BYTE BUFFER — rank 1, dtype `U8`, unit stride, so its
 *        `count` bytes sit consecutively at `data + off`?
 *
 * THE ONE SPELLING OF THE RULE, and it has to be one because it is read at
 * FOUR sites across BOTH backends, two of which act on it in OPPOSITE ways
 * (G16 capability 2):
 *
 * - `nat_str`'s `Array[U8]` arm (src/velo/lang/native.c) and
 *   @ref velo_cgstr_from_u8_array (velo/lang/cgarray.h) — `str(bytes)`. Here
 *   a false answer is NOT a refusal: a read through strides still has a
 *   correct value, so these take the strided walk (@ref velo_tensor_lin) and
 *   this predicate only picks the one-addition fast path.
 * - `extern_marshal`'s `VELO_EXTERN_U8_BUF` arm (src/velo/lang/extern_ffi.c)
 *   and the `@extern` wrapper the C backend emits for the same parameter
 *   (src/velo/lang/codegen.c) — an `Array[U8]` crossing to C. Here a false
 *   answer IS a refusal, and a FAULT on both backends: the callee is handed a
 *   bare `uint8_t *` and a length, which is a promise about memory that a
 *   strided view cannot keep. (It degraded to an empty buffer until the C15
 *   review; that was a silent wrong answer, and "0 bytes moved" is
 *   indistinguishable from a peer that sent nothing.)
 *
 * A rank other than 1 cannot reach either pair through the checker — `str`
 * and the `@extern` boundary both admit only `Array[U8]`, which IS rank 1 —
 * so the rank test here is a belt, not the rule's substance.
 */
static inline bool
velo_tensor_ref_is_byte_block(const velo_tensor_ref_t *t)
{
    return velo_tensor_ref_is_flat_block(t) && t->dtype == VELO_DTYPE_U8;
}

/**
 * @brief The element offset of ROW-MAJOR logical position @p k in @p t.
 *
 * @p contig is `velo_tensor_ref_contiguous(t)`, computed once by the caller:
 * when it holds the answer is one addition, and when it does not the index is
 * unravelled against the shape and dotted with the strides. Row-major, so
 * position 0..n-1 walks the LAST axis fastest — which is what makes "logical
 * element order" a single definition shared by every kernel here and by the
 * emitter's fused loop.
 */
static inline int64_t
velo_tensor_lin(const velo_tensor_ref_t *t, int64_t k, bool contig)
{
    int64_t off = t->off;
    uint8_t i;
    if (contig) {
        return off + k;
    }
    /* TOTAL over the rank, `velo_tensor_elems`'s posture and the same clamp
     * `velo_tensor_contiguous` carries. Every kernel here has already refused
     * an out-of-range rank (its `velo_tensor_elems` answered -1, so no
     * iteration runs) — but this walk indexes two caller-owned vectors by a
     * `uint8_t` that could name axis 200, and a bound the reader has to
     * reconstruct from another function is not a bound. After the contiguous
     * fast path, so it costs the hot case nothing. */
    i = t->ndim > VELO_TENSOR_MAX_RANK ? (uint8_t)VELO_TENSOR_MAX_RANK
                                       : t->ndim;
    while (i > 0) {
        int64_t e;
        i--;
        e = t->shape[i];
        if (e <= 0) {
            /* An empty axis (or an illegal one) has no position to compute.
             * Unreachable: an empty tensor has 0 elements and an illegal shape
             * answered -1, so no iteration asks. WRITTEN rather than asserted
             * because the alternative is a modulo by zero. */
            return t->off;
        }
        off += (k % e) * t->strides[i];
        k /= e;
    }
    return off;
}

/** @brief Do @p a and @p b have the same dtype and the same shape? The
 * agreement every elementwise kernel is entitled to assume, tested anyway so
 * that a compiler bug is a refusal rather than a stray write. */
static inline bool
velo_tensor_ref_agrees(const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    if (a->dtype != b->dtype || a->ndim != b->ndim) {
        return false;
    }
    for (uint8_t i = 0; i < a->ndim; i++) {
        if (a->shape[i] != b->shape[i]) {
            return false;
        }
    }
    return true;
}

/**
 * @brief The BROADCAST result shape of @p a (rank @p an) against @p b
 *        (rank @p bn), written into @p out and @p out_ndim — or false when
 *        there is none.
 *
 * NUMPY'S RULE: the shapes align at their LAST axes, an axis the shorter
 * shape lacks counts as an extent of 1, and per axis an extent of exactly 1
 * STRETCHES to the other operand's while two equal extents pass; anything
 * else has no result shape. So `[n, k]` against `[k]` is `[n, k]`, and BOTH
 * operands may stretch: `[1, k] + [k, 1]` is `[k, k]`. The checker admits
 * equal ranks and a rank-1 operand against a rank-2 one today; this is the
 * whole rule, so widening the checker needs nothing here.
 *
 * THIS IS THE ONE SPELLING OF THE RESULT SHAPE, and it has to be one because
 * BOTH backends allocate the result block before the kernel runs —
 * `velo_lang_array_binop` (array.c) and @ref velo_cgtensor_binop (cgarray.h)
 * — and a second copy could allocate a block of a different shape from the
 * one the kernel then writes. The CHECKER computes the same shape a third
 * time, in types rather than in extents (typecheck_types.c's
 * `tensor_bcast_types`), because a static disagreement is a compile error
 * there; that copy is genuinely separate (it reasons about `_` too) and the
 * sweep's run-time pins are what hold them together.
 *
 * @return false when an axis pair is neither equal nor has a 1 on one side,
 *         or the rank is not a legal one. @p out is then UNSPECIFIED.
 */
static inline bool
velo_tensor_bcast_shape(int64_t *out, uint8_t *out_ndim, const int64_t *a,
                        uint8_t an, const int64_t *b, uint8_t bn)
{
    uint8_t n = an > bn ? an : bn;
    if (an == 0 || bn == 0 || n > VELO_TENSOR_MAX_RANK) {
        return false;
    }
    /* numpy's rule: the shapes align at their LAST axes; an axis the
     * shorter shape lacks is an extent of 1 there. */
    for (uint8_t k = 0; k < n; k++) {
        uint8_t i = (uint8_t)(n - 1 - k);
        int64_t x = k < an ? a[an - 1 - k] : 1;
        int64_t y = k < bn ? b[bn - 1 - k] : 1;
        // arms are the broadcast cases (equal, x-is-1, y-is-1), one explicit
        // arm per case; two take x
        // NOLINTNEXTLINE(bugprone-branch-clone)
        if (x == y) {
            out[i] = x;
        } else if (x == 1) {
            out[i] = y;
        } else if (y == 1) {
            out[i] = x;
        } else {
            return false;
        }
    }
    *out_ndim = n;
    return true;
}

/**
 * @brief Describe @p src AS IF it had @p out's shape — a STRIDE-0 VIEW over
 *        every axis it stretches.
 *
 * The stretch is not a copy and never could be: a stride of 0 makes every
 * position on that axis read the SAME element, which is exactly what "this
 * extent-1 axis repeats" means. @p shape_buf and @p stride_buf are the
 * caller's inline vectors, filled here and pointed at by @p dst — a ref only
 * ever BORROWS them (@ref velo_tensor_ref_t), so they must outlive the kernel
 * call that reads them.
 *
 * IT SUBSUMES @ref velo_tensor_ref_agrees rather than sitting beside it: an
 * axis whose extents are EQUAL keeps its own stride, so a same-shape operand
 * comes back bit-for-bit the ref it went in as (contiguity included, which is
 * what keeps @ref velo_tensor_lin's fast path and the accelerator's
 * contiguity precondition untouched on every program without a stretched
 * operand). A STRETCHED operand is never contiguous — `velo_tensor_contiguous`
 * skips only extent-1 axes, and a stretched axis has the OTHER operand's extent
 * — so `velo_tensor_accel_binop` declines it and the pure core runs, which is
 * the answer this file's whole contract is about.
 *
 * A @p src of LOWER rank aligns at @p out's last axes (the broadcast rule's
 * alignment): each leading axis it lacks is a stride-0 axis of @p out's
 * extent, and @p dst takes @p out's rank.
 *
 * @return false when the dtypes disagree, @p src outranks @p out, the rank is
 *         illegal, or an axis of @p src is neither @p out's extent nor 1 —
 *         the disagreement every caller turns into VELO_TENSOR_KERN_SHAPE.
 */
static inline bool
velo_tensor_ref_stretch(velo_tensor_ref_t *dst, int64_t *shape_buf,
                        int64_t *stride_buf, const velo_tensor_ref_t *src,
                        const velo_tensor_ref_t *out)
{
    uint8_t lead;
    if (src->dtype != out->dtype || src->ndim == 0 || src->ndim > out->ndim ||
        out->ndim > VELO_TENSOR_MAX_RANK) {
        return false;
    }
    /* A shorter src aligns at out's LAST axes; each leading axis it lacks
     * repeats it, a stride-0 axis of out's extent. */
    lead = (uint8_t)(out->ndim - src->ndim);
    for (uint8_t i = 0; i < out->ndim; i++) {
        shape_buf[i] = out->shape[i];
        if (i >= lead && src->shape[i - lead] == out->shape[i]) {
            stride_buf[i] = src->strides[i - lead];
        } else if (i < lead || src->shape[i - lead] == 1) {
            stride_buf[i] = 0; /* a missing axis or an extent of 1 repeats */
        } else {
            return false;
        }
    }
    *dst = *src;
    dst->shape = shape_buf;
    dst->strides = stride_buf;
    dst->ndim = out->ndim;
    return true;
}

/** @brief The guard's verdict as a kernel outcome. One place, so the two
 * vocabularies cannot drift. */
static inline velo_tensor_kern_t
velo_tensor_kern_of_trap(velo_lang_trap_t t)
{
    switch (t) {
    case VELO_LANG_TRAP_NAN:
        return VELO_TENSOR_KERN_NAN;
    case VELO_LANG_TRAP_INF:
        return VELO_TENSOR_KERN_INF;
    case VELO_LANG_TRAP_NONE:
    default:
        return VELO_TENSOR_KERN_OK;
    }
}

/* ------------------------------------------------------------------------ */
/* THE DELEGATION SEAM (T6-2).                                               */
/* ------------------------------------------------------------------------ */

/**
 * @brief Did a delegate answer, or must the caller run the pure core?
 *
 * `MISS` is 0 so "nobody handled it" is the zero value and the fall-through
 * arm below reads as a plain boolean, the @ref velo_tensor_kern_t posture.
 */
typedef enum velo_tensor_accel_t {
    VELO_TENSOR_ACCEL_MISS = 0, /**< not handled — run the pure core. */
    VELO_TENSOR_ACCEL_HIT /**< handled; `out` holds the finished answer. */
} velo_tensor_accel_t;

/**
 * @brief Offer `out = a <op> b` to whatever accelerated implementation this
 *        build has, and say whether it took it.
 *
 * DECLARED HERE, DEFINED IN `src/velo/lang/tensoraccel.c` — `pathlang.h`'s
 * arrangement, for a sharper version of its reason. A delegate needs a
 * LIBRARY'S HEADER (`<cblas.h>`), and this header is included verbatim by
 * every emitted program's translation unit on every user's machine; a
 * definition here would make the emitted C uncompilable on any box that lacks
 * the library, which is the configuration the whole optional-dependency
 * posture exists to support. So the emitted C names only this function, never
 * a library, and the header is needed only where velo itself is built.
 *
 * **ONE CALL SITE, and it is inside @ref velo_tensor_binop rather than in
 * either backend's caller.** Both backends funnel through that kernel — the VM
 * through `velo_lang_array_binop` (array.c) and the C backend through
 * `velo_cgtensor_binop` (cgarray.h) — so a single call there covers both by
 * construction, and there is no second copy for a later phase to drift from.
 * That is the one-core rule applied to the seam itself.
 *
 * **A DELEGATE MAY NOT CHANGE AN ANSWER.** The rule this seam ships under is
 * that installing a library changes the instruction, never the number
 * (`VELO_ARCH_POPCNT` is the tree's precedent). Everything the dispatch
 * refuses — a non-contiguous ref, a dtype it cannot map, an armed numerical
 * guard — it refuses because the pure core's answer there is a contract the
 * delegate cannot honour bit-for-bit. See tensoraccel.c for each condition and
 * the measurement behind it.
 */
velo_tensor_accel_t velo_tensor_accel_binop(velo_tensor_op_t op,
                                            const velo_tensor_ref_t *out,
                                            const velo_tensor_ref_t *a,
                                            const velo_tensor_ref_t *b);

/**
 * @brief Offer `out = a @ b` to this build's delegate, and say whether it took
 *        it — the seam's INEXACT half (T6-3, DEC-T6-2(b)/-3(b)).
 *
 * A SECOND ENTRY POINT RATHER THAN A FOURTH @ref velo_tensor_op_t, and the
 * reason is that the op enum is the ELEMENTWISE vocabulary: @ref
 * velo_tensor_scalar_f and @ref velo_tensor_scalar_i switch on it, and the
 * emitter's fused loop inlines those same two functions. A `MATMUL` member
 * would be a value every one of those switches must never see — a category
 * error at each read site, to save one parameter here. Everything else about
 * the seam is shared: one translation unit, one @ref
 * velo_tensor_accel_arm_name, one test-hook macro, one `--link-libs` row.
 *
 * **THIS ONE MAY CHANGE THE ANSWER, AND ONLY BEHIND AN EXPLICIT ACT.** Every
 * library matmul worth calling blocks and vectorises the reduction — that IS
 * the speedup — so it cannot reproduce the `k = 0 … K-1`-in-one-binary64 order
 * @ref velo_tensor_matmul specifies. DEC-T6-3(b) permits that *only* where the
 * program asked for it by name: `a.matmul(b)` passes @c may_delegate false and
 * never reaches here, and `a.matmul_accel(b)` passes true. The pure core's
 * exact pins are therefore untouched, and the delegated path is gated by
 * TOLERANCE (`test_tensoraccel_cblas.c`), never by equality.
 *
 * Called from exactly one site, inside @ref velo_tensor_matmul, for the same
 * one-funnel reason @ref velo_tensor_accel_binop is.
 */
velo_tensor_accel_t velo_tensor_accel_matmul(const velo_tensor_ref_t *out,
                                             const velo_tensor_ref_t *a,
                                             const velo_tensor_ref_t *b);

/* ------------------------------------------------------------------------ */
/* THE KERNELS.                                                              */
/* ------------------------------------------------------------------------ */

/**
 * @brief `out = a <op> b`, elementwise, over agreeing shapes and dtypes.
 *
 * Element order is row-major logical order, position 0 first, and the loop
 * STOPS at the first element the numerical guard refuses — so an armed run
 * leaves every later element unwritten, exactly as a refused `t[i] = v` leaves
 * its element unwritten. That stop is what makes the emitter's decision to run
 * the unfused form while the guard is armed a semantic equivalence rather than
 * an approximation.
 *
 * An EMPTY result (0 elements) is a legal shape and an OK no-op: `a + b` on
 * two empty tensors writes nothing and reports nothing; only an illegal shape
 * (`velo_tensor_elems` -1) or a disagreement is VELO_TENSOR_KERN_SHAPE.
 *
 * @return VELO_TENSOR_KERN_OK, or which refusal applied.
 */
static inline velo_tensor_kern_t
velo_tensor_binop(velo_tensor_op_t op, const velo_tensor_ref_t *out,
                  const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    int64_t ash[VELO_TENSOR_MAX_RANK];
    int64_t ast[VELO_TENSOR_MAX_RANK];
    int64_t bsh[VELO_TENSOR_MAX_RANK];
    int64_t bst[VELO_TENSOR_MAX_RANK];
    velo_tensor_ref_t sa;
    velo_tensor_ref_t sb;
    bool co, ca, cb;
    /* THE BROADCAST STRETCH REPLACES THE
     * PLAIN SHAPE-AGREEMENT TEST: it is that test plus the admitted
     * cases: an operand axis of extent 1, or an axis a lower-rank operand
     * lacks, becomes a STRIDE-0 axis of `out`'s extent. An operand that already
     * agrees is unchanged, so every program without a stretch walks exactly the
     * refs it otherwise would. `out` itself is never stretched — its shape IS
     * the result shape, computed by
     * @ref velo_tensor_bcast_shape in whichever backend allocated it. */
    if (n < 0 || !velo_tensor_ref_stretch(&sa, ash, ast, a, out) ||
        !velo_tensor_ref_stretch(&sb, bsh, bst, b, out)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    a = &sa;
    b = &sb;
    /* THE DELEGATION SEAM — offered only AFTER the agreement checks, so a
     * shape disagreement is still refused by the same total-posture arm on
     * every build. A delegate that answers has produced the pure core's own
     * result to the bit (tensoraccel.c), so `OK` here is not a weaker claim
     * than the loops below make. */
    if (velo_tensor_accel_binop(op, out, a, b) == VELO_TENSOR_ACCEL_HIT) {
        return VELO_TENSOR_KERN_OK;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    cb = velo_tensor_ref_contiguous(b);
    if (velo_dtype_class(out->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        for (int64_t k = 0; k < n; k++) {
            int dz = 0;
            double x = velo_dtype_load_f64(a->data, a->dtype,
                                           (size_t)velo_tensor_lin(a, k, ca));
            double y = velo_dtype_load_f64(b->data, b->dtype,
                                           (size_t)velo_tensor_lin(b, k, cb));
            /* `/ // %` CAN FAIL, so velo_tensor_chk_f dispatches them around
             * the total ops rather than folding them into them — see
             * velo_tensor_div_f. The check is BEFORE the numerical guard's, so
             * `1.0 / 0.0` reports "division by zero" and not "+Inf stored",
             * armed or not; that is the scalar operator's own order. */
            double v = velo_tensor_chk_f(op, x, y, &dz);
            velo_lang_trap_t t;
            if (dz != 0) {
                return velo_tensor_kern_of_zero(dz);
            }
            t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)velo_tensor_lin(out, k, co), v);
        }
        return VELO_TENSOR_KERN_OK;
    }
    for (int64_t k = 0; k < n; k++) {
        int dz = 0;
        int64_t v = velo_tensor_chk_i(
            op,
            velo_dtype_load_i64(a->data, a->dtype,
                                (size_t)velo_tensor_lin(a, k, ca)),
            velo_dtype_load_i64(b->data, b->dtype,
                                (size_t)velo_tensor_lin(b, k, cb)),
            &dz);
        if (dz != 0) {
            return velo_tensor_kern_of_zero(dz);
        }
        velo_dtype_store_i64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `out = a <op> s` — a tensor and ONE SCALAR, elementwise.
 *
 * @p s_right says which side the program wrote the scalar on, because two of
 * the four operators do not commute: `s_right` is true for `t - 1.0` and
 * `t / s`, false for `1.0 - t` and `1.0 / t`. ONE parameter rather than two
 * kernels, so the operand order cannot be spelled differently in the two
 * places that read it.
 *
 * **THE SCALAR IS NOT NARROWED TO THE TENSOR'S FORMAT, and that is the whole
 * rounding rule.** It arrives as the `double` the program's `float` already is
 * and participates at full precision, exactly as a loaded element does (every
 * load here widens EXACTLY); the single narrowing is the store. Pre-rounding
 * `0.1` to `F16` and widening it back would be a second rounding point, and
 * would make `t * 0.1` disagree with the fused spelling of the same chain —
 * the divergence class fuse.h exists to close.
 *
 * There is NO DELEGATION SEAM here: CBLAS's `?scal` is a scalar MULTIPLY only
 * (tensoraccel.c's census), so three of the four operators would have no arm
 * and the one that did would buy an in-place copy — the elementwise seam stays
 * `velo_tensor_accel_binop`'s ADD/SUB and nothing else.
 *
 * Order, stop rule and guard posture are @ref velo_tensor_binop's, unchanged.
 */
static inline velo_tensor_kern_t
velo_tensor_binop_sf(velo_tensor_op_t op, const velo_tensor_ref_t *out,
                     const velo_tensor_ref_t *a, double s, bool s_right)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    bool co, ca;
    if (n < 0 || !velo_tensor_ref_agrees(out, a)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    for (int64_t k = 0; k < n; k++) {
        int dz = 0;
        double e = velo_dtype_load_f64(a->data, a->dtype,
                                       (size_t)velo_tensor_lin(a, k, ca));
        double x = s_right ? e : s;
        double y = s_right ? s : e;
        double v = velo_tensor_chk_f(op, x, y, &dz);
        velo_lang_trap_t t;
        if (dz != 0) {
            return velo_tensor_kern_of_zero(dz);
        }
        t = velo_lang_trap_check(v);
        if (t != VELO_LANG_TRAP_NONE) {
            return velo_tensor_kern_of_trap(t);
        }
        velo_dtype_store_f64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/** @brief The integer-class twin of @ref velo_tensor_binop_sf: wrapping
 * two's-complement throughout, no numerical guard (no integer value is
 * non-finite) and no DIV / POW (`/` and `**` on an integer-dtype tensor are
 * compile errors, and a float scalar against an integer tensor is too — so this
 * kernel's scalar is always an `int`). */
static inline velo_tensor_kern_t
velo_tensor_binop_si(velo_tensor_op_t op, const velo_tensor_ref_t *out,
                     const velo_tensor_ref_t *a, int64_t s, bool s_right)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    bool co, ca;
    if (n < 0 || !velo_tensor_ref_agrees(out, a)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    for (int64_t k = 0; k < n; k++) {
        int dz = 0;
        int64_t e = velo_dtype_load_i64(a->data, a->dtype,
                                        (size_t)velo_tensor_lin(a, k, ca));
        int64_t v =
            velo_tensor_chk_i(op, s_right ? e : s, s_right ? s : e, &dz);
        if (dz != 0) {
            return velo_tensor_kern_of_zero(dz);
        }
        velo_dtype_store_i64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/** @brief `out = relu(a)`, elementwise. Same order, same stop rule, same
 * agreement requirement as velo_tensor_binop. */
static inline velo_tensor_kern_t
velo_tensor_relu(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    bool co, ca;
    if (n < 0 || !velo_tensor_ref_agrees(out, a)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    if (velo_dtype_class(out->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        for (int64_t k = 0; k < n; k++) {
            double v = velo_tensor_relu_f(velo_dtype_load_f64(
                a->data, a->dtype, (size_t)velo_tensor_lin(a, k, ca)));
            velo_lang_trap_t t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)velo_tensor_lin(out, k, co), v);
        }
        return VELO_TENSOR_KERN_OK;
    }
    for (int64_t k = 0; k < n; k++) {
        int64_t v = velo_tensor_relu_i(velo_dtype_load_i64(
            a->data, a->dtype, (size_t)velo_tensor_lin(a, k, ca)));
        velo_dtype_store_i64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/** @brief `out = abs(a)`, elementwise. Same order, same stop rule, same
 * agreement requirement as velo_tensor_binop. */
static inline velo_tensor_kern_t
velo_tensor_abs(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    bool co, ca;
    if (n < 0 || !velo_tensor_ref_agrees(out, a)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    if (velo_dtype_class(out->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        for (int64_t k = 0; k < n; k++) {
            double v = velo_tensor_abs_f(velo_dtype_load_f64(
                a->data, a->dtype, (size_t)velo_tensor_lin(a, k, ca)));
            velo_lang_trap_t t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)velo_tensor_lin(out, k, co), v);
        }
        return VELO_TENSOR_KERN_OK;
    }
    for (int64_t k = 0; k < n; k++) {
        int64_t v = velo_tensor_abs_i(velo_dtype_load_i64(
            a->data, a->dtype, (size_t)velo_tensor_lin(a, k, ca)));
        velo_dtype_store_i64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/** @brief `out = <unaryfn>(a)`, elementwise — the FLOAT-ONLY twin of
 * @ref velo_tensor_relu just above (which has both a float and an integer
 * arm; this has only the float one, because the checker never admits an
 * integer-dtype receiver to any of the four transcendentals — see
 * @ref velo_tensor_unary_f's own doc). Same order, same stop rule, same
 * agreement requirement as every kernel in this file. */
static inline velo_tensor_kern_t
velo_tensor_unaryfn(velo_tensor_unary_op_t op, const velo_tensor_ref_t *out,
                    const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    bool co, ca;
    if (n < 0 || !velo_tensor_ref_agrees(out, a)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    co = velo_tensor_ref_contiguous(out);
    ca = velo_tensor_ref_contiguous(a);
    for (int64_t k = 0; k < n; k++) {
        double v = velo_tensor_unary_f(
            op, velo_dtype_load_f64(a->data, a->dtype,
                                    (size_t)velo_tensor_lin(a, k, ca)));
        velo_lang_trap_t t = velo_lang_trap_check(v);
        if (t != VELO_LANG_TRAP_NONE) {
            return velo_tensor_kern_of_trap(t);
        }
        velo_dtype_store_f64(out->data, out->dtype,
                             (size_t)velo_tensor_lin(out, k, co), v);
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `out = a @ b` — the textbook 2-D matrix product, or with a rank-1
 *        @p b and @p out the matrix-vector product `[M, K] @ [K] = [M]`.
 *
 * Shapes are `a[M, K]`, `b[K, N]`, `out[M, N]` (or `b[K]`, `out[M]`, read
 * as one-column matrices), all one dtype; the checker
 * proves every one of those, so a disagreement here is a compiler bug and gets
 * the total-posture refusal.
 *
 * **THE ACCUMULATION ORDER IS PART OF THE CONTRACT.** Each output element is
 * `sum over k = 0, 1, … K-1`, in that order, accumulated in ONE binary64 (or
 * one wrapping `int64_t`) and narrowed to the storage format exactly ONCE, at
 * the store. That matters because the widened read is exact: an `F16` matmul
 * therefore accumulates in full binary64 and rounds once, rather than rounding
 * K times, and a reordered or blocked kernel would give different low bits.
 * `tensor_kernels_f16_accumulation` pins a case whose answer changes if the
 * order does.
 *
 * The output elements themselves are written in row-major order, which is what
 * decides WHICH element an armed guard reports first.
 *
 * **@p may_delegate IS THE WHOLE DIFFERENCE BETWEEN THE TWO SURFACE NAMES**
 * (T6-3). `a.matmul(b)` passes false and gets the loop below and nothing else —
 * byte for byte the kernel that shipped in T5, contract and pins intact.
 * `a.matmul_accel(b)` passes true, which is the explicit act DEC-T6-2(b)
 * requires before @ref velo_tensor_accel_matmul may answer in the pure core's
 * place. ONE kernel with a flag rather than two kernels: a second copy is the
 * shape the whole `tensorkern.h` split exists to prevent, and with no delegate
 * installed the flag changes nothing at all — which is why the parity case can
 * pin `matmul_accel == matmul` on both backends.
 */
static inline velo_tensor_kern_t
velo_tensor_matmul(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                   const velo_tensor_ref_t *b, bool may_delegate)
{
    int64_t m;
    int64_t k;
    int64_t n;
    bool isf;
    if (a->ndim == 2 && b->ndim == 1 && out->ndim == 1) {
        /* THE MATRIX-VECTOR PRODUCT is the matrix product with `b` and `out`
         * read as one-column matrices: the same loop, the same order, the
         * same delegate. */
        int64_t bsh[2] = {b->shape[0], 1};
        int64_t bst[2] = {b->strides[0], 1};
        int64_t osh[2] = {out->shape[0], 1};
        int64_t ost[2] = {out->strides[0], 1};
        velo_tensor_ref_t bc = *b;
        velo_tensor_ref_t oc = *out;
        bc.shape = bsh;
        bc.strides = bst;
        bc.ndim = 2;
        oc.shape = osh;
        oc.strides = ost;
        oc.ndim = 2;
        return velo_tensor_matmul(&oc, a, &bc, may_delegate);
    }
    if (out->ndim != 2 || a->ndim != 2 || b->ndim != 2 ||
        a->dtype != out->dtype || b->dtype != out->dtype ||
        a->shape[0] != out->shape[0] || b->shape[1] != out->shape[1] ||
        a->shape[1] != b->shape[0] ||
        velo_tensor_elems(out->shape, out->ndim) < 0) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    /* THE DELEGATION SEAM — after the agreement checks, so a shape
     * disagreement is refused by the same total-posture arm on every build and
     * under either surface name, exactly as velo_tensor_binop offers its own.
     */
    if (may_delegate &&
        velo_tensor_accel_matmul(out, a, b) == VELO_TENSOR_ACCEL_HIT) {
        return VELO_TENSOR_KERN_OK;
    }
    m = out->shape[0];
    n = out->shape[1];
    k = a->shape[1];
    isf = velo_dtype_class(out->dtype) == VELO_DTYPE_CLASS_FLOAT;
    for (int64_t i = 0; i < m; i++) {
        for (int64_t j = 0; j < n; j++) {
            int64_t oo = out->off + i * out->strides[0] + j * out->strides[1];
            if (isf) {
                double acc = 0.0;
                velo_lang_trap_t t;
                for (int64_t p = 0; p < k; p++) {
                    acc += velo_dtype_load_f64(a->data, a->dtype,
                                               (size_t)(a->off +
                                                        i * a->strides[0] +
                                                        p * a->strides[1])) *
                           velo_dtype_load_f64(b->data, b->dtype,
                                               (size_t)(b->off +
                                                        p * b->strides[0] +
                                                        j * b->strides[1]));
                }
                t = velo_lang_trap_check(acc);
                if (t != VELO_LANG_TRAP_NONE) {
                    return velo_tensor_kern_of_trap(t);
                }
                velo_dtype_store_f64(out->data, out->dtype, (size_t)oo, acc);
            } else {
                int64_t acc = 0;
                for (int64_t p = 0; p < k; p++) {
                    acc = velo_lang_iadd(
                        acc,
                        velo_lang_imul(velo_dtype_load_i64(
                                           a->data, a->dtype,
                                           (size_t)(a->off + i * a->strides[0] +
                                                    p * a->strides[1])),
                                       velo_dtype_load_i64(
                                           b->data, b->dtype,
                                           (size_t)(b->off + p * b->strides[0] +
                                                    j * b->strides[1]))));
                }
                velo_dtype_store_i64(out->data, out->dtype, (size_t)oo, acc);
            }
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief The sum of every element of @p a, as a `double`.
 *
 * **THE ACCUMULATION ORDER IS PART OF THE CONTRACT**: row-major logical element
 * order, positions 0, 1, … n-1, into ONE binary64 starting at +0.0. Nothing is
 * narrowed — the result is velo's ordinary `float`, so an `F16` tensor's sum is
 * the exactly-rounded binary64 sum of its exactly-widened elements, not a
 * running F16 total.
 *
 * NOT GUARDED. Nothing is stored into a tensor, so there is no element for a
 * fault to be about; a non-finite sum reaches the program as an ordinary
 * `float` and traps at whatever store it eventually reaches, which is where the
 * guard's positioned report is actually useful.
 */
static inline double
velo_tensor_sum_f(const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(a->shape, a->ndim);
    bool ca = velo_tensor_ref_contiguous(a);
    double acc = 0.0;
    for (int64_t k = 0; k < n; k++) {
        acc += velo_dtype_load_f64(a->data, a->dtype,
                                   (size_t)velo_tensor_lin(a, k, ca));
    }
    return acc;
}

/** @brief The sum of every element of an integer-class @p a, WRAPPING, in the
 * same row-major logical order. */
static inline int64_t
velo_tensor_sum_i(const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(a->shape, a->ndim);
    bool ca = velo_tensor_ref_contiguous(a);
    int64_t acc = 0;
    for (int64_t k = 0; k < n; k++) {
        acc = velo_lang_iadd(
            acc, velo_dtype_load_i64(a->data, a->dtype,
                                     (size_t)velo_tensor_lin(a, k, ca)));
    }
    return acc;
}

/**
 * @brief `t.mean()` — the full reduce, `sum()/count`, as a `double`.
 *
 * ONE division, applied to @ref velo_tensor_sum_f's own binary64 accumulator
 * — so `t.mean()` and `sum(t) / float(len_total(t))` (the explicit form
 * written against the SAME accumulator) are bit-identical, and a caller that
 * divides a second time, or accumulates per-element instead, is not. FLOAT-
 * CLASS ONLY at the call site (`check_tensor_kernel`, typecheck_call.c) — the
 * same refusal `/` and the four transcendentals already have — so this
 * function is never reached with an integer-class @p a.
 *
 * The mean of an EMPTY tensor is NaN, numpy's answer and the debugger
 * statistics' (`velo_lang_array_stats`: no element to answer about); written
 * explicitly rather than left to a 0.0 / 0.0.
 */
static inline double
velo_tensor_mean_f(const velo_tensor_ref_t *a)
{
    int64_t n = velo_tensor_elems(a->shape, a->ndim);
    if (n <= 0) {
        return (double)NAN;
    }
    return velo_tensor_sum_f(a) / (double)n;
}

/**
 * @brief `t.sum(axis=k)` / `t.mean(axis=k)` — a RANK-2 reduction along one
 *        axis into @p out, a rank-1 ref of the OTHER axis's extent.
 *
 * `axis == 0` reduces axis 0 (the rows), leaving one result per COLUMN —
 * `out`'s extent is @p a's column count; `axis == 1` reduces axis 1 (the
 * columns), leaving one result per ROW. Indexed directly through @p a's own
 * `shape`/`strides` rather than through @ref velo_tensor_lin, which is what
 * makes a STRIDED source (a row view, a transposed base)
 * fall out for free: there is no flat index to be wrong about.
 *
 * **THE ACCUMULATION ORDER IS PART OF THE CONTRACT**, `velo_tensor_sum_f`'s
 * own rule applied per output element: for a fixed kept-axis position, the
 * reduced axis is walked 0, 1, … extent-1, into ONE binary64 (or one
 * wrapping `int64_t`), narrowed to the storage format exactly ONCE at the
 * store. @p want_mean divides that SAME accumulator by the reduced axis's
 * extent, once, before the single narrowing store — so `sum(axis=)` and
 * `mean(axis=)` differ in nothing but that one division, exactly as
 * @ref velo_tensor_mean_f and @ref velo_tensor_sum_f differ for the full
 * reduce. Output elements are written in increasing kept-axis order, which
 * is what decides which element an armed numerical guard reports first.
 *
 * FLOAT-CLASS ONLY when @p want_mean is true — the checker's own refusal
 * (`check_tensor_kernel`) keeps an integer-dtype `mean(axis=)` from ever
 * reaching here; @p want_mean false (`sum(axis=)`) runs on both classes,
 * mirroring the full reduce's own duality.
 *
 * @p axis outside `{0, 1}` is @ref VELO_TENSOR_KERN_SHAPE — a COMPILE error
 * for a literal axis (`check_tensor_kernel`) and the reachable RUN-TIME fault
 * for a non-literal one (the dynamic-extent posture: a value
 * the checker cannot see is a positioned fault, not a compiler bug).
 */
static inline velo_tensor_kern_t
velo_tensor_reduce_axis(const velo_tensor_ref_t *out,
                        const velo_tensor_ref_t *a, int64_t axis,
                        bool want_mean)
{
    int64_t rows;
    int64_t cols;
    int64_t kept_n;
    int64_t reduce_n;
    bool isf;
    if (a->ndim != 2 || out->ndim != 1 || (axis != 0 && axis != 1) ||
        a->dtype != out->dtype) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    rows = a->shape[0];
    cols = a->shape[1];
    kept_n = axis == 0 ? cols : rows;
    reduce_n = axis == 0 ? rows : cols;
    if (out->shape[0] != kept_n || velo_tensor_elems(a->shape, 2) < 0 ||
        velo_tensor_elems(out->shape, 1) < 0) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    isf = velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT;
    for (int64_t p = 0; p < kept_n; p++) {
        int64_t oo = out->off + p * out->strides[0];
        if (isf) {
            double acc = 0.0;
            velo_lang_trap_t t;
            for (int64_t r = 0; r < reduce_n; r++) {
                int64_t i = axis == 0 ? r : p;
                int64_t j = axis == 0 ? p : r;
                acc += velo_dtype_load_f64(
                    a->data, a->dtype,
                    (size_t)(a->off + i * a->strides[0] + j * a->strides[1]));
            }
            if (want_mean) {
                /* an empty reduced axis has no mean: NaN, the full mean's
                 * answer, which an armed guard then refuses at the store */
                acc = reduce_n > 0 ? acc / (double)reduce_n : (double)NAN;
            }
            t = velo_lang_trap_check(acc);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype, (size_t)oo, acc);
        } else {
            int64_t acc = 0;
            for (int64_t r = 0; r < reduce_n; r++) {
                int64_t i = axis == 0 ? r : p;
                int64_t j = axis == 0 ? p : r;
                acc = velo_lang_iadd(
                    acc,
                    velo_dtype_load_i64(a->data, a->dtype,
                                        (size_t)(a->off + i * a->strides[0] +
                                                 j * a->strides[1])));
            }
            velo_dtype_store_i64(out->data, out->dtype, (size_t)oo, acc);
        }
    }
    return VELO_TENSOR_KERN_OK;
}

#endif /* VELO_LANG_TENSORKERN_H */
