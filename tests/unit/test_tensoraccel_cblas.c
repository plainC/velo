/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_tensoraccel_cblas.c
 * @brief The REAL delegated arm's one claim: it answers BIT-FOR-BIT what the
 *        pure core would have written.
 *
 * SKIPS 77 WITHOUT THE LIBRARY, FAILS LOUDLY WITH IT — the `asan_build` /
 * `tsan_build` posture, because the two outcomes mean opposite things. "No
 * CBLAS on this box" is a supported configuration and says nothing about the
 * code; "CBLAS is here and its `?axpy` does not match the pure core" is a
 * build whose tensor answers depend on which library happened to be installed,
 * which is the one thing the seam ships under a promise not to do
 * (`VELO_ARCH_POPCNT`'s rule: change the instruction, never the number).
 *
 * ## Why the reference is a STRIDED ref rather than a hand-written table
 *
 * A table of expected bits would pin what THIS test's author computed. What
 * has to be pinned is that two paths agree, so the reference is produced by
 * the pure core itself — reached by making one operand non-contiguous, which
 * the delegate declines (`?axpy` walks one flat run per operand). Same kernel,
 * same entry point, same values; only the arm differs. Hand-computed
 * expectations appear too, on ordinary values, so that a fault which broke
 * BOTH paths identically could not pass — that is the independent half.
 *
 * ## Why THESE inputs
 *
 * The classes a vendor's kernel can get wrong are not the ordinary ones. Both
 * signed zeros (`+0 + -0` is `+0`, and a sign flip is invisible to a
 * tolerance); denormals at both ends (a library that sets FTZ/DAZ in the MXCSR
 * flushes them and answers a different number — the single most likely way for
 * this gate to fire on some other box); the normal boundary either side; ±max,
 * ±Inf, and a NaN payload, since `1 * NaN + y` must carry the same payload
 * through as `NaN + y`. All 400 ordered pairs of 20 patterns, for ADD and for
 * SUB, in F32 and in F64 — T2's differential style.
 *
 * The dispatch's OWN three properties are pinned by `test_tensoraccel.c`,
 * which needs no library and runs everywhere.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/dtype.h"
#include "velo/lang/tensoraccel.h"
#include "velo/lang/tensorkern.h"
#include "velo/lang/trap.h"

#include "unity.h"

#if defined(VELO_LANG_HAVE_CBLAS)
/* `openblas_get_num_threads` — same posture as tensoraccel.c: velo_lang keeps
 * <cblas.h> off its public interface, so this second reader of the library
 * names it again here rather than gaining a new leak through tensoraccel.h. */
#include <cblas.h>

/* 20 f32 patterns; the f64 set is these widened, which keeps ONE list and
 * still reaches every class named in the file comment (a widened f32 denormal
 * is a normal f64, so the f64 sweep adds its own denormal/max rows). */
static const uint32_t g_f32_pats[] = {
    0x00000000u, /* +0 */
    0x80000000u, /* -0 */
    0x00000001u, /* the smallest denormal */
    0x807fffffu, /* -the largest denormal */
    0x00800000u, /* the smallest normal */
    0x007fffffu, /* the largest denormal */
    0x7f7fffffu, /* +max */
    0xff7fffffu, /* -max */
    0x3f800000u, /* 1 */
    0xbf800000u, /* -1 */
    0x7f800000u, /* +Inf */
    0xff800000u, /* -Inf */
    0x7fc00001u, /* a NaN with a payload */
    0x33800000u, /* 2^-24 — the ulp boundary against 1 */
    0x34000000u, 0x4b7fffffu, 0x00000002u,
    0x3f7fffffu, 0x40000000u, 0xb3800000u,
};
#define NPAT (sizeof g_f32_pats / sizeof g_f32_pats[0])
#define NELEM (NPAT * NPAT)

/* Storage: every operand twice over, because the reference operand is a
 * STRIDE-2 view and so needs 2n elements. File scope rather than a frame —
 * 2 * 400 * 8 bytes per buffer is more than a test frame should carry. */
static double g_a2[2 * NELEM];
static double g_b[NELEM];
static double g_out_delegated[NELEM];
static double g_out_pure[NELEM];
static float g_a2_f[2 * NELEM];
static float g_b_f[NELEM];
static float g_out_delegated_f[NELEM];
static float g_out_pure_f[NELEM];

static int64_t g_shape[1];
static int64_t g_stride1[1];
static int64_t g_stride2[1];

static velo_tensor_ref_t
ref_of(void *data, velo_dtype_t d, const int64_t *strides)
{
    velo_tensor_ref_t r;
    r.data = (unsigned char *)data;
    r.shape = g_shape;
    r.strides = strides;
    r.off = 0;
    r.dtype = d;
    r.ndim = 1;
    return r;
}

void
setUp(void)
{
    g_shape[0] = (int64_t)NELEM;
    g_stride1[0] = 1;
    g_stride2[0] = 2;
    /* The delegate refuses an armed guard outright, so every case here would
     * silently become a pure-core-versus-pure-core comparison if this drifted
     * — the vacuous-gate shape. Set explicitly rather than assumed. */
    velo_lang_set_trap_numeric_enabled(false);
}

void
tearDown(void)
{
}

/* Fill the operands: `a` at even positions of the stride-2 buffer (so the
 * contiguous view of its first n elements is NOT the same values — the two
 * refs below differ in stride, which is the whole point), `b` contiguously. */
static void
fill_f32(void)
{
    size_t i, j, k = 0;
    memset(g_a2_f, 0, sizeof g_a2_f);
    for (i = 0; i < NPAT; i++) {
        for (j = 0; j < NPAT; j++) {
            float x, y;
            memcpy(&x, &g_f32_pats[i], sizeof x);
            memcpy(&y, &g_f32_pats[j], sizeof y);
            g_a2_f[2 * k] = x;
            g_b_f[k] = y;
            k++;
        }
    }
}

static void
fill_f64(void)
{
    size_t i, j, k = 0;
    memset(g_a2, 0, sizeof g_a2);
    for (i = 0; i < NPAT; i++) {
        for (j = 0; j < NPAT; j++) {
            float x, y;
            memcpy(&x, &g_f32_pats[i], sizeof x);
            memcpy(&y, &g_f32_pats[j], sizeof y);
            g_a2[2 * k] = (double)x;
            g_b[k] = (double)y;
            k++;
        }
    }
}

/* One (dtype, op) sweep. `a_contig` and `a_strided` describe the SAME logical
 * values; the first is the arm under test and the second forces the pure core.
 */
static void
sweep(velo_dtype_t d, velo_tensor_op_t op, void *a2, void *b, void *out_del,
      void *out_pure, size_t esz)
{
    /* The contiguous twin holds the SAME logical values as the stride-2 view,
     * gathered into their own buffer — the two runs must see identical
     * numbers, and only the LAYOUT may differ. */
    static unsigned char contig[NELEM * sizeof(double)];
    velo_tensor_ref_t ra_s = ref_of(a2, d, g_stride2);
    velo_tensor_ref_t rb = ref_of(b, d, g_stride1);
    velo_tensor_ref_t rd = ref_of(out_del, d, g_stride1);
    velo_tensor_ref_t rp = ref_of(out_pure, d, g_stride1);
    velo_tensor_ref_t ra_c;
    size_t k;
    for (k = 0; k < NELEM; k++) {
        memcpy(contig + k * esz, (unsigned char *)a2 + 2 * k * esz, esz);
    }
    ra_c = ref_of(contig, d, g_stride1);

    /* THE PRECONDITION, ASSERTED. Without it a delegate that declined every
     * shape would make the differential below compare the pure core with
     * itself and pass forever — this project's named "a suite that cannot
     * fail" defect, in the one gate whose whole job is the other arm. */
    velo_tensor_accel_t want = VELO_TENSOR_ACCEL_HIT;
#if defined(VELO_LANG_CBLAS_ACCELERATE)
    /* Accelerate's F64 axpy loses a NaN payload, so tensoraccel.c declines
     * F64 there (DEC-1237): the decline is the claim, and the sweep below
     * still holds the two pure-core runs to the same bits. */
    if (d == VELO_DTYPE_F64) {
        want = VELO_TENSOR_ACCEL_MISS;
    }
#endif
    TEST_ASSERT_EQUAL_INT(want, velo_tensor_accel_binop(op, &rd, &ra_c, &rb));
    /* …and that the reference really is the pure core: the delegate must
     * DECLINE the strided operand. */
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_ACCEL_MISS,
                          velo_tensor_accel_binop(op, &rp, &ra_s, &rb));

    memset(out_del, 0, NELEM * esz);
    memset(out_pure, 0, NELEM * esz);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_binop(op, &rd, &ra_c, &rb));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_binop(op, &rp, &ra_s, &rb));

    /* BITWISE, not TEST_ASSERT_EQUAL_FLOAT: the two classes this exists to
     * catch — a flushed denormal and a lost zero sign — both compare EQUAL as
     * numbers. memcmp over the whole block, then a per-element report so a
     * failure names the pattern rather than just the sweep. */
    if (memcmp(out_del, out_pure, NELEM * esz) != 0) {
        for (k = 0; k < NELEM; k++) {
            if (memcmp((unsigned char *)out_del + k * esz,
                       (unsigned char *)out_pure + k * esz, esz) != 0) {
                char msg[160];
                uint64_t bd = 0, bp = 0;
                memcpy(&bd, (unsigned char *)out_del + k * esz, esz);
                memcpy(&bp, (unsigned char *)out_pure + k * esz, esz);
                snprintf(msg, sizeof msg,
                         "dtype %d op %d element %u: delegated %016llx, "
                         "pure core %016llx",
                         (int)d, (int)op, (unsigned)k, (unsigned long long)bd,
                         (unsigned long long)bp);
                TEST_FAIL_MESSAGE(msg);
            }
        }
        TEST_FAIL_MESSAGE("the blocks differ but no element does");
    }
}

