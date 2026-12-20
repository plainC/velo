/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_tensoraccel.c
 * @brief The tensor kernels' DELEGATION SEAM — that it is consulted, that a
 *        refusal falls through, and that an answer is used.
 *
 * THE SEAM IS THE ONE THING codegen-parity CANNOT SEE, and that is why this
 * file exists rather than a `.velo` case. Both backends funnel through
 * `velo_tensor_binop`, so a delegate that returns a WRONG answer returns it on
 * both sides and the parity diff comes back clean — the same blind spot
 * `test_tensorkern.c` opens with, one layer up. Here the delegate's answer is
 * chosen to be one no correct implementation could produce, so "the caller
 * used it" is observable.
 *
 * IT RUNS EVERYWHERE, with no library installed, which is the whole of
 * DEC-T6-10(b). This translation unit compiles `src/velo/lang/tensoraccel.c`
 * with @c VELO_TENSOR_ACCEL_TEST_HOOK defined (see tests/unit/CMakeLists.txt),
 * so the stub below replaces whatever arm this build has and the three
 * properties are pinned identically on a box with CBLAS and a box without.
 * Without it the dispatch would be dead code on every machine that lacks the
 * library — possibly including the maintainer's — which is exactly the
 * situation `VELO_DTYPE_FORCE_SOFTWARE` and `VELO_BITOPS_FORCE_SOFTWARE`
 * exist to prevent for their own arms.
 *
 * The delegated ARM's numerical claim is a different question and is pinned by
 * `test_tensoraccel_cblas.c`, which skips 77 where the library is absent.
 *
 * ## The MATMUL entry (T6-3)
 *
 * The second half of the file replays the same three properties for
 * `velo_tensor_accel_matmul`, and adds the one the elementwise entry has no
 * analogue for: **the exact spelling must reach no delegate at all.**
 * `a.matmul(b)` passes `may_delegate = false`, and with a hitting stub
 * installed the answer must still be the pure core's — otherwise installing a
 * library would change what an already-written program prints, which is
 * exactly what DEC-T6-2(b) chose a second NAME in order to prevent. The two
 * slots are also proved INDEPENDENT, because they are the seam's first pair
 * and a shared slot is the way a case for one would start passing for the
 * other's reason.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/dtype.h"
#include "velo/lang/tensoraccel.h"
#include "velo/lang/tensorkern.h"
#include "velo/lang/trap.h"

#include "unity.h"

/* One f32 vector's worth of bytes, per operand. */
#define TA_N 8

/* THE MATMUL HALF (T6-3) uses square 2x2 blocks, and TA_N is chosen so one
 * `ta_vec_t`'s storage holds a 2x2 twice over — see `ta_mat`, which reuses the
 * same struct rather than adding a second fixture. */
#define TA_M 2

typedef struct {
    float v[TA_N];
    /* TWO slots each, so the same fixture serves a rank-1 vector and the
     * rank-2 matrix `ta_make_mat` builds; a rank-1 ref reads only slot 0. */
    int64_t shape[2];
    int64_t strides[2];
    velo_tensor_ref_t ref;
} ta_vec_t;

static void
ta_make(ta_vec_t *b)
{
    memset(b->v, 0, sizeof b->v);
    b->shape[0] = TA_N;
    b->shape[1] = 1;
    b->strides[0] = 1;
    b->strides[1] = 1;
    b->ref.data = (unsigned char *)b->v;
    b->ref.shape = b->shape;
    b->ref.strides = b->strides;
    b->ref.off = 0;
    b->ref.dtype = VELO_DTYPE_F32;
    b->ref.ndim = 1;
}

/* The same storage as a 2x2 ROW-MAJOR matrix. A separate maker rather than a
 * parameter on `ta_make` because every elementwise case above depends on the
 * rank-1 shape, and one fixture that could be either is one more thing a
 * reader has to hold. */
static void
ta_make_mat(ta_vec_t *b)
{
    ta_make(b);
    b->shape[0] = TA_M;
    b->shape[1] = TA_M;
    b->strides[0] = TA_M;
    b->strides[1] = 1;
    b->ref.ndim = 2;
}

/* ------------------------------------------------------------------------ */
/* THE STUB.                                                                 */
/* ------------------------------------------------------------------------ */

/* A value no elementwise `+ - *` over the inputs below can produce, so seeing
 * it in `out` proves the caller returned the DELEGATE's block and not the pure
 * core's. Picked exactly representable in binary32 so the comparison needs no
 * tolerance. */
#define TA_SENTINEL 1234.5f

static int g_stub_calls;
static velo_tensor_op_t g_stub_last_op;

/* Handles MUL and refuses everything else — the two halves of the seam's
 * contract in one function, so a single installed delegate exercises both the
 * HIT and the MISS path within one test. */
