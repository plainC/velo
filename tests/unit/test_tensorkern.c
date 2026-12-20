/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_tensorkern.c
 * @brief `velo/lang/tensorkern.h` — the T5 compute core, against INDEPENDENT
 *        expectations.
 *
 * THIS FILE EXISTS BECAUSE PARITY CANNOT DO ITS JOB HERE, and that is the #12
 * caveat stated as a test plan rather than as a warning. Both backends call
 * the code below, so a codegen-parity case runs one implementation twice and
 * diffs it against itself: every wrong answer it could have is a wrong answer
 * on both sides, and the diff comes back clean. The parity suite still earns
 * its place — it proves the two backends REACH the core the same way — but the
 * answers have to be pinned somewhere the core did not compute them.
 *
 * So every expectation here is hand-computed, and the two that are not obvious
 * are the ones the file is really for:
 *
 * - **The accumulation order is a CONTRACT, and both pins would fail if it
 *   changed.** `test_tensorkern_matmul_f16_rounds_once` uses a K where
 *   rounding after every step gives 2048 and rounding once at the store gives
 *   2052 — so "accumulate in binary64, narrow at the store" is measured rather
 *   than described. `test_tensorkern_sum_order` does the same for the reduce
 *   with a value whose sum is 0.0 in row-major order and 1.0 backwards.
 * - **`relu` PROPAGATES A NaN**, because `x > 0.0` is false for one and the
 *   naive spelling would silently delete the exact value the numerical guard
 *   exists to catch.
 *
 * EVERY `velo_tensor_matmul` CALL HERE PASSES `may_delegate = false`, and that
 * is the point rather than boilerplate (T6-3): false is what `a.matmul(b)`
 * passes, so these pins say in their own arguments which of the two surface
 * names they are the contract for. `a.matmul_accel(b)` passes true and is
 * allowed to answer differently in the low bits — its gate is a TOLERANCE, in
 * `test_tensoraccel_cblas.c`, and it can never make these expectations move.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/dtype.h"
#include "velo/lang/tensorkern.h"
#include "velo/lang/tensorkern_nn.h"
#include "velo/lang/trap.h"

#include "unity.h"

/* A block big enough for every case here, per operand. Raw bytes, so one
 * buffer serves any dtype. */
#define TK_CAP 256

typedef struct {
    unsigned char bytes[TK_CAP];
    int64_t shape[VELO_TENSOR_MAX_RANK];
    int64_t strides[VELO_TENSOR_MAX_RANK];
    velo_tensor_ref_t ref;
} tk_block_t;

/* A zero-filled, contiguous block of @p shape in @p d. */
static void
tk_make(tk_block_t *b, velo_dtype_t d, const int64_t *shape, uint8_t ndim)
{
    memset(b->bytes, 0, sizeof b->bytes);
    for (uint8_t i = 0; i < ndim; i++) {
        b->shape[i] = shape[i];
    }
    velo_tensor_row_major_strides(b->shape, ndim, b->strides);
    b->ref.data = b->bytes;
    b->ref.shape = b->shape;
    b->ref.strides = b->strides;
    b->ref.off = 0;
    b->ref.dtype = d;
    b->ref.ndim = ndim;
}

/* Fill a contiguous block from a plain C array, in row-major order. */
static void
tk_fill_f(tk_block_t *b, const double *v, int64_t n)
{
    for (int64_t i = 0; i < n; i++) {
        velo_dtype_store_f64(b->bytes, b->ref.dtype, (size_t)i, v[i]);
    }
}

static double
tk_at_f(const tk_block_t *b, int64_t k)
{
    return velo_dtype_load_f64(b->bytes, b->ref.dtype, (size_t)k);
}

/* EXACT float equality, by bit pattern — Unity's double assertions are
 * compiled out in this build (`UNITY_EXCLUDE_DOUBLE`), and every expectation
 * in this file is an exact value anyway. Comparing the encodings also keeps
 * +0.0 and -0.0 apart, which matters for `relu`. */
#define TK_EQ_F(expected, actual)                                              \
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(expected),                     \
                            velo_dtype_f64_bits(actual))

void
setUp(void)
{
    velo_lang_set_trap_numeric_enabled(false);
}

void
tearDown(void)
{
    velo_lang_set_trap_numeric_enabled(false);
}

/* --- elementwise ------------------------------------------------------- */

static void
test_tensorkern_binop_float(void)
{
    const int64_t shape[2] = {2, 3};
    const double av[6] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    const double bv[6] = {10.0, 20.0, 30.0, 40.0, 50.0, 60.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 2);
    tk_make(&b, VELO_DTYPE_F64, shape, 2);
    tk_make(&o, VELO_DTYPE_F64, shape, 2);
    tk_fill_f(&a, av, 6);
    tk_fill_f(&b, bv, 6);

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(11.0, tk_at_f(&o, 0));
    TK_EQ_F(66.0, tk_at_f(&o, 5));

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_SUB, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(-9.0, tk_at_f(&o, 0));
    TK_EQ_F(-54.0, tk_at_f(&o, 5));

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(10.0, tk_at_f(&o, 0));
    TK_EQ_F(360.0, tk_at_f(&o, 5));
}

static void
test_tensorkern_binop_int_wraps(void)
{
    const int64_t shape[1] = {2};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_I16, shape, 1);
    tk_make(&b, VELO_DTYPE_I16, shape, 1);
    tk_make(&o, VELO_DTYPE_I16, shape, 1);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I16, 0, 30000);
    velo_dtype_store_i64(b.bytes, VELO_DTYPE_I16, 0, 30000);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I16, 1, -7);
    velo_dtype_store_i64(b.bytes, VELO_DTYPE_I16, 1, 3);

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, &b.ref));
    /* 60000 does not fit an I16; the store WRAPS two's complement — dtype.h's
     * contract, and velo's own `int` rule, not a saturation. */
    TEST_ASSERT_EQUAL_INT64(60000 - 65536,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I16, 0));
    TEST_ASSERT_EQUAL_INT64(-4,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I16, 1));
}