static void
test_tensoraccel_cblas_f32_add_is_bit_exact(void)
{
    fill_f32();
    sweep(VELO_DTYPE_F32, VELO_TENSOR_OP_ADD, g_a2_f, g_b_f, g_out_delegated_f,
          g_out_pure_f, sizeof(float));
}

static void
test_tensoraccel_cblas_f32_sub_is_bit_exact(void)
{
    fill_f32();
    sweep(VELO_DTYPE_F32, VELO_TENSOR_OP_SUB, g_a2_f, g_b_f, g_out_delegated_f,
          g_out_pure_f, sizeof(float));
}

static void
test_tensoraccel_cblas_f64_add_is_bit_exact(void)
{
    fill_f64();
    sweep(VELO_DTYPE_F64, VELO_TENSOR_OP_ADD, g_a2, g_b, g_out_delegated,
          g_out_pure, sizeof(double));
}

static void
test_tensoraccel_cblas_f64_sub_is_bit_exact(void)
{
    fill_f64();
    sweep(VELO_DTYPE_F64, VELO_TENSOR_OP_SUB, g_a2, g_b, g_out_delegated,
          g_out_pure, sizeof(double));
}

/* THE INDEPENDENT HALF. Everything above compares two paths; a defect that
 * broke both identically would survive it. These values are hand-computed and
 * exactly representable, so the delegated arm has to produce a number nobody
 * in this process derived from the kernel. */