static velo_tensor_accel_t
ta_stub(velo_tensor_op_t op, const velo_tensor_ref_t *out,
        const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    (void)a;
    (void)b;
    g_stub_calls++;
    g_stub_last_op = op;
    if (op != VELO_TENSOR_OP_MUL) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    for (int64_t k = 0; k < n; k++) {
        velo_dtype_store_f64(out->data, out->dtype, (size_t)(out->off + k),
                             (double)TA_SENTINEL);
    }
    return VELO_TENSOR_ACCEL_HIT;
}

/* THE MATMUL STUB (T6-3). It always HITS — unlike the elementwise stub, which
 * carries both answers in one function, because the matmul entry has only one
 * operation and so nothing to refuse ON. The MISS path is exercised by not
 * installing it (`may_delegate` false) and by `ta_matmul_stub_miss` below,
 * which is a separate function precisely so a case can choose the answer it
 * needs instead of the stub choosing for it. */
static int g_mm_calls;

static velo_tensor_accel_t
ta_matmul_stub(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
               const velo_tensor_ref_t *b)
{
    int64_t n = velo_tensor_elems(out->shape, out->ndim);
    (void)a;
    (void)b;
    g_mm_calls++;
    for (int64_t k = 0; k < n; k++) {
        velo_dtype_store_f64(out->data, out->dtype, (size_t)(out->off + k),
                             (double)TA_SENTINEL);
    }
    return VELO_TENSOR_ACCEL_HIT;
}

static velo_tensor_accel_t
ta_matmul_stub_miss(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                    const velo_tensor_ref_t *b)
{
    (void)out;
    (void)a;
    (void)b;
    g_mm_calls++;
    return VELO_TENSOR_ACCEL_MISS;
}

void
setUp(void)
{
    g_stub_calls = 0;
    g_mm_calls = 0;
    g_stub_last_op = VELO_TENSOR_OP_ADD;
    velo_lang_set_trap_numeric_enabled(false);
    velo_tensor_accel_set_test_delegate(NULL);
    velo_tensor_accel_set_test_matmul_delegate(NULL);
}

void
tearDown(void)
{
    /* A delegate left installed would leak into the next case (and, since
     * Unity runs cases in one process, into every later file-scope
     * assumption). Cleared in BOTH hooks so an aborted case cannot arm it. */
    velo_tensor_accel_set_test_delegate(NULL);
    velo_tensor_accel_set_test_matmul_delegate(NULL);
    velo_lang_set_trap_numeric_enabled(false);
}

/* ------------------------------------------------------------------------ */
/* (a) THE DISPATCH IS CONSULTED.                                            */
/* ------------------------------------------------------------------------ */

static void
test_tensoraccel_dispatch_is_consulted(void)
{
    ta_vec_t o, a, b;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    for (int i = 0; i < TA_N; i++) {
        a.v[i] = (float)(i + 1);
        b.v[i] = 2.0f;
    }
    /* WITHOUT a delegate installed the count must stay at zero — otherwise
     * this test could not tell "the seam ran the stub" from "the stub was
     * called by something else". */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(0, g_stub_calls);

    velo_tensor_accel_set_test_delegate(ta_stub);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(1, g_stub_calls);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_OP_MUL, g_stub_last_op);
}

/* ------------------------------------------------------------------------ */
/* (b) A MISS FALLS THROUGH TO THE PURE CORE.                                */
/* ------------------------------------------------------------------------ */

static void
test_tensoraccel_miss_falls_through(void)
{
    ta_vec_t o, a, b;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    for (int i = 0; i < TA_N; i++) {
        a.v[i] = (float)(i + 1);
        b.v[i] = 0.25f;
    }
    velo_tensor_accel_set_test_delegate(ta_stub);
    /* ADD: the stub refuses it, so the answer must be the pure core's — and
     * the expectations are hand-computed, never read back from the kernel. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_ADD, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(1, g_stub_calls); /* it WAS asked */
    for (int i = 0; i < TA_N; i++) {
        TEST_ASSERT_EQUAL_FLOAT((float)(i + 1) + 0.25f, o.v[i]);
    }
}

/* ------------------------------------------------------------------------ */
/* (c) A HIT'S ANSWER IS THE ONE THE CALLER RETURNS.                         */
/* ------------------------------------------------------------------------ */