static void
test_tensorkern_relu_propagates_nan(void)
{
    const int64_t shape[1] = {4};
    tk_block_t a, o;
    double neg_inf;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    neg_inf = velo_dtype_f64_from_bits(UINT64_C(0xfff0000000000000));
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 2.5);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 1, -2.5);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 2, neg_inf);
    velo_dtype_store_f64(
        a.bytes, VELO_DTYPE_F64, 3,
        velo_dtype_f64_from_bits(UINT64_C(0x7ff8000000000000)));

    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_relu(&o.ref, &a.ref));
    TK_EQ_F(2.5, tk_at_f(&o, 0));
    TK_EQ_F(0.0, tk_at_f(&o, 1));
    /* -Inf clamps to +0.0 — that IS what clamping at zero means. */
    TK_EQ_F(0.0, tk_at_f(&o, 2));
    /* …but a NaN is NOT clamped: `x > 0.0` is false for a NaN, so the naive
     * spelling would write 0.0 and delete the value the guard hunts. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_NAN,
                          velo_lang_trap_classify(tk_at_f(&o, 3)));
}

static void
test_tensorkern_abs_both_arms(void)
{
    const int64_t shape[1] = {4};
    tk_block_t a, o, ia, io;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -2.5);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 1, -0.0);
    velo_dtype_store_f64(
        a.bytes, VELO_DTYPE_F64, 2,
        velo_dtype_f64_from_bits(UINT64_C(0xfff0000000000000)));
    velo_dtype_store_f64(
        a.bytes, VELO_DTYPE_F64, 3,
        velo_dtype_f64_from_bits(UINT64_C(0x7ff8000000000000)));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK, velo_tensor_abs(&o.ref, &a.ref));
    TK_EQ_F(2.5, tk_at_f(&o, 0));
    /* the sign of a zero goes, an infinity loses its sign, a NaN stays one */
    TK_EQ_F(0.0, tk_at_f(&o, 1));
    TK_EQ_F(velo_dtype_f64_from_bits(UINT64_C(0x7ff0000000000000)),
            tk_at_f(&o, 2));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_NAN,
                          velo_lang_trap_classify(tk_at_f(&o, 3)));

    tk_make(&ia, VELO_DTYPE_I8, shape, 1);
    tk_make(&io, VELO_DTYPE_I8, shape, 1);
    velo_dtype_store_i64(ia.bytes, VELO_DTYPE_I8, 0, -5);
    velo_dtype_store_i64(ia.bytes, VELO_DTYPE_I8, 1, 7);
    velo_dtype_store_i64(ia.bytes, VELO_DTYPE_I8, 2, -128);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_abs(&io.ref, &ia.ref));
    TEST_ASSERT_EQUAL_INT64(5, velo_dtype_load_i64(io.bytes, VELO_DTYPE_I8, 0));
    TEST_ASSERT_EQUAL_INT64(7, velo_dtype_load_i64(io.bytes, VELO_DTYPE_I8, 1));
    /* abs(-128) is 128 as an int and wraps back at the I8 store */
    TEST_ASSERT_EQUAL_INT64(-128,
                            velo_dtype_load_i64(io.bytes, VELO_DTYPE_I8, 2));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, velo_tensor_abs_i(INT64_MIN));
}

/* --- the four transcendental kernels (gitea #117, classifier slice C4) -- */

static void
test_tensorkern_unaryfn_hand_computed(void)
{
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);

    /* exp(0) = 1, exactly — an IEEE identity, not a libm quirk. */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_EXP, &o.ref, &a.ref));
    TK_EQ_F(1.0, tk_at_f(&o, 0));

    /* log(exp(1)) = 1 exactly on this platform's libm (independently
     * verified with a standalone probe against the SAME `exp`/`log` this
     * kernel calls — the round-trip identity is the hand-computed
     * expectation, not a re-run of the kernel against itself). */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_EXP, &o.ref, &a.ref));
    TK_EQ_F(2.718281828459045235360287471352662497757, tk_at_f(&o, 0));
    memcpy(a.bytes, o.bytes, sizeof a.bytes);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
    TK_EQ_F(1.0, tk_at_f(&o, 0));

    /* log(1) = 0, exactly. */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
    TK_EQ_F(0.0, tk_at_f(&o, 0));

    /* sigmoid(0) = 1 / (1 + exp(0)) = 1/2, exactly. */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SIGMOID, &o.ref, &a.ref));
    TK_EQ_F(0.5, tk_at_f(&o, 0));

    /* tanh(0) = 0, exactly. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_TANH, &o.ref, &a.ref));
    TK_EQ_F(0.0, tk_at_f(&o, 0));
}

static void
test_tensorkern_sigmoid_extremes_are_stable(void)
{
    /* THE TEETH FOR THE STABLE FORM. For `x >= 0` a naive
     * `1.0 / (1.0 + exp(-x))` is the IDENTICAL expression this kernel
     * computes, so `x = 100` cannot distinguish them — it is here for
     * coverage of the positive branch. The two forms diverge at `x < 0`: the
     * naive route computes `exp(-x)` (a HUGE positive argument, eventually
     * overflowing to +Inf past ~-709.78) and forms `1/(1+huge)`, which loses
     * precision a direct `tiny/(1+tiny)` (this kernel's route) preserves.
     * IEEE guarantees `1/(1+Inf) = 0.0` even past the overflow point, so
     * NEITHER form ever answers NaN or a wrong value at any `x` — this is a
     * PRECISION pin, not an overflow-avoidance one, and the numerical guard
     * (armed here for COVERAGE, proving it does not spuriously trip) checks
     * only the FINAL stored value, which is finite either way and so cannot
     * be what catches a naive route. What DOES catch it: at `x = -100`, in
     * full binary64 with nothing narrowed, the two forms disagree in the
     * LAST BIT — `test_tensorkern_unaryfn_f16_rounds_once`'s neighbor pins
     * this exact value below. */
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    velo_lang_set_trap_numeric_enabled(true);

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 100.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SIGMOID, &o.ref, &a.ref));
    /* 1 + exp(-100) rounds to exactly 1.0 in binary64 (exp(-100) is far
     * below 1.0's ULP), so sigmoid(100) is exactly 1.0. */
    TK_EQ_F(1.0, tk_at_f(&o, 0));

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -100.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SIGMOID, &o.ref, &a.ref));
    /* exp(-100) / (1 + exp(-100)) ~= exp(-100), independently probed against
     * the SAME libm `exp` this kernel calls (a standalone C program, not this
     * suite). */
    TK_EQ_F(3.7200759760208359629e-44, tk_at_f(&o, 0));
}