static void
test_tensoraccel_cblas_hand_computed(void)
{
    static float a[4] = {1.5f, -2.25f, 0.0f, 8.0f};
    static float b[4] = {0.25f, 0.25f, -0.0f, 0.5f};
    static float o[4];
    velo_tensor_ref_t ra, rb, ro;
    g_shape[0] = 4;
    ra = ref_of(a, VELO_DTYPE_F32, g_stride1);
    rb = ref_of(b, VELO_DTYPE_F32, g_stride1);
    ro = ref_of(o, VELO_DTYPE_F32, g_stride1);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_ACCEL_HIT,
        velo_tensor_accel_binop(VELO_TENSOR_OP_ADD, &ro, &ra, &rb));
    TEST_ASSERT_EQUAL_FLOAT(1.75f, o[0]);
    TEST_ASSERT_EQUAL_FLOAT(-2.0f, o[1]);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, o[2]);
    TEST_ASSERT_EQUAL_FLOAT(8.5f, o[3]);
    /* `+0 + -0` is `+0` in every rounding mode but toward -inf; a delegate
     * that answered -0 would pass EQUAL_FLOAT above, so the sign is read from
     * the bits. */
    {
        uint32_t bits;
        memcpy(&bits, &o[2], sizeof bits);
        TEST_ASSERT_EQUAL_HEX32(0x00000000u, bits);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_ACCEL_HIT,
        velo_tensor_accel_binop(VELO_TENSOR_OP_SUB, &ro, &ra, &rb));
    TEST_ASSERT_EQUAL_FLOAT(1.25f, o[0]);
    TEST_ASSERT_EQUAL_FLOAT(-2.5f, o[1]);
    TEST_ASSERT_EQUAL_FLOAT(7.5f, o[3]);
}