static void
test_tensoraccel_hit_answer_is_used(void)
{
    ta_vec_t o, a, b;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    for (int i = 0; i < TA_N; i++) {
        a.v[i] = (float)(i + 1);
        b.v[i] = 3.0f;
    }
    /* The pure core's answer here is 3, 6, 9, … — nothing like the sentinel,
     * so this cannot pass by accident. Proved first, so that the assertion
     * below is a CHANGE and not a coincidence. */
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_FLOAT(3.0f, o.v[0]);
    TEST_ASSERT_EQUAL_FLOAT(24.0f, o.v[TA_N - 1]);

    velo_tensor_accel_set_test_delegate(ta_stub);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    for (int i = 0; i < TA_N; i++) {
        TEST_ASSERT_EQUAL_FLOAT(TA_SENTINEL, o.v[i]);
    }
}

/* ------------------------------------------------------------------------ */
/* THE PRECONDITIONS THE SEAM OWES THE CONTRACT.                             */
/* ------------------------------------------------------------------------ */

static void
test_tensoraccel_armed_guard_declines(void)
{
    ta_vec_t o, a, b;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    for (int i = 0; i < TA_N; i++) {
        a.v[i] = (float)(i + 1);
        b.v[i] = 3.0f;
    }
    /* AN ARMED GUARD MUST REACH NO DELEGATE AT ALL. The pure core stops at the
     * first element that comes out NaN or Inf and leaves the rest unwritten; a
     * delegate writes a whole vector and cannot say which element offended, so
     * admitting one under an armed guard would silently change what a trapping
     * program observes. The stub is not even ASKED — the dispatch tests the
     * flag before the hook, so a stub cannot be written that violates it. */
    velo_lang_set_trap_numeric_enabled(true);
    velo_tensor_accel_set_test_delegate(ta_stub);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(0, g_stub_calls);
    TEST_ASSERT_EQUAL_FLOAT(3.0f, o.v[0]);
    TEST_ASSERT_EQUAL_FLOAT(24.0f, o.v[TA_N - 1]);
}

static void
test_tensoraccel_shape_refusal_precedes_the_seam(void)
{
    ta_vec_t o, a, b;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    /* A DISAGREEMENT IS STILL THE TOTAL-POSTURE REFUSAL, on every build. The
     * dispatch is offered the kernel only after the agreement checks, so a
     * delegate can never be handed refs it would have to re-validate — and a
     * compiler bug stays a refusal rather than becoming whatever the library
     * does with mismatched lengths. */
    b.shape[0] = TA_N - 1;
    velo_tensor_accel_set_test_delegate(ta_stub);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_SHAPE,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(0, g_stub_calls);
}

/* ------------------------------------------------------------------------ */
/* THE MATMUL ENTRY (T6-3) — the same three properties, plus the one that is  */
/* new: the EXACT spelling must not reach a delegate at all.                  */
/* ------------------------------------------------------------------------ */

/* p = [[1,2],[3,4]] and q = [[5,6],[7,8]], so p @ q is [[19,22],[43,50]] —
 * hand-computed, exact in binary32, and nothing like TA_SENTINEL. */
static void
ta_fill_mm(ta_vec_t *p, ta_vec_t *q)
{
    p->v[0] = 1.0f;
    p->v[1] = 2.0f;
    p->v[2] = 3.0f;
    p->v[3] = 4.0f;
    q->v[0] = 5.0f;
    q->v[1] = 6.0f;
    q->v[2] = 7.0f;
    q->v[3] = 8.0f;
}

static void
ta_assert_pure_product(const ta_vec_t *o)
{
    TEST_ASSERT_EQUAL_FLOAT(19.0f, o->v[0]);
    TEST_ASSERT_EQUAL_FLOAT(22.0f, o->v[1]);
    TEST_ASSERT_EQUAL_FLOAT(43.0f, o->v[2]);
    TEST_ASSERT_EQUAL_FLOAT(50.0f, o->v[3]);
}

static void
test_tensoraccel_matmul_dispatch_is_consulted(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    /* Without a delegate the count must stay at zero, so a later nonzero is
     * evidence of the seam and not of something else calling the stub. */
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
    ta_assert_pure_product(&o);

    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub_miss);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(1, g_mm_calls);
}

static void
test_tensoraccel_matmul_miss_falls_through(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub_miss);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(1, g_mm_calls); /* it WAS asked */
    /* …and the answer is the pure core's, against hand values rather than
     * against a second run of the same kernel. */
    ta_assert_pure_product(&o);
}

static void
test_tensoraccel_matmul_hit_answer_is_used(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    /* Proved first, so the assertion after the install is a CHANGE. */
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    ta_assert_pure_product(&o);

    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(1, g_mm_calls);
    for (int i = 0; i < TA_M * TA_M; i++) {
        TEST_ASSERT_EQUAL_FLOAT(TA_SENTINEL, o.v[i]);
    }
}

