/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_vm_arrays.c
 * @brief The Array / Tensor storage block and the numerical guard, at the C
 *        API (split from test_lang_vm.c): the properties no `.velo` program
 *        can observe.
 */

#include <stdint.h>

#include "velo/lang/array.h"
#include "velo/lang/dtype.h" /* velo_dtype_f64_from_bits (the guard fixture) */
#include "velo/lang/trap.h"  /* the numerical guard under test */
#include "velo/lang/value.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
    /* An assertion failure longjmps past the in-body disarm, and the
     * numerical guard is process-global. */
    velo_lang_set_trap_numeric_enabled(false);
}

/* THE STORAGE BLOCK ITSELF (gitea #49 phase T3) — the properties no `.velo`
 * program can observe and no parity case can assert.
 *
 * ALIGNMENT IS THE LOAD-BEARING ONE: T5's kernels are specified against a
 * 64-byte-aligned base, and nothing a program prints would ever notice a
 * misaligned one — a block carved at the wrong offset computes exactly the
 * same answers today and breaks the first vector load. `malloc` is only
 * guaranteed to `_Alignof(max_align_t)` (16 here), so the carve is real work
 * and this is the only thing that checks it. */
/* Rank-1 shorthands, so the T3 cases below keep reading as the 1-D properties
 * they are (T4 made the shape and the multi-index general; these three did not
 * become rank-n cases as a result). */
static struct velo_lang_array *
arr1_new(velo_lang_array_pool_t *pool, velo_dtype_t d, int64_t n)
{
    int64_t shape[1] = {n};
    return velo_lang_array_new(pool, d, shape, 1);
}

static velo_lang_value_t
arr1_get(const struct velo_lang_array *a, int64_t i)
{
    velo_lang_value_t v = velo_lang_int(0);
    TEST_ASSERT_TRUE(velo_lang_array_get(a, &i, 1, &v));
    return v;
}

static void
arr1_set(struct velo_lang_array *a, int64_t i, velo_lang_value_t v,
         velo_lang_type_kind_t vk)
{
    TEST_ASSERT_EQUAL_INT(VELO_LANG_ARRAY_STORE_OK,
                          velo_lang_array_set(a, &i, 1, v, vk));
}

static void
test_vm_array_block_is_64_aligned(void)
{
    velo_lang_array_pool_t pool = {0};
    /* Several allocations: malloc's own alignment varies with the request, so
     * one lucky base proves nothing. The odd 2-byte sizes are the ones whose
     * bytes do not land on a multiple of the alignment by accident. */
    static const int64_t counts[] = {1, 3, 7, 8, 65, 1000};
    for (size_t i = 0; i < sizeof counts / sizeof counts[0]; i++) {
        struct velo_lang_array *a = arr1_new(&pool, VELO_DTYPE_F16, counts[i]);
        TEST_ASSERT_NOT_NULL(a);
        TEST_ASSERT_EQUAL_UINT64(
            0, (uint64_t)((uintptr_t)a->data % VELO_ARRAY_ALIGN));
        TEST_ASSERT_EQUAL_UINT64((uint64_t)counts[i], (uint64_t)a->count);
        /* The freeable base must still be at or below the aligned one — the
         * whole reason `block` exists as a separate field (freeing `data`
         * would be undefined). */
        TEST_ASSERT_TRUE((const unsigned char *)a->block <= a->data);
    }
    velo_lang_array_pool_free(&pool);
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)pool.count);
    TEST_ASSERT_NULL(pool.items);
}

/* A FRESH BLOCK IS ZERO, and that is a semantic promise rather than hygiene:
 * `Array[F32, 8]()` must mean the same block on both backends, and "whatever
 * the allocator returned" is not the same block twice. */