/* ------------------------------------------------------------------------ */
/* THE MATMUL ARM (T6-3) — the ONE kernel here whose claim is NOT bit */
/* exactness.                                                                 */
/* ------------------------------------------------------------------------ */

/*
 * `?gemm` blocks and vectorises the reduction — that IS the speedup — so it
 * cannot reproduce the pure core's `k = 0 … K-1`-in-one-binary64 order, and
 * DEC-T6-3(b) permits that behind the `matmul_accel` name. What is gated here
 * is therefore a TOLERANCE, and the whole difficulty is making it mean
 * something: too loose and it admits a transposed operand or a dropped term,
 * too tight and it fails on the next vendor's blocking.
 *
 * ## The bound, and why it is not a relative error
 *
 * A plain relative error against the RESULT is worthless for a dot product,
 * because cancellation makes it unbounded for a perfectly correct kernel: the
 * measured worst case over the same inputs below was 2.2e-04 for F32 in one
 * shape and 1.5e-06 in another, which is a property of the inputs, not of the
 * kernel. The meaningful quantity is the TERM MAGNITUDE
 *
 *     S(i, j) = sum over k of |a[i][k]| * |b[k][j]|
 *
 * because a summation-order change perturbs each partial sum by an ulp of the
 * running total, and the running total is bounded by S. Both kernels have a
 * backward error of order `K * eps * S`, so their DIFFERENCE does too, and
 * that bound is a statement about floating-point summation rather than a
 * number fitted to this box's OpenBLAS.
 *
 * ## The factor, MEASURED
 *
 * Over the shapes and magnitude spreads below — K from 4 to 1024, entries
 * spanning 1, 1e3 and 1e6 decades with random signs, 20 draws each, single-
 * and multi-threaded OpenBLAS 0.3.32 — the worst observed `|difference| / S`
 * was **0.82 * K * eps** for F32 (K = 4) and **0.70 * K * eps** for F64
 * (K = 4), never rising above 0.05 * K * eps for K >= 64. The gate is set at
 * `4 * K * eps`, a **4.9x margin** on the worst measurement, which is loose
 * enough for a vendor that blocks differently and tight enough to reject an
 * actually-wrong answer by four orders of magnitude — a wrong kernel produces
 * a difference of order S itself, while 4 * K * eps is 6.1e-05 at the largest
 * F32 shape here.
 *
 * `tolerance_rejects_a_wrong_answer` plants exactly that: a single element
 * perturbed by 1e-3 * S, which the comparator must refuse. Without it "the
 * tolerance held" would be indistinguishable from "the tolerance admits
 * anything", which is the vacuous half of the same defect the HIT/MISS
 * assertions close on the other side.
 *
 * ## And an INDEPENDENT expectation
 *
 * The comparison above is delegated-versus-pure, which two identically-wrong
 * kernels would pass — the `tensorkern.h` caveat one layer up.
 * `matmul_hand_computed` therefore checks the delegated arm against values
 * multiplied out by hand, on small integers that are exact in binary32, where
 * no summation order can disagree.
 */