static void
test_tensoraccel_matmul_exact_spelling_reaches_no_delegate(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    /* THE WHOLE OF DEC-T6-2(b) IN ONE ASSERTION. `a.matmul(b)` passes
     * `may_delegate = false`, and a delegate that is installed, willing and
     * able must still not be asked — otherwise installing a library would
     * change what an existing program prints, which is the one thing the seam
     * ships under a promise not to do. A stub that always HITS with a value no
     * product can produce is what makes "not asked" observable rather than
     * merely counted. */
    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, false));
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
    ta_assert_pure_product(&o);
}

static void
test_tensoraccel_matmul_armed_guard_declines(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    /* The delegated spelling buys a different SUMMATION ORDER, not a different
     * FAULT model: an armed guard stops the pure kernel at the first offending
     * output element and a whole-block library call cannot say which one that
     * was, so no delegate runs — the elementwise entry's precondition,
     * unchanged by the numerics ruling. */
    velo_lang_set_trap_numeric_enabled(true);
    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
    ta_assert_pure_product(&o);
}

static void
test_tensoraccel_matmul_shape_refusal_precedes_the_seam(void)
{
    ta_vec_t o, p, q;
    ta_make_mat(&o);
    ta_make_mat(&p);
    ta_make_mat(&q);
    /* p's columns and q's rows disagree, which the checker refuses — so this
     * is the total-posture arm, and it must answer before any delegate is
     * offered refs it would have to re-validate. */
    p.shape[1] = 1;
    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_SHAPE,
                          velo_tensor_matmul(&o.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
}

/* The two entries are INDEPENDENT slots, which is why they are two setters:
 * installing one must not arm the other, or a case for either could start
 * passing for the other's reason. */
static void
test_tensoraccel_matmul_slot_is_independent(void)
{
    ta_vec_t o, a, b;
    ta_vec_t mo, p, q;
    ta_make(&o);
    ta_make(&a);
    ta_make(&b);
    ta_make_mat(&mo);
    ta_make_mat(&p);
    ta_make_mat(&q);
    ta_fill_mm(&p, &q);
    for (int i = 0; i < TA_N; i++) {
        a.v[i] = (float)(i + 1);
        b.v[i] = 3.0f;
    }
    /* Only the MATMUL slot is armed: the elementwise kernel must still run
     * the pure core and must not consult the elementwise stub (which is not
     * installed at all). */
    velo_tensor_accel_set_test_matmul_delegate(ta_matmul_stub);
    TEST_ASSERT_EQUAL_INT(
        VELO_TENSOR_KERN_OK,
        velo_tensor_binop(VELO_TENSOR_OP_MUL, &o.ref, &a.ref, &b.ref));
    TEST_ASSERT_EQUAL_INT(0, g_stub_calls);
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
    TEST_ASSERT_EQUAL_FLOAT(3.0f, o.v[0]);

    /* And the reverse: only the ELEMENTWISE slot armed leaves matmul pure. */
    velo_tensor_accel_set_test_matmul_delegate(NULL);
    velo_tensor_accel_set_test_delegate(ta_stub);
    TEST_ASSERT_EQUAL_INT(VELO_TENSOR_KERN_OK,
                          velo_tensor_matmul(&mo.ref, &p.ref, &q.ref, true));
    TEST_ASSERT_EQUAL_INT(0, g_mm_calls);
    ta_assert_pure_product(&mo);
}

static void
test_tensoraccel_arm_name_is_one_of_two(void)
{
    const char *arm = velo_tensor_accel_arm_name();
    TEST_ASSERT_NOT_NULL(arm);
    TEST_ASSERT_TRUE(strcmp(arm, "cblas") == 0 || strcmp(arm, "none") == 0);
#if defined(VELO_LANG_HAVE_CBLAS)
    TEST_ASSERT_EQUAL_STRING("cblas", arm);
#else
    TEST_ASSERT_EQUAL_STRING("none", arm);
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tensoraccel_dispatch_is_consulted);
    RUN_TEST(test_tensoraccel_miss_falls_through);
    RUN_TEST(test_tensoraccel_hit_answer_is_used);
    RUN_TEST(test_tensoraccel_armed_guard_declines);
    RUN_TEST(test_tensoraccel_shape_refusal_precedes_the_seam);
    RUN_TEST(test_tensoraccel_matmul_dispatch_is_consulted);
    RUN_TEST(test_tensoraccel_matmul_miss_falls_through);
    RUN_TEST(test_tensoraccel_matmul_hit_answer_is_used);
    RUN_TEST(test_tensoraccel_matmul_exact_spelling_reaches_no_delegate);
    RUN_TEST(test_tensoraccel_matmul_armed_guard_declines);
    RUN_TEST(test_tensoraccel_matmul_shape_refusal_precedes_the_seam);
    RUN_TEST(test_tensoraccel_matmul_slot_is_independent);
    RUN_TEST(test_tensoraccel_arm_name_is_one_of_two);
    return UNITY_END();
}