static void
test_vm_array_block_starts_zeroed(void)
{
    velo_lang_array_pool_t pool = {0};
    struct velo_lang_array *f = arr1_new(&pool, VELO_DTYPE_F32, 4);
    struct velo_lang_array *n = arr1_new(&pool, VELO_DTYPE_I16, 4);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_NOT_NULL(n);
    for (size_t i = 0; i < 4; i++) {
        velo_lang_value_t v = arr1_get(f, (int64_t)i);
        TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, velo_lang_array_elem_kind(f));
        /* The BIT PATTERN, not a float comparison: Unity's double asserts are
         * compiled out in this build, and an exact encoding is the thing being
         * pinned anyway (0.0 and -0.0 compare EQUAL as doubles and are
         * different blocks). */
        TEST_ASSERT_EQUAL_HEX64(0, velo_dtype_f64_bits(v.as.f));
        velo_lang_value_t w = arr1_get(n, (int64_t)i);
        TEST_ASSERT_EQUAL_INT(VELO_LT_INT, velo_lang_array_elem_kind(n));
        TEST_ASSERT_EQUAL_INT64(0, w.as.i);
    }
    velo_lang_array_pool_free(&pool);
}

/* THE ACCESSOR IS SELECTED FROM THE CLASS, so the VALUE KIND that comes back
 * is a property of the dtype and not of what was written: a float-class block
 * always yields a FLOAT value, an integer-class one always an INT. This is the
 * VM half of the rule the emitter and the checker also read off
 * velo_dtype_class; a program cannot observe it directly, because the checker
 * types `a[i]` from the same class and would never let the two disagree. */
static void
test_vm_array_accessor_follows_the_class(void)
{
    velo_lang_array_pool_t pool = {0};
    struct velo_lang_array *f = arr1_new(&pool, VELO_DTYPE_F16, 1);
    struct velo_lang_array *n = arr1_new(&pool, VELO_DTYPE_I8, 1);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_NOT_NULL(n);

    /* An INT written into a float-class block comes back as a FLOAT. */
    arr1_set(f, 0, velo_lang_int(3), VELO_LT_INT);
    velo_lang_value_t v = arr1_get(f, 0);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, velo_lang_array_elem_kind(f));
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(3.0),
                            velo_dtype_f64_bits(v.as.f));
    /* …and 1.1 comes back F16-rounded: 1126/1024, exactly. */
    arr1_set(f, 0, velo_lang_float(1.1), VELO_LT_FLOAT);
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(1126.0 / 1024.0),
                            velo_dtype_f64_bits(arr1_get(f, 0).as.f));

    /* An integer-class block WRAPS (two's complement) and yields an INT. */
    arr1_set(n, 0, velo_lang_int(200), VELO_LT_INT);
    velo_lang_value_t w = arr1_get(n, 0);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, velo_lang_array_elem_kind(n));
    TEST_ASSERT_EQUAL_INT64(-56, w.as.i);
    velo_lang_array_pool_free(&pool);
}

/* An illegal length (negative or past the cap) or a reserved dtype yields
 * NULL — reported by RETURN VALUE, because only the caller (the ARRAY_NEW
 * opcode) knows the instruction position the fault has to carry. A length of
 * 0 is an EMPTY block (gitea #1844): a real, aligned base and count 0. */
static void
test_vm_array_refuses_an_illegal_block(void)
{
    velo_lang_array_pool_t empty_pool = {0};
    struct velo_lang_array *e = arr1_new(&empty_pool, VELO_DTYPE_F32, 0);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)e->count);
    TEST_ASSERT_NOT_NULL(e->data);
    TEST_ASSERT_TRUE(velo_array_block_aligned(e->data));
    velo_lang_array_pool_free(&empty_pool);

    velo_lang_array_pool_t pool = {0};
    TEST_ASSERT_NULL(arr1_new(&pool, VELO_DTYPE_F32, -1));
    TEST_ASSERT_NULL(arr1_new(&pool, VELO_DTYPE_F32, VELO_ARRAY_MAX_LEN + 1));
    TEST_ASSERT_NULL(arr1_new(&pool, VELO_DTYPE_RESERVED_5, 4));
    /* Nothing was pooled, so the failed attempts leak nothing. */
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)pool.count);
    velo_lang_array_pool_free(&pool);
}