#define MM_M 6
#define MM_N 5
#define MM_KMAX 1024

static double g_mm_a[MM_M * MM_KMAX];
static double g_mm_b[MM_KMAX * MM_N];
static double g_mm_pure[MM_M * MM_N];
static double g_mm_del[MM_M * MM_N];
static float g_mm_a_f[MM_M * MM_KMAX];
static float g_mm_b_f[MM_KMAX * MM_N];
static float g_mm_pure_f[MM_M * MM_N];
static float g_mm_del_f[MM_M * MM_N];

/* xorshift64*, so the sweep is the SAME on every box and every run — a
 * tolerance gate that drew fresh inputs each time would fail intermittently on
 * whichever draw happened to be worst, and the number in the file comment
 * above would describe nothing repeatable. */
static uint64_t g_rng;

static double
mm_rand(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (double)(g_rng >> 11) / 9007199254740992.0;
}

/* A signed value spanning @p decades orders of magnitude. Mixed magnitudes are
 * what force the partial sums to differ between orders; the signs are what
 * make them CANCEL, which is the case a naive relative gate cannot survive. */
static double
mm_val(int decades)
{
    double e = (mm_rand() * 2.0 - 1.0) * (double)decades;
    double m = pow(10.0, e) * (0.5 + mm_rand());
    return mm_rand() < 0.5 ? -m : m;
}

static velo_tensor_ref_t
mm_ref(void *data, velo_dtype_t d, int64_t *shape, int64_t *strides,
       int64_t rows, int64_t cols)
{
    velo_tensor_ref_t r;
    shape[0] = rows;
    shape[1] = cols;
    strides[0] = cols;
    strides[1] = 1;
    r.data = (unsigned char *)data;
    r.shape = shape;
    r.strides = strides;
    r.off = 0;
    r.dtype = d;
    r.ndim = 2;
    return r;
}

/* One (dtype, K, spread) draw. Returns the worst `|difference| / S` seen. */
static double
mm_sweep(velo_dtype_t d, int64_t k, int decades)
{
    void *pa = d == VELO_DTYPE_F32 ? (void *)g_mm_a_f : (void *)g_mm_a;
    void *pb = d == VELO_DTYPE_F32 ? (void *)g_mm_b_f : (void *)g_mm_b;
    void *pp = d == VELO_DTYPE_F32 ? (void *)g_mm_pure_f : (void *)g_mm_pure;
    void *pd = d == VELO_DTYPE_F32 ? (void *)g_mm_del_f : (void *)g_mm_del;
    int64_t sa[2], ta[2], sb[2], tb[2], sp[2], tp[2], sd[2], td[2];
    velo_tensor_ref_t ra = mm_ref(pa, d, sa, ta, MM_M, k);
    velo_tensor_ref_t rb = mm_ref(pb, d, sb, tb, k, MM_N);
    velo_tensor_ref_t rp = mm_ref(pp, d, sp, tp, MM_M, MM_N);
    velo_tensor_ref_t rd = mm_ref(pd, d, sd, td, MM_M, MM_N);
    double worst = 0.0;
    int64_t i, j, q;
    for (i = 0; i < MM_M * k; i++) {
        velo_dtype_store_f64(ra.data, d, (size_t)i, mm_val(decades));
    }
    for (i = 0; i < k * MM_N; i++) {
        velo_dtype_store_f64(rb.data, d, (size_t)i, mm_val(decades));
    }
    /* THE TWO PRECONDITIONS, ASSERTED, so the differential cannot go vacuous:
     * the delegate must TAKE the delegable shape, and the reference must be
     * the pure core — reached here by the `may_delegate` flag itself, which is
     * exactly what `a.matmul(b)` passes, so the comparison is against the
     * shipped exact path and not against a second delegated run. */
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_ACCEL_HIT,
                          velo_tensor_accel_matmul(&rd, &ra, &rb));
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&rp, &ra, &rb, false));
    for (i = 0; i < MM_M; i++) {
        for (j = 0; j < MM_N; j++) {
            double x = velo_dtype_load_f64(rp.data, d, (size_t)(i * MM_N + j));
            double y = velo_dtype_load_f64(rd.data, d, (size_t)(i * MM_N + j));
            double S = 0.0;
            double diff = fabs(x - y);
            for (q = 0; q < k; q++) {
                S +=
                    fabs(velo_dtype_load_f64(ra.data, d, (size_t)(i * k + q))) *
                    fabs(velo_dtype_load_f64(rb.data, d,
                                             (size_t)(q * MM_N + j)));
            }
            if (S > 0.0 && diff / S > worst) {
                worst = diff / S;
            }
        }
    }
    return worst;
}