static void
test_tensorkern_tanh_extremes(void)
{
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 100.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_TANH, &o.ref, &a.ref));
    TK_EQ_F(1.0, tk_at_f(&o, 0));

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -100.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_TANH, &o.ref, &a.ref));
    TK_EQ_F(-1.0, tk_at_f(&o, 0));
}

/* `erf` and `gelu` (gitea #956 K1): exact points, and gelu(-inf) is nan
 * (`-inf * 0`, torch's answer too), which an armed guard reports. */
static void
test_tensorkern_erf_gelu(void)
{
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_ERF, &o.ref, &a.ref));
    TK_EQ_F(0.0, tk_at_f(&o, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_GELU, &o.ref, &a.ref));
    TK_EQ_F(0.0, tk_at_f(&o, 0));

    /* gelu(1) = 0.5 * (1 + erf(1 / sqrt(2))), the reference's own value */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_GELU, &o.ref, &a.ref));
    TK_EQ_F(0.841344746068543, tk_at_f(&o, 0));

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -INFINITY);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_ERF, &o.ref, &a.ref));
    TK_EQ_F(-1.0, tk_at_f(&o, 0));
    velo_lang_set_trap_numeric_enabled(true);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_NAN,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_GELU, &o.ref, &a.ref));
}

/* The libm rows (gitea #1889): exact points, IEEE's domain answers, and the
 * armed guard reporting them. */
static void
test_tensorkern_libm_rows(void)
{
    static const struct {
        velo_tensor_unary_op_t op;
        double x;
        double want;
    } pts[] = {
        {VELO_TENSOR_UNARY_SQRT, 9.0, 3.0},
        {VELO_TENSOR_UNARY_LOG2, 8.0, 3.0},
        {VELO_TENSOR_UNARY_LOG10, 1000.0, 3.0},
        {VELO_TENSOR_UNARY_LOG1P, 0.0, 0.0},
        {VELO_TENSOR_UNARY_EXPM1, 0.0, 0.0},
        {VELO_TENSOR_UNARY_EXP2, 10.0, 1024.0},
        {VELO_TENSOR_UNARY_SIN, 0.0, 0.0},
        {VELO_TENSOR_UNARY_COS, 0.0, 1.0},
        {VELO_TENSOR_UNARY_TAN, 0.0, 0.0},
        {VELO_TENSOR_UNARY_ASIN, 1.0, 1.5707963267948966},
        {VELO_TENSOR_UNARY_ACOS, 1.0, 0.0},
        {VELO_TENSOR_UNARY_ATAN, 0.0, 0.0},
        {VELO_TENSOR_UNARY_SINH, 0.0, 0.0},
        {VELO_TENSOR_UNARY_COSH, 0.0, 1.0},
        {VELO_TENSOR_UNARY_FLOOR, -2.5, -3.0},
        {VELO_TENSOR_UNARY_CEIL, -2.5, -2.0},
        {VELO_TENSOR_UNARY_TRUNC, -2.5, -2.0},
        {VELO_TENSOR_UNARY_RSQRT, 4.0, 0.5},
        {VELO_TENSOR_UNARY_SQUARE, -3.0, 9.0},
        {VELO_TENSOR_UNARY_SIGN, -7.0, -1.0},
        {VELO_TENSOR_UNARY_ROUND, 2.5, 2.0},
        {VELO_TENSOR_UNARY_ROUND, 3.5, 4.0},
        {VELO_TENSOR_UNARY_SILU, 0.0, 0.0},
        {VELO_TENSOR_UNARY_SOFTPLUS, 30.0, 30.0},
    };
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
        velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, pts[i].x);
        TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                              velo_tensor_unaryfn(pts[i].op, &o.ref, &a.ref));
        TK_EQ_F(pts[i].want, tk_at_f(&o, 0));
    }

    /* a tiny argument keeps its digits: the naive forms are 0 or off */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 1e-10);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_EXPM1, &o.ref, &a.ref));
    TEST_ASSERT_TRUE(fabs(tk_at_f(&o, 0) - 1.00000000005e-10) < 1e-25);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG1P, &o.ref, &a.ref));
    TEST_ASSERT_TRUE(fabs(tk_at_f(&o, 0) - 9.9999999995e-11) < 1e-25);

    /* domain answers store as IEEE's, and an armed guard reports them */
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SQRT, &o.ref, &a.ref));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_NAN,
                          velo_lang_trap_classify(tk_at_f(&o, 0)));
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG2, &o.ref, &a.ref));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_INF,
                          velo_lang_trap_classify(tk_at_f(&o, 0)));
    velo_lang_set_trap_numeric_enabled(true);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_INF,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG2, &o.ref, &a.ref));
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_NAN,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SQRT, &o.ref, &a.ref));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_NAN,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG10, &o.ref, &a.ref));
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, INFINITY);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_NAN,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_SIN, &o.ref, &a.ref));
}

static void
test_tensorkern_log_zero_and_negative(void)
{
    /* `log(0.0)` is `-inf` and `log(negative)` is `nan`, PER IEEE, WITH NO
     * FAULT — the kernel's own doc states this is legal by construction,
     * unlike `/`'s zero-divisor fault. Disarmed, both store cleanly; armed,
     * the numerical guard still fires on the STORE, exactly as it does for
     * any other kernel's non-finite result. */
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_INF,
                          velo_lang_trap_classify(tk_at_f(&o, 0)));

    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_NAN,
                          velo_lang_trap_classify(tk_at_f(&o, 0)));

    velo_lang_set_trap_numeric_enabled(true);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 0.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_INF,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, -1.0);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_NAN,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_LOG, &o.ref, &a.ref));
}

static void
test_tensorkern_unaryfn_f16_rounds_once(void)
{
    /* THE SAME CONTRACT `test_tensorkern_matmul_f16_rounds_once` pins for
     * matmul: compute in binary64, narrow to the storage format exactly ONCE
     * at the store. Verified here by comparing the kernel's F16 answer
     * against separately narrowing the SAME binary64 result computed by hand
     * — if the kernel rounded twice (e.g. through an F32 intermediate) the
     * two would disagree for a value whose F32 and F16 roundings interact,
     * which `exp(1.0)`'s mantissa does. */
    const int64_t shape[1] = {1};
    tk_block_t a, o;
    double direct;
    tk_make(&a, VELO_DTYPE_F16, shape, 1);
    tk_make(&o, VELO_DTYPE_F16, shape, 1);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F16, 0, 1.0);

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_unaryfn(VELO_TENSOR_UNARY_EXP, &o.ref, &a.ref));

    direct = velo_tensor_unary_f(VELO_TENSOR_UNARY_EXP, 1.0);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F16, 0, direct);
    TK_EQ_F(velo_dtype_load_f64(a.bytes, VELO_DTYPE_F16, 0), tk_at_f(&o, 0));
}