/* A VIEW BORROWS THE BLOCK AND OWNS NOTHING (gitea #49 phase T4) — the object
 * property the pool's teardown depends on and no `.velo` program can observe.
 *
 * Every object, base and view alike, lives in the run-long pool and is freed
 * once. What keeps that correct is a single fact: only the object that
 * ALLOCATED a block carries a non-NULL `block`, so a view's free reclaims the
 * object and nothing else. Get that wrong and the pool double-frees — and the
 * program that showed it would print exactly the right numbers first, which is
 * why this is a unit test and not a parity case. (`codegen_parity_asan` and
 * `asan_runtime_tier` are the other two nets; this one names the invariant.) */
static void
test_vm_tensor_view_borrows_the_block(void)
{
    velo_lang_array_pool_t pool = {0};
    int64_t shape[2] = {2, 3};
    int64_t rshape[2] = {3, 2};
    struct velo_lang_array *base =
        velo_lang_array_new(&pool, VELO_DTYPE_I32, shape, 2);
    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->block);
    TEST_ASSERT_EQUAL_UINT64(6, (uint64_t)base->count);
    /* Row-major strides, in ELEMENTS: {3, 1} for a 2x3. */
    TEST_ASSERT_EQUAL_INT64(3, base->strides[0]);
    TEST_ASSERT_EQUAL_INT64(1, base->strides[1]);

    struct velo_lang_array *r = velo_lang_array_reshape(&pool, base, rshape, 2);
    struct velo_lang_array *p = velo_lang_array_transpose(&pool, base);
    struct velo_lang_array *s = velo_lang_array_slice(&pool, base, 1, 2, 1);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_NOT_NULL(s);
    /* THE THREE PROPERTIES, in one place: the same block, no ownership, and a
     * shape/stride/offset that says what the view is. */
    TEST_ASSERT_EQUAL_PTR(base->data, r->data);
    TEST_ASSERT_EQUAL_PTR(base->data, p->data);
    TEST_ASSERT_EQUAL_PTR(base->data, s->data);
    TEST_ASSERT_NULL(r->block);
    TEST_ASSERT_NULL(p->block);
    TEST_ASSERT_NULL(s->block);
    TEST_ASSERT_EQUAL_INT64(3, p->shape[0]); /* transpose swaps the extents */
    TEST_ASSERT_EQUAL_INT64(2, p->shape[1]);
    TEST_ASSERT_EQUAL_INT64(1, p->strides[0]); /* …and the strides with them */
    TEST_ASSERT_EQUAL_INT64(3, p->strides[1]);
    TEST_ASSERT_EQUAL_INT64(3, s->offset); /* row 1 starts 3 elements in */
    TEST_ASSERT_EQUAL_INT64(1, s->shape[0]);

    /* A RESHAPE OF A TRANSPOSED VIEW HAS NO STRIDE VECTOR, so it is refused by
     * return value and the caller raises the positioned fault. */
    int64_t flat[1] = {6};
    TEST_ASSERT_NULL(velo_lang_array_reshape(&pool, p, flat, 1));
    /* An out-of-range slice likewise. */
    TEST_ASSERT_NULL(velo_lang_array_slice(&pool, base, 0, 3, 1));
    TEST_ASSERT_NULL(velo_lang_array_slice(&pool, base, 1, 1, 1));
    /* A non-positive step is refused the same way (gitea #65 S2) — the
     * checker never lets a compiling program reach this, but the runtime
     * helper still holds the invariant defensively. */
    TEST_ASSERT_NULL(velo_lang_array_slice(&pool, base, 0, 2, 0));
    TEST_ASSERT_NULL(velo_lang_array_slice(&pool, base, 0, 2, -1));
    /* A stepped slice: base is a 2x3 laid out row-major (strides {3, 1}), so
     * `slice[0, 2, 2]` on axis 0 is JUST row 0 (extent ceil((2-0)/2) == 1)
     * with axis 0's stride doubled to 6. */
    struct velo_lang_array *st = velo_lang_array_slice(&pool, base, 0, 2, 2);
    TEST_ASSERT_NOT_NULL(st);
    TEST_ASSERT_EQUAL_PTR(base->data, st->data);
    TEST_ASSERT_NULL(st->block);
    TEST_ASSERT_EQUAL_INT64(0, st->offset);
    TEST_ASSERT_EQUAL_INT64(1, st->shape[0]);
    TEST_ASSERT_EQUAL_INT64(3, st->shape[1]);
    TEST_ASSERT_EQUAL_INT64(6, st->strides[0]);
    TEST_ASSERT_EQUAL_INT64(1, st->strides[1]);

    /* Five live objects, one block. The free must not double-free. */
    TEST_ASSERT_EQUAL_UINT64(5, (uint64_t)pool.count);
    velo_lang_array_pool_free(&pool);
    TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)pool.count);
}