/* The gate: `4 * K * eps`, argued in the file comment above. */
static double
mm_bound(velo_dtype_t d, int64_t k)
{
    /* The unit roundoff of the STORAGE format, since that is where each
     * kernel's result is narrowed to. */
    double eps =
        d == VELO_DTYPE_F32 ? 5.9604644775390625e-08 : 1.1102230246251565e-16;
    return 4.0 * (double)k * eps;
}

static void
mm_run(velo_dtype_t d, const char *name)
{
    static const int64_t ks[5] = {4, 16, 64, 256, 1024};
    double worst = 0.0;
    int ki, sp, rep;
    g_rng = 0x9e3779b97f4a7c15ull;
    for (ki = 0; ki < 5; ki++) {
        for (sp = 0; sp <= 6; sp += 3) {
            for (rep = 0; rep < 8; rep++) {
                double w = mm_sweep(d, ks[ki], sp);
                double bound = mm_bound(d, ks[ki]);
                if (w > bound) {
                    char buf[192];
                    snprintf(buf, sizeof buf,
                             "%s K=%lld spread=1e%d: |diff|/S = %.4e exceeds "
                             "the %.4e bound (4 * K * eps)",
                             name, (long long)ks[ki], sp, w, bound);
                    TEST_FAIL_MESSAGE(buf);
                }
                if (w / bound > worst) {
                    worst = w / bound;
                }
            }
        }
    }
    /* Printed, not asserted: the MARGIN is what a reader needs when this gate
     * fires on some other vendor, and asserting it would turn a bit-exact
     * implementation — a legal outcome — into a failure. */
    printf("  %s worst |diff|/S was %.3f of the 4*K*eps bound\n", name, worst);
}

static void
test_tensoraccel_cblas_matmul_f32_within_tolerance(void)
{
    mm_run(VELO_DTYPE_F32, "F32");
}

static void
test_tensoraccel_cblas_matmul_f64_within_tolerance(void)
{
    mm_run(VELO_DTYPE_F64, "F64");
}

/* THE TOLERANCE HAS TEETH. A gate that admits everything passes exactly as
 * quietly as one that measures something, so the bound is shown REJECTING a
 * perturbation of 1e-3 * S — four orders of magnitude above the largest bound
 * any shape above uses, and far below the order-S error a genuinely wrong
 * kernel (a transposed operand, a dropped term) produces. */