/* --- the numerical guard ----------------------------------------------- */

static void
test_tensorkern_trap_stops_at_the_first_element(void)
{
    const int64_t shape[1] = {3};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&b, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 0, 1.0);
    velo_dtype_store_f64(b.bytes, VELO_DTYPE_F64, 0, 1.0);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 1, 1.0e300);
    velo_dtype_store_f64(b.bytes, VELO_DTYPE_F64, 1, 1.0e300);
    velo_dtype_store_f64(a.bytes, VELO_DTYPE_F64, 2, 7.0);
    velo_dtype_store_f64(b.bytes, VELO_DTYPE_F64, 2, 1.0);

    /* Disarmed: the Inf is written like any other value. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_TRAP_INF,
                          velo_lang_trap_classify(tk_at_f(&o, 1)));
    TK_EQ_F(7.0, tk_at_f(&o, 2));

    memset(o.bytes, 0, sizeof o.bytes);
    velo_lang_set_trap_numeric_enabled(true);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_INF,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    /* Element 0 was written before the refusal; element 2 was NOT. The stop is
     * what makes the emitter's "armed ⇒ run the unfused arm" an equivalence
     * rather than an approximation. */
    TK_EQ_F(1.0, tk_at_f(&o, 0));
    TK_EQ_F(0.0, tk_at_f(&o, 2));
}

static void
test_tensorkern_int_path_has_no_guard(void)
{
    const int64_t shape[1] = {2};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_I32, shape, 1);
    tk_make(&b, VELO_DTYPE_I32, shape, 1);
    tk_make(&o, VELO_DTYPE_I32, shape, 1);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I32, 0, 6);
    velo_dtype_store_i64(b.bytes, VELO_DTYPE_I32, 0, 7);
    velo_lang_set_trap_numeric_enabled(true);
    /* No integer value is non-finite, so an armed guard is not merely
     * "excluded" from this arm — the arm has no branch to exclude. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT64(42,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
}

/* --- matmul ------------------------------------------------------------- */

static void
test_tensorkern_matmul_hand_computed(void)
{
    /* [[1,2,3],[4,5,6]] x [[7,8],[9,10],[11,12]] = [[58,64],[139,154]] —
     * multiplied out by hand, and the SAME numbers examples/tensor_kernels.velo
     * computes a second time with a user-written triple loop. */
    const int64_t as[2] = {2, 3}, bs[2] = {3, 2}, os[2] = {2, 2};
    const double av[6] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    const double bv[6] = {7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, as, 2);
    tk_make(&b, VELO_DTYPE_F64, bs, 2);
    tk_make(&o, VELO_DTYPE_F64, os, 2);
    tk_fill_f(&a, av, 6);
    tk_fill_f(&b, bv, 6);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &a.ref, &b.ref, false));
    TK_EQ_F(58.0, tk_at_f(&o, 0));
    TK_EQ_F(64.0, tk_at_f(&o, 1));
    TK_EQ_F(139.0, tk_at_f(&o, 2));
    TK_EQ_F(154.0, tk_at_f(&o, 3));
}

static void
test_tensorkern_matmul_f16_rounds_once(void)
{
    /* THE ACCUMULATION ORDER, MEASURED. a = [2048, 1, 1, 1] and b = all ones,
     * every element exact in F16 (ulp is 1 below 2048 and 2 above).
     *
     *   round ONCE at the store — the contract:  2048+1+1+1 = 2051 in binary64,
     *                                            narrowed to nearest even
     *                                            multiple of 2 -> 2052.
     *   round after EVERY step:                  2048+1 = 2049, a tie that
     *                                            goes to even -> 2048, and it
     *                                            never leaves -> 2048.
     *
     * A blocked, reordered or F16-accumulating kernel gives 2048. */
    const int64_t as[2] = {1, 4}, bs[2] = {4, 1}, os[2] = {1, 1};
    const double av[4] = {2048.0, 1.0, 1.0, 1.0};
    const double bv[4] = {1.0, 1.0, 1.0, 1.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F16, as, 2);
    tk_make(&b, VELO_DTYPE_F16, bs, 2);
    tk_make(&o, VELO_DTYPE_F16, os, 2);
    tk_fill_f(&a, av, 4);
    tk_fill_f(&b, bv, 4);
    /* The inputs really are exact — otherwise the case would be measuring the
     * fill rather than the accumulation. */
    TK_EQ_F(2048.0, tk_at_f(&a, 0));
    TK_EQ_F(1.0, tk_at_f(&a, 1));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &a.ref, &b.ref, false));
    TK_EQ_F(2052.0, tk_at_f(&o, 0));
}

/* --- reductions --------------------------------------------------------- */

static void
test_tensorkern_sum_order(void)
{
    /* ROW-MAJOR, POSITION 0 FIRST, into one binary64 starting at +0.0.
     * [1, 1e16, -1e16] sums to 0.0 that way (the 1 is lost into 1e16, whose
     * ulp is 2) and to 1.0 backwards. The contract picks 0.0. */
    const int64_t shape[1] = {3};
    const double v[3] = {1.0, 1.0e16, -1.0e16};
    tk_block_t a;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, v, 3);
    TK_EQ_F(0.0, velo_tensor_sum_f(&a.ref));
}

static void
test_tensorkern_sum_int_wraps(void)
{
    const int64_t shape[1] = {3};
    tk_block_t a;
    tk_make(&a, VELO_DTYPE_I32, shape, 1);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I32, 0, 5);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I32, 1, -2);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I32, 2, 100);
    TEST_ASSERT_EQUAL_INT64(103, velo_tensor_sum_i(&a.ref));
}

/* --- mean() and the axis reductions (gitea #118, classifier C5) --------- */

static void
test_tensorkern_mean_f(void)
{
    /* The SAME order/accumulator sum() uses (test_tensorkern_sum_order's own
     * pin, divided once): [1, 1e16, -1e16] sums to 0.0 in row-major order, so
     * the mean of the three is 0.0 / 3.0 -- not the 1.0 backwards-order sum
     * would give. */
    const int64_t shape[1] = {3};
    const double v[3] = {1.0, 1.0e16, -1.0e16};
    tk_block_t a;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, v, 3);
    TK_EQ_F(0.0, velo_tensor_mean_f(&a.ref));
}