/* ODD EXTENTS IN A NARROW FORMAT, every element touched — the shape class
 * where an off-by-one in the block arithmetic writes past the allocation.
 *
 * An F16 3x3 is 18 bytes and a BF16 2x5 is 20: neither is a multiple of the
 * 64-byte alignment, of the element size times a power of two, or of 8, so a
 * stride computed in BYTES or a count rounded up would still read back the
 * right values for most elements and overrun at the last. It runs INSTRUMENTED
 * on every ladder (`asan_runtime_tier` builds this binary from build-asan),
 * which is what makes "touched every element" mean something here rather than
 * in a parity case that only compares printed numbers. */
static void
test_vm_tensor_odd_shapes_touch_every_element(void)
{
    velo_lang_array_pool_t pool = {0};
    static const struct {
        velo_dtype_t d;
        int64_t shape[2];
    } cases[] = {{VELO_DTYPE_F16, {3, 3}}, {VELO_DTYPE_BF16, {2, 5}}};
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        int64_t shape[2] = {cases[c].shape[0], cases[c].shape[1]};
        struct velo_lang_array *a =
            velo_lang_array_new(&pool, cases[c].d, shape, 2);
        TEST_ASSERT_NOT_NULL(a);
        for (int64_t i = 0; i < shape[0]; i++) {
            for (int64_t j = 0; j < shape[1]; j++) {
                int64_t idx[2] = {i, j};
                velo_lang_value_t got = velo_lang_int(0);
                /* A quarter is exact in every float format here, so the round
                 * trip is bit-exact and this pins the ADDRESS arithmetic
                 * rather than the narrowing (test_dtype owns that). */
                double want = (double)(i * shape[1] + j) * 0.25;
                TEST_ASSERT_EQUAL_INT(VELO_LANG_ARRAY_STORE_OK,
                                      velo_lang_array_set(a, idx, 2,
                                                          velo_lang_float(want),
                                                          VELO_LT_FLOAT));
                TEST_ASSERT_TRUE(velo_lang_array_get(a, idx, 2, &got));
                TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(want),
                                        velo_dtype_f64_bits(got.as.f));
            }
        }
        /* One past the last, on each axis: refused, nothing written. */
        int64_t past_rows[2] = {shape[0], 0};
        int64_t past_cols[2] = {0, shape[1]};
        TEST_ASSERT_EQUAL_INT(VELO_LANG_ARRAY_STORE_RANGE,
                              velo_lang_array_set(a, past_rows, 2,
                                                  velo_lang_float(1.0),
                                                  VELO_LT_FLOAT));
        TEST_ASSERT_EQUAL_INT(VELO_LANG_ARRAY_STORE_RANGE,
                              velo_lang_array_set(a, past_cols, 2,
                                                  velo_lang_float(1.0),
                                                  VELO_LT_FLOAT));
    }
    velo_lang_array_pool_free(&pool);
}