static void
test_tensoraccel_cblas_matmul_tolerance_rejects_a_wrong_answer(void)
{
    int64_t sa[2], ta[2], sb[2], tb[2], sp[2], tp[2];
    velo_tensor_ref_t ra, rb, rp;
    const int64_t k = 64;
    double S = 0.0;
    double x, perturbed, bound;
    int64_t q;
    g_rng = 0x9e3779b97f4a7c15ull;
    ra = mm_ref(g_mm_a, VELO_DTYPE_F64, sa, ta, MM_M, k);
    rb = mm_ref(g_mm_b, VELO_DTYPE_F64, sb, tb, k, MM_N);
    rp = mm_ref(g_mm_pure, VELO_DTYPE_F64, sp, tp, MM_M, MM_N);
    for (q = 0; q < MM_M * k; q++) {
        g_mm_a[q] = mm_val(3);
    }
    for (q = 0; q < k * MM_N; q++) {
        g_mm_b[q] = mm_val(3);
    }
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&rp, &ra, &rb, false));
    for (q = 0; q < k; q++) {
        S += fabs(g_mm_a[q]) * fabs(g_mm_b[q * MM_N]);
    }
    TEST_ASSERT_TRUE(S > 0.0);
    x = g_mm_pure[0];
    perturbed = x + 1.0e-3 * S;
    bound = mm_bound(VELO_DTYPE_F64, k);
    /* The true answer passes… */
    TEST_ASSERT_TRUE(fabs(x - x) / S <= bound);
    /* …and the planted one does not. */
    TEST_ASSERT_TRUE(fabs(x - perturbed) / S > bound);
}

/* THE INDEPENDENT EXPECTATION. Delegated-versus-pure would be satisfied by two
 * identically-wrong kernels, so these values are multiplied out by hand:
 * [[1,2],[3,4]] @ [[5,6],[7,8]] = [[19,22],[43,50]]. Small integers are exact
 * in binary32, so no reassociation can move them and the delegated arm owes
 * the exact answer here. */