static void
test_tensorkern_mean_matches_explicit_division(void)
{
    /* mean() and sum(t)/count against sum()'s OWN accumulator are
     * bit-identical -- the docs/tensor-design.md contract this pin is for. A
     * value set with no exact binary64 sum (sevenths) is what would catch a
     * SECOND rounding point if one existed. */
    const int64_t shape[1] = {7};
    const double v[7] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};
    tk_block_t a;
    double want;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, v, 7);
    want = velo_tensor_sum_f(&a.ref) / 7.0;
    TK_EQ_F(want, velo_tensor_mean_f(&a.ref));
}

static void
test_tensorkern_reduce_axis_hand_computed(void)
{
    /* t = [[1,2,3,4],[5,6,7,8],[9,10,11,12]] (row-major). axis=0 reduces the
     * ROWS, one result per COLUMN; axis=1 reduces the COLUMNS, one result per
     * ROW. */
    const int64_t t_shape[2] = {3, 4};
    const int64_t o0_shape[1] = {4};
    const int64_t o1_shape[1] = {3};
    const double tv[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    tk_block_t t, o0, o1;
    tk_make(&t, VELO_DTYPE_F64, t_shape, 2);
    tk_make(&o0, VELO_DTYPE_F64, o0_shape, 1);
    tk_make(&o1, VELO_DTYPE_F64, o1_shape, 1);
    tk_fill_f(&t, tv, 12);

    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o0.ref, &t.ref, 0, false));
    TK_EQ_F(15.0, tk_at_f(&o0, 0));
    TK_EQ_F(18.0, tk_at_f(&o0, 1));
    TK_EQ_F(21.0, tk_at_f(&o0, 2));
    TK_EQ_F(24.0, tk_at_f(&o0, 3));

    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o1.ref, &t.ref, 1, false));
    TK_EQ_F(10.0, tk_at_f(&o1, 0));
    TK_EQ_F(26.0, tk_at_f(&o1, 1));
    TK_EQ_F(42.0, tk_at_f(&o1, 2));

    /* mean(axis=) is the SAME accumulator, divided once by the reduced
     * axis's extent (3 for axis 0, 4 for axis 1) before the single narrowing
     * store. */
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o0.ref, &t.ref, 0, true));
    TK_EQ_F(5.0, tk_at_f(&o0, 0));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o1.ref, &t.ref, 1, true));
    TK_EQ_F(2.5, tk_at_f(&o1, 0));
}

static void
test_tensorkern_reduce_axis_int_wraps(void)
{
    const int64_t t_shape[2] = {2, 3};
    const int64_t o_shape[1] = {3};
    tk_block_t t, o;
    tk_make(&t, VELO_DTYPE_I32, t_shape, 2);
    tk_make(&o, VELO_DTYPE_I32, o_shape, 1);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 0, 5);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 1, -2);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 2, 100);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 3, 1);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 4, 2);
    velo_dtype_store_i64(t.bytes, VELO_DTYPE_I32, 5, 3);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o.ref, &t.ref, 0, false));
    TEST_ASSERT_EQUAL_INT64(6, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 1));
    TEST_ASSERT_EQUAL_INT64(103,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 2));
}

static void
test_tensorkern_reduce_axis_order_f16_rounds_once(void)
{
    /* THE ACCUMULATION ORDER, MEASURED —
     * test_tensorkern_matmul_f16_rounds_once's own values, reduced along axis 1
     * of a [1, 4] tensor instead of summed by matmul's inner product: round
     * ONCE at the store gives 2052 (2048+1+1+1 = 2051 in binary64, narrowed to
     * the nearest even F16 multiple of 2); a kernel that rounded after every
     * step would stick at 2048. */
    const int64_t t_shape[2] = {1, 4};
    const int64_t o_shape[1] = {1};
    const double tv[4] = {2048.0, 1.0, 1.0, 1.0};
    tk_block_t t, o;
    tk_make(&t, VELO_DTYPE_F16, t_shape, 2);
    tk_make(&o, VELO_DTYPE_F16, o_shape, 1);
    tk_fill_f(&t, tv, 4);
    TK_EQ_F(2048.0, tk_at_f(&t, 0));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o.ref, &t.ref, 1, false));
    TK_EQ_F(2052.0, tk_at_f(&o, 0));
}

static void
test_tensorkern_reduce_axis_walks_a_transposed_view(void)
{
    /* A 2x3 base transposed to a 3x2 VIEW (shape and strides permuted, same
     * block, gitea #119's C6 view shape) — axis=0 must reduce the view's
     * strided rows, not the base's contiguous ones. transpose([[1,2,3],
     * [4,5,6]]) is [[1,4],[2,5],[3,6]]; summing axis 0 gives one result per
     * column: 1+2+3=6, 4+5+6=15. */
    const int64_t base_shape[2] = {2, 3};
    const int64_t t_shape[VELO_TENSOR_MAX_RANK] = {3, 2};
    const int64_t o_shape[1] = {2};
    const double av[6] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    tk_block_t a, o;
    velo_tensor_ref_t tref;
    int64_t t_strides[VELO_TENSOR_MAX_RANK] = {0};
    tk_make(&a, VELO_DTYPE_F64, base_shape, 2);
    tk_make(&o, VELO_DTYPE_F64, o_shape, 1);
    tk_fill_f(&a, av, 6);
    t_strides[0] = a.strides[1];
    t_strides[1] = a.strides[0];
    tref = a.ref;
    tref.shape = t_shape;
    tref.strides = t_strides;
    TEST_ASSERT_FALSE(velo_tensor_ref_contiguous(&tref));

    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_reduce_axis(&o.ref, &tref, 0, false));
    TK_EQ_F(6.0, tk_at_f(&o, 0));
    TK_EQ_F(15.0, tk_at_f(&o, 1));
}

static void
test_tensorkern_reduce_axis_refuses_bad_axis(void)
{
    const int64_t t_shape[2] = {3, 4};
    const int64_t o_shape[1] = {4};
    tk_block_t t, o;
    tk_make(&t, VELO_DTYPE_F64, t_shape, 2);
    tk_make(&o, VELO_DTYPE_F64, o_shape, 1);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_SHAPE,
                          velo_tensor_reduce_axis(&o.ref, &t.ref, 2, false));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_SHAPE,
                          velo_tensor_reduce_axis(&o.ref, &t.ref, -1, false));
}