/* THE NUMERICAL GUARD AT THE C API (gitea #50 D1), which is where two of its
 * properties are observable and nowhere else.
 *
 * A lang case cannot see either one: an armed store FAULTS, and a faulted task
 * is over — so "the refusal wrote NOTHING" and "the classification separates
 * NaN from Inf" are both invisible from velo. Here the caller keeps running
 * and can read the element back.
 *
 * The flag is process-global and restored at the end for tearDown's reason. */
static void
test_vm_trap_numeric_guards_only_the_float_store(void)
{
    velo_lang_array_pool_t pool = {0};
    struct velo_lang_array *f = arr1_new(&pool, VELO_DTYPE_F64, 2);
    struct velo_lang_array *n = arr1_new(&pool, VELO_DTYPE_I32, 2);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_NOT_NULL(n);

    /* DISARMED (the default): a non-finite value stores and round-trips. */
    TEST_ASSERT_FALSE(velo_lang_trap_numeric_enabled());
    int64_t i0 = 0;
    double nan_v = velo_dtype_f64_from_bits(UINT64_C(0x7ff8000000000000));
    double inf_v = velo_dtype_f64_from_bits(UINT64_C(0x7ff0000000000000));
    double ninf_v = velo_dtype_f64_from_bits(UINT64_C(0xfff0000000000000));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_ARRAY_STORE_OK,
        velo_lang_array_set(f, &i0, 1, velo_lang_float(nan_v), VELO_LT_FLOAT));
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(nan_v),
                            velo_dtype_f64_bits(arr1_get(f, 0).as.f));

    /* ARMED: each class refused by its own name, and NOTHING WRITTEN — the
     * element still holds the NaN the disarmed store put there, so a guard
     * that faulted AFTER writing would fail this on the second store. */
    velo_lang_set_trap_numeric_enabled(true);
    TEST_ASSERT_TRUE(velo_lang_trap_numeric_enabled());
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_ARRAY_STORE_NAN,
        velo_lang_array_set(f, &i0, 1, velo_lang_float(nan_v), VELO_LT_FLOAT));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_ARRAY_STORE_INF,
        velo_lang_array_set(f, &i0, 1, velo_lang_float(inf_v), VELO_LT_FLOAT));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_ARRAY_STORE_INF,
        velo_lang_array_set(f, &i0, 1, velo_lang_float(ninf_v), VELO_LT_FLOAT));
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(nan_v),
                            velo_dtype_f64_bits(arr1_get(f, 0).as.f));

    /* ARMED: a finite float still stores, and so does every integer — the
     * guard is on the FLOAT accessor, which an integer-class dtype cannot
     * reach. */
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_ARRAY_STORE_OK,
        velo_lang_array_set(f, &i0, 1, velo_lang_float(2.5), VELO_LT_FLOAT));
    /* Compared as BITS, not with TEST_ASSERT_EQUAL_DOUBLE: this build has
     * Unity's double support off, and 2.5 is exact in every format here, so
     * the bit comparison is the stricter test anyway. */
    TEST_ASSERT_EQUAL_HEX64(velo_dtype_f64_bits(2.5),
                            velo_dtype_f64_bits(arr1_get(f, 0).as.f));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_ARRAY_STORE_OK,
                          velo_lang_array_set(n, &i0, 1,
                                              velo_lang_int(-2147483648LL),
                                              VELO_LT_INT));
    TEST_ASSERT_EQUAL_INT64(-2147483648LL, arr1_get(n, 0).as.i);

    velo_lang_set_trap_numeric_enabled(false);
    velo_lang_array_pool_free(&pool);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_vm_array_block_is_64_aligned);
    RUN_TEST(test_vm_array_block_starts_zeroed);
    RUN_TEST(test_vm_array_accessor_follows_the_class);
    RUN_TEST(test_vm_array_refuses_an_illegal_block);
    RUN_TEST(test_vm_tensor_view_borrows_the_block);
    RUN_TEST(test_vm_tensor_odd_shapes_touch_every_element);
    RUN_TEST(test_vm_trap_numeric_guards_only_the_float_store);
    return UNITY_END();
}