static void
test_tensoraccel_cblas_matmul_hand_computed(void)
{
    float a[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    float b[4] = {5.0f, 6.0f, 7.0f, 8.0f};
    float o[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int64_t sa[2], ta[2], sb[2], tb[2], so[2], to[2];
    velo_tensor_ref_t ra = mm_ref(a, VELO_DTYPE_F32, sa, ta, 2, 2);
    velo_tensor_ref_t rb = mm_ref(b, VELO_DTYPE_F32, sb, tb, 2, 2);
    velo_tensor_ref_t ro = mm_ref(o, VELO_DTYPE_F32, so, to, 2, 2);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_ACCEL_HIT,
                          velo_tensor_accel_matmul(&ro, &ra, &rb));
    TEST_ASSERT_EQUAL_FLOAT(19.0f, o[0]);
    TEST_ASSERT_EQUAL_FLOAT(22.0f, o[1]);
    TEST_ASSERT_EQUAL_FLOAT(43.0f, o[2]);
    TEST_ASSERT_EQUAL_FLOAT(50.0f, o[3]);
}

/* The layout family the arm admits, and the one it does not — asserted so that
 * "the delegate answered" above cannot quietly become "the delegate declines
 * everything and the pure core answered twice". */
static void
test_tensoraccel_cblas_matmul_declines_a_transposed_operand(void)
{
    float a[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    float b[4] = {5.0f, 6.0f, 7.0f, 8.0f};
    float o[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int64_t sa[2], ta[2], sb[2], tb[2], so[2], to[2];
    velo_tensor_ref_t ra = mm_ref(a, VELO_DTYPE_F32, sa, ta, 2, 2);
    velo_tensor_ref_t rb = mm_ref(b, VELO_DTYPE_F32, sb, tb, 2, 2);
    velo_tensor_ref_t ro = mm_ref(o, VELO_DTYPE_F32, so, to, 2, 2);
    /* A TRANSPOSED view — `?gemm`'s `lda` cannot describe it, and the arm
     * refuses rather than reading the wrong elements. */
    tb[0] = 1;
    tb[1] = 2;
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_ACCEL_MISS,
                          velo_tensor_accel_matmul(&ro, &ra, &rb));
    /* An ALIASED result is refused too: `?gemm` reads A and B while writing C,
     * so an overlap is undefined behaviour in the vendor's kernel rather than
     * merely a wrong answer. */
    tb[0] = 2;
    tb[1] = 1;
    ro.data = ra.data;
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_ACCEL_MISS,
                          velo_tensor_accel_matmul(&ro, &ra, &rb));
}

/* The arm this build compiled has to BE the one the case name claims. */
static void
test_tensoraccel_cblas_arm_is_named(void)
{
    TEST_ASSERT_EQUAL_STRING("cblas", velo_tensor_accel_arm_name());
}

/* ------------------------------------------------------------------------ */
/* THE POOL-PINNING CONSTRUCTOR (T6-4-2) — the ONE observable a UNIT test    */
/* can reach.                                                                */
/* ------------------------------------------------------------------------ */

/*
 * The pin runs in an ELF constructor, before `main` — see tensoraccel.c's
 * long comment for why. That means neither direction of its contract
 * ("unset ends up at 1", "explicit is left alone") can be exercised by
 * calling anything from inside a running test body: by the time this
 * process's `main` starts, the constructor has already decided, and an
 * originally-unset invocation may already have RE-EXECED into a fresh image
 * with the variable now set. So this binary is run TWICE by ctest with two
 * different starting environments (see tests/unit/CMakeLists.txt), and this
 * one case reads back an expectation the CMake side placed in
 * VELO_ACCEL_PIN_EXPECT — a name this seam owns, deliberately distinct from
 * OPENBLAS_NUM_THREADS itself, so the two ctest registrations can say what
 * they expect without it collapsing into the variable under test.
 *
 * The DEFAULT registration (plain `test_tensoraccel_cblas`, every other case
 * in this file) sets no expectation, so this case is a no-op there — it
 * exists only for the two dedicated registrations below.
 */
static void
test_tensoraccel_cblas_pin_matches_expectation(void)
{
    const char *want = getenv("VELO_ACCEL_PIN_EXPECT");
    if (want == NULL) {
        return;
    }
#if defined(__linux__)
    TEST_ASSERT_EQUAL_INT(atoi(want), openblas_get_num_threads());
#else
    /* The re-exec mechanism is Linux-only (no portable /proc/self/exe) — an
     * ON build elsewhere stays unpinned by construction; see tensoraccel.c's
     * "LINUX ONLY" paragraph. Nothing to assert here on such a box. */
    (void)want;
    TEST_IGNORE_MESSAGE(
        "the thread-pool pin is Linux-only (see tensoraccel.c)");
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tensoraccel_cblas_arm_is_named);
    RUN_TEST(test_tensoraccel_cblas_pin_matches_expectation);
    RUN_TEST(test_tensoraccel_cblas_f32_add_is_bit_exact);
    RUN_TEST(test_tensoraccel_cblas_f32_sub_is_bit_exact);
    RUN_TEST(test_tensoraccel_cblas_f64_add_is_bit_exact);
    RUN_TEST(test_tensoraccel_cblas_f64_sub_is_bit_exact);
    RUN_TEST(test_tensoraccel_cblas_hand_computed);
    RUN_TEST(test_tensoraccel_cblas_matmul_hand_computed);
    RUN_TEST(test_tensoraccel_cblas_matmul_declines_a_transposed_operand);
    RUN_TEST(test_tensoraccel_cblas_matmul_tolerance_rejects_a_wrong_answer);
    RUN_TEST(test_tensoraccel_cblas_matmul_f32_within_tolerance);
    RUN_TEST(test_tensoraccel_cblas_matmul_f64_within_tolerance);
    return UNITY_END();
}

#else /* !VELO_LANG_HAVE_CBLAS */

void
setUp(void)
{
}
void
tearDown(void)
{
}

int
main(void)
{
    /* 77, the ctest SKIP_RETURN_CODE this case is registered with. Not a pass:
     * the delegated arm was not built, so nothing about it was checked, and a
     * green tick here would be the silent-skip defect the ladder's other
     * optional-dependency gates were written to avoid. */
    printf("no CBLAS in this build (arm: %s) — the delegated tensor kernel "
           "cannot be exercised here\n",
           velo_tensor_accel_arm_name());
    return 77;
}

#endif /* VELO_LANG_HAVE_CBLAS */