static void
test_tensorkern_reduce_axis_refuses_rank1(void)
{
    /* Rank-2 only (v1) — a rank-1 receiver is refused as a total-posture
     * shape disagreement, unreachable from a program that compiles (the
     * checker refuses `axis=` on a rank-1 receiver by name), but written
     * rather than assumed, the same posture every other kernel here takes. */
    const int64_t t_shape[1] = {4};
    const int64_t o_shape[1] = {4};
    tk_block_t t, o;
    tk_make(&t, VELO_DTYPE_F64, t_shape, 1);
    tk_make(&o, VELO_DTYPE_F64, o_shape, 1);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_SHAPE,
                          velo_tensor_reduce_axis(&o.ref, &t.ref, 0, false));
}

/* --- strided operands (a view is not contiguous) ------------------------ */

static void
test_tensorkern_walks_a_transposed_view(void)
{
    /* A 2x3 base, its transposed 3x2 view (shape and strides permuted, same
     * block) and a contiguous 3x2 addend. The kernel must read the view by its
     * STRIDES, not by the flat index the fast path uses. */
    const int64_t base_shape[2] = {2, 3};
    /* FULL-RANK vectors even though only two axes are used: a ref BORROWS its
     * caller's shape and stride arrays and is contracted to rank
     * 1..VELO_TENSOR_MAX_RANK, so a two-element array here would make the
     * borrow narrower than the contract — which the static analyzer reads,
     * correctly, as an out-of-bound access waiting to happen. Every struct
     * that carries a shape sizes it this way for the same reason. */
    const int64_t t_shape[VELO_TENSOR_MAX_RANK] = {3, 2};
    const double av[6] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    tk_block_t a, b, o;
    velo_tensor_ref_t tref;
    int64_t t_strides[VELO_TENSOR_MAX_RANK] = {0};
    tk_make(&a, VELO_DTYPE_F64, base_shape, 2);
    tk_make(&b, VELO_DTYPE_F64, t_shape, 2);
    tk_make(&o, VELO_DTYPE_F64, t_shape, 2);
    tk_fill_f(&a, av, 6);
    /* transpose: axes reversed, so stride[0] = 1 and stride[1] = 3. */
    t_strides[0] = a.strides[1];
    t_strides[1] = a.strides[0];
    tref = a.ref;
    tref.shape = t_shape;
    tref.strides = t_strides;
    TEST_ASSERT_FALSE(velo_tensor_ref_contiguous(&tref));

    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &tref, &b.ref));
    /* The transpose of [[1,2,3],[4,5,6]] is [[1,4],[2,5],[3,6]], read in
     * row-major order as 1, 4, 2, 5, 3, 6. */
    TK_EQ_F(1.0, tk_at_f(&o, 0));
    TK_EQ_F(4.0, tk_at_f(&o, 1));
    TK_EQ_F(2.0, tk_at_f(&o, 2));
    TK_EQ_F(6.0, tk_at_f(&o, 5));
    /* …and the reduce reads the same order. */
    TK_EQ_F(21.0, velo_tensor_sum_f(&tref));
}

/* --- the total posture -------------------------------------------------- */

static void
test_tensorkern_refuses_a_disagreement(void)
{
    const int64_t s2[1] = {2};
    const int64_t s3[1] = {3};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, s2, 1);
    tk_make(&b, VELO_DTYPE_F64, s3, 1);
    tk_make(&o, VELO_DTYPE_F64, s2, 1);
    /* Unreachable from a program that compiles — every static shape is a
     * compile error and the one dynamic case faults before this — so the point
     * is that a compiler bug is a REFUSAL and not a stray write. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_SHAPE,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_SHAPE,
                          velo_tensor_matmul(&o.ref, &a.ref, &b.ref, false));
    /* A dtype disagreement is refused on the same footing. */
    tk_make(&b, VELO_DTYPE_F32, s2, 1);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_SHAPE,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, &b.ref));
}

/* --- the binary rows: ** maximum minimum // % (gitea #1892) ----------------
 */

static void
test_tensorkern_binary_rows_float(void)
{
    const int64_t shape[1] = {4};
    const double av[4] = {2.0, -7.5, 9.0, -0.0};
    const double bv[4] = {10.0, 2.0, -4.0, 0.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&b, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 4);
    tk_fill_f(&b, bv, 4);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_POW, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(1024.0, tk_at_f(&o, 0));
    TK_EQ_F(56.25, tk_at_f(&o, 1));
    TK_EQ_F(1.0 / 6561.0, tk_at_f(&o, 2));
    TK_EQ_F(1.0, tk_at_f(&o, 3));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MAX, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(10.0, tk_at_f(&o, 0));
    TK_EQ_F(2.0, tk_at_f(&o, 1));
    TK_EQ_F(9.0, tk_at_f(&o, 2));
    TK_EQ_F(0.0, tk_at_f(&o, 3)); /* maximum(-0.0, 0.0) is +0.0 */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MIN, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(2.0, tk_at_f(&o, 0));
    TK_EQ_F(-7.5, tk_at_f(&o, 1));
    TK_EQ_F(-4.0, tk_at_f(&o, 2));
    TK_EQ_F(-0.0, tk_at_f(&o, 3)); /* minimum(-0.0, 0.0) is -0.0 */
}

static void
test_tensorkern_floordiv_mod_float(void)
{
    const int64_t shape[1] = {4};
    const double av[4] = {7.0, -7.0, 7.5, 1.0};
    const double bv[4] = {-2.0, 2.0, 2.0, 0.1};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&b, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 4);
    tk_fill_f(&b, bv, 4);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_FLOORDIV, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(-4.0, tk_at_f(&o, 0));
    TK_EQ_F(-4.0, tk_at_f(&o, 1));
    TK_EQ_F(3.0, tk_at_f(&o, 2));
    TK_EQ_F(10.0, tk_at_f(&o, 3)); /* floor(1.0 / 0.1): the scalar rule */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(-1.0, tk_at_f(&o, 0));
    TK_EQ_F(1.0, tk_at_f(&o, 1));
    TK_EQ_F(1.5, tk_at_f(&o, 2));
}

static void
test_tensorkern_floordiv_mod_zero_divisor_codes(void)
{
    const int64_t shape[1] = {2};
    const double av[2] = {5.0, 6.0};
    const double bv[2] = {2.0, 0.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F32, shape, 1);
    tk_make(&b, VELO_DTYPE_F32, shape, 1);
    tk_make(&o, VELO_DTYPE_F32, shape, 1);
    tk_fill_f(&a, av, 2);
    tk_fill_f(&b, bv, 2);
    /* `//` raises the scalar `//`'s "division by zero" and `%` its own
     * "modulo by zero": two codes, and the loop stops at the element. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_DIVZERO,
        velo_tensor_binop(VELO_TENSOR_OP_FLOORDIV, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(2.0, tk_at_f(&o, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_MODZERO,
        velo_tensor_binop(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_MODZERO,
        velo_tensor_binop_sf(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, 0.0, true));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_DIVZERO,
                          velo_tensor_binop_sf(VELO_TENSOR_OP_FLOORDIV, &o.ref,
                                               &b.ref, 1.0, false));
}

static void
test_tensorkern_floordiv_mod_integer(void)
{
    const int64_t shape[1] = {4};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_I32, shape, 1);
    tk_make(&b, VELO_DTYPE_I32, shape, 1);
    tk_make(&o, VELO_DTYPE_I32, shape, 1);
    {
        const int64_t av[4] = {-7, 7, -7, 7};
        const int64_t bv[4] = {2, -2, -2, 2};
        for (size_t k = 0; k < 4; k++) {
            velo_dtype_store_i64(a.bytes, VELO_DTYPE_I32, k, av[k]);
            velo_dtype_store_i64(b.bytes, VELO_DTYPE_I32, k, bv[k]);
        }
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_FLOORDIV, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT64(-4,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
    TEST_ASSERT_EQUAL_INT64(-4,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 1));
    TEST_ASSERT_EQUAL_INT64(3, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 2));
    TEST_ASSERT_EQUAL_INT64(3, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 3));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT64(1, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
    TEST_ASSERT_EQUAL_INT64(-1,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 1));
    TEST_ASSERT_EQUAL_INT64(-1,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 2));
    TEST_ASSERT_EQUAL_INT64(1, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 3));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MAX, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT64(2, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
    TEST_ASSERT_EQUAL_INT64(7, velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 1));
    /* A zero divisor: the two scalar codes again, integer arms. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_DIVZERO,
        velo_tensor_binop_si(VELO_TENSOR_OP_FLOORDIV, &o.ref, &a.ref, 0, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_MODZERO,
        velo_tensor_binop_si(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, 0, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_si(VELO_TENSOR_OP_MOD, &o.ref, &a.ref, 3, false));
    TEST_ASSERT_EQUAL_INT64(-4,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I32, 0));
}

/* --- division and the broadcast scalar (gitea #116) --------------------- */

static void
test_tensorkern_div_hand_computed(void)
{
    const int64_t shape[1] = {3};
    const double av[3] = {1.0, -7.0, 0.0};
    const double bv[3] = {4.0, 2.0, 8.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&b, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 3);
    tk_fill_f(&b, bv, 3);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(0.25, tk_at_f(&o, 0));
    TK_EQ_F(-3.5, tk_at_f(&o, 1));
    TK_EQ_F(0.0, tk_at_f(&o, 2));
}

static void
test_tensorkern_div_by_zero_is_a_fault(void)
{
    const int64_t shape[1] = {3};
    const double av[3] = {1.0, 2.0, 3.0};
    const double bv[3] = {4.0, 0.0, 8.0};
    tk_block_t a, b, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&b, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 3);
    tk_fill_f(&b, bv, 3);
    /* NOT an infinity: velo's `/` faults on a zero divisor (DEC-T-DIV-1), and
     * the loop STOPS there — element 0 was written, element 2 was not. The
     * guard is disarmed (setUp), so this is the operator's own rule and not
     * the numerical guard's. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_DIVZERO,
        velo_tensor_binop(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, &b.ref));
    TK_EQ_F(0.25, tk_at_f(&o, 0));
    TK_EQ_F(0.0, tk_at_f(&o, 2));
}

static void
test_tensorkern_binop_scalar_orders(void)
{
    const int64_t shape[1] = {2};
    const double av[2] = {3.0, -5.0};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 2);
    /* `s_right` is the whole difference between the two non-commuting
     * spellings, and hand values are the only thing that can tell them
     * apart — a kernel that ignored the flag would answer the same numbers
     * for `t - 2.0` and `2.0 - t` on a symmetric input. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_sf(VELO_TENSOR_OP_SUB, &o.ref, &a.ref, 2.0, true));
    TK_EQ_F(1.0, tk_at_f(&o, 0));
    TK_EQ_F(-7.0, tk_at_f(&o, 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_sf(VELO_TENSOR_OP_SUB, &o.ref, &a.ref, 2.0, false));
    TK_EQ_F(-1.0, tk_at_f(&o, 0));
    TK_EQ_F(7.0, tk_at_f(&o, 1));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_sf(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, 2.0, true));
    TK_EQ_F(1.5, tk_at_f(&o, 0));
    TK_EQ_F(-2.5, tk_at_f(&o, 1));
    /* `2.0 / t` with t holding no zero is ordinary; the zero-divisor arm of
     * this kernel is the tensor side, tested next. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_sf(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, 3.0, false));
    TK_EQ_F(1.0, tk_at_f(&o, 0));
    TK_EQ_F(-0.6, tk_at_f(&o, 1));
}

static void
test_tensorkern_binop_scalar_div_by_zero(void)
{
    const int64_t shape[1] = {2};
    const double av[2] = {0.0, 4.0};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F64, shape, 1);
    tk_make(&o, VELO_DTYPE_F64, shape, 1);
    tk_fill_f(&a, av, 2);
    /* Both the scalar-as-divisor and the element-as-divisor spellings reach
     * the same rule. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_DIVZERO,
        velo_tensor_binop_sf(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, 0.0, true));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_DIVZERO,
        velo_tensor_binop_sf(VELO_TENSOR_OP_DIV, &o.ref, &a.ref, 1.0, false));
}

static void
test_tensorkern_binop_scalar_f16_rounds_once(void)
{
    const int64_t shape[1] = {1};
    const double av[1] = {3.0};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_F16, shape, 1);
    tk_make(&o, VELO_DTYPE_F16, shape, 1);
    tk_fill_f(&a, av, 1);
    /* THE SCALAR IS NOT PRE-NARROWED. `3.0 * 0.1` in binary64 is
     * 0.30000000000000004, which rounds to the F16 0.300048828125; narrowing
     * 0.1 to F16 first (0.0999755859375) and multiplying gives 0.2998046875.
     * Both constants were computed outside this file. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_sf(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, 0.1, true));
    TK_EQ_F(0.300048828125, tk_at_f(&o, 0));
}

static void
test_tensorkern_binop_scalar_int_wraps(void)
{
    const int64_t shape[1] = {2};
    tk_block_t a, o;
    tk_make(&a, VELO_DTYPE_I16, shape, 1);
    tk_make(&o, VELO_DTYPE_I16, shape, 1);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I16, 0, 30000);
    velo_dtype_store_i64(a.bytes, VELO_DTYPE_I16, 1, -7);
    /* The integer broadcast kernel follows `int_ops.h` and the I16 store's
     * wrap, exactly as the tensor-tensor one does: 60000 does not fit. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_si(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, 30000, true));
    TEST_ASSERT_EQUAL_INT64(60000 - 65536,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I16, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop_si(VELO_TENSOR_OP_SUB, &o.ref, &a.ref, 3, false));
    TEST_ASSERT_EQUAL_INT64(3 - 30000,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I16, 0));
    TEST_ASSERT_EQUAL_INT64(10,
                            velo_dtype_load_i64(o.bytes, VELO_DTYPE_I16, 1));
}

/* top_k's heap against a brute-force oracle, over every k of many small
 * tensors drawn from a pool that carries ties, NaNs and negatives: the
 * answer is the first k of ALL positions sorted by (NaN first, then larger
 * value, then lower position). */
static uint64_t
tk_lcg(uint64_t *s)
{
    *s = *s * 6364136223846793005ULL + 1442695040888963407ULL;
    return *s >> 33;
}

static bool
tk_oracle_before(const double *v, int64_t i, int64_t j)
{
    bool ni = v[i] != v[i];
    bool nj = v[j] != v[j];
    if (ni != nj) {
        return ni;
    }
    if (!ni && v[i] != v[j]) {
        return v[i] > v[j];
    }
    return i < j;
}

void
test_tensorkern_top_k_matches_a_brute_force_sort(void)
{
    static const double pool[] = {0.0, -1.5, 2.5, 2.5, 7.0, -7.0, NAN, 1.0};
    uint64_t seed = 12345;
    for (int round = 0; round < 400; round++) {
        int64_t n = 1 + (int64_t)(tk_lcg(&seed) % 30);
        double v[40];
        int64_t want[40];
        for (int64_t i = 0; i < n; i++) {
            v[i] = pool[tk_lcg(&seed) % (sizeof pool / sizeof pool[0])];
            want[i] = i;
        }
        for (int64_t i = 1; i < n; i++) {
            int64_t x = want[i];
            int64_t j = i;
            while (j > 0 && tk_oracle_before(v, x, want[j - 1])) {
                want[j] = want[j - 1];
                j--;
            }
            want[j] = x;
        }
        tk_block_t b;
        tk_make(&b, VELO_DTYPE_F64, &n, 1);
        tk_fill_f(&b, v, n);
        for (int64_t k = 0; k <= n; k++) {
            int64_t got[40];
            TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                                  velo_tensor_top_k(&b.ref, k, got));
            for (int64_t i = 0; i < k; i++) {
                TEST_ASSERT_EQUAL_INT64_MESSAGE(want[i], got[i],
                                                "top_k position");
            }
        }
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tensorkern_binop_float);
    RUN_TEST(test_tensorkern_binop_int_wraps);
    RUN_TEST(test_tensorkern_relu_propagates_nan);
    RUN_TEST(test_tensorkern_abs_both_arms);
    RUN_TEST(test_tensorkern_unaryfn_hand_computed);
    RUN_TEST(test_tensorkern_sigmoid_extremes_are_stable);
    RUN_TEST(test_tensorkern_tanh_extremes);
    RUN_TEST(test_tensorkern_erf_gelu);
    RUN_TEST(test_tensorkern_libm_rows);
    RUN_TEST(test_tensorkern_log_zero_and_negative);
    RUN_TEST(test_tensorkern_unaryfn_f16_rounds_once);
    RUN_TEST(test_tensorkern_trap_stops_at_the_first_element);
    RUN_TEST(test_tensorkern_int_path_has_no_guard);
    RUN_TEST(test_tensorkern_matmul_hand_computed);
    RUN_TEST(test_tensorkern_matmul_f16_rounds_once);
    RUN_TEST(test_tensorkern_sum_order);
    RUN_TEST(test_tensorkern_sum_int_wraps);
    RUN_TEST(test_tensorkern_mean_f);
    RUN_TEST(test_tensorkern_mean_matches_explicit_division);
    RUN_TEST(test_tensorkern_reduce_axis_hand_computed);
    RUN_TEST(test_tensorkern_reduce_axis_int_wraps);
    RUN_TEST(test_tensorkern_reduce_axis_order_f16_rounds_once);
    RUN_TEST(test_tensorkern_reduce_axis_walks_a_transposed_view);
    RUN_TEST(test_tensorkern_reduce_axis_refuses_bad_axis);
    RUN_TEST(test_tensorkern_reduce_axis_refuses_rank1);
    RUN_TEST(test_tensorkern_walks_a_transposed_view);
    RUN_TEST(test_tensorkern_refuses_a_disagreement);
    RUN_TEST(test_tensorkern_binary_rows_float);
    RUN_TEST(test_tensorkern_floordiv_mod_float);
    RUN_TEST(test_tensorkern_floordiv_mod_zero_divisor_codes);
    RUN_TEST(test_tensorkern_floordiv_mod_integer);
    RUN_TEST(test_tensorkern_div_hand_computed);
    RUN_TEST(test_tensorkern_div_by_zero_is_a_fault);
    RUN_TEST(test_tensorkern_binop_scalar_orders);
    RUN_TEST(test_tensorkern_binop_scalar_div_by_zero);
    RUN_TEST(test_tensorkern_binop_scalar_f16_rounds_once);
    RUN_TEST(test_tensorkern_binop_scalar_int_wraps);
    RUN_TEST(test_tensorkern_top_k_matches_a_brute_force_sort);
    return UNITY_END();
}
